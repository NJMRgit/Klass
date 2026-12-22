# Kiri

[niri](https://github.com/YaLTeR/niri)'s scrolling tiling for KDE Plasma 6. Use with [this](https://github.com/xarblu/kwin-effects-better-blur-dx) for blur.

<p align="center">
    <a href="#install">Install</a> | <a href="#after-installing">Getting Started</a> | <a href="https://github.com/SeniorMatt/kiri/discussions/135">Setup&nbsp;Showcase</a>
</p>

https://github.com/user-attachments/assets/48ccbf58-1997-4aeb-8b20-a97d1ef0f0f2

A fork of [Karousel](https://github.com/peterfajdiga/karousel) by Peter Fajdiga.

Windows are tiled in columns on an endless horizontal strip. Opening a window never squeezes the others: each column
keeps the width you gave it, and when the strip gets wider than the screen you scroll through it sideways. The focused
column is kept in view, centered when that makes sense.

One column can be pinned to the left or right edge (the `column-toggle-pin-start` and `column-toggle-pin-end` actions, no
default keys): the others scroll past it, and moving or closing the pinned column lets it go.

Multiple monitors are fully supported: each monitor scrolls its own columns.

Other scrolling window managers: [niri](https://github.com/YaLTeR/niri), [PaperWM](https://github.com/paperwm/PaperWM)
and [Cardboard](https://gitlab.com/cardboardwm/cardboard).

## Install

Needs Plasma 6.6 or newer for everything; an older KWin gets the script only, without the compiled effects.

### Universal install

Download `kiri_<version>.tar.gz` from [Releases](https://github.com/SeniorMatt/kiri/releases),
unpack it and run:

    ./install.sh

It shows what it will change and asks first. `./uninstall.sh` removes Kiri again, it also asks for removing all the config files.

### Arch / CachyOS

[kwin-kiri](https://aur.archlinux.org/packages/kwin-kiri) on the AUR, packaged by Joaquim Monteiro:

    yay -S kwin-kiri

### NixOS

Add the flake to your system flake. The module builds Kiri (script, effects, settings page, `kiri-mode`,
`niri2kiri`) against your own nixpkgs, so it matches your KWin and is rebuilt with it:

    inputs.kiri = {
      url = "github:SeniorMatt/kiri";
      inputs.nixpkgs.follows = "nixpkgs";
    };

    nixosConfigurations.<host> = nixpkgs.lib.nixosSystem {
      modules = [
        ./configuration.nix
        kiri.nixosModules.default
        { programs.kiri.enable = true; }
      ];
    };

### KDE Store

Kiri is also on the [KDE Store](https://store.kde.org/p/2382878/), so you can get it from the Get New page in KWin
Scripts.

> [!WARNING]
> The store version is a lite version: only the KWin script, without the overview, touchpad gestures, Kiri's own
> animations, the rounded focus rings, `kiri-mode` and `niri2kiri`. It offers to install the full version:
>
> 1. Press "Install full version" in the popup, or on its settings page and then Apply.
> 2. A terminal opens. Press Enter to download the release from GitHub and install it.
> 3. Log out and back in.

### After installing

`kiri-mode toggle` switches between Kiri and plain Plasma. Coming from niri?
`niri2kiri ~/.config/niri/config.kdl --apply` brings your settings over.

Kiri checks for a new release once a day and asks before installing it. Its effects are built against your KWin, so
after a KWin update it rebuilds them by itself (then log out and in). `kiri-update off` turns this off; `kiri-update status` shows it.

## Build

    make package

Show off your setup in the [Setup Showcase](https://github.com/SeniorMatt/kiri/discussions/135).

If you enjoy Kiri, you can support it on [Ko-fi](https://ko-fi.com/seniormatthew) <3

## License

GPLv3
