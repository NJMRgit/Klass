# High-contrast kitty palette + s2udio Klass theme handoff

`tools/theme-kitty.py` is a standalone (stdlib-only) helper that owns the
managed kitty colour block and a reversible s2udio Klass theme. It is loaded
by `tools/theme-integrate.py`; it has not modified live configs itself, and
Steam is untouched.

## Kitty background: restored to the original linear blend

Opaque (`glass=off`) uses exactly the old `kitty_background()` blend:

```
mix(mix((10,11,12), active, 0.18), tint_light(active, 0.47), lightness / 100)
```

So evening (`active=#b07200`, `inactive=#705625`) at lightness 50 is again
`#816e48`, matching KDE's glassd-opaque main surface. Endpoints are unchanged
(evening L0 `#281e0a`, L100 `#dabd87`). The previous light-beige midpoint
override (`#e7d5b2`) is gone.

`glass=on` is unchanged in behaviour: near-black theme-tinted background
(`#050608`–`#0f0d10`), **no** `background_opacity` and no `background_blur`
in the block, so `quick-access-terminal.conf`'s `background_opacity 0.4` is
preserved. `glass=off` appends `background_opacity 1.0` to override it.

Files touched (only if they already exist): `kitty.conf` and
`quick-access-terminal.conf` under the kitty config dir. The managed
`# BEGIN KLASS GLASS` block is removed and appended at the end (override
ordering), lines outside are preserved byte-for-byte, writes are atomic,
permissions are preserved, and runs are idempotent. `--restore` removes the
block.

## Palette contrast strategy

* Body foreground: target 10:1 where possible, otherwise the higher-contrast
  pure extreme. On `#816e48` that is white at **4.93:1** (black is 4.26:1).
* ANSI `color0`–`color15`: target is dynamic on opaque surfaces:
  `min(4.6, max(3.2, max_achievable_contrast * 0.68))`. On dark/light
  endpoints it stays 4.6:1; on mid-tone grounds (~4.6–7:1 max achievable) it
  drops toward **3.2–3.5:1** so hues survive instead of washing to white.
  Each colour is mixed toward whichever of white/black reaches the target with
  the smallest shift (most hue/saturation retained). Glass mode keeps the
  6:1 target on its near-black surface.
* Selection background: theme accent mixed into the surface, then pushed until
  it differs from the background by at least **2.0:1**; selection foreground
  is at least **4.5:1** on the selection background.
* Cursor = foreground; cursor text = background (same contrast as body text).
* Old low-contrast opaque midpoint reference: white on `#e7d5b2` was ~1.4:1;
  the restored `#816e48` gives 4.93:1.

### Measured kitty contrast (representative modes)

Active/inactive tested: evening `#b07200/#705625`, night `#4c5b5b/#434a4a`,
noon `#ea85aa/#bf7993`, afternoon `#49cdff/#52a6c5`.

Glass off:

| mode | L | background | foreground | fg ratio | ANSI min–max | selection bg / fg | sel fg ratio | sel vs bg |
|---|---:|---|---|---:|---|---|---:|---:|
| evening | 0 | `#281e0a` | `#f4f4f4` | 14.91 | 5.33–16.40 | `#724e09` / `#f4f4f4` | 6.80 | 2.19 |
| evening | 50 | `#816e48` | `#ffffff` | 4.93 | 3.36–4.93 | `#bfa77a` / `#3f3f3f` | 4.53 | 2.12 |
| evening | 100 | `#dabd87` | `#161616` | 10.00 | 4.60–8.72 | `#a97d2a` / `#161616` | 4.87 | 2.05 |
| night | 0 | `#16191a` | `#f2f3f6` | 15.93 | 5.74–17.68 | `#464e4f` / `#f2f3f6` | 7.68 | 2.07 |
| night | 50 | `#606666` | `#ffffff` | 5.85 | 3.98–5.85 | `#979e9e` / `#343434` | 4.57 | 2.15 |
| night | 100 | `#abb2b2` | `#000000` | 9.74 | 4.60–7.32 | `#657070` / `#f1f1f1` | 4.53 | 2.37 |
| noon | 0 | `#322128` | `#f6f4f8` | 13.89 | 4.93–15.18 | `#9d5d75` / `#f6f4f8` | 4.51 | 3.08 |
| noon | 50 | `#947480` | `#000000` | 5.07 | 3.45–3.81 | `#694250` / `#bebebe` | 4.53 | 2.03 |
| noon | 100 | `#f5c6d7` | `#1e1c22` | 11.20 | 4.61–10.48 | `#c07d96` / `#1e1c22` | 5.32 | 2.11 |
| afternoon | 0 | `#152e38` | `#f2f6fa` | 13.07 | 4.61–14.19 | `#368aaa` / `#181919` | 4.51 | 3.63 |
| afternoon | 50 | `#5f8b9c` | `#000000` | 5.66 | 3.85–4.25 | `#275668` / `#c2c2c2` | 4.50 | 2.16 |
| afternoon | 100 | `#a9e8ff` | `#181f25` | 12.42 | 4.60–11.78 | `#51a4c3` / `#181f25` | 5.90 | 2.10 |

Glass on (all L 0–100): foreground 17.70–18.31:1, ANSI 6.26–20.27:1,
selection fg 4.51–8.42:1, selection-vs-bg 2.16–4.27:1, background
`#050608`–`#0f0d10`. Background tint shifts only slightly with lightness.

Exhaustive sweep over all 4 representative colours × lightness 0–100 × both
glass modes: worst foreground **4.59:1** (unavoidable mid-grey at noon L46),
worst ANSI **3.20:1**, worst selection fg **4.50:1**, worst selection delta
**2.00:1**.

At evening L50 the ANSI palette keeps visible hue variety:
`color1 #ffc8c8` (red/pink), `color2 #9de79d` (green), `color3 #ffd75f`
(yellow), `color4 #b3d9ff` (blue), `color5 #edc8ff` (magenta),
`color6 #7be6e6` (cyan), with 3.36–4.93:1 contrast (neutral greys/white
brighter).

## s2udio: reversible Klass theme override

Why not auto-theme: s2udio's auto-theme sets `text_color` to the desktop/KDE
accent. With KDE's light accent `#664303` on `#816e48` that is only **1.80:1**
(and `auto` even prefers sttm's muted mode accent). s2udio draws on the
terminal background, so the terminal-owned `#816e48` stays and s2udio needs
its own high-contrast text/accent.

`apply_s2udio()` now:

1. Generates `$XDG_CONFIG_HOME/s2udio/themes/klass.ron` from the current
   default theme template (`themes/default.ron`, or `s2udio theme` fallback),
   rewriting all colour literals: `text_color`, borders/focus borders,
   highlighted/current items, tab bar, progress/scrollbars, cava, log levels,
   song-table styles, and component badges/status/off styles.
2. Sets top-level `theme: "klass"` in `config.ron`.
3. Sets `auto_theme.source: Off` in `config.ron` and
   `auto_theme_source: Some("off")` in `state.ron` (state overrides config; if
   auto stays on, it overrides the theme's `text_color`).
4. Backs up all three files (theme file's original may be absent) in
   `$XDG_STATE_HOME/klass/theme-kitty-s2udio.json`; `restore_s2udio()` restores
   config/state and removes `klass.ron` if it was created, skipping any file
   the user edited since. Existing backups from the old auto-theme patch are
   retained so restore returns to the true pre-Klass-edit originals.

Theme colours derived from the kitty palette (`build_s2udio_colours`):
`text_color` = kitty foreground; accent = ANSI yellow nudged with
active/inactive and contrast-shaped (bright gold on dark/mid grounds, dark
amber on light grounds); borders = active/inactive blend at ≥3.2:1; current
item/selection = kitty selection bg/fg; muted/off/error/success derived to
meet their targets.

Evening L50 (`bg #816e48`, `active #b07200`, `inactive #705625`):

| s2udio role | colour | contrast on `#816e48` |
|---|---|---:|
| `text_color` / `highlighted_item_style` | `#ffffff` | 4.93:1 |
| `highlight_border_style`, cava, progress, scrollbar | `#f8e5b0` | 3.95:1 |
| `borders_style` | `#dccfb5` | 3.20:1 |
| `current_item_style` / tab active | fg `#3f3f3f` on bg `#bfa77a` | 4.53:1 (2.12:1 vs bg) |
| muted / off / table text | `#fefbf2` | 4.60:1 |
| error / success / log accents | contrast-shaped | 3.95–4.2:1 |

Across all 4 modes × L 0/25/50/75/100 × both glass modes the derived s2udio
theme's worst ratios are: text **4.93:1**, muted **4.77:1**, accent
**3.95:1**, border **3.20:1**, selection fg **4.50:1**. Text is the minimum
possible there because `#816e48`'s max contrast is 4.93:1.

`--s2udio-check` now reports the actual effective text colour (from
`klass.ron` when auto is off, else the auto accent) and its contrast on the
kitty background, plus recommended Klass theme colours when
`--active/--inactive/--lightness/--glass` are supplied.

### Backwards-compatible API

* `theme_kitty.apply_s2udio(desaturate=0.0)` (current `theme-integrate.py`
  call) still works: with no `active` argument it reads the effective palette
  from the kitty config block written by `apply_kitty_integration()`.
* Preferred explicit call (pass colours directly):
  `theme_kitty.apply_s2udio(active, inactive, lightness=level, glass=glass,
  config_dir=xdg_config() / "kitty")`.
* `theme_integrate.apply_s2udio_tool()` no longer needs to wait for a KDE
  AccentColor check, though leaving that guard harmless is fine. It can keep
  calling `apply_s2udio(desaturate=0.0)` unchanged.
* `restore_s2udio()` handles config.ron, state.ron and themes/klass.ron.
* `apply_kitty_integration()` still has the same signature.

## CLI

```
theme-kitty.py --glass on|off --active R,G,B [--inactive R,G,B]
               [--lightness 0..100] [--config-dir DIR] [--dry-run]
               [--report] [--json]
theme-kitty.py --restore [--config-dir DIR] [--dry-run]
theme-kitty.py --s2udio-check [--s2udio-dir DIR] [--kdeglobals PATH]
               [--active R,G,B --inactive R,G,B --lightness N --glass on|off]
theme-kitty.py --s2udio-apply [--active R,G,B --inactive R,G,B
               --lightness N --glass on|off] [--s2udio-dir DIR]
theme-kitty.py --s2udio-restore [--s2udio-dir DIR]
```

## Tests run (temp HOME/XDG only, live files read-only)

* Opaque evening L50 writes `background #816e48` to both kitty files,
  `background_opacity 1.0`, selection `#bfa77a/#3f3f3f`, foreground `#ffffff`.
* Full exhaustive contrast sweep described above.
* glass on preserves `background_opacity 0.4` and omits opacity/blur from the
  block; glass off overrides with `background_opacity 1.0`; block always last;
  outside lines byte-identical; idempotent; restore; 0640 mode preserved.
* s2udio apply via explicit args and via kitty-palette fallback; generated
  `klass.ron` contains none of the old `#8f8f8f/#4b4b4b/#a8a8a8/#575757`
  literals; idempotent second apply.
* Real `/home/nick/.local/bin/s2udio` started in a temp HOME with the patched
  config/state/theme: resolved `AutoThemeConfig { source: Off, desaturate:
  0.0 }`, `theme_name: Some("klass")`, theme text/selection colours present in
  rendered components, no config/theme/state parse errors.
* `--s2udio-check` reports effective text `#ffffff` → **4.93:1** on `#816e48`
  (before apply it reported `#664303` → 1.80:1 warning).
* Restore round-trip removes `klass.ron` and restores exact original
  config.ron/state.ron, including from a simulated old auto-theme backup
  (returns to `source: Auto`, `auto_theme_source: Some("auto")`).
