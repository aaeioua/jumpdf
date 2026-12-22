{
  description = "PDF viewer for keyboard-focused, multi-window workflows with auto-updated marks";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";

  outputs =
    { self, nixpkgs }:
    let
      inherit (nixpkgs) lib;

      systems = [
        "x86_64-linux"
        "aarch64-linux"
      ];

      forAllSystems = f: lib.genAttrs systems (system: f nixpkgs.legacyPackages.${system});
    in
    {
      overlays.default = final: _prev: {
        jumpdf = final.callPackage ./nix/package.nix { };
      };

      packages = forAllSystems (pkgs: rec {
        jumpdf = pkgs.callPackage ./nix/package.nix { };
        default = jumpdf;
      });

      devShells = forAllSystems (pkgs: {
        default = pkgs.mkShell {
          inputsFrom = [ self.packages.${pkgs.stdenv.hostPlatform.system}.jumpdf ];

          packages = [
            pkgs.gdb
            pkgs.valgrind
          ];

          # A binary built in the shell is not wrapped, so point GLib at the
          # GSettings schemas GTK needs (the file chooser aborts without them).
          shellHook = ''
            export XDG_DATA_DIRS="$GSETTINGS_SCHEMAS_PATH''${XDG_DATA_DIRS:+:$XDG_DATA_DIRS}"
          '';
        };
      });

      checks = forAllSystems (pkgs: {
        package = self.packages.${pkgs.stdenv.hostPlatform.system}.jumpdf;

        formatting = pkgs.runCommand "jumpdf-nix-formatting" { nativeBuildInputs = [ pkgs.nixfmt ]; } ''
          nixfmt --check ${./flake.nix} ${./nix/package.nix}
          touch "$out"
        '';
      });

      formatter = forAllSystems (pkgs: pkgs.nixfmt-tree);
    };
}
