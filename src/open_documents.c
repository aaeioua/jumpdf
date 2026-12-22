#define _DEFAULT_SOURCE

#include <stdlib.h>
#include <string.h>

#include "open_documents.h"
#include "document.h"

typedef struct OpenDocument OpenDocument;

/* A Viewer on an open document, with the `changed` its window gave */
typedef struct {
    OpenDocument *open_document;
    Viewer *viewer;
    ViewerChanged changed;
    gpointer user_data;
} DocumentViewer;

struct OpenDocument {
    char *uri;
    ViewerMarkManager *mark_manager;
    Document *document;
    /* DocumentViewer *, in the order they were opened */
    GPtrArray *viewers;
};

struct OpenDocuments {
    MarkStore *store;
    OpenDocumentsSetup setup;
    /* URI -> OpenDocument * */
    GHashTable *open_documents;
    /* Viewer * -> DocumentViewer * */
    GHashTable *viewers;
};

static GFile *resolve_symlinks(GFile *file);
static OpenDocument *open_document_new(const char *uri);
static void open_document_free(OpenDocument *open_document);
static DocumentViewer *find_document_viewer(OpenDocuments *documents,
    const Viewer *viewer);
static Viewer *add_viewer(OpenDocuments *documents,
    OpenDocument *open_document, DocumentVersion *version,
    GroupSelection *selection, gboolean fit_width_once_sized,
    ViewerChanged changed, gpointer user_data);
static void on_viewer_changed(ViewerChanges changes, gpointer user_data);
static void on_reloaded(Document *document, gpointer user_data);

OpenDocuments *open_documents_new(MarkStore *store,
    const OpenDocumentsSetup *setup)
{
    OpenDocuments *documents = g_new0(OpenDocuments, 1);

    documents->store = store;
    documents->setup = *setup;
    documents->open_documents = g_hash_table_new_full(g_str_hash,
        g_str_equal, NULL, (GDestroyNotify)open_document_free);
    documents->viewers = g_hash_table_new(g_direct_hash, g_direct_equal);

    return documents;
}

void open_documents_free(OpenDocuments *documents)
{
    if (documents == NULL) {
        return;
    }

    g_assert(g_hash_table_size(documents->viewers) == 0);

    g_hash_table_destroy(documents->viewers);
    g_hash_table_destroy(documents->open_documents);
    g_free(documents);
}

Viewer *open_documents_new_viewer(OpenDocuments *documents, GFile *file,
    ViewerChanged changed, gpointer user_data, GError **error)
{
    GFile *target = resolve_symlinks(file);
    char *uri = g_file_get_uri(target);
    OpenDocument *open_document = g_hash_table_lookup(
        documents->open_documents, uri);
    const gboolean first_open = open_document == NULL;
    DocumentVersion *version = NULL;
    gboolean new_marks = FALSE;

    if (first_open) {
        open_document = open_document_new(uri);
    }
    g_free(uri);

    if (open_document->document == NULL) {
        open_document->document = document_open(target,
            documents->setup.watch, on_reloaded, open_document, error);
    }
    g_object_unref(target);
    if (open_document->document != NULL) {
        version = document_new_version(open_document->document, error);
    }

    if (version == NULL) {
        if (open_document->viewers->len == 0) {
            g_clear_pointer(&open_document->document, document_free);
        }
        if (first_open) {
            open_document_free(open_document);
        }
        return NULL;
    }

    if (first_open) {
        /* v1.3.0 kept the Marks under the URI as opened */
        char *old_uri = g_file_get_uri(file);

        if (strcmp(old_uri, open_document->uri) == 0) {
            g_clear_pointer(&old_uri, g_free);
        }
        if (mark_store_load(documents->store, open_document->uri, old_uri,
                &open_document->mark_manager) != MARK_STORE_FOUND) {
            open_document->mark_manager = viewer_mark_manager_new_default();
            new_marks = TRUE;
        }
        g_free(old_uri);
        g_hash_table_insert(documents->open_documents, open_document->uri,
            open_document);
    }

    return add_viewer(documents, open_document, version,
        viewer_mark_manager_attach(open_document->mark_manager), new_marks,
        changed, user_data);
}

Viewer *open_documents_new_group_viewer(OpenDocuments *documents,
    const Viewer *opener, unsigned int group, ViewerChanged changed,
    gpointer user_data, GError **error)
{
    OpenDocument *open_document =
        find_document_viewer(documents, opener)->open_document;
    DocumentVersion *version = document_new_version(open_document->document,
        error);
    GroupSelection *selection;

    if (version == NULL) {
        return NULL;
    }

    selection = group_selection_copy(viewer_selection(opener));
    group_selection_switch_group(selection, group);

    return add_viewer(documents, open_document, version, selection, FALSE,
        changed, user_data);
}

void open_documents_free_viewer(OpenDocuments *documents, Viewer *viewer)
{
    DocumentViewer *entry = find_document_viewer(documents, viewer);
    OpenDocument *open_document = entry->open_document;

    g_hash_table_remove(documents->viewers, viewer);
    g_ptr_array_remove(open_document->viewers, entry);
    g_free(entry);
    viewer_free(viewer);
    mark_store_save(documents->store, open_document->uri,
        open_document->mark_manager);

    if (open_document->viewers->len == 0) {
        g_clear_pointer(&open_document->document, document_free);
    }
}

void open_documents_reload(OpenDocuments *documents, Viewer *viewer)
{
    OpenDocument *open_document =
        find_document_viewer(documents, viewer)->open_document;

    document_reload(open_document->document);
}

static GFile *resolve_symlinks(GFile *file)
{
    char *path = g_file_is_native(file) ? g_file_get_path(file) : NULL;
    char *resolved = path != NULL ? realpath(path, NULL) : NULL;
    GFile *target = resolved != NULL
        ? g_file_new_for_path(resolved)
        : g_object_ref(file);

    free(resolved);
    g_free(path);

    return target;
}

static OpenDocument *open_document_new(const char *uri)
{
    OpenDocument *open_document = g_new0(OpenDocument, 1);

    open_document->uri = g_strdup(uri);
    open_document->viewers = g_ptr_array_new();

    return open_document;
}

/* Also for a first open that failed, which has no Mark Manager */
static void open_document_free(OpenDocument *open_document)
{
    g_assert(open_document->viewers->len == 0);

    g_ptr_array_free(open_document->viewers, TRUE);
    document_free(open_document->document);
    if (open_document->mark_manager != NULL) {
        viewer_mark_manager_destroy(open_document->mark_manager);
    }
    g_free(open_document->uri);
    g_free(open_document);
}

static DocumentViewer *find_document_viewer(OpenDocuments *documents,
    const Viewer *viewer)
{
    DocumentViewer *entry = g_hash_table_lookup(documents->viewers, viewer);

    g_assert(entry != NULL);

    return entry;
}

static Viewer *add_viewer(OpenDocuments *documents,
    OpenDocument *open_document, DocumentVersion *version,
    GroupSelection *selection, gboolean fit_width_once_sized,
    ViewerChanged changed, gpointer user_data)
{
    DocumentViewer *entry = g_new0(DocumentViewer, 1);
    const ViewerSetup setup = {
        .steps = documents->setup.steps,
        .default_scale = documents->setup.default_scale,
        .min_scale = documents->setup.min_scale,
        .scale_step = documents->setup.scale_step,
        .keymap = documents->setup.keymap,
        .fit_width_once_sized = fit_width_once_sized,
        .changed = on_viewer_changed,
        .user_data = entry,
    };

    entry->open_document = open_document;
    entry->changed = changed;
    entry->user_data = user_data;
    entry->viewer = viewer_new(version, selection, &setup);
    g_ptr_array_add(open_document->viewers, entry);
    g_hash_table_insert(documents->viewers, entry->viewer, entry);

    return entry->viewer;
}

static void on_viewer_changed(ViewerChanges changes, gpointer user_data)
{
    DocumentViewer *entry = user_data;
    GPtrArray *viewers = entry->open_document->viewers;
    const ViewerChanges redraw = VIEWER_FRAME | VIEWER_STATUS;

    if (!(changes & VIEWER_MARKS)) {
        entry->changed(changes, entry->user_data);
        return;
    }

    for (guint i = 0; i < viewers->len; i++) {
        DocumentViewer *other = g_ptr_array_index(viewers, i);

        if (other == entry) {
            other->changed((changes & ~VIEWER_MARKS) | redraw,
                other->user_data);
        } else {
            other->changed(redraw, other->user_data);
        }
    }
}

/*
 * Each Viewer gets its own Document version: the first the one parsed to
 * check the contents, the rest a new parse. One that doesn't parse keeps
 * its old version.
 */
static void on_reloaded(Document *document, gpointer user_data)
{
    OpenDocument *open_document = user_data;
    GPtrArray *viewers = open_document->viewers;

    for (guint i = 0; i < viewers->len; i++) {
        DocumentViewer *entry = g_ptr_array_index(viewers, i);
        GError *error = NULL;
        DocumentVersion *version = document_new_version(document, &error);

        if (version == NULL) {
            g_printerr("Error reloading %s: %s\n", open_document->uri,
                error->message);
            g_error_free(error);
            continue;
        }

        entry->changed(viewer_show_version(entry->viewer, version),
            entry->user_data);
    }
}
