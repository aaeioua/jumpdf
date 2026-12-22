#pragma once

#include <cairo.h>
#include <gtk/gtk.h>

#include "viewport.h"

/*
 * A rendered page as textures. Main thread only: freeing a texture can free
 * what GTK holds for it on the GPU, which no other thread may do.
 */
typedef struct PageImage PageImage;

PageImage *page_image_new(cairo_surface_t *surface);
void page_image_free(PageImage *image);

ViewportSize page_image_size(const PageImage *image);

void page_image_snapshot(const PageImage *image, GtkSnapshot *snapshot,
    const ViewportRect *rect, ViewportSize view_size, double device_scale,
    gboolean inverted);

/*
 * Moves one more tile to the GPU, so that no later frame has to upload it.
 * Returns FALSE if it moved none.
 */
gboolean page_image_upload_tile(PageImage *image, GskRenderer *gsk);
