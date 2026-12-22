# jumpdf

jumpdf is a PDF viewer for keyboard-focused, multi-window workflows with auto-updated marks.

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

Suppose you're reading a proof that cites a lemma from several chapters ago. You check the lemma, go back to the proof, read a few more lines and need the lemma again, so you keep jumping back and forth until you've finished the proof. In other keyboard-focused PDF viewers like [sioyek](https://sioyek.info/) and [zathura](https://pwmt.org/projects/zathura/), you can mark both places instead of scrolling between them, but a mark stays where you set it, so each time you leave the proof, you have to set its mark again, otherwise jumping back takes you to an earlier place than where you stopped reading.

In jumpdf, you're always on a mark, and it moves with you as you read, so you can jump back and forth without setting marks again. With the proof on mark 1, press <kbd>mo2</kbd> to copy your place to mark 2, then scroll to the lemma. You can also press <kbd>mn</kbd> to switch to the previous mark, and then <kbd>,</kbd> to keep switching between the two. If you also need to check a definition, put it on mark 3 and jump straight to any of the three with <kbd>m1</kbd>, <kbd>m2</kbd> and <kbd>m3</kbd>.

Now say you're also solving an exercise, which needs a theorem and an example. With only a single set of marks, these get mixed up with the ones for the proof, so jumpdf has groups of marks. Keep the proof and its references in group 1 and the exercise in group 2, and jump between them with <kbd>g1</kbd> and <kbd>g2</kbd>. To see both at once, press <kbd>gw2</kbd> to open group 2 in a new window. Each document has 9 groups of 9 marks.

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

Add jumpdf to your `flake.nix`:

```nix
{
  inputs = {
    nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";
    jumpdf.url = "github:aaeioua/jumpdf/main";
  };

  outputs =
    { nixpkgs, jumpdf, ... }:
    {
      nixosConfigurations.your-hostname = nixpkgs.lib.nixosSystem {
        modules = [
          ./configuration.nix
          (
            { pkgs, ... }:
            {
              nixpkgs.overlays = [ jumpdf.overlays.default ];
              environment.systemPackages = [ pkgs.jumpdf ];
            }
          )
        ];
      };
    };
}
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
