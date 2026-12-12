# Rev as a Nix package, built from this checkout. default.nix at the root calls it with
# nixpkgs; a nixpkgs-style caller can take it with callPackage.
{
  cmake,
  copyDesktopItems,
  dejavu_fonts,
  freetype,
  git,
  harfbuzz,
  lib,
  libGL,
  libicns,
  makeDesktopItem,
  makeWrapper,
  ninja,
  openssl,
  pkg-config,
  rcodesign,
  sdl3,
  stdenv,
}:
let
  root = ../..;
  # The version src/app/app.h states, so the two cannot disagree.
  version = lib.pipe (root + "/src/app/app.h") [
    builtins.readFile
    (lib.splitString "\n")
    (map (builtins.match "#define REV_VERSION \"([0-9.]+)\""))
    (lib.findFirst (m: m != null) (throw "no #define REV_VERSION in src/app/app.h"))
    builtins.head
  ];
in
stdenv.mkDerivation (finalAttrs: {
  pname = "rev";
  inherit version;

  # The checkout without what earlier builds left in it.
  src = lib.cleanSourceWith {
    src = lib.cleanSource root;
    filter =
      path: type:
      let
        rel = lib.removePrefix (toString root + "/") (toString path);
      in
      !(lib.elem rel [
        "build"
        "compile_commands.json"
        ".cache"
      ])
      && !(lib.hasPrefix "result" rel);
  };

  nativeBuildInputs = [
    cmake
    ninja
    pkg-config
  ]
  ++ lib.optionals stdenv.hostPlatform.isDarwin [
    libicns
    rcodesign
  ]
  ++ lib.optionals stdenv.hostPlatform.isLinux [
    copyDesktopItems
    makeWrapper
  ];

  buildInputs = [
    freetype
    harfbuzz
    openssl
    sdl3
  ]
  ++ lib.optionals stdenv.hostPlatform.isLinux [
    libGL
  ];

  # Rev looks for its fonts at fixed paths under /usr/share/fonts, which NixOS does not
  # have: point the DejaVu ones at the package, so the application starts with a font.
  postPatch = lib.optionalString stdenv.hostPlatform.isLinux ''
    substituteInPlace src/app/main.c \
      --replace-fail /usr/share/fonts/truetype/dejavu/ ${dejavu_fonts}/share/fonts/truetype/
  '';

  cmakeFlags = [
    # Keeps CMakeLists.txt from asking Homebrew for openssl@3 where the build can see brew.
    (lib.cmakeFeature "OPENSSL_ROOT_DIR" "${lib.getDev openssl}")
  ];

  ninjaFlags = [ "rev" ];

  desktopItems = lib.optionals stdenv.hostPlatform.isLinux [
    (makeDesktopItem {
      name = "rev";
      desktopName = "Rev";
      comment = finalAttrs.meta.description;
      exec = "rev";
      icon = "rev";
      categories = [ "Development" ];
    })
  ];

  installPhase = ''
    runHook preInstall
  ''
  # The same bundle as `make app`, with png2icns in place of iconutil, which is not in nixpkgs.
  + lib.optionalString stdenv.hostPlatform.isDarwin ''
    app=$out/Applications/Rev.app
    mkdir -p $app/Contents/MacOS $app/Contents/Resources rev.iconset

    for s in 16 32 48 128 256 512 1024; do
      ./rev --write-icon rev.iconset/icon_''${s}.png $s
    done
    png2icns $app/Contents/Resources/rev.icns rev.iconset/*.png

    install -m755 rev $app/Contents/MacOS/rev

    # The line after each of the two version keys holds the version.
    sed -E -e '/CFBundleShortVersionString|CFBundleVersion/{' -e n \
      -e 's|<string>.*</string>|<string>${finalAttrs.version}</string>|' -e '}' \
      ../packaging/macos/Info.plist > $app/Contents/Info.plist
    grep -q '<string>${finalAttrs.version}</string>' $app/Contents/Info.plist

    mkdir -p $out/bin
    ln -s $app/Contents/MacOS/rev $out/bin/rev
  ''
  + lib.optionalString (!stdenv.hostPlatform.isDarwin) ''
    install -Dm755 rev $out/bin/rev

    for s in 16 32 48 64 128 256 512; do
      dir=$out/share/icons/hicolor/''${s}x''${s}/apps
      mkdir -p $dir
      ./rev --write-icon $dir/rev.png $s
    done
  ''
  + ''
    runHook postInstall
  '';

  # Rev runs git for clones, diffs, blame and search. A git of the person's comes first; the
  # package's is there for a system without one. (On macOS the bundle's program is left as it
  # is: wrapping it would break the bundle, and git comes with the developer tools.)
  postFixup =
    lib.optionalString stdenv.hostPlatform.isLinux ''
      wrapProgram $out/bin/rev --suffix PATH : ${lib.makeBinPath [ git ]}
    ''
    # An ad-hoc signature of the whole bundle, as `make app` makes: one of the program alone
    # does not bind the Info.plist, and macOS then refuses the bundle's notifications.
    + lib.optionalString stdenv.hostPlatform.isDarwin ''
      rcodesign sign $out/Applications/Rev.app
    '';

  meta = {
    description = "Desktop application for GitHub pull requests and issues and for reviewing local changes, written in C";
    license = lib.licenses.gpl3Plus;
    maintainers = [ ];
    mainProgram = "rev";
    platforms = lib.platforms.darwin ++ lib.platforms.linux;
  };
})
