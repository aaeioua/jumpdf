#include <math.h>
#include <poppler.h>

#include "document_version.h"

typedef struct {
    double width;
    double height;
} PageSize;

struct DocumentVersion {
    PopplerDocument *worker_doc;
    /* Opened from the same bytes; used by the main thread only, so no lock */
    PopplerDocument *main_doc;
    int n_pages;
    PageSize *sizes;
    GMutex lock;
};

/* Runs with the lock held */
typedef void (*PageCall)(PopplerPage *page, gpointer data);

typedef struct {
    const char *query;
    PopplerFindFlags flags;
    /* Of PopplerRectangle */
    GList *matches;
} FindCall;

typedef struct {
    DocumentVersion *version;
    /* Of PageLink. To be filled */
    GArray *links;
    /* Of PopplerRectangle. To be filled */
    GArray *areas;
} LinksCall;

static bool page_size_is_valid(PageSize size);
static bool page_in_range(const DocumentVersion *version, int page);
static bool with_page(DocumentVersion *version, int page, PageCall call,
    gpointer data);
static void render_on_page(PopplerPage *page, gpointer data);
static void find_on_page(PopplerPage *page, gpointer data);
static void links_on_page(PopplerPage *page, LinksCall *call);
static void page_link_clear(gpointer data);
static void outline_collect(DocumentVersion *version,
    PopplerIndexIter *iter, int depth, GArray *entries);
static void outline_entry_clear(gpointer data);
static PageTarget action_target(DocumentVersion *version,
    const PopplerAction *action);
static PageTarget resolve_dest(DocumentVersion *version,
    const PopplerDest *dest);
static PageTarget resolve_explicit(const DocumentVersion *version,
    const PopplerDest *dest);
static PageRect from_bottom(const PopplerRectangle *rect, double height);

static const PageTarget nowhere = {.page = -1, .has_top = false, .top = 0};
static const PageSize letter = {.width = 612, .height = 792};

DocumentVersion *document_version_new(GBytes *bytes, GError **error)
{
    PopplerDocument *doc = poppler_document_new_from_bytes(bytes, NULL, error);
    PopplerDocument *main_doc;
    DocumentVersion *version;
    int n_pages;

    if (doc == NULL) {
        return NULL;
    }

    n_pages = poppler_document_get_n_pages(doc);
    if (n_pages <= 0) {
        g_set_error_literal(error, POPPLER_ERROR, POPPLER_ERROR_INVALID,
            "Document has no pages");
        g_object_unref(doc);
        return NULL;
    }

    main_doc = poppler_document_new_from_bytes(bytes, NULL, error);
    if (main_doc == NULL) {
        g_object_unref(doc);
        return NULL;
    }

    version = g_new0(DocumentVersion, 1);
    version->worker_doc = doc;
    version->main_doc = main_doc;
    version->n_pages = n_pages;
    version->sizes = g_new(PageSize, n_pages);
    g_mutex_init(&version->lock);

    for (int i = 0; i < n_pages; i++) {
        PopplerPage *page = poppler_document_get_page(doc, i);

        if (page == NULL) {
            g_set_error(error, POPPLER_ERROR, POPPLER_ERROR_DAMAGED,
                "Could not open %i'th page of document", i);
            document_version_free(version);
            return NULL;
        }
        poppler_page_get_size(page, &version->sizes[i].width,
            &version->sizes[i].height);
        g_object_unref(page);
        if (!page_size_is_valid(version->sizes[i])) {
            version->sizes[i] = letter;
        }
    }

    return version;
}

void document_version_free(DocumentVersion *version)
{
    if (version == NULL) {
        return;
    }

    g_object_unref(version->worker_doc);
    g_object_unref(version->main_doc);
    g_free(version->sizes);
    g_mutex_clear(&version->lock);
    g_free(version);
}

int document_version_n_pages(const DocumentVersion *version)
{
    return version->n_pages;
}

void document_version_page_size(const DocumentVersion *version, int page,
    double *width, double *height)
{
    *width = 0;
    *height = 0;
    g_return_if_fail(page_in_range(version, page));

    *width = version->sizes[page].width;
    *height = version->sizes[page].height;
}

cairo_surface_t *document_version_render(DocumentVersion *version, int page,
    double scale)
{
    g_return_val_if_fail(page_in_range(version, page), NULL);

    const PageSize size = version->sizes[page];
    const int width = MAX(1, (int)(scale * size.width));
    const int height = MAX(1, (int)(scale * size.height));
    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
        width, height);
    bool rendered = false;

    if (cairo_surface_status(surface) == CAIRO_STATUS_SUCCESS) {
        cairo_t *cr = cairo_create(surface);

        cairo_scale(cr, scale, scale);
        cairo_set_source_rgb(cr, 1.0, 1.0, 1.0);
        cairo_rectangle(cr, 0, 0, size.width, size.height);
        cairo_fill(cr);

        rendered = with_page(version, page, render_on_page, cr);
        cairo_destroy(cr);
        cairo_surface_flush(surface);
    }

    if (!rendered || cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(surface);
        return NULL;
    }

    return surface;
}

GArray *document_version_find(DocumentVersion *version, int page,
    const char *query, bool case_sensitive, guint *n_matches)
{
    *n_matches = 0;
    g_return_val_if_fail(page_in_range(version, page), NULL);

    const double height = version->sizes[page].height;
    FindCall call = {
        .query = query,
        .flags = POPPLER_FIND_MULTILINE
            | (case_sensitive ? POPPLER_FIND_CASE_SENSITIVE : 0),
        .matches = NULL,
    };
    GArray *rects = g_array_new(FALSE, FALSE, sizeof(PageRect));

    with_page(version, page, find_on_page, &call);

    for (GList *l = call.matches; l != NULL; l = l->next) {
        const PopplerRectangle *match = l->data;
        const PageRect rect = from_bottom(match, height);

        if (!poppler_rectangle_find_get_match_continued(match)) {
            (*n_matches)++;
        }
        g_array_append_val(rects, rect);
    }
    g_list_free_full(call.matches, (GDestroyNotify)poppler_rectangle_free);

    return rects;
}

GArray *document_version_links(DocumentVersion *version, int page)
{
    g_return_val_if_fail(page_in_range(version, page), NULL);

    const double height = version->sizes[page].height;
    LinksCall call = {
        .version = version,
        .links = g_array_new(FALSE, FALSE, sizeof(PageLink)),
        .areas = g_array_new(FALSE, FALSE, sizeof(PopplerRectangle)),
    };
    PopplerPage *poppler_page = poppler_document_get_page(version->main_doc,
        page);

    g_array_set_clear_func(call.links, page_link_clear);
    if (poppler_page != NULL) {
        links_on_page(poppler_page, &call);
        g_object_unref(poppler_page);
    }

    for (guint i = 0; i < call.links->len; i++) {
        g_array_index(call.links, PageLink, i).area = from_bottom(
            &g_array_index(call.areas, PopplerRectangle, i), height);
    }
    g_array_unref(call.areas);

    return call.links;
}

GArray *document_version_outline(DocumentVersion *version)
{
    GArray *entries = g_array_new(FALSE, FALSE, sizeof(OutlineEntry));
    PopplerIndexIter *iter;

    g_array_set_clear_func(entries, outline_entry_clear);

    iter = poppler_index_iter_new(version->main_doc);
    if (iter != NULL) {
        outline_collect(version, iter, 0, entries);
        poppler_index_iter_free(iter);
    }

    return entries;
}

static bool page_size_is_valid(PageSize size)
{
    return isfinite(size.width) && isfinite(size.height) &&
        size.width >= 0 && size.height >= 0;
}

static bool page_in_range(const DocumentVersion *version, int page)
{
    return page >= 0 && page < version->n_pages;
}

/*
 * Locks, gets `page` from Poppler, runs `call` on it, drops it and unlocks.
 * Returns false, without running `call`, if Poppler can't give it back.
 */
static bool with_page(DocumentVersion *version, int page, PageCall call,
    gpointer data)
{
    PopplerPage *poppler_page;

    g_mutex_lock(&version->lock);
    poppler_page = poppler_document_get_page(version->worker_doc, page);
    if (poppler_page != NULL) {
        call(poppler_page, data);
        g_object_unref(poppler_page);
    }
    g_mutex_unlock(&version->lock);

    return poppler_page != NULL;
}

/* `data` is a cairo_t */
static void render_on_page(PopplerPage *page, gpointer data)
{
    poppler_page_render(page, data);
}

/* `data` is a FindCall */
static void find_on_page(PopplerPage *page, gpointer data)
{
    FindCall *call = data;

    call->matches = poppler_page_find_text_with_options(page, call->query,
        call->flags);
}

/* `rect`, measured from the bottom of a page `height` high, from its top */
static PageRect from_bottom(const PopplerRectangle *rect, double height)
{
    return (PageRect){
        .x1 = MIN(rect->x1, rect->x2),
        .y1 = height - MAX(rect->y1, rect->y2),
        .x2 = MAX(rect->x1, rect->x2),
        .y2 = height - MIN(rect->y1, rect->y2),
    };
}

static void links_on_page(PopplerPage *page, LinksCall *call)
{
    GList *mappings = poppler_page_get_link_mapping(page);

    for (GList *l = mappings; l != NULL; l = l->next) {
        const PopplerLinkMapping *mapping = l->data;
        const PopplerAction *action = mapping->action;
        PageLink link = {
            .kind = PAGE_LINK_OTHER,
            .target = nowhere,
            .uri = NULL,
        };

        if (action != NULL && action->type == POPPLER_ACTION_GOTO_DEST) {
            link.kind = PAGE_LINK_GOTO;
            link.target = action_target(call->version, action);
        } else if (action != NULL && action->type == POPPLER_ACTION_URI) {
            link.kind = PAGE_LINK_URI;
            link.uri = g_strdup(action->uri.uri);
        }

        g_array_append_val(call->links, link);
        g_array_append_val(call->areas, mapping->area);
    }
    poppler_page_free_link_mapping(mappings);
}

static void page_link_clear(gpointer data)
{
    PageLink *link = data;

    g_clear_pointer(&link->uri, g_free);
}

static void outline_collect(DocumentVersion *version,
    PopplerIndexIter *iter, int depth, GArray *entries)
{
    do {
        PopplerAction *action = poppler_index_iter_get_action(iter);
        PopplerIndexIter *child;
        OutlineEntry entry = {
            .title = NULL,
            .depth = depth,
            .target = nowhere,
        };

        if (action != NULL) {
            entry.title = g_strdup(action->any.title);
            entry.target = action_target(version, action);
            poppler_action_free(action);
        }
        if (entry.title == NULL) {
            entry.title = g_strdup("");
        }
        g_array_append_val(entries, entry);

        child = poppler_index_iter_get_child(iter);
        if (child != NULL) {
            outline_collect(version, child, depth + 1, entries);
            poppler_index_iter_free(child);
        }
    } while (poppler_index_iter_next(iter));
}

static void outline_entry_clear(gpointer data)
{
    OutlineEntry *entry = data;

    g_clear_pointer(&entry->title, g_free);
}

static PageTarget action_target(DocumentVersion *version,
    const PopplerAction *action)
{
    if (action->type != POPPLER_ACTION_GOTO_DEST
        || action->goto_dest.dest == NULL) {
        return nowhere;
    }

    return resolve_dest(version, action->goto_dest.dest);
}

static PageTarget resolve_dest(DocumentVersion *version,
    const PopplerDest *dest)
{
    PopplerDest *found;
    PageTarget target;

    if (dest->type != POPPLER_DEST_NAMED) {
        return resolve_explicit(version, dest);
    }
    if (dest->named_dest == NULL) {
        return nowhere;
    }

    found = poppler_document_find_dest(version->main_doc, dest->named_dest);
    if (found == NULL) {
        return nowhere;
    }

    target = found->type == POPPLER_DEST_NAMED
        ? nowhere : resolve_explicit(version, found);
    poppler_dest_free(found);

    return target;
}

static PageTarget resolve_explicit(const DocumentVersion *version,
    const PopplerDest *dest)
{
    /* Poppler numbers pages from 1, and gives 0 when it can't find the page */
    const int page = dest->page_num - 1;

    if (dest->type == POPPLER_DEST_UNKNOWN || !page_in_range(version, page)) {
        return nowhere;
    }

    return (PageTarget){
        .page = page,
        .has_top = dest->change_top != 0,
        .top = version->sizes[page].height - dest->top,
    };
}
