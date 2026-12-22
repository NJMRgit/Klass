# Klass: the KWin script, the compiled effects (klass_decorations, klass_desktop_switch, klass_motion, klass_swipe,
# klass_overview), the settings page kcm_klass, the shaders, klass-mode and niri2klass.
# Built like nixpkgs' kde-rounded-corners (effects) and karousel (script). Use it through the flake's overlay or
# module, so the effects are built against the KWin of your own nixpkgs: an effect built for another KWin can crash it.
{
  lib,
  stdenv,
  cmake,
  makeWrapper,
  gettext,
  nodejs,
  typescript,
  # the TypeScript the repo's pnpm-lock.yaml pins (5.9); nixpkgs' `typescript` is 7 now
  typescript_5 ? typescript,
  python3,
  kdePackages,
  libepoxy,
  libdrm,
  libxcb,
  vulkan-headers,
  wayland,
  dbus,
  gawk,
  gnused,
  gnugrep,
  coreutils,
  util-linux,
  libnotify,
  # the commit of a build from git (the flake passes self.shortRev or self.dirtyShortRev): the About page then says
  # 1.3+git.abc1234 instead of the last release; null keeps the plain version
  gitRev ? null,
}:

let
  metadata = builtins.fromJSON (builtins.readFile ../package/metadata.json);
  plugins = kdePackages.qtbase.qtPluginPrefix;
  version = if gitRev == null then metadata.KPlugin.Version else "${metadata.KPlugin.Version}+git.${gitRev}";
in
stdenv.mkDerivation {
  pname = "klass";
  inherit version;

  src = lib.fileset.toSource {
    root = ../.;
    fileset = lib.fileset.difference (lib.fileset.unions [
      ../effect-cpp
      ../package
      ../po
      ../src
      ../tools/klass-mode
      ../tools/klass-update
      ../tools/niri2klass.py
      ../LICENSE
    ]) (lib.fileset.unions [
      (lib.fileset.maybeMissing ../effect-cpp/build)
      (lib.fileset.maybeMissing ../package/contents/code)
      (lib.fileset.maybeMissing ../package/contents/config)
      ../src/tests
    ]);
  };

  # cmake builds effect-cpp; the script is compiled with tsc in postBuild
  cmakeDir = "../effect-cpp";

  nativeBuildInputs = [
    cmake
    gettext
    kdePackages.extra-cmake-modules
    makeWrapper
    nodejs
    typescript_5
  ];

  buildInputs = [
    kdePackages.kwin
    kdePackages.kdecoration
    kdePackages.kconfig
    kdePackages.kconfigwidgets
    kdePackages.kcmutils
    kdePackages.kglobalaccel
    kdePackages.ki18n
    kdePackages.kxmlgui
    kdePackages.kcoreaddons
    kdePackages.kglobalaccel
    kdePackages.kwindowsystem
    kdePackages.qtbase
    kdePackages.qtdeclarative
    kdePackages.qttools
    libepoxy
    libdrm
    libxcb
    vulkan-headers
    wayland
    python3
  ];

  # ECM's setup hook already points these at $out; set here too so effect-cpp never asks qmake (which names
  # qtbase's read-only store folder)
  cmakeFlags = [
    (lib.cmakeFeature "KDE_INSTALL_QTPLUGINDIR" "${placeholder "out"}/${plugins}")
    (lib.cmakeFeature "KDE_INSTALL_PLUGINDIR" "${placeholder "out"}/${plugins}")
  ];

  # only plugins and shell scripts: nothing to wrap for Qt
  dontWrapQtApps = true;

  postBuild = ''
    pushd ..
    tsc -p ./src/main --outFile ./package/contents/code/main.js
    mkdir -p ./package/contents/config
    tsc -p ./src/generators/config --outFile ./config-gen.js
    node ./config-gen.js > ./package/contents/config/main.xml
    popd
  '';

  postInstall = ''
    pushd ..

    # the script, where KWin looks for it in XDG_DATA_DIRS (/run/current-system/sw/share on NixOS)
    script=$out/share/kwin/scripts/klass
    mkdir -p "$script"
    cp -r package/. "$script/"
    # the settings page by its full path, as install.sh does, so System Settings finds it whatever QT_PLUGIN_PATH is
    substituteInPlace "$script/metadata.json" \
      --replace-fail '"kwin/effects/configs/kcm_klass"' "\"$out/${plugins}/kwin/effects/configs/kcm_klass\""
    ${lib.optionalString (gitRev != null) ''
      # the version of a git build, on the About page (the tracked metadata.json keeps the last release)
      substituteInPlace "$script/metadata.json" \
        --replace-fail '"Version": "${metadata.KPlugin.Version}"' '"Version": "${version}"'
    ''}

    # the translations: klass.mo of every language, found by ki18n through XDG_DATA_DIRS
    for po in po/*.po; do
        lang=$(basename "$po" .po)
        install -d "$out/share/locale/$lang/LC_MESSAGES"
        msgfmt -o "$out/share/locale/$lang/LC_MESSAGES/klass.mo" "$po"
    done

    # klass-mode loads the effects by name over D-Bus; the tools it runs come after the user's own PATH
    install -Dm755 tools/klass-mode $out/bin/klass-mode
    wrapProgram $out/bin/klass-mode --suffix PATH : ${
      lib.makeBinPath [
        dbus
        kdePackages.kconfig
        kdePackages.qttools
        gawk
        gnused
        gnugrep
        coreutils
        util-linux
        libnotify
        gettext
      ]
    }
    # klass-update only says to update through the flake here (it never builds into the store)
    install -Dm755 tools/klass-update $out/bin/klass-update
    wrapProgram $out/bin/klass-update --set KLASS_NIX 1
    install -Dm755 tools/niri2klass.py $out/bin/niri2klass
    patchShebangs $out/bin/niri2klass

    # the "Switch Klass / Plasma" shortcut (Meta+Ctrl+Shift+K), as install.sh writes it
    mkdir -p $out/share/applications
    cat > $out/share/applications/klass-mode.desktop <<EOF
    [Desktop Entry]
    Type=Application
    Name=Switch Klass / Plasma
    Comment=Switch between Klass mode and Plasma mode
    Icon=klass
    Exec=$out/bin/klass-mode toggle
    Terminal=false
    StartupNotify=false
    Categories=Utility;
    X-KDE-GlobalAccel-CommandShortcut=true
    X-KDE-Shortcuts=Meta+Ctrl+Shift+K
    EOF

    popd

    # the settings page is optional in effect-cpp: fail here rather than ship a package without it
    for f in plugins/klass_decorations plugins/klass_desktop_switch plugins/klass_motion plugins/klass_swipe plugins/klass_mirror \
        plugins/klass_overview configs/kcm_klass; do
      test -f "$out/${plugins}/kwin/effects/$f.so" || { echo "missing $f.so" >&2; exit 1; }
    done
  '';

  meta = {
    description = "niri's scrolling tiling for KDE Plasma 6 with integrated theme and effects management (fork of Kiri)";
    homepage = "https://github.com/NJMRgit/klass";
    license = lib.licenses.gpl3Only;
    platforms = lib.platforms.linux;
    mainProgram = "klass-mode";
  };
}
