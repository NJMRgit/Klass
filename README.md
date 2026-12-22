# Klass

Klass is a scrolling tiling window manager for KDE Plasma 6, derived from Karousel and inspired by
[niri](https://github.com/YaLTeR/niri). Windows are tiled in columns on an endless horizontal strip:
opening a window keeps the other columns at their widths, and the focused column stays in view.

## Features

- Column-based scrolling tiling with multiple monitors, tabbed columns, drag-to-edge workspace snapping and
  window rules.
- Overview, native touchpad gestures, window animations, rounded corners/outlines, shadows and screenshot support
  through the bundled KWin effects.
- Integrated Appearance settings for Glass blur and Rounded Corners outlines.
- Theme tab for managing wallpaper/colour modes with live previews, per-mode Glass/Outlines/Shadows settings,
  custom modes and a flexible schedule with time, sunrise, sunset and solar-noon anchors.
- Bundled `tools/klass` theme-control script (installed as `klass`) with auto mode, wallpaper switching, OpenRGB,
  fastfetch logo/colour and keyboard colour support.
- Settings search, sidebar navigation and translations for German, Russian, Ukrainian and Simplified Chinese.

## Install

Build the script and bundled effects with:

    make package

Then run the installer from the repository or the unpacked release:

    ./install.sh

`./install.sh` explains each change and asks before applying it. The effects are built against the installed KWin.
`./uninstall.sh` removes Klass again.

## Theme script

`tools/klass` is installed to `~/.local/bin/klass`. It stores mode values as variables in the script itself and
applies the selected mode to KWin, the wallpaper, OpenRGB, fastfetch and the optional keyboard helper. Run
`klass` for the available modes or `klass <mode>` to apply one.

## Build

    make build       # regenerate settings UI, translations and package files
    make test        # run tests
    make package     # build the release tarball

## License

GPLv3. See [LICENSE](LICENSE).
