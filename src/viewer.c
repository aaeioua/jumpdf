#include <gio/gio.h>
#include <stdlib.h>

#include "viewer.h"
#include "page_links.h"

/* A Link number and the link it stands for */
typedef struct {
    ViewerLinkNumber number;
    const PageLink *link;
} NumberedLink;

static GArray *number_links(Viewer *viewer);
static void execute_action(Viewer *viewer, const PageLink *link);
static Viewport *viewport_new_for_document(const DocumentVersion *version,
    const ViewportRules *rules);

Viewer *viewer_new(DocumentVersion *version, GroupSelection *selection,
    Search *search, const ViewportRules *rules)
{
    Viewport *viewport = viewport_new_for_document(version, rules);
    if (viewport == NULL) {
        return NULL;
    }

    Viewer *viewer = malloc(sizeof(Viewer));
    if (viewer == NULL) {
        viewport_destroy(viewport);
        return NULL;
    }

    viewer->version = version;
    viewer->selection = selection;
    viewer->search = search;
    viewer->viewport = viewport;
    viewer->page_links = page_links_new(version);

    return viewer;
}

void viewer_destroy(Viewer *viewer)
{
    if (viewer == NULL) {
        return;
    }

    viewport_destroy(viewer->viewport);

    search_free(viewer->search);

    page_links_free(viewer->page_links);

    document_version_free(viewer->version);

    free(viewer);
}

ViewerCursor *viewer_current_mark(const Viewer *viewer)
{
    return group_selection_current_mark(viewer->selection);
}

gboolean viewer_goto_found_page(Viewer *viewer, int from, int to)
{
    ViewerCursor *mark = viewer_current_mark(viewer);

    if (mark->current_page != from) {
        return FALSE;
    }

    viewport_goto_dest(viewer->viewport, mark, to, false, 0);
    return TRUE;
}

void viewer_goto_target(Viewer *viewer, PageTarget target)
{
    if (target.page < 0) {
        return;
    }

    viewport_goto_dest(viewer->viewport, viewer_current_mark(viewer),
        target.page, target.has_top, target.top);
}

GArray *viewer_link_numbers(Viewer *viewer)
{
    GArray *numbered = number_links(viewer);
    GArray *numbers = g_array_sized_new(FALSE, FALSE,
        sizeof(ViewerLinkNumber), numbered->len);

    for (guint i = 0; i < numbered->len; i++) {
        g_array_append_val(numbers,
            g_array_index(numbered, NumberedLink, i).number);
    }
    g_array_unref(numbered);

    return numbers;
}

void viewer_follow_link(Viewer *viewer, unsigned int number)
{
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

/*
 * The numbering of the links in the view. Never NULL; its links are
 * valid until page_links_free.
 */
static GArray *number_links(Viewer *viewer)
{
    GArray *numbered = g_array_new(FALSE, FALSE, sizeof(NumberedLink));
    const ViewportSize view = viewport_get_view_size(viewer->viewport);

    if (view.width <= 0 || view.height <= 0) {
        return numbered;
    }

    const ViewportLayout layout = viewport_layout(viewer->viewport,
        viewer_current_mark(viewer));
    const double scale = layout.scale;

    for (int page = layout.from; page <= layout.to; page++) {
        const ViewportRect rect = viewport_layout_page_rect(viewer->viewport,
            &layout, page);
        guint n_links;
        const PageLink *links = page_links_get(viewer->page_links, page,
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
                    .number = {.area = in_view, .number = numbered->len + 1},
                    .link = &links[i],
                };
                g_array_append_val(numbered, link);
            }
        }
    }

    return numbered;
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
        viewer_goto_target(viewer, link->target);
        break;
    case PAGE_LINK_OTHER:
        g_printerr("Poppler: Unsupported link type\n");
        break;
    }
}

static Viewport *viewport_new_for_document(const DocumentVersion *version,
    const ViewportRules *rules)
{
    const int n_pages = document_version_n_pages(version);
    ViewportSize *sizes = g_new(ViewportSize, n_pages);
    for (int i = 0; i < n_pages; i++) {
        document_version_page_size(version, i, &sizes[i].width,
            &sizes[i].height);
    }

    Viewport *viewport = viewport_new(sizes, n_pages, rules);
    g_free(sizes);

    return viewport;
}
