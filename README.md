# jumpdf

Jumpdf is a keyboard-focused PDF viewer for documents where one needs to jump between different sections of the document frequently.

![jumpdf](./data/screenshots/jumpdf.png)

## Table of Contents

- [jumpdf](#jumpdf)
  - [Table of Contents](#table-of-contents)
  - [Motivation](#motivation)
  - [Installation](#installation)
    - [Flatpak](#flatpak)
    - [Build](#build)
      - [Dependencies](#dependencies)
      - [Install](#install)
      - [Uninstall](#uninstall)
  - [Usage](#usage)
    - [Keybindings](#keybindings)
    - [Configuration](#configuration)

## Motivation

A common frustration when reading is the need to manually scroll back and forth between distant locations and references. With jumpdf, one can instead mark locations and jump between them. Unlike marks in similar PDF viewers like [sioyek](https://sioyek.info/) and [zathura](https://pwmt.org/projects/zathura/), however, marks in jumpdf move with the viewer instead of being a static record of some location, thus avoiding the need to manually reset them. In addition, marks are organized into groups, which can be switched between.

For example, a proof in a textbook usually refers to a set of lemmas, theorems, definitions, etc., that are scattered throughout the book. With jumpdf, one first uses <kbd>mo2</kbd> to clone the current location into mark 2. Then, one can either scroll as usual to one of the references or follow its link by number with <kbd>f</kbd>. Now that the reference has been read, it might, however, take a few jumps back and forth to understand how it was used in the proof. So one can repeatedly use <kbd>mn</kbd> or, more conveniently, just <kbd>,</kbd> to jump back to the previous mark. If one instead wants to view both at the same time, then one can use <kbd>gw2</kbd> to open the reference in a new window on group 2, then use <kbd>mn</kbd> in the first window to return to the proof.

## Installation

### Flatpak

[![jumpdf](https://flathub.org/assets/badges/flathub-badge-en.png)](https://flathub.org/apps/io.github.b43NnUNF4vidFYFhpqaLWy2ANawtRbMtUXZY9Pf.jumpdf)

### Build

#### Dependencies

Build dependencies:

- `meson` (>= 1.3.0)

Required:

- `gtk4` (>= 4.14)
- `poppler-glib` (>= 24.02)
- `sqlite3` (>= 3.42)

#### Install

```sh
meson setup release --buildtype=release
meson install -C release
```

#### Uninstall

```sh
ninja uninstall -C release
```

## Usage

On the desktop, open PDF files with jumpdf or by starting jumpdf and using the file chooser. On the terminal, use the following commands:

```sh
# Open file chooser
jumpdf

# Open PDF file
jumpdf <pdf_file>

# Open multiple PDF files
jumpdf <pdf_file1> <pdf_file2> ...
```

> [!WARNING]
> If you are using Flatpak and you encounter the following error when opening a file from the terminal:
>
> ```sh
> Error opening document: No such file or directory
> ```
>
> Then you need to grant access to e.g. the home directory:
>
> ```sh
> flatpak override {--user|--system} io.github.b43NnUNF4vidFYFhpqaLWy2ANawtRbMtUXZY9Pf.jumpdf --filesystem=home:ro
> ```
>
> Alternatively, the file chooser does not require any permissions.

### Keybindings

See [Keybindings in docs/configuration.md](docs/configuration.md#keybindings) or show the help dialog (default: <kbd>?</kbd>).

### Configuration

See [docs/configuration.md](docs/configuration.md).
