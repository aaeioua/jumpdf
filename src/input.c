#include <math.h>
#include <stdlib.h>

#include <gdk/gdk.h>

#include "input.h"

/* A scroll event this long after the one before starts a new swipe */
#define SWIPE_GAP_MS 250
#define NOTCH_PIXELS 20.0
#define TOUCHPAD_SPEED 2.5

struct Input {
    const Keymap *keymap;
    Mode mode;
    guint *keys;
    guint keys_size;
    guint n_keys;
    /* Digits in the Count or <number> the pending keys end in, if any */
    guint open_digits;
    GString *pending;
    /* The pending keys start follow_link's Keybinding */
    gboolean link_numbers_shown;
    Command last;
    Command last_jump;
    /* For VIEWER_REQUEST_OPEN_GROUP_WINDOW */
    unsigned int request_group;
    /* In notches */
    double scroll_total_x;
    double scroll_total_y;
    gboolean swiping;
    /* The swipe has turned its page, so the rest of it is ignored */
    gboolean swipe_turned;
    guint32 last_scroll_time;
};

static ViewerKeyResult dispatch(Input *input, const InputTarget *target,
    guint keyval);
/* Records the Command as the last (jump) Command if it is one, then executes it */
static ViewerRequest run_command(Input *input, const InputTarget *target,
    Command command, unsigned int flags);
static ViewerRequest execute(Input *input, const InputTarget *target,
    Command command);
static int page_turn_direction(CommandKind kind);
static void clear_pending(Input *input);
static void update_pending_text(Input *input);
static gboolean is_digit(guint keyval);
static int take_wheel_pages(Input *input);
static int take_swipe_page(Input *input);
static void reset_swipe(Input *input);
static void reset_scroll_totals(Input *input);

Input *input_new(const Keymap *keymap)
{
    Input *input = g_new0(Input, 1);

    input->keymap = keymap;
    input->mode = MODE_NORMAL;
    input->keys_size = MAX(keymap_max_keys(keymap), 1);
    input->keys = g_new0(guint, input->keys_size);
    input->pending = g_string_new(NULL);

    return input;
}

void input_free(Input *input)
{
    if (input == NULL) {
        return;
    }

    g_string_free(input->pending, TRUE);
    g_free(input->keys);
    g_free(input);
}

ViewerKeyResult input_feed(Input *input, const InputTarget *target,
    guint keyval)
{
    keyval = keymap_main_key(keyval);

    if (keymap_is_modifier(keyval) ||
        (is_digit(keyval) && input->open_digits >= KEYMAP_MAX_DIGITS)) {
        return (ViewerKeyResult){0};
    }

    return dispatch(input, target, keyval);
}

ViewerChanges input_scroll(Input *input, const InputTarget *target,
    const ViewerScroll *scroll)
{
    ViewerCursor *mark = group_selection_current_mark(target->selection);
    const Viewport *viewport = target->viewport;
    const guint32 since_last = scroll->time - input->last_scroll_time;

    if (scroll->zoom && mark->slide_mode) {
        return 0;
    }

    input->last_scroll_time = scroll->time;

    const double notch = scroll->pixels ? NOTCH_PIXELS : 1.0;

    if (!mark->slide_mode) {
        reset_scroll_totals(input);
        if (scroll->zoom) {
            viewport_zoom(viewport, mark, -scroll->dy / notch);
        } else if (scroll->pixels) {
            viewport_scroll_pixels(viewport, mark,
                -scroll->dx * TOUCHPAD_SPEED, scroll->dy * TOUCHPAD_SPEED);
        } else {
            viewport_scroll(viewport, mark, -scroll->dx, scroll->dy);
        }
        return VIEWER_MARKS;
    }

    const gboolean swipe = input->swiping && scroll->pixels;

    if (swipe && since_last >= SWIPE_GAP_MS) {
        reset_swipe(input);
    }

    input->scroll_total_x += scroll->dx / notch;
    input->scroll_total_y += scroll->dy / notch;

    const int pages = swipe ? take_swipe_page(input) : take_wheel_pages(input);
    if (pages == 0) {
        return 0;
    }

    viewport_turn_pages(viewport, mark, pages);

    return VIEWER_MARKS;
}

void input_scroll_begin(Input *input)
{
    input->swiping = TRUE;
    reset_swipe(input);
}

void input_scroll_end(Input *input)
{
    input->swiping = FALSE;
    reset_swipe(input);
}

const char *input_pending(const Input *input)
{
    return input->pending->str;
}

gboolean input_link_numbers_shown(const Input *input)
{
    return input->link_numbers_shown;
}

/*
 * Adds the key to the pending keys and runs the Command they complete, if
 * any.
 */
static ViewerKeyResult dispatch(Input *input, const InputTarget *target,
    guint keyval)
{
    ViewerKeyResult result = {.changes = VIEWER_STATUS};
    const gboolean link_numbers_were_shown = input->link_numbers_shown;
    KeymapMatch found;

    g_assert(input->n_keys < input->keys_size);
    input->keys[input->n_keys++] = keyval;
    found = keymap_match(input->keymap, input->mode, input->keys,
        input->n_keys);
    input->link_numbers_shown = FALSE;

    if (found.command.kind != COMMAND_NONE) {
        clear_pending(input);
        result.request = run_command(input, target, found.command,
            found.flags);
        if (result.request == VIEWER_REQUEST_NONE) {
            result.changes = VIEWER_MARKS;
        } else if (result.request == VIEWER_REQUEST_OPEN_GROUP_WINDOW) {
            result.group = input->request_group;
        }
    } else if (found.partial) {
        input->open_digits = found.open_digits;
        input->link_numbers_shown = found.following;
    } else {
        clear_pending(input);
    }

    /* VIEWER_MARKS redraws this frame too */
    if (input->link_numbers_shown != link_numbers_were_shown &&
        !(result.changes & VIEWER_MARKS)) {
        result.changes |= VIEWER_FRAME;
    }

    update_pending_text(input);

    return result;
}

static ViewerRequest run_command(Input *input, const InputTarget *target,
    Command command, unsigned int flags)
{
    if (flags & KEYMAP_REPEATABLE) {
        input->last = command;
    }
    if (flags & KEYMAP_JUMP) {
        input->last_jump = command;
    }

    return execute(input, target, command);
}

static ViewerRequest execute(Input *input, const InputTarget *target,
    Command command)
{
    GroupSelection *selection = target->selection;
    ViewerCursor *mark = group_selection_current_mark(selection);
    const Viewport *viewport = target->viewport;
    Search *search = target->search;
    const double count = command.count;
    const int direction = page_turn_direction(command.kind);

    /* In Slide mode, every movement Command turns pages instead */
    if (mark->slide_mode && direction != 0) {
        viewport_turn_pages(viewport, mark, direction * (int)command.count);
        return VIEWER_REQUEST_NONE;
    }

    switch (command.kind) {
    case COMMAND_NONE:
        break;
    case COMMAND_MOVE_DOWN:
        viewport_scroll(viewport, mark, 0, count);
        break;
    case COMMAND_MOVE_UP:
        viewport_scroll(viewport, mark, 0, -count);
        break;
    case COMMAND_MOVE_LEFT:
        viewport_scroll(viewport, mark, count, 0);
        break;
    case COMMAND_MOVE_RIGHT:
        viewport_scroll(viewport, mark, -count, 0);
        break;
    case COMMAND_HALF_PAGE_DOWN:
        viewport_scroll_pages(viewport, mark, count / 2.0);
        break;
    case COMMAND_HALF_PAGE_UP:
        viewport_scroll_pages(viewport, mark, -count / 2.0);
        break;
    case COMMAND_ZOOM_IN:
        viewport_zoom(viewport, mark, count);
        break;
    case COMMAND_ZOOM_OUT:
        viewport_zoom(viewport, mark, -count);
        break;
    case COMMAND_SEARCH_NEXT:
        search_seek(search, mark->current_page, (int)command.count);
        break;
    case COMMAND_SEARCH_PREVIOUS:
        search_seek(search, mark->current_page, -(int)command.count);
        break;
    case COMMAND_RESET_ZOOM:
        viewport_reset_zoom(viewport, mark);
        break;
    case COMMAND_TOGGLE_CENTER_MODE:
        viewer_cursor_toggle_center_mode(mark);
        break;
    case COMMAND_TOGGLE_SLIDE_MODE:
        viewport_toggle_slide_mode(viewport, mark);
        break;
    case COMMAND_TOGGLE_DARK_MODE:
        viewer_cursor_toggle_dark_mode(mark);
        break;
    case COMMAND_FIT_WIDTH:
        viewport_fit_width(viewport, mark);
        break;
    case COMMAND_FIT_HEIGHT:
        viewport_fit_height(viewport, mark);
        break;
    case COMMAND_FIRST_PAGE:
        viewport_goto_page(viewport, mark, 0);
        break;
    case COMMAND_LAST_PAGE:
        viewport_goto_page(viewport, mark, target->n_pages - 1);
        break;
    case COMMAND_GOTO_PAGE:
        viewport_goto_page(viewport, mark, (int)command.count - 1);
        break;
    case COMMAND_FOLLOW_LINK:
        target->follow_link(command.count, target->user_data);
        break;
    case COMMAND_SWITCH_MARK:
        group_selection_switch_mark(selection, command.index);
        break;
    case COMMAND_PREVIOUS_MARK:
        group_selection_switch_to_previous_mark(selection);
        break;
    case COMMAND_CLEAR_MARK:
        group_selection_clear_mark(selection, command.index);
        break;
    case COMMAND_SWAP_MARK:
        group_selection_swap_mark(selection, command.index);
        break;
    case COMMAND_OVERWRITE_MARK:
        group_selection_overwrite_mark(selection, command.index);
        break;
    case COMMAND_SWITCH_GROUP:
        group_selection_switch_group(selection, command.index);
        break;
    case COMMAND_PREVIOUS_GROUP:
        group_selection_switch_to_previous_group(selection);
        break;
    case COMMAND_SWAP_GROUP:
        group_selection_swap_group(selection, command.index);
        break;
    case COMMAND_OVERWRITE_GROUP:
        group_selection_overwrite_group(selection, command.index);
        break;
    case COMMAND_OPEN_GROUP_WINDOW:
        input->request_group = command.index;
        return VIEWER_REQUEST_OPEN_GROUP_WINDOW;
    case COMMAND_REPEAT:
        /* Never itself repeatable, so this does not recurse further */
        execute(input, target, input->last);
        break;
    case COMMAND_REPEAT_JUMP:
        execute(input, target, input->last_jump);
        break;
    case COMMAND_SHOW_SEARCH:
        return VIEWER_REQUEST_SHOW_SEARCH;
    case COMMAND_OPEN_FILE:
        return VIEWER_REQUEST_OPEN_FILE;
    case COMMAND_RELOAD:
        return VIEWER_REQUEST_RELOAD;
    case COMMAND_TOGGLE_OUTLINE:
        if (input->mode == MODE_OUTLINE) {
            input->mode = MODE_NORMAL;
            return VIEWER_REQUEST_CLOSE_OUTLINE;
        }
        input->mode = MODE_OUTLINE;
        return VIEWER_REQUEST_OPEN_OUTLINE;
    case COMMAND_OUTLINE_NEXT:
        return VIEWER_REQUEST_OUTLINE_NEXT;
    case COMMAND_OUTLINE_PREVIOUS:
        return VIEWER_REQUEST_OUTLINE_PREVIOUS;
    case COMMAND_OUTLINE_FOCUS_FILTER:
        return VIEWER_REQUEST_OUTLINE_FOCUS_FILTER;
    case COMMAND_OUTLINE_ACTIVATE:
        return VIEWER_REQUEST_OUTLINE_ACTIVATE;
    case COMMAND_TOGGLE_FULLSCREEN:
        return VIEWER_REQUEST_TOGGLE_FULLSCREEN;
    case COMMAND_SHOW_HELP:
        return VIEWER_REQUEST_SHOW_HELP;
    }

    return VIEWER_REQUEST_NONE;
}

/* +1 for a movement Command forward, -1 back, and 0 for any other Command */
static int page_turn_direction(CommandKind kind)
{
    switch (kind) {
    case COMMAND_MOVE_DOWN:
    case COMMAND_HALF_PAGE_DOWN:
    case COMMAND_MOVE_RIGHT:
        return 1;
    case COMMAND_MOVE_UP:
    case COMMAND_HALF_PAGE_UP:
    case COMMAND_MOVE_LEFT:
        return -1;
    default:
        return 0;
    }
}

static void clear_pending(Input *input)
{
    input->n_keys = 0;
    input->open_digits = 0;
}

static void update_pending_text(Input *input)
{
    g_string_truncate(input->pending, 0);

    for (guint i = 0; i < input->n_keys; i++) {
        keymap_append_key(input->pending, input->keys[i]);
    }
}

static gboolean is_digit(guint keyval)
{
    return keyval >= GDK_KEY_0 && keyval <= GDK_KEY_9;
}

static int take_wheel_pages(Input *input)
{
    const double x = trunc(input->scroll_total_x);
    const double y = trunc(input->scroll_total_y);

    input->scroll_total_x -= x;
    input->scroll_total_y -= y;

    return (int)x + (int)y;
}

static int take_swipe_page(Input *input)
{
    const double x = input->scroll_total_x;
    const double y = input->scroll_total_y;
    const double total = fabs(x) > fabs(y) ? x : y;

    if (input->swipe_turned || fabs(total) < 1) {
        return 0;
    }

    input->swipe_turned = TRUE;
    return total > 0 ? 1 : -1;
}

static void reset_swipe(Input *input)
{
    input->swipe_turned = FALSE;
    reset_scroll_totals(input);
}

static void reset_scroll_totals(Input *input)
{
    input->scroll_total_x = 0;
    input->scroll_total_y = 0;
}
