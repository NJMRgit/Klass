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

Multiple monitors are fully supported: each monitor scrolls its own columns.

Other scrolling window managers: [niri](https://github.com/YaLTeR/niri), [PaperWM](https://github.com/paperwm/PaperWM)
and [Cardboard](https://gitlab.com/cardboardwm/cardboard).

## Changes in this fork

This fork is based on upstream [SeniorMatt/kiri](https://github.com/SeniorMatt/kiri) (`6cec2ee`) and adds the following changes:

### Overview

- **Create a desktop by dragging past the ends:** dragging a tiled or floating window above the first or below the last desktop meets rubber-band resistance, previews a compact provisional desktop row at the top/bottom screen edge, cancels if pulled back before dropping, and creates the real desktop at that end on drop (`dropnew` / `dropfnew`, `DynamicDesktops.createDesktopAtEdge`). The preview expands smoothly into the real row; multi-output, dynamic-desktop invariants and wrong-window-kind checks are handled.
- **Remove an empty desktop:**
  - A Meta-held **×** button plays a minimize/close animation on the empty desktop row; remaining rows and tiles slide up with the workspace-switch spring.
  - Holding Meta and dragging an empty desktop left moves it horizontally with right-side rubber-band resistance, shows a red left-edge glow, and slides it off after crossing the 40% threshold. Focus moves to the desktop below, or above if it was last.
  - Removals chain: after one desktop starts sliding out, the next desktop can be grabbed immediately (`deskSlideOut*` state); the upward slide and glow fade start concurrently.
- **Desktop removal and reorder:** new `desktop-remove` action removes the current desktop (last one stays; windows evacuate as KWin does); overview only removes desktops with no windows. `desktop-move-up/down` uses KWin 6.8 `Workspace.moveDesktop` when available, with older fallback. `kiri_desktop_switch` animates desktop removal and grid-shape changes.
- **Drag-to-edge workspace snapping:** dragging a window at the top/bottom edge snaps to the previous/next desktop using the workspace-switch spring; `dndEdgeWorkspaceSwitchDelay` now defaults to 450 ms and max-speed is imported but unused.
- **Rendering parity and polish:**
  - Mirrors Glass and ShapeCorners in the overview: rounded/squircle corners, outlines, shadows, blur, tint, refraction, colour grading and force-blur matching.
  - Correct HDR/sRGB blending colour-space conversion for overview tiles and layers, including screencast/screenshot targets.
  - Live theme refresh from `kwinrc` and `~/.blur-schedule`; refreshed cached blur textures; floating-window backdrops; stable live thumbnails; no direct scanout while the overview runs.
  - Motion hand-over waits for running window animations; backdrop/wallpaper fade and cached-view fixes.
  - Overlay windows are excluded from the overview layout; overlays opened during overview are held and animated after hand-over.

### Animations

- **Overlay animation category:** new `animOverlayOpen`, `animOverlayClose`, `animOverlayMovement`, `animOverlayResize`, and `overlayFadeOnly` (default on). Applies to layer-shell overlays and borderless full-screen keep-above windows such as GPU Screen Recorder's UI (`gsr-ui`, including XWayland), while leaving Plasma panels, wallpapers, KRunner, notifications and OSDs alone. Fade-only fades opacity over the full open/close animation without scaling.
- **Motion effect:** resizes scale the live window instead of cross-fading old/new snapshots (no ghosting); removed streaming snapshot logic; clamped animation values stay within `[from, to]`; KRunner keeps blur while transformed.
- **Pointer binds and gestures:** wheel binds run through a filter before KWin's global shortcuts, so Meta+Alt+wheel and similar combinations reach Kiri. Pointer commands/gestures cancel Plasma's pending Meta-only launcher so releasing Meta after a Kiri mouse command does not open KRunner; a plain Meta tap still does.

### Focus, mouse and input

- **Focus-follows-mouse:** new `focusFollowsMouseShortcutDelay` (default 450 ms) holds focus after Kiri keyboard shortcuts; mouse commands are tagged with `pointer-shortcut` and do not hold focus. The held modifier key focuses the window under the pointer immediately on key-down (`focus-under-pointer`). The modifier now also gates edge scrolling.
- **Edge scrolling:** `EdgeScroll` respects the only-while-holding modifier key.
- **Window drag tab reordering** and pointer commands are marked as pointer shortcuts.

### Layout and tiling

- Single-window and tabbed columns keep their height; height increase/decrease/set/cycle/reset are no-ops unless a non-tabbed column has multiple windows. Resizing a lone/tabbed window only changes width.
- Width and height preset cycling no longer wraps at the ends, skips clamped duplicate widths, and preserves the configured preset order.
- A full-screen/maximized window in a shared column temporarily gets its own column and returns to its original column and position when leaving full-screen.
- Windows on all activities (including empty activity lists) tile correctly in the current activity and follow activity changes. Handles KWin 6.8 starting before `kactivitymanagerd`.

### Theme, bundled effects and settings

- **Bundled Glass and ShapeCorners:** `effect-cpp/glass/` (Glass blur, plugin id `glassfix`) and `effect-cpp/rounded/` (ShapeCorners, plugin id `kwin4_effect_shapecorners`) are now built, installed and uninstalled by Kiri while preserving `[Effect-blurplus]` and `[Round-Corners]` in `kwinrc`.
- **Theme tab:** `ThemePanel` folds sttm/blsw mode editing into Kiri's settings (wallpaper preview, colour pickers, generation from wallpaper, custom modes); `SharedTheme.h` derives and publishes shared Glass/ShapeCorners colours and refreshes running effects; `tools/theme-palette.py` extracts an accent colour from a wallpaper.
- **BlurMatch** understands Glass, Better Blur DX and stock KWin blur settings, including Glass tint/refraction/rim/grading and force-match modes.
- **New settings/key actions:** `focusFollowsMouseShortcutDelay`, `animOverlay*`, `overlayFadeOnly`, `dndEdgeWorkspaceSwitchDelay` default 450 ms, `desktop-remove`; internal `focus-under-pointer` and `pointer-shortcut`.
- **Installer/uninstaller/packaging:** updated dependencies (`kdecoration`, `kguiaddons`), bundled effects and settings pages install/uninstall, theme-palette helper packaging, generated settings UI updates, translations for de/ru/uk/zh_CN, docs and tests.

## Install

Needs Plasma 6.6 or newer. 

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
