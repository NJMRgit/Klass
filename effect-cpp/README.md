# Klass KWin effects (`effect-cpp/`)

Klass's window manager is split between a KWin script (`../package`, compiled from `../src`) and a set of
compiled C++20 KWin effects. The script owns layout and policy; these effects do the per-frame rendering and
low-level input work that KWin's JavaScript API cannot express reliably.

Everything here targets KWin 6.6 or newer and is built against the KWin headers installed on the machine. Rebuild
and reinstall after a KWin update.

## Plugins

| Directory | Installed plugin | Purpose |
|---|---|---|
| `src/` | `klass_decorations.so` | Rounded corners, focus ring, borders, shadows and visual state for Klass windows, drawn with the window so they follow animations. Also applies pointer/geometry behavior from the script. |
| `switch/` | `klass_desktop_switch.so` | Vertical desktop switching animation that follows a touchpad swipe and settles without blocking the next switch. |
| `motion/` | `klass_motion.so` | niri-style window animations: move/resize springs, open/close transitions, cross-faded resizes and window mix state. |
| `swipe/` | `klass_swipe.so` | Delivers raw, uncapped 3-finger touchpad swipe deltas to the script so scrolling and gestures feel like niri's view gesture. |
| `overview/` | `klass_overview.so` | niri-style overview: zoomed-out desktops stacked vertically, window tiles at Klass's layout positions, blurred backdrops, drag/drop targets and the QML scene in `overview/qml/`. |
| `mirror/` | `klass_mirror.so` | Gives whole-output screen recordings the already-composed frame instead of rendering the scene and blur a second time, converting HDR output colour and target transforms as needed and skipping the effects chain for the recording view. |
| `glass/` | `glassfix.so` | Patched Glass blur/refraction/tint effect (folded in from kwin-effects-glass 1.6.3). Settings live in kwinrc `[Effect-blurplus]`; configuration is exposed through Klass's Appearance tab rather than a separate KCM. |
| `rounded/` | `kwin4_effect_shapecorners.so` | Folded-in Rounded Corners (ShapeCorners) effect with outlines and shadows. Settings live in `[Round-Corners]` and are driven by Klass's Appearance/Rounded Corners panel. |
| `config/` | `kcm_klass.so` | Klass's System Settings page (Qt Widgets + KCMUtils): Theme, Appearance, Glass and Rounded Corners panels, search, mode previews and live apply. |
| `kcm_kwin_effects/` | `kcm_kwin_effects.so` (user override) | Klass's fork of KWin's Desktop Effects page, hiding Glass and Rounded Corners from the generic list because Klass toggles them in Appearance. |

`glass/` and `rounded/` are marked in their CMake files as bundled forks: their plugin ids and kwinrc groups stay
compatible with upstream so existing configs continue to work. Klass's `setup`/`klass` script loads and unloads
them, and `klass_decorations` owns its own corner/ring drawing for Klass-managed windows.

## Effect refinements

- `motion/`: optional `motionEnhancements` (off by default) keeps the configured animation springs and layers
  distance-scaled timing and per-axis 60% leading arcs on top. Normal windows and overlays keep Klass's original
  open/close/fade behaviour (including KRunner's springy scale). Set `motionEnhancements=true` in `kwinrc [Script-klass]`
  to opt in. Layer-shell overlay opens wait for the overlay's first visible painted frame before starting their
  configured animation. Optional `popupGrowFromPointer=true` (off by default) gives context menus, submenus and
  Plasma flyouts a combined pointer-anchored opening: a quick fade-in runs alongside a longer spring grow-out with a
  small overshoot at the end; closing combines shrink and fade-out in one faster spring. It owns both animations
  instead of KWin's separate popup fade.
- `src/DecorationsEffect`: optional focus blur (`krunnerBlur=true` in `[Script-klass]`, off by default) applies while
  KRunner is active: all other surfaces on the screen, including the desktop wallpaper and panels, get a smooth 7x7
  Gaussian blur whose strength, desaturation and brightness drop ramp up gradually with distance from the anchor,
  reaching 2 px sigma blur / 50% desaturation at `krunnerBlurRadius` (default 900 px). Optional toggles extend the same
  blur to polkit authentication prompts (`krunnerBlurPolkit=true`) and to transient child dialogs and popup windows
  such as menus, dropdowns and tooltips (`krunnerBlurChildPopups=true`). Direct scanout is blocked while the blur is
  visible or fading. The effect fades in/out over 160 ms when the anchor opens/closes. `krunnerBlurRadius`,
  `krunnerBlurSigma`, `krunnerBlurDesaturation`, `krunnerBlurBrightness` and `krunnerBlurTint` (tints the
  desaturated areas with the theme's dominant colour in proportion to their desaturation) tune it;
  `KLASS_NO_KRUNNER_BLUR=1` disables
  it for one run.
- `glass/`: Klass's original `blur.kcfg` defaults are preserved and opaque application backgrounds keep Klass's
  saturated active-colour tint. The shared design tokens live in `tools/theme-tokens.py`; theme switches merge the
  Appearance-tab defaults in `klass-theme-defaults` and only apply per-mode overrides when that mode's Advanced toggle
  is enabled.
- `swipe/`: gesture release commits past 25% or on a one-second flick when `motionEnhancements` is on.

## Shared code (`common/`)

Header-only helpers shared across plugins and the KCM:

- `KwinCompat.h`, `KwinVersion.h`, `PerScreen.h`, `KlassRoles.h` — compatibility shims and role names across
  KWin 6.6, 6.7 and 6.8 API differences (paint hook signatures, per-screen desktops, `RectF`/`RegionF`).
- `BlurMatch.h` — reads which blur effect is loaded and its effective passes/settings; used by decorations and
  overview to match Glass/kwin blur behavior.
- `KlassColor.h`, `SharedTheme.h`, `PlasmaAccent.h` — colour parsing, Glass tint/outline synchronization and KDE
  accent/portal helpers.
- `ReconfigureEffects.h`, `KlassDBus.h` — asynchronous effect reload/reconfigure helpers for the KCM.
- `AnimConfig.h`, `NiriAnim.h`, `NiriSwipe.h`, `GestureBinds.h`, `ModifierOnly.h`, `PointerGrab.h` — shared
  animation, gesture and input plumbing.
- `SettingsBackup.h`, `TouchpadConfig.h`, `MixRole.h` — supporting state for settings migration, touchpad config
  and window cross-fades.

## Configuration and data flow

- The script writes effect channels (JSON strings and properties on the script's QML base object) rather than
  editing many separate configs on every frame. `config/klass_config.json` and the generated KCFG classes
  (`KlassGlassConfig`, `KlassRoundedConfig`) describe the settings that back the Appearance defaults and per-mode
  overrides.
- `ThemeStorage.cpp` merges `klass-theme-defaults` with `klass-theme-overrides.json` and writes `[Effect-blurplus]`
  and `[Round-Corners]` into `kwinrc`. `tools/theme-effective.py` performs the same merge for the `klass` script.
- Mode-owned colour keys (`TintColor`, `OutlineColor`, `ShadowColor`, etc.) are deliberately not copied from
  defaults; the theme script writes the selected mode's colours itself to avoid flashing another mode's palette.
- Effective settings and the UI previews are described by `ThemePanel`, `EffectPanels`, `ThemeStorage` and
  `SettingsSearch`; QML-facing editors are in `config/*.h/.cpp`.

## Building

Prerequisites are CMake, a C++20 compiler, ECM, Qt 6 (Core, Gui, Widgets, DBus, OpenGL, Quick/QML where the KCM
needs it, UiTools), KF6 (Config, CoreAddons, ConfigWidgets, KCMUtils, I18n, XmlGui, GlobalAccel, Package where
applicable), KWin development headers, KDecoration3, libepoxy and XCB for the rounded-corners module. The installer
(`../tools/install.sh`) prints the exact distro package list and can build inside a toolbox/distrobox on atomic
distros.

Direct build example:

```sh
cmake -S effect-cpp -B effect-cpp/build \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$HOME/.local" \
    -DKDE_INSTALL_QTPLUGINDIR="$HOME/.local/lib/qt6/plugins"
cmake --build effect-cpp/build -j"$(nproc)"
cmake --install effect-cpp/build
```

`tools/install.sh` uses its own build directory, sets the correct Qt plugin path for the distro, keeps a copy of
the previous plugins for rollback, and ensures KWin finds user plugins through `QT_PLUGIN_PATH`. The KCM and
`kcm_kwin_effects` override are optional at configure time: if their dependencies are missing the build warns and
continues, and KWin falls back to its generic script settings page.

## Testing and invariants

- Theme/plugin-independent behavior is covered by `make theme-test` (`../tools/test-theme-*.py` and the shell
  suite). The C++ utility tests under `../tools/test/` cover config merging, colour helpers, version checks,
  pointer grabs and niri animation compatibility.
- Design constraints touching the effects live in `../docs/theme-constraints.md`: re-evaluate effects
  asynchronously from the KCM so a busy compositor never blocks the settings UI, keep `Effect-blurplus` and
  `Round-Corners` config keys in sync with the theme helpers, and keep Glass/Dolphin/QtQuick surfaces translucent
  or opaque according to the active scheme.

## Test hooks and security boundary

The effects register their production D-Bus API on `/KlassDecorations`, `/KlassOverview`, `/KlassMotion`,
`/KlassSwipe`, and `/KlassDesktopSwitch` at all times (including the script's production setters, `warpPointer` for
warp-mouse-to-focus, `setParkedPositions`, and `poll`/`command`). Test-only slots (synthetic input and recording
helpers such as `debugSwipe`, `debugKey`, `debugGesture`, `debugPinch`, `debugFrames`, `debugVisual`, `debugWheel`,
`debugRing`, `debugHint`, `debugScroll`, `debugPosition`, `debugAnim`/`debugTimeFactor`, and the `debug*` state
getters) are gated by `KlassTestHooks::enabled()` in `config/KlassTestHooks.h`: they are enabled only when the effects
are compiled with `-DKLASS_TEST_HOOKS` or when KWin is started with `KLASS_TEST_HOOKS=1` in its environment. Otherwise
they return safe empty/no-op values, so a normal desktop session exposes no synthetic input, recording, or pointer-warp
hooks to other session-bus peers. `tools/test-mode.sh` should set `KLASS_TEST_HOOKS=1` for the nested KWin it starts.

`/KlassOverview.org.kde.klass.Overview.storeState` accepts only the fixed per-user cache file
`$XDG_CACHE_HOME/klass-state.conf` (derived on the compositor side; a supplied `path` must name that same file and
`file:` URLs, symlinks, non-regular files and out-of-tree paths are rejected). The INI content is written through a
private temporary file and an atomic `QSaveFile` commit, and validation/write failures are returned to the caller.
