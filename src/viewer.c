#include <gio/gio.h>

#include "viewer.h"
#include "input.h"
#include "page_links.h"
#include "renderer.h"
#include "search.h"
#include "viewport.h"

/* What the Viewer has of one Document version and gets reloaded */
typedef struct {
    DocumentVersion *version;
    Viewport *viewport;
    Search *search;
    PageLinks *page_links;
    Renderer *renderer;
} ViewerPart;

struct Viewer {
    ViewerPart part;
    GroupSelection *selection;
    Input *input;
    ViewerSetup setup;
    gboolean fit_width_pending;
    /* The idle source that reports VIEWER_MARKS or 0 */
    guint marks_report_id;
};

typedef struct {
    RendererLinkNumber number;
    const PageLink *link;
} NumberedLink;

static void part_init(ViewerPart *part, Viewer *viewer,
    DocumentVersion *version);
static void part_clear(ViewerPart *part);
static Viewport *viewport_new_for_document(const DocumentVersion *version,
    const ViewerSetup *setup);
static void settle_marks(Viewer *viewer);
static ViewerCursor *current_mark(const Viewer *viewer);
static InputTarget input_target(Viewer *viewer);
static ViewerChanges report_marks_later(Viewer *viewer,
    ViewerChanges changes);
static gboolean report_marks(gpointer user_data);
static void report(Viewer *viewer, ViewerChanges changes);
static void on_rendered(gpointer user_data);
static void on_search_changed(gpointer user_data);
static void on_search_found(int from, int to, gpointer user_data);
static void on_search_tallied(gpointer user_data);
static GArray *number_links(Viewer *viewer);
static GArray *link_numbers(Viewer *viewer);
static void follow_link(unsigned int number, gpointer user_data);
static void execute_action(Viewer *viewer, const PageLink *link);

static const SearchCallbacks search_callbacks = {
    .changed = on_search_changed,
    .found = on_search_found,
    .tallied = on_search_tallied,
};

Viewer *viewer_new(DocumentVersion *version, GroupSelection *selection,
    const ViewerSetup *setup)
{
    Viewer *viewer = g_new0(Viewer, 1);

    viewer->setup = *setup;
    viewer->selection = selection;
    viewer->fit_width_pending = setup->fit_width_once_sized;
    part_init(&viewer->part, viewer, version);
    viewer->input = input_new(setup->keymap);
    settle_marks(viewer);

    return viewer;
}

void viewer_free(Viewer *viewer)
{
    if (viewer == NULL) {
        return;
    }

    g_clear_handle_id(&viewer->marks_report_id, g_source_remove);
    part_clear(&viewer->part);
    input_free(viewer->input);
    viewer_mark_manager_detach(viewer->selection);
    g_free(viewer);
}

ViewerChanges viewer_show_version(Viewer *viewer, DocumentVersion *version)
{
    ViewerPart old = viewer->part;
    const ViewportSize view = viewport_get_view_size(old.viewport);

    part_init(&viewer->part, viewer, version);
    viewport_set_view_size(viewer->part.viewport, view.width, view.height);
    viewport_set_device_scale(viewer->part.viewport,
        viewport_get_device_scale(old.viewport));
    settle_marks(viewer);
    search_restore_query(viewer->part.search, search_query(old.search),
        current_mark(viewer)->current_page);
    renderer_take_surfaces(viewer->part.renderer, old.renderer);
    part_clear(&old);

    return VIEWER_VERSION | VIEWER_FRAME | VIEWER_STATUS;
}

ViewerKeyResult viewer_key(Viewer *viewer, guint keyval)
{
    const InputTarget target = input_target(viewer);
    ViewerKeyResult result = input_feed(viewer->input, &target, keyval);

    result.changes = report_marks_later(viewer, result.changes);

    return result;
}

ViewerChanges viewer_scroll(Viewer *viewer, const ViewerScroll *scroll)
{
    const InputTarget target = input_target(viewer);

    return report_marks_later(viewer,
        input_scroll(viewer->input, &target, scroll));
}

void viewer_scroll_begin(Viewer *viewer)
{
    input_scroll_begin(viewer->input);
}

void viewer_scroll_end(Viewer *viewer)
{
    input_scroll_end(viewer->input);
}

ViewerChanges viewer_resize(Viewer *viewer, int width, int height)
{
    viewport_set_view_size(viewer->part.viewport, width, height);

    if (viewer->fit_width_pending && width > 0) {
        viewer->fit_width_pending = FALSE;
        viewport_fit_width(viewer->part.viewport, current_mark(viewer));
        return report_marks_later(viewer, VIEWER_MARKS);
    }

    return VIEWER_FRAME | VIEWER_STATUS;
}

ViewerChanges viewer_set_device_scale(Viewer *viewer, double device_scale)
{
    viewport_set_device_scale(viewer->part.viewport, device_scale);

    return VIEWER_FRAME;
}

ViewerChanges viewer_search(Viewer *viewer, const char *query)
{
    search_set_query(viewer->part.search, query,
        current_mark(viewer)->current_page);

    return VIEWER_FRAME | VIEWER_STATUS;
}

ViewerChanges viewer_goto(Viewer *viewer, PageTarget target)
{
    if (target.page < 0) {
        return 0;
    }

    viewport_goto_dest(viewer->part.viewport, current_mark(viewer),
        target.page, target.has_top, target.top);

    return report_marks_later(viewer, VIEWER_MARKS);
}

gboolean viewer_draw(Viewer *viewer, GtkSnapshot *snapshot,
    PangoContext *pango)
{
    GArray *numbers = input_link_numbers_shown(viewer->input)
        ? link_numbers(viewer) : NULL;
    const gboolean settled = renderer_draw(viewer->part.renderer, snapshot,
        pango, viewer->part.viewport, current_mark(viewer),
        viewer->part.search, numbers);

    if (numbers != NULL) {
        g_array_unref(numbers);
    }

    return settled;
}

gboolean viewer_upload_tile(Viewer *viewer, GskRenderer *gsk)
{
    return renderer_upload_tile(viewer->part.renderer, gsk);
}

StatuslineState viewer_status(const Viewer *viewer)
{
    const ViewerCursor *mark = current_mark(viewer);
    const Search *search = viewer->part.search;
    const SearchTally tally = search_tally(search, mark->current_page);

    return (StatuslineState){
        .page = mark->current_page,
        .n_pages = document_version_n_pages(viewer->part.version),
        .scale = viewport_scale(viewer->part.viewport, mark),
        .center_mode = mark->center_mode,
        .slide_mode = mark->slide_mode,
        .group = group_selection_current_group(viewer->selection),
        .mark = group_selection_current_mark_index(viewer->selection),
        .pending_keys = input_pending(viewer->input),
        .search_text = search_query(search),
        .search_pending = search_seeking(search),
        .search_position = tally.position,
        .search_total = tally.total,
        .search_scanning = !tally.complete,
    };
}

const char *viewer_query(const Viewer *viewer)
{
    return search_query(viewer->part.search);
}

const GroupSelection *viewer_selection(const Viewer *viewer)
{
    return viewer->selection;
}

GArray *viewer_outline(const Viewer *viewer)
{
    return document_version_outline(viewer->part.version);
}

static void part_init(ViewerPart *part, Viewer *viewer,
    DocumentVersion *version)
{
    part->version = version;
    part->viewport = viewport_new_for_document(version, &viewer->setup);
    g_assert(part->viewport != NULL);
    part->search = search_new(version, &search_callbacks, viewer);
    part->page_links = page_links_new(version);
    part->renderer = renderer_new(version, on_rendered, viewer);
}

static void part_clear(ViewerPart *part)
{
    renderer_destroy(part->renderer);
    search_free(part->search);
    page_links_free(part->page_links);
    document_version_free(part->version);
    viewport_destroy(part->viewport);
    *part = (ViewerPart){0};
}

static Viewport *viewport_new_for_document(const DocumentVersion *version,
    const ViewerSetup *setup)
{
    const ViewportRules rules = {
        .steps = setup->steps,
        .default_scale = setup->default_scale,
        .min_scale = setup->min_scale,
        .scale_step = setup->scale_step,
        .max_page_pixels = RENDERER_MAX_PAGE_PIXELS,
    };
    const int n_pages = document_version_n_pages(version);
    ViewportSize *sizes = g_new(ViewportSize, n_pages);
    for (int i = 0; i < n_pages; i++) {
        document_version_page_size(version, i, &sizes[i].width,
            &sizes[i].height);
    }

    Viewport *viewport = viewport_new(sizes, n_pages, &rules);
    g_free(sizes);

    return viewport;
}

static void settle_marks(Viewer *viewer)
{
    const ViewerMarkManager *manager =
        group_selection_mark_manager(viewer->selection);

    for (unsigned int g = 0; g < NUM_GROUPS; g++) {
        const ViewerMarkGroup *group = manager->groups[g];
        for (unsigned int m = 0; group != NULL && m < NUM_MARKS; m++) {
            if (group->marks[m] != NULL) {
                viewport_settle(viewer->part.viewport, group->marks[m]);
            }
        }
    }
}

static ViewerCursor *current_mark(const Viewer *viewer)
{
    return group_selection_current_mark(viewer->selection);
}

static InputTarget input_target(Viewer *viewer)
{
    return (InputTarget){
        .viewport = viewer->part.viewport,
        .search = viewer->part.search,
        .selection = viewer->selection,
        .n_pages = document_version_n_pages(viewer->part.version),
        .follow_link = follow_link,
        .user_data = viewer,
    };
}

static ViewerChanges report_marks_later(Viewer *viewer, ViewerChanges changes)
{
    if (!(changes & VIEWER_MARKS)) {
        return changes;
    }

    if (viewer->marks_report_id == 0) {
        viewer->marks_report_id = g_idle_add_full(G_PRIORITY_DEFAULT_IDLE,
            report_marks, viewer, NULL);
    }

    return (changes & ~VIEWER_MARKS) | VIEWER_FRAME | VIEWER_STATUS;
}

static gboolean report_marks(gpointer user_data)
{
    Viewer *viewer = user_data;

    viewer->marks_report_id = 0;
    report(viewer, VIEWER_MARKS);

    return G_SOURCE_REMOVE;
}

static void report(Viewer *viewer, ViewerChanges changes)
{
    if (viewer->setup.changed != NULL) {
        viewer->setup.changed(changes, viewer->setup.user_data);
    }
}

static void on_rendered(gpointer user_data)
{
    report(user_data, VIEWER_FRAME);
}

static void on_search_changed(gpointer user_data)
{
    report(user_data, VIEWER_FRAME | VIEWER_STATUS);
}

/* The seek moves the Mark only if it is still where the seek started */
static void on_search_found(int from, int to, gpointer user_data)
{
    Viewer *viewer = user_data;
    ViewerCursor *mark = current_mark(viewer);

    if (mark->current_page != from) {
        return;
    }

    viewport_goto_dest(viewer->part.viewport, mark, to, false, 0);
    report(viewer, VIEWER_MARKS);
}

static void on_search_tallied(gpointer user_data)
{
    report(user_data, VIEWER_STATUS);
}

/*
 * The Link numbers for the current Mark: each link on the pages at least
 * partly in the view, numbered from 1, top to bottom then left to right on a
 * page. Element i has number i + 1.
 */
static GArray *number_links(Viewer *viewer)
{
    GArray *numbered = g_array_new(FALSE, FALSE, sizeof(NumberedLink));
    const Viewport *viewport = viewer->part.viewport;
    const ViewportSize view = viewport_get_view_size(viewport);

    if (view.width <= 0 || view.height <= 0) {
        return numbered;
    }

    const ViewportLayout layout = viewport_layout(viewport,
        current_mark(viewer));
    const double scale = layout.scale;

    for (int page = layout.from; page <= layout.to; page++) {
        const ViewportRect rect = viewport_layout_page_rect(viewport,
            &layout, page);
        guint n_links;
        const PageLink *links = page_links_get(viewer->part.page_links, page,
            &n_links);

        for (guint i = 0; i < n_links; i++) {
            const PageRect *area = &links[i].area;
            const ViewportRect in_view = {
                .x = rect.x + area->x1 * scale,
                .y = rect.y + area->y1 * scale,
                .width = (area->x2 - area->x1) * scale,
                .height = (area->y2 - area->y1) * scale,
            };

            if (in_view.x < view.width && in_view.x + in_view.width > 0 &&
                in_view.y < view.height && in_view.y + in_view.height > 0) {
                const NumberedLink link = {
                    .number = {
                        .x = in_view.x,
                        .y = in_view.y,
                        .number = numbered->len + 1,
                    },
                    .link = &links[i],
                };
                g_array_append_val(numbered, link);
            }
        }
    }

    return numbered;
}

/* The Link numbers to paint over the frame */
static GArray *link_numbers(Viewer *viewer)
{
    GArray *numbered = number_links(viewer);
    GArray *numbers = g_array_sized_new(FALSE, FALSE,
        sizeof(RendererLinkNumber), numbered->len);

    for (guint i = 0; i < numbered->len; i++) {
        g_array_append_val(numbers,
            g_array_index(numbered, NumberedLink, i).number);
    }
    g_array_unref(numbered);

    return numbers;
}

static void follow_link(unsigned int number, gpointer user_data)
{
    Viewer *viewer = user_data;
    GArray *numbered = number_links(viewer);
    const PageLink *link = NULL;

    if (number >= 1 && number <= numbered->len) {
        link = g_array_index(numbered, NumberedLink, number - 1).link;
    }
    g_array_unref(numbered);

    if (link != NULL) {
        execute_action(viewer, link);
    }
}

static void execute_action(Viewer *viewer, const PageLink *link)
{
    GError *error = NULL;

    switch (link->kind) {
    case PAGE_LINK_URI:
        g_app_info_launch_default_for_uri(link->uri, NULL, &error);
        if (error != NULL) {
            g_printerr("Poppler: Error launching URI: %s\n", error->message);
            g_error_free(error);
        }
        break;
    case PAGE_LINK_GOTO:
        viewer_goto(viewer, link->target);
        break;
    case PAGE_LINK_OTHER:
        g_printerr("Poppler: Unsupported link type\n");
        break;
    }
}
