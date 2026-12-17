#include <glib-unix.h>
#include <gtk/gtk.h>
#include <signal.h>
#include <stdio.h>

#include "app.h"
#include "project_config.h"
#include "config.h"
#include "utils.h"
#include "mark_store.h"
#include "open_documents.h"
#include "window_state.h"

static void present_if_opened(App *app, Window *win, gboolean opened,
    GError *error);
static void track_window_state(App *app, GtkWindow *win);
static void on_window_state_changed(GObject *win, GParamSpec *pspec,
    gpointer user_data);
static void save_window_state(App *app);
static gboolean on_quit_signal(gpointer user_data);

static void on_file_dialog_response(GObject *source_object, GAsyncResult *res, gpointer user_data);

struct _App {
    GtkApplication parent;

    OpenDocuments *documents;
    MarkStore *mark_store;

    WindowState window_state;
    gboolean window_state_changed;
    gchar *window_state_path;
};

G_DEFINE_TYPE(App, app, GTK_TYPE_APPLICATION)

int app_run(int argc, char *argv[])
{
    App *app = app_new();
    int status = g_application_run(G_APPLICATION(app), argc, argv);
    g_object_unref(app);

    return status;
}

static void app_init(App *app)
{
    UNUSED(app);
}

static void app_startup(GApplication *application)
{
    App *app = JUMPDF_APP(application);
    GError *error = NULL;
    gchar *store_path = NULL;

    G_APPLICATION_CLASS(app_parent_class)->startup(application);

    g_config = config_new();
    config_load(g_config);

    store_path = g_build_filename(g_get_user_data_dir(), APP_NAME_STR, "jumpdf.db", NULL);
    app->mark_store = mark_store_open(store_path, &error);
    if (app->mark_store == NULL) {
        g_printerr("Marks will not be saved this session: %s\n", error->message);
        g_error_free(error);
    }
    g_free(store_path);

    app->documents = open_documents_new(app->mark_store,
        &(OpenDocumentsSetup){
            .steps = g_config->steps,
            .default_scale = g_config->default_scale,
            .min_scale = g_config->min_scale,
            .scale_step = g_config->scale_step,
            .keymap = g_config->keymap,
            .watch = g_config->auto_reload,
        });

    app->window_state_path = g_build_filename(g_get_user_state_dir(),
        APP_NAME_STR, "window-state.ini", NULL);
    app->window_state = window_state_load(app->window_state_path);
    app->window_state_changed = FALSE;

    g_unix_signal_add(SIGTERM, on_quit_signal, app);
    g_unix_signal_add(SIGINT, on_quit_signal, app);
    g_unix_signal_add(SIGHUP, on_quit_signal, app);
}

static void app_shutdown(GApplication *application)
{
    App *app = JUMPDF_APP(application);
    GList *windows;

    while ((windows = gtk_application_get_windows(GTK_APPLICATION(app))) !=
        NULL) {
        gtk_window_destroy(GTK_WINDOW(windows->data));
    }

    save_window_state(app);
    g_clear_pointer(&app->documents, open_documents_free);
    mark_store_close(app->mark_store);
    app->mark_store = NULL;

    G_APPLICATION_CLASS(app_parent_class)->shutdown(application);
}

static void app_finalize(GObject *object)
{
    App *app = JUMPDF_APP(object);

    g_free(app->window_state_path);

    /* NULL in a process that only forwarded files */
    if (g_config != NULL) {
        config_destroy(g_config);
        free(g_config);
        g_config = NULL;
    }

    G_OBJECT_CLASS(app_parent_class)->finalize(object);
}

static void app_activate(GApplication *app)
{
    app_open_file_chooser(JUMPDF_APP(app));
}

static void app_open(GApplication *application, GFile **files, int n_files,
    const char *hint)
{
    UNUSED(hint);

    App *app = JUMPDF_APP(application);

    for (int i = 0; i < n_files; i++) {
        GError *error = NULL;
        Window *win = window_new(app, app->documents);
        gboolean opened = window_open(win, files[i], &error);

        present_if_opened(app, win, opened, error);
    }
}

static void app_window_removed(GtkApplication *application,
    GtkWindow *window)
{
    GTK_APPLICATION_CLASS(app_parent_class)->window_removed(application,
        window);

    save_window_state(JUMPDF_APP(application));
}

static void app_class_init(AppClass *class)
{
    G_OBJECT_CLASS(class)->finalize = app_finalize;
    G_APPLICATION_CLASS(class)->startup = app_startup;
    G_APPLICATION_CLASS(class)->shutdown = app_shutdown;
    G_APPLICATION_CLASS(class)->activate = app_activate;
    G_APPLICATION_CLASS(class)->open = app_open;
    GTK_APPLICATION_CLASS(class)->window_removed = app_window_removed;
}

App *app_new(void)
{
    return g_object_new(APP_TYPE, "application-id", APP_ID_STR, "flags",
        G_APPLICATION_HANDLES_OPEN, NULL);
}

void app_open_file_chooser(App *app)
{
    GtkFileDialog *file_dialog = gtk_file_dialog_new();
    gchar *initial_folder_path = expand_path(g_config->file_chooser_initial_folder_path);
    GFile *initial_folder = g_file_new_for_path(initial_folder_path);

    g_free(initial_folder_path);

    gtk_file_dialog_set_initial_folder(file_dialog, initial_folder);
    g_object_unref(initial_folder);

    g_application_hold(G_APPLICATION(app));
    gtk_file_dialog_open_multiple(file_dialog, NULL, NULL, (GAsyncReadyCallback)on_file_dialog_response, app);
}

void app_open_group_window(App *app, Window *opener, unsigned int group_i)
{
    GError *error = NULL;
    Window *win = window_new(app, app->documents);
    gboolean opened = window_open_group(win, opener, group_i, &error);

    present_if_opened(app, win, opened, error);
}

static void present_if_opened(App *app, Window *win, gboolean opened,
    GError *error)
{
    if (!opened) {
        g_printerr("Error opening document: %s\n", error->message);
        g_error_free(error);
        gtk_window_destroy(GTK_WINDOW(win));
        return;
    }

    track_window_state(app, GTK_WINDOW(win));
    gtk_window_present(GTK_WINDOW(win));
}

static void track_window_state(App *app, GtkWindow *win)
{
    window_state_apply(&app->window_state, win);

    g_signal_connect(win, "notify::default-width",
        G_CALLBACK(on_window_state_changed), app);
    g_signal_connect(win, "notify::default-height",
        G_CALLBACK(on_window_state_changed), app);
    g_signal_connect(win, "notify::maximized",
        G_CALLBACK(on_window_state_changed), app);
}

static void on_window_state_changed(GObject *win, GParamSpec *pspec,
    gpointer user_data)
{
    UNUSED(pspec);

    App *app = user_data;
    const WindowState state = window_state_of(GTK_WINDOW(win));

    if (state.width != app->window_state.width ||
        state.height != app->window_state.height ||
        state.maximized != app->window_state.maximized) {
        app->window_state = state;
        app->window_state_changed = TRUE;
    }
}

static void save_window_state(App *app)
{
    GError *error = NULL;

    if (!app->window_state_changed || app->window_state_path == NULL) {
        return;
    }

    if (!window_state_save(app->window_state_path, &app->window_state,
            &error)) {
        g_printerr("The window size was not saved: %s\n", error->message);
        g_error_free(error);
    }

    app->window_state_changed = FALSE;
}

static gboolean on_quit_signal(gpointer user_data)
{
    g_application_quit(G_APPLICATION(user_data));

    return G_SOURCE_CONTINUE;
}

static void on_file_dialog_response(GObject *source_object, GAsyncResult *res, gpointer user_data)
{
    GtkFileDialog *dialog = GTK_FILE_DIALOG(source_object);
    GError *error = NULL;
    GListModel *files_model = gtk_file_dialog_open_multiple_finish(dialog, res, &error);
    GApplication *app = G_APPLICATION(user_data);
    int n_files = 0;
    GFile **file_array = NULL;

    if (error != NULL) {
        g_printerr("Error opening files: %s\n", error->message);
        g_error_free(error);
    } else if (files_model != NULL) {
        n_files = g_list_model_get_n_items(files_model);
        file_array = g_new(GFile *, n_files);
        for (int i = 0; i < n_files; i++) {
            file_array[i] = G_FILE(g_list_model_get_item(files_model, i));
        }

        app_open(app, file_array, n_files, NULL);

        for (int i = 0; i < n_files; i++) {
            g_object_unref(file_array[i]);
        }
        g_free(file_array);

        g_object_unref(files_model);
    }

    g_object_unref(dialog);
    g_application_release(app);
}