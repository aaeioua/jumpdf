{
  lib,
  stdenv,
  desktop-file-utils,
  gettext,
  gtk4,
  meson,
  ninja,
  pkg-config,
  poppler,
  sqlite,
  wrapGAppsHook4,
}:

let
  fs = lib.fileset;

  versionMatch = builtins.match "project\\([^)]*[[:space:]]version[[:space:]]*:[[:space:]]*'([0-9.]+)'.*" (
    builtins.readFile ../meson.build
  );
  version =
    if versionMatch == null then
      throw "jumpdf: could not read the project version from meson.build"
    else
      lib.head versionMatch;
in
stdenv.mkDerivation (finalAttrs: {
  pname = "jumpdf";
  inherit version;

  src = fs.toSource {
    root = ../.;
    fileset = fs.unions [
      ../meson.build
      (fs.difference ../data ../data/screenshots)
      ../po
      ../src
      ../tests
    ];
  };

  strictDeps = true;

  nativeBuildInputs = [
    meson
    ninja
    pkg-config
    gettext
    wrapGAppsHook4
    desktop-file-utils
  ];

  buildInputs = [
    gtk4
    poppler
    sqlite
  ];

  mesonBuildType = "release";

  separateDebugInfo = true;

  doCheck = true;

  doInstallCheck = true;
  installCheckPhase = ''
    runHook preInstallCheck

    "$out/bin/jumpdf" --help > /dev/null

    runHook postInstallCheck
  '';

  meta = {
    description = "PDF viewer for keyboard-focused, multi-window workflows with auto-updated marks";
    homepage = "https://github.com/aaeioua/jumpdf";
    changelog = "https://github.com/aaeioua/jumpdf/releases/tag/v${finalAttrs.version}";
    license = lib.licenses.mit;
    mainProgram = "jumpdf";
    platforms = lib.platforms.linux;
  };
})
