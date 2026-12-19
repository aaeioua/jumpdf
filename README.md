# jumpdf

Jumpdf is a keyboard-focused PDF viewer for documents where one needs to jump between different sections of the document frequently.

![jumpdf](./data/screenshots/jumpdf.png)

## Table of Contents

- [jumpdf](#jumpdf)
  - [Table of Contents](#table-of-contents)
  - [Motivation](#motivation)
  - [Installation](#installation)
    - [Flatpak](#flatpak)
    - [Fedora](#fedora)
    - [Nix](#nix)
      - [Run or install](#run-or-install)
      - [NixOS and Home Manager](#nixos-and-home-manager)
    - [Build](#build)
      - [Dependencies](#dependencies)
      - [Install](#install)
      - [Uninstall](#uninstall)
      - [Test](#test)
  - [Usage](#usage)
    - [Keybindings](#keybindings)
    - [Configuration](#configuration)

## Motivation

A proof in a textbook cites lemmas, theorems and definitions from all over the book. Reading these references means leaving the proof for each one and then scrolling back to find your place. jumpdf keeps each place you're reading as a mark, and you switch between marks from the keyboard.

Marks in [sioyek](https://sioyek.info/) and [zathura](https://pwmt.org/projects/zathura/) are positions you save. In zathura, <kbd>mX</kbd> saves the current position as mark X and <kbd>'X</kbd> returns to it, and the mark stays there until you press <kbd>mX</kbd> again. A jumpdf window always shows one mark, and scrolling, zooming or following a link moves that mark. When you switch to another mark, the one you leave stays where you were, so you don't set a mark again before each jump.

Suppose you are reading a proof that cites a lemma. You can use jumpdf to read the proof and the lemma without losing your place in either:

1. <kbd>mo2</kbd> copies the current mark into mark 2 and switches to it. Mark 1 stays on the proof.
2. Scroll to a lemma the proof cites, or press <kbd>f</kbd>, type the number shown on the lemma's link and press <kbd>Enter</kbd>. Mark 2 is now on the lemma.
3. <kbd>mn</kbd> switches to the previous mark, which is the proof. <kbd>,</kbd> repeats the last jump, so after that each <kbd>,</kbd> switches between the proof and the lemma.
4. As you read further in the proof, mark 1 moves with you, so after a visit to the lemma, <kbd>,</kbd> returns to where you stopped reading rather than to where you pressed <kbd>mo2</kbd>.
5. To see both at once, press <kbd>gw2</kbd> on the lemma. A new window opens on group 2, which starts at the lemma if it has no marks yet.

## Installation

### Flatpak

[![jumpdf](https://flathub.org/assets/badges/flathub-badge-en.png)](https://flathub.org/apps/io.github.b43NnUNF4vidFYFhpqaLWy2ANawtRbMtUXZY9Pf.jumpdf)

### Fedora

Install jumpdf from [Copr](https://copr.fedorainfracloud.org/coprs/aaeioua/jumpdf/):

```sh
sudo dnf copr enable aaeioua/jumpdf
sudo dnf install jumpdf
```

### Nix

Use the `main` branch for the latest release, or `dev` for the latest commit (unstable).

#### Run or install

```sh
# Run without installing
nix run github:aaeioua/jumpdf/main -- <pdf_file>

# Install into your user profile
nix profile add github:aaeioua/jumpdf/main

# Update to the latest version of the branch
nix profile upgrade --refresh jumpdf

# Uninstall
nix profile remove jumpdf
```

#### NixOS and Home Manager

Add jumpdf to the inputs of your `flake.nix`:

```nix
inputs.jumpdf.url = "github:aaeioua/jumpdf/main";
```

Then add this module to your configuration in your `flake.nix`:

```nix
(
  { pkgs, ... }:
  {
    nixpkgs.overlays = [ jumpdf.overlays.default ];
    environment.systemPackages = [ pkgs.jumpdf ];
  }
)
```

For Home Manager, use `home.packages` instead of `environment.systemPackages`. If you set `home-manager.useGlobalPkgs = true`, keep the overlay line in your NixOS configuration and put only `home.packages` in your Home Manager configuration.

To update, run `nix flake update jumpdf` and rebuild.

### Build

#### Dependencies

Build dependencies:

- `meson` (>= 1.3.0)
- `gettext`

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
sudo ninja -C release uninstall
```

#### Test

```sh
meson setup builddir --buildtype=debug
meson test -C builddir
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
> Error opening document: Error opening file /path/to/file.pdf: No such file or directory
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
