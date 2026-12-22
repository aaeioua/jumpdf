#define _GNU_SOURCE
#include <math.h>
#include <stdio.h>
#include <gtk/gtk.h>
#include <stdbool.h>

#include "window.h"
#include "project_config.h"
#include "utils.h"
#include "app.h"
#include "config.h"
#include "viewer.h"
#include "statusline.h"
#include "outline_panel.h"

static void window_build_for_viewer(Window *win, const char *title);
static void window_apply(Window *win, ViewerChanges changes);
static void window_on_viewer_changed(ViewerChanges changes,
    gpointer user_data);
static void window_handle_request(Window *win, ViewerRequest request,
    unsigned int group);
static void window_toggle_fullscreen(Window *win);
static void window_show_search_dialog(Window *win);
static void window_show_help_dialog(Window *win);
static void window_on_outline_activated(PageTarget target,
    gpointer user_data);

static gboolean on_key_pressed(GtkWidget *user_data, guint keyval,
                               guint keycode, GdkModifierType state,
                               GtkEventControllerKey *event_controller);
static void on_scroll(GtkEventControllerScroll *controller, double dx,
                      double dy, gpointer user_data);
static void on_scroll_begin(GtkEventControllerScroll *controller,
                            gpointer user_data);
static void on_scroll_end(GtkEventControllerScroll *controller,
                          gpointer user_data);
static void on_resize(GtkDrawingArea *area, int width, int height,
                      gpointer user_data);
static void on_view_realize(GtkWidget *view, gpointer user_data);
static void on_scale_changed(GdkSurface *surface, GParamSpec *pspec,
                             gpointer user_data);
static GType page_view_get_type(void);
static void snap_to_device_pixel(GtkWidget *widget, GtkSnapshot *snapshot);
static gboolean window_upload_tile(gpointer user_data);
static void on_search_entry_activate(GtkEntry *entry, gpointer user_data);
static gboolean on_search_window_key_press(GtkEventControllerKey *controller, guint keyval, guint keycode, GdkModifierType state, gpointer user_data);

typedef GtkDrawingArea PageView;
typedef GtkDrawingAreaClass PageViewClass;

struct _Window {
    // TODO: Breakdown into separate structs
    GtkApplicationWindow parent;

    GtkEventController *event_controller;
    GtkEventController *scroll_controller;

    GtkWidget *main_container;

    GtkWidget *view_box;
    GtkWidget *view;

    Statusline *statusline;

    OutlinePanel *outline_panel;

    GtkWidget *search_window;
    GtkWidget *search_box;
    GtkWidget *search_entry;
    GtkEventController *search_event_controller;

    App *app;
    OpenDocuments *documents;
    Viewer *viewer;
    guint upload_idle_id;
};

G_DEFINE_TYPE(Window, window, GTK_TYPE_APPLICATION_WINDOW)
G_DEFINE_TYPE(PageView, page_view, GTK_TYPE_DRAWING_AREA)

static void window_init(Window *win)
{
    win->viewer = NULL;
    win->outline_panel = NULL;

    win->event_controller = gtk_event_controller_key_new();
    g_signal_connect_object(win->event_controller, "key-pressed",
        G_CALLBACK(on_key_pressed), win, G_CONNECT_SWAPPED);
    gtk_widget_add_controller(GTK_WIDGET(win), win->event_controller);

    win->scroll_controller =
        gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES);
    g_signal_connect(win->scroll_controller, "scroll", G_CALLBACK(on_scroll),
        win);
    g_signal_connect(win->scroll_controller, "scroll-begin",
        G_CALLBACK(on_scroll_begin), win);
    g_signal_connect(win->scroll_controller, "scroll-end",
        G_CALLBACK(on_scroll_end), win);
    gtk_widget_add_controller(GTK_WIDGET(win),
        GTK_EVENT_CONTROLLER(win->scroll_controller));

    win->view = g_object_new(page_view_get_type(), NULL);
    gtk_widget_set_hexpand(win->view, TRUE);
    gtk_widget_set_vexpand(win->view, TRUE);
    g_signal_connect(win->view, "resize", G_CALLBACK(on_resize), win);
    g_signal_connect(win->view, "realize", G_CALLBACK(on_view_realize), win);

    win->statusline = statusline_new(&g_config->statusline);

    win->view_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_hexpand(win->view_box, TRUE);
    gtk_widget_set_vexpand(win->view_box, TRUE);
    gtk_box_append(GTK_BOX(win->view_box), win->view);
    gtk_box_append(GTK_BOX(win->view_box), GTK_WIDGET(win->statusline));

    win->search_window = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(win->search_window), "Search");
    gtk_window_set_modal(GTK_WINDOW(win->search_window), TRUE);
    gtk_window_set_transient_for(GTK_WINDOW(win->search_window), GTK_WINDOW(win));
    gtk_window_set_hide_on_close(GTK_WINDOW(win->search_window), TRUE);

    win->search_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 5);
    gtk_window_set_child(GTK_WINDOW(win->search_window), win->search_box);

    win->search_entry = gtk_entry_new();
    gtk_box_append(GTK_BOX(win->search_box), win->search_entry);
    g_signal_connect(win->search_entry, "activate", G_CALLBACK(on_search_entry_activate), win);

    win->search_event_controller = gtk_event_controller_key_new();
    g_signal_connect(win->search_event_controller, "key-pressed",
        G_CALLBACK(on_search_window_key_press), win);
    gtk_widget_add_controller(win->search_window, win->search_event_controller);

    win->main_container = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_window_set_child(GTK_WINDOW(win), win->main_container);
    gtk_box_append(GTK_BOX(win->main_container), win->view_box);

    gtk_window_set_title(GTK_WINDOW(win), APP_NAME_STR);
}

static void window_dispose(GObject *object)
{
    Window *win = (Window *)object;

    g_clear_handle_id(&win->upload_idle_id, g_source_remove);

    if (win->search_window != NULL) {
        gtk_window_destroy(GTK_WINDOW(win->search_window));
        win->search_window = NULL;
    }

    G_OBJECT_CLASS(window_parent_class)->dispose(object);
}

static void window_finalize(GObject *object)
{
    Window *win = (Window *)object;

    if (win->viewer != NULL) {
        open_documents_free_viewer(win->documents, win->viewer);
        win->viewer = NULL;
    }

    G_OBJECT_CLASS(window_parent_class)->finalize(object);
}

static void window_class_init(WindowClass *class)
{
    G_OBJECT_CLASS(class)->dispose = window_dispose;
    G_OBJECT_CLASS(class)->finalize = window_finalize;
}

Window *window_new(App *app, OpenDocuments *documents)
{
    Window *win = g_object_new(WINDOW_TYPE, "application", app, NULL);
    win->app = app;
    win->documents = documents;

    return win;
}

gboolean window_open(Window *win, GFile *file, GError **error)
{
    GError *info_error = NULL;
    GFileInfo *file_info;

    win->viewer = open_documents_new_viewer(win->documents, file,
        window_on_viewer_changed, win, error);
    if (win->viewer == NULL) {
        return FALSE;
    }

    file_info = g_file_query_info(file, G_FILE_ATTRIBUTE_STANDARD_DISPLAY_NAME, G_FILE_QUERY_INFO_NONE, NULL, &info_error);
    if (file_info == NULL) {
        g_printerr("GFile: %s\n", info_error->message);
        g_error_free(info_error);
        window_build_for_viewer(win, NULL);
    } else {
        window_build_for_viewer(win, g_file_info_get_display_name(file_info));
        g_object_unref(file_info);
    }

    return TRUE;
}

gboolean window_open_group(Window *win, Window *opener, unsigned int group,
    GError **error)
{
    win->viewer = open_documents_new_group_viewer(win->documents,
        opener->viewer, group, window_on_viewer_changed, win, error);
    if (win->viewer == NULL) {
        return FALSE;
    }

    window_build_for_viewer(win, gtk_window_get_title(GTK_WINDOW(opener)));

    return TRUE;
}

static void window_build_for_viewer(Window *win, const char *title)
{
    win->outline_panel = outline_panel_new(viewer_outline(win->viewer),
        window_on_outline_activated, win);
    gtk_box_prepend(GTK_BOX(win->main_container),
        GTK_WIDGET(win->outline_panel));

    window_apply(win, VIEWER_STATUS);

    if (title != NULL) {
        gtk_window_set_title(GTK_WINDOW(win), title);
    }
}

static void window_apply(Window *win, ViewerChanges changes)
{
    if (changes & VIEWER_VERSION) {
        outline_panel_set_entries(win->outline_panel,
            viewer_outline(win->viewer));
    }

    if (changes & VIEWER_FRAME) {
        gtk_widget_queue_draw(win->view);
    }

    if (changes & VIEWER_STATUS) {
        const StatuslineState state = viewer_status(win->viewer);
        statusline_update(win->statusline, &state);
    }
}

static void window_on_viewer_changed(ViewerChanges changes,
    gpointer user_data)
{
    window_apply(user_data, changes);
}

static void window_toggle_fullscreen(Window *win)
{
    if (gtk_window_is_fullscreen(GTK_WINDOW(win))) {
        gtk_window_unfullscreen(GTK_WINDOW(win));
    } else {
        gtk_window_fullscreen(GTK_WINDOW(win));
    }
}

static void window_show_help_dialog(Window *win)
{
    GtkWidget *dialog;
    GtkWidget *box;
    GtkWidget *scrolled_window;
    GtkWidget *text_box;
    GtkWidget *keybindings_header_label;
    GtkWidget *keybindings_grid;
    GtkWidget *key_label;
    GtkWidget *description_label;
    GArray *help_rows;
    const int margin = 10;
    GdkSurface *win_surface;
    int win_width, win_height;
    int dialog_width, dialog_height;

    dialog = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(dialog), "Help");
    gtk_window_set_modal(GTK_WINDOW(dialog), TRUE);
    gtk_window_set_transient_for(GTK_WINDOW(dialog), GTK_WINDOW(win));
    gtk_window_set_destroy_with_parent(GTK_WINDOW(dialog), TRUE);
    win_surface = gtk_native_get_surface(GTK_NATIVE(win));
    win_width = gdk_surface_get_width(win_surface);
    win_height = gdk_surface_get_height(win_surface);
    dialog_width = win_width * 0.8;
    dialog_height = win_height * 0.8;
    gtk_window_set_default_size(GTK_WINDOW(dialog), dialog_width, dialog_height);

    box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_window_set_child(GTK_WINDOW(dialog), box);

    scrolled_window = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(scrolled_window, TRUE);
    gtk_widget_set_hexpand(scrolled_window, TRUE);
    gtk_box_append(GTK_BOX(box), scrolled_window);

    text_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled_window), text_box);

    keybindings_header_label = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(keybindings_header_label), "<b>Keybindings</b>");
    gtk_label_set_xalign(GTK_LABEL(keybindings_header_label), 0.0);
    gtk_label_set_yalign(GTK_LABEL(keybindings_header_label), 0.0);
    gtk_widget_set_margin_top(keybindings_header_label, margin);
    gtk_widget_set_margin_bottom(keybindings_header_label, margin);
    gtk_widget_set_margin_start(keybindings_header_label, margin);
    gtk_widget_set_margin_end(keybindings_header_label, margin);
    gtk_box_append(GTK_BOX(text_box), keybindings_header_label);

    keybindings_grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(keybindings_grid), margin);
    gtk_widget_set_margin_bottom(keybindings_grid, margin);
    gtk_widget_set_margin_start(keybindings_grid, margin);
    gtk_widget_set_margin_end(keybindings_grid, margin);
    gtk_box_append(GTK_BOX(text_box), keybindings_grid);

    help_rows = keymap_help(g_config->keymap);
    for (guint i = 0; i < help_rows->len; i++) {
        const KeymapHelpRow *row = &g_array_index(help_rows, KeymapHelpRow, i);

        key_label = gtk_label_new(row->keys);
        description_label = gtk_label_new(row->description);

        gtk_label_set_xalign(GTK_LABEL(key_label), 0.0);
        gtk_label_set_xalign(GTK_LABEL(description_label), 0.0);

        gtk_widget_set_margin_start(key_label, row->indent * margin);

        gtk_grid_attach(GTK_GRID(keybindings_grid), key_label, 0, i, 1, 1);
        gtk_grid_attach(GTK_GRID(keybindings_grid), description_label, 1, i, 1, 1);
    }
    keymap_help_free(help_rows);

    gtk_window_present(GTK_WINDOW(dialog));
}

/* Pre-filled with the current query, selected so typing replaces it */
static void window_show_search_dialog(Window *win)
{
    const char *query = viewer_query(win->viewer);
    GtkEditable *entry = GTK_EDITABLE(win->search_entry);

    gtk_editable_set_text(entry, query != NULL ? query : "");
    gtk_window_present(GTK_WINDOW(win->search_window));
    gtk_widget_grab_focus(win->search_entry);
    gtk_editable_select_region(entry, 0, -1);
}

static void window_on_outline_activated(PageTarget target,
    gpointer user_data)
{
    Window *win = user_data;

    window_apply(win, viewer_goto(win->viewer, target));
}

static void window_handle_request(Window *win, ViewerRequest request,
    unsigned int group)
{
    switch (request) {
    case VIEWER_REQUEST_NONE:
        break;
    case VIEWER_REQUEST_OPEN_OUTLINE:
        outline_panel_set_open(win->outline_panel, true);
        break;
    case VIEWER_REQUEST_CLOSE_OUTLINE:
        outline_panel_set_open(win->outline_panel, false);
        break;
    case VIEWER_REQUEST_OUTLINE_NEXT:
        outline_panel_step(win->outline_panel, 1);
        break;
    case VIEWER_REQUEST_OUTLINE_PREVIOUS:
        outline_panel_step(win->outline_panel, -1);
        break;
    case VIEWER_REQUEST_OUTLINE_ACTIVATE:
        outline_panel_activate(win->outline_panel);
        break;
    case VIEWER_REQUEST_OUTLINE_FOCUS_FILTER:
        outline_panel_focus_filter(win->outline_panel);
        break;
    case VIEWER_REQUEST_SHOW_SEARCH:
        window_show_search_dialog(win);
        break;
    case VIEWER_REQUEST_SHOW_HELP:
        window_show_help_dialog(win);
        break;
    case VIEWER_REQUEST_OPEN_FILE:
        app_open_file_chooser(win->app, GTK_WINDOW(win));
        break;
    case VIEWER_REQUEST_RELOAD:
        open_documents_reload(win->documents, win->viewer);
        break;
    case VIEWER_REQUEST_TOGGLE_FULLSCREEN:
        window_toggle_fullscreen(win);
        break;
    case VIEWER_REQUEST_OPEN_GROUP_WINDOW:
        app_open_group_window(win->app, win, group);
        break;
    }
}

static gboolean on_key_pressed(GtkWidget *user_data, guint keyval,
    guint keycode, GdkModifierType state,
    GtkEventControllerKey *event_controller)
{
    UNUSED(keycode);
    UNUSED(event_controller);

    if (state & gtk_accelerator_get_default_mod_mask() & ~GDK_SHIFT_MASK) {
        return FALSE;
    }

    Window *win = (Window *)user_data;
    const ViewerKeyResult result = viewer_key(win->viewer, keyval);

    window_handle_request(win, result.request, result.group);
    window_apply(win, result.changes);

    return TRUE;
}

static void on_scroll(GtkEventControllerScroll *controller, double dx,
    double dy, gpointer user_data)
{
    Window *win;
    GdkEvent *event;
    GdkModifierType state;

    win = (Window *)user_data;

    event =
        gtk_event_controller_get_current_event(GTK_EVENT_CONTROLLER(controller));
    if (event) {
        state = gdk_event_get_modifier_state(event);
        const ViewerScroll scroll = {
            .dx = dx,
            .dy = dy,
            .zoom = (state & gtk_accelerator_get_default_mod_mask()) ==
                GDK_CONTROL_MASK,
            .pixels = gtk_event_controller_scroll_get_unit(controller) ==
                GDK_SCROLL_UNIT_SURFACE,
            .time = gdk_event_get_time(event),
        };
        window_apply(win, viewer_scroll(win->viewer, &scroll));
    }
}

static void on_scroll_begin(GtkEventControllerScroll *controller,
    gpointer user_data)
{
    UNUSED(controller);

    viewer_scroll_begin(((Window *)user_data)->viewer);
}

static void on_scroll_end(GtkEventControllerScroll *controller,
    gpointer user_data)
{
    UNUSED(controller);

    viewer_scroll_end(((Window *)user_data)->viewer);
}

static void on_resize(GtkDrawingArea *area, int width, int height,
    gpointer user_data)
{
    UNUSED(area);

    Window *win = (Window *)user_data;

    window_apply(win, viewer_resize(win->viewer, width, height));
}

static void on_view_realize(GtkWidget *view, gpointer user_data)
{
    GdkSurface *surface = gtk_native_get_surface(gtk_widget_get_native(view));

    g_signal_connect_object(surface, "notify::scale",
        G_CALLBACK(on_scale_changed), user_data, 0);
    on_scale_changed(surface, NULL, user_data);
}

static void on_scale_changed(GdkSurface *surface, GParamSpec *pspec,
    gpointer user_data)
{
    UNUSED(pspec);

    Window *win = (Window *)user_data;

    window_apply(win, viewer_set_device_scale(win->viewer,
        gdk_surface_get_scale(surface)));
}

static void page_view_init(PageView *view)
{
    gtk_widget_set_overflow(GTK_WIDGET(view), GTK_OVERFLOW_HIDDEN);
}

static void page_view_snapshot(GtkWidget *view, GtkSnapshot *snapshot)
{
    Window *win = (Window *)gtk_widget_get_root(view);

    gtk_snapshot_save(snapshot);
    snap_to_device_pixel(view, snapshot);
    viewer_draw(win->viewer, snapshot, gtk_widget_get_pango_context(view));
    gtk_snapshot_restore(snapshot);

    if (win->upload_idle_id == 0) {
        win->upload_idle_id = g_idle_add_full(G_PRIORITY_LOW,
            window_upload_tile, win, NULL);
    }
}

/*
 * At a fractional display scale GTK can place a widget's corner inside a
 * device pixel. Page tiles that meet inside one let the background through.
 */
static void snap_to_device_pixel(GtkWidget *widget, GtkSnapshot *snapshot)
{
    GtkNative *native = gtk_widget_get_native(widget);
    const double scale =
        gdk_surface_get_scale(gtk_native_get_surface(native));
    graphene_point_t corner;
    double surface_x, surface_y;

    if (!gtk_widget_compute_point(widget, GTK_WIDGET(native),
            graphene_point_zero(), &corner)) {
        return;
    }
    gtk_native_get_surface_transform(native, &surface_x, &surface_y);

    const double x = surface_x + corner.x;
    const double y = surface_y + corner.y;
    gtk_snapshot_translate(snapshot, &GRAPHENE_POINT_INIT(
        round(x * scale) / scale - x, round(y * scale) / scale - y));
}

static void page_view_class_init(PageViewClass *class)
{
    GTK_WIDGET_CLASS(class)->snapshot = page_view_snapshot;
}

static gboolean window_upload_tile(gpointer user_data)
{
    Window *win = user_data;
    GskRenderer *gsk = gtk_native_get_renderer(GTK_NATIVE(win));

    if (gsk != NULL && viewer_upload_tile(win->viewer, gsk)) {
        return G_SOURCE_CONTINUE;
    }

    win->upload_idle_id = 0;

    return G_SOURCE_REMOVE;
}

static void on_search_entry_activate(GtkEntry *entry, gpointer user_data) {
    Window *win = (Window *)user_data;
    const gchar *text = gtk_editable_get_text(GTK_EDITABLE(entry));
    const ViewerChanges changes = viewer_search(win->viewer, text);

    gtk_window_close(GTK_WINDOW(win->search_window));
    window_apply(win, changes);
}

static gboolean on_search_window_key_press(GtkEventControllerKey *controller, guint keyval, guint keycode, GdkModifierType state, gpointer user_data)
{
    UNUSED(controller);
    UNUSED(state);
    UNUSED(keycode);

    Window *win = (Window *)user_data;

    switch (keyval) {
    case GDK_KEY_Escape:
        gtk_window_close(GTK_WINDOW(win->search_window));
        window_apply(win, VIEWER_FRAME | VIEWER_STATUS);
        return TRUE;
    default:
        return FALSE;
    }
}
