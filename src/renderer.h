#pragma once

#include <gtk/gtk.h>

/*
 * The most device pixels a page image may have on either side: the largest
 * image cairo paints. Cairo creates images of 32767, but paints nothing
 * from them.
 */
#define RENDERER_MAX_PAGE_PIXELS 32766

struct DocumentVersion;
struct Search;
struct ViewerCursor;
struct Viewport;

typedef struct Renderer Renderer;

typedef struct {
    double x;
    double y;
    unsigned int number;
} RendererLinkNumber;

/* A render ended, so the next draw may paint more */
typedef void (*RendererNotify)(gpointer user_data);

Renderer *renderer_new(struct DocumentVersion *version, RendererNotify notify,
    gpointer user_data);
/* Waits for running renders to end, and cancels a pending notice */
void renderer_destroy(Renderer *renderer);
/* Moves `from`'s surfaces to `to` for a new version of the document */
void renderer_take_surfaces(Renderer *to, Renderer *from);

/*
 * Paints the frame for `mark`, then requests renders of the pages in view
 * and pages that have no surface at the current scale.
 * Until its render arrives, a page shows its last surface scaled or a
 * placeholder.
 * Returns TRUE when rendering has settled: each of those pages had a surface
 * at the current scale, or had failed to render it, so this draw
 * requested nothing.
 */
gboolean renderer_draw(Renderer *renderer, GtkSnapshot *snapshot,
    PangoContext *pango, const struct Viewport *viewport,
    const struct ViewerCursor *mark, struct Search *search,
    const GArray *link_numbers);

/*
 * For when the main loop is idle: moves a small part of the pages the last
 * draw wanted to the GPU, so that a frame that shows them next needn't.
 * Returns FALSE if it moved nothing.
 */
gboolean renderer_upload_tile(Renderer *renderer, GskRenderer *gsk);
