#pragma once

#include <gtk/gtk.h>

#include "document_version.h"
#include "keymap.h"
#include "statusline_layout.h"
#include "viewer_mark_manager.h"

typedef struct Viewer Viewer;

/* What a change needs redrawn */
typedef enum {
    /* This window's statusline */
    VIEWER_STATUS = 1 << 0,
    /* This window's frame */
    VIEWER_FRAME = 1 << 1,
    /* A Mark or Group changed */
    VIEWER_MARKS = 1 << 2,
    /* The Document version changed */
    VIEWER_VERSION = 1 << 3,
} ViewerChanges;

/* What the window must do itself after a key */
typedef enum {
    VIEWER_REQUEST_NONE,
    VIEWER_REQUEST_OPEN_OUTLINE,
    VIEWER_REQUEST_CLOSE_OUTLINE,
    VIEWER_REQUEST_OUTLINE_NEXT,
    VIEWER_REQUEST_OUTLINE_PREVIOUS,
    VIEWER_REQUEST_OUTLINE_ACTIVATE,
    VIEWER_REQUEST_OUTLINE_FOCUS_FILTER,
    VIEWER_REQUEST_SHOW_SEARCH,
    VIEWER_REQUEST_SHOW_HELP,
    VIEWER_REQUEST_OPEN_FILE,
    VIEWER_REQUEST_RELOAD,
    VIEWER_REQUEST_TOGGLE_FULLSCREEN,
    VIEWER_REQUEST_OPEN_GROUP_WINDOW,
} ViewerRequest;

typedef struct {
    ViewerChanges changes;
    ViewerRequest request;
    /* For VIEWER_REQUEST_OPEN_GROUP_WINDOW; 0 otherwise */
    unsigned int group;
} ViewerKeyResult;

typedef struct {
    double dx, dy;
    gboolean zoom;
    /* dx and dy in surface pixel units */
    gboolean pixels;
    /* The event's time in milliseconds */
    guint32 time;
} ViewerScroll;

/* A change the Viewer noticed by itself */
typedef void (*ViewerChanged)(ViewerChanges changes, gpointer user_data);

typedef struct {
    int steps;
    double default_scale;
    double min_scale;
    double scale_step;
    const Keymap *keymap;
    /* Fit the current Mark to the width the first time the view has a width */
    gboolean fit_width_once_sized;
    ViewerChanged changed;
    gpointer user_data;
} ViewerSetup;

Viewer *viewer_new(DocumentVersion *version, GroupSelection *selection,
    const ViewerSetup *setup);
/* Detaches the Group selection, which becomes the remembered one */
void viewer_free(Viewer *viewer);

/* A Reload: takes `version` and frees the old one */
ViewerChanges viewer_show_version(Viewer *viewer, DocumentVersion *version);

ViewerKeyResult viewer_key(Viewer *viewer, guint keyval);
ViewerChanges viewer_scroll(Viewer *viewer, const ViewerScroll *scroll);
void viewer_scroll_begin(Viewer *viewer);
void viewer_scroll_end(Viewer *viewer);
ViewerChanges viewer_resize(Viewer *viewer, int width, int height);
ViewerChanges viewer_set_device_scale(Viewer *viewer, double device_scale);
ViewerChanges viewer_search(Viewer *viewer, const char *query);
ViewerChanges viewer_goto(Viewer *viewer, PageTarget target);

/* Returns TRUE when rendering has settled */
gboolean viewer_draw(Viewer *viewer, GtkSnapshot *snapshot,
    PangoContext *pango);
gboolean viewer_upload_tile(Viewer *viewer, GskRenderer *gsk);
StatuslineState viewer_status(const Viewer *viewer);
const char *viewer_query(const Viewer *viewer);
const GroupSelection *viewer_selection(const Viewer *viewer);
/* Returns a new array of OutlineEntry */
GArray *viewer_outline(const Viewer *viewer);
