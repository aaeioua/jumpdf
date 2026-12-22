#pragma once

#include <glib.h>

#define KEYMAP_MAX_DIGITS 4

typedef enum {
    COMMAND_NONE,
    COMMAND_MOVE_DOWN,
    COMMAND_MOVE_UP,
    COMMAND_MOVE_LEFT,
    COMMAND_MOVE_RIGHT,
    COMMAND_HALF_PAGE_DOWN,
    COMMAND_HALF_PAGE_UP,
    COMMAND_ZOOM_IN,
    COMMAND_ZOOM_OUT,
    COMMAND_SEARCH_NEXT,
    COMMAND_SEARCH_PREVIOUS,
    COMMAND_RESET_ZOOM,
    COMMAND_TOGGLE_CENTER_MODE,
    COMMAND_TOGGLE_SLIDE_MODE,
    COMMAND_TOGGLE_DARK_MODE,
    COMMAND_FIT_WIDTH,
    COMMAND_FIT_HEIGHT,
    COMMAND_FIRST_PAGE,
    COMMAND_LAST_PAGE,
    COMMAND_GOTO_PAGE,
    COMMAND_FOLLOW_LINK,
    COMMAND_SWITCH_MARK,
    COMMAND_PREVIOUS_MARK,
    COMMAND_CLEAR_MARK,
    COMMAND_SWAP_MARK,
    COMMAND_OVERWRITE_MARK,
    COMMAND_SWITCH_GROUP,
    COMMAND_PREVIOUS_GROUP,
    COMMAND_SWAP_GROUP,
    COMMAND_OVERWRITE_GROUP,
    COMMAND_OPEN_GROUP_WINDOW,
    COMMAND_REPEAT,
    COMMAND_REPEAT_JUMP,
    COMMAND_SHOW_SEARCH,
    COMMAND_OPEN_FILE,
    COMMAND_RELOAD,
    COMMAND_TOGGLE_OUTLINE,
    COMMAND_OUTLINE_NEXT,
    COMMAND_OUTLINE_PREVIOUS,
    COMMAND_OUTLINE_FOCUS_FILTER,
    COMMAND_OUTLINE_ACTIVATE,
    COMMAND_TOGGLE_FULLSCREEN,
    COMMAND_SHOW_HELP,
} CommandKind;

typedef struct {
    CommandKind kind;
    unsigned int count;
    unsigned int index;
} Command;

typedef enum {
    MODE_NORMAL = 1 << 0,
    MODE_OUTLINE = 1 << 1,
} Mode;

typedef enum {
    KEYMAP_REPEATABLE = 1 << 0,
    KEYMAP_JUMP = 1 << 1,
} KeymapFlags;

typedef struct Keymap Keymap;

typedef struct {
    /* The Command's name or NULL for headers */
    const char *name;
    gchar *keys;
    const char *description;
    int indent;
} KeymapHelpRow;

typedef struct {
    Command command;
    unsigned int flags;
    /* The keys are a proper prefix of some Keybinding */
    gboolean partial;
    /* The most digits a partial match's trailing Count or <number> has */
    guint open_digits;
    /* The keys start follow_link's Keybinding */
    gboolean following;
} KeymapMatch;

/* The default Keybindings */
Keymap *keymap_new(void);
void keymap_free(Keymap *keymap);
/* TRUE if every Command has the same Keybindings in the same order */
gboolean keymap_equal(const Keymap *a, const Keymap *b);

/* Returns FALSE with no change if no Command has that name */
gboolean keymap_set(Keymap *keymap, const char *name,
    const char *const *keybindings);
/* Resolve any clashes in the Keybindings */
void keymap_resolve(Keymap *keymap);

KeymapMatch keymap_match(const Keymap *keymap, Mode mode, const guint *keys,
    guint n_keys);
guint keymap_max_keys(const Keymap *keymap);
void keymap_append_key(GString *out, guint keyval);
gboolean keymap_is_modifier(guint keyval);
/* The main-row key a keypad key stands for, or `keyval` if it isn't one */
guint keymap_main_key(guint keyval);

GArray *keymap_help(const Keymap *keymap);
void keymap_help_free(GArray *rows);
