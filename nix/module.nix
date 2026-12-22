# programs.klass.enable = true; adds Klass to environment.systemPackages, built with this system's nixpkgs (its KWin)
{
  config,
  lib,
  pkgs,
  ...
}:

let
  cfg = config.programs.klass;
in
{
  options.programs.klass = {
    enable = lib.mkEnableOption "Klass, niri's scrolling tiling for KDE Plasma 6";
    package = lib.mkOption {
      type = lib.types.package;
      default = pkgs.callPackage ./package.nix { };
      defaultText = lib.literalExpression "pkgs.callPackage ./package.nix { }";
      description = "The Klass package; the default is built against this system's KWin.";
    };
  };

  config = lib.mkIf cfg.enable {
    environment.systemPackages = [ cfg.package ];
  };
}
