{
  description = "klass - scrolling tiling and integrated theme/effects management for kde plasma 6 (fork of Kiri)";

  inputs = {
    nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";
  };

  outputs = { self, nixpkgs }:
    let
      systems = [ "x86_64-linux" "aarch64-linux" ];
      forAllSystems = nixpkgs.lib.genAttrs systems;
    in
    {
      # the full Klass: script, compiled effects, settings page, shaders, klass-mode, niri2klass. These are built
      # against the KWin of this flake's nixpkgs; on NixOS use the overlay or the module instead, so they are
      # built against your system's KWin and rebuilt with it
      packages = forAllSystems (system:
        let
          klass = nixpkgs.legacyPackages.${system}.callPackage ./nix/package.nix { gitRev = self.shortRev or self.dirtyShortRev or null; };
        in
        {
          inherit klass;
          default = klass;
        });

      overlays.default = final: prev: {
        klass = final.callPackage ./nix/package.nix { gitRev = self.shortRev or self.dirtyShortRev or null; };
      };

      # programs.klass.enable = true;
      nixosModules.default = ./nix/module.nix;
      nixosModules.klass = ./nix/module.nix;

      checks = forAllSystems (system: {
        klass = self.packages.${system}.klass;
      });

      devShells = forAllSystems (system:
        let
          pkgs = nixpkgs.legacyPackages.${system};
          kde = pkgs.kdePackages;
        in
        {
          default = pkgs.mkShell {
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
          };
        });

      formatter = forAllSystems (system: nixpkgs.legacyPackages.${system}.nixfmt-rfc-style);
    };
}
