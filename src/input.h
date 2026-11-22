#pragma once

#include <glib.h>

#include "viewer.h"

/*
 * Turns key presses and scroll events into Commands and applies them to a
 * Viewer.
 */
typedef struct Input Input;

/* What the window must do itself after a key press */
typedef enum {
    INPUT_REQUEST_NONE,
    INPUT_REQUEST_OPEN_OUTLINE,
    INPUT_REQUEST_CLOSE_OUTLINE,
    INPUT_REQUEST_OUTLINE_NEXT,
    INPUT_REQUEST_OUTLINE_PREVIOUS,
    INPUT_REQUEST_OUTLINE_ACTIVATE,
    INPUT_REQUEST_OUTLINE_FOCUS_FILTER,
    INPUT_REQUEST_SHOW_SEARCH,
    INPUT_REQUEST_SHOW_HELP,
    INPUT_REQUEST_OPEN_FILE,
    INPUT_REQUEST_RELOAD,
    INPUT_REQUEST_TOGGLE_FULLSCREEN,
    INPUT_REQUEST_OPEN_GROUP_WINDOW,
} InputRequest;

typedef struct {
    gchar *keys;
    const char *description;
    int indent;
} InputHelpRow;

typedef struct {
    double dx, dy;
    gboolean zoom;
    /* dx and dy in surface pixel units */
    gboolean pixels;
    /* The event's time, in milliseconds */
    guint32 time;
} InputScroll;

Input *input_new(void);
void input_free(Input *input);

/* Applies the Command `keyval` completes, if any, to the Viewer */
InputRequest input_feed(Input *input, Viewer *viewer, guint keyval);
void input_scroll(Input *input, Viewer *viewer, const InputScroll *scroll);
void input_scroll_begin(Input *input);
void input_scroll_end(Input *input);
/* What has been typed so far. Valid until the next input_feed. */
const char *input_pending(const Input *input);
/* TRUE while the link numbers show */
gboolean input_link_numbers_shown(const Input *input);
unsigned int input_request_index(const Input *input);

/* One row per binding table row, in table order. */
GArray *input_help(void);
void input_help_free(GArray *rows);
