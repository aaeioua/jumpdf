#pragma once

#include <gtk/gtk.h>

#include "open_documents.h"

typedef struct _App App;

#define WINDOW_TYPE (window_get_type())
G_DECLARE_FINAL_TYPE(Window, window, JUMPDF, WINDOW, GtkApplicationWindow)

Window *window_new(App *app, OpenDocuments *documents);
/* FALSE, with `error` set, if `file` can't be opened */
gboolean window_open(Window *win, GFile *file, GError **error);
gboolean window_open_group(Window *win, Window *opener, unsigned int group,
    GError **error);
