# Klass design and motion layer

Klass adds a lightweight visual layer across its theme helpers, the Dorkly Qt
style and the KWin effects. The shared values live in `tools/theme-tokens.py`
and are used directly by the helpers; there is no environment switch.

```sh
python3 tools/theme-tokens.py --print-tokens
```

## Materials

| Feature | Where it is applied in Klass |
|---|---|
| **Opaque surfaces** — saturated active-tinted backgrounds | `tools/theme-colorscheme.py` builds the opaque `klass-opaque` scheme with Klass's saturated active-colour tint (18% theme over the dark base, 37–55% into white for light surfaces). The GTK/KDE palette stays contrast-checked and opaque in Glass-off mode. |
| **Inset fields** — one step deeper with a hairline and soft inner shadow | `tools/theme-gtk.py` design CSS layer (entries, spin buttons, text views, cards, frames, calendars); `tools/theme-desktoptheme.py` generates `widgets/lineedit.svg` with inset inner-shadow bands; `tools/theme-integrate.py` injects the same field rules into Steam's CSS and exposes the tokens to Zen; Dorkly's `renderLineEditFade`/`renderLineEditWipe` draw the inset field in Qt-style apps. |
| **Glass tint** — strong blur, saturation/brightness/contrast boost, 90% tint for transient chrome | Klass's Glass defaults stay Klass's defaults (`blur.kcfg` untouched); the token values (`BlurStrength=9`, `BlurFinetune=10`, `Saturation=1.12`, `Brightness=1.04`, `Contrast=1.08`, Oklab, menus/docks blur) are available as an opt-in Appearance preset. `theme-desktoptheme.py` keeps the classic per-surface Glass alphas (panel 62%, dialog 64%, tooltip 68%, widget 60%); the GTK design layer adds glass tint to transient chrome; Steam gets `backdrop-filter` tokens. |
| **Pointer glow** — pointer-lit controls with distinct hover/active/focus and toggle colours | `darkly-fork/kstyle/darklyhelper.cpp` has a persistent pointer tracker: an 88 px radial gradient lights button fills and hairlines from the pointer, continuously tracks pointer movement, lights nearby controls faintly within a 60 px ramp, and fades in/out over 120 ms (no jump on hover-enter/leave). GTK and Steam layers add radial hover gradients, distinct pressed/checked/focus states and 120 ms/140 ms transitions; toggle state uses the accent, destructive states use the error colours. |
| **Focus blur (Veil)** — gradual radial blur, desaturation and dimming around an active anchor across the screen (including wallpaper) | `effect-cpp/src/DecorationsEffect.cpp` + `shaders/klass_corners_core.frag`: when a trigger window is active, every other surface on the screen — windows, panels and the desktop wallpaper — is blurred radially around its frame, with a smooth 7x7 Gaussian blur, desaturation and brightness drop all ramping up gradually from the anchor edge and reaching their maxima (2 px sigma blur, 50% desaturation, 3% dim) at `krunnerBlurRadius` (default 900 px) and beyond. Direct scanout is blocked while the blur is visible or fading so overlay planes cannot bypass the shader. It fades in/out over 160 ms (scaled by the animation speed setting) when the anchor opens/closes. Opt-in triggers in `kwinrc [Script-klass]` (all default off, also available in Klass settings under Appearance > Focus blur): `krunnerBlur=true` for KRunner, `krunnerBlurPolkit=true` for polkit authentication prompts, and `krunnerBlurChildPopups=true` for transient child dialogs and popup windows (menus, dropdowns, tooltips). Tune with `krunnerBlurRadius`, `krunnerBlurSigma`, `krunnerBlurDesaturation`, `krunnerBlurBrightness` and `krunnerBlurTint` (tints the desaturated areas with the theme's dominant colour in proportion to their desaturation); the controls are in the same group. Ordinary focus changes remain untouched unless one of these triggers is enabled. |

## Motion

| Rule | Klass implementation |
|---|---|
| Springs keep their configured character; duration scales gently with distance and retargeting continues from the current position and speed | Optional and off by default (`motionEnhancements=false` preserves unmodified Klass/niri motion). When enabled, `MotionEffect` keeps the user's configured `animWindowMovement` / `animWindowResize` springs and layers a gentle distance time multiplier plus per-axis arcs on top, with no hard cutoff so the real spring settles naturally. Set `motionEnhancements=true` in `kwinrc [Script-klass]` to opt in (Animations > Misc in Klass settings). |
| Fades only change colour/opacity; colours, borders and shadows fade together | Rounded Corners keeps Klass's 250 ms default and interpolates border, shadow and outline config together; the shared CSS layers use 120 ms linear colour transitions and 140 ms scale transitions for GTK/Steam. |
| Arcs: when moving/growing on both axes, one axis leads and takes 60% of the duration; vertical leads by default, horizontal from a side screen edge; the leading axis swaps on return; maximize vertical-leads, restore horizontal-leads | `MotionEffect::onGeometryChanged` creates separate X/Y springs: vertical leads at 60% for normal moves, horizontal leads when the old frame touches the left/right screen edge, and the leading axis swaps when the new move reverses the previous one. Resizes use vertical-lead when growing (maximize) and horizontal-lead when shrinking (restore). |
| Origin: surfaces grow out of their origin; opaque by halfway; shape difference half squeezed and half cropped | Not applied: pointer-origin scaling was tried for layer-shell overlays and removed because it was undesirable for fullscreen overlays. Windows and overlays keep Klass's original open/close/fade behaviour; normal windows use the configured `animWindowOpen` spring (KRunner pops with the user's preset). |
| Direction: replacing views moves 72 px in navigation direction, old fades first 2/3, new fades last 2/3 | Tokenized (`theme-tokens.py`), but Klass has no page-stack navigation of its own (Dolphin/Kirigami pages are outside Klass); not applied. |
| Making room: a leaving item fades and shrinks to 94%; remaining items close the gap 90 ms later | Optional: Klass's `closeRelayoutDelay` default remains 0; set it to 90 ms to make the remaining columns close the gap after a closing window starts fading. The closing window itself keeps Klass's original 0.8 scale close. |
| Gestures: complete if past 25%, or a flick can cover the whole way in one second | `SwipeEffect::liveEnd` uses `p >= 0.25 || velocity >= 1 - p` (one-second flick) when `motionEnhancements` is on; the niri projection rule stays available with `motionEnhancements=false`. |

## Iconography

- Tokens for symbolic icon sizes, 1 px lines, 10% object fills, accent
  actions, 25% state fills, badges, off-state gap and 40% level fills live in
  `theme-tokens.py` and are printed by `--print-tokens`.
- Folders recoloured by `tools/theme-kde.py` take the accent colour darkened by
  10%. This applies to the Papirus folder recolouring path.
- Klass does not ship its own icon theme; Breeze/Papirus SVG geometry is kept.

## Implementation notes

- `tools/theme-tokens.py` — shared tokens and `--print-tokens`.
- `tools/theme-colorscheme.py` — opaque colour schemes.
- `tools/theme-gtk.py` — GTK design layer.
- `tools/theme-desktoptheme.py` — Plasma surfaces and inset line edit.
- `tools/theme-integrate.py` — Steam/Zen CSS layers and token variables.
- `tools/theme-kde.py` — accent-darkened folders.
- `tools/theme-effective.py` — merges `klass-theme-defaults` (Appearance tab)
  and applies a mode's per-mode overrides only when that mode's Advanced toggle
  is on; themes never replace global Appearance settings while Advanced is off.
- `effect-cpp/common/NiriAnim.h` — `motionDistanceTimeFactor` and motion constants.
- `effect-cpp/motion/MotionEffect.cpp` — configured-spring arcs, original open/close scales, making room.
- `effect-cpp/swipe/SwipeEffect.cpp` — 25% / one-second flick gesture rule.
- `effect-cpp/src/DecorationsEffect.cpp` — KRunner focus blur (plus `effect-cpp/shaders/klass_corners_core.frag`).
- `darkly-fork/kstyle/darklyhelper.cpp` — pointer glow tracker and inset line edits.
- `darkly-fork/kstyle/darklystyle.cpp` — registers button/combobox controls with the pointer tracker.

Run `python3 tools/test-theme-layer.py` and `sh tools/test-anim.sh` for the
design and motion checks.
