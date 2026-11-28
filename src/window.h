#pragma once

#include <gtk/gtk.h>

#include "viewer_mark_manager.h"
#include "viewer.h"
#include "input.h"

typedef struct _App App;

#define WINDOW_TYPE (window_get_type())
G_DECLARE_FINAL_TYPE(Window, window, JUMPDF, WINDOW, GtkApplicationWindow)

Window *window_new(App *app);
void window_open(Window *win, GFile *file, GroupSelection *selection,
    DocumentVersion *version);
void window_fit_width_once_sized(Window *win);

void window_redraw(Window *win);

ViewerMarkManager *window_get_mark_manager(Window *win);
GroupSelection *window_get_group_selection(Window *win);
const char *window_get_uri(Window *win);
void window_reload(Window *win, GBytes *bytes);