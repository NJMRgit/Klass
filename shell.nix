{ pkgs ? import <nixpkgs> { } }:

let
  kde = pkgs.kdePackages;
in
pkgs.mkShell {
  packages = with pkgs; [
    nodejs
    pnpm
    python3
    gettext
    zip
    unzip
    cmake
    pkg-config
    gnumake
    gcc
    kde.extra-cmake-modules
    libepoxy
    libdrm
    vulkan-headers
    wayland
    qt6.qtbase
    qt6.qttools
    qt6.qtdeclarative
    kde.kwin
    kde.kdecoration
    kde.kconfig
    kde.kconfigwidgets
    kde.kcmutils
    kde.kglobalaccel
    kde.ki18n
    kde.kxmlgui
    kde.kcoreaddons
    kde.kglobalaccel
    kde.kwindowsystem
    kde.kpackage
  ];

  shellHook = ''
    export QT_PLUGIN_PATH="${kde.kwin}/lib/qt-6/plugins''${QT_PLUGIN_PATH:+:$QT_PLUGIN_PATH}"
  '';
}
