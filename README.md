# Klass

**Klass is an all-in-one theme engine and tiling tool for KDE Plasma 6**

It brings niri style scrolling and overview to KDE, along with a way to make consistent glass and monochromatic themes.
It is inspired by
[niri](https://github.com/YaLTeR/niri) and grows out of [Kiri](https://github.com/SeniorMatt/kiri) and
[Karousel](https://github.com/peterfajdiga/karousel).


## Gallery

### Glass or opaque, light or dark

A Klass theme can render your entire desktop in **Glass** mode — translucent windows over a theme-tinted,
blurred background — or in **opaque** mode with solid, theme-tinted surfaces. Opaque themes can be light or
dark, and each mode carries its own wallpaper, accent, outlines and application colours.

<p align="center">
  <img src="docs/screenshots/theme-glass-morning.webp" width="49%" alt="Glass theme with morning wallpaper">
  <img src="docs/screenshots/theme-opaque-morning.webp" width="49%" alt="Opaque light theme with morning wallpaper">
</p>
<p align="center">
  <img src="docs/screenshots/theme-glass-noon.webp" width="49%" alt="Glass theme with noon wallpaper">
  <img src="docs/screenshots/theme-opaque-noon.webp" width="49%" alt="Opaque light theme with noon wallpaper">
</p>
<p align="center">
  <img src="docs/screenshots/theme-glass-afternoon.webp" width="49%" alt="Glass theme with afternoon wallpaper">
  <img src="docs/screenshots/theme-opaque-afternoon.webp" width="49%" alt="Opaque light theme with afternoon wallpaper">
</p>
<p align="center">
  <img src="docs/screenshots/theme-glass-evening.webp" width="49%" alt="Glass theme with evening wallpaper">
  <img src="docs/screenshots/theme-opaque-evening.webp" width="49%" alt="Opaque warm theme with evening wallpaper">
</p>
<p align="center">
  <img src="docs/screenshots/theme-glass-night.webp" width="49%" alt="Glass theme with night wallpaper">
  <img src="docs/screenshots/theme-opaque-night.webp" width="49%" alt="Opaque dark theme with night wallpaper">
</p>

### Theme settings

Each mode has its own wallpaper and generated palette, Glass toggle, light/dark slider, outline and shadow
settings, with a live preview while you edit. The appearance tab offers global presets for the included effects, while every theme has the ability override each option individually

<p align="center">
  <img src="docs/screenshots/settings-theme.webp" width="49%" alt="Theme appearance settings">
  <img src="docs/screenshots/settings-glass.webp" width="49%" alt="Glass settings">
</p>

### Scheduling

Modes can switch automatically at fixed times or follow the sun for your location — sunrise, sunset and solar
noon anchors, with every other scheduled mode keeping its relative place between them.

![Theme schedule settings](docs/screenshots/settings-schedule.webp)

### Overview


<video controls loop muted playsinline preload="metadata" poster="docs/screenshots/demo-overview-poster.webp">
  <source src="docs/screenshots/demo-overview.mp4" type="video/mp4">
  <a href="docs/screenshots/demo-overview.mp4"><img src="docs/screenshots/demo-overview-poster.webp" alt="Klass overview demo"></a>
</video>

<video controls loop muted playsinline preload="metadata" poster="docs/screenshots/demo-overview-virtual-desktops-poster.webp">
  <source src="docs/screenshots/demo-overview-virtual-desktops.mp4" type="video/mp4">
  <a href="docs/screenshots/demo-overview-virtual-desktops.mp4"><img src="docs/screenshots/demo-overview-virtual-desktops-poster.webp" alt="Virtual desktops in the Klass overview"></a>
</video>


### Resizing and repositioning windows

Windows live in resizable columns that move past each other while the strip scrolls to follow focus.

<video controls loop muted playsinline preload="metadata" poster="docs/screenshots/demo-resize-reposition-poster.webp">
  <source src="docs/screenshots/demo-resize-reposition.mp4" type="video/mp4">
  <a href="docs/screenshots/demo-resize-reposition.mp4"><img src="docs/screenshots/demo-resize-reposition-poster.webp" alt="Resizing and repositioning Klass columns"></a>
</video>


## Try it

Klass installs per user and asks before changing anything. On a source checkout, build a release first:

```sh
make package
```

Then run the installer from the checkout or unpacked release:

```sh
./install.sh
```

From a git checkout, run `./tools/install.sh`. The installer builds the compiled effects against your installed
KWin, installs the KWin script, Dorkly style, Glass'd colour schemes and Plasma style, and offers the optional
extras (Pillow for wallpaper colours, OpenRGB profiles, the We10X GTK theme and Matugen). Run it again after a KWin
update to rebuild the effects. `./uninstall.sh` reverses the installation.

Nix users can use the supplied flake. See [`nix/`](nix) and the comments at the top of
[`tools/install.sh`](tools/install.sh) for details.

## Extras and optional companions

Optional integrations live under [`extras/`](extras/README.md):

- [Klass for Zen Browser](extras/zen/README.md) — live transparency control and page theming.
- [Yapfast helpers](extras/yapfast/README.md) — build/install helpers and Glass'd theme integration.

## Documentation for developers

The root README is the tour. The implementation details live closer to the code:

- [`docs/README.md`](docs/README.md) — index of technical notes and design constraints.
- [`effect-cpp/README.md`](effect-cpp/README.md) — compiled KWin effects: decorations, motion, overview, swipe,
  Glass, rounded corners and the settings page.
- [`src/README.md`](src/README.md) — the TypeScript tiling engine, layout model, input handling, rules and tests.
- [`package/README.md`](package/README.md) — the KWin script package, QML UI and generated configuration.
- [`tools/README.md`](tools/README.md) — installer, theme-switching script, theme helpers, scheduling and tests.
- [`darkly-fork/README.md`](darkly-fork/README.md) — Dorkly, Klass's fork of the Darkly application style.
- [`extras/README.md`](extras/README.md) — browser and companion app integrations.

Useful commands:

```sh
make build        # regenerate settings UI, translations and package files
make theme-test   # isolated theme/palette/integration tests (no live desktop needed)
make test         # full test suite (UI/effect tests and theme suites)
make package      # build the release tarball and KDE Store .kwinscript
```

## Credits

Klass is forked from [Kiri](https://github.com/SeniorMatt/kiri) by Senior Matthew, which in turn is based on
[Karousel](https://github.com/peterfajdiga/karousel) by Peter Fajdiga. The scrolling tiling model and many
interaction details are inspired by [niri](https://github.com/YaLTeR/niri) by Ivan Molodetskikh. The bundled Dorkly
style is a fork of [Darkly](https://github.com/Bali10050/Darkly) by Bali10050.

## License

GPLv3. See [LICENSE](LICENSE).
