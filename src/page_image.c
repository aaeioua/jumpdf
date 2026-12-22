#include "page_image.h"

#include <math.h>

/*
 * GTK uploads a whole texture in the first frame that shows any of it, so
 * small tiles keep that frame short. In pixels.
 */
#define TILE_WIDTH 1024
#define TILE_HEIGHT 256
/*
 * Each tile on the GPU can hold a file descriptor open, and a process may
 * have only 1024 by default
 */
#define MAX_GPU_TILES 512

struct PageImage {
    int width;
    int height;
    int n_columns;
    int n_tiles;
    GdkTexture **tiles;
    int n_uploaded_tiles;
    cairo_surface_t *surface_until_upload;
};

static int total_uploaded_tiles = 0;
/* GTK gave a tile back in main memory instead of on the GPU */
static gboolean gpu_refused = FALSE;
static gboolean software_drawn = FALSE;

static cairo_rectangle_int_t tile_area(const PageImage *image, int tile);
static GdkTexture *texture_new(cairo_surface_t *surface,
    const cairo_rectangle_int_t *area);
static graphene_rect_t area_bounds(const PageImage *image,
    const cairo_rectangle_int_t *area, const ViewportRect *rect,
    double device_scale);
static double tile_edge(double start, double length, int pixel, int n_pixels,
    double device_scale);
static void append_inverted(GtkSnapshot *snapshot, GdkTexture *tile,
    const graphene_rect_t *bounds);
static void append_surface(GtkSnapshot *snapshot, cairo_surface_t *surface,
    const graphene_rect_t *bounds, gboolean inverted);

PageImage *page_image_new(cairo_surface_t *surface)
{
    g_assert(g_main_context_is_owner(NULL));

    PageImage *image = g_new0(PageImage, 1);

    image->width = cairo_image_surface_get_width(surface);
    image->height = cairo_image_surface_get_height(surface);
    image->n_columns = (image->width + TILE_WIDTH - 1) / TILE_WIDTH;
    image->n_tiles = image->n_columns *
        ((image->height + TILE_HEIGHT - 1) / TILE_HEIGHT);
    image->tiles = g_new(GdkTexture *, image->n_tiles);
    for (int i = 0; i < image->n_tiles; i++) {
        const cairo_rectangle_int_t area = tile_area(image, i);
        image->tiles[i] = texture_new(surface, &area);
    }
    image->surface_until_upload = surface;

    return image;
}

void page_image_free(PageImage *image)
{
    g_assert(g_main_context_is_owner(NULL));

    total_uploaded_tiles -= image->n_uploaded_tiles;
    for (int i = 0; i < image->n_tiles; i++) {
        g_object_unref(image->tiles[i]);
    }
    g_free(image->tiles);
    g_clear_pointer(&image->surface_until_upload, cairo_surface_destroy);
    g_free(image);
}

ViewportSize page_image_size(const PageImage *image)
{
    return (ViewportSize){ .width = image->width, .height = image->height };
}

void page_image_snapshot(const PageImage *image, GtkSnapshot *snapshot,
    const ViewportRect *rect, ViewportSize view_size, double device_scale,
    gboolean inverted)
{
    g_assert(g_main_context_is_owner(NULL));

    if (software_drawn && image->surface_until_upload != NULL) {
        const cairo_rectangle_int_t whole = { 0, 0, image->width,
            image->height };
        const graphene_rect_t bounds = area_bounds(image, &whole, rect,
            device_scale);

        append_surface(snapshot, image->surface_until_upload, &bounds,
            inverted);
        return;
    }

    for (int i = 0; i < image->n_tiles; i++) {
        const cairo_rectangle_int_t area = tile_area(image, i);
        const graphene_rect_t bounds = area_bounds(image, &area, rect,
            device_scale);

        if (bounds.origin.x + bounds.size.width <= 0 ||
            bounds.origin.x >= view_size.width ||
            bounds.origin.y + bounds.size.height <= 0 ||
            bounds.origin.y >= view_size.height) {
            continue;
        }

        if (inverted) {
            append_inverted(snapshot, image->tiles[i], &bounds);
        } else {
            gtk_snapshot_append_texture(snapshot, image->tiles[i], &bounds);
        }
    }
}

gboolean page_image_upload_tile(PageImage *image, GskRenderer *gsk)
{
    g_assert(g_main_context_is_owner(NULL));

    software_drawn = GSK_IS_CAIRO_RENDERER(gsk);
    if (software_drawn || gpu_refused ||
        image->n_uploaded_tiles == image->n_tiles ||
        total_uploaded_tiles >= MAX_GPU_TILES) {
        return FALSE;
    }

    GdkTexture **tile = &image->tiles[image->n_uploaded_tiles];
    GskRenderNode *node = gsk_texture_node_new(*tile,
        &GRAPHENE_RECT_INIT(0, 0, gdk_texture_get_width(*tile),
            gdk_texture_get_height(*tile)));
    GdkTexture *uploaded = gsk_renderer_render_texture(gsk, node, NULL);
    gsk_render_node_unref(node);

    if (uploaded == NULL || GDK_IS_MEMORY_TEXTURE(uploaded)) {
        g_clear_object(&uploaded);
        gpu_refused = TRUE;
        return FALSE;
    }

    g_object_unref(*tile);
    *tile = uploaded;
    image->n_uploaded_tiles++;
    total_uploaded_tiles++;
    g_clear_pointer(&image->surface_until_upload, cairo_surface_destroy);

    return TRUE;
}

static cairo_rectangle_int_t tile_area(const PageImage *image, int tile)
{
    const int x = tile % image->n_columns * TILE_WIDTH;
    const int y = tile / image->n_columns * TILE_HEIGHT;

    return (cairo_rectangle_int_t){
        .x = x,
        .y = y,
        .width = MIN(TILE_WIDTH, image->width - x),
        .height = MIN(TILE_HEIGHT, image->height - y),
    };
}

static GdkTexture *texture_new(cairo_surface_t *surface,
    const cairo_rectangle_int_t *area)
{
    const gsize stride = cairo_image_surface_get_stride(surface);
    const gsize pixel = sizeof(guint32);
    GBytes *bytes = g_bytes_new_with_free_func(
        cairo_image_surface_get_data(surface) + area->y * stride +
            area->x * pixel,
        (area->height - 1) * stride + area->width * pixel,
        (GDestroyNotify)cairo_surface_destroy,
        cairo_surface_reference(surface));
    GdkTexture *texture = gdk_memory_texture_new(area->width, area->height,
        GDK_MEMORY_DEFAULT, bytes, stride);

    g_bytes_unref(bytes);

    return texture;
}

static graphene_rect_t area_bounds(const PageImage *image,
    const cairo_rectangle_int_t *area, const ViewportRect *rect,
    double device_scale)
{
    const double left = tile_edge(rect->x, rect->width, area->x,
        image->width, device_scale);
    const double right = tile_edge(rect->x, rect->width,
        area->x + area->width, image->width, device_scale);
    const double top = tile_edge(rect->y, rect->height, area->y,
        image->height, device_scale);
    const double bottom = tile_edge(rect->y, rect->height,
        area->y + area->height, image->height, device_scale);

    return GRAPHENE_RECT_INIT(left, top, right - left, bottom - top);
}

/*
 * Where the edge before `pixel` is drawn when `n_pixels` fill `length` from
 * `start`: a whole number of device pixels from the view's corner, so that no
 * seam shows between tiles
 */
static double tile_edge(double start, double length, int pixel, int n_pixels,
    double device_scale)
{
    const double edge = start + length * pixel / n_pixels;

    return round(edge * device_scale) / device_scale;
}

static void append_inverted(GtkSnapshot *snapshot, GdkTexture *tile,
    const graphene_rect_t *bounds)
{
    graphene_matrix_t matrix;
    graphene_vec4_t offset;

    graphene_matrix_init_scale(&matrix, -1, -1, -1);
    graphene_vec4_init(&offset, 1, 1, 1, 0);
    gtk_snapshot_push_color_matrix(snapshot, &matrix, &offset);
    gtk_snapshot_append_texture(snapshot, tile, bounds);
    gtk_snapshot_pop(snapshot);
}

static void append_surface(GtkSnapshot *snapshot, cairo_surface_t *surface,
    const graphene_rect_t *bounds, gboolean inverted)
{
    cairo_t *cr = gtk_snapshot_append_cairo(snapshot, bounds);

    cairo_save(cr);
    cairo_translate(cr, bounds->origin.x, bounds->origin.y);
    cairo_scale(cr,
        bounds->size.width / cairo_image_surface_get_width(surface),
        bounds->size.height / cairo_image_surface_get_height(surface));
    cairo_set_source_surface(cr, surface, 0, 0);
    cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
    cairo_paint(cr);
    cairo_restore(cr);

    if (inverted) {
        cairo_set_operator(cr, CAIRO_OPERATOR_DIFFERENCE);
        cairo_set_source_rgb(cr, 1, 1, 1);
        cairo_paint(cr);
    }

    cairo_destroy(cr);
}
