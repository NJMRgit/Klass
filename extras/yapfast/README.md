# Yapfast extra (2026-12-11, r6)

Klass integrates with Yapfast through its custom themes, its `--theme-dev` live
theme folder and its upstream See-through window support. Those are features
of [upstream Yapfast](https://github.com/yapfast/yapfast) itself (pinned here
to commit `c02ce74c66a61f44b81b772fd40781e47e3c7505`, 2026-12-10, after v0.5.0,
the iced-window client): the local patch set does not add theming features,
only one fix keeping dialog cards opaque with package palette themes. The
Glass'd theme, `apply-glass-theme.sh` and Klass's generated themes under
`~/.local/share/yapfast/themes/klass/` otherwise work with an **unpatched**
upstream Yapfast build as well.

The optional local patch set adds desktop conveniences (monochrome tray icon,
tray left-click toggle, server-rail inset, touchpad momentum) and the dialog
opacity fix, plus copies of these helper scripts for convenience.

## What is here

```
local-patches.patch     optional local diff against the pinned upstream commit
apply-glass-theme.sh    enable the standalone Glass'd theme + See-through window in a profile
glass-theme.json        the standalone Glass'd theme layout
build.sh / install.sh   build and install either a patched or unpatched source tree
BUILD.md                full build notes: dependencies, pinned WebRTC, patches, theming
LICENSE                 Yapfast's GPL-3.0-or-later licence
```

The patch adds copies of `build.sh`, `install.sh`, `apply-glass-theme.sh`,
`glass-theme.json` and `BUILD.md` to the patched tree; the same files live here
so they can be used without applying the patch.

## Build and install

Both workflows use the dependencies listed in `BUILD.md`.

### Unpatched upstream source

```bash
git clone https://github.com/yapfast/yapfast
cd yapfast
git checkout c02ce74c66a61f44b81b772fd40781e47e3c7505

/path/to/klass/extras/yapfast/build.sh "$PWD"
YAPFAST_SRC="$PWD" /path/to/klass/extras/yapfast/install.sh --no-mime
/path/to/klass/extras/yapfast/apply-glass-theme.sh
```

`build.sh` accepts a source directory as its argument or via `YAPFAST_SRC` and
builds `.build/target/release/yapfast` inside that checkout. `install.sh` also
works from this directory with `YAPFAST_SRC` pointing at an upstream checkout
or with `YAPFAST_BIN=/path/to/yapfast` pointing at an existing build; it
installs the desktop entry with the `--theme-dev` flag and does not touch
`layout.json`. The Glass'd theme helper uses only upstream Yapfast fields
(`custom_themes`, `see_through`, `gpu_rendering`).

### With the optional local patches

```bash
git clone https://github.com/yapfast/yapfast
cd yapfast
git checkout c02ce74c66a61f44b81b772fd40781e47e3c7505
git apply /path/to/klass/extras/yapfast/local-patches.patch
./build.sh
./install.sh --no-mime     # leaves discord:// link handling alone
```

The first build takes roughly 20–45 minutes and 5–8 GiB of disk. Use the exact
commit from the patch header if the short hash differs; `BUILD.md` has the
full dependency list and notes. The direct copies of `build.sh` and
`install.sh` here are the same files the patch adds.

The standalone Glass'd theme can be enabled in a profile with:

```bash
/path/to/klass/extras/yapfast/apply-glass-theme.sh     # close Yapfast first; it writes layout.json on exit
```

Klass itself also manages the generated Glass'd and opaque `Klass` themes in
`~/.local/share/yapfast/` and switches between them with the mode's Glass setting.

## Klass live updates

Klass's `tools/theme-integrate.py` writes live Yapfast theme packages to:

```
~/.local/share/yapfast/themes/klass/live
```

so launch Yapfast with `--theme-dev` pointing at that folder for live mode/tint updates.
`tools/theme-integrate.py` keeps the `--theme-dev` flag in both
`~/.local/share/applications/io.github.yapfast.Yapfast.desktop` and
`~/.config/autostart/io.github.yapfast.Yapfast.desktop` (using the absolute path
`~/.local/share/yapfast/themes/klass/live`), and `install.sh` writes it into its launcher too.
`--theme-dev` and `yapfast theme check` are upstream Yapfast features, so this
works with unpatched builds too.
The template Klass starts from is `tools/glass-yapfast-theme.json` in the Klass repository.

## Patches

The five code patches are monochrome tray icon, tray click toggle, server-rail
top inset, touchpad scroll momentum, and keeping dialog cards opaque when a
palette package theme supplies a `raised` paint. They are documented in
`BUILD.md`. The patch set also puts the Glass'd theme files and helpers into
the checkout; those only consume upstream Yapfast capabilities (`theme_api` 1
custom themes, `catppuccin-latte` for light variants, contrast checks,
`--theme-dev` and `see_through`).

## Licence

Yapfast is GPL-3.0-or-later; see `LICENSE`. Third-party components and fonts keep their own
licences upstream.
