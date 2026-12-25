# Klass

**Klass is a scrolling tiling window manager and complete desktop theme for KDE Plasma 6.**

Windows live in columns on an endless horizontal strip. New windows join the strip without squashing the
columns you already have open, and the column you are working in always stays in view. It is inspired by
[niri](https://github.com/YaLTeR/niri) and grows out of [Kiri](https://github.com/SeniorMatt/kiri) and
[Karousel](https://github.com/peterfajdiga/karousel).

What makes Klass different is that the window manager and the look of your desktop are one thing. A theme mode
can change the wallpaper, window tint, outlines, shadows, accent colour and an entire set of matching application
themes together — either from the settings page or automatically on a schedule — and Glass mode can turn every
translucent surface opaque and back again without restarting your apps.

## A tour of Klass

### Windows that flow instead of fighting

- **Scrolling columns:** focus a column and the strip scrolls smoothly to keep it centred. Opening a window adds a
  column instead of resizing everything around it.
- **Multiple monitors, made simple:** each screen has its own desktop strip, and focus follows your work between them.
- **Tabbed columns:** group windows into tabs when a column gets crowded.
- **Floating windows and window rules:** keep dialogs and utility windows floating, or match windows by app, title or
  other properties and give them their own behavior.
- **Dynamic workspaces:** desktops can appear as you need them and tidy themselves away when empty.
- **Drag to the edge to move on:** carry a window to the screen edge to move it to the next workspace.

### An overview made for the layout

- **Overview:** every workspace is zoomed out and stacked vertically, with windows where Klass placed them. You can
  drag windows between workspaces or pull one out to float.
- **Native gestures:** touchpad swipes scroll the view and switch workspaces, shipped through Klass's own KWin
  effects rather than an external gesture daemon.
- **Smooth motion:** movement, resizing, opening and closing use spring animations, with cross-fades when a window
  changes size.
- **Rounded corners, outlines and shadows:** drawn and animated with the window itself, with an accent-coloured
  focus ring for the active window.

### Themes that match the whole desktop

- **Modes with live previews:** Morning, Noon, Afternoon, Evening and Night are ready to use. Pick a wallpaper and
  Klass can derive the palette from it, or choose your own colours. Add as many custom modes as you like.
- **One-click appearance:** each mode can carry its own wallpaper, tint, outlines, shadows, Glass setting, opaque
  light or dark surface colors, icon colouring and more.
- **Flexible schedules:** switch by time of day, by sunrise and sunset, or at solar noon for your location.
- **Glass mode:** translucent blurred windows, panels and menus with a theme-tinted glass effect. Turn Glass off
  for a mode and the same palette becomes a solid, readable opaque theme.
- **Light themes:** a mode can ask for a light opaque variant with dark text while keeping its accent colour.
- **Advanced overrides only when you need them:** the Appearance page sets the defaults. A mode's Advanced panel
  stores only the values you change from those defaults, so tweaking one mode does not silently fork the others.

### Your whole desktop follows the theme

Changing the active mode or the Glass switch updates far more than the window decoration:

- KDE accent colour, selection and focus colours, and supported icon themes (including accent-coloured Papirus
  folders and the generated **Klass Mono** monochrome icon family).
- The **Klass** Plasma style, bundled **Dorkly** application style (a fork of Darkly) and **Glass'd** colour
  scheme, with matching Glass and opaque variants.
- GTK 3 and GTK 4 applications through a generated Klass theme.
- **kitty** and **s2udio** terminal colours, tuned for readable contrast on both dark and mid-tone backgrounds.
- **Zen Browser** page theming and live transparency, with the optional Klass Zen extension.
- **Yapfast** and **Steam / Millennium** themes, including see-through Glass packages and opaque fallbacks.
- Wallpaper switching, OpenRGB lighting profiles, and fastfetch terminal colours and logo.
- A single **Restore** action returns your previous themes and settings.

### A settings page that keeps up with it

- Klass adds its own settings page to System Settings, with the same controls as KWin's script page plus the Theme,
  Appearance, Glass and Rounded Corners panels.
- Search across settings, browse by sidebar, and use reset buttons beside individual overrides.
- The Theme page shows live previews of each mode and updates the running desktop as you apply it.
- Available in English, German, Russian, Ukrainian and Simplified Chinese.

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
