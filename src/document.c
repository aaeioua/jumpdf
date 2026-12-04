#include "document.h"
#include "utils.h"
#include "document_version.h"

typedef struct {
    Document *document;
    GCancellable *cancellable;
} DocumentLoad;

typedef struct {
    GBytes *bytes;
    /* Parsed from `bytes` to check that they open. NULL once handed out. */
    DocumentVersion *checked;
} DocumentContents;

struct Document {
    GFile *file;
    char *uri;
    DocumentContents contents;
    DocumentReloaded reloaded;
    gpointer user_data;
    /* NULL when not watching */
    GFileMonitor *monitor;

    /* The running load */
    DocumentLoad *load;
    /* document_reload was called during it, so its result is already old */
    gboolean load_again;
};

static void document_watch(Document *document);
static void on_file_changed(GFileMonitor *monitor, GFile *file,
    GFile *other_file, GFileMonitorEvent event_type, gpointer user_data);
static void document_start_load(Document *document);
static void load_thread(GTask *task, gpointer source_object, gpointer data,
    GCancellable *cancellable);
static void load_done(GObject *source_object, GAsyncResult *result,
    gpointer user_data);
static void load_free(DocumentLoad *load);
static gboolean read_contents(GFile *file, GCancellable *cancellable,
    DocumentContents *contents, GError **error);
static void contents_clear(DocumentContents *contents);
static void contents_free(DocumentContents *contents);

Document *document_open(GFile *file, gboolean watch,
    DocumentReloaded reloaded, gpointer user_data, GError **error)
{
    DocumentContents contents;
    Document *document;

    if (!read_contents(file, NULL, &contents, error)) {
        return NULL;
    }

    document = g_new0(Document, 1);
    document->file = g_object_ref(file);
    document->uri = g_file_get_uri(file);
    document->contents = contents;
    document->reloaded = reloaded;
    document->user_data = user_data;

    if (watch) {
        document_watch(document);
    }

    return document;
}

void document_free(Document *document)
{
    if (document == NULL) {
        return;
    }

    if (document->monitor != NULL) {
        g_signal_handlers_disconnect_by_data(document->monitor, document);
        g_file_monitor_cancel(document->monitor);
        g_object_unref(document->monitor);
    }

    if (document->load != NULL) {
        document->load->document = NULL;
        g_cancellable_cancel(document->load->cancellable);
    }

    contents_clear(&document->contents);
    g_free(document->uri);
    g_object_unref(document->file);
    g_free(document);
}

const char *document_uri(const Document *document)
{
    return document->uri;
}

DocumentVersion *document_new_version(Document *document, GError **error)
{
    DocumentVersion *version = document->contents.checked;

    if (version != NULL) {
        document->contents.checked = NULL;
        return version;
    }

    return document_version_new(document->contents.bytes, error);
}

void document_reload(Document *document)
{
    if (document->load != NULL) {
        document->load_again = TRUE;
        return;
    }

    document_start_load(document);
}

gboolean document_loading(const Document *document)
{
    return document->load != NULL;
}

static void document_watch(Document *document)
{
    GError *error = NULL;

    document->monitor = g_file_monitor_file(document->file,
        G_FILE_MONITOR_WATCH_MOVES, NULL, &error);
    if (document->monitor == NULL) {
        g_printerr("Error watching %s: %s\n", document->uri, error->message);
        g_error_free(error);
        return;
    }

    g_signal_connect(document->monitor, "changed",
        G_CALLBACK(on_file_changed), document);
}

static void on_file_changed(GFileMonitor *monitor, GFile *file,
    GFile *other_file, GFileMonitorEvent event_type, gpointer user_data)
{
    UNUSED(monitor);

    Document *document = user_data;

    switch (event_type) {
    case G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT:
    case G_FILE_MONITOR_EVENT_MOVED_IN:
        if (g_file_equal(file, document->file)) {
            document_reload(document);
        }
        break;
    case G_FILE_MONITOR_EVENT_RENAMED:
        if (other_file != NULL && g_file_equal(other_file, document->file)) {
            document_reload(document);
        }
        break;
    default:
        break;
    }
}

static void document_start_load(Document *document)
{
    DocumentLoad *load = g_new0(DocumentLoad, 1);
    GTask *task;

    load->document = document;
    load->cancellable = g_cancellable_new();
    document->load = load;

    task = g_task_new(NULL, load->cancellable, load_done, load);
    g_task_set_task_data(task, g_object_ref(document->file), g_object_unref);
    g_task_run_in_thread(task, load_thread);
    g_object_unref(task);
}

static void load_thread(GTask *task, gpointer source_object, gpointer data,
    GCancellable *cancellable)
{
    UNUSED(source_object);

    GError *error = NULL;
    DocumentContents *contents = g_new(DocumentContents, 1);

    if (!read_contents(data, cancellable, contents, &error)) {
        g_free(contents);
        g_task_return_error(task, error);
    } else {
        g_task_return_pointer(task, contents, (GDestroyNotify)contents_free);
    }
}

static void load_done(GObject *source_object, GAsyncResult *result,
    gpointer user_data)
{
    UNUSED(source_object);

    DocumentLoad *load = user_data;
    Document *document = load->document;
    GError *error = NULL;
    DocumentContents *contents = g_task_propagate_pointer(G_TASK(result),
        &error);

    load_free(load);

    if (document == NULL) {
        g_clear_error(&error);
        g_clear_pointer(&contents, contents_free);
        return;
    }

    document->load = NULL;

    if (document->load_again) {
        document->load_again = FALSE;
        g_clear_error(&error);
        g_clear_pointer(&contents, contents_free);
        document_start_load(document);
        return;
    }

    if (contents == NULL) {
        g_printerr("Error reloading %s: %s\n", document->uri, error->message);
        g_error_free(error);
        return;
    }

    contents_clear(&document->contents);
    document->contents = *contents;
    g_free(contents);

    document->reloaded(document, document->user_data);
}

static void load_free(DocumentLoad *load)
{
    g_object_unref(load->cancellable);
    g_free(load);
}

/*
 * Reads `file` whole and checks that it opens. FALSE, with `error` set, if
 * not.
 */
static gboolean read_contents(GFile *file, GCancellable *cancellable,
    DocumentContents *contents, GError **error)
{
    GBytes *bytes = g_file_load_bytes(file, cancellable, NULL, error);
    DocumentVersion *checked;

    if (bytes == NULL) {
        return FALSE;
    }

    checked = document_version_new(bytes, error);
    if (checked == NULL) {
        g_bytes_unref(bytes);
        return FALSE;
    }

    contents->bytes = bytes;
    contents->checked = checked;

    return TRUE;
}

static void contents_clear(DocumentContents *contents)
{
    g_clear_pointer(&contents->checked, document_version_free);
    g_clear_pointer(&contents->bytes, g_bytes_unref);
}

static void contents_free(DocumentContents *contents)
{
    contents_clear(contents);
    g_free(contents);
}
