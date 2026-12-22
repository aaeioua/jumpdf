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

static gboolean open_file_in_new_window(App *app, GFile *file,
    GError **error);
static gboolean present_if_opened(App *app, Window *win, gboolean opened);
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

static int app_handle_local_options(GApplication *application,
    GVariantDict *options)
{
    UNUSED(application);

    if (g_variant_dict_contains(options, "version")) {
        g_print("%s v%s\n", APP_NAME_STR, APP_VERSION_STR);
        return 0;
    }

    return -1;
}

static void app_activate(GApplication *app)
{
    app_open_file_chooser(JUMPDF_APP(app), NULL);
}

static int app_command_line(GApplication *application,
    GApplicationCommandLine *cmdline)
{
    App *app = JUMPDF_APP(application);
    int argc;
    gchar **argv = g_application_command_line_get_arguments(cmdline, &argc);
    int status = 0;

    if (argc < 2) {
        g_application_activate(application);
    }

    for (int i = 1; i < argc; i++) {
        GError *error = NULL;
        GFile *file = g_application_command_line_create_file_for_arg(cmdline,
            argv[i]);

        if (!open_file_in_new_window(app, file, &error)) {
            g_application_command_line_printerr(cmdline,
                "Error opening document: %s\n", error->message);
            g_error_free(error);
            status = 1;
        }
        g_object_unref(file);
    }

    g_strfreev(argv);

    return status;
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
    G_APPLICATION_CLASS(class)->handle_local_options =
        app_handle_local_options;
    G_APPLICATION_CLASS(class)->activate = app_activate;
    G_APPLICATION_CLASS(class)->command_line = app_command_line;
    GTK_APPLICATION_CLASS(class)->window_removed = app_window_removed;
}

App *app_new(void)
{
    static const GOptionEntry options[] = {
        {"version", 'v', G_OPTION_FLAG_NONE, G_OPTION_ARG_NONE, NULL,
            "Print the version", NULL},
        G_OPTION_ENTRY_NULL
    };
    App *app = g_object_new(APP_TYPE, "application-id", APP_ID_STR, "flags",
        G_APPLICATION_HANDLES_COMMAND_LINE, NULL);

    /* Without this call, GLib passes --help to app_command_line as a file */
    g_application_add_main_option_entries(G_APPLICATION(app), options);

    return app;
}

void app_open_file_chooser(App *app, GtkWindow *parent)
{
    GtkFileDialog *file_dialog = gtk_file_dialog_new();
    gchar *initial_folder_path = expand_path(g_config->file_chooser_initial_folder_path);
    GFile *initial_folder = g_file_new_for_path(initial_folder_path);

    g_free(initial_folder_path);

    gtk_file_dialog_set_initial_folder(file_dialog, initial_folder);
    g_object_unref(initial_folder);

    g_application_hold(G_APPLICATION(app));
    gtk_file_dialog_open_multiple(file_dialog, parent, NULL, (GAsyncReadyCallback)on_file_dialog_response, app);
}

void app_open_group_window(App *app, Window *opener, unsigned int group_i)
{
    GError *error = NULL;
    Window *win = window_new(app, app->documents);

    if (!present_if_opened(app, win,
            window_open_group(win, opener, group_i, &error))) {
        g_printerr("Error opening document: %s\n", error->message);
        g_error_free(error);
    }
}

static gboolean open_file_in_new_window(App *app, GFile *file,
    GError **error)
{
    Window *win = window_new(app, app->documents);

    return present_if_opened(app, win, window_open(win, file, error));
}

static gboolean present_if_opened(App *app, Window *win, gboolean opened)
{
    if (!opened) {
        gtk_window_destroy(GTK_WINDOW(win));
        return FALSE;
    }

    track_window_state(app, GTK_WINDOW(win));
    gtk_window_present(GTK_WINDOW(win));

    return TRUE;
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
    App *app = JUMPDF_APP(user_data);

    if (error != NULL) {
        if (!g_error_matches(error, GTK_DIALOG_ERROR,
                GTK_DIALOG_ERROR_DISMISSED)) {
            g_printerr("Error opening files: %s\n", error->message);
        }
        g_error_free(error);
    } else if (files_model != NULL) {
        guint n_files = g_list_model_get_n_items(files_model);

        for (guint i = 0; i < n_files; i++) {
            GFile *file = g_list_model_get_item(files_model, i);

            if (!open_file_in_new_window(app, file, &error)) {
                g_printerr("Error opening document: %s\n", error->message);
                g_clear_error(&error);
            }
            g_object_unref(file);
        }

        g_object_unref(files_model);
    }

    g_object_unref(dialog);
    g_application_release(G_APPLICATION(app));
}
