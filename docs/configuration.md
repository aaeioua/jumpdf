# Configuration

jumpdf reads its settings from `config.toml` when it starts:

- `~/.config/jumpdf/config.toml` or `$XDG_CONFIG_HOME/jumpdf/config.toml`
- Flatpak: `~/.var/app/io.github.b43NnUNF4vidFYFhpqaLWy2ANawtRbMtUXZY9Pf.jumpdf/config/jumpdf/config.toml`

Every setting is optional, so the file only needs the ones you want to change. A setting that is left out or with an incorrect value uses its default.

## Table of contents

- [Configuration](#configuration)
  - [Table of contents](#table-of-contents)
  - [Quick start](#quick-start)
  - [Settings](#settings)
  - [Status line](#status-line)
  - [Keybindings](#keybindings)
    - [Commands](#commands)
    - [Notation](#notation)
    - [Clashes](#clashes)

## Quick start

Built from source:

```sh
mkdir -p ~/.config/jumpdf
cp /usr/local/share/jumpdf/config.toml ~/.config/jumpdf/
```

Fedora package:

```sh
mkdir -p ~/.config/jumpdf
cp /usr/share/jumpdf/config.toml ~/.config/jumpdf/
```

Nix:

```sh
install -Dm644 "$(dirname "$(realpath "$(command -v jumpdf)")")/../share/jumpdf/config.toml" ~/.config/jumpdf/config.toml
```

Flatpak:

```sh
app=io.github.b43NnUNF4vidFYFhpqaLWy2ANawtRbMtUXZY9Pf.jumpdf
mkdir -p ~/.var/app/$app/config/jumpdf
flatpak run --command=cp $app /app/share/jumpdf/config.toml ~/.var/app/$app/config/jumpdf/
```

## Settings

| Setting | Type | Default | Description |
| --- | --- | --- | --- |
| `file_chooser_initial_folder_path` | String | `"~/Documents"` | The folder the file chooser (<kbd>o</kbd>) opens in. A leading `~` stands for your home folder. |
| `steps` | Integer | `15` | How many steps it takes to scroll through one page. <kbd>j</kbd>, <kbd>k</kbd>, <kbd>h</kbd> and <kbd>l</kbd> move one step, so a higher value scrolls in smaller steps. |
| `default_scale` | Number | `1.0` | The default zoom level. |
| `min_scale` | Number | `0.3` | The smallest scale that zooming out reaches, where `1.0` is 100%. |
| `scale_step` | Number | `0.1` | How much <kbd>+</kbd> and <kbd>-</kbd> change the scale, where `1.0` is 100%. |
| `auto_reload` | Boolean | `false` | Reload a document when its file changes. In the Flatpak, this works only for files in a folder jumpdf has access to (see [Usage](../README.md#usage)). <kbd>R</kbd> reloads any document by hand. |

## Status line

The status line has a left, a middle and a right section. Each section shows its items in order, with `statusline_separator` between them. An item with nothing to show, such as `"Pending keys"` when no keys are pending, is left out along with its separator.

| Setting | Type | Default |
| --- | --- | --- |
| `statusline_left` | Array of items | `["Page", "Search", "Pending keys"]` |
| `statusline_middle` | Array of items | `[]` |
| `statusline_right` | Array of items | `["Center mode", "Slide mode", "Scale", "Mark selection"]` |
| `statusline_separator` | String | `" \| "` |

`[]` leaves a section empty. An item name jumpdf doesn't recognize prints an error and is skipped, and the rest of the section still shows. Item names are case-sensitive.

| Item | Shows |
| --- | --- |
| `"Page"` | The current page and the number of pages. |
| `"Search"` | The search text and which match you are on. |
| `"Pending keys"` | The keys of a command you have started typing. |
| `"Center mode"` | `Center` while center mode is on. |
| `"Slide mode"` | `Slide` while slide mode is on. |
| `"Scale"` | The scale the page is drawn at. |
| `"Mark selection"` | The current group and mark as `group:mark`. |

## Keybindings

`[Keybindings]` sets which keys run each command. Each entry maps a command's name to the full list of its keybindings. A command that's left out keeps its default keybindings. `[]` unbinds a command.

### Commands

| Command | Default Keybindings | Description |
| --- | --- | --- |
| `move_down` | `j`, `<Down>` | Move down |
| `move_up` | `k`, `<Up>` | Move up |
| `move_left` | `h`, `<Left>` | Move left (not in center mode) |
| `move_right` | `l`, `<Right>` | Move right (not in center mode) |
| `half_page_down` | `d`, `<PgDn>` | Move down half a page |
| `half_page_up` | `u`, `<PgUp>` | Move up half a page |
| `zoom_in` | `+` | Zoom in (not in slide mode) |
| `zoom_out` | `-` | Zoom out (not in slide mode) |
| `search_next` | `n` | Go to the next page containing the search text |
| `search_previous` | `N` | Go to the previous page containing the search text |
| `reset_zoom` | `0` | Reset zoom (not in slide mode) |
| `toggle_center_mode` | `c` | Toggle center mode |
| `toggle_slide_mode` | `S` | Toggle slide mode |
| `toggle_dark_mode` | `b` | Toggle dark mode |
| `fit_width` | `s` | Fit horizontally to page (not in slide mode) |
| `fit_height` | `a` | Fit vertically to page (not in slide mode) |
| `first_page` | `gg`, `<Home>` | Go to the first page |
| `last_page` | `G`, `<End>` | Go to the last page |
| `goto_page` | `<number>G` | Go to page \<number> |
| `follow_link` | `f<number><Enter>` | Show link numbers and follow link \<number> |
| `switch_mark` | `m<1-9>` | Switch to mark \<1-9>, setting it to the current Mark if empty |
| `previous_mark` | `mn` | Switch to the previous mark |
| `clear_mark` | `mc<1-9>` | Clear mark \<1-9> |
| `swap_mark` | `ms<1-9>` | Swap the current mark with mark \<1-9> and switch to it |
| `overwrite_mark` | `mo<1-9>` | Overwrite mark \<1-9> with the current Mark and switch to it |
| `switch_group` | `g<1-9>` | Switch to group \<1-9>, copying the current Mark if it has none |
| `previous_group` | `gn` | Switch to the previous group |
| `swap_group` | `gs<1-9>` | Swap the current group with group \<1-9> and switch to it |
| `overwrite_group` | `go<1-9>` | Overwrite group \<1-9> with the current group and switch to it |
| `open_group_window` | `gw<1-9>` | Open group \<1-9> in a new window |
| `repeat` | `.` | Repeat the last zoom, scroll, search or jump command |
| `repeat_jump` | `,` | Repeat the last jump command (previous mark or group) |
| `show_search` | `/` | Show search dialog (Enter searches, Esc hides it) |
| `open_file` | `o` | Open file chooser |
| `reload` | `R` | Reload the document |
| `toggle_outline` | `<Tab>` | Toggle table of contents |
| `outline_next` | `j` | Move down in table of contents |
| `outline_previous` | `k` | Move up in table of contents |
| `outline_focus_filter` | `/` | Focus the outline filter (Esc returns to the outline) |
| `outline_activate` | `<Enter>` | Go to the selected entry |
| `toggle_fullscreen` | `<F11>` | Toggle fullscreen |
| `show_help` | `?` | Show help dialog |

### Notation

- Any character stands for the key that types it.
- `<Name>` is a named key. `Name` is one of the short names `Down`, `Up`, `Left`, `Right`, `PgDn`, `PgUp`, `Home`, `End`, `Tab`, `Enter`, `F11`, `Space`, `Esc` and `Backspace`, or any GDK key name: a name from [`gdk/gdkkeysyms.h`](https://gitlab.gnome.org/GNOME/gtk/-/blob/main/gdk/gdkkeysyms.h) without its `GDK_KEY_` prefix.
- A `<` always starts a name, so the `<` key is written `<less>`.
- `<1-9>` is the mark or group.
- `<number>` is a number typed as part of the keybinding. A `<number>` at the start never starts with `0`.
- A count is a number typed in front of a command to repeat it. `move_down`, `move_up`, `move_left`, `move_right`, `half_page_down`, `half_page_up`, `zoom_in`, `zoom_out`, `search_next` and `search_previous` take one, and it's never written in their keybindings.

An invalid keybinding is skipped, and the rest of its array still applies.

### Clashes

Two keybindings clash when some keys complete both, or complete one while still being only the start of the other. Clashes are settled in two steps:

1. Custom keybindings that clash are both dropped.
2. Each custom keybinding removes every default keybinding it clashes with.
