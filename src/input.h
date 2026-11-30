#pragma once

#include <glib.h>

#include "keymap.h"
#include "search.h"
#include "viewer.h"
#include "viewport.h"

/*
 * Turns key presses and scroll events into Commands and applies them to a
 * Viewer's parts. Only the Viewer uses it.
 */
typedef struct Input Input;

/* What Commands act on: the Viewer's parts, borrowed for one call */
typedef struct {
    const Viewport *viewport;
    Search *search;
    GroupSelection *selection;
    int n_pages;
    void (*follow_link)(unsigned int number, gpointer user_data);
    gpointer user_data;
} InputTarget;

Input *input_new(const Keymap *keymap);
void input_free(Input *input);

/* Applies the Command `keyval` completes, if any, to `target` */
ViewerKeyResult input_feed(Input *input, const InputTarget *target,
    guint keyval);
ViewerChanges input_scroll(Input *input, const InputTarget *target,
    const ViewerScroll *scroll);
void input_scroll_begin(Input *input);
void input_scroll_end(Input *input);
/* What has been typed so far. Valid until the next input_feed. */
const char *input_pending(const Input *input);
/* TRUE while the link numbers show */
gboolean input_link_numbers_shown(const Input *input);
