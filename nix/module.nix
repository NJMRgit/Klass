# programs.kiri.enable = true; adds Kiri to environment.systemPackages, built with this system's nixpkgs (its KWin)
{
  config,
  lib,
  pkgs,
  ...
}:

let
  cfg = config.programs.kiri;
in
{
  options.programs.kiri = {
    enable = lib.mkEnableOption "Kiri, niri's scrolling tiling for KDE Plasma 6";
    package = lib.mkOption {
      type = lib.types.package;
      default = pkgs.callPackage ./package.nix { };
      defaultText = lib.literalExpression "pkgs.callPackage ./package.nix { }";
      description = "The Kiri package; the default is built against this system's KWin.";
    };
  };

  config = lib.mkIf cfg.enable {
    environment.systemPackages = [ cfg.package ];

    environment.variables = {
      QT_PLUGIN_PATH = [ "${cfg.package}/${pkgs.qt6.qtbase.qtPluginPrefix}" ];
    };
  };
}
