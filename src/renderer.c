#include "renderer.h"

#include <math.h>

#include "document_version.h"
#include "page_image.h"
#include "search.h"
#include "viewport.h"

#define SCALE_EPSILON 1e-6
#define PREFETCH_PAGES 1
#define PLACEHOLDER_FONT_SIZE 32
#define LINK_NUMBER_FONT_SIZE 12
#define LINK_NUMBER_OUTLINE 2
#define CAIRO_DEFAULT_MITER_LIMIT 10
#define RENDERER_MAX_PAGE_AREA (1 << 25)

/* A scale of 0 means none, since real scales are > 0 */
typedef struct {
    double scale;
    double device_scale;
} RenderScale;

typedef struct {
    GMutex mutex;
    cairo_surface_t *new_surface;
    RenderScale rendered_scale;
    /* None while the page is not wanted */
    RenderScale wanted_scale;
    RenderScale failed_scale;
    /* Bumped when the page stops being wanted, to ignore running renders */
    guint64 generation;
    gboolean in_progress;
} RendererPageState;

/* What one draw paints */
typedef struct {
    GtkSnapshot *snapshot;
    PangoContext *pango;
    const Viewport *viewport;
    const ViewerCursor *mark;
    Search *search;
    ViewportLayout layout;
} RendererFrame;

typedef struct {
    RendererPageState *page_state;
    DocumentVersion *version;
    int page;
    guint64 generation;
    RenderScale scale;
} RenderJob;

struct Renderer {
    DocumentVersion *version;
    RendererNotify notify;
    gpointer notify_data;
    GThreadPool *render_pool;
    GMutex pool_mutex;
    gint shutting_down;
    /* The idle source that gives the notice or 0 */
    guint notice_id;

    RendererPageState *page_states;
    PageImage **images;
    int page_count;
    /* The pages the last draw wanted; -1 before the first */
    int last_wanted_from;
    int last_wanted_to;
    int last_shown_from;
};

static const GdkRGBA black = { 0, 0, 0, 1 };
static const GdkRGBA white = { 1, 1, 1, 1 };
static const GdkRGBA red = { 1, 0, 0, 1 };
static const GdkRGBA highlight_green = { 0, 1, 0, 0.5 };

static void renderer_want_pages(Renderer *renderer, int wanted_from,
    int wanted_to, RenderScale scale);
static RenderScale renderer_page_scale(const Renderer *renderer, int page,
    RenderScale scale);
static void renderer_drop_page(Renderer *renderer, int page_idx);
static const PageImage *renderer_update_image(Renderer *renderer,
    int page_idx, cairo_surface_t *new_surface);
static gboolean renderer_draw_page(Renderer *renderer,
    const RendererFrame *frame, int page_idx);
static ViewportRect unscaled_image_rect(const ViewportRect *rect,
    const PageImage *image, double device_scale);
static void draw_highlights(const RendererFrame *frame,
    const ViewportRect *rect, const PageRect *rects, guint n_rects);
static void draw_link_numbers(const RendererFrame *frame,
    const GArray *link_numbers);
static gboolean renderer_upload_page_tile(Renderer *renderer, int page_idx,
    GskRenderer *gsk);
static gboolean renderer_request_page(Renderer *renderer, int page_idx);
static gboolean renderer_page_settled_locked(
    const RendererPageState *page_state);
static gboolean renderer_failed_locked(const RendererPageState *page_state);
static gboolean scales_equal(RenderScale left, RenderScale right);
static RenderJob *renderer_create_job_locked(RendererPageState *page_state,
    DocumentVersion *version, int page);
static void render_job_free(RenderJob *job);
static void renderer_push_job(Renderer *renderer, RenderJob *job);
static void render_page_async(gpointer data, gpointer user_data);
static gboolean render_job_current_locked(const RenderJob *job);
static void draw_placeholder(const RendererFrame *frame,
    const ViewportRect *rect, const char *text);
static PangoLayout *text_layout(const RendererFrame *frame, const char *text,
    int font_size, PangoRectangle *ink);
static void draw_rect(const RendererFrame *frame, const GdkRGBA *color,
    double x, double y, double width, double height);
static GdkRGBA shown_color(const RendererFrame *frame, const GdkRGBA *color);
static void renderer_schedule_notice(Renderer *renderer);
static gboolean renderer_give_notice(gpointer data);

Renderer *renderer_new(DocumentVersion *version, RendererNotify notify,
    gpointer user_data)
{
    Renderer *renderer = g_new0(Renderer, 1);
    renderer->version = version;
    renderer->notify = notify;
    renderer->notify_data = user_data;
    g_mutex_init(&renderer->pool_mutex);
    renderer->last_wanted_from = -1;
    renderer->last_wanted_to = -1;

    renderer->page_count = document_version_n_pages(version);
    renderer->page_states = g_new0(RendererPageState, renderer->page_count);
    renderer->images = g_new0(PageImage *, renderer->page_count);
    for (int i = 0; i < renderer->page_count; i++) {
        g_mutex_init(&renderer->page_states[i].mutex);
    }

    GError *error = NULL;
    renderer->render_pool = g_thread_pool_new(render_page_async, renderer,
        1, TRUE, &error);
    if (error != NULL) {
        g_warning("Failed to create render thread pool: %s", error->message);
        g_error_free(error);
        renderer->render_pool = NULL;
    }

    return renderer;
}

void renderer_destroy(Renderer *renderer)
{
    if (renderer == NULL) {
        return;
    }

    g_mutex_lock(&renderer->pool_mutex);
    g_atomic_int_set(&renderer->shutting_down, 1);
    GThreadPool *render_pool = renderer->render_pool;
    renderer->render_pool = NULL;
    g_mutex_unlock(&renderer->pool_mutex);

    if (render_pool != NULL) {
        g_thread_pool_free(render_pool, FALSE, TRUE);
    }

    if (renderer->notice_id != 0) {
        g_source_remove(renderer->notice_id);
        renderer->notice_id = 0;
    }

    for (int i = 0; i < renderer->page_count; i++) {
        RendererPageState *page_state = &renderer->page_states[i];
        g_clear_pointer(&page_state->new_surface, cairo_surface_destroy);
        g_mutex_clear(&page_state->mutex);
        g_clear_pointer(&renderer->images[i], page_image_free);
    }
    g_free(renderer->page_states);
    g_free(renderer->images);

    g_mutex_clear(&renderer->pool_mutex);
    g_free(renderer);
}

void renderer_take_surfaces(Renderer *to, Renderer *from)
{
    const int last = MIN(from->last_wanted_to, to->page_count - 1);

    g_assert(to->last_wanted_from == -1);

    if (from->last_wanted_from == -1 || from->last_wanted_from > last) {
        return;
    }

    for (int i = from->last_wanted_from; i <= last; i++) {
        RendererPageState *from_state = &from->page_states[i];

        g_mutex_lock(&from_state->mutex);
        cairo_surface_t *new_surface =
            g_steal_pointer(&from_state->new_surface);
        from_state->rendered_scale = (RenderScale){0};
        g_mutex_unlock(&from_state->mutex);

        renderer_update_image(from, i, new_surface);
        to->images[i] = g_steal_pointer(&from->images[i]);
    }

    /* So `to`'s first draw drops the taken pages it doesn't want */
    to->last_wanted_from = from->last_wanted_from;
    to->last_wanted_to = last;
}

gboolean renderer_draw(Renderer *renderer, GtkSnapshot *snapshot,
    PangoContext *pango, const Viewport *viewport, const ViewerCursor *mark,
    Search *search, const GArray *link_numbers)
{
    const RendererFrame frame = {
        .snapshot = snapshot,
        .pango = pango,
        .viewport = viewport,
        .mark = mark,
        .search = search,
        .layout = viewport_layout(viewport, mark),
    };
    const ViewportLayout layout = frame.layout;
    const int wanted_from = MAX(0, layout.from - PREFETCH_PAGES);
    const int wanted_to = MIN(renderer->page_count - 1,
        layout.to + PREFETCH_PAGES);
    const RenderScale scale = {
        .scale = layout.scale,
        .device_scale = viewport_get_device_scale(viewport),
    };
    gboolean settled = TRUE;

    renderer_want_pages(renderer, wanted_from, wanted_to, scale);

    renderer->last_shown_from = layout.from;

    if (mark->dark_mode) {
        const ViewportSize view = viewport_get_view_size(viewport);
        draw_rect(&frame, &white, 0, 0, view.width, view.height);
    }

    for (int i = layout.from; i <= layout.to; i++) {
        settled &= renderer_draw_page(renderer, &frame, i);
    }

    if (link_numbers != NULL) {
        draw_link_numbers(&frame, link_numbers);
    }

    for (int i = layout.from; i <= layout.to; i++) {
        settled &= renderer_request_page(renderer, i);
    }
    for (int i = layout.to + 1; i <= wanted_to; i++) {
        settled &= renderer_request_page(renderer, i);
    }
    for (int i = layout.from - 1; i >= wanted_from; i--) {
        settled &= renderer_request_page(renderer, i);
    }

    return settled;
}

gboolean renderer_upload_tile(Renderer *renderer, GskRenderer *gsk)
{
    if (renderer->last_wanted_from == -1) {
        return FALSE;
    }

    for (int i = renderer->last_shown_from; i <= renderer->last_wanted_to;
         i++) {
        if (renderer_upload_page_tile(renderer, i, gsk)) {
            return TRUE;
        }
    }
    for (int i = renderer->last_shown_from - 1;
         i >= renderer->last_wanted_from; i--) {
        if (renderer_upload_page_tile(renderer, i, gsk)) {
            return TRUE;
        }
    }

    return FALSE;
}

/*
 * Drops the pages the last draw wanted that this one doesn't, and makes
 * each page in [wanted_from, wanted_to] want `scale`
 */
static void renderer_want_pages(Renderer *renderer, int wanted_from,
    int wanted_to, RenderScale scale)
{
    if (renderer->last_wanted_from >= 0) {
        for (int i = renderer->last_wanted_from;
             i <= renderer->last_wanted_to; i++) {
            if (i < wanted_from || i > wanted_to) {
                renderer_drop_page(renderer, i);
            }
        }
    }
    renderer->last_wanted_from = wanted_from;
    renderer->last_wanted_to = wanted_to;

    for (int i = wanted_from; i <= wanted_to; i++) {
        RendererPageState *page_state = &renderer->page_states[i];
        const RenderScale page_scale = renderer_page_scale(renderer, i, scale);
        g_mutex_lock(&page_state->mutex);
        page_state->wanted_scale = page_scale;
        g_mutex_unlock(&page_state->mutex);
    }
}

static RenderScale renderer_page_scale(const Renderer *renderer, int page,
    RenderScale scale)
{
    double width, height;
    document_version_page_size(renderer->version, page, &width, &height);
    const double largest_side = scale.scale * MAX(width, height);
    const double area = scale.scale * width * scale.scale * height;

    if (largest_side * scale.device_scale > RENDERER_MAX_PAGE_PIXELS) {
        scale.device_scale = MIN(scale.device_scale,
            MAX(1.0, RENDERER_MAX_PAGE_PIXELS / largest_side));
    }
    if (area * scale.device_scale * scale.device_scale >
        RENDERER_MAX_PAGE_AREA) {
        scale.device_scale = sqrt(RENDERER_MAX_PAGE_AREA / area);
    }

    return scale;
}

static void renderer_drop_page(Renderer *renderer, int page_idx)
{
    RendererPageState *page_state = &renderer->page_states[page_idx];

    g_mutex_lock(&page_state->mutex);
    page_state->generation++;
    page_state->wanted_scale = (RenderScale){0};
    page_state->failed_scale = (RenderScale){0};
    page_state->rendered_scale = (RenderScale){0};
    g_clear_pointer(&page_state->new_surface, cairo_surface_destroy);
    g_mutex_unlock(&page_state->mutex);

    g_clear_pointer(&renderer->images[page_idx], page_image_free);
}

static const PageImage *renderer_update_image(Renderer *renderer,
    int page_idx, cairo_surface_t *new_surface)
{
    PageImage **image = &renderer->images[page_idx];

    if (new_surface != NULL) {
        g_clear_pointer(image, page_image_free);
        *image = page_image_new(new_surface);
    }

    return *image;
}

/* Paints the page and returns whether it was settled when painted */
static gboolean renderer_draw_page(Renderer *renderer,
    const RendererFrame *frame, int page_idx)
{
    const ViewportRect rect = viewport_layout_page_rect(frame->viewport,
        &frame->layout, page_idx);

    const PageRect *matches;
    guint n_matches;
    const gboolean scanned = search_page_matches(frame->search, page_idx,
        &matches, &n_matches);

    RendererPageState *page_state = &renderer->page_states[page_idx];
    g_mutex_lock(&page_state->mutex);
    cairo_surface_t *new_surface = g_steal_pointer(&page_state->new_surface);
    const gboolean failed = renderer_failed_locked(page_state);
    const gboolean settled = renderer_page_settled_locked(page_state);
    const RenderScale scale = page_state->rendered_scale;
    const gboolean sharp = scales_equal(scale, page_state->wanted_scale);
    g_mutex_unlock(&page_state->mutex);

    const PageImage *image = renderer_update_image(renderer, page_idx,
        new_surface);
    if (image == NULL) {
        draw_placeholder(frame, &rect, failed ? "Can't render" : "Loading...");
    } else {
        const ViewportRect image_rect = sharp
            ? unscaled_image_rect(&rect, image, scale.device_scale) : rect;
        page_image_snapshot(image, frame->snapshot, &image_rect,
            viewport_get_view_size(frame->viewport),
            viewport_get_device_scale(frame->viewport),
            frame->mark->dark_mode);
        if (scanned) {
            draw_highlights(frame, &rect, matches, n_matches);
        }
    }

    if (page_idx > 0 && !frame->mark->slide_mode) {
        /* Draw page separator */
        draw_rect(frame, &black, rect.x, rect.y - 0.5, rect.width, 1);
    }

    return settled;
}

static ViewportRect unscaled_image_rect(const ViewportRect *rect,
    const PageImage *image, double device_scale)
{
    const ViewportSize size = page_image_size(image);

    return (ViewportRect){
        .x = rect->x,
        .y = rect->y,
        .width = size.width / device_scale,
        .height = size.height / device_scale,
    };
}

static void draw_highlights(const RendererFrame *frame,
    const ViewportRect *rect, const PageRect *rects, guint n_rects)
{
    const double scale = frame->layout.scale;

    for (guint i = 0; i < n_rects; i++) {
        const PageRect *r = &rects[i];
        draw_rect(frame, &highlight_green, rect->x + r->x1 * scale,
            rect->y + r->y1 * scale, (r->x2 - r->x1) * scale,
            (r->y2 - r->y1) * scale);
    }
}

static void draw_link_numbers(const RendererFrame *frame,
    const GArray *link_numbers)
{
    const ViewportSize view = viewport_get_view_size(frame->viewport);
    const GdkRGBA outline = shown_color(frame, &black);
    const GdkRGBA fill = shown_color(frame, &red);
    const double miter_reach = LINK_NUMBER_OUTLINE / 2.0 *
        CAIRO_DEFAULT_MITER_LIMIT;

    for (guint i = 0; i < link_numbers->len; i++) {
        const RendererLinkNumber *label = &g_array_index(link_numbers,
            RendererLinkNumber, i);
        char text[16];
        PangoRectangle ink;

        g_snprintf(text, sizeof(text), "%u", label->number);
        PangoLayout *layout = text_layout(frame, text, LINK_NUMBER_FONT_SIZE,
            &ink);
        const double x = MAX(MIN(label->x, view.width - ink.width), 0);
        const double y = MAX(MIN(label->y, view.height - ink.height), 0);

        cairo_t *cr = gtk_snapshot_append_cairo(frame->snapshot,
            &GRAPHENE_RECT_INIT(x - miter_reach, y - miter_reach,
                ink.width + 2 * miter_reach, ink.height + 2 * miter_reach));
        cairo_move_to(cr, x - ink.x, y - ink.y);
        pango_cairo_layout_path(cr, layout);
        cairo_set_line_width(cr, LINK_NUMBER_OUTLINE);
        gdk_cairo_set_source_rgba(cr, &outline);
        cairo_stroke_preserve(cr);
        gdk_cairo_set_source_rgba(cr, &fill);
        cairo_fill(cr);
        cairo_destroy(cr);
        g_object_unref(layout);
    }
}

static gboolean renderer_upload_page_tile(Renderer *renderer, int page_idx,
    GskRenderer *gsk)
{
    RendererPageState *page_state = &renderer->page_states[page_idx];

    g_mutex_lock(&page_state->mutex);
    cairo_surface_t *new_surface = g_steal_pointer(&page_state->new_surface);
    const gboolean settled = renderer_page_settled_locked(page_state);
    g_mutex_unlock(&page_state->mutex);

    renderer_update_image(renderer, page_idx, new_surface);

    return settled && renderer->images[page_idx] != NULL &&
        page_image_upload_tile(renderer->images[page_idx], gsk);
}

/*
 * Requests a render of a wanted page that needs one and returns whether
 * the page was settled
 */
static gboolean renderer_request_page(Renderer *renderer, int page_idx)
{
    RendererPageState *page_state = &renderer->page_states[page_idx];
    RenderJob *job = NULL;

    g_mutex_lock(&page_state->mutex);
    const gboolean settled = renderer_page_settled_locked(page_state);
    if (!settled && !page_state->in_progress) {
        job = renderer_create_job_locked(page_state, renderer->version,
            page_idx);
    }
    g_mutex_unlock(&page_state->mutex);

    if (job != NULL) {
        renderer_push_job(renderer, job);
    }

    return settled;
}

/*
 * Rendered at the scale it wants, or failed at it: no render at that scale
 * is needed
 */
static gboolean renderer_page_settled_locked(
    const RendererPageState *page_state)
{
    return (page_state->rendered_scale.scale > 0 &&
        scales_equal(page_state->rendered_scale, page_state->wanted_scale)) ||
        renderer_failed_locked(page_state);
}

/* Failed at the scale it wants */
static gboolean renderer_failed_locked(const RendererPageState *page_state)
{
    return page_state->failed_scale.scale > 0 &&
        scales_equal(page_state->failed_scale, page_state->wanted_scale);
}

static gboolean scales_equal(RenderScale left, RenderScale right)
{
    return fabs(left.scale - right.scale) < SCALE_EPSILON &&
        fabs(left.device_scale - right.device_scale) < SCALE_EPSILON;
}

/* A render of the page at the scale it wants; marks the render running */
static RenderJob *renderer_create_job_locked(RendererPageState *page_state,
    DocumentVersion *version, int page)
{
    RenderJob *job = g_new0(RenderJob, 1);

    job->page_state = page_state;
    job->version = version;
    job->page = page;
    job->generation = page_state->generation;
    job->scale = page_state->wanted_scale;
    page_state->in_progress = TRUE;

    return job;
}

static void renderer_push_job(Renderer *renderer, RenderJob *job)
{
    gboolean run_inline = FALSE;
    GError *error = NULL;

    g_mutex_lock(&renderer->pool_mutex);
    if (g_atomic_int_get(&renderer->shutting_down)) {
        g_mutex_unlock(&renderer->pool_mutex);
        g_mutex_lock(&job->page_state->mutex);
        job->page_state->in_progress = FALSE;
        g_mutex_unlock(&job->page_state->mutex);
        render_job_free(job);
        return;
    }

    if (renderer->render_pool == NULL) {
        run_inline = TRUE;
    } else if (!g_thread_pool_push(renderer->render_pool, job, &error)) {
        g_warning("Failed to push render task to thread pool: %s",
            error != NULL ? error->message : "unknown error");
        g_clear_error(&error);
        run_inline = TRUE;
    }
    g_mutex_unlock(&renderer->pool_mutex);

    if (run_inline) {
        render_page_async(job, renderer);
    }
}

static void render_page_async(gpointer data, gpointer user_data)
{
    RenderJob *job = data;
    Renderer *renderer = user_data;
    RendererPageState *page_state = job->page_state;
    const RenderScale scale = job->scale;
    cairo_surface_t *page_surface = NULL;

    g_mutex_lock(&page_state->mutex);
    const gboolean wanted = !g_atomic_int_get(&renderer->shutting_down) &&
        render_job_current_locked(job);
    g_mutex_unlock(&page_state->mutex);

    if (wanted) {
        page_surface = document_version_render(job->version, job->page,
            scale.scale * scale.device_scale);
    }

    gboolean changed = FALSE;
    RenderJob *retry_job = NULL;
    g_mutex_lock(&page_state->mutex);
    page_state->in_progress = FALSE;
    if (wanted && render_job_current_locked(job)) {
        if (page_surface != NULL) {
            g_clear_pointer(&page_state->new_surface, cairo_surface_destroy);
            page_state->new_surface = g_steal_pointer(&page_surface);
            page_state->rendered_scale = scale;
        } else {
            page_state->failed_scale = scale;
        }
        changed = TRUE;
    } else if (!g_atomic_int_get(&renderer->shutting_down) &&
        page_state->wanted_scale.scale > 0 &&
        !renderer_page_settled_locked(page_state)) {
        /* Its draw skipped the page while this render ran */
        retry_job = renderer_create_job_locked(page_state, job->version,
            job->page);
    }
    g_mutex_unlock(&page_state->mutex);

    if (page_surface != NULL) {
        cairo_surface_destroy(page_surface);
    }
    if (changed) {
        renderer_schedule_notice(renderer);
    }

    render_job_free(job);

    if (retry_job != NULL) {
        renderer_push_job(renderer, retry_job);
    }
}

/* The job's page still wants a render at the job's scale */
static gboolean render_job_current_locked(const RenderJob *job)
{
    const RendererPageState *page_state = job->page_state;

    return page_state->generation == job->generation &&
        scales_equal(page_state->wanted_scale, job->scale);
}

static void render_job_free(RenderJob *job)
{
    g_free(job);
}

/*
 * Called wherever a render ends. Adds the idle source that gives the
 * notice, unless one is pending already.
 */
static void renderer_schedule_notice(Renderer *renderer)
{
    g_mutex_lock(&renderer->pool_mutex);
    if (!g_atomic_int_get(&renderer->shutting_down) &&
        renderer->notice_id == 0) {
        renderer->notice_id = g_idle_add_full(G_PRIORITY_DEFAULT_IDLE,
            renderer_give_notice, renderer, NULL);
    }
    g_mutex_unlock(&renderer->pool_mutex);
}

static gboolean renderer_give_notice(gpointer data)
{
    Renderer *renderer = data;

    g_mutex_lock(&renderer->pool_mutex);
    renderer->notice_id = 0;
    g_mutex_unlock(&renderer->pool_mutex);

    if (renderer->notify != NULL) {
        renderer->notify(renderer->notify_data);
    }

    return G_SOURCE_REMOVE;
}

static void draw_placeholder(const RendererFrame *frame,
    const ViewportRect *rect, const char *text)
{
    const GdkRGBA color = shown_color(frame, &black);
    PangoRectangle ink;
    PangoLayout *layout = text_layout(frame, text, PLACEHOLDER_FONT_SIZE,
        &ink);

    gtk_snapshot_push_clip(frame->snapshot,
        &GRAPHENE_RECT_INIT(rect->x, rect->y, rect->width, rect->height));
    draw_rect(frame, &white, rect->x, rect->y, rect->width, rect->height);
    gtk_snapshot_save(frame->snapshot);
    gtk_snapshot_translate(frame->snapshot, &GRAPHENE_POINT_INIT(
        rect->x + (rect->width - ink.width) / 2 - ink.x,
        rect->y + (rect->height - ink.height) / 2 - ink.y));
    gtk_snapshot_append_layout(frame->snapshot, layout, &color);
    gtk_snapshot_restore(frame->snapshot);
    gtk_snapshot_pop(frame->snapshot);
    g_object_unref(layout);
}

static PangoLayout *text_layout(const RendererFrame *frame, const char *text,
    int font_size, PangoRectangle *ink)
{
    PangoLayout *layout = pango_layout_new(frame->pango);
    PangoFontDescription *font = pango_font_description_from_string("Sans");

    pango_font_description_set_absolute_size(font, font_size * PANGO_SCALE);
    pango_layout_set_font_description(layout, font);
    pango_font_description_free(font);
    pango_layout_set_text(layout, text, -1);
    pango_layout_get_pixel_extents(layout, ink, NULL);

    return layout;
}

static void draw_rect(const RendererFrame *frame, const GdkRGBA *color,
    double x, double y, double width, double height)
{
    const GdkRGBA shown = shown_color(frame, color);

    gtk_snapshot_append_color(frame->snapshot, &shown,
        &GRAPHENE_RECT_INIT(x, y, width, height));
}

static GdkRGBA shown_color(const RendererFrame *frame, const GdkRGBA *color)
{
    if (!frame->mark->dark_mode) {
        return *color;
    }

    return (GdkRGBA){ 1 - color->red, 1 - color->green, 1 - color->blue,
        color->alpha };
}
