#!/usr/bin/env python3
"""High-contrast kitty palette and s2udio accent helper for Klass.

Kitty
-----
Writes one managed block (`# BEGIN KLASS GLASS` / `# END KLASS GLASS`) at the
end of `kitty.conf` and, when present, `quick-access-terminal.conf` (the
terminal profile s2udio launches in).  Everything outside the block is kept
byte-for-byte and the block is always appended last so it overrides any earlier
colour/opacity setting in the file.

  * glass=off: opaque surface using Klass's original linear blend
    `mix(mix((10,11,12), active, 0.18), tint_light(active, 0.47), level/100)`
    (`background_opacity 1.0`), so the main layer matches the KDE/opaque theme
    at every lightness (evening L50 -> #816e48).  Foreground / cursor /
    selection / ANSI are contrast-shaped on top of that surface; on mid-tones
    the ANSI target scales down to a 3.2:1 floor and keeps hue instead of
    washing every colour to near-white.  No `background_blur` is written.
  * glass=on: same palette treatment, but a near-black theme-tinted background
    and NO `background_opacity` line.  The user's own opacity (for example
    `background_opacity 0.4` in quick-access-terminal.conf) is preserved, so
    s2udio's quick terminal stays translucent while its text and ANSI colours
    stay readable over the blurred wallpaper.

An existing managed block (including the old 3-line
`background_opacity` / `background` / `background_blur` block) is replaced and
moved to the end.  Writes are atomic and idempotent: applying the same inputs
twice leaves the files untouched the second time.

Integration into `tools/theme-integrate.py`
-------------------------------------------
1. Ship `tools/theme-kitty.py` next to `theme-integrate.py` (update the
   Makefile/install.sh/klass-update file lists).
2. In `apply_kitty(glass, active, inactive, state, light=False, lightness=None)`
   replace the old block builder with:

       import importlib.util
       _spec = importlib.util.spec_from_file_location(
           "theme_kitty", Path(__file__).with_name("theme-kitty.py"))
       theme_kitty = importlib.util.module_from_spec(_spec)
       _spec.loader.exec_module(theme_kitty)
       return theme_kitty.apply_kitty_integration(
           glass, active, inactive,
           lightness=resolve_lightness(light, lightness),
           config_dir=xdg_config() / "kitty",
       )

   (or inline the module at packaging time).  `inactive` is optional
   (defaults to `active`); pass the inactive colour from the caller for a
   closer selection colour.  In `restore_all()`, call
   `theme_kitty.restore_kitty(xdg_config() / "kitty")` (or leave `apply_kitty`
   alone: glass=on keeps a block, only `--restore` removes it entirely).
3. For s2udio, call after kitty is written:

       theme_kitty.apply_s2udio(
           active, inactive,
           lightness=resolve_lightness(light, lightness),
           glass=glass,
           config_dir=xdg_config() / "kitty",
       )

   The older `apply_s2udio(desaturate=0.0)` call still works: when `active` is
   omitted it reads the effective palette from the kitty config block that
   `apply_kitty_integration()` just wrote.  `restore_s2udio()` removes the
   generated theme and restores config.ron/state.ron.

s2udio
------
s2udio's window is transparent (kitty supplies the background).  Its
`auto_theme` uses the desktop AccentColor as `text_color`, which is low
contrast on Klass's mid-tone terminal backgrounds (KDE light accent #664303 on
#816e48 is ~1.8-2.3:1).  s2udio's `derive_theme_accents()` normally overwrites
borders, progress/cava, tab-bar, current and hovered styles from `text_color`;
the generated theme sets `text_color: None` to disable that derivation and
writes every role explicitly.  `apply_s2udio()` writes a reversible
`themes/klass.ron` with a contrast-shaped accent for borders/cava/progress,
deeper body text, a white-ink hover fill that is brighter than the old 0.58x
derived fill but darker than selection, a Dolphin/KDE-derived selection fill
balanced for white current-row ink and black highlighted-chapter ink, a
baby-blue active-tab highlight and explicit preview/scrollbar/progress-track
styles.  `state.ron` appearance carries body text (entries 0/6), selection bg
(entry 3) and highlighted-item ink (entry 4); stale entries and `theme_flags`
are cleared.  Top-level `theme: "klass"`, `auto_theme.source: Off` and state
`auto_theme_source: Some("off")` select it.  All changes, including creation
of klass.ron, are backed up in `$XDG_STATE_HOME/klass/theme-kitty-s2udio.json`;
`restore_s2udio()` puts the files back only when they have not been edited
since.  s2udio hot-reloads config.ron/theme; reopening the quick terminal is
the reliable way to pick up state/theme changes.

CLI
---
  theme-kitty.py --glass on|off --active R,G,B [--inactive R,G,B]
                 [--lightness 0..100] [--config-dir DIR] [--dry-run]
                 [--report] [--json]
  theme-kitty.py --restore [--config-dir DIR] [--dry-run]
  theme-kitty.py --s2udio-check [--s2udio-dir DIR] [--kdeglobals PATH]
                 [--active R,G,B --inactive R,G,B --lightness N --glass on|off]
  theme-kitty.py --s2udio-apply [--active R,G,B --inactive R,G,B
                 --lightness N --glass on|off] [--s2udio-dir DIR]
  theme-kitty.py --s2udio-restore [--s2udio-dir DIR]

Colours may be written as `R,G,B` or `#RRGGBB`.  Python stdlib only.
"""
import argparse
import json
import math
import os
import re
import shutil
import stat
import subprocess
import sys
import tempfile
from pathlib import Path

BEGIN = "# BEGIN KLASS GLASS"
END = "# END KLASS GLASS"
BLOCK_PATTERN = re.compile(
    r"(?ms)^" + re.escape(BEGIN) + r"[^\n]*\n.*?^" + re.escape(END) + r"[^\n]*(?:\n|\Z)"
)

# Opaque background formula shared with theme-integrate.py's kitty_background()
# so glass=off matches the Klass opaque colour scheme.
DARK_BASE = (10, 11, 12)
LIGHT_BASE_SURFACE = (242, 242, 242)

# Dark-mode ANSI bases are deliberately bright and saturated: they are used for
# both dark opaque surfaces and the near-black glass background.  They are
# contrast-adjusted again below against the exact background in use.
DARK_ANSI_BASE = {
    "color0": "#8f98a3",
    "color1": "#ff6b6b",
    "color2": "#5fd75f",
    "color3": "#ffd75f",
    "color4": "#6cb6ff",
    "color5": "#d98cff",
    "color6": "#5fe0e0",
    "color7": "#d7dde5",
    "color8": "#8a94a0",
    "color9": "#ff8a8a",
    "color10": "#8ee88e",
    "color11": "#ffe58a",
    "color12": "#8fc8ff",
    "color13": "#f0a0ff",
    "color14": "#8eeaea",
    "color15": "#ffffff",
}
LIGHT_ANSI_BASE = {
    "color0": "#1f2329",
    "color1": "#b3261e",
    "color2": "#2b6e2f",
    "color3": "#8a6100",
    "color4": "#1f5fa8",
    "color5": "#8a3a9a",
    "color6": "#0f6f78",
    "color7": "#4a5058",
    "color8": "#5c636d",
    "color9": "#d03b32",
    "color10": "#3f8f45",
    "color11": "#a87a00",
    "color12": "#337ac7",
    "color13": "#a655b5",
    "color14": "#26909a",
    "color15": "#2f343a",
}

ANSI_KEYS = tuple("color%d" % i for i in range(16))
ANSI_TARGET = 4.6          # WCAG AA body text, applied on dark/light endpoints
MIN_ANSI_TARGET = 2.2      # mid-tone floor: keeps ANSI palette vivid instead of pastel
ANSI_MID_FACTOR = 0.45     # share of the background's maximum achievable contrast
GLASS_ANSI_TARGET = 6.0    # extra punch for the translucent quick terminal
BODY_TARGET = 10.0         # target body foreground contrast where achievable
SELECTION_MIN_DELTA = 2.0  # selection background must clearly stand out from the bg
S2UDIO_TEXT_TARGET = 4.6
S2UDIO_ACCENT_TARGET = 4.5
S2UDIO_ROW_TARGET = 4.5
# s2udio's derive_theme_accents() builds hovered row bg as 0.58x text_color;
# apply_persisted_appearance() overrides current row bg and derives marked as
# 1.3x current row bg (both truncated per channel, matching the Rust binary).
S2UDIO_HOVER_SCALE = 0.58
S2UDIO_MARKED_SCALE = 1.3


# ---- colour helpers ----------------------------------------------------------------------------


def clamp_rgb(values):
    values = list(values)
    return tuple(max(0, min(255, int(round(values[i])))) for i in range(3))


def mix(a, b, amount):
    amount = max(0.0, min(1.0, amount))
    return clamp_rgb(a[i] * (1.0 - amount) + b[i] * amount for i in range(3))


def rgb_hex(colour):
    r, g, b = clamp_rgb(colour)
    return "#%02x%02x%02x" % (r, g, b)


def parse_hex(text):
    if not isinstance(text, str):
        return None
    value = text.strip().lstrip("#")
    if len(value) == 3:
        value = "".join(ch * 2 for ch in value)
    if len(value) != 6:
        return None
    try:
        return (int(value[0:2], 16), int(value[2:4], 16), int(value[4:6], 16))
    except ValueError:
        return None


def _finite_float(value):
    try:
        number = float(value)
    except (TypeError, ValueError, OverflowError):
        return None
    return number if math.isfinite(number) else None


def parse_rgb(value, fallback=None):
    """Accept an (r, g, b) tuple/list, '#rrggbb' or 'r,g,b'."""
    if isinstance(value, (tuple, list)) and len(value) >= 3:
        vals = [_finite_float(v) for v in value[:3]]
        if any(v is None for v in vals):
            return fallback
        return clamp_rgb(vals)
    if isinstance(value, str):
        text = value.strip()
        if text.startswith("#"):
            parsed = parse_hex(text)
            return parsed if parsed is not None else fallback
        parts = [p.strip() for p in text.split(",")]
        if len(parts) >= 3:
            vals = [_finite_float(x) for x in parts[:3]]
            if any(v is None for v in vals):
                return fallback
            return clamp_rgb(vals)
    return fallback


def relative_luminance(colour):
    def channel(value):
        value = max(0.0, min(1.0, value / 255.0))
        if value <= 0.04045:
            return value / 12.92
        return ((value + 0.055) / 1.055) ** 2.4

    r, g, b = clamp_rgb(colour)
    return 0.2126 * channel(r) + 0.7152 * channel(g) + 0.0722 * channel(b)


def contrast_ratio(a, b):
    la, lb = relative_luminance(a), relative_luminance(b)
    return (max(la, lb) + 0.05) / (min(la, lb) + 0.05)


def tint_light(colour, amount):
    return mix((255, 255, 255), colour, amount)


def prefers_light_ink(background):
    """True when light text has the higher achievable contrast on `background`."""
    return contrast_ratio((255, 255, 255), background) >= contrast_ratio((0, 0, 0), background)


def best_extreme(background):
    return (255, 255, 255) if prefers_light_ink(background) else (0, 0, 0)


def push_to_contrast(colour, background, target):
    """Mix `colour` toward the better extreme until `target` contrast is met.

    If the target is unreachable (only possible near mid-grey, whose maximum
    contrast is ~4.58:1) the highest-contrast extreme is returned instead.
    """
    colour = clamp_rgb(colour)
    if contrast_ratio(colour, background) >= target:
        return colour
    extreme = best_extreme(background)
    if contrast_ratio(extreme, background) < target:
        return extreme
    lo, hi = 0.0, 1.0
    for _ in range(24):
        mid = (lo + hi) / 2.0
        if contrast_ratio(mix(colour, extreme, mid), background) >= target:
            hi = mid
        else:
            lo = mid
    return mix(colour, extreme, hi)


def max_background_contrast(background):
    """Best contrast any colour can reach on this background (white or black)."""
    return max(contrast_ratio((255, 255, 255), background), contrast_ratio((0, 0, 0), background))


def ansi_target_for(background, glass="off"):
    """Contrast target for ANSI colours on `background`.

    On dark/light endpoints the full 4.6:1 (or 6:1 for glass) target is met.
    On mid-tone backgrounds the best possible contrast drops toward ~4.6:1 and
    hitting 4.6 would wash every hue to near-white/near-black.  There we scale
    the target down to a 2.2:1 floor so ANSI colours stay visibly saturated
    and distinguishable instead of turning into pale pastels.
    """
    if glass == "on":
        return GLASS_ANSI_TARGET
    maximum = max_background_contrast(background)
    return min(ANSI_TARGET, max(MIN_ANSI_TARGET, maximum * ANSI_MID_FACTOR))


def _mix_to_contrast(colour, extreme, background, target):
    if contrast_ratio(extreme, background) < target:
        return None
    if contrast_ratio(colour, background) >= target:
        return colour
    lo, hi = 0.0, 1.0
    for _ in range(24):
        mid = (lo + hi) / 2.0
        if contrast_ratio(mix(colour, extreme, mid), background) >= target:
            hi = mid
        else:
            lo = mid
    return mix(colour, extreme, hi)


def push_ansi(colour, background, target):
    """Raise `colour` to `target` contrast using whichever extreme preserves more hue.

    Unlike push_to_contrast() this compares mixing toward white *and* black and
    picks the smaller shift, so saturated colours keep hue variety instead of
    all collapsing to the same near-white/near-black.  The reduced mid-tone
    target keeps colours from washing out on surfaces such as evening L50.
    """
    colour = clamp_rgb(colour)
    if contrast_ratio(colour, background) >= target:
        return colour
    candidates = []
    for extreme in ((255, 255, 255), (0, 0, 0)):
        mixed = _mix_to_contrast(colour, extreme, background, target)
        if mixed is not None:
            shift = sum(abs(mixed[i] - colour[i]) for i in range(3))
            candidates.append((shift, mixed))
    if candidates:
        return min(candidates, key=lambda item: item[0])[1]
    return best_extreme(background)


# ---- palette -----------------------------------------------------------------------------------


def resolve_lightness(lightness=None, light=False):
    if lightness is None:
        return 100 if light else 0
    value = _finite_float(lightness)
    if value is None:
        return 100 if light else 0
    try:
        return max(0, min(100, int(round(value))))
    except (TypeError, ValueError, OverflowError):
        return 100 if light else 0


def opaque_background(active, level=0):
    """Opaque terminal surface: the original Klass linear blend.

    mix(mix((10,11,12), active, 0.18), tint_light(active, 0.47), level/100)
    so glass=off matches the KDE/opaque theme's main background at every
    lightness (evening L50 -> #816e48).  Mid-tone contrast is handled by the
    foreground/ANSI/selection layer instead of changing this surface.
    """
    dark = mix(DARK_BASE, active, 0.18)
    light = tint_light(active, 0.47)
    return mix(dark, light, resolve_lightness(level) / 100.0)


def glass_background(active, inactive=None, level=0):
    """Near-black, slightly theme-tinted background for transparent mode.

    With kitty's background_opacity the visible colour is
    opacity * background + (1 - opacity) * wallpaper, so keeping this very dark
    keeps foreground/ANSI contrast as high as possible at any opacity while
    still letting the wallpaper show through.  The tiny lightness shift avoids
    a hard-coded black without making the surface light.
    """
    inactive = active if inactive is None else inactive
    hue = mix(active, inactive, 0.35)
    base = mix((2, 3, 5), (20, 22, 26), resolve_lightness(level) / 100.0 * 0.25)
    return mix(base, hue, 0.04)


def build_palette(glass, active, inactive=None, lightness=0):
    """Build the full kitty palette for glass 'on'/'off' and lightness 0..100."""
    glass = "on" if str(glass).lower() in ("on", "true", "1", "yes") else "off"
    active = parse_rgb(active, (0, 0, 0))
    inactive = parse_rgb(inactive, active)
    level = resolve_lightness(lightness)

    if glass == "on":
        background = glass_background(active, inactive, level)
    else:
        background = opaque_background(active, level)

    dark_surface = prefers_light_ink(background)
    mode = "dark" if dark_surface else "light"

    if dark_surface:
        foreground_seed = mix((246, 247, 250), active, 0.025)
    else:
        foreground_seed = mix((22, 24, 28), active, 0.04)
    foreground = push_to_contrast(foreground_seed, background, BODY_TARGET)

    ansi_base = DARK_ANSI_BASE if dark_surface else LIGHT_ANSI_BASE
    ansi_target = ansi_target_for(background, glass)
    ansi = {}
    for key in ANSI_KEYS:
        ansi[key] = push_ansi(parse_hex(ansi_base[key]), background, ansi_target)

    # Selection: blend the theme accent into the surface, then make sure it is
    # visibly different from the background and the selection text is readable.
    accent = mix(active, inactive, 0.25)
    sel_amount = 0.62 if dark_surface else 0.72
    extreme = (255, 255, 255) if dark_surface else (0, 0, 0)
    sel_bg_seed = mix(background, accent, sel_amount)
    selection_background = sel_bg_seed
    step = 0.0
    while contrast_ratio(selection_background, background) < SELECTION_MIN_DELTA and step < 0.8:
        step += 0.04
        selection_background = mix(sel_bg_seed, extreme, step)
    if contrast_ratio(foreground, selection_background) >= 4.5:
        selection_foreground = foreground
    else:
        selection_foreground = push_to_contrast(foreground, selection_background, 4.5)

    colour = {
        "glass": glass,
        "mode": mode,
        "lightness": level,
        "background": rgb_hex(background),
        "foreground": rgb_hex(foreground),
        "cursor": rgb_hex(foreground),
        "cursor_text_color": rgb_hex(background),
        "selection_background": rgb_hex(selection_background),
        "selection_foreground": rgb_hex(selection_foreground),
    }
    for key in ANSI_KEYS:
        colour[key] = rgb_hex(ansi[key])
    return colour


def palette_block_lines(palette):
    """Lines inside the managed block.  Glass mode intentionally has no opacity."""
    lines = []
    if palette["glass"] == "off":
        lines.append("background_opacity 1.0")
    keys = [
        "background", "foreground", "cursor", "cursor_text_color",
        "selection_background", "selection_foreground",
    ] + list(ANSI_KEYS)
    for key in keys:
        lines.append("%s %s" % (key, palette[key]))
    return lines


def palette_contrasts(palette):
    bg = parse_hex(palette["background"])
    sel_bg = parse_hex(palette["selection_background"])
    sel_fg = parse_hex(palette["selection_foreground"])
    cursor = parse_hex(palette["cursor"])
    cursor_text = parse_hex(palette["cursor_text_color"])
    result = {
        "foreground": contrast_ratio(parse_hex(palette["foreground"]), bg),
        "cursor": contrast_ratio(cursor, bg),
        "cursor_text": contrast_ratio(cursor_text, cursor),
        "selection_fg": contrast_ratio(sel_fg, sel_bg),
        "selection_bg_vs_bg": contrast_ratio(sel_bg, bg),
    }
    for key in ANSI_KEYS:
        result[key] = contrast_ratio(parse_hex(palette[key]), bg)
    return result


# ---- s2udio theme colours ----------------------------------------------------------------------


def _s2udio_scale_colour(colour, factor):
    """Match s2udio's Rust f64 multiply + truncation to u8."""
    return clamp_rgb(int(value * factor) for value in clamp_rgb(colour))


def _s2udio_balance_selection(background):
    """Keep selection readable with both white current ink and black accent ink.

    Current rows in queue tables use current_item_style.fg (white), while
    selected chapter rows overlay highlighted_item_style.fg (black).  Balance
    the selection background around luminance ~0.179 so both exceed 4.5:1
    while staying close to the source selection hue.
    """
    bg = clamp_rgb(background)

    def score(colour):
        return min(contrast_ratio((255, 255, 255), colour),
                   contrast_ratio((0, 0, 0), colour))

    if score(bg) >= 4.5:
        return bg
    extreme = (0, 0, 0) if relative_luminance(bg) > 0.179 else (255, 255, 255)
    target_luminance = 0.179
    low, high = 0.0, 1.0
    for _ in range(30):
        mid = (low + high) / 2.0
        lum = relative_luminance(mix(bg, extreme, mid))
        if extreme == (0, 0, 0):
            if lum > target_luminance:
                low = mid
            else:
                high = mid
        else:
            if lum < target_luminance:
                low = mid
            else:
                high = mid
    for amount in (low, high):
        candidate = mix(bg, extreme, amount)
        if score(candidate) >= 4.5:
            return candidate
    return mix(bg, extreme, (low + high) / 2.0)


def _s2udio_hover_background(accent, selection_background):
    """Brightened hover fill: lighter than old 0.58x accent, darker than selection."""
    old_hover = _s2udio_scale_colour(accent, S2UDIO_HOVER_SCALE)
    selected = clamp_rgb(selection_background)
    hover = mix(old_hover, selected, 0.35)
    selected_lum = relative_luminance(selected)
    if relative_luminance(hover) >= selected_lum * 0.85:
        hover = mix(selected, (0, 0, 0), 0.45)
    for _ in range(64):
        if contrast_ratio((255, 255, 255), hover) >= 4.5:
            break
        hover = mix(hover, (0, 0, 0), 0.08)
    return hover


def s2udio_derived_selection_colours(accent, highlight_background=None):
    """Rendered selection backgrounds for s2udio's row states.

    `text_color` is disabled in the generated theme so derive_theme_accents()
    copies current_item_style (hover fill/ink) to hovered_item_style and skips
    its automatic scaling.  appearance entry 3 then sets the current selection
    background and marked is derived as 1.3x current.
    """
    if highlight_background is None:
        current = _s2udio_balance_selection(_s2udio_scale_colour(accent, 0.5))
    else:
        current = _s2udio_balance_selection(highlight_background)
    return {
        "current": current,
        "hovered": _s2udio_hover_background(accent, current),
        "marked": _s2udio_scale_colour(current, S2UDIO_MARKED_SCALE),
    }


def _choose_s2udio_accent(seed, background):
    """Choose a readable, mode-hued accent for borders/progress/cava."""
    seed = clamp_rgb(seed)
    maxc = max_background_contrast(background)
    text_target = min(S2UDIO_ACCENT_TARGET, maxc)
    best_overall = None
    best_feasible = None
    seen = set()
    for extreme in ((255, 255, 255), (0, 0, 0)):
        for step in range(101):
            colour = mix(seed, extreme, step / 100.0)
            if colour in seen:
                continue
            seen.add(colour)
            text_contrast = contrast_ratio(colour, background)
            distance = sum((colour[i] - seed[i]) ** 2 for i in range(3))
            score = (min(text_contrast, text_target), -distance)
            if best_overall is None or score > best_overall[0]:
                best_overall = (score, colour, text_contrast)
            if text_contrast + 1e-9 >= text_target:
                key = (distance, -text_contrast)
                if best_feasible is None or key < best_feasible[0]:
                    best_feasible = (key, colour, text_contrast)
    chosen = best_feasible if best_feasible else best_overall
    return chosen[1], chosen[2]


def build_s2udio_colours(palette, active=None, inactive=None,
                         highlight_background=None):
    """Derive a readable, accent-carrying s2udio palette from the kitty palette.

    The generated theme sets `text_color: None` so s2udio's
    derive_theme_accents() does not overwrite the explicit borders, tab-bar,
    progress/cava or hovered fill.  Hovered_item_style is copied from
    current_item_style before state.ron appearance entry 3 overrides the
    current selection background; that gives independent hover (dark fill,
    white ink) and selected (balanced Dolphin-blue fill, dark chapter ink).
    """
    del inactive  # kept for API compatibility; the mode's active colour is the accent
    bg = parse_hex(palette["background"])
    fg = parse_hex(palette["foreground"])
    kitty_sel_bg = parse_hex(palette["selection_background"])
    kitty_sel_fg = parse_hex(palette["selection_foreground"])
    maxc = max_background_contrast(bg)
    text_target = min(S2UDIO_TEXT_TARGET, maxc)
    semantic_target = min(S2UDIO_ROW_TARGET, maxc)

    if active is None:
        accent_seed = parse_hex(palette.get("color4")) or parse_hex(palette.get("color3")) or fg
    else:
        accent_seed = parse_rgb(active, fg)
    accent, _ = _choose_s2udio_accent(accent_seed, bg)
    desired = clamp_rgb(highlight_background) if highlight_background is not None else (
        kitty_sel_bg if kitty_sel_bg is not None else _s2udio_scale_colour(accent, 0.5))
    selection_bg = _s2udio_balance_selection(desired)
    hover_bg = _s2udio_hover_background(accent, selection_bg)
    current_fg = (255, 255, 255)
    highlighted_fg = (0, 0, 0)
    tab_fg = push_to_contrast((188, 236, 255), hover_bg, S2UDIO_ROW_TARGET)
    # Deepen the normal accent text slightly toward the terminal ink so all
    # default/description/list text reads clearer without losing the hue.
    body_text = push_to_contrast(mix(accent, fg, 0.35), bg, text_target)
    muted = push_to_contrast(mix(fg, accent, 0.16), bg, text_target)
    error_seed = parse_hex(palette.get("color1")) or (220, 80, 80)
    success_seed = parse_hex(palette.get("color2")) or (80, 200, 100)
    magenta_seed = parse_hex(palette.get("color5")) or (200, 120, 240)
    error = push_to_contrast(error_seed, bg, semantic_target)
    success = push_to_contrast(success_seed, bg, semantic_target)
    magenta = push_to_contrast(magenta_seed, bg, semantic_target)
    on_accent = (0, 0, 0) if contrast_ratio((0, 0, 0), accent) >= contrast_ratio((255, 255, 255), accent) else (255, 255, 255)
    if kitty_sel_bg is None:
        kitty_sel_bg = selection_bg
    if kitty_sel_fg is None:
        kitty_sel_fg = current_fg
    marked_bg = _s2udio_scale_colour(selection_bg, S2UDIO_MARKED_SCALE)
    current_contrast = contrast_ratio(current_fg, selection_bg)
    highlighted_contrast = contrast_ratio(highlighted_fg, selection_bg)
    hover_contrast = contrast_ratio(current_fg, hover_bg)
    return {
        "background": rgb_hex(bg),
        "text": rgb_hex(fg),
        "body_text": rgb_hex(body_text),
        "muted": rgb_hex(muted),
        "accent": rgb_hex(accent),
        "border": rgb_hex(accent),
        "selection_background": rgb_hex(selection_bg),
        "selection_foreground": rgb_hex(current_fg),
        "current_foreground": rgb_hex(current_fg),
        "highlighted_foreground": rgb_hex(highlighted_fg),
        "hover_background": rgb_hex(hover_bg),
        "hover_foreground": rgb_hex(current_fg),
        "tab_active_background": rgb_hex(hover_bg),
        "tab_active_foreground": rgb_hex(tab_fg),
        "badge_background": rgb_hex(kitty_sel_bg),
        "badge_foreground": rgb_hex(kitty_sel_fg),
        "derived_current_background": rgb_hex(selection_bg),
        "derived_hovered_background": rgb_hex(hover_bg),
        "derived_marked_background": rgb_hex(marked_bg),
        "error": rgb_hex(error),
        "success": rgb_hex(success),
        "magenta": rgb_hex(magenta),
        "on_accent": rgb_hex(on_accent),
        "contrasts": {
            "text": contrast_ratio(fg, bg),
            "body": contrast_ratio(body_text, bg),
            "muted": contrast_ratio(muted, bg),
            "accent": contrast_ratio(accent, bg),
            "border": contrast_ratio(accent, bg),
            "selection_fg": current_contrast,
            "current_fg": current_contrast,
            "highlighted_fg": highlighted_contrast,
            "hovered_fg": hover_contrast,
            "tab_fg": contrast_ratio(tab_fg, hover_bg),
            "selection_bg_vs_bg": contrast_ratio(selection_bg, bg),
            "badge_fg": contrast_ratio(kitty_sel_fg, kitty_sel_bg),
            "error": contrast_ratio(error, bg),
            "success": contrast_ratio(success, bg),
            "magenta": contrast_ratio(magenta, bg),
        },
        "hover_luminance": relative_luminance(hover_bg),
        "selection_luminance": relative_luminance(selection_bg),
        "old_hover_luminance": relative_luminance(_s2udio_scale_colour(accent, S2UDIO_HOVER_SCALE)),
    }


def _s2udio_theme_template(cfg_dir):
    """Full default s2udio theme RON used as the base for themes/klass.ron."""
    text = read_text(Path(cfg_dir) / "themes" / "default.ron")
    if text and "text_color" in text:
        return text
    candidates = []
    found = shutil.which("s2udio")
    if found:
        candidates.append(found)
    candidates.append(str(Path.home() / ".local" / "bin" / "s2udio"))
    for binary in dict.fromkeys(candidates):
        if not binary or not Path(binary).exists():
            continue
        try:
            result = subprocess.run(
                [binary, "theme"], capture_output=True, text=True, timeout=3, check=False
            )
        except Exception:
            continue
        output = result.stdout or ""
        if result.returncode == 0 and "text_color" in output:
            return output
    return None


def render_s2udio_theme(template, colours):
    """Rewrite the default s2udio theme's low-contrast literals with Klass colours.

    The generated theme sets `text_color: None` to disable s2udio's automatic
    derive_theme_accents() scaling so borders/cava/progress/tab-bar/hover fill
    keep explicit Klass colours.  state.ron appearance carries the darker body
    text, selection fill and dark selected-item ink; hover rows get their own
    independent darker fill with white/baby-blue ink.
    """
    c = colours
    text = template

    def subn(pattern, replacement, count=0):
        nonlocal text
        text, _ = re.subn(pattern, lambda _m: replacement, text, count=count)

    # Structural styles first (so the global literal replacements below do not
    # blur foreground/background roles such as tab_bar/input-mode badges).
    # preview_label_style / preview_metadata_group_style are absent from the
    # shipped default.ron; add them so previews do not fall back to raw ANSI
    # yellow (which ignores Klass's contrast shaping).
    missing_preview = []
    for key, colour in (("preview_label_style", c["body_text"]),
                        ("preview_metadata_group_style", c["muted"])):
        line = '%s: (fg: "%s", modifiers: "Bold")' % (key, colour)
        if re.search(r'(?m)^\s*' + key + r'\s*:', text):
            subn(key + r':\s*\([^)]*\)', line, count=1)
        else:
            missing_preview.append('    ' + line + ',')
    if missing_preview:
        preview_lines = "\n".join(missing_preview)

        def _add_preview(match):
            head = match.group(1)
            if not head.rstrip().endswith(","):
                head = head.rstrip() + ","
            return head + "\n" + preview_lines
        text = re.sub(r'(?m)^([ \t]*text_color\s*:\s*"[^"]*"\s*,?)[ \t]*$',
                      _add_preview, text, count=1)
    # Disable s2udio's automatic accent derivation; all roles are explicit.
    subn(r'text_color:\s*"#[0-9a-fA-F]{6}"', 'text_color: None', count=1)
    subn(r'borders_style:\s*\(fg:\s*"[^"]*"\)', 'borders_style: (fg: "%s")' % c["accent"], count=1)
    subn(r'highlight_border_style:\s*\(fg:\s*"[^"]*"\)',
         'highlight_border_style: (fg: "%s")' % c["accent"], count=1)
    subn(r'highlighted_item_style:\s*\(fg:\s*"[^"]*",\s*modifiers:\s*"Bold"\)',
         'highlighted_item_style: (fg: "%s", modifiers: "Bold")' % c["highlighted_foreground"], count=1)
    # theme current_item_style.bg becomes hovered_item_style.bg when derive
    # sees text_color None; appearance entry 3 overrides the selected row bg.
    subn(r'current_item_style:\s*\([^)]*\)',
         'current_item_style: (fg: "%s", bg: "%s", modifiers: "Bold")' % (
             c["current_foreground"], c["hover_background"]), count=1)
    subn(r'active_style:\s*\(fg:\s*"[^"]*",\s*bg:\s*"[^"]*",\s*modifiers:\s*"Bold"\)',
         'active_style: (fg: "%s", bg: "%s", modifiers: "Bold")' % (
             c["tab_active_foreground"], c["tab_active_background"]), count=1)
    subn(r'\(match: "Normal", replace: \(kind: Text\(" NORMAL "\), style: \(fg: "black", bg: "#8f8f8f"\)\)\)',
         '(match: "Normal", replace: (kind: Text(" NORMAL "), style: (fg: "%s", bg: "%s")))' % (
             c["badge_foreground"], c["badge_background"]), count=1)
    subn(r'\(match: "Insert", replace: \(kind: Text\(" INSERT "\), style: \(fg: "black", bg: "green"\)\)\)',
         '(match: "Insert", replace: (kind: Text(" INSERT "), style: (fg: "%s", bg: "%s")))' % (
             c["on_accent"], c["accent"]), count=1)
    # Volume percent/status text uses the darker body ink; the slider keeps
    # the accent below.
    subn(r'\(kind: Property\(Status\(Volume\)\), style: \(fg: "#a8a8a8"\)\)',
         '(kind: Property(Status(Volume)), style: (fg: "%s"))' % c["body_text"], count=1)
    subn(r'\(kind: Text\("%"\), style: \(fg: "#a8a8a8"\)\)',
         '(kind: Text("%%"), style: (fg: "%s"))' % c["body_text"], count=1)
    # Progress bar track is normally derived from text_color; give it an
    # explicit readable track now that derivation is disabled.
    text = re.sub(
        r'(progress_bar:\s*\(\n)([ \t]*)elapsed_style',
        lambda m: m.group(1) + m.group(2) + 'track_style: (fg: "%s"),\n' % c["muted"]
        + m.group(2) + 'elapsed_style',
        text, count=1)
    # Default scrollbar track/ends resolve to ANSI white(); give them explicit
    # readable muted/accent colours instead.
    subn(r'track_style:\s*\(\)', 'track_style: (fg: "%s")' % c["muted"], count=1)
    subn(r'ends_style:\s*\(\)', 'ends_style: (fg: "%s")' % c["accent"], count=1)

    # Remaining color literals (song table, components, preview, progress,
    # cava, log levels).
    subn(r'"#8f8f8f"', '"%s"' % c["muted"])
    subn(r'"#4b4b4b"', '"%s"' % c["border"])
    subn(r'"#a8a8a8"', '"%s"' % c["accent"])
    subn(r'"#575757"', '"%s"' % c["accent"])
    subn(r'"yellow"', '"%s"' % c["body_text"])
    subn(r'"white"', '"%s"' % c["text"])
    subn(r'"red"', '"%s"' % c["error"])
    subn(r'"green"', '"%s"' % c["success"])
    subn(r'"light_green"', '"%s"' % c["success"])
    subn(r'"magenta"', '"%s"' % c["magenta"])
    subn(r'bg:\s*"black"', 'bg: "%s"' % c["background"])
    if not text.endswith("\n"):
        text += "\n"
    return text


# ---- atomic managed-block file writing ---------------------------------------------------------


def read_text(path):
    try:
        return Path(path).read_text(encoding="utf-8", errors="surrogateescape")
    except (OSError, UnicodeError):
        return None


def atomic_write(path, text, mode=None):
    """Atomically replace `path` (following symlinks), preserving its mode/owner."""
    target = Path(path).resolve(strict=False)
    target.parent.mkdir(parents=True, exist_ok=True)
    try:
        old_stat = target.stat()
    except OSError:
        old_stat = None
    if mode is None:
        mode = stat.S_IMODE(old_stat.st_mode) if old_stat is not None else 0o644
    fd, tmp_name = tempfile.mkstemp(prefix="." + target.name + ".klass-", suffix=".tmp", dir=str(target.parent))
    tmp = Path(tmp_name)
    fd_owned = True
    try:
        os.fchmod(fd, mode)
        if old_stat is not None:
            try:
                os.fchown(fd, old_stat.st_uid, old_stat.st_gid)
            except OSError:
                pass
        with os.fdopen(fd, "w", encoding="utf-8", errors="surrogateescape") as handle:
            fd_owned = False
            handle.write(text)
            handle.flush()
            os.fsync(handle.fileno())
        os.replace(tmp, target)
        tmp = None
    finally:
        if fd_owned:
            try:
                os.close(fd)
            except OSError:
                pass
        if tmp is not None:
            try:
                tmp.unlink()
            except OSError:
                pass


def strip_managed_blocks(text):
    return BLOCK_PATTERN.sub("", text)


def render_with_block(text, block_lines):
    stripped = strip_managed_blocks(text)
    if block_lines is None:
        # Undo the separating blank line created when a block was appended.
        if stripped != text and stripped.endswith("\n\n"):
            stripped = stripped[:-1]
        return stripped
    if stripped and not stripped.endswith("\n"):
        stripped += "\n"
    return stripped + BEGIN + "\n" + "\n".join(block_lines) + "\n" + END + "\n"


def apply_managed_block(path, block_lines, dry_run=False):
    """Insert/replace/remove the block.  Returns True when the file changed."""
    path = Path(path)
    text = read_text(path)
    if text is None:
        return False
    new_text = render_with_block(text, block_lines)
    if new_text == text:
        return False
    if not dry_run:
        atomic_write(path, new_text)
    return True


# ---- kitty integration -------------------------------------------------------------------------


def kitty_config_dir(config_dir=None):
    if config_dir is not None:
        return Path(os.path.expanduser(str(config_dir)))
    base = os.environ.get("XDG_CONFIG_HOME") or str(Path.home() / ".config")
    return Path(base) / "kitty"


def apply_kitty_integration(glass, active, inactive=None, lightness=0, config_dir=None, dry_run=False):
    """Apply the high-contrast palette block to kitty.conf and quick-access-terminal.conf.

    Returns {path_string: changed_bool} for files that exist.  Does not create
    missing config files, and does not touch any other application.
    """
    glass = "on" if str(glass).lower() in ("on", "true", "1", "yes") else "off"
    if glass not in ("on", "off"):
        raise ValueError("glass must be on or off")
    palette = build_palette(glass, active, inactive, lightness)
    block = palette_block_lines(palette)
    base = kitty_config_dir(config_dir)
    changed = {}
    for path in (base / "kitty.conf", base / "quick-access-terminal.conf"):
        if not path.exists():
            continue
        changed[str(path)] = apply_managed_block(path, block, dry_run=dry_run)
    return changed


def restore_kitty(config_dir=None, dry_run=False):
    """Remove the managed block from both kitty configs (preserves everything else)."""
    base = kitty_config_dir(config_dir)
    changed = {}
    for path in (base / "kitty.conf", base / "quick-access-terminal.conf"):
        if not path.exists():
            continue
        changed[str(path)] = apply_managed_block(path, None, dry_run=dry_run)
    return changed


# ---- s2udio helper -----------------------------------------------------------------------------


def s2udio_config_dir(path=None):
    if path is not None:
        return Path(os.path.expanduser(str(path)))
    base = os.environ.get("XDG_CONFIG_HOME") or str(Path.home() / ".config")
    return Path(base) / "s2udio"


def s2udio_state_backup_path():
    base = os.environ.get("XDG_STATE_HOME") or str(Path.home() / ".local/state")
    return Path(base) / "klass" / "theme-kitty-s2udio.json"


def _expand_home(text, base_home=None):
    if not isinstance(text, str):
        return None
    text = text.strip()
    if text.startswith("~/"):
        return str(Path(base_home or Path.home()) / text[2:])
    return text


def _ron_string_field(block, key, default=None):
    match = re.search(r'(?m)^\s*' + re.escape(key) + r'\s*:\s*"([^"]*)"', block)
    return match.group(1) if match else default


def _extract_auto_theme_block(config_text):
    match = re.search(r"(?m)^\s*auto_theme\s*:\s*\(", config_text)
    if not match:
        return None
    start = match.start()
    open_index = config_text.find("(", match.start())
    depth = 0
    in_string = False
    escaped = False
    for index in range(open_index, len(config_text)):
        ch = config_text[index]
        if in_string:
            if escaped:
                escaped = False
            elif ch == "\\":
                escaped = True
            elif ch == '"':
                in_string = False
            continue
        if ch == '"':
            in_string = True
        elif ch == "(":
            depth += 1
        elif ch == ")":
            depth -= 1
            if depth == 0:
                return config_text[start:index + 1]
    return None


def parse_kdeglobals_accent(path):
    """Read [General] AccentColor (decimal 'r,g,b' or '#rrggbb')."""
    text = read_text(Path(path))
    if not text:
        return None
    section = None
    for line in text.splitlines():
        stripped = line.strip()
        if stripped.startswith("[") and stripped.endswith("]"):
            section = stripped[1:-1]
            continue
        if section != "General" or "=" not in stripped or stripped.startswith("#"):
            continue
        key, value = stripped.split("=", 1)
        if key.strip() == "AccentColor":
            value = value.strip()
            if "," in value:
                return parse_rgb(value)
            parsed = parse_hex(value)
            if parsed is not None:
                return parsed
            try:
                # KDE also accepts a single 0xAARRGGBB-ish integer in some tools.
                number = int(value, 0)
                return ((number >> 16) & 0xFF, (number >> 8) & 0xFF, number & 0xFF)
            except ValueError:
                return None
    return None


def default_kdeglobals_path():
    base = os.environ.get("XDG_CONFIG_HOME") or str(Path.home() / ".config")
    return Path(base) / "kdeglobals"


def parse_kdeglobals_selection(path):
    """Read KDE/Dolphin [Colors:Selection] BackgroundNormal/ForegroundNormal."""
    text = read_text(Path(path))
    if not text:
        return None, None
    section = None
    background = None
    foreground = None
    for line in text.splitlines():
        stripped = line.strip()
        if stripped.startswith("[") and stripped.endswith("]"):
            section = stripped[1:-1]
            continue
        if section != "Colors:Selection" or "=" not in stripped or stripped.startswith("#"):
            continue
        key, value = stripped.split("=", 1)
        key = key.strip()
        if key == "BackgroundNormal":
            background = parse_rgb(value.strip())
        elif key == "ForegroundNormal":
            foreground = parse_rgb(value.strip())
    return background, foreground


def resolve_s2udio_highlight(palette, glass="off", kdeglobals_path=None):
    """Choose the current-row selection background for s2udio.

    Opaque themes follow Dolphin/KDE's actual Colors:Selection background;
    otherwise (and in glass mode, where KDE selection colors can be
    translucent) use the kitty selection background from the generated
    palette.  The result is balanced so both white current ink and black
    highlighted-item ink meet AA contrast on the selection fill.
    """
    kitty_bg = parse_hex(palette.get("selection_background"))
    if kitty_bg is None:
        fallback = parse_hex(palette.get("background")) or (0, 0, 0)
        kitty_bg = _s2udio_balance_selection(fallback)
    chosen = kitty_bg
    glass_on = str(glass).lower() in ("on", "true", "1", "yes")
    if not glass_on:
        path = Path(kdeglobals_path) if kdeglobals_path else default_kdeglobals_path()
        kde_bg, _kde_fg = parse_kdeglobals_selection(path)
        if kde_bg is not None:
            chosen = kde_bg
    return _s2udio_balance_selection(chosen)


def parse_sttm_accent(schedule_path, script_path):
    """Best-effort read of the active/inactive colours s2udio's sttm source sees."""
    schedule_text = read_text(Path(schedule_path))
    script_text = read_text(Path(script_path))
    if not schedule_text or not script_text:
        return None
    mode_match = re.search(r"(?m)^(?:\s*(?:export\s+)?)?_MODE\s*=\s*['\"]?([A-Za-z0-9_]+)", schedule_text)
    if not mode_match:
        mode_match = re.search(r"(?m)^\s*_MODE\s*=\s*([A-Za-z0-9_]+)", schedule_text)
    if not mode_match:
        return None
    mode = mode_match.group(1).upper()
    active_match = re.search(
        r'(?m)^\s*' + re.escape(mode) + r'_OUTLINE_COLOR_ACTIVE\s*=\s*["\']?([0-9,\s]+)["\']?',
        script_text,
    )
    inactive_match = re.search(
        r'(?m)^\s*' + re.escape(mode) + r'_OUTLINE_COLOR_INACTIVE\s*=\s*["\']?([0-9,\s]+)["\']?',
        script_text,
    )
    active = parse_rgb(active_match.group(1)) if active_match else None
    inactive = parse_rgb(inactive_match.group(1)) if inactive_match else active
    return {"mode": mode, "active": active, "inactive": inactive}


def desaturate_colour(colour, amount):
    """Approximate s2udio's accent muting (mix toward Rec.601 luma)."""
    if colour is None:
        return None
    value = _finite_float(amount or 0.0)
    if value is None:
        value = 0.0
    amount = max(0.0, min(1.0, value))
    luma = 0.299 * colour[0] + 0.587 * colour[1] + 0.114 * colour[2]
    return mix(colour, (luma, luma, luma), amount)


def _first_existing(paths):
    for path in paths:
        if Path(path).exists():
            return str(path)
    return None


def read_s2udio_info(s2udio_dir=None, kdeglobals_path=None, home=None):
    cfg_dir = s2udio_config_dir(s2udio_dir)
    home = Path(home) if home else Path.home()
    config_text = read_text(cfg_dir / "config.ron") or ""
    state_text = read_text(cfg_dir / "state.ron") or ""

    block = _extract_auto_theme_block(config_text) or ""
    source_match = re.search(r"(?m)^\s*source\s*:\s*([A-Za-z0-9_]+)", block)
    desat_match = re.search(r"(?m)^\s*desaturate\s*:\s*([0-9.]+)", block)
    config_source = source_match.group(1).lower() if source_match else "auto"
    desaturate = 0.4
    if desat_match:
        parsed_desat = _finite_float(desat_match.group(1))
        if parsed_desat is not None:
            desaturate = parsed_desat
    state_home = Path(os.environ.get("XDG_STATE_HOME") or (home / ".local" / "state"))
    default_schedule = _first_existing([
        state_home / "klass" / "schedule",
        home / ".klass-schedule",
    ]) or str(state_home / "klass" / "schedule")
    sttm_schedule = _expand_home(_ron_string_field(block, "sttm_schedule", default_schedule), home)
    sttm_script = _expand_home(_ron_string_field(block, "sttm_script", "~/.local/bin/klass"), home)
    matugen_json = _expand_home(_ron_string_field(block, "matugen_json", None), home)
    kdeglobals = _expand_home(_ron_string_field(block, "kdeglobals", "~/.config/kdeglobals"), home)
    if kdeglobals_path is not None:
        kdeglobals = str(kdeglobals_path)

    theme_match = re.search(r'(?m)^\s{1,8}theme\s*:\s*(?:Some\s*\(\s*)?"([^"]*)"', config_text)
    config_theme = theme_match.group(1) if theme_match else None
    theme_file = None
    if config_theme:
        candidate = Path(_expand_home(config_theme, home))
        if candidate.suffix == ".ron" or os.sep in config_theme:
            theme_file = candidate
        else:
            theme_file = cfg_dir / "themes" / (config_theme + ".ron")
        if not theme_file.exists():
            alt = cfg_dir / "themes" / config_theme
            if alt.exists():
                theme_file = alt

    def _theme_value(key):
        if theme_file is None:
            return None
        theme_text = read_text(theme_file) or ""
        match = re.search(r'(?m)^\s*' + re.escape(key) + r'\s*:\s*\(fg:\s*"([^"]+)"', theme_text)
        return parse_hex(match.group(1)) if match else None

    theme_text_color = None
    theme_accent = None
    theme_border = None
    if theme_file is not None and theme_file.exists():
        theme_text = read_text(theme_file) or ""
        match = re.search(r'(?m)^\s*text_color\s*:\s*"(#[0-9a-fA-F]{6})"', theme_text)
        if match:
            theme_text_color = parse_hex(match.group(1))
        theme_accent = _theme_value("highlight_border_style")
        theme_border = _theme_value("borders_style")
    # Fall back to the default theme file's static text colour when no custom
    # theme is selected (otherwise s2udio uses its built-in #8f8f8f).
    default_text_color = None
    default_theme = read_text(cfg_dir / "themes" / "default.ron") or ""
    match = re.search(r'(?m)^\s*text_color\s*:\s*"(#[0-9a-fA-F]{6})"', default_theme)
    if match:
        default_text_color = parse_hex(match.group(1))

    state_match = re.search(r'auto_theme_source\s*:\s*Some\("([^"]*)"\)', state_text)
    state_source = state_match.group(1).lower() if state_match else None
    state_appearance_override = False
    state_ui_text = None
    appearance_match = re.search(
        r'(?ms)^\s*appearance\s*:\s*Some\(\s*\[(.*?)\]\s*\)', state_text)
    if appearance_match:
        tokens = re.findall(r'None|Some\([^)]*\)', appearance_match.group(1))
        # Managed Klass appearance uses entries 0, 3, 4 and 6.
        state_appearance_override = any(
            token != "None" and index not in (0, 3, 4, 6)
            for index, token in enumerate(tokens)
        ) or len(tokens) > 7
        if len(tokens) > 6:
            match = re.search(r'"([^"]+)"', tokens[6])
            if match:
                state_ui_text = parse_hex(match.group(1))
    state_theme_flags_override = bool(re.search(r'(?m)^\s*theme_flags\s*:\s*Some\(', state_text))
    effective_source = state_source if state_source else config_source

    sttm = parse_sttm_accent(sttm_schedule, sttm_script) if sttm_schedule and sttm_script else None
    matugen_paths = [matugen_json] if matugen_json else [
        os.path.join(str(home), ".cache/matugen/colors.json"),
        os.path.join(str(home), ".config/matugen/colors.json"),
        os.path.join(str(home), ".cache/dms/dms-colors.json"),
        os.path.join(str(home), ".local/state/caelestia/scheme.json"),
    ]
    matugen_found = _first_existing([p for p in matugen_paths if p])
    kde_accent = parse_kdeglobals_accent(kdeglobals) if kdeglobals else None

    resolved = None
    resolved_from = None
    if effective_source == "auto":
        if sttm and sttm.get("active") is not None:
            resolved, resolved_from = sttm["active"], "sttm"
        elif matugen_found:
            resolved, resolved_from = None, "matugen"
        elif kde_accent is not None:
            resolved, resolved_from = kde_accent, "kde"
    elif effective_source == "sttm":
        if sttm and sttm.get("active") is not None:
            resolved, resolved_from = sttm["active"], "sttm"
    elif effective_source == "kde":
        if kde_accent is not None:
            resolved, resolved_from = kde_accent, "kde"
    elif effective_source == "matugen":
        if matugen_found:
            resolved, resolved_from = None, "matugen"
    elif effective_source == "off":
        resolved_from = "off"

    effective_accent = desaturate_colour(resolved, desaturate)
    if effective_source == "off":
        if theme_text_color is not None and theme_file is not None and theme_file.exists():
            effective_text = theme_text_color
            effective_text_source = "theme:%s" % (theme_file.stem if theme_file.suffix == ".ron" else theme_file.name)
        elif state_ui_text is not None:
            effective_text = state_ui_text
            effective_text_source = "state appearance UI text"
        else:
            effective_text = default_text_color
            effective_text_source = "default theme"
    else:
        effective_text = effective_accent
        effective_text_source = "auto:%s" % (resolved_from or "unresolved")
    return {
        "config_dir": str(cfg_dir),
        "config_source": config_source,
        "state_source": state_source,
        "state_appearance_override": state_appearance_override,
        "state_theme_flags_override": state_theme_flags_override,
        "effective_source": effective_source,
        "desaturate": desaturate,
        "config_theme": config_theme,
        "theme_file": str(theme_file) if theme_file else None,
        "theme_text_color": theme_text_color,
        "theme_accent": theme_accent,
        "theme_border": theme_border,
        "sttm": sttm,
        "sttm_schedule": sttm_schedule,
        "sttm_script": sttm_script,
        "matugen_found": matugen_found,
        "kdeglobals": kdeglobals,
        "kde_accent": kde_accent,
        "resolved_from": resolved_from,
        "raw_accent": resolved,
        "muted_accent": effective_accent,
        "effective_text": effective_text,
        "effective_text_source": effective_text_source,
    }


def _last_kitty_value(config_dir, key):
    """Last active assignment for `key` across kitty.conf then quick-access-terminal.conf."""
    base = kitty_config_dir(config_dir)
    value = None
    for name in ("kitty.conf", "quick-access-terminal.conf"):
        text = read_text(base / name)
        if not text:
            continue
        for line in text.splitlines():
            stripped = line.strip()
            if not stripped or stripped.startswith("#"):
                continue
            parts = stripped.split(None, 1)
            if len(parts) == 2 and parts[0] == key:
                value = parts[1].strip()
    return value


def read_kitty_palette(config_dir=None):
    """Read the effective managed kitty colours currently in the kitty config."""
    keys = [
        "background", "foreground", "cursor", "cursor_text_color",
        "selection_background", "selection_foreground",
    ] + list(ANSI_KEYS)
    values = {}
    for key in keys:
        value = _last_kitty_value(config_dir, key)
        if value:
            values[key] = value
    if "background" not in values:
        return None
    bg = parse_hex(values["background"])
    fg_text = values.get("foreground")
    fg = parse_hex(fg_text) if fg_text else None
    if fg is None:
        fg = (255, 255, 255) if prefers_light_ink(bg) else (0, 0, 0)
        values["foreground"] = rgb_hex(fg)
    if "selection_background" not in values:
        seed = parse_hex(values.get("color3") or "") or fg
        extreme = (255, 255, 255) if prefers_light_ink(bg) else (0, 0, 0)
        sel_bg = mix(bg, seed, 0.62)
        step = 0.0
        while contrast_ratio(sel_bg, bg) < SELECTION_MIN_DELTA and step < 0.8:
            step += 0.04
            sel_bg = mix(mix(bg, seed, 0.62), extreme, step)
        values["selection_background"] = rgb_hex(sel_bg)
    if "selection_foreground" not in values:
        sel_bg = parse_hex(values["selection_background"])
        if contrast_ratio(fg, sel_bg) >= 4.5:
            sel_fg = fg
        else:
            sel_fg = push_to_contrast(fg, sel_bg, 4.5)
        values["selection_foreground"] = rgb_hex(sel_fg)
    if "cursor" not in values:
        values["cursor"] = values["foreground"]
    if "cursor_text_color" not in values:
        values["cursor_text_color"] = values["background"]
    dark_surface = prefers_light_ink(bg)
    fallback = DARK_ANSI_BASE if dark_surface else LIGHT_ANSI_BASE
    ansi_target = ansi_target_for(bg, "off")
    for key in ANSI_KEYS:
        if key not in values or parse_hex(values.get(key)) is None:
            values[key] = rgb_hex(push_ansi(parse_hex(fallback[key]), bg, ansi_target))
    values["glass"] = "on" if _last_kitty_value(config_dir, "background_opacity") not in (None, "1", "1.0") else "off"
    values["mode"] = "dark" if dark_surface else "light"
    values["lightness"] = 0
    return values


def s2udio_check(config_dir=None, s2udio_dir=None, kdeglobals_path=None, active=None, inactive=None, lightness=0, glass=None):
    """Return a diagnostic dict comparing s2udio's effective text with kitty's bg."""
    info = read_s2udio_info(s2udio_dir, kdeglobals_path)
    bg = None
    palette = None
    if active is not None and glass is not None:
        palette = build_palette(glass, active, inactive, lightness)
        bg = parse_hex(palette["background"])
        bg_source = "computed palette"
    else:
        value = _last_kitty_value(config_dir, "background")
        bg = parse_hex(value) if value else None
        bg_source = "kitty config"
    info["kitty_background"] = rgb_hex(bg) if bg else None
    info["kitty_background_source"] = bg_source if bg else None
    info["contrast_text"] = None
    info["contrast_raw_accent"] = None
    text = info.get("effective_text")
    if bg is not None:
        if text is not None:
            info["contrast_text"] = contrast_ratio(text, bg)
        if info["raw_accent"] is not None:
            info["contrast_raw_accent"] = contrast_ratio(info["raw_accent"], bg)
    if palette is not None:
        info["recommended"] = build_s2udio_colours(palette, active, inactive)
    return info


def _replace_auto_theme_fields(config_text, source="Off", desaturate=None):
    match = re.search(r"(?m)^\s*auto_theme\s*:\s*\(", config_text)
    if not match:
        return config_text, False
    open_index = config_text.find("(", match.start())
    depth = 0
    close_index = None
    in_string = False
    escaped = False
    for index in range(open_index, len(config_text)):
        ch = config_text[index]
        if in_string:
            if escaped:
                escaped = False
            elif ch == "\\":
                escaped = True
            elif ch == '"':
                in_string = False
            continue
        if ch == '"':
            in_string = True
        elif ch == "(":
            depth += 1
        elif ch == ")":
            depth -= 1
            if depth == 0:
                close_index = index
                break
    if close_index is None:
        return config_text, False
    block = config_text[match.start():close_index + 1]
    new_block = re.sub(
        r"(?m)^(\s*source\s*:\s*)([A-Za-z0-9_]+)(\s*,)",
        lambda m: m.group(1) + source + m.group(3),
        block,
        count=1,
    )
    if desaturate is not None:
        desat_text = ("%g" % float(desaturate))
        if re.search(r"(?m)^\s*desaturate\s*:", new_block):
            new_block = re.sub(
                r"(?m)^(\s*desaturate\s*:\s*)([0-9.]+)(\s*,?)",
                lambda m: m.group(1) + desat_text + m.group(3),
                new_block,
                count=1,
            )
        else:
            new_block = re.sub(
                r"(?m)^(\s*source\s*:\s*[A-Za-z0-9_]+\s*,?\n)",
                lambda m: m.group(1) + "        desaturate: %s,\n" % desat_text,
                new_block,
                count=1,
            )
    if new_block == block:
        return config_text, False
    return config_text[:match.start()] + new_block + config_text[close_index + 1:], True


def _replace_config_theme(config_text, theme="klass"):
    pattern = re.compile(
        r'(?m)^(\s*theme\s*:\s*)(?:Some\s*\(\s*)?(?:"[^"]*"|[A-Za-z0-9_]+)(?:\s*\))?(\s*,?)'
    )
    match = pattern.search(config_text)
    insertion = '    theme: "%s",\n' % theme
    if match:
        replacement = match.group(1) + '"%s"' % theme + (match.group(2) or ",")
        new_text = config_text[:match.start()] + replacement + config_text[match.end():]
        return new_text, new_text != config_text
    auto_match = re.search(r"(?m)^(\s*)auto_theme\s*:\s*\(", config_text)
    if auto_match:
        new_text = config_text[:auto_match.start()] + insertion + config_text[auto_match.start():]
        return new_text, True
    closing = list(re.finditer(r"(?m)^\)\s*$", config_text))
    if closing:
        last = closing[-1]
        new_text = config_text[:last.start()] + insertion + config_text[last.start():]
        return new_text, True
    return config_text, False


def _replace_state_source(state_text, source="off"):
    if re.search(r'auto_theme_source\s*:\s*Some\("[^"]*"\)', state_text):
        new_text = re.sub(
            r'auto_theme_source\s*:\s*Some\("[^"]*"\)',
            'auto_theme_source: Some("%s")' % source,
            state_text,
            count=1,
        )
        return new_text, new_text != state_text
    if re.search(r"(?m)^\s*auto_theme_source\s*:\s*None\s*,?\s*$", state_text):
        new_text = re.sub(
            r"(?m)^(\s*)auto_theme_source\s*:\s*None(\s*,?\s*)$",
            lambda m: m.group(1) + 'auto_theme_source: Some("%s")' % source + (m.group(2) or ","),
            state_text,
            count=1,
        )
        return new_text, new_text != state_text
    matches = list(re.finditer(r"(?m)^([ \t]*\))[ \t]*$", state_text))
    if matches:
        last = matches[-1]
        insertion = '    auto_theme_source: Some("%s"),\n' % source
        before = state_text[:last.start()]
        if before and not before.rstrip().endswith(",") and not before.rstrip().endswith("("):
            before = before.rstrip() + ",\n"
        new_text = before + insertion + state_text[last.start():]
        return new_text, new_text != state_text
    return state_text, False


def _replace_ron_field_value(text, key, replacement="None"):
    """Replace a top-level RON field's value while preserving surrounding text."""
    match = re.search(r"(?m)^([ \t]*)" + re.escape(key) + r"([ \t]*:[ \t]*)", text)
    if not match:
        return text, False
    value_start = match.end()
    index = value_start
    depth = 0
    in_string = False
    escaped = False
    length = len(text)
    while index < length:
        ch = text[index]
        if in_string:
            if escaped:
                escaped = False
            elif ch == "\\":
                escaped = True
            elif ch == '"':
                in_string = False
            index += 1
            continue
        if ch == '"':
            in_string = True
            index += 1
            continue
        if ch == "/" and index + 1 < length and text[index + 1] == "/":
            newline = text.find("\n", index)
            index = length if newline == -1 else newline
            continue
        if ch in "([{":
            depth += 1
        elif ch in ")]}":
            if depth == 0:
                break
            depth -= 1
        elif depth == 0 and ch in ",\r\n":
            break
        index += 1
    value_end = index
    raw = text[value_start:value_end]
    stripped = raw.strip()
    if stripped == replacement:
        return text, False
    if stripped:
        leading = raw[:len(raw) - len(raw.lstrip())]
        trailing = raw[len(raw.rstrip()):]
    else:
        leading, trailing = raw, ""
    new_text = text[:value_start] + leading + replacement + trailing + text[value_end:]
    return new_text, new_text != text


def _s2udio_appearance_value(colours):
    """Managed state.ron appearance array for Klass s2udio theming.

    Entries: 0 text/list colour (darker body text), 3 selection highlight bg
    (current row, marked derives 1.3x), 4 highlighted-item ink (dark text on
    selected chapters), 6 UI text colour (default/description text).  Others
    stay None so borders/tab/progress/cava keep explicit theme values.
    """
    if not colours:
        return "None"
    entries = [
        'Some("%s")' % colours["body_text"],
        "None",
        "None",
        'Some("%s")' % colours["selection_background"],
        'Some("%s")' % colours["highlighted_foreground"],
        "None",
        'Some("%s")' % colours["body_text"],
    ]
    return "Some([\n        " + ",\n        ".join(entries) + ",\n    ])"


def _set_s2udio_state_appearance(state_text, colours=None):
    """Manage s2udio's appearance overrides in state.ron.

    Replaces the whole appearance array with the managed Klass values (body
    text, selection highlight, highlighted-item ink and UI text) and clears
    theme_flags back to theme defaults so stale per-app colours cannot beat
    themes/klass.ron.
    """
    appearance = _s2udio_appearance_value(colours)
    state_text, changed = _replace_ron_field_value(state_text, "appearance", appearance)
    state_text, flags_changed = _replace_ron_field_value(state_text, "theme_flags", "None")
    return state_text, changed or flags_changed


def _load_s2udio_backup():
    text = read_text(s2udio_state_backup_path())
    if not text:
        return {"version": 1, "files": {}}
    try:
        data = json.loads(text)
        if not isinstance(data, dict) or not isinstance(data.get("files"), dict):
            return {"version": 1, "files": {}}
        return data
    except (ValueError, TypeError):
        return {"version": 1, "files": {}}


def _save_s2udio_backup(data):
    path = s2udio_state_backup_path()
    if not data["files"]:
        try:
            path.unlink(missing_ok=True)
        except OSError:
            pass
        return
    atomic_write(path, json.dumps(data, indent=2, sort_keys=True) + "\n", mode=0o600)


def _upsert_s2udio_backup(backup, key, original, modified):
    entry = backup["files"].get(key)
    if entry is None:
        backup["files"][key] = {"original": original, "patched": modified}
        return
    if original == entry.get("patched") or original == entry.get("original"):
        entry["patched"] = modified
    else:
        # User edited the file after our earlier patch: treat the current
        # content as the new baseline to restore to.
        entry["original"] = original
        entry["patched"] = modified


def apply_s2udio(active=None, inactive=None, lightness=0, glass=None, s2udio_dir=None,
                 dry_run=False, desaturate=None, config_dir=None, kdeglobals_path=None):
    """Write Klass's high-contrast s2udio theme and select it (auto-theme off).

    s2udio's auto-theme uses the desktop AccentColor as `text_color`, which is
    low contrast on Klass's mid-tone terminal background in light modes (KDE
    accent #664303 on #816e48 ~ 2.3:1).  This writes a `themes/klass.ron`
    with `text_color: None` (disabling automatic derivation) and explicit
    accent borders/progress/cava, deeper body text, white-ink hover rows,
    baby-blue tab highlights and balanced selected rows, sets top-level
    `theme: "klass"`,
    turns `auto_theme.source` Off, sets state `auto_theme_source` to
    Some("off") and writes managed state `appearance` entries for body text,
    selection fill and highlighted-item ink (clearing stale overrides and
    `theme_flags`).  The terminal background is owned by kitty; s2udio keeps
    drawing on the terminal background so it matches the rest of the desktop.

    If `active` is None, the current kitty block is read from kitty's config
    (so the existing `apply_s2udio(desaturate=0.0)` call works after
    apply_kitty).  Preferred explicit call:
        apply_s2udio(active, inactive, lightness=level, glass=glass)
    All edits (including creating klass.ron) are backed up and reversible with
    restore_s2udio(); `desaturate` is accepted for old callers and ignored.
    """
    if active is None:
        palette = read_kitty_palette(config_dir)
        if palette is None:
            info = read_s2udio_info(s2udio_dir)
            sttm = info.get("sttm") or {}
            seed = info.get("raw_accent") or sttm.get("active") or (176, 114, 0)
            palette = build_palette(glass or "off", seed, inactive, lightness)
            active = seed
    else:
        palette = build_palette(glass or "off", active, inactive, lightness)
    highlight_bg = resolve_s2udio_highlight(
        palette, glass or "off", kdeglobals_path=kdeglobals_path)
    colours = build_s2udio_colours(
        palette, active, inactive, highlight_background=highlight_bg)
    cfg_dir = s2udio_config_dir(s2udio_dir)
    template = _s2udio_theme_template(cfg_dir)
    if template is None:
        return {"theme": "skipped: default s2udio theme template not found"}
    theme_text = render_s2udio_theme(template, colours)
    backup = _load_s2udio_backup()
    results = {}
    pending = []

    def stage(path, key, original, modified, changed):
        if not changed:
            results[str(path)] = "unchanged"
            entry = backup["files"].get(key)
            if entry and original == entry.get("patched"):
                entry["patched"] = modified
            return
        _upsert_s2udio_backup(backup, key, original, modified)
        pending.append((path, modified))
        results[str(path)] = "updated (dry-run)" if dry_run else "updated"

    theme_path = cfg_dir / "themes" / "klass.ron"
    theme_original = read_text(theme_path)
    stage(theme_path, str(theme_path), theme_original, theme_text, theme_original != theme_text)

    config_path = cfg_dir / "config.ron"
    config_original = read_text(config_path)
    if config_original is None:
        results[str(config_path)] = "missing"
    else:
        modified = config_original
        modified, _ = _replace_config_theme(modified, "klass")
        modified, _ = _replace_auto_theme_fields(modified, source="Off", desaturate=None)
        stage(config_path, str(config_path), config_original, modified, modified != config_original)

    state_path = cfg_dir / "state.ron"
    state_original = read_text(state_path)
    if state_original is None:
        results[str(state_path)] = "missing"
    else:
        modified, _ = _replace_state_source(state_original, "off")
        modified, _ = _set_s2udio_state_appearance(modified, colours)
        stage(state_path, str(state_path), state_original, modified, modified != state_original)

    if dry_run:
        return results
    for path, modified in pending:
        atomic_write(path, modified)
    if pending:
        _save_s2udio_backup(backup)
    return results


S2UDIO_BACKUP_FILES = {
    ("config.ron",),
    ("state.ron",),
    ("themes", "klass.ron"),
}


def _s2udio_backup_target(key, cfg_dir):
    """Resolve a backup key to a known s2udio file contained in cfg_dir.

    Returns None for absolute paths outside cfg_dir, sibling-prefix paths,
    traversal components, symlinked path components or unknown files.
    """
    if not isinstance(key, str) or not key:
        return None
    cfg_root = Path(cfg_dir).resolve(strict=False)
    raw = Path(key)
    if raw.is_absolute():
        resolved = raw.resolve(strict=False)
        try:
            rel = resolved.relative_to(cfg_root)
        except ValueError:
            return None
    else:
        if any(part in ("", ".", "..") for part in key.split("/")):
            return None
        rel = raw
    if tuple(rel.parts) not in S2UDIO_BACKUP_FILES:
        return None
    target = cfg_root / rel
    try:
        if target.resolve(strict=False) != target or not target.resolve(strict=False).is_relative_to(cfg_root):
            return None
    except OSError:
        return None
    current = cfg_root
    for part in rel.parts:
        current = current / part
        try:
            if current.is_symlink():
                return None
        except OSError:
            return None
    return target


def restore_s2udio(s2udio_dir=None, dry_run=False):
    """Restore s2udio files from the saved originals when still safe.

    Handles config.ron/state.ron and the generated themes/klass.ron (which is
    removed again if it did not exist before apply_s2udio).
    """
    cfg_dir = s2udio_config_dir(s2udio_dir)
    backup = _load_s2udio_backup()
    results = {}
    if not backup["files"]:
        return results
    for key, entry in list(backup["files"].items()):
        path = _s2udio_backup_target(key, cfg_dir)
        if path is None or not isinstance(entry, dict):
            results[str(key)] = "skipped: unsafe backup path"
            if not dry_run:
                backup["files"].pop(key, None)
            continue
        current = read_text(path)
        original = entry.get("original")
        patched = entry.get("patched")
        if original is not None and not isinstance(original, str):
            original = None
        if patched is not None and not isinstance(patched, str):
            patched = None
        if original is None:
            if current is None:
                results[str(path)] = "already restored"
                backup["files"].pop(key, None)
            elif current == patched:
                results[str(path)] = "removed (dry-run)" if dry_run else "removed"
                if not dry_run:
                    try:
                        path.unlink()
                    except OSError:
                        pass
                    backup["files"].pop(key, None)
            else:
                results[str(path)] = "skipped: file changed since patch"
            continue
        if current == original:
            results[str(path)] = "already restored"
            backup["files"].pop(key, None)
        elif current == patched:
            results[str(path)] = "restored (dry-run)" if dry_run else "restored"
            if not dry_run:
                atomic_write(path, original)
                backup["files"].pop(key, None)
        else:
            results[str(path)] = "skipped: file changed since patch"
    if not dry_run:
        _save_s2udio_backup(backup)
    return results


# ---- CLI ---------------------------------------------------------------------------------------


def _print_palette_report(palette, as_json=False):
    ratios = palette_contrasts(palette)
    if as_json:
        print(json.dumps({"palette": palette, "contrasts": ratios}, indent=2, sort_keys=True))
        return
    print("kitty palette: glass=%s lightness=%s mode=%s" % (
        palette["glass"], palette["lightness"], palette["mode"]))
    print("  background %s  foreground %s" % (palette["background"], palette["foreground"]))
    print("  contrast: foreground %.2f:1  cursor %.2f:1  cursor_text %.2f:1" % (
        ratios["foreground"], ratios["cursor"], ratios["cursor_text"]))
    print("  selection: bg vs bg %.2f:1  fg on selection %.2f:1" % (
        ratios["selection_bg_vs_bg"], ratios["selection_fg"]))
    print("  ANSI on background:")
    for key in ANSI_KEYS:
        print("    %-7s %s  %.2f:1" % (key, palette[key], ratios[key]))
    ansi_min = min(ratios[key] for key in ANSI_KEYS)
    print("  min ANSI %.2f:1  min foreground %.2f:1" % (ansi_min, ratios["foreground"]))


def _print_s2udio_report(info):
    muted = info.get("muted_accent")
    raw = info.get("raw_accent")
    print("s2udio theme check (%s)" % info["config_dir"])
    print("  config auto source: %s   state override: %s   effective auto: %s   desaturate: %s" % (
        info["config_source"], info["state_source"], info["effective_source"], info["desaturate"]))
    print("  config theme: %s   theme file: %s" % (
        info.get("config_theme") or "-", info.get("theme_file") or "-"))
    if info.get("theme_text_color") is not None:
        print("  theme text: %s   theme border: %s   theme accent: %s" % (
            rgb_hex(info["theme_text_color"]),
            rgb_hex(info["theme_border"]) if info.get("theme_border") else "-",
            rgb_hex(info["theme_accent"]) if info.get("theme_accent") else "-"))
    if info.get("sttm"):
        sttm = info["sttm"]
        print("  sttm: schedule=%s script=%s mode=%s active=%s" % (
            info["sttm_schedule"], info["sttm_script"], sttm.get("mode"),
            rgb_hex(sttm["active"]) if sttm.get("active") else "-"))
    if info.get("kde_accent") is not None:
        print("  kdeglobals AccentColor: %s (%s)" % (
            rgb_hex(info["kde_accent"]), info["kdeglobals"]))
    else:
        print("  kdeglobals AccentColor: not set (%s)" % info["kdeglobals"])
    print("  matugen palette: %s" % (info["matugen_found"] or "not found"))
    print("  auto raw accent: %s   auto accent after desaturate: %s" % (
        rgb_hex(raw) if raw else "-", rgb_hex(muted) if muted else "-"))
    if info.get("effective_text") is not None:
        print("  effective s2udio text colour: %s (%s)" % (
            rgb_hex(info["effective_text"]), info.get("effective_text_source") or "unknown"))
    if info.get("recommended"):
        rec = info["recommended"]
        print("  recommended Klass theme: accent/border %s  body text %s  muted %s" % (
            rec["accent"], rec["body_text"], rec["muted"]))
        print("    selection bg %s  hover bg %s (white hover %s, dark selected %s)" % (
            rec["selection_background"], rec["hover_background"],
            rec["current_foreground"], rec["highlighted_foreground"]))
        print("    contrast: body %.2f:1  accent %.2f:1  selected white %.2f:1  selected dark %.2f:1  hover %.2f:1  tab %.2f:1" % (
            rec["contrasts"]["body"], rec["contrasts"]["accent"],
            rec["contrasts"]["selection_fg"], rec["contrasts"]["highlighted_fg"],
            rec["contrasts"]["hovered_fg"], rec["contrasts"]["tab_fg"]))
    if info.get("kitty_background"):
        print("  kitty background (%s): %s" % (info["kitty_background_source"], info["kitty_background"]))
        if info.get("contrast_text") is not None:
            print("  contrast (effective s2udio text on kitty bg): %.2f:1" % info["contrast_text"])
        if info.get("contrast_raw_accent") is not None:
            print("  contrast (raw auto accent on kitty bg): %.2f:1" % info["contrast_raw_accent"])
        if info.get("contrast_text") is not None and info["contrast_text"] < 4.5:
            print("  WARNING: effective s2udio text is below 4.5:1; run --s2udio-apply with")
            print("           the current Klass active/inactive/lightness to write the Klass theme.")
    if info.get("state_appearance_override") or info.get("state_theme_flags_override"):
        print("  WARNING: state.ron appearance/theme_flags overrides are active and beat the theme;")
        print("           run --s2udio-apply (or apply a Klass mode) to clear them.")
    if info["effective_source"] == "auto" and info["resolved_from"] == "sttm":
        print("  NOTE: source 'auto' prefers sttm; KDE AccentColor is ignored until s2udio's")
        print("        source is Off with theme 'klass' (state.ron overrides config.ron).")


def _json_s2udio_info(info):
    colour_keys = {
        "raw_accent", "muted_accent", "kde_accent", "theme_text_color",
        "theme_border", "theme_accent", "effective_text",
    }
    out = {}
    for key, value in info.items():
        if key == "sttm":
            if value:
                out[key] = {
                    **value,
                    "active": rgb_hex(value["active"]) if value.get("active") else None,
                    "inactive": rgb_hex(value["inactive"]) if value.get("inactive") else None,
                }
            else:
                out[key] = None
        elif key in colour_keys:
            out[key] = rgb_hex(value) if value is not None else None
        else:
            out[key] = value
    return out


def main(argv=None):
    parser = argparse.ArgumentParser(
        description="Apply high-contrast Klass kitty palettes and helper s2udio theming.")
    parser.add_argument("--glass", choices=["on", "off"], help="glass mode for kitty")
    parser.add_argument("--active", default=None, help="Klass active colour (r,g,b or #rrggbb)")
    parser.add_argument("--inactive", default=None, help="Klass inactive colour (r,g,b or #rrggbb)")
    parser.add_argument("--lightness", type=float, default=None, help="0 (dark) .. 100 (light)")
    parser.add_argument("--mode", choices=["dark", "light"], default="dark",
                        help="legacy fallback when --lightness is omitted")
    parser.add_argument("--config-dir", default=None, help="kitty config directory")
    parser.add_argument("--restore", action="store_true", help="remove the managed kitty block(s)")
    parser.add_argument("--dry-run", action="store_true")
    parser.add_argument("--report", action="store_true", help="print palette and contrast report")
    parser.add_argument("--json", action="store_true", help="machine-readable report")
    # s2udio actions
    parser.add_argument("--s2udio-check", action="store_true",
                        help="read-only report of s2udio's effective text/accent and contrast")
    parser.add_argument("--s2udio-apply", action="store_true",
                        help="write themes/klass.ron and select it (auto-theme off); reversible")
    parser.add_argument("--s2udio-restore", action="store_true", help="restore s2udio backup (config/state/theme)")
    parser.add_argument("--s2udio-dir", default=None, help="s2udio config directory")
    parser.add_argument("--s2udio-desaturate", type=float, default=None,
                        help="deprecated; ignored (s2udio theme uses explicit Klass colours)")
    parser.add_argument("--kdeglobals", default=None, help="kdeglobals path for s2udio check")
    args = parser.parse_args(argv)
    if args.lightness is not None and not math.isfinite(args.lightness):
        parser.error("--lightness must be a finite number")
    if args.s2udio_desaturate is not None and not math.isfinite(args.s2udio_desaturate):
        parser.error("--s2udio-desaturate must be a finite number")

    did_something = False
    if args.restore:
        changed = restore_kitty(args.config_dir, dry_run=args.dry_run)
        for path, did_change in changed.items():
            if args.json:
                continue
            print("%s: %s" % (path, ("changed" if did_change else "unchanged") +
                              (" (dry-run)" if args.dry_run and did_change else "")))
        if args.json:
            print(json.dumps({"restore": changed, "dry_run": args.dry_run}, sort_keys=True))
        did_something = True

    if args.s2udio_restore:
        results = restore_s2udio(args.s2udio_dir, dry_run=args.dry_run)
        if args.json:
            print(json.dumps({"s2udio_restore": results, "dry_run": args.dry_run}, sort_keys=True))
        else:
            for path, status in results.items():
                print("%s: %s" % (path, status))
        did_something = True

    if args.s2udio_apply:
        active = parse_rgb(args.active) if args.active is not None else None
        inactive = parse_rgb(args.inactive) if args.inactive is not None else None
        results = apply_s2udio(
            active, inactive,
            lightness=resolve_lightness(args.lightness, args.mode == "light"),
            glass=args.glass,
            s2udio_dir=args.s2udio_dir,
            dry_run=args.dry_run,
            config_dir=args.config_dir,
            kdeglobals_path=args.kdeglobals,
        )
        if args.json:
            print(json.dumps({"s2udio_apply": results, "dry_run": args.dry_run}, sort_keys=True))
        else:
            for path, status in results.items():
                print("%s: %s" % (path, status))
        did_something = True

    if args.s2udio_check:
        active = parse_rgb(args.active) if args.active is not None else None
        inactive = parse_rgb(args.inactive) if args.inactive is not None else active
        glass = args.glass
        info = s2udio_check(
            config_dir=args.config_dir,
            s2udio_dir=args.s2udio_dir,
            kdeglobals_path=args.kdeglobals,
            active=active,
            inactive=inactive,
            lightness=resolve_lightness(args.lightness, args.mode == "light"),
            glass=glass,
        )
        if args.json:
            print(json.dumps(_json_s2udio_info(info), indent=2, sort_keys=True, default=str))
        else:
            _print_s2udio_report(info)
        did_something = True

    if args.glass:
        if args.active is None:
            parser.error("--active R,G,B is required with --glass")
        active = parse_rgb(args.active)
        if active is None:
            parser.error("could not parse --active (use R,G,B or #RRGGBB)")
        inactive = parse_rgb(args.inactive, active) if args.inactive is not None else active
        level = resolve_lightness(args.lightness, args.mode == "light")
        palette = build_palette(args.glass, active, inactive, level)
        if args.report:
            _print_palette_report(palette, as_json=args.json)
        changed = apply_kitty_integration(
            args.glass, active, inactive, lightness=level, config_dir=args.config_dir, dry_run=args.dry_run)
        if args.json and not args.report:
            print(json.dumps({"palette": palette, "changed": changed, "dry_run": args.dry_run},
                             indent=2, sort_keys=True))
        elif not args.report:
            for path, did_change in changed.items():
                print("%s: %s" % (path, ("changed" if did_change else "unchanged") +
                                  (" (dry-run)" if args.dry_run and did_change else "")))
        did_something = True

    if not did_something:
        parser.error("nothing to do: pass --glass on|off with --active, or --restore, "
                     "or an --s2udio-* action")
    return 0


if __name__ == "__main__":
    sys.exit(main())
