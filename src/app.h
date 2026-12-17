#pragma once

#include <gtk/gtk.h>

#include "window.h"

#define APP_TYPE (app_get_type())
G_DECLARE_FINAL_TYPE(App, app, JUMPDF, APP, GtkApplication)

int app_run(int argc, char *argv[]);

App *app_new(void);

void app_open_file_chooser(App *app, GtkWindow *parent);
/* Opens `opener`'s document in a new window on Group `group_i` */
void app_open_group_window(App *app, Window *opener, unsigned int group_i);