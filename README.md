# Klass

Klass is a scrolling tiling window manager for KDE Plasma 6 with an integrated theme and effects manager.
It is forked from [Kiri](https://github.com/SeniorMatt/kiri), which is based on
[Karousel](https://github.com/peterfajdiga/karousel), and is inspired by
[niri](https://github.com/YaLTeR/niri). Windows are tiled in columns on an endless horizontal strip:
opening a window keeps the other columns at their widths, and the focused column stays in view.

Tiling and theming are tied together: Klass's theme modes, appearance settings and effects are edited in the
same settings page and can switch the wallpaper, Glass tint, outlines, shadows and application style together,
manually or on a schedule.

## Features

- Column-based scrolling tiling with multiple monitors, tabbed columns, drag-to-edge workspace snapping and
  window rules.
- Overview, native touchpad gestures, window animations, rounded corners/outlines, shadows and screenshot support
  through the bundled KWin effects.
- Integrated theme and effects management: Appearance settings for Glass blur and Rounded Corners outlines act
  as the defaults for every mode. The Theme tab creates and manages wallpaper/colour modes with live previews,
  per-mode Glass/Outlines/Shadows settings, an Advanced toggle that stores only settings changed from the
  Appearance defaults (with a reset button beside each changed setting), custom modes and a flexible schedule
  with time, sunrise, sunset and solar-noon anchors.
- Bundled `tools/klass` theme-control script (installed as `klass`) with auto mode, wallpaper switching, OpenRGB
  profiles (which can also update keyboard RGB profiles), and fastfetch logo/colour support.
- Bundled Dorkly application style (a fork of [Darkly](https://github.com/Bali10050/Darkly)) and the Glass'd
  (`glassd.colors`) colour scheme, which provide the translucent window surfaces needed for transparency to work
  correctly. Each theme has its own Glass toggle: disabling Glass for a mode switches to a generated opaque,
  theme-tinted `glassd-opaque` colour scheme, regenerates the unified Klass Plasma style in its opaque mode (the
  same style also carries Glass/translucent and solid variants, with corners matched to Rounded Corners),
  and applies opaque settings for Dolphin/Dorkly, kitty, Zen Browser (including Zen Internet page themes), Yapfast
  (whose Glass'd and Klass themes carry their own 80% / 0% see-through settings) and Steam/Millennium (when the
  Steam Linux Transparency plugin is installed), restored when Glass is enabled again. The active theme also drives
  the KDE accent colour, supported icon packs (Breeze/Papirus variants, Papirus folder colouring and the generated accent-coloured Klass Mono theme derived from char-white/char-black with Breeze fallback), the generated
  Klass GTK 3/4 theme, the kitty/s2udio terminal palette, and Zen/Yapfast page palettes with stronger surface
  separation and contrast. Small QtQuick style overrides are installed alongside them so QML menus and dropdowns
  get an opaque theme surface in Glass mode instead of showing the window content through them, while ordinary QML
  windows and other popups stay translucent. A mode can also enable Light theme to generate its opaque colour
  scheme, Yapfast theme, kitty background, Steam/Millennium theme and Zen palette with light surfaces and dark text
  instead of the default dark palette.
- Settings search, sidebar navigation and translations for German, Russian, Ukrainian and Simplified Chinese.

## Install

Build the script and bundled effects with:

    make package

Then run the installer from the repository or the unpacked release:

    ./install.sh

`./install.sh` explains each change and asks before applying it. It also builds and installs the bundled
Dorkly style, Glass'd colour schemes and unified Klass Plasma style when the Qt6/KF6 development packages are
available. Interactive installs also offer the optional additions that STTM's installer provided: Pillow for wallpaper colour
generation, OpenRGB RGB profiles, the We10X GTK theme, and Matugen for
Material You colour generation. The effects are built against the installed KWin. `./uninstall.sh` removes Klass
again.

## Theme script

`tools/klass` is installed to `~/.local/bin/klass`. It stores mode values as variables in the script itself and
applies the selected mode to KWin, the wallpaper, OpenRGB (including keyboard RGB profiles), fastfetch and the
Glass/opaque application integration. Run `klass` for the available modes or `klass <mode>` to apply one.

### Steam / Millennium integration

When the Steam Linux Transparency (STLT) plugin is installed, `theme-integrate.py` writes the live Steam theme
state and CSS to `~/.local/state/klass/steam-theme.json` and `steam-theme.css`. The state records the running
`steamuiBuild`, and the generated CSS header names it too, because Steam's hashed UI class names are specific to
each UI build. Glass mode keeps STLT's transparent theme, while opaque mode supplies an opaque Klass-palette Steam
theme that follows the mode's 0–100 lightness slider (dark to light). The STLT plugin backend/frontend picks the files up live, so switching
Glass or changing the slider updates Steam windows without restarting Steam or editing Quick CSS. See
[`tools/steam-theme.css`](tools/steam-theme.css) for the base theme and the
[STLT repository](https://github.com/NJMRgit/STLT) for the plugin.

## Extras

Optional pieces used with Klass live under [`extras/`](extras/README.md), each with its own README:

- [`extras/zen/`](extras/zen/README.md) — the Klass Zen Browser extension and native messaging bridge
  for live transparency toggling and Klass-tinted web pages.
- [`extras/yapfast/`](extras/yapfast/README.md) — Yapfast build/install helpers and the Glass'd
  theme helper used by Klass's Yapfast integration,
  plus an optional local patch set.

## Credits

Klass is forked from the original [Kiri](https://github.com/SeniorMatt/kiri) project by Senior Matthew, which in
turn is a fork of [Karousel](https://github.com/peterfajdiga/karousel) by Peter Fajdiga. The bundled Dorkly
style is a fork of the [Darkly](https://github.com/Bali10050/Darkly) theme by Bali10050.

## Build and tests

    make build        # regenerate settings UI, translations and package files
    make test         # run UI/effect tests plus the theme suites
    make theme-test   # run only the isolated theme tests (no desktop session needed)
    make package      # build the release tarball

The theme suites cover opaque palette updates, Glass <-> opaque switching and restore,
KDE/GTK/kitty/Yapfast/Steam/Plasma output consistency, and the design constraints
listed in [`docs/theme-constraints.md`](docs/theme-constraints.md). They run in
temporary HOME/XDG directories and never touch the live desktop configuration.

## License

GPLv3. See [LICENSE](LICENSE).
