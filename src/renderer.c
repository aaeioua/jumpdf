#include "renderer.h"

#include <math.h>

#include "document_version.h"
#include "search.h"
#include "viewport.h"

#define SCALE_EPSILON 1e-6
#define PREFETCH_PAGES 1
#define LINK_NUMBER_FONT_SIZE 12
#define RENDERER_MAX_PAGE_AREA (1 << 25)

/* A scale of 0 means none, since real scales are > 0 */
typedef struct {
    double scale;
    double device_scale;
} RenderScale;

typedef struct {
    GMutex mutex;
    /* The last render published, at surface_scale; NULL if none */
    cairo_surface_t *surface;
    /*
     * None for a surface taken from another renderer's version of the
     * document, which is old at every scale
     */
    RenderScale surface_scale;
    /* None while the page is not wanted */
    RenderScale wanted_scale;
    RenderScale failed_scale;
    /* Bumped when the page stops being wanted, to ignore running renders */
    guint64 generation;
    gboolean in_progress;
} RendererPageState;

/* What one draw paints */
typedef struct {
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
    int page_count;
    /* The pages the last draw wanted; -1 before the first */
    int last_wanted_from;
    int last_wanted_to;
};

static void renderer_want_pages(Renderer *renderer, int wanted_from,
    int wanted_to, RenderScale scale);
static RenderScale renderer_page_scale(const Renderer *renderer, int page,
    RenderScale scale);
static void renderer_drop_page(RendererPageState *page_state);
static gboolean renderer_draw_page(Renderer *renderer, cairo_t *cr,
    const RendererFrame *frame, int page_idx);
static void draw_page_surface(cairo_t *cr, const ViewportRect *rect,
    cairo_surface_t *surface, gboolean current);
static void renderer_draw_highlights(cairo_t *cr, const ViewportRect *rect,
    double scale, const PageRect *rects, guint n_rects);
static void renderer_draw_link_numbers(cairo_t *cr, const Viewport *viewport,
    const GArray *link_numbers);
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
static void draw_loading_page(cairo_t *cr, const ViewportRect *rect,
    const char *text);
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
        g_clear_pointer(&page_state->surface, cairo_surface_destroy);
        g_mutex_clear(&page_state->mutex);
    }
    g_free(renderer->page_states);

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
        RendererPageState *to_state = &to->page_states[i];

        g_mutex_lock(&from_state->mutex);
        cairo_surface_t *surface = g_steal_pointer(&from_state->surface);
        from_state->surface_scale = (RenderScale){0};
        g_mutex_unlock(&from_state->mutex);

        g_mutex_lock(&to_state->mutex);
        to_state->surface = surface;
        to_state->surface_scale = (RenderScale){0};
        g_mutex_unlock(&to_state->mutex);
    }

    /* So `to`'s first draw drops the taken pages it doesn't want */
    to->last_wanted_from = from->last_wanted_from;
    to->last_wanted_to = last;
}

gboolean renderer_draw(Renderer *renderer, cairo_t *cr,
    const Viewport *viewport, const ViewerCursor *mark, Search *search,
    const GArray *link_numbers)
{
    const RendererFrame frame = {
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

    if (mark->dark_mode) {
        cairo_set_source_rgb(cr, 1.0, 1.0, 1.0);
        cairo_paint(cr);
    }

    for (int i = layout.from; i <= layout.to; i++) {
        settled &= renderer_draw_page(renderer, cr, &frame, i);
    }

    if (link_numbers != NULL) {
        renderer_draw_link_numbers(cr, viewport, link_numbers);
    }

    if (mark->dark_mode) {
        cairo_set_operator(cr, CAIRO_OPERATOR_DIFFERENCE);
        cairo_set_source_rgb(cr, 1.0, 1.0, 1.0);
        cairo_paint(cr);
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
                renderer_drop_page(&renderer->page_states[i]);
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

static void renderer_drop_page(RendererPageState *page_state)
{
    g_mutex_lock(&page_state->mutex);
    page_state->generation++;
    page_state->wanted_scale = (RenderScale){0};
    page_state->failed_scale = (RenderScale){0};
    g_clear_pointer(&page_state->surface, cairo_surface_destroy);
    page_state->surface_scale = (RenderScale){0};
    g_mutex_unlock(&page_state->mutex);
}

/* Paints the page and returns whether it was settled when painted */
static gboolean renderer_draw_page(Renderer *renderer, cairo_t *cr,
    const RendererFrame *frame, int page_idx)
{
    const ViewportLayout *layout = &frame->layout;
    const ViewportRect rect = viewport_layout_page_rect(frame->viewport,
        layout, page_idx);

    const PageRect *matches;
    guint n_matches;
    const gboolean scanned = search_page_matches(frame->search, page_idx,
        &matches, &n_matches);

    RendererPageState *page_state = &renderer->page_states[page_idx];
    g_mutex_lock(&page_state->mutex);
    const gboolean has_surface = page_state->surface != NULL;
    const gboolean failed = renderer_failed_locked(page_state);
    const gboolean settled = renderer_page_settled_locked(page_state);
    if (has_surface) {
        draw_page_surface(cr, &rect, page_state->surface,
            scales_equal(page_state->surface_scale,
                page_state->wanted_scale));
    }
    g_mutex_unlock(&page_state->mutex);

    if (!has_surface) {
        draw_loading_page(cr, &rect, failed ? "Can't render" : "Loading...");
    } else if (scanned) {
        renderer_draw_highlights(cr, &rect, layout->scale, matches,
            n_matches);
    }

    if (page_idx > 0 && !frame->mark->slide_mode) {
        /* Draw page separator */
        cairo_save(cr);
        cairo_set_source_rgb(cr, 0.0, 0.0, 0.0);
        cairo_set_line_width(cr, 1.0);
        cairo_move_to(cr, rect.x, rect.y);
        cairo_rel_line_to(cr, rect.width, 0);
        cairo_stroke(cr);
        cairo_restore(cr);
    }

    return settled;
}

/*
 * A `current` surface was rendered at the scale its page wants; any other is
 * scaled to fill `rect`
 */
static void draw_page_surface(cairo_t *cr, const ViewportRect *rect,
    cairo_surface_t *surface, gboolean current)
{
    if (current) {
        cairo_set_source_surface(cr, surface, rect->x, rect->y);
        cairo_paint(cr);
        return;
    }

    double device_x, device_y;
    cairo_surface_get_device_scale(surface, &device_x, &device_y);
    const double width = cairo_image_surface_get_width(surface) / device_x;
    const double height = cairo_image_surface_get_height(surface) / device_y;

    cairo_save(cr);
    cairo_rectangle(cr, rect->x, rect->y, rect->width, rect->height);
    cairo_clip(cr);
    cairo_translate(cr, rect->x, rect->y);
    cairo_scale(cr, rect->width / width, rect->height / height);
    cairo_set_source_surface(cr, surface, 0, 0);
    cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
    cairo_paint(cr);
    cairo_restore(cr);
}

static void renderer_draw_highlights(cairo_t *cr, const ViewportRect *rect,
    double scale, const PageRect *rects, guint n_rects)
{
    if (n_rects == 0) {
        return;
    }

    cairo_save(cr);
    cairo_set_source_rgba(cr, 0.0, 1.0, 0.0, 0.5);
    for (guint i = 0; i < n_rects; i++) {
        const PageRect *r = &rects[i];
        cairo_rectangle(cr, rect->x + r->x1 * scale, rect->y + r->y1 * scale,
            (r->x2 - r->x1) * scale, (r->y2 - r->y1) * scale);
        cairo_fill(cr);
    }
    cairo_restore(cr);
}

static void renderer_draw_link_numbers(cairo_t *cr, const Viewport *viewport,
    const GArray *link_numbers)
{
    const ViewportSize view = viewport_get_view_size(viewport);

    cairo_save(cr);
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL,
        CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, LINK_NUMBER_FONT_SIZE);
    cairo_set_line_width(cr, 2.0);

    for (guint i = 0; i < link_numbers->len; i++) {
        const RendererLinkNumber *label = &g_array_index(link_numbers,
            RendererLinkNumber, i);
        char text[16];
        cairo_text_extents_t extents;

        g_snprintf(text, sizeof(text), "%u", label->number);
        cairo_text_extents(cr, text, &extents);

        double x = MIN(label->x, view.width - extents.width);
        double y = MIN(label->y, view.height - extents.height);
        x = MAX(x, 0);
        y = MAX(y, 0);

        cairo_move_to(cr, x - extents.x_bearing, y - extents.y_bearing);
        cairo_text_path(cr, text);
        cairo_set_source_rgb(cr, 0.0, 0.0, 0.0);
        cairo_stroke_preserve(cr);
        cairo_set_source_rgb(cr, 1.0, 0.0, 0.0);
        cairo_fill(cr);
    }

    cairo_restore(cr);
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
    return (page_state->surface != NULL &&
        scales_equal(page_state->surface_scale, page_state->wanted_scale)) ||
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
    if (page_surface != NULL) {
        cairo_surface_set_device_scale(page_surface, scale.device_scale,
            scale.device_scale);
    }

    gboolean changed = FALSE;
    RenderJob *retry_job = NULL;
    g_mutex_lock(&page_state->mutex);
    page_state->in_progress = FALSE;
    if (wanted && render_job_current_locked(job)) {
        if (page_surface != NULL) {
            g_clear_pointer(&page_state->surface, cairo_surface_destroy);
            page_state->surface = g_steal_pointer(&page_surface);
            page_state->surface_scale = scale;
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

static void draw_loading_page(cairo_t *cr, const ViewportRect *rect,
    const char *text)
{
    cairo_save(cr);
    cairo_rectangle(cr, rect->x, rect->y, rect->width, rect->height);
    cairo_clip(cr);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_paint(cr);

    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL,
        CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, 32);

    cairo_text_extents_t extents;
    cairo_text_extents(cr, text, &extents);
    cairo_move_to(cr,
        rect->x + (rect->width - extents.width) / 2 - extents.x_bearing,
        rect->y + (rect->height - extents.height) / 2 - extents.y_bearing);
    cairo_show_text(cr, text);
    cairo_restore(cr);
}
