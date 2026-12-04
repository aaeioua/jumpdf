#pragma once

#include <gio/gio.h>

#include "keymap.h"
#include "mark_store.h"
#include "viewer.h"

typedef struct OpenDocuments OpenDocuments;

typedef struct {
    int steps;
    double default_scale;
    double min_scale;
    double scale_step;
    const Keymap *keymap;
    /* Reload a document after each finished write to its file */
    gboolean watch;
} OpenDocumentsSetup;

OpenDocuments *open_documents_new(MarkStore *store,
    const OpenDocumentsSetup *setup);
/* Every Viewer must have been freed, which saved its document's Marks */
void open_documents_free(OpenDocuments *documents);

Viewer *open_documents_new_viewer(OpenDocuments *documents, GFile *file,
    ViewerChanged changed, gpointer user_data, GError **error);
Viewer *open_documents_new_group_viewer(OpenDocuments *documents,
    const Viewer *opener, unsigned int group, ViewerChanged changed,
    gpointer user_data, GError **error);
void open_documents_free_viewer(OpenDocuments *documents, Viewer *viewer);

void open_documents_reload(OpenDocuments *documents, Viewer *viewer);
