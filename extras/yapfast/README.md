# Patched Yapfast extra (2026-12-11, r6)

Klass integrates with Yapfast through its custom themes and live `--theme-dev` theme folder.
This extra contains the local patch set and helpers used for that build of
[Yapfast](https://github.com/yapfast/yapfast), pinned to upstream commit
`c02ce74c66a61f44b81b772fd40781e47e3c7505` (2026-12-10, after v0.5.0, the iced-window client).

## What is here

```
local-patches.patch     the complete local diff against the pinned upstream commit
apply-glass-theme.sh    enable the standalone Glass'd theme + See-through window in a profile
glass-theme.json        the standalone Glass'd theme layout
build.sh / install.sh   build the patched tree and install it under ~/.local
BUILD.md                full build notes: dependencies, pinned WebRTC, what the patches change
LICENSE                 Yapfast's GPL-3.0-or-later licence
```

The patch adds the build scripts and `BUILD.md` to the upstream tree; the copies here are included
so the pieces are visible and can be inspected without applying the patch first.

## Build and install

You need an upstream Yapfast checkout at the pinned commit and the dependencies listed in
`BUILD.md`. From the root of your `klass` checkout:

```bash
git clone https://github.com/yapfast/yapfast
cd yapfast
git checkout c02ce74c66a61f44b81b772fd40781e47e3c7505
git apply /path/to/klass/extras/yapfast/local-patches.patch
./build.sh
./install.sh --no-mime     # leaves discord:// link handling alone
```

`./build.sh` downloads the pinned WebRTC archive into `.build/` and builds
`.build/target/release/yapfast` (the first build takes roughly 20–45 minutes and 5–8 GiB of disk).
Use the commands above with the exact commit from the patch header if the short hash differs;
`BUILD.md` has the full dependency list and notes. The direct copies of `build.sh` and
`install.sh` here are the same files the patch adds.

The standalone Glass'd theme can be enabled in a profile with:

```bash
./apply-glass-theme.sh     # close Yapfast first; it writes layout.json on exit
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
The template Klass starts from is `tools/glass-yapfast-theme.json` in the Klass repository.

## Patches

The patch set and the upstream features it relies on are documented in `BUILD.md`. In short, it
keeps the tray icon/click toggle, server-rail inset, touchpad momentum and Glass'd/See-through
behaviour used on this machine. The generated theme packages that Klass writes already follow
Yapfast's theme package format (`theme_api` 1, `catppuccin-latte` for light variants and contrast
checks in `--theme-dev`).

## Licence

Yapfast is GPL-3.0-or-later; see `LICENSE`. Third-party components and fonts keep their own
licences upstream.
