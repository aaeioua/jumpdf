#include <string.h>

#include <gtk/gtk.h>

#include "keymap.h"

#define N_COMMANDS (COMMAND_SHOW_HELP + 1)
#define MAX_DEFAULTS 2

typedef enum {
    PLACEHOLDER_NONE,
    PLACEHOLDER_INDEX,
    PLACEHOLDER_NUMBER,
} Placeholder;

typedef struct {
    const char *name;
    const char *defaults[MAX_DEFAULTS];
    const char *description;
    int indent;
    /* The Modes it is active in */
    unsigned int modes;
    /* A Count may precede it */
    gboolean counted;
    Placeholder placeholder;
    KeymapFlags flags;
} CommandInfo;

#define NORMAL MODE_NORMAL
#define OUTLINE MODE_OUTLINE
#define NONE PLACEHOLDER_NONE
#define INDEX PLACEHOLDER_INDEX
#define NUMBER PLACEHOLDER_NUMBER
#define REPEATABLE KEYMAP_REPEATABLE
#define REPEATABLE_JUMP (KEYMAP_REPEATABLE | KEYMAP_JUMP)

static const CommandInfo commands[N_COMMANDS] = {
    [COMMAND_MOVE_DOWN] = {"move_down", {"j", "<Down>"}, "Move down", 1, NORMAL, TRUE, NONE, REPEATABLE},
    [COMMAND_MOVE_UP] = {"move_up", {"k", "<Up>"}, "Move up", 1, NORMAL, TRUE, NONE, REPEATABLE},
    [COMMAND_MOVE_LEFT] = {"move_left", {"h", "<Left>"}, "Move left (not in center mode)", 1, NORMAL, TRUE, NONE, REPEATABLE},
    [COMMAND_MOVE_RIGHT] = {"move_right", {"l", "<Right>"}, "Move right (not in center mode)", 1, NORMAL, TRUE, NONE, REPEATABLE},
    [COMMAND_HALF_PAGE_DOWN] = {"half_page_down", {"d", "<PgDn>"}, "Move down half a page", 1, NORMAL, TRUE, NONE, REPEATABLE},
    [COMMAND_HALF_PAGE_UP] = {"half_page_up", {"u", "<PgUp>"}, "Move up half a page", 1, NORMAL, TRUE, NONE, REPEATABLE},
    [COMMAND_ZOOM_IN] = {"zoom_in", {"+"}, "Zoom in (not in slide mode)", 1, NORMAL, TRUE, NONE, REPEATABLE},
    [COMMAND_ZOOM_OUT] = {"zoom_out", {"-"}, "Zoom out (not in slide mode)", 1, NORMAL, TRUE, NONE, REPEATABLE},
    [COMMAND_SEARCH_NEXT] = {"search_next", {"n"}, "Go to the next page containing the search text", 1, NORMAL, TRUE, NONE, REPEATABLE},
    [COMMAND_SEARCH_PREVIOUS] = {"search_previous", {"N"}, "Go to the previous page containing the search text", 1, NORMAL, TRUE, NONE, REPEATABLE},
    [COMMAND_RESET_ZOOM] = {"reset_zoom", {"0"}, "Reset zoom (not in slide mode)", 0, NORMAL, FALSE, NONE, 0},
    [COMMAND_TOGGLE_CENTER_MODE] = {"toggle_center_mode", {"c"}, "Toggle center mode", 0, NORMAL, FALSE, NONE, 0},
    [COMMAND_TOGGLE_SLIDE_MODE] = {"toggle_slide_mode", {"S"}, "Toggle slide mode", 0, NORMAL, FALSE, NONE, 0},
    [COMMAND_TOGGLE_DARK_MODE] = {"toggle_dark_mode", {"b"}, "Toggle dark mode", 0, NORMAL, FALSE, NONE, 0},
    [COMMAND_FIT_WIDTH] = {"fit_width", {"s"}, "Fit horizontally to page (not in slide mode)", 0, NORMAL, FALSE, NONE, 0},
    [COMMAND_FIT_HEIGHT] = {"fit_height", {"a"}, "Fit vertically to page (not in slide mode)", 0, NORMAL, FALSE, NONE, 0},
    [COMMAND_FIRST_PAGE] = {"first_page", {"gg", "<Home>"}, "Go to the first page", 0, NORMAL, FALSE, NONE, 0},
    [COMMAND_LAST_PAGE] = {"last_page", {"G", "<End>"}, "Go to the last page", 0, NORMAL, FALSE, NONE, 0},
    [COMMAND_GOTO_PAGE] = {"goto_page", {"<number>G"}, "Go to page <number>", 0, NORMAL, FALSE, NUMBER, 0},
    [COMMAND_FOLLOW_LINK] = {"follow_link", {"f<number><Enter>"}, "Show link numbers and follow link <number>", 0, NORMAL, FALSE, NUMBER, 0},
    [COMMAND_SWITCH_MARK] = {"switch_mark", {"m<1-9>"}, "Switch to mark <1-9>, setting it to the current Mark if empty", 0, NORMAL, FALSE, INDEX, 0},
    [COMMAND_PREVIOUS_MARK] = {"previous_mark", {"mn"}, "Switch to the previous mark", 0, NORMAL, FALSE, NONE, REPEATABLE_JUMP},
    [COMMAND_CLEAR_MARK] = {"clear_mark", {"mc<1-9>"}, "Clear mark <1-9>", 0, NORMAL, FALSE, INDEX, 0},
    [COMMAND_SWAP_MARK] = {"swap_mark", {"ms<1-9>"}, "Swap the current mark with mark <1-9> and switch to it", 0, NORMAL, FALSE, INDEX, 0},
    [COMMAND_OVERWRITE_MARK] = {"overwrite_mark", {"mo<1-9>"}, "Overwrite mark <1-9> with the current Mark and switch to it", 0, NORMAL, FALSE, INDEX, 0},
    [COMMAND_SWITCH_GROUP] = {"switch_group", {"g<1-9>"}, "Switch to group <1-9>, copying the current Mark if it has none", 0, NORMAL, FALSE, INDEX, 0},
    [COMMAND_PREVIOUS_GROUP] = {"previous_group", {"gn"}, "Switch to the previous group", 0, NORMAL, FALSE, NONE, REPEATABLE_JUMP},
    [COMMAND_SWAP_GROUP] = {"swap_group", {"gs<1-9>"}, "Swap the current group with group <1-9> and switch to it", 0, NORMAL, FALSE, INDEX, 0},
    [COMMAND_OVERWRITE_GROUP] = {"overwrite_group", {"go<1-9>"}, "Overwrite group <1-9> with the current group and switch to it", 0, NORMAL, FALSE, INDEX, 0},
    [COMMAND_OPEN_GROUP_WINDOW] = {"open_group_window", {"gw<1-9>"}, "Open group <1-9> in a new window", 0, NORMAL, FALSE, INDEX, 0},
    [COMMAND_REPEAT] = {"repeat", {"."}, "Repeat the last zoom, scroll, search or jump command", 0, NORMAL, FALSE, NONE, 0},
    [COMMAND_REPEAT_JUMP] = {"repeat_jump", {","}, "Repeat the last jump command (previous mark or group)", 0, NORMAL, FALSE, NONE, 0},
    [COMMAND_SHOW_SEARCH] = {"show_search", {"/"}, "Show search dialog (Enter searches, Esc hides it)", 0, NORMAL, FALSE, NONE, 0},
    [COMMAND_OPEN_FILE] = {"open_file", {"o"}, "Open file chooser", 0, NORMAL, FALSE, NONE, 0},
    [COMMAND_RELOAD] = {"reload", {"R"}, "Reload the document", 0, NORMAL, FALSE, NONE, 0},
    [COMMAND_TOGGLE_OUTLINE] = {"toggle_outline", {"<Tab>"}, "Toggle table of contents", 0, NORMAL | OUTLINE, FALSE, NONE, 0},
    [COMMAND_OUTLINE_NEXT] = {"outline_next", {"j"}, "Move down in table of contents", 1, OUTLINE, FALSE, NONE, 0},
    [COMMAND_OUTLINE_PREVIOUS] = {"outline_previous", {"k"}, "Move up in table of contents", 1, OUTLINE, FALSE, NONE, 0},
    [COMMAND_OUTLINE_FOCUS_FILTER] = {"outline_focus_filter", {"/"}, "Focus the outline filter (Esc returns to the outline)", 1, OUTLINE, FALSE, NONE, 0},
    [COMMAND_OUTLINE_ACTIVATE] = {"outline_activate", {"<Enter>"}, "Go to the selected entry", 1, OUTLINE, FALSE, NONE, 0},
    [COMMAND_TOGGLE_FULLSCREEN] = {"toggle_fullscreen", {"<F11>"}, "Toggle fullscreen", 0, NORMAL, FALSE, NONE, 0},
    [COMMAND_SHOW_HELP] = {"show_help", {"?"}, "Show help dialog", 0, NORMAL, FALSE, NONE, 0},
};

#undef NORMAL
#undef OUTLINE
#undef NONE
#undef INDEX
#undef NUMBER
#undef REPEATABLE
#undef REPEATABLE_JUMP

typedef struct {
    const char *name;
    guint keyval;
} ShortName;

typedef struct {
    guint keypad;
    guint main_row;
} KeypadKey;

/* Keypad keys that type no character */
static const KeypadKey keypad_keys[] = {
    {GDK_KEY_KP_Enter, GDK_KEY_Return},
    {GDK_KEY_KP_Tab, GDK_KEY_Tab},
    {GDK_KEY_KP_Home, GDK_KEY_Home},
    {GDK_KEY_KP_Left, GDK_KEY_Left},
    {GDK_KEY_KP_Up, GDK_KEY_Up},
    {GDK_KEY_KP_Right, GDK_KEY_Right},
    {GDK_KEY_KP_Down, GDK_KEY_Down},
    {GDK_KEY_KP_Page_Up, GDK_KEY_Page_Up},
    {GDK_KEY_KP_Page_Down, GDK_KEY_Page_Down},
    {GDK_KEY_KP_End, GDK_KEY_End},
};

/* Written <Name> */
static const ShortName short_names[] = {
    {"Down", GDK_KEY_Down},
    {"Up", GDK_KEY_Up},
    {"Left", GDK_KEY_Left},
    {"Right", GDK_KEY_Right},
    {"PgDn", GDK_KEY_Page_Down},
    {"PgUp", GDK_KEY_Page_Up},
    {"Home", GDK_KEY_Home},
    {"End", GDK_KEY_End},
    {"Tab", GDK_KEY_Tab},
    {"Enter", GDK_KEY_Return},
    {"F11", GDK_KEY_F11},
    {"Space", GDK_KEY_space},
    {"Esc", GDK_KEY_Escape},
    {"Backspace", GDK_KEY_BackSpace},
};

typedef enum {
    TOKEN_KEY,
    /* <1-9> */
    TOKEN_INDEX,
    /* <number> */
    TOKEN_NUMBER,
    /* The Count a counted Command may start with */
    TOKEN_COUNT,
} TokenKind;

typedef struct {
    TokenKind kind;
    /* For TOKEN_KEY */
    guint keyval;
} Token;

typedef struct {
    gchar *text;
    GArray *tokens;
    /* If written in [Keybindings] */
    gboolean yours;
} Keybinding;

struct Keymap {
    /* Indexed by CommandKind */
    GPtrArray *keybindings[N_COMMANDS];
};

typedef enum {
    MATCH_NONE,
    MATCH_PARTIAL,
    MATCH_COMPLETE,
} Match;

/* Data for a Keybinding while resolving clashes */
typedef struct {
    CommandKind kind;
    Keybinding *keybinding;
    gboolean dropped;
} Entry;

/*
 * A Keybinding as the tokens that typed keys go through, with TOKEN_COUNT in
 * front if a Count may come first. Its states are 2 * t (about to start
 * token t) and 2 * t + 1 (inside token t's digits). 2 * len is complete.
 */
typedef struct {
    GArray *tokens;
    guint n_states;
} Pattern;

static CommandKind command_named(const char *name);
static Keybinding *keybinding_new(const CommandInfo *info, const char *text,
    GString *reason);
static void keybinding_free(gpointer data);
static gboolean keybinding_equal(const Keybinding *a, const Keybinding *b);
static GArray *parse_keys(const char *text, GString *reason);
static gboolean parse_token(const char **cursor, Token *token,
    GString *reason);
static gboolean parse_name(const char *name, Token *token, GString *reason);
static gboolean check_keys(const CommandInfo *info, const GArray *tokens,
    GString *reason);
static gboolean has_keybinding(const GPtrArray *keybindings,
    const Keybinding *keybinding);
static void append_keybinding(GString *out, const Keybinding *keybinding);
static gboolean is_bound(const Keymap *keymap, CommandKind kind);
static GArray *entries(const Keymap *keymap, gboolean yours);
static gboolean entries_clash(const Entry *a, const Entry *b);
static Pattern pattern_new(CommandKind kind, const Keybinding *keybinding);
static guint pattern_closure(const Pattern *pattern, guint state,
    guint closure[2]);
static guint pattern_step(const Pattern *pattern, guint state, guint keyval);
static gboolean pattern_complete(const Pattern *pattern, guint state);
static void add_keyvals(GArray *alphabet, const Pattern *pattern);
static Match match_keybinding(const Keybinding *keybinding, gboolean counted,
    const guint *keys, guint n_keys, Command *command, guint *open_digits);
static guint match_number(const guint *keys, guint n_keys, guint k,
    unsigned int *number);
static gboolean is_digit(guint keyval);
static gboolean is_index_digit(guint keyval);

Keymap *keymap_new(void)
{
    Keymap *keymap = g_new0(Keymap, 1);
    GString *reason = g_string_new(NULL);

    for (CommandKind kind = 1; kind < N_COMMANDS; kind++) {
        const CommandInfo *info = &commands[kind];

        keymap->keybindings[kind] = g_ptr_array_new_with_free_func(
            keybinding_free);
        for (gsize d = 0; d < MAX_DEFAULTS && info->defaults[d] != NULL; d++) {
            Keybinding *keybinding = keybinding_new(info, info->defaults[d],
                reason);

            g_ptr_array_add(keymap->keybindings[kind], keybinding);
        }
    }

    g_string_free(reason, TRUE);
    return keymap;
}

void keymap_free(Keymap *keymap)
{
    if (keymap == NULL) {
        return;
    }

    for (CommandKind kind = 1; kind < N_COMMANDS; kind++) {
        g_ptr_array_unref(keymap->keybindings[kind]);
    }

    g_free(keymap);
}

gboolean keymap_equal(const Keymap *a, const Keymap *b)
{
    for (CommandKind kind = 1; kind < N_COMMANDS; kind++) {
        const GPtrArray *x = a->keybindings[kind];
        const GPtrArray *y = b->keybindings[kind];

        if (x->len != y->len) {
            return FALSE;
        }

        for (guint i = 0; i < x->len; i++) {
            if (!keybinding_equal(g_ptr_array_index(x, i),
                    g_ptr_array_index(y, i))) {
                return FALSE;
            }
        }
    }

    return TRUE;
}

gboolean keymap_set(Keymap *keymap, const char *name,
    const char *const *keybindings)
{
    const CommandKind kind = command_named(name);
    GPtrArray *yours;
    GString *reason;

    if (kind == COMMAND_NONE) {
        g_printerr("Error: \"%s\" in [Keybindings] is not a Command. "
                   "Skipping.\n", name);
        return FALSE;
    }

    yours = g_ptr_array_new_with_free_func(keybinding_free);
    reason = g_string_new(NULL);
    for (gsize i = 0; keybindings[i] != NULL; i++) {
        Keybinding *keybinding = keybinding_new(&commands[kind],
            keybindings[i], reason);

        if (keybinding == NULL) {
            g_printerr("Error: Keybinding \"%s\" in \"%s\" is invalid: %s. "
                       "Skipping.\n", keybindings[i], name, reason->str);
        } else if (has_keybinding(yours, keybinding)) {
            keybinding_free(keybinding);
        } else {
            keybinding->yours = TRUE;
            g_ptr_array_add(yours, keybinding);
        }
    }
    g_string_free(reason, TRUE);

    g_ptr_array_unref(keymap->keybindings[kind]);
    keymap->keybindings[kind] = yours;

    return TRUE;
}

void keymap_resolve(Keymap *keymap)
{
    GArray *yours = entries(keymap, TRUE);
    GArray *defaults = entries(keymap, FALSE);

    for (guint i = 0; i < yours->len; i++) {
        Entry *a = &g_array_index(yours, Entry, i);

        for (guint j = i + 1; j < yours->len; j++) {
            Entry *b = &g_array_index(yours, Entry, j);

            if (entries_clash(a, b)) {
                g_printerr("Error: Keybinding \"%s\" in \"%s\" clashes with "
                           "\"%s\" in \"%s\". Dropping both.\n",
                    a->keybinding->text, commands[a->kind].name,
                    b->keybinding->text, commands[b->kind].name);
                a->dropped = TRUE;
                b->dropped = TRUE;
            }
        }
    }

    for (guint i = 0; i < yours->len; i++) {
        const Entry *a = &g_array_index(yours, Entry, i);

        for (guint j = 0; j < defaults->len && !a->dropped; j++) {
            Entry *b = &g_array_index(defaults, Entry, j);

            b->dropped |= entries_clash(a, b);
        }
    }

    for (guint i = 0; i < yours->len + defaults->len; i++) {
        const Entry *entry = i < yours->len ?
            &g_array_index(yours, Entry, i) :
            &g_array_index(defaults, Entry, i - yours->len);

        if (entry->dropped) {
            g_ptr_array_remove(keymap->keybindings[entry->kind],
                entry->keybinding);
        }
    }

    g_array_free(yours, TRUE);
    g_array_free(defaults, TRUE);
}

KeymapMatch keymap_match(const Keymap *keymap, Mode mode, const guint *keys,
    guint n_keys)
{
    KeymapMatch found = {0};

    for (CommandKind kind = 1; kind < N_COMMANDS; kind++) {
        const CommandInfo *info = &commands[kind];
        const GPtrArray *keybindings = keymap->keybindings[kind];

        if ((info->modes & mode) == 0) {
            continue;
        }

        for (guint i = 0; i < keybindings->len; i++) {
            Command command = {.kind = kind};
            guint open_digits;
            Match match = match_keybinding(g_ptr_array_index(keybindings, i),
                info->counted, keys, n_keys, &command, &open_digits);

            if (match == MATCH_COMPLETE &&
                found.command.kind == COMMAND_NONE) {
                found.command = command;
                found.flags = info->flags;
            } else if (match == MATCH_PARTIAL) {
                found.partial = TRUE;
                found.open_digits = MAX(found.open_digits, open_digits);
                found.following |= kind == COMMAND_FOLLOW_LINK;
            }
        }
    }

    return found;
}

guint keymap_max_keys(const Keymap *keymap)
{
    guint max_keys = 0;

    for (CommandKind kind = 1; kind < N_COMMANDS; kind++) {
        const GPtrArray *keybindings = keymap->keybindings[kind];

        for (guint i = 0; i < keybindings->len; i++) {
            const Keybinding *keybinding = g_ptr_array_index(keybindings, i);
            guint n_keys = commands[kind].counted ? KEYMAP_MAX_DIGITS : 0;

            for (guint t = 0; t < keybinding->tokens->len; t++) {
                const Token *token = &g_array_index(keybinding->tokens, Token,
                    t);
                n_keys += token->kind == TOKEN_NUMBER ? KEYMAP_MAX_DIGITS : 1;
            }
            max_keys = MAX(max_keys, n_keys);
        }
    }

    return max_keys;
}

void keymap_append_key(GString *out, guint keyval)
{
    const gunichar c = gdk_keyval_to_unicode(keyval);
    const char *name;

    for (gsize i = 0; i < G_N_ELEMENTS(short_names); i++) {
        if (short_names[i].keyval == keyval) {
            g_string_append_printf(out, "<%s>", short_names[i].name);
            return;
        }
    }

    /* Only a key that the character stands for is shown as the character */
    if (keyval != GDK_KEY_less && c != 0 && !g_unichar_iscntrl(c) &&
        gdk_unicode_to_keyval(c) == keyval) {
        g_string_append_unichar(out, c);
        return;
    }

    name = gdk_keyval_name(keyval);
    if (name != NULL) {
        g_string_append_printf(out, "<%s>", name);
    } else {
        g_string_append_printf(out, "<%#x>", keyval);
    }
}

/* As X11's IsModifierKey */
gboolean keymap_is_modifier(guint keyval)
{
    return (keyval >= GDK_KEY_Shift_L && keyval <= GDK_KEY_Hyper_R) ||
        (keyval >= GDK_KEY_ISO_Lock && keyval <= GDK_KEY_ISO_Level5_Lock) ||
        keyval == GDK_KEY_Mode_switch ||
        keyval == GDK_KEY_Num_Lock;
}

guint keymap_main_key(guint keyval)
{
    if (keyval < GDK_KEY_KP_Space || keyval > GDK_KEY_KP_Equal) {
        return keyval;
    }

    for (gsize i = 0; i < G_N_ELEMENTS(keypad_keys); i++) {
        if (keypad_keys[i].keypad == keyval) {
            return keypad_keys[i].main_row;
        }
    }

    const gunichar c = gdk_keyval_to_unicode(keyval);

    return c != 0 ? gdk_unicode_to_keyval(c) : keyval;
}

GArray *keymap_help(const Keymap *keymap)
{
    GArray *rows = g_array_new(FALSE, FALSE, sizeof(KeymapHelpRow));
    gboolean any_counted = FALSE;
    /* The outline Commands can only be reached through toggle_outline */
    const unsigned int reachable = MODE_NORMAL |
        (is_bound(keymap, COMMAND_TOGGLE_OUTLINE) ? MODE_OUTLINE : 0);

    for (CommandKind kind = 1; kind < N_COMMANDS; kind++) {
        any_counted |= commands[kind].counted && is_bound(keymap, kind);
    }

    if (any_counted) {
        const KeymapHelpRow header = {
            .name = NULL,
            .keys = g_strdup("<number><command>"),
            .description = "Repeats <command> <number> times",
            .indent = 0,
        };
        g_array_append_val(rows, header);
    }

    for (CommandKind kind = 1; kind < N_COMMANDS; kind++) {
        const CommandInfo *info = &commands[kind];
        const GPtrArray *keybindings = keymap->keybindings[kind];
        GString *keys;
        KeymapHelpRow row;

        if (!is_bound(keymap, kind) || (info->modes & reachable) == 0) {
            continue;
        }

        keys = g_string_new(NULL);
        for (guint i = 0; i < keybindings->len; i++) {
            if (i > 0) {
                g_string_append(keys, ", ");
            }
            append_keybinding(keys, g_ptr_array_index(keybindings, i));
        }

        row.name = info->name;
        row.keys = g_string_free(keys, FALSE);
        row.description = info->description;
        row.indent = info->indent;
        g_array_append_val(rows, row);
    }

    return rows;
}

void keymap_help_free(GArray *rows)
{
    for (guint i = 0; i < rows->len; i++) {
        g_free(g_array_index(rows, KeymapHelpRow, i).keys);
    }

    g_array_free(rows, TRUE);
}

static CommandKind command_named(const char *name)
{
    for (CommandKind kind = 1; kind < N_COMMANDS; kind++) {
        if (strcmp(commands[kind].name, name) == 0) {
            return kind;
        }
    }

    return COMMAND_NONE;
}

/* Returns NULL with why in `reason` if `text` isn't a valid Keybinding */
static Keybinding *keybinding_new(const CommandInfo *info, const char *text,
    GString *reason)
{
    GArray *tokens = parse_keys(text, reason);
    Keybinding *keybinding;

    if (tokens == NULL) {
        return NULL;
    } else if (!check_keys(info, tokens, reason)) {
        g_array_unref(tokens);
        return NULL;
    }

    keybinding = g_new0(Keybinding, 1);
    keybinding->text = g_strdup(text);
    keybinding->tokens = tokens;

    return keybinding;
}

static void keybinding_free(gpointer data)
{
    Keybinding *keybinding = data;

    g_free(keybinding->text);
    g_array_unref(keybinding->tokens);
    g_free(keybinding);
}

static gboolean keybinding_equal(const Keybinding *a, const Keybinding *b)
{
    if (a->tokens->len != b->tokens->len) {
        return FALSE;
    }

    for (guint t = 0; t < a->tokens->len; t++) {
        const Token *x = &g_array_index(a->tokens, Token, t);
        const Token *y = &g_array_index(b->tokens, Token, t);

        if (x->kind != y->kind || x->keyval != y->keyval) {
            return FALSE;
        }
    }

    return TRUE;
}

/* Returns NULL, with why in `reason`, if `text` isn't well-formed notation */
static GArray *parse_keys(const char *text, GString *reason)
{
    GArray *tokens;
    const char *s = text;

    if (!g_utf8_validate(text, -1, NULL)) {
        g_string_assign(reason, "it isn't valid UTF-8");
        return NULL;
    } else if (*s == '\0') {
        g_string_assign(reason, "it is empty");
        return NULL;
    }

    tokens = g_array_new(FALSE, FALSE, sizeof(Token));
    while (*s != '\0') {
        Token token;

        if (!parse_token(&s, &token, reason)) {
            g_array_unref(tokens);
            return NULL;
        }
        g_array_append_val(tokens, token);
    }

    return tokens;
}

/* Reads the key at *cursor and moves past it */
static gboolean parse_token(const char **cursor, Token *token, GString *reason)
{
    const char *s = *cursor;
    gunichar c;

    if (*s == '<') {
        const char *end = strchr(s + 1, '>');
        gchar *name;
        gboolean named;

        if (end == NULL) {
            g_string_assign(reason, "\"<\" has no closing \">\"");
            return FALSE;
        }

        name = g_strndup(s + 1, end - (s + 1));
        named = parse_name(name, token, reason);
        g_free(name);
        *cursor = end + 1;

        return named;
    }

    c = g_utf8_get_char(s);
    if (g_unichar_iscntrl(c)) {
        g_string_printf(reason,
            "it has the control character U+%04X; write its key as a <Name>, "
            "such as <Tab>", c);
        return FALSE;
    }

    *token = (Token){TOKEN_KEY, gdk_unicode_to_keyval(c)};
    *cursor = g_utf8_next_char(s);

    return TRUE;
}

/* What goes between < and > */
static gboolean parse_name(const char *name, Token *token, GString *reason)
{
    guint keyval;

    if (strcmp(name, "1-9") == 0) {
        *token = (Token){TOKEN_INDEX, 0};
        return TRUE;
    } else if (strcmp(name, "number") == 0) {
        *token = (Token){TOKEN_NUMBER, 0};
        return TRUE;
    }

    for (gsize i = 0; i < G_N_ELEMENTS(short_names); i++) {
        if (strcmp(name, short_names[i].name) == 0) {
            *token = (Token){TOKEN_KEY, short_names[i].keyval};
            return TRUE;
        }
    }

    keyval = gdk_keyval_from_name(name);
    if (keyval == GDK_KEY_VoidSymbol) {
        g_string_printf(reason, "unknown key name \"%s\"", name);
        return FALSE;
    } else if (keymap_is_modifier(keyval)) {
        /* input_feed ignores them, so they could never be typed */
        g_string_printf(reason, "\"%s\" is a modifier key", name);
        return FALSE;
    }

    *token = (Token){TOKEN_KEY, keymap_main_key(keyval)};

    return TRUE;
}

/* The rules that need the Command: Counts and placeholders */
static gboolean check_keys(const CommandInfo *info, const GArray *tokens,
    GString *reason)
{
    const Token *first = &g_array_index(tokens, Token, 0);
    guint n_indexes = 0;
    guint n_numbers = 0;

    if (first->kind == TOKEN_INDEX ||
        (first->kind == TOKEN_KEY && is_index_digit(first->keyval))) {
        g_string_assign(reason,
            "it starts with 1-9, which would make Counts impossible");
        return FALSE;
    } else if (info->counted && first->kind == TOKEN_KEY &&
        first->keyval == GDK_KEY_0) {
        g_string_printf(reason,
            "it starts with 0, which a Count before \"%s\" would take",
            info->name);
        return FALSE;
    }

    for (guint t = 0; t < tokens->len; t++) {
        const TokenKind kind = g_array_index(tokens, Token, t).kind;

        n_indexes += kind == TOKEN_INDEX;
        n_numbers += kind == TOKEN_NUMBER;
    }

    if (info->placeholder == PLACEHOLDER_INDEX && n_indexes != 1) {
        g_string_printf(reason, "\"%s\" needs exactly one <1-9>",
            info->name);
        return FALSE;
    } else if (info->placeholder != PLACEHOLDER_INDEX && n_indexes > 0) {
        g_string_printf(reason, "\"%s\" takes no <1-9>", info->name);
        return FALSE;
    } else if (info->placeholder == PLACEHOLDER_NUMBER && n_numbers != 1) {
        g_string_printf(reason, "\"%s\" needs exactly one <number>",
            info->name);
        return FALSE;
    } else if (info->placeholder != PLACEHOLDER_NUMBER && n_numbers > 0) {
        g_string_printf(reason, "\"%s\" takes no <number>", info->name);
        return FALSE;
    }

    for (guint t = 0; t < tokens->len; t++) {
        const Token *next = t + 1 < tokens->len ?
            &g_array_index(tokens, Token, t + 1) : NULL;

        if (g_array_index(tokens, Token, t).kind == TOKEN_NUMBER &&
            (next == NULL || next->kind != TOKEN_KEY ||
                is_digit(next->keyval))) {
            g_string_assign(reason,
                "<number> must be followed by a key that isn't a digit");
            return FALSE;
        }
    }

    return TRUE;
}

static gboolean has_keybinding(const GPtrArray *keybindings,
    const Keybinding *keybinding)
{
    for (guint i = 0; i < keybindings->len; i++) {
        if (keybinding_equal(g_ptr_array_index(keybindings, i), keybinding)) {
            return TRUE;
        }
    }

    return FALSE;
}

static void append_keybinding(GString *out, const Keybinding *keybinding)
{
    for (guint t = 0; t < keybinding->tokens->len; t++) {
        const Token *token = &g_array_index(keybinding->tokens, Token, t);

        switch (token->kind) {
        case TOKEN_KEY:
            keymap_append_key(out, token->keyval);
            break;
        case TOKEN_INDEX:
            g_string_append(out, "<1-9>");
            break;
        case TOKEN_NUMBER:
            g_string_append(out, "<number>");
            break;
        case TOKEN_COUNT:
            g_assert_not_reached();
        }
    }
}

static gboolean is_bound(const Keymap *keymap, CommandKind kind)
{
    return keymap->keybindings[kind]->len > 0;
}

static GArray *entries(const Keymap *keymap, gboolean yours)
{
    GArray *found = g_array_new(FALSE, FALSE, sizeof(Entry));

    for (CommandKind kind = 1; kind < N_COMMANDS; kind++) {
        const GPtrArray *keybindings = keymap->keybindings[kind];

        for (guint i = 0; i < keybindings->len; i++) {
            Entry entry = {kind, g_ptr_array_index(keybindings, i), FALSE};

            if (entry.keybinding->yours == yours) {
                g_array_append_val(found, entry);
            }
        }
    }

    return found;
}

/*
 * They clash when they share a Mode and some typed keys complete one while
 * also completing or starting the other.
 */
static gboolean entries_clash(const Entry *a, const Entry *b)
{
    Pattern x, y;
    GArray *alphabet;
    gboolean *seen;
    GArray *queue;
    gboolean clash = FALSE;

    if ((commands[a->kind].modes & commands[b->kind].modes) == 0) {
        return FALSE;
    }

    x = pattern_new(a->kind, a->keybinding);
    y = pattern_new(b->kind, b->keybinding);

    /* Any other key matches neither */
    alphabet = g_array_new(FALSE, FALSE, sizeof(guint));
    for (guint keyval = GDK_KEY_0; keyval <= GDK_KEY_9; keyval++) {
        g_array_append_val(alphabet, keyval);
    }
    add_keyvals(alphabet, &x);
    add_keyvals(alphabet, &y);

    /* Grid of pairs of states, starting with (0, 0) */
    seen = g_new0(gboolean, x.n_states * y.n_states);
    queue = g_array_new(FALSE, FALSE, sizeof(guint));
    g_array_append_val(queue, (guint){0});
    seen[0] = TRUE;

    for (guint q = 0; q < queue->len && !clash; q++) {
        const guint pair = g_array_index(queue, guint, q);
        guint x_closure[2], y_closure[2];
        const guint n_x = pattern_closure(&x, pair / y.n_states, x_closure);
        const guint n_y = pattern_closure(&y, pair % y.n_states, y_closure);

        /* The keys so far lead to both, so each is complete or started */
        for (guint i = 0; i < n_x; i++) {
            clash |= pattern_complete(&x, x_closure[i]);
        }
        for (guint j = 0; j < n_y; j++) {
            clash |= pattern_complete(&y, y_closure[j]);
        }

        for (guint i = 0; i < n_x; i++) {
            for (guint j = 0; j < n_y; j++) {
                for (guint c = 0; c < alphabet->len; c++) {
                    const guint keyval = g_array_index(alphabet, guint, c);
                    const guint next_x = pattern_step(&x, x_closure[i],
                        keyval);
                    const guint next_y = pattern_step(&y, y_closure[j],
                        keyval);
                    guint next;

                    if (next_x == G_MAXUINT || next_y == G_MAXUINT) {
                        continue;
                    }
                    next = next_x * y.n_states + next_y;
                    if (!seen[next]) {
                        seen[next] = TRUE;
                        g_array_append_val(queue, next);
                    }
                }
            }
        }
    }

    g_array_free(queue, TRUE);
    g_free(seen);
    g_array_free(alphabet, TRUE);
    g_array_unref(x.tokens);
    g_array_unref(y.tokens);
    return clash;
}

static Pattern pattern_new(CommandKind kind, const Keybinding *keybinding)
{
    Pattern pattern;

    pattern.tokens = g_array_new(FALSE, FALSE, sizeof(Token));
    if (commands[kind].counted) {
        const Token count = {TOKEN_COUNT, 0};
        g_array_append_val(pattern.tokens, count);
    }
    g_array_append_vals(pattern.tokens, keybinding->tokens->data,
        keybinding->tokens->len);
    pattern.n_states = 2 * (pattern.tokens->len + 1);

    return pattern;
}

/* The state, and the one it leads to without a key, if any. Returns how many. */
static guint pattern_closure(const Pattern *pattern, guint state,
    guint closure[2])
{
    const guint t = state / 2;
    guint n = 0;

    closure[n++] = state;
    if (state % 2 == 1) {
        /* The digits may end here */
        closure[n++] = 2 * (t + 1);
    } else if (t < pattern->tokens->len &&
        g_array_index(pattern->tokens, Token, t).kind == TOKEN_COUNT) {
        /* The Count may be left out */
        closure[n++] = 2 * (t + 1);
    }

    return n;
}

/* The state the key leads to or G_MAXUINT if the key doesn't match */
static guint pattern_step(const Pattern *pattern, guint state, guint keyval)
{
    const guint t = state / 2;
    const Token *token;

    if (state % 2 == 1) {
        return is_digit(keyval) ? state : G_MAXUINT;
    } else if (t == pattern->tokens->len) {
        return G_MAXUINT;
    }

    token = &g_array_index(pattern->tokens, Token, t);
    switch (token->kind) {
    case TOKEN_KEY:
        return keyval == token->keyval ? 2 * (t + 1) : G_MAXUINT;
    case TOKEN_INDEX:
        return is_index_digit(keyval) ? 2 * (t + 1) : G_MAXUINT;
    case TOKEN_NUMBER:
        if (t == 0 ? is_index_digit(keyval) : is_digit(keyval)) {
            return state + 1;
        }
        return G_MAXUINT;
    case TOKEN_COUNT:
        return is_index_digit(keyval) ? state + 1 : G_MAXUINT;
    }

    g_assert_not_reached();
}

static gboolean pattern_complete(const Pattern *pattern, guint state)
{
    return state == 2 * pattern->tokens->len;
}

static void add_keyvals(GArray *alphabet, const Pattern *pattern)
{
    for (guint t = 0; t < pattern->tokens->len; t++) {
        const Token *token = &g_array_index(pattern->tokens, Token, t);

        if (token->kind == TOKEN_KEY) {
            g_array_append_val(alphabet, token->keyval);
        }
    }
}

/*
 * A partial match is a proper prefix of the Keybinding. `counted` lets a
 * Count, which never starts with 0, precede it. Fills in the command's count
 * and index. On a partial match that ends in a Count or <number>,
 * *open_digits is its number of digits.
 */
static Match match_keybinding(const Keybinding *keybinding, gboolean counted,
    const guint *keys, guint n_keys, Command *command, guint *open_digits)
{
    guint k = 0;

    command->count = 1;
    command->index = 0;
    *open_digits = 0;

    if (counted && n_keys > 0 && is_index_digit(keys[0])) {
        k = match_number(keys, n_keys, 0, &command->count);
        if (k == n_keys) {
            *open_digits = k;
            return MATCH_PARTIAL;
        }
    }

    for (guint t = 0; t < keybinding->tokens->len; t++) {
        const Token *token = &g_array_index(keybinding->tokens, Token, t);
        const guint start = k;

        if (k == n_keys) {
            return MATCH_PARTIAL;
        }

        switch (token->kind) {
        case TOKEN_KEY:
            if (keys[k] != token->keyval) {
                return MATCH_NONE;
            }
            k++;
            break;
        case TOKEN_INDEX:
            if (!is_index_digit(keys[k])) {
                return MATCH_NONE;
            }
            command->index = keys[k] - GDK_KEY_1;
            k++;
            break;
        case TOKEN_NUMBER:
            /* Like a Count, a <number> at the start never starts with 0 */
            if (t == 0 && keys[k] == GDK_KEY_0) {
                return MATCH_NONE;
            }
            k = match_number(keys, n_keys, k, &command->count);
            if (k == start) {
                return MATCH_NONE;
            } else if (k == n_keys) {
                *open_digits = k - start;
                return MATCH_PARTIAL;
            }
            break;
        case TOKEN_COUNT:
            g_assert_not_reached();
        }
    }

    return k == n_keys ? MATCH_COMPLETE : MATCH_NONE;
}

/* Returns the index after the digits starting at k */
static guint match_number(const guint *keys, guint n_keys, guint k,
    unsigned int *number)
{
    *number = 0;

    while (k < n_keys && is_digit(keys[k])) {
        *number = *number * 10 + (keys[k] - GDK_KEY_0);
        k++;
    }

    return k;
}

static gboolean is_digit(guint keyval)
{
    return keyval >= GDK_KEY_0 && keyval <= GDK_KEY_9;
}

static gboolean is_index_digit(guint keyval)
{
    return keyval >= GDK_KEY_1 && keyval <= GDK_KEY_9;
}
