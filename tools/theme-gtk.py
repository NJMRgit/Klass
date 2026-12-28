#!/usr/bin/env python3
"""Generate and install the unified Klass GTK 3 / GTK 4 theme.

Klass tints its surfaces with the active theme colour.  This helper turns the
same inputs used by theme-integrate.py (--glass, --active, --inactive,
--lightness) into one self-contained GTK theme called "Klass" (GTK3 + GTK4)
whose CSS is regenerated whenever the palette, Glass mode or lightness changes.

Design
------
* One theme id (default: Klass).  <themes>/Klass/gtk-{3,4}.0/gtk.css and
  gtk-dark.css are generated from the same palette, so the theme adapts whether
  GTK asks for the light or dark variant.
* If an installed We10X GTK theme is available, its stylesheet is reduced to
  structural layout hints (padding, minimum sizes, typography, transitions)
  with every colour/background/border/shadow/radius/icon/url() declaration
  removed; the full Klass layer is appended after it.  GTK CSS has no
  !important, so sanitising the base avoids specificity fights and means the
  generated theme never references the base theme's assets.  Without We10X the
  same Klass layer is used on its own and still styles all standard widgets.
  ~/.themes/We10X* is never modified.
* Glass: translucent rgba() versions of the same main colours (window,
  headerbar, sidebar, card/view/entry/control, popover, menu, tooltip) with
  enough opacity to stay readable over a blurred wallpaper, plus crisp
  borders.  With --glass off every surface is an opaque hex colour.
* Palette: the three main layers replicate Klass's KDE opaque theme
  ("klass-opaque" from tools/theme-colorscheme.py / klass.colors) so GTK
  follows the rest of the desktop at every lightness:
    bg      = Colors:Window BackgroundNormal      (#8b7752 at L50 for #b07200)
    header  = Colors:Header BackgroundNormal      (#8c764c)
    sidebar = Colors:Window BackgroundAlternate   (#8e784c)
  Dark side = composite Klass over the dark base then tint with the active
  colour; light side = white tinted with the active colour; the result is the
  linear mix(dark, light, lightness/100).  Main layers are only nudged a few
  RGB steps when the mid-tone crossover would otherwise leave no text colour
  at WCAG AA on all three.
* Controls, boxes, cards and entries are contrast-shifted shades of bg
  (SURFACE_RATIOS: darker below lightness 50, lighter at/above 50) and get
  strong borders (BORDER_MIN / FIELD_BORDER_MIN / STRONG_BORDER_MIN) so they
  stand out.  Primary/dim text, links, accents and status colours are pushed
  through WCAG contrast helpers: text is at least AA (4.6:1 with margin) on
  every surface, choosing dark ink on mid/light surfaces and light ink on
  dark ones (at L50 #8b7752 dark text wins at ~4.7:1 while the endpoints stay
  well above AAA).  Tunables live in the "Tunables" section near the top.
* Rounded corners follow KWin's [Round-Corners] Size / InactiveCornerRadius
  (or --radius / --inactive-radius).

Usage
-----
    tools/theme-gtk.py --glass on --active 176,114,0 --inactive 112,86,37 --lightness 0
    tools/theme-gtk.py --glass off --lightness 100
    tools/theme-gtk.py --print-palette --glass on --active 73,205,255
    tools/theme-gtk.py --dry-run --output-dir /tmp/themes
    tools/theme-gtk.py --restore

Main integration hooks
----------------------
* Called by theme-integrate.py next to the other apply_* helpers with the same
  --glass/--active/--inactive/--lightness arguments.  Extra arguments accepted
  here: --mode dark|light (sets lightness 0/100 when --lightness is absent),
  --radius/--inactive-radius, --theme-name, --output-dir, --base-theme,
  --state, --no-gsettings, --dry-run, --print-palette, --restore, --quiet.
* --restore (also usable by --restore-all) restores the previous
  gtk-theme-name / gtk-application-prefer-dark-theme values recorded in the
  state file, removes the generated Klass theme directory (only when it carries
  our marker) and restores the GSettings gtk-theme.  Original settings are
  remembered the first time the tool runs and are preserved while the palette
  merely changes.
* State lives in $XDG_STATE_HOME/klass/gtk-theme.json (override with --state).
  Files are written atomically and skipped when unchanged, so repeated calls
  with the same inputs are idempotent.  --dry-run touches nothing.
* The theme is self-contained: it does not rely on ~/.config/gtk-{3,4}.0/
  colors.css or change the user's gtk.css (which KDE plasma-integration owns).
  It only edits gtk-theme-name and gtk-application-prefer-dark-theme inside
  ~/.config/gtk-{3,4}.0/settings.ini, keeping all other keys intact.
* Exit status is 0 on success; --print-palette prints JSON; --dry-run prints a
  short summary of the files that would change (add --json for JSON).

Tunables for the contrast workstream live at the top of this file
(TEXT_MIN, DIM_MIN, DISABLED_MIN, LINK_MIN, ACCENT_TEXT_MIN, ACCENT_VIS_MIN,
STATUS_VIS_MIN, BORDER_MIN, STRONG_BORDER_MIN, FIELD_BORDER_MIN,
SEPARATOR_MIN, SURFACE_RATIOS, KDE_DARK / KDE_LIGHT_TINTS, GLASS_ALPHA).
--print-palette prints the derived palette plus KDE main-layer comparison and
all measured contrast ratios for verification.
"""
from __future__ import annotations

import argparse
import importlib.util
import json
import math
import os
import re
import shutil
import stat
import string
import subprocess
import sys
import tempfile
from functools import lru_cache
from pathlib import Path

# ---------------------------------------------------------------------------
# Tunables (easy to adjust)
# ---------------------------------------------------------------------------

# Minimum WCAG contrast ratios used while deriving colours.  Text targets are
# AA (4.5:1) with a little margin because the main KDE surface at lightness 50
# (#8b7752 for active #b07200) is mid-tone: no text colour can exceed ~4.86:1
# on it, so dark text is used there at ~4.6:1 while the dark/light endpoints
# stay well above AAA.  Control/outline targets are raised so boxes, cards,
# buttons and entries stand out from the main background.
TEXT_MIN = 4.6          # primary text vs every surface (>= 4.5 AA, with margin)
DIM_MIN = 4.55          # secondary / dim text (still AA)
DISABLED_MIN = 3.0      # disabled text (readable, intentionally quieter)
LINK_MIN = 4.6          # link / accent text on surfaces
ACCENT_TEXT_MIN = 4.8   # ink on accent fills
ACCENT_VIS_MIN = 1.6    # accent fills / selection vs surrounding surfaces
STATUS_VIS_MIN = 1.6    # destructive/warning/success fills vs surfaces
BORDER_MIN = 2.6        # button/control borders vs every surface
STRONG_BORDER_MIN = 3.4  # emphasized borders, handles, strong outlines
FIELD_BORDER_MIN = 3.0  # entry / input outline
SEPARATOR_MIN = 2.0     # separators (visible, a touch quieter than borders)

# Boxes/cards/buttons/entries are contrast-shifted shades of the main
# background: below lightness 50 they sit darker than the window, at/above 50
# lighter.  Each value is contrast(control, bg); 1.10..1.42 is clearly visible
# on its own and the borders add another >= 2.6:1 outline on top.
SURFACE_RATIOS = {
    "surface": 1.10,   # list / content view ground
    "field": 1.18,     # entries, text views, spin buttons
    "card": 1.22,      # boxes, cards
    "control": 1.30,   # buttons, switches, etc.
    "raised": 1.38,    # raised cards / emphasized controls
    "popover": 1.34,   # popovers
    "menu": 1.36,      # menus
    "tooltip": 1.42,   # tooltips
}

# Klass's KDE opaque theme ("klass-opaque", built by theme-colorscheme.py from
# darkly-fork/colors/klass.colors) is replicated here so the GTK main layers
# stay in sync with the KDE Window/Header surfaces at every lightness without
# running KDE.  Dark side: composite the translucent Klass colour over the
# dark base, then tint with the active colour by `amount`.  Light side: mix
# white with the active colour by `tint` (BackgroundAlternate adds 0.07).
# The final colour is the linear blend mix(dark, light, lightness / 100),
# matching theme-colorscheme.py's blend_variants().
KDE_BASE_SURFACE = (35, 35, 35)
KDE_DARK = {
    "window_normal": ((35, 35, 35, 1), 0.18),
    "window_alternate": ((41, 44, 48, 255), 0.24),
    "header_normal": ((20, 22, 24, 20), 0.22),
    "header_alternate": ((29, 31, 34, 255), 0.28),
    "view_normal": ((35, 35, 35, 1), 0.14),
    "view_alternate": ((29, 31, 34, 32), 0.20),
    "button_normal": ((0, 0, 0, 45), 0.20),
    "button_alternate": ((105, 105, 105, 255), 0.26),
    "tooltip_normal": ((90, 90, 90, 150), 0.22),
    "tooltip_alternate": ((30, 32, 36, 255), 0.26),
    "complementary_normal": ((93, 93, 93, 255), 0.28),
    "complementary_alternate": ((93, 93, 93, 255), 0.34),
}
KDE_LIGHT_TINTS = {
    "window": 0.47,
    "header": 0.51,
    "view": 0.37,
    "button": 0.49,
    "tooltip": 0.29,
    "complementary": 0.55,
}
# GTK main-layer mapping:
#   bg      <- Colors:Window BackgroundNormal      (#8b7752 at L50 for #b07200)
#   header  <- Colors:Header BackgroundNormal      (#8c764c)
#   sidebar <- Colors:Window BackgroundAlternate   (#8e784c)
# They are only nudged by a few RGB steps when the mid-tone crossover would
# otherwise leave no text colour able to reach WCAG AA on all three.

WHITE = (255, 255, 255)
BLACK = (0, 0, 0)
DARK_INK = (18, 20, 24)
LIGHT_INK = (247, 248, 250)
FALLBACK_ACTIVE = (73, 205, 255)
FALLBACK_INACTIVE = (98, 150, 178)

# Surface opacity with Glass enabled: (dark, light), interpolated across
# lightness.  Glass uses translucent rgba() versions of the same KDE-matched
# colours: window/header/sidebar let the tinted desktop show through (blurred
# by KWin), while cards, controls, entries, popovers and menus carry more body
# and strong borders so they stay legible over blurred wallpaper.  Every
# surface is 100% opaque when Glass is off.  (Contrast ratios reported by
# --print-palette are measured on the opaque surface colours; a translucent
# mid-tone surface at lightness ~50 necessarily varies with the backdrop.)
GLASS_ALPHA = {
    "bg": (0.76, 0.84),
    "header": (0.72, 0.80),
    "sidebar": (0.74, 0.82),
    "surface": (0.86, 0.90),
    "card": (0.84, 0.89),
    "raised": (0.86, 0.91),
    "field": (0.92, 0.94),
    "control": (0.86, 0.91),
    "popover": (0.96, 0.96),
    "menu": (0.96, 0.96),
    "tooltip": (0.97, 0.97),
}
SURFACE_KEYS = tuple(GLASS_ALPHA.keys())
BORDER_KEYS = ("border", "border_strong", "window_border", "field_border", "separator")

# Accent / status source colours (adjusted automatically for contrast).
ERROR_COLOR = (208, 56, 66)
WARNING_COLOR = (214, 150, 30)
SUCCESS_COLOR = (36, 156, 96)

THEME_MARKER = ".klass-gtk-theme"


def _load_tokens():
    path = Path(__file__).resolve().parent / "theme-tokens.py"
    spec = importlib.util.spec_from_file_location("theme_tokens", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


tokens = _load_tokens()
THEME_MANIFEST = ".klass-manifest.json"
STATE_VERSION = 1
GENERATED_HEADER = (
    "/* Klass GTK theme - generated by tools/theme-gtk.py. Do not edit by hand;\n"
    " * changes are overwritten the next time Klass updates the palette. */\n"
)

# ---------------------------------------------------------------------------
# Colour helpers
# ---------------------------------------------------------------------------


def clamp(value, low=0.0, high=1.0):
    return max(low, min(high, value))


def clamp_rgb(values):
    return tuple(max(0, min(255, int(round(v)))) for v in list(values)[:3])


def mix(a, b, amount):
    amount = clamp(float(amount))
    return clamp_rgb(a[i] * (1.0 - amount) + b[i] * amount for i in range(3))


def _linear(channel):
    c = channel / 255.0
    return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4


@lru_cache(maxsize=131072)
def _rel_luminance(rgb):
    r, g, b = (_linear(c) for c in rgb)
    return 0.2126 * r + 0.7152 * g + 0.0722 * b


def rel_luminance(rgb):
    return _rel_luminance(clamp_rgb(rgb))


def contrast_ratio(a, b):
    la, lb = rel_luminance(a), rel_luminance(b)
    hi, lo = max(la, lb), min(la, lb)
    return (hi + 0.05) / (lo + 0.05)


def rgb_hex(rgb):
    r, g, b = clamp_rgb(rgb)
    return "#%02x%02x%02x" % (r, g, b)


def fmt_alpha(alpha):
    text = ("%.3f" % clamp(float(alpha))).rstrip("0").rstrip(".")
    return text or "0"


def css_color(rgb, alpha=1.0):
    r, g, b = clamp_rgb(rgb)
    if alpha >= 0.999:
        return "#%02x%02x%02x" % (r, g, b)
    return "rgba(%d, %d, %d, %s)" % (r, g, b, fmt_alpha(alpha))


def ensure_contrast(fg, bg, target, toward=None):
    """Push fg (keeping its hue) toward black/white until contrast(fg, bg) >= target."""
    fg = clamp_rgb(fg)
    if contrast_ratio(fg, bg) >= target:
        return fg
    if toward is None:
        white_c = contrast_ratio(WHITE, bg)
        black_c = contrast_ratio(BLACK, bg)
        toward = WHITE if white_c >= black_c else BLACK
    for step in range(1, 101):
        cand = mix(fg, toward, step / 100.0)
        if contrast_ratio(cand, bg) >= target:
            return cand
    return toward


def readable(fg, grounds, target, toward=None):
    """Ensure fg reaches at least `target` contrast against every colour in grounds."""
    fg = clamp_rgb(fg)
    grounds = [clamp_rgb(g) for g in grounds]
    if not grounds:
        return fg

    def worst(colour):
        return min(contrast_ratio(colour, g) for g in grounds)

    start = worst(fg)
    if start >= target - 1e-9:
        return fg
    if toward == "light":
        options = [(WHITE, "light")]
    elif toward == "dark":
        options = [(BLACK, "dark")]
    else:
        options = sorted([(WHITE, "light"), (BLACK, "dark")], key=lambda item: -worst(item[0]))
    best, best_w = fg, start
    for extreme, _name in options:
        extreme_w = worst(extreme)
        if extreme_w <= best_w:
            continue
        if extreme_w >= target:
            # Moving toward the extreme monotonically improves every ground of
            # the same tone; binary search the smallest useful mix amount.
            lo, hi = 0.0, 1.0
            for _ in range(16):
                mid = (lo + hi) / 2.0
                if worst(mix(fg, extreme, mid)) >= target:
                    hi = mid
                else:
                    lo = mid
            return mix(fg, extreme, hi)
        if extreme_w > best_w:
            best, best_w = extreme, extreme_w
    return best


def pick_ink(inks, grounds, target):
    best = max(inks, key=lambda ink: min(contrast_ratio(ink, g) for g in grounds))
    return readable(best, grounds, target)


def choose_pair(base, grounds, prefer=None, text_min=ACCENT_TEXT_MIN, vis_min=ACCENT_VIS_MIN):
    """Pick a fill colour and ink for it (accent/status buttons).

    Keeps `base` when it already has a readable ink and stands out from every
    ground; otherwise moves it the shortest distance (toward white or black) to
    satisfy both.  Returns (fill, ink).
    """
    base = clamp_rgb(base)
    inks = (WHITE, DARK_INK)
    direction = 1 if prefer == "light" else -1 if prefer == "dark" else 1
    fallback = None
    for step in range(0, 101):
        signs = (1, -1) if direction > 0 else (-1, 1)
        for sign in signs:
            if step == 0 and sign < 0:
                continue
            amount = step / 100.0
            if amount > 1.0:
                continue
            cand = mix(base, WHITE, amount) if sign > 0 else mix(base, BLACK, amount)
            ink = max(inks, key=lambda i: contrast_ratio(cand, i))
            ink_c = contrast_ratio(cand, ink)
            vis = min(contrast_ratio(cand, g) for g in grounds)
            ok = ink_c >= text_min and vis >= vis_min
            missing = max(0.0, text_min - ink_c) / text_min + max(0.0, vis_min - vis) / vis_min
            if fallback is None or missing < fallback[0]:
                fallback = (missing, cand, ink)
            if ok:
                return cand, ink
    return fallback[1], fallback[2]


def accent_variants(accent, ink):
    """Hover/active fills that keep the ink readable (>= 4.6:1)."""
    accent = clamp_rgb(accent)
    hover = mix(accent, WHITE, 0.14)
    if contrast_ratio(hover, ink) < 4.6:
        hover = ensure_contrast(mix(accent, BLACK, 0.10), ink, 4.6)
    active = mix(accent, BLACK, 0.18)
    if contrast_ratio(active, ink) < 4.6:
        active = ensure_contrast(mix(accent, WHITE, 0.10), ink, 4.6)
    return hover, active


# ---------------------------------------------------------------------------
# Palette
# ---------------------------------------------------------------------------


def _kde_opaque(rgba, base=KDE_BASE_SURFACE):
    """Composite an RGBA colour over the dark base and make it opaque (KDE helper)."""
    r, g, b, a = rgba
    if a >= 255:
        return clamp_rgb((r, g, b))
    f = a / 255.0
    return clamp_rgb(r * f + base[i] * (1.0 - f) for i, r in enumerate((r, g, b)))


def kde_main_layers(active, blend):
    """KDE klass-opaque main-layer colours at dark->light blend 0..1.

    Mirrors theme-colorscheme.py generate_dark()/generate_light()/blend_variants()
    for klass.colors, so the GTK main surfaces match klass-opaque.colors at
    the same active colour and lightness without needing KDE to be running.
    """
    out = {}
    for key, (rgba, amount) in KDE_DARK.items():
        section = key.rsplit("_", 1)[0]
        dark = mix(_kde_opaque(rgba), active, amount)
        tint = KDE_LIGHT_TINTS[section] + (0.07 if key.endswith("_alternate") else 0.0)
        light = mix(WHITE, active, min(1.0, tint))
        out[key] = mix(dark, light, blend)
    return out


def shift_contrast(base, direction, ratio):
    """Mix base minimally toward white/black until contrast(result, base) >= ratio."""
    extreme = WHITE if direction == "lighter" else BLACK
    if contrast_ratio(base, extreme) < ratio:
        return extreme
    lo, hi = 0.0, 1.0
    for _ in range(18):
        mid = (lo + hi) / 2.0
        if contrast_ratio(mix(base, extreme, mid), base) >= ratio:
            hi = mid
        else:
            lo = mid
    return mix(base, extreme, hi)


def nudge_ground(colour, ink, target, direction):
    """Nudge a main surface toward white/black only when needed for ink contrast."""
    if contrast_ratio(ink, colour) >= target - 1e-9:
        return colour
    extreme = WHITE if direction == "lighter" else BLACK
    if contrast_ratio(ink, extreme) < target:
        return extreme
    lo, hi = 0.0, 1.0
    for _ in range(20):
        mid = (lo + hi) / 2.0
        if contrast_ratio(ink, mix(colour, extreme, mid)) >= target:
            hi = mid
        else:
            lo = mid
    return mix(colour, extreme, hi)


def soften(surface, colour, start_amount, text, target=4.8, minimum=0.05):
    """Mix a tint into a surface, backing off until `text` keeps `target` contrast."""
    amount = clamp(float(start_amount), minimum, 1.0)
    while amount > minimum:
        cand = mix(surface, colour, amount)
        if contrast_ratio(text, cand) >= target:
            return cand, amount
        amount = round(amount - 0.02, 4)
    return mix(surface, colour, minimum), minimum


def _build_core(active, lightness, glass):
    """Derive every colour from the KDE-matched main layers at one lightness."""
    active = clamp_rgb(active)
    blend = clamp(float(lightness) / 100.0)
    kde = kde_main_layers(active, blend)
    raw_main = {
        "bg": kde["window_normal"],
        "header": kde["header_normal"],
        "sidebar": kde["window_alternate"],
    }

    # Choose dark or light ink for the main layers.  Pure black reaches
    # TEXT_MIN at luminance LMIN; pure white reaches it at LMAX.  Around the
    # crossover one side may need a tiny luminance nudge to keep AA on all
    # three main layers; pick the mode with the smaller total nudge (normally
    # zero; at lightness 50 for #b07200 the raw KDE colours already support
    # dark text at AA).
    lmin = TEXT_MIN * 0.05 - 0.05
    lmax = 1.05 / TEXT_MIN - 0.05
    mains = [raw_main["bg"], raw_main["header"], raw_main["sidebar"]]
    dark_cost = sum(max(0.0, lmin - rel_luminance(c)) for c in mains)
    light_cost = sum(max(0.0, rel_luminance(c) - lmax) for c in mains)
    light_mode = dark_cost <= light_cost
    direction = "lighter" if light_mode else "darker"
    ref_ink = BLACK if light_mode else WHITE

    rgb = dict(raw_main)
    nudged = {}
    for key in ("bg", "header", "sidebar"):
        adjusted = nudge_ground(rgb[key], ref_ink, TEXT_MIN, direction)
        if adjusted != rgb[key]:
            nudged[key] = (rgb[key], adjusted)
        rgb[key] = adjusted

    # Boxes/cards/buttons/entries: shades of bg, darker on the dark side and
    # lighter on the light side, so text contrast only improves and each
    # control stands out by its fill plus a strong border.
    for key, ratio in SURFACE_RATIOS.items():
        rgb[key] = shift_contrast(rgb["bg"], direction, ratio)

    alphas = {}
    for key in SURFACE_KEYS:
        ad, al = GLASS_ALPHA[key]
        alphas[key] = (ad + (al - ad) * blend) if glass else 1.0

    base_grounds = [rgb[k] for k in SURFACE_KEYS]
    tone = "dark" if light_mode else "light"
    dark_ink = mix(DARK_INK, active, 0.04)
    light_ink = mix(LIGHT_INK, active, 0.03)
    base_ink = dark_ink if light_mode else light_ink
    text = readable(base_ink, base_grounds, TEXT_MIN, toward=tone)
    opposite_ink = LIGHT_INK if light_mode else DARK_INK
    text_dim = readable(mix(text, opposite_ink, 0.30), base_grounds, DIM_MIN, toward=tone)
    text_disabled = readable(mix(text, rgb["bg"], 0.45), base_grounds, DISABLED_MIN, toward=tone)

    # Accent fills (selection, suggested buttons, checks, switches): keep the
    # active hue, adjusted minimally until its ink and surface visibility pass.
    accent_base = mix(active, DARK_INK, 0.12) if light_mode else active
    accent, on_accent = choose_pair(accent_base, base_grounds, prefer="light",
                                    text_min=ACCENT_TEXT_MIN, vis_min=ACCENT_VIS_MIN)
    accent_hover, accent_active = accent_variants(accent, on_accent)

    error_bg, on_error = choose_pair(ERROR_COLOR, base_grounds,
                                     prefer="dark" if light_mode else "light",
                                     vis_min=STATUS_VIS_MIN)
    error_bg_hover, _ = accent_variants(error_bg, on_error)
    warning_bg, on_warning = choose_pair(WARNING_COLOR, base_grounds,
                                         prefer="light", vis_min=STATUS_VIS_MIN)
    warning_bg_hover, _ = accent_variants(warning_bg, on_warning)
    success_bg, on_success = choose_pair(SUCCESS_COLOR, base_grounds,
                                         prefer="light", vis_min=STATUS_VIS_MIN)
    success_bg_hover, _ = accent_variants(success_bg, on_success)

    # Soft tinted surfaces (checked toggles, infobars, hovered selections).
    accent_soft, accent_soft_amount = soften(rgb["surface"], accent, 0.24, text)
    error_soft, error_soft_amount = soften(rgb["surface"], error_bg, 0.18, text)
    warning_soft, warning_soft_amount = soften(rgb["surface"], warning_bg, 0.18, text)
    success_soft, success_soft_amount = soften(rgb["surface"], success_bg, 0.18, text)

    # Links and status text.
    if light_mode:
        link = readable(mix(active, BLACK, 0.42), base_grounds, LINK_MIN, toward="dark")
        link_hover = readable(mix(link, BLACK, 0.22), base_grounds, LINK_MIN + 0.4, toward="dark")
        link_visited = readable(mix(link, (116, 70, 168), 0.35), base_grounds, LINK_MIN, toward="dark")
    else:
        link = readable(mix(active, WHITE, 0.42), base_grounds, LINK_MIN, toward="light")
        link_hover = readable(mix(link, WHITE, 0.22), base_grounds, LINK_MIN + 0.4, toward="light")
        link_visited = readable(mix(link, (198, 160, 240), 0.35), base_grounds, LINK_MIN, toward="light")
    accent_text = readable(accent, base_grounds, LINK_MIN, toward=tone)
    focus = readable(accent, base_grounds, 3.0, toward=tone)

    error = readable(error_bg, base_grounds, LINK_MIN, toward=tone)
    warning = readable(warning_bg, base_grounds, LINK_MIN, toward=tone)
    success = readable(success_bg, base_grounds, LINK_MIN, toward=tone)

    # Outlines: strong, high-contrast borders on every surface.
    border = readable(mix(rgb["bg"], text, 0.50), base_grounds, BORDER_MIN)
    border_strong = readable(mix(rgb["bg"], text, 0.65), base_grounds, STRONG_BORDER_MIN)
    window_border = readable(mix(rgb["bg"], text, 0.55),
                             [rgb["bg"], rgb["header"], rgb["sidebar"]], 3.0)
    field_border = readable(mix(rgb["bg"], text, 0.55),
                            [rgb["field"], rgb["bg"], rgb["surface"], rgb["card"], rgb["header"]],
                            FIELD_BORDER_MIN)
    separator = readable(mix(rgb["bg"], text, 0.35), base_grounds, SEPARATOR_MIN)

    # Control states.
    control_hover = mix(rgb["control"], WHITE, 0.10)
    if light_mode:
        control_active = mix(rgb["control"], rgb["bg"], 0.35)
        hover_bg = mix(rgb["surface"], BLACK, 0.06)
        knob = mix(WHITE, active, 0.02)
    else:
        control_active = mix(rgb["control"], BLACK, 0.16)
        # Row hover lifts the sunken surface toward bg (stays darker than bg, so
        # light text keeps at least the bg contrast).
        hover_bg = mix(rgb["surface"], rgb["bg"], 0.40)
        knob = mix((250, 250, 252), active, 0.03)
    control_disabled = mix(rgb["control"], rgb["bg"], 0.55)
    field_disabled = mix(rgb["field"], rgb["bg"], 0.50)
    border_disabled = readable(mix(border, rgb["bg"], 0.50), base_grounds, 1.5)
    scrollbar = readable(border_strong, base_grounds, STRONG_BORDER_MIN)
    scrollbar_hover = readable(accent_text, base_grounds, 3.2, toward=tone)

    return {
        "blend": blend,
        "light_mode": light_mode,
        "direction": direction,
        "rgb": rgb,
        "raw_main": raw_main,
        "nudged": nudged,
        "kde_main": kde,
        "alphas": alphas,
        "base_grounds": base_grounds,
        "tone": tone,
        "accent": accent,
        "on_accent": on_accent,
        "accent_hover": accent_hover,
        "accent_active": accent_active,
        "accent_text": accent_text,
        "focus": focus,
        "error_bg": error_bg,
        "on_error": on_error,
        "error_bg_hover": error_bg_hover,
        "error": error,
        "warning_bg": warning_bg,
        "on_warning": on_warning,
        "warning_bg_hover": warning_bg_hover,
        "warning": warning,
        "success_bg": success_bg,
        "on_success": on_success,
        "success_bg_hover": success_bg_hover,
        "success": success,
        "accent_soft": accent_soft,
        "accent_soft_amount": accent_soft_amount,
        "error_soft": error_soft,
        "error_soft_amount": error_soft_amount,
        "warning_soft": warning_soft,
        "warning_soft_amount": warning_soft_amount,
        "success_soft": success_soft,
        "success_soft_amount": success_soft_amount,
        "text": text,
        "text_dim": text_dim,
        "text_disabled": text_disabled,
        "link": link,
        "link_hover": link_hover,
        "link_visited": link_visited,
        "border": border,
        "border_strong": border_strong,
        "window_border": window_border,
        "field_border": field_border,
        "separator": separator,
        "control_hover": control_hover,
        "control_active": control_active,
        "control_disabled": control_disabled,
        "field_disabled": field_disabled,
        "hover_bg": hover_bg,
        "border_disabled": border_disabled,
        "scrollbar": scrollbar,
        "scrollbar_hover": scrollbar_hover,
        "knob": knob,
    }


def _finite_float(value):
    try:
        number = float(value)
    except (TypeError, ValueError, OverflowError):
        return None
    return number if math.isfinite(number) else None


def build_palette(active, inactive=None, lightness=0.0, glass=True, radius=8, inactive_radius=None):
    active = clamp_rgb(active)
    inactive = clamp_rgb(inactive if inactive is not None else active)
    level = _finite_float(lightness)
    if level is None:
        level = 0.0
    lightness = max(0.0, min(100.0, level))
    rad = _finite_float(radius)
    radius = int(max(0, min(32, round(rad if rad is not None else 8))))
    if inactive_radius is None:
        inactive_radius = radius
    irad = _finite_float(inactive_radius)
    inactive_radius = int(max(0, min(32, round(irad if irad is not None else radius))))

    core = _build_core(active, lightness, glass)
    rgb = core["rgb"]
    alphas = core["alphas"]

    p = {}
    for key in SURFACE_KEYS:
        p[key] = css_color(rgb[key], alphas[key])
    p["control_hover"] = css_color(core["control_hover"], alphas["control"])
    p["control_active"] = css_color(core["control_active"], alphas["control"])
    p["control_disabled"] = css_color(core["control_disabled"], alphas["control"])
    p["field_disabled"] = css_color(core["field_disabled"], alphas["field"])
    p["hover_bg"] = css_color(core["hover_bg"], alphas["surface"])
    p["border_disabled"] = rgb_hex(core["border_disabled"])

    for key in ("text", "text_dim", "text_disabled", "on_accent", "on_error", "on_warning", "on_success"):
        p[key] = rgb_hex(core[key])
    for key in ("accent", "accent_hover", "accent_active", "accent_text", "focus",
                "link", "link_hover", "link_visited"):
        p[key] = rgb_hex(core[key])

    if glass:
        p["accent_soft"] = css_color(core["accent"], core["accent_soft_amount"])
        p["error_soft"] = css_color(core["error_bg"], core["error_soft_amount"])
        p["warning_soft"] = css_color(core["warning_bg"], core["warning_soft_amount"])
        p["success_soft"] = css_color(core["success_bg"], core["success_soft_amount"])
    else:
        p["accent_soft"] = rgb_hex(core["accent_soft"])
        p["error_soft"] = rgb_hex(core["error_soft"])
        p["warning_soft"] = rgb_hex(core["warning_soft"])
        p["success_soft"] = rgb_hex(core["success_soft"])

    for key in ("error_bg", "error_bg_hover", "error", "warning_bg", "warning_bg_hover", "warning",
                "success_bg", "success_bg_hover", "success", "border", "border_strong",
                "window_border", "field_border", "separator", "scrollbar", "scrollbar_hover"):
        p[key] = rgb_hex(core[key])

    p["selection_bg"] = p["accent"]
    p["selection_fg"] = p["on_accent"]
    p["switch_knob"] = rgb_hex(core["knob"])
    p["slider_knob"] = rgb_hex(core["knob"])

    # Radii.
    p["radius"] = str(radius)
    p["inactive_radius"] = str(inactive_radius)
    r_inner = max(0, radius - 2) if radius > 0 else 0
    ri_inner = max(0, inactive_radius - 2) if inactive_radius > 0 else 0
    p["radius_inner"] = str(r_inner)
    p["inactive_radius_inner"] = str(ri_inner)
    p["radius_pop"] = str(radius + 2 if radius > 0 else 0)
    p["inactive_radius_pop"] = str(inactive_radius + 2 if inactive_radius > 0 else 0)

    meta = {
        "active": list(active),
        "inactive": list(inactive),
        "lightness": round(lightness, 3),
        "glass": bool(glass),
        "radius": radius,
        "inactive_radius": inactive_radius,
        "mode": "light" if core["light_mode"] else "dark",
        "prefer_dark": not core["light_mode"],
        "blend": round(core["blend"], 4),
        "_rgb": rgb,
        "_alphas": alphas,
        "_text_rgb": core["text"],
        "_accent_rgb": core["accent"],
        "_grounds": core["base_grounds"] + [core["accent_soft"], core["error_soft"],
                                             core["warning_soft"], core["success_soft"]],
        "_base_grounds": core["base_grounds"],
        "_kde_main": core["kde_main"],
        "_raw_main": core["raw_main"],
        "_nudged": core["nudged"],
    }
    p["_meta"] = meta
    return p


def palette_report(p):
    """Clean JSON-friendly palette report for --print-palette and tests."""
    meta = p["_meta"]
    report = {key: value for key, value in p.items() if not key.startswith("_")}
    rgb = meta["_rgb"]
    text = meta["_text_rgb"]
    accent = meta["_accent_rgb"]
    grounds = meta["_grounds"]
    surfaces = [rgb[k] for k in SURFACE_KEYS]
    report["meta"] = {
        "mode": meta["mode"],
        "prefer_dark": meta["prefer_dark"],
        "glass": meta["glass"],
        "lightness": meta["lightness"],
        "radius": meta["radius"],
        "inactive_radius": meta["inactive_radius"],
        "blend": meta.get("blend"),
        "active": meta["active"],
        "inactive": meta["inactive"],
        "nudged_main_layers": {
            key: {"from": rgb_hex(old), "to": rgb_hex(new)}
            for key, (old, new) in meta["_nudged"].items()
        },
    }
    report["opaque"] = {key: rgb_hex(value) for key, value in rgb.items()}
    report["alpha"] = dict(meta["_alphas"])
    report["kde"] = {
        "window": rgb_hex(meta["_kde_main"]["window_normal"]),
        "header": rgb_hex(meta["_kde_main"]["header_normal"]),
        "window_alternate": rgb_hex(meta["_kde_main"]["window_alternate"]),
        "gtk": {
            "bg": rgb_hex(rgb["bg"]),
            "header": rgb_hex(rgb["header"]),
            "sidebar": rgb_hex(rgb["sidebar"]),
        },
    }

    def cmin(fg, pool):
        return round(min(contrast_ratio(fg, g) for g in pool), 2)

    report["contrast"] = {
        "text_min_on_surfaces": cmin(text, surfaces),
        "text_min_on_bg": round(contrast_ratio(text, rgb["bg"]), 2),
        "text_min_on_header": round(contrast_ratio(text, rgb["header"]), 2),
        "text_min_on_any_ground": cmin(text, grounds),
        "dim_min_on_surfaces": cmin(json_hex_to_rgb(p["text_dim"]), surfaces),
        "disabled_min_on_surfaces": cmin(json_hex_to_rgb(p["text_disabled"]), surfaces),
        "link_min_on_surfaces": cmin(json_hex_to_rgb(p["link"]), surfaces),
        "accent_ink_on_accent": round(contrast_ratio(accent, json_hex_to_rgb(p["on_accent"])), 2),
        "accent_on_surfaces_min": cmin(accent, surfaces),
        "error_ink_on_error": round(contrast_ratio(json_hex_to_rgb(p["error_bg"]), json_hex_to_rgb(p["on_error"])), 2),
        "warning_ink_on_warning": round(contrast_ratio(json_hex_to_rgb(p["warning_bg"]), json_hex_to_rgb(p["on_warning"])), 2),
        "success_ink_on_success": round(contrast_ratio(json_hex_to_rgb(p["success_bg"]), json_hex_to_rgb(p["on_success"])), 2),
        "border_on_surfaces_min": cmin(json_hex_to_rgb(p["border"]), surfaces),
        "strong_border_on_surfaces_min": cmin(json_hex_to_rgb(p["border_strong"]), surfaces),
        "field_border_min": cmin(json_hex_to_rgb(p["field_border"]), [rgb["field"], rgb["bg"], rgb["surface"], rgb["card"], rgb["header"]]),
        "separator_on_surfaces_min": cmin(json_hex_to_rgb(p["separator"]), surfaces),
        "fill_vs_bg": {key: round(contrast_ratio(rgb[key], rgb["bg"]), 2)
                       for key in ("surface", "field", "card", "control", "raised", "popover", "menu", "tooltip")},
    }
    return report


def json_hex_to_rgb(value):
    value = value.lstrip("#")
    return tuple(int(value[i:i + 2], 16) for i in (0, 2, 4))


# ---------------------------------------------------------------------------
# CSS templates
# ---------------------------------------------------------------------------


def preamble_css(p):
    define_names = [
        ("theme_bg_color", "bg"),
        ("theme_fg_color", "text"),
        ("theme_base_color", "field"),
        ("theme_text_color", "text"),
        ("theme_selected_bg_color", "accent"),
        ("theme_selected_fg_color", "on_accent"),
        ("theme_unfocused_bg_color", "bg"),
        ("theme_unfocused_fg_color", "text"),
        ("theme_unfocused_base_color", "field"),
        ("theme_unfocused_text_color", "text"),
        ("theme_unfocused_selected_bg_color", "accent"),
        ("theme_unfocused_selected_fg_color", "on_accent"),
        ("insensitive_bg_color", "control_disabled"),
        ("insensitive_fg_color", "text_disabled"),
        ("insensitive_base_color", "field_disabled"),
        ("insensitive_text_color", "text_disabled"),
        ("borders", "border"),
        ("unfocused_borders", "border"),
        ("warning_color", "warning"),
        ("error_color", "error"),
        ("success_color", "success"),
        ("link_color", "link"),
        ("link_visited_color", "link_visited"),
        ("content_view_bg", "field"),
        ("accent_color", "accent_text"),
        ("accent_bg_color", "accent"),
        ("accent_fg_color", "on_accent"),
        ("window_bg_color", "bg"),
        ("window_fg_color", "text"),
        ("view_bg_color", "field"),
        ("view_fg_color", "text"),
        ("headerbar_bg_color", "header"),
        ("headerbar_fg_color", "text"),
        ("headerbar_border_color", "border"),
        ("headerbar_backdrop_color", "header"),
        ("popover_bg_color", "popover"),
        ("popover_fg_color", "text"),
        ("card_bg_color", "card"),
        ("card_fg_color", "text"),
        ("dialog_bg_color", "bg"),
        ("dialog_fg_color", "text"),
        ("sidebar_bg_color", "sidebar"),
        ("sidebar_fg_color", "text"),
        ("tooltip_bg_color", "tooltip"),
        ("tooltip_fg_color", "text"),
        ("destructive_bg_color", "error_bg"),
        ("destructive_fg_color", "on_error"),
        ("klass_accent", "accent"),
        ("klass_accent_hover", "accent_hover"),
        ("klass_accent_text", "accent_text"),
        ("klass_focus", "focus"),
        ("klass_text", "text"),
        ("klass_text_dim", "text_dim"),
        ("klass_border", "border"),
    ]
    lines = [GENERATED_HEADER]
    for name, key in define_names:
        lines.append("@define-color %s %s;" % (name, p[key]))
    return "\n".join(lines) + "\n"


SHARED_WIDGETS = string.Template(r"""
/* =====================================================================
 * Klass layer: shared GTK3/GTK4 widget styling
 * This layer is appended after the optional structural base (which carries no
 * colours, borders, radii or images), so every visual property comes from here.
 * ===================================================================== */

* {
  -gtk-secondary-caret-color: ${accent};
}

/* ---- text, labels, selection ------------------------------------- */
.background, window, dialog, messagedialog, .dialog, .main-background {
  color: ${text};
}
label.separator { color: ${text_dim}; }
label:disabled, label.dim-label, .dim-label, label.subtitle, .subtitle, row label.subtitle { color: ${text_dim}; }
label:disabled, .dim-label:disabled, label.subtitle:disabled { color: ${text_disabled}; }
label.error, .error label { color: ${error}; }
label.warning, .warning label { color: ${warning}; }
label.success, .success label { color: ${success}; }
label.osd { background-color: ${popover}; color: ${text}; border-radius: ${radius_inner}px; }
link, label link, button.link > label { color: ${link}; }
link:hover, link:visited:hover { color: ${link_hover}; }
link:visited { color: ${link_visited}; }
selection {
  background-color: ${accent};
  color: ${on_accent};
}
row:selected label, row:selected image, .view:selected label, .view:selected image,
iconview:selected label, flowboxchild:selected label, gridview > child:selected label,
treeview.view:selected label, calendar > grid > label:selected {
  color: ${on_accent};
}
row:selected:disabled label, .view:selected:disabled label { color: ${on_accent}; }

/* ---- views, lists, rows ------------------------------------------ */
.view, iconview, textview, textview text, treeview.view, gridview, listview, columnview {
  background-color: ${field};
  color: ${text};
}
.view:disabled, textview:disabled, textview text:disabled, iconview:disabled, treeview.view:disabled {
  color: ${text_disabled};
  background-color: ${field_disabled};
}
textview border {
  background-color: ${surface};
  color: ${text_dim};
  border-color: ${separator};
}
.view:selected, iconview:selected, treeview.view:selected, row:selected,
list > row:selected, listview > row:selected, columnview > row:selected,
flowbox > flowboxchild:selected, flowboxchild:selected, gridview > child:selected,
calendar:selected, calendar > grid > label:selected, calendar > grid > label.day-number:selected {
  background-color: ${accent};
  color: ${on_accent};
}
row:selected:hover, list > row:selected:hover, listview > row:selected:hover, flowbox > flowboxchild:selected:hover {
  background-color: ${accent_hover};
  color: ${on_accent};
}
row:selected:disabled, .view:selected:disabled { color: ${on_accent}; }
list, listview, columnview, gridview {
  background-color: ${surface};
  color: ${text};
}
list > row, listview > row, columnview > row, gridview > child, flowbox > flowboxchild, row {
  background-color: transparent;
  color: ${text};
}
row:hover, row.activatable:hover, list > row:hover, listview > row:hover, columnview > row:hover,
gridview > child:hover, flowbox > flowboxchild:hover, row.activatable:focus {
  background-color: ${hover_bg};
}
row.activatable:active { background-color: ${control_active}; }
list > row + row, listview > row + row, columnview > row + row {
  border-top: 1px solid ${separator};
}
list.frame, frame > list, .frame { border-color: ${border}; }

/* ---- buttons ------------------------------------------------------ */
button {
  min-height: 24px;
  padding: 4px 12px;
  border-radius: ${radius_inner}px;
  background-color: ${control};
  background-image: none;
  color: ${text};
  border: 1px solid ${border};
  box-shadow: none;
  text-shadow: none;
  -gtk-icon-shadow: none;
  transition: background-color 120ms ease-out, border-color 120ms ease-out, box-shadow 120ms ease-out, color 120ms ease-out;
}
button:hover { background-color: ${control_hover}; border-color: ${border_strong}; color: ${text}; }
button:active, button:checked { background-color: ${accent_soft}; border-color: ${accent}; color: ${text}; }
button:active { background-color: ${control_active}; border-color: ${accent}; }
button:checked:hover { background-color: ${accent_soft}; border-color: ${accent_hover}; color: ${text}; }
button:disabled { background-color: ${control_disabled}; border-color: ${border_disabled}; color: ${text_disabled}; }
button label, button:disabled label { color: inherit; }
button.image-button { padding: 5px; min-width: 24px; min-height: 24px; }
button.text-button { padding: 5px 14px; }
button.circular, button.image-button.circular { min-width: 28px; min-height: 28px; padding: 4px; border-radius: 9999px; }
button.flat, button.text-button.flat {
  background-color: transparent;
  border-color: transparent;
  box-shadow: none;
  color: ${text};
}
button.flat:hover { background-color: ${hover_bg}; border-color: ${border}; color: ${text}; }
button.flat:active, button.flat:checked { background-color: ${control_active}; border-color: ${border}; color: ${text}; }
button.flat:checked { background-color: ${accent_soft}; border-color: ${accent}; }
button.flat:disabled { background-color: transparent; border-color: transparent; color: ${text_disabled}; }
button.link { background-color: transparent; border-color: transparent; box-shadow: none; padding: 0 2px; min-height: 0; color: ${link}; }
button.link:hover { color: ${link_hover}; background-color: transparent; border-color: transparent; }
button.link:disabled { color: ${text_disabled}; }
button.suggested-action {
  background-color: ${accent};
  border-color: ${accent};
  color: ${on_accent};
}
button.suggested-action:hover { background-color: ${accent_hover}; border-color: ${accent_hover}; color: ${on_accent}; }
button.suggested-action:active { background-color: ${accent_active}; border-color: ${accent_active}; color: ${on_accent}; }
button.suggested-action:checked { background-color: ${accent_active}; border-color: ${accent}; color: ${on_accent}; }
button.suggested-action:disabled { background-color: ${control_disabled}; border-color: ${border_disabled}; color: ${text_disabled}; }
button.suggested-action.flat { background-color: transparent; border-color: transparent; color: ${accent_text}; }
button.suggested-action.flat:hover { background-color: ${accent_soft}; border-color: ${accent}; color: ${text}; }
button.suggested-action:focus { outline-color: ${on_accent}; }
button.destructive-action {
  background-color: ${error_bg};
  border-color: ${error_bg};
  color: ${on_error};
}
button.destructive-action:hover { background-color: ${error_bg_hover}; border-color: ${error_bg_hover}; color: ${on_error}; }
button.destructive-action:active { background-color: ${error_bg}; border-color: ${error_bg}; color: ${on_error}; }
button.destructive-action:disabled { background-color: ${control_disabled}; border-color: ${border_disabled}; color: ${text_disabled}; }
button.destructive-action.flat { background-color: transparent; border-color: transparent; color: ${error}; }
button.destructive-action.flat:hover { background-color: ${error_soft}; border-color: ${error_bg}; color: ${text}; }
button.destructive-action:focus { outline-color: ${on_error}; }
button.circular.flat { border-radius: 9999px; }

/* keyboard focus ring (visible, high contrast) */
*:focus {
  outline-color: ${focus};
  outline-style: solid;
  outline-width: 2px;
  outline-offset: -2px;
}

/* linked groups keep a single rounded outline */
.linked:not(.vertical) > button:not(:first-child),
.linked:not(.vertical) > entry:not(:first-child),
.linked:not(.vertical) > combobox:not(:first-child) > box > button.combo {
  border-top-left-radius: 0;
  border-bottom-left-radius: 0;
  margin-left: -1px;
}
.linked:not(.vertical) > button:not(:last-child),
.linked:not(.vertical) > entry:not(:last-child),
.linked:not(.vertical) > combobox:not(:last-child) > box > button.combo {
  border-top-right-radius: 0;
  border-bottom-right-radius: 0;
}
.linked.vertical > button:not(:first-child),
.linked.vertical > entry:not(:first-child) {
  border-top-left-radius: 0;
  border-top-right-radius: 0;
  margin-top: -1px;
}
.linked.vertical > button:not(:last-child),
.linked.vertical > entry:not(:last-child) {
  border-bottom-left-radius: 0;
  border-bottom-right-radius: 0;
}

/* ---- entries, spin buttons, combo boxes -------------------------- */
entry {
  min-height: 26px;
  padding: 4px 9px;
  border-radius: ${radius_inner}px;
  background-color: ${field};
  background-image: none;
  color: ${text};
  border: 1px solid ${field_border};
  box-shadow: none;
  caret-color: ${text};
  -gtk-icon-shadow: none;
  transition: border-color 120ms ease-out, box-shadow 120ms ease-out;
}
entry:hover { border-color: ${border_strong}; }
entry:focus, entry:focus-within {
  border-color: ${accent};
  box-shadow: inset 0 0 0 1px ${accent};
  outline-color: transparent;
}
entry:disabled { background-color: ${field_disabled}; color: ${text_disabled}; border-color: ${border_disabled}; box-shadow: none; }
entry image { color: ${text_dim}; }
entry image:hover, entry image:active { color: ${text}; }
entry image:disabled { color: ${text_disabled}; }
entry selection { background-color: ${accent}; color: ${on_accent}; }
entry.error { border-color: ${error_bg}; box-shadow: inset 0 0 0 1px ${error_bg}; }
entry.warning { border-color: ${warning_bg}; box-shadow: inset 0 0 0 1px ${warning_bg}; }
entry.error:focus, entry.warning:focus { border-color: ${accent}; box-shadow: inset 0 0 0 1px ${accent}; }
entry progress { background-color: ${accent}; color: ${on_accent}; border-radius: ${radius_inner}px; }
entry > text > placeholder, entry placeholder { color: ${text_dim}; }

spinbutton {
  background-color: ${field};
  color: ${text};
  border: 1px solid ${field_border};
  border-radius: ${radius_inner}px;
  padding: 0;
  box-shadow: none;
}
spinbutton:focus, spinbutton:focus-within { border-color: ${accent}; box-shadow: inset 0 0 0 1px ${accent}; }
spinbutton:disabled { background-color: ${field_disabled}; color: ${text_disabled}; border-color: ${border_disabled}; }
spinbutton entry, spinbutton > text, spinbutton text {
  border: none;
  background-color: transparent;
  box-shadow: none;
  border-radius: 0;
  padding-left: 8px;
  padding-right: 8px;
}
spinbutton button {
  border: none;
  background-color: transparent;
  box-shadow: none;
  border-radius: 0;
  padding: 0 6px;
  min-width: 22px;
  min-height: 22px;
  color: ${text_dim};
}
spinbutton button:hover { background-color: ${control_hover}; color: ${text}; }
spinbutton button:disabled { color: ${text_disabled}; }
spinbutton button image { color: inherit; }

combobox arrow, dropdown arrow { min-width: 16px; min-height: 16px; color: ${text_dim}; }
combobox arrow:disabled, dropdown arrow:disabled { color: ${text_disabled}; }
combobox button.combo, dropdown > button { padding: 4px 10px; }
combobox popup, dropdown popover { background-color: ${popover}; }

/* ---- notebook / tabs --------------------------------------------- */
notebook {
  background-color: ${surface};
  color: ${text};
  border: 1px solid ${border};
  border-radius: ${radius}px;
}
notebook.frame, notebook > frame { border: none; }
notebook > header {
  background-color: ${header};
  color: ${text};
  border: 1px solid ${separator};
  box-shadow: none;
  padding: 0;
}
notebook > header.top { border-bottom: 1px solid ${separator}; border-radius: ${radius}px ${radius}px 0 0; }
notebook > header.bottom { border-top: 1px solid ${separator}; border-radius: 0 0 ${radius}px ${radius}px; }
notebook > header.left { border-right: 1px solid ${separator}; border-radius: ${radius}px 0 0 ${radius}px; }
notebook > header.right { border-left: 1px solid ${separator}; border-radius: 0 ${radius}px ${radius}px 0; }
notebook > header > tabs > tab {
  min-height: 20px;
  padding: 6px 14px;
  background-color: transparent;
  background-image: none;
  color: ${text_dim};
  border: none;
  border-radius: ${radius_inner}px ${radius_inner}px 0 0;
  box-shadow: none;
  text-shadow: none;
}
notebook > header > tabs > tab:hover { background-color: ${hover_bg}; color: ${text}; }
notebook > header > tabs > tab:checked {
  background-color: ${surface};
  color: ${text};
  box-shadow: inset 0 -2px 0 0 ${accent};
}
notebook > header > tabs > tab:disabled { color: ${text_disabled}; }
notebook > header > tabs > tab label { color: inherit; }
notebook > header > tabs > arrow { min-width: 20px; min-height: 20px; padding: 2px; color: ${text_dim}; border: none; background: transparent; }
notebook > header > tabs > arrow:hover { color: ${text}; background-color: ${control_hover}; }
notebook > header > tabs > arrow:disabled { color: ${text_disabled}; }
notebook > stack:not(:only-child) { background-color: ${surface}; }

/* ---- check buttons, radio buttons -------------------------------- */
checkbutton, radiobutton { outline: none; }
check, radio {
  min-width: 16px;
  min-height: 16px;
  margin: 0 4px;
  padding: 0;
  background-color: ${field};
  background-image: none;
  color: ${text};
  border: 1px solid ${field_border};
  box-shadow: none;
  -gtk-icon-source: none;
  transition: background-color 120ms ease-out, border-color 120ms ease-out;
}
check { border-radius: 4px; }
radio { border-radius: 9999px; }
check:hover, radio:hover { border-color: ${accent}; background-color: ${control_hover}; }
check:active, radio:active { border-color: ${accent}; background-color: ${control_active}; }
check:checked, radio:checked {
  background-color: ${accent};
  border-color: ${accent};
  color: ${on_accent};
  -gtk-icon-source: -gtk-icontheme("object-select-symbolic");
  background-image: none;
}
radio:checked {
  -gtk-icon-source: none;
  background-image: radial-gradient(circle at center, ${on_accent} 0%, ${on_accent} 26%, transparent 32%);
}
check:indeterminate, radio:indeterminate {
  background-color: ${accent};
  border-color: ${accent};
  color: ${on_accent};
  -gtk-icon-source: none;
  background-image: linear-gradient(to right, transparent 22%, ${on_accent} 22%, ${on_accent} 78%, transparent 78%);
  background-repeat: no-repeat;
  background-size: 100% 2px;
  background-position: center;
}
check:checked:hover, check:indeterminate:hover, radio:checked:hover, radio:indeterminate:hover { background-color: ${accent_hover}; border-color: ${accent_hover}; color: ${on_accent}; }
check:checked:disabled, check:indeterminate:disabled, radio:checked:disabled, radio:indeterminate:disabled {
  background-color: ${control_disabled};
  border-color: ${border_disabled};
  color: ${text_disabled};
  background-image: none;
}
check:disabled, radio:disabled { background-color: ${control_disabled}; border-color: ${border_disabled}; color: ${text_disabled}; }
checkbutton label, radiobutton label { color: ${text}; }
checkbutton:disabled label, radiobutton:disabled label { color: ${text_disabled}; }
popover checkbutton label, popover radiobutton label, modelbutton label { color: inherit; }
modelbutton check, modelbutton radio, menu menuitem check, menu menuitem radio { min-width: 14px; min-height: 14px; margin: 0 4px; }

/* ---- switches ----------------------------------------------------- */
switch {
  min-width: 40px;
  min-height: 22px;
  margin: 0 4px;
  padding: 0;
  border-radius: 9999px;
  border: 1px solid ${border_strong};
  background-color: ${control_active};
  background-image: none;
  box-shadow: none;
  color: transparent;
  font-size: 0;
  transition: background-color 140ms ease-out, border-color 140ms ease-out;
}
switch:hover { border-color: ${accent}; }
switch:checked { background-color: ${accent}; border-color: ${accent}; color: transparent; }
switch:checked:hover { background-color: ${accent_hover}; border-color: ${accent_hover}; }
switch:disabled { background-color: ${control_disabled}; border-color: ${border_disabled}; }
switch slider {
  min-width: 16px;
  min-height: 16px;
  margin: 2px;
  padding: 0;
  border-radius: 9999px;
  border: 1px solid ${border_strong};
  background-color: ${switch_knob};
  background-image: none;
  box-shadow: 0 1px 2px rgba(0, 0, 0, 0.28);
  color: transparent;
}
switch:checked slider { border-color: ${accent_active}; }
switch:disabled slider { background-color: ${control_disabled}; border-color: ${border_disabled}; box-shadow: none; }
switch image { color: transparent; -gtk-icon-transform: scale(0); }

/* ---- sliders / scales -------------------------------------------- */
scale { min-height: 20px; min-width: 20px; padding: 8px 10px; }
scale trough {
  min-height: 5px;
  min-width: 5px;
  margin: 0;
  padding: 0;
  border-radius: 9999px;
  border: 1px solid ${separator};
  background-color: ${control_active};
  background-image: none;
  box-shadow: none;
}
scale highlight, scale fill {
  border-radius: 9999px;
  border: 1px solid ${accent};
  background-color: ${accent};
  background-image: none;
  box-shadow: none;
}
scale slider {
  min-width: 18px;
  min-height: 18px;
  margin: -7px;
  padding: 0;
  border-radius: 9999px;
  border: 2px solid ${accent};
  background-color: ${slider_knob};
  background-image: none;
  box-shadow: 0 1px 3px rgba(0, 0, 0, 0.30);
}
scale slider:hover { background-color: ${accent_soft}; border-color: ${accent_hover}; }
scale slider:active { background-color: ${accent}; border-color: ${accent}; }
scale slider:disabled { background-color: ${control_disabled}; border-color: ${text_disabled}; box-shadow: none; }
scale:disabled highlight, scale:disabled fill { background-color: ${text_disabled}; border-color: ${text_disabled}; }
scale:disabled trough { border-color: ${border_disabled}; }
scale marks, scale value, scale mark indicator { color: ${text_dim}; }
scale value { color: ${text}; }

/* ---- progress bars, level bars ----------------------------------- */
progressbar { color: ${text}; }
progressbar trough {
  min-height: 8px;
  padding: 0;
  border-radius: 9999px;
  border: 1px solid ${separator};
  background-color: ${control_active};
  background-image: none;
  box-shadow: none;
}
progressbar progress {
  min-height: 8px;
  border-radius: 9999px;
  border: none;
  background-color: ${accent};
  background-image: none;
}
progressbar text { color: ${text_dim}; }
spinner { color: ${accent_text}; opacity: 1; }
levelbar trough { padding: 0; border: none; background-color: transparent; box-shadow: none; }
levelbar block, levelbar block.filled { border-radius: 3px; border: 1px solid ${accent}; background-color: ${accent}; background-image: none; }
levelbar block.empty { border-radius: 3px; border: 1px solid ${separator}; background-color: ${control_active}; }
levelbar block.high { border-color: ${accent}; background-color: ${accent}; }
levelbar block.low { border-color: ${warning_bg}; background-color: ${warning_bg}; }
levelbar block.full { border-color: ${success_bg}; background-color: ${success_bg}; }

/* ---- scrollbars --------------------------------------------------- */
scrollbar {
  background-color: transparent;
  border: none;
  box-shadow: none;
  padding: 2px;
  transition: background-color 120ms ease-out;
}
scrollbar.horizontal { min-height: 10px; }
scrollbar.vertical { min-width: 10px; }
scrollbar.top { border-bottom: 1px solid ${separator}; }
scrollbar.bottom { border-top: 1px solid ${separator}; }
scrollbar.left { border-right: 1px solid ${separator}; }
scrollbar.right { border-left: 1px solid ${separator}; }
scrollbar slider {
  min-width: 6px;
  min-height: 6px;
  margin: 2px;
  border: none;
  border-radius: 9999px;
  background-color: ${scrollbar};
  background-image: none;
  box-shadow: none;
}
scrollbar slider:hover { background-color: ${scrollbar_hover}; }
scrollbar slider:active { background-color: ${accent}; }
scrollbar slider:disabled { background-color: ${border_disabled}; }
scrollbar.overlay-indicator:not(.dragging):not(.hovering) { border-color: transparent; background-color: transparent; }
scrollbar.overlay-indicator:not(.dragging):not(.hovering) slider { min-width: 4px; min-height: 4px; background-color: ${scrollbar}; }
scrollbar.overlay-indicator.dragging, scrollbar.overlay-indicator.hovering { background-color: ${card}; }
scrollbar button { min-width: 14px; min-height: 14px; border: none; background: transparent; color: ${text_dim}; }
scrollbar button:hover { background-color: ${control_hover}; color: ${text}; }

/* ---- separators, frames, panes ----------------------------------- */
separator {
  min-width: 1px;
  min-height: 1px;
  background-color: ${separator};
  background-image: none;
  border: none;
}
frame > border, .frame, frame {
  border: 1px solid ${border};
  border-radius: ${radius_inner}px;
  box-shadow: none;
}
frame > label { color: ${text_dim}; }
paned > separator {
  min-width: 1px;
  min-height: 1px;
  background-color: ${separator};
  background-image: none;
  border: none;
}

/* ---- cards, infobars, OSD, notifications ------------------------- */
.card, infobar, .infobar {
  background-color: ${card};
  color: ${text};
  border: 1px solid ${border};
  border-radius: ${radius_inner}px;
  box-shadow: none;
}
infobar.info, infobar.question, .infobar.info, .infobar.question {
  background-color: ${accent_soft};
  border-color: ${accent};
  color: ${text};
}
infobar.warning, .infobar.warning { background-color: ${warning_soft}; border-color: ${warning_bg}; color: ${text}; }
infobar.error, .infobar.error { background-color: ${error_soft}; border-color: ${error_bg}; color: ${text}; }
infobar label, .infobar label { color: inherit; }
.app-notification, .floating-bar, .osd, .osd.background, toast, .toast {
  background-color: ${popover};
  color: ${text};
  border: 1px solid ${border};
  border-radius: ${radius_pop}px;
  box-shadow: 0 6px 20px rgba(0, 0, 0, 0.32);
}
button.osd {
  background-color: ${control};
  color: ${text};
  border: 1px solid ${border};
  box-shadow: none;
}
button.osd:hover { background-color: ${control_hover}; border-color: ${border_strong}; }
button.osd:disabled { background-color: ${control_disabled}; color: ${text_disabled}; }

/* ---- toolbars, sidebars, status bars ----------------------------- */
.sidebar, stacksidebar, placessidebar, .navigation-sidebar {
  background-color: ${sidebar};
  color: ${text};
  border: none;
}
.sidebar row, stacksidebar row, placessidebar row, .navigation-sidebar row {
  padding: 6px 10px;
  border-radius: ${radius_inner}px;
  background-color: transparent;
  color: ${text};
}
.sidebar row:hover, stacksidebar row:hover, placessidebar row:hover, .navigation-sidebar row:hover {
  background-color: ${hover_bg};
}
.sidebar row:selected, stacksidebar row:selected, placessidebar row:selected, .navigation-sidebar row:selected {
  background-color: ${accent};
  color: ${on_accent};
}
.sidebar row:selected label, stacksidebar row:selected label, placessidebar row:selected label, .navigation-sidebar row:selected label {
  color: ${on_accent};
}
.sidebar row button, placessidebar row button { background-color: transparent; border-color: transparent; }
placessidebar row image { color: ${text_dim}; }
placessidebar row:selected image { color: ${on_accent}; }
statusbar { padding: 4px 8px; color: ${text_dim}; }
statusbar frame > border { border: none; }

/* ---- tree views / column views ----------------------------------- */
treeview.view header button {
  background-color: ${header};
  color: ${text};
  border: 1px solid ${separator};
  border-radius: 0;
  padding: 6px 8px;
  min-height: 20px;
  box-shadow: none;
}
treeview.view header button:hover { background-color: ${control_hover}; color: ${text}; }
treeview.view header button:active { background-color: ${control_active}; }
treeview.view header button:last-child { border-right: none; }
columnview > header > button, columnview > header > box > button, columnview > header > box > box > button {
  background-color: ${header};
  color: ${text};
  border: 1px solid ${separator};
  border-radius: 0;
  padding: 6px 8px;
  min-height: 20px;
  box-shadow: none;
}
columnview > header > button:hover { background-color: ${control_hover}; color: ${text}; }

/* ---- calendars, expanders, misc ---------------------------------- */
calendar {
  background-color: ${surface};
  color: ${text};
  border: 1px solid ${border};
  border-radius: ${radius_inner}px;
  padding: 4px;
}
calendar.header { border-bottom: 1px solid ${separator}; }
calendar.button { color: ${text_dim}; background: transparent; border: none; }
calendar.button:hover { color: ${text}; background-color: ${hover_bg}; }
calendar.highlight { color: ${accent_text}; }
calendar:indeterminate { color: ${text_dim}; }
expander arrow { color: ${text_dim}; min-width: 16px; min-height: 16px; }
expander title > arrow:hover { color: ${text}; }
tooltip, tooltip.background, tooltip.background.csd {
  background-color: ${tooltip};
  color: ${text};
  border: 1px solid ${border};
  border-radius: ${radius_inner}px;
  box-shadow: 0 4px 12px rgba(0, 0, 0, 0.28);
  padding: 2px;
}
tooltip decoration { background-color: transparent; box-shadow: none; border: none; }
tooltip label, tooltip * { color: ${text}; }
tooltip label:disabled { color: ${text_dim}; }
""")

GTK3_SPECIFIC = string.Template(r"""
/* =====================================================================
 * GTK3 specific: windows, titlebars, menus, popovers
 * ===================================================================== */

* {
  -gtk-outline-radius: ${radius_inner}px;
}

/* ---- windows and decorations ------------------------------------- */
window.background, window, .background, dialog.background, messagedialog.background,
.main-background, .content-view, .solid-csd, .dialog-action-area, messagedialog.csd.background {
  background-color: ${bg};
  color: ${text};
}
window.background.csd, window.csd, .csd.background {
  border-radius: ${radius}px;
}
window.maximized, window.fullscreen, window.tiled, window.tiled-top, window.tiled-right,
window.tiled-bottom, window.tiled-left, window.background.csd.maximized, window.background.csd.fullscreen,
window.background.csd.tiled, window.background.csd.tiled-top, window.background.csd.tiled-right,
window.background.csd.tiled-bottom, window.background.csd.tiled-left, .maximized.background, .fullscreen.background,
.tiled.background {
  border-radius: 0;
}
window.solid-csd {
  background-color: ${bg};
  border: 1px solid ${window_border};
  border-radius: 0;
  padding: 0;
}
decoration {
  border-radius: ${radius}px;
  border: 1px solid ${window_border};
  box-shadow: 0 1px 3px rgba(0, 0, 0, 0.24), 0 12px 32px rgba(0, 0, 0, 0.30);
  margin: 8px;
}
decoration:backdrop {
  border-radius: ${inactive_radius}px;
  box-shadow: 0 1px 2px rgba(0, 0, 0, 0.20), 0 6px 18px rgba(0, 0, 0, 0.22);
}
.maximized decoration, .fullscreen decoration, .tiled decoration, .tiled-top decoration,
.tiled-right decoration, .tiled-bottom decoration, .tiled-left decoration {
  border-radius: 0;
  box-shadow: none;
  margin: 0;
}
.popup decoration, .csd.popup decoration, tooltip.csd decoration, tooltip decoration {
  border: none;
  border-radius: 0;
  box-shadow: none;
  margin: 0;
}
.ssd decoration { border-radius: ${radius}px ${radius}px 0 0; box-shadow: none; margin: 0; }
.solid-csd decoration { margin: 0; padding: 2px; border-radius: 0; border: none; box-shadow: none; }
messagedialog.csd decoration { border-radius: ${radius}px; }
popover decoration { border: none; box-shadow: none; border-radius: 0; margin: 0; }

/* ---- headerbars, titlebars, toolbars ----------------------------- */
headerbar, .titlebar, .titlebar:not(headerbar), toolbar, .toolbar, toolbar.primary-toolbar,
.primary-toolbar, actionbar > revealer > box, .location-bar {
  background-color: ${header};
  background-image: none;
  color: ${text};
  border-color: ${separator};
  box-shadow: none;
  text-shadow: none;
  -gtk-icon-shadow: none;
}
headerbar {
  min-height: 36px;
  padding: 2px 6px;
  border-bottom: 1px solid ${separator};
  border-radius: ${radius}px ${radius}px 0 0;
}
headerbar:backdrop, .titlebar:backdrop, headerbar:backdrop:not(.default-decoration) {
  background-color: ${header};
  color: ${text};
  border-bottom-color: ${separator};
}
headerbar.default-decoration {
  min-height: 28px;
  padding: 2px 6px;
  background-color: ${header};
  border-bottom: 1px solid ${separator};
  border-radius: ${radius}px ${radius}px 0 0;
  box-shadow: none;
}
headerbar.default-decoration:backdrop { background-color: ${header}; }
.maximized headerbar, .fullscreen headerbar, .tiled headerbar, .tiled-top headerbar, .tiled-right headerbar,
.tiled-bottom headerbar, .tiled-left headerbar, .solid-csd headerbar, .solid-csd .titlebar,
.maximized .titlebar, .fullscreen .titlebar, .tiled .titlebar, .maximized headerbar.default-decoration,
.fullscreen headerbar.default-decoration {
  border-radius: 0;
}
headerbar .title, headerbar .subtitle, .titlebar .title, .titlebar .subtitle { color: ${text}; }
headerbar .subtitle, .titlebar .subtitle { color: ${text_dim}; }
headerbar separator, .titlebar separator { background-color: ${separator}; }
toolbar { padding: 4px; border-bottom: 1px solid ${separator}; }
toolbar:not(.primary-toolbar) { background-color: ${surface}; }
actionbar > revealer > box { padding: 6px; border-top: 1px solid ${separator}; }
searchbar > revealer > box { background-color: ${header}; color: ${text}; border-bottom: 1px solid ${separator}; }

headerbar button:not(.suggested-action):not(.destructive-action), .titlebar button:not(.suggested-action):not(.destructive-action),
headerbar button.titlebutton, .titlebar button.titlebutton,
toolbar button:not(.suggested-action):not(.destructive-action) {
  background-color: transparent;
  background-image: none;
  border: 1px solid transparent;
  box-shadow: none;
  color: ${text};
}
headerbar button:not(.suggested-action):not(.destructive-action):hover,
.titlebar button:not(.suggested-action):not(.destructive-action):hover,
headerbar button.titlebutton:hover, .titlebar button.titlebutton:hover,
toolbar button:not(.suggested-action):not(.destructive-action):hover {
  background-color: ${control_hover};
  border-color: ${border};
  color: ${text};
}
headerbar button:not(.suggested-action):not(.destructive-action):active,
headerbar button:not(.suggested-action):not(.destructive-action):checked,
.titlebar button:not(.suggested-action):not(.destructive-action):active,
.titlebar button:not(.suggested-action):not(.destructive-action):checked,
headerbar button.titlebutton:active, headerbar button.titlebutton:checked {
  background-color: ${control_active};
  border-color: ${border};
  color: ${text};
}
headerbar button:not(.suggested-action):not(.destructive-action):disabled,
.titlebar button:not(.suggested-action):not(.destructive-action):disabled,
headerbar button.titlebutton:disabled {
  background-color: transparent;
  border-color: transparent;
  color: ${text_disabled};
}
headerbar button.titlebutton, .titlebar button.titlebutton {
  min-width: 24px;
  min-height: 24px;
  padding: 0;
  margin: 0 2px;
  border-radius: 9999px;
}
headerbar button.titlebutton.close:hover, .titlebar button.titlebutton.close:hover { background-color: ${error_bg}; border-color: ${error_bg}; color: ${on_error}; }
headerbar button.titlebutton.close:active, .titlebar button.titlebutton.close:active { background-color: ${error_bg_hover}; border-color: ${error_bg_hover}; color: ${on_error}; }
headerbar entry, .titlebar entry { background-color: ${field}; color: ${text}; }

/* ---- popovers ------------------------------------------------------ */
popover, popover.background, popover.background > contents, popover > contents {
  background-color: ${popover};
  background-image: none;
  color: ${text};
  border: 1px solid ${border};
  border-radius: ${radius_pop}px;
  padding: 6px;
  box-shadow: 0 8px 24px rgba(0, 0, 0, 0.30);
}
popover.background > .view, popover.background > list, popover.background > box,
popover > .view, popover > list, popover > box { background-color: transparent; }
popover list, popover listview, popover row { background-color: transparent; color: ${text}; }
popover row:hover, popover list > row:hover { background-color: ${hover_bg}; }
popover row:selected, popover list > row:selected { background-color: ${accent}; color: ${on_accent}; }
popover separator { background-color: ${separator}; }
popover label { color: inherit; }

modelbutton, modelbutton.flat, popover button.model, popover.background button.model, popover.menu button {
  background-color: transparent;
  background-image: none;
  border: none;
  border-radius: ${radius_inner}px;
  box-shadow: none;
  color: ${text};
  padding: 6px 10px;
  min-height: 20px;
}
modelbutton:hover, modelbutton.flat:hover, popover button.model:hover, popover.menu button:hover,
modelbutton:selected, modelbutton.flat:selected {
  background-color: ${accent};
  color: ${on_accent};
}
modelbutton:hover label, modelbutton.flat:hover label, modelbutton:selected label,
popover button.model:hover label, popover.menu button:hover label { color: inherit; }
modelbutton:disabled, modelbutton.flat:disabled, popover button.model:disabled { color: ${text_disabled}; background-color: transparent; }
modelbutton accelerator { color: ${text_dim}; }
modelbutton:hover accelerator, modelbutton:selected accelerator { color: ${on_accent}; }

/* ---- menus / menubars --------------------------------------------- */
menu, .menu, .context-menu {
  background-color: ${menu};
  background-image: none;
  color: ${text};
  border: 1px solid ${border};
  border-radius: ${radius_pop}px;
  padding: 4px;
  box-shadow: 0 8px 24px rgba(0, 0, 0, 0.30);
}
.csd menu, .csd .menu, .csd .context-menu { border-radius: ${radius_pop}px; border: 1px solid ${border}; }
menu menuitem, .menu menuitem, .context-menu menuitem {
  min-height: 20px;
  padding: 6px 10px;
  margin: 1px 0;
  border-radius: ${radius_inner}px;
  background-color: transparent;
  background-image: none;
  color: ${text};
  box-shadow: none;
  text-shadow: none;
}
menu menuitem:hover, .menu menuitem:hover, .context-menu menuitem:hover,
menu menuitem:selected, .menu menuitem:selected {
  background-color: ${accent};
  color: ${on_accent};
}
menu menuitem:hover label, .menu menuitem:hover label, .context-menu menuitem:hover label { color: inherit; }
menu menuitem:disabled, .menu menuitem:disabled, .context-menu menuitem:disabled { color: ${text_disabled}; background-color: transparent; }
menu menuitem accelerator { color: ${text_dim}; }
menu menuitem:hover accelerator { color: ${on_accent}; }
menu menuitem:disabled accelerator { color: ${text_disabled}; }
menu separator, .menu separator, .context-menu separator {
  background-color: ${separator};
  min-height: 1px;
  margin: 4px 6px;
}
menu arrow { color: ${text_dim}; min-width: 16px; min-height: 16px; }
menubar {
  background-color: ${header};
  background-image: none;
  color: ${text};
  padding: 2px 4px;
  border-bottom: 1px solid ${separator};
  box-shadow: none;
}
menubar > menuitem {
  padding: 4px 10px;
  min-height: 20px;
  border-radius: ${radius_inner}px;
  color: ${text};
  background-color: transparent;
  border: 1px solid transparent;
}
menubar > menuitem:hover {
  background-color: ${accent};
  border-color: ${accent};
  color: ${on_accent};
}
menubar > menuitem:hover label { color: inherit; }
menubar > menuitem:disabled { color: ${text_disabled}; }
menubar > menuitem window, menubar > menuitem menu { color: ${text}; }
""")

GTK4_SPECIFIC = string.Template(r"""
/* =====================================================================
 * GTK4 specific: windows, headerbars, popovers, menus
 * ===================================================================== */

/* ---- windows ------------------------------------------------------- */
window.background, window, .background, dialog.background, messagedialog.background,
.main-background, .content-view, window.solid-csd {
  background-color: ${bg};
  color: ${text};
}
window.csd {
  border-radius: ${radius}px;
  box-shadow: 0 1px 3px rgba(0, 0, 0, 0.26), 0 10px 28px rgba(0, 0, 0, 0.30), 0 0 0 1px ${window_border};
}
window.csd:backdrop {
  border-radius: ${inactive_radius}px;
  box-shadow: 0 1px 2px rgba(0, 0, 0, 0.22), 0 6px 18px rgba(0, 0, 0, 0.24), 0 0 0 1px ${window_border};
}
window.csd.maximized, window.csd.fullscreen, window.csd.tiled, window.csd.tiled-top,
window.csd.tiled-right, window.csd.tiled-bottom, window.csd.tiled-left,
window.maximized, window.fullscreen, window.tiled, window.tiled-top, window.tiled-right,
window.tiled-bottom, window.tiled-left {
  border-radius: 0;
  box-shadow: none;
}
window.solid-csd {
  border-radius: 0;
  padding: 1px;
  border: 1px solid ${window_border};
  box-shadow: none;
}
window.ssd { box-shadow: none; }

/* ---- headerbars ---------------------------------------------------- */
headerbar, .titlebar, toolbar, .toolbar, actionbar > revealer > box, .location-bar, searchbar > revealer > box {
  background-color: ${header};
  background-image: none;
  color: ${text};
  border-color: ${separator};
  box-shadow: none;
  text-shadow: none;
  -gtk-icon-shadow: none;
}
headerbar {
  min-height: 34px;
  padding: 2px 6px;
  border-bottom: 1px solid ${separator};
  border-radius: ${radius}px ${radius}px 0 0;
}
headerbar:backdrop { background-color: ${header}; color: ${text}; }
headerbar.default-decoration {
  min-height: 28px;
  padding: 2px 6px;
  background-color: ${header};
  border-bottom: 1px solid ${separator};
  border-radius: ${radius}px ${radius}px 0 0;
  box-shadow: none;
}
headerbar.default-decoration:backdrop { background-color: ${header}; }
headerbar.default-decoration windowcontrols button { min-width: 20px; min-height: 20px; }
.maximized headerbar, .fullscreen headerbar, .tiled headerbar, .tiled-top headerbar, .tiled-right headerbar,
.tiled-bottom headerbar, .tiled-left headerbar, .solid-csd headerbar,
.maximized headerbar.default-decoration, .fullscreen headerbar.default-decoration {
  border-radius: 0;
}
window.csd:backdrop > headerbar:first-child, window.csd:backdrop > .titlebar:first-child {
  border-top-left-radius: ${inactive_radius}px;
  border-top-right-radius: ${inactive_radius}px;
}
headerbar .title, headerbar .subtitle, .titlebar .title, .titlebar .subtitle { color: ${text}; }
headerbar .subtitle, .titlebar .subtitle { color: ${text_dim}; }
headerbar separator { background-color: ${separator}; }
toolbar { padding: 4px; border-bottom: 1px solid ${separator}; }
toolbar:not(.primary-toolbar) { background-color: ${surface}; }
actionbar > revealer > box { padding: 6px; border-top: 1px solid ${separator}; }
searchbar > revealer > box { border-bottom: 1px solid ${separator}; }

headerbar button:not(.suggested-action):not(.destructive-action),
.titlebar button:not(.suggested-action):not(.destructive-action),
toolbar button:not(.suggested-action):not(.destructive-action) {
  background-color: transparent;
  background-image: none;
  border: 1px solid transparent;
  box-shadow: none;
  color: ${text};
}
headerbar button:not(.suggested-action):not(.destructive-action):hover,
.titlebar button:not(.suggested-action):not(.destructive-action):hover,
toolbar button:not(.suggested-action):not(.destructive-action):hover {
  background-color: ${control_hover};
  border-color: ${border};
  color: ${text};
}
headerbar button:not(.suggested-action):not(.destructive-action):active,
headerbar button:not(.suggested-action):not(.destructive-action):checked,
.titlebar button:not(.suggested-action):not(.destructive-action):active,
.titlebar button:not(.suggested-action):not(.destructive-action):checked {
  background-color: ${control_active};
  border-color: ${border};
  color: ${text};
}
headerbar button:not(.suggested-action):not(.destructive-action):disabled,
.titlebar button:not(.suggested-action):not(.destructive-action):disabled {
  background-color: transparent;
  border-color: transparent;
  color: ${text_disabled};
}
headerbar entry, .titlebar entry { background-color: ${field}; color: ${text}; }

windowcontrols { border-spacing: 4px; }
windowcontrols > button {
  min-width: 24px;
  min-height: 24px;
  padding: 0;
  margin: 0;
  border-radius: 9999px;
  background-color: transparent;
  background-image: none;
  border: 1px solid transparent;
  box-shadow: none;
  color: ${text};
}
windowcontrols > button:hover { background-color: ${control_hover}; border-color: ${border}; color: ${text}; }
windowcontrols > button:active { background-color: ${control_active}; border-color: ${border}; color: ${text}; }
windowcontrols > button:disabled { color: ${text_disabled}; }
windowcontrols > button.close:hover { background-color: ${error_bg}; border-color: ${error_bg}; color: ${on_error}; }
windowcontrols > button.close:active { background-color: ${error_bg_hover}; border-color: ${error_bg_hover}; color: ${on_error}; }
windowcontrols > button > image { color: inherit; }
windowcontrols > button > image:disabled { color: ${text_disabled}; }

/* ---- popovers and menus (GTK4 menu = popover.menu) ----------------- */
popover, popover.background, popover.menu, popover.sidebar, popover.emoji-picker {
  background-color: transparent;
  background-image: none;
  border: none;
  box-shadow: none;
  padding: 0;
  margin: 0;
}
popover > contents, popover.background > contents, popover.menu > contents {
  background-color: ${popover};
  background-image: none;
  color: ${text};
  border: 1px solid ${border};
  border-radius: ${radius_pop}px;
  box-shadow: 0 8px 24px rgba(0, 0, 0, 0.30);
  padding: 6px;
}
popover.menu > contents { background-color: ${menu}; padding: 4px; }
popover > contents > list, popover > contents > .view, popover > contents > box { background-color: transparent; }
popover list, popover listview, popover columnview { background-color: transparent; color: ${text}; }
popover list > row, popover row { background-color: transparent; color: ${text}; }
popover row:hover, popover list > row:hover { background-color: ${hover_bg}; }
popover row:selected, popover list > row:selected { background-color: ${accent}; color: ${on_accent}; }
popover separator { background-color: ${separator}; }
popover label { color: inherit; }

modelbutton, modelbutton.flat, popover button.model, popover.menu button {
  background-color: transparent;
  background-image: none;
  border: none;
  border-radius: ${radius_inner}px;
  box-shadow: none;
  color: ${text};
  padding: 6px 10px;
  min-height: 20px;
}
modelbutton:hover, modelbutton.flat:hover, popover button.model:hover, popover.menu button:hover,
modelbutton:selected, modelbutton.flat:selected {
  background-color: ${accent};
  color: ${on_accent};
}
modelbutton:hover label, modelbutton.flat:hover label, modelbutton:selected label,
popover button.model:hover label, popover.menu button:hover label { color: inherit; }
modelbutton:disabled, modelbutton.flat:disabled, popover button.model:disabled { color: ${text_disabled}; background-color: transparent; }
modelbutton accelerator { color: ${text_dim}; }
modelbutton:hover accelerator, modelbutton:selected accelerator { color: ${on_accent}; }
modelbutton check, modelbutton radio { margin: 0 4px; }

popovermenubar > item {
  padding: 4px 10px;
  min-height: 20px;
  border-radius: ${radius_inner}px;
  background-color: transparent;
  border: 1px solid transparent;
  color: ${text};
}
popovermenubar > item:hover { background-color: ${accent}; border-color: ${accent}; color: ${on_accent}; }
popovermenubar > item:hover label { color: inherit; }
popovermenubar > item:disabled { color: ${text_disabled}; }

/* GTK4 uses :focus-visible for keyboard focus; keep click focus quiet. */
*:focus {
  outline-color: transparent;
  outline-style: solid;
  outline-width: 2px;
  outline-offset: -2px;
}
*:focus-visible {
  outline-color: ${focus};
  outline-style: solid;
  outline-width: 2px;
  outline-offset: -2px;
}
""")

TEMPLATES = {
    3: (GTK3_SPECIFIC, SHARED_WIDGETS),
    4: (GTK4_SPECIFIC, SHARED_WIDGETS),
}


# Properties that give the base theme its own colours/shapes/graphics.  They
# are removed from the optional structural base so only our Klass layer decides
# how anything looks (GTK CSS has no !important, so this avoids specificity
# fights with the base's long selectors).
_BASE_VISUAL_PROPERTY = re.compile(
    r"^(?:color|opacity|"
    r"background(?:-[a-z-]+)?|"
    r"border(?:-[a-z-]+)*|"
    r"box-shadow|text-shadow|-gtk-icon-shadow|-gtk-icon-source|"
    r"outline(?:-[a-z-]+)?|caret-color|-gtk-secondary-caret-color|"
    r"-gtk-outline-radius|text-decoration-color)$"
)

# Only explicitly safe structural/layout declarations are carried over from a
# base theme.  This is intentionally an allowlist: a full GTK CSS parser is not
# available, so anything unexpected (including escaped ``\75rl()`` and unknown
# functions) is dropped instead of trying to sanitise arbitrary CSS.
_BASE_SAFE_PROPERTY = re.compile(
    r"^(?:(?:padding|margin)(?:-(?:top|right|bottom|left|start|end|inline|block))?|"
    r"(?:min|max)-(?:width|height)|"
    r"(?:row|column)-spacing|spacing|"
    r"font(?:-(?:family|size|style|weight|variant|stretch))?|"
    r"line-height|letter-spacing|"
    r"text-align|text-transform|white-space|word-wrap|overflow(?:-[a-z-]+)?|"
    r"transition(?:-[a-z-]+)?|"
    r"-gtk-icon-transform|-gtk-icon-style|"
    r"border-spacing|outline-offset|"
    r"background-(?:size|position|repeat|origin|clip))$"
)
_ALLOWED_CSS_FUNCTIONS = {"calc", "cubic-bezier", "steps", "min", "max", "clamp"}


def _strip_css_comments(text):
    out = []
    i = 0
    n = len(text)
    quote = None
    escaped = False
    while i < n:
        ch = text[i]
        if escaped:
            out.append(ch)
            escaped = False
            i += 1
            continue
        if ch == "\\":
            out.append(ch)
            escaped = True
            i += 1
            continue
        if quote:
            out.append(ch)
            if ch == quote:
                quote = None
            i += 1
            continue
        if ch in ("'", '"'):
            quote = ch
            out.append(ch)
            i += 1
            continue
        if ch == "/" and i + 1 < n and text[i + 1] == "*":
            end = text.find("*/", i + 2)
            i = n if end < 0 else end + 2
            continue
        out.append(ch)
        i += 1
    return "".join(out)


def _split_declarations(body):
    decls = []
    buf = []
    depth = 0
    quote = None
    escaped = False
    for ch in body:
        if escaped:
            buf.append(ch)
            escaped = False
            continue
        if ch == "\\":
            buf.append(ch)
            escaped = True
            continue
        if quote:
            buf.append(ch)
            if ch == quote:
                quote = None
            continue
        if ch in ("'", '"'):
            quote = ch
            buf.append(ch)
        elif ch == "(":
            depth += 1
            buf.append(ch)
        elif ch == ")":
            depth = max(0, depth - 1)
            buf.append(ch)
        elif ch == ";" and depth == 0:
            decls.append("".join(buf))
            buf = []
        else:
            buf.append(ch)
    if buf:
        decls.append("".join(buf))
    return decls


def _css_functions(value):
    """Return lowercase function names in value, or None on escapes/unclosed quotes."""
    funcs = []
    i = 0
    n = len(value)
    quote = None
    while i < n:
        ch = value[i]
        if ch == "\\":
            return None
        if quote:
            if ch == quote:
                quote = None
            i += 1
            continue
        if ch in ("'", '"'):
            quote = ch
            i += 1
            continue
        if ch.isalpha() or ch in "-_":
            start = i
            i += 1
            while i < n and (value[i].isalnum() or value[i] in "-_"):
                i += 1
            name = value[start:i].lower()
            j = i
            while j < n and value[j].isspace():
                j += 1
            if j < n and value[j] == "(":
                funcs.append(name)
            continue
        i += 1
    if quote is not None:
        return None
    return funcs


def _safe_base_value(value):
    if "\\" in value or "\x00" in value:
        return False
    if any(ord(ch) < 0x20 and ch not in "\t\n\r" for ch in value):
        return False
    if re.search(r"url\s*\(", value, flags=re.I):
        return False
    funcs = _css_functions(value)
    if funcs is None:
        return False
    return all(name in _ALLOWED_CSS_FUNCTIONS for name in funcs)


def _safe_define_color(prelude):
    if "\\" in prelude or "url" in prelude.lower() or ";" in prelude:
        return False
    match = re.fullmatch(
        r"@define-color\s+([A-Za-z_][A-Za-z0-9_-]*)\s+(.+)", prelude, flags=re.I)
    if not match:
        return False
    value = match.group(2).strip()
    if not value or any(ch in value for ch in '{}"\''):
        return False
    if re.fullmatch(r"#[0-9A-Fa-f]{3,8}", value):
        return True
    if re.fullmatch(r"[A-Za-z]+", value):
        return True
    if re.fullmatch(r"@[A-Za-z_][A-Za-z0-9_-]*", value):
        return True
    fn = re.fullmatch(r"(rgba?|hsla?|mix)\((.*)\)", value, flags=re.I)
    if fn:
        return re.fullmatch(r"[0-9A-Za-z.%,\s/@_-]+", fn.group(2)) is not None
    return False


def _sanitize_rules(text):
    out = []
    i = 0
    n = len(text)
    while i < n:
        # Find the next top-level '{' or ';'
        start = i
        quote = None
        escaped = False
        while i < n:
            ch = text[i]
            if escaped:
                escaped = False
                i += 1
                continue
            if ch == "\\":
                escaped = True
                i += 1
                continue
            if quote:
                if ch == quote:
                    quote = None
            elif ch in ("'", '"'):
                quote = ch
            elif ch in ("{", ";"):
                break
            i += 1
        if i >= n:
            break
        prelude = text[start:i].strip()
        if text[i] == ";":
            i += 1
            if prelude.lower().startswith("@define-color") and _safe_define_color(prelude):
                out.append(prelude + ";")
            continue
        # Matching closing brace (handles nested blocks such as @keyframes).
        depth = 0
        j = i
        quote = None
        escaped = False
        while j < n:
            ch = text[j]
            if escaped:
                escaped = False
                j += 1
                continue
            if ch == "\\":
                escaped = True
                j += 1
                continue
            if quote:
                if ch == quote:
                    quote = None
            elif ch in ("'", '"'):
                quote = ch
            elif ch == "{":
                depth += 1
            elif ch == "}":
                depth -= 1
                if depth == 0:
                    break
            j += 1
        body = text[i + 1:j]
        i = j + 1
        if not prelude:
            continue
        low = prelude.lower()
        if low.startswith("@keyframes") or low.startswith("@-webkit-keyframes") or low.startswith("@font-face"):
            continue
        if re.fullmatch(r"@(?:media|supports)\b[^{};]*", prelude, flags=re.I):
            inner = _sanitize_rules(body)
            if inner.strip():
                out.append(prelude + " {\n" + inner + "\n}")
            continue
        if prelude.startswith("@"):
            # Unknown at-rule (e.g. @define-color with block, unlikely): drop.
            continue
        if "\\" in prelude:
            continue
        kept = []
        selector = " ".join(prelude.split())
        for decl in _split_declarations(body):
            if ":" not in decl:
                continue
            prop, value = decl.split(":", 1)
            prop_low = prop.strip().lower()
            value = value.strip()
            if not value:
                continue
            if _BASE_VISUAL_PROPERTY.match(prop_low):
                continue
            if not _BASE_SAFE_PROPERTY.match(prop_low):
                continue
            if not _safe_base_value(value):
                continue
            kept.append("%s: %s;" % (prop.strip(), value))
        if kept:
            out.append("%s {\n  %s\n}" % (selector, "\n  ".join(kept)))
    return "\n".join(out)


def sanitize_base_css(text):
    """Reduce a base theme stylesheet to structure/layout only.

    Colours, backgrounds, borders, shadows, outlines, radii, icons and any
    ``url()`` graphics are removed.  Only whitelisted structural declarations
    and validated ``@define-color``/`@media`/`@supports` rules are kept.  CSS
    backslash escapes and functions outside the small allowlist are rejected
    outright; GTK CSS has no full parser in the standard library, so this
    errs on the side of dropping declarations.
    """
    cleaned = _strip_css_comments(text)
    cleaned = "\n".join(line for line in cleaned.splitlines()
                        if not re.match(r"^\s*@import\b", line))
    return _sanitize_rules(cleaned).strip() + "\n"


def layer_css(version, p):
    specific, shared = TEMPLATES[version]
    values = {key: value for key, value in p.items() if not key.startswith("_")}
    return specific.substitute(values) + "\n" + shared.substitute(values)


def _css_rgb(value, fallback=(128, 128, 128)):
    """Pull (r, g, b) out of #rgb/#rrggbb/rgb()/rgba() palette values."""
    text = str(value or "").strip()
    m = re.match(r"#([0-9a-fA-F]{6})", text)
    if m:
        h = m.group(1)
        return (int(h[0:2], 16), int(h[2:4], 16), int(h[4:6], 16))
    m = re.match(r"rgba?\(\s*([0-9.]+)\s*,\s*([0-9.]+)\s*,\s*([0-9.]+)", text)
    if m:
        return tuple(max(0, min(255, int(round(float(m.group(i)))))) for i in (1, 2, 3))
    return fallback


def _rgba(rgb, alpha):
    return "rgba(%d, %d, %d, %.3f)" % (rgb[0], rgb[1], rgb[2], alpha)


def _mix_rgb(a, b, amount):
    amount = max(0.0, min(1.0, amount))
    return tuple(int(round(a[i] * (1.0 - amount) + b[i] * amount)) for i in range(3))


def design_css(p):
    """Design layer appended after the classic Klass widget layer.

    The palette provides the opaque window/content ground; this layer adds
    inset fields (hairline + soft inner shadow), glass-tinted surfaces (90%
    tint on transient chrome), pointer/state transitions and the shared Klass
    timing tokens.  Blur behind translucent chrome is done by KWin, not by
    GTK's CSS engine.
    """
    meta = p["_meta"]
    light = meta["mode"] == "light"
    glass = meta["glass"]
    rgb = meta["_rgb"]
    border = _css_rgb(p["border"])
    border_strong = _css_rgb(p["border_strong"])
    text = _css_rgb(p["text"])
    accent = _css_rgb(p["accent"])
    accent_text = _css_rgb(p["accent_text"])
    dark = not light
    shadow_rgb = (0, 0, 0) if dark else (22, 24, 28)
    hairline = _mix_rgb(rgb["field"], text, 0.22)
    inner_shadow = _rgba(shadow_rgb, 0.30 if dark else 0.14)
    inner_highlight = _rgba((255, 255, 255), 0.12 if dark else 0.55)

    frost_rgb = {
        "popover": _css_rgb(p["popover"], rgb["popover"]),
        "menu": _css_rgb(p["menu"], rgb["menu"]),
        "tooltip": _css_rgb(p["tooltip"], rgb["tooltip"]),
        "header": _css_rgb(p["header"], rgb["header"]),
        "card": _css_rgb(p["card"], rgb["card"]),
    }
    frost_alpha = tokens.FROST_ALPHA if glass else 1.0
    frost_bg = {k: (_rgba(v, frost_alpha) if glass else "rgb(%d, %d, %d)" % v)
                for k, v in frost_rgb.items()}
    well_bg = _mix_rgb(rgb["field"], (0, 0, 0) if dark else text, tokens.WELL_DEPTH)

    lines = []
    lines.append("""
/* =====================================================================
 * Klass design layer (materials, motion tokens, inset fields and pointer glow).
 * Pastel is the opaque surface ground above; Frost is the 90% tinted
 * transient chrome; Wells are one step deeper; Glaze controls light from
 * the pointer; Veil (blur around the active window) is painted by KWin.
 * ===================================================================== */
""")
    lines.append("/* ---- Inset fields: inputs and cards sit one step deeper ---- */")
    lines.append("""entry, spinbutton, textview text, textview, .card, frame > border, frame, calendar,
infobar, .infobar, notebook {
  border-color: rgba(%d, %d, %d, 0.82);
  box-shadow: inset 0 1px %.1fpx %s, inset 0 0 0 1px %s;
}
entry, spinbutton, textview text, calendar {
  background-color: rgb(%d, %d, %d);
}
entry:hover, spinbutton:hover, textview text:hover {
  border-color: rgba(%d, %d, %d, 0.95);
}
entry:focus, entry:focus-within, spinbutton:focus, spinbutton:focus-within, textview text:focus {
  border-color: rgb(%d, %d, %d);
  box-shadow: inset 0 0 0 2px %s, inset 0 1px %.1fpx %s;
  outline-color: transparent;
}
entry:disabled, spinbutton:disabled, textview text:disabled {
  box-shadow: inset 0 1px 1px %s;
}
""" % (hairline[0], hairline[1], hairline[2],
       tokens.WELL_INNER_SHADOW_BLUR, inner_shadow, inner_highlight,
       well_bg[0], well_bg[1], well_bg[2],
       border_strong[0], border_strong[1], border_strong[2],
       accent[0], accent[1], accent[2], _rgba(accent, 0.35),
       tokens.WELL_INNER_SHADOW_BLUR, inner_shadow,
       inner_shadow))
    lines.append("/* ---- Glass tint: transient chrome (90% tint over KWin's blur) ---- */")
    lines.append("""popover, popover > contents, menu, .menu, .context-menu, headerbar, .titlebar,
tooltip, tooltip.background, .app-notification, .osd, .osd.background, toast, .toast {
  background-color: %s;
  border-color: rgba(%d, %d, %d, 0.72);
  box-shadow: 0 14px 36px %s, inset 0 1px 0 rgba(255, 255, 255, 0.10);
}
headerbar, .titlebar { background-color: %s; }
tooltip, tooltip.background { background-color: %s; }
""" % (frost_bg["popover"],
       hairline[0], hairline[1], hairline[2], _rgba((0, 0, 0), 0.34),
       frost_bg["header"], frost_bg["tooltip"]))
    lines.append("/* ---- Pointer glow: controls, distinct hover/active/focus ---- */")
    lines.append("""button, list > row, listview > row, columnview > row, flowbox > flowboxchild,
modelbutton, notebook > header > tabs > tab, check, radio, switch, scale slider,
scrollbar slider, treeview.view header button {
  transition: background-color %dms %s, border-color %dms %s,
              box-shadow %dms %s, color %dms %s;
}
button:hover, button.flat:hover, modelbutton:hover, modelbutton.flat:hover,
row:hover, row.activatable:hover, list > row:hover, listview > row:hover,
columnview > row:hover, gridview > child:hover, flowbox > flowboxchild:hover,
popover row:hover, popover list > row:hover,
notebook > header > tabs > tab:hover, treeview.view header button:hover {
  background-image: radial-gradient(circle at 50%% 0%%,
    rgba(255, 255, 255, 0.18), rgba(255, 255, 255, 0.06) 62%%, transparent 88%%);
  border-color: rgb(%d, %d, %d);
  box-shadow: 0 1px 2px %s, inset 0 1px 0 %s;
}
button:active, button:checked, button.flat:active, button.flat:checked,
check:checked, radio:checked, switch:checked {
  background-image: radial-gradient(circle at 50%% 100%%,
    %s, %s 62%%, transparent 88%%);
  border-color: rgb(%d, %d, %d);
  box-shadow: inset 0 1px %.1fpx %s;
}
button:disabled, button.flat:disabled, check:disabled, radio:disabled, switch:disabled {
  background-image: none;
  box-shadow: none;
}
button:focus-visible, check:focus-visible, radio:focus-visible, switch:focus-visible,
modelbutton:focus-visible, notebook > header > tabs > tab:focus-visible {
  outline-color: rgb(%d, %d, %d);
  outline-style: solid;
  outline-width: %dpx;
  outline-offset: 1px;
}
switch slider {
  transition: background-color %dms %s, border-color %dms %s, box-shadow %dms %s;
}
""" % (tokens.GLAZE_FADE_MS, tokens.GLAZE_CSS_EASE,
       tokens.GLAZE_FADE_MS, tokens.GLAZE_CSS_EASE,
       tokens.GLAZE_FADE_MS, tokens.GLAZE_CSS_EASE,
       tokens.GLAZE_FADE_MS, tokens.GLAZE_CSS_EASE,
       border_strong[0], border_strong[1], border_strong[2],
       _rgba((0, 0, 0), 0.22), inner_highlight,
       _rgba(accent, 0.24), _rgba(accent, 0.08),
       accent[0], accent[1], accent[2],
       tokens.WELL_INNER_SHADOW_BLUR, inner_shadow,
       accent[0], accent[1], accent[2], int(tokens.GLAZE_FOCUS_WIDTH_PX),
       tokens.GLAZE_SCALE_MS, tokens.GLAZE_CSS_EASE,
       tokens.GLAZE_SCALE_MS, tokens.GLAZE_CSS_EASE,
       tokens.GLAZE_SCALE_MS, tokens.GLAZE_CSS_EASE))
    return "\n".join(lines) + "\n"


def generate_css(version, p, base_css=None):
    parts = [preamble_css(p)]
    if base_css:
        structural = sanitize_base_css(base_css)
        if structural.strip():
            parts.append("\n/* ---- structural base (layout hints only; no colours or assets) ---- */\n")
            parts.append(structural)
            parts.append("\n")
    parts.append("\n/* ---- Klass layer ---- */\n")
    parts.append(layer_css(version, p))
    parts.append("\n")
    parts.append(design_css(p))
    return "".join(parts)


# ---------------------------------------------------------------------------
# Filesystem / config helpers
# ---------------------------------------------------------------------------


def home():
    return Path(os.path.expanduser("~"))


def xdg_config():
    return Path(os.environ.get("XDG_CONFIG_HOME") or (home() / ".config"))


def xdg_data():
    return Path(os.environ.get("XDG_DATA_HOME") or (home() / ".local" / "share"))


def xdg_state():
    return Path(os.environ.get("XDG_STATE_HOME") or (home() / ".local" / "state"))


def default_state_file():
    return xdg_state() / "klass" / "gtk-theme.json"


def theme_roots():
    roots = []
    env_root = os.environ.get("KLASS_GTK_THEME_ROOT")
    if env_root:
        roots.append(Path(env_root).expanduser())
    roots.extend([
        xdg_data() / "themes",
        home() / ".themes",
        home() / ".local" / "share" / "themes",
        Path("/usr/local/share/themes"),
        Path("/usr/share/themes"),
    ])
    data_dirs = os.environ.get("XDG_DATA_DIRS", "/usr/local/share:/usr/share")
    for entry in data_dirs.split(":"):
        if entry:
            roots.append(Path(entry) / "themes")
    seen = set()
    out = []
    for root in roots:
        key = str(root)
        if key not in seen:
            seen.add(key)
            out.append(root)
    return out


def atomic_write(path, data, mode=None):
    """Write bytes atomically; skip when the file already has identical content."""
    original = Path(path)
    try:
        if original.read_bytes() == data:
            return False
    except OSError:
        pass
    target = original.resolve(strict=False)
    target.parent.mkdir(parents=True, exist_ok=True)
    try:
        old_stat = target.stat()
    except OSError:
        old_stat = None
    if mode is None:
        mode = stat.S_IMODE(old_stat.st_mode) if old_stat is not None else 0o644
    fd, tmp_name = tempfile.mkstemp(prefix="." + target.name + ".", dir=str(target.parent))
    tmp = Path(tmp_name)
    fd_owned = True
    try:
        os.fchmod(fd, mode)
        if old_stat is not None:
            try:
                os.fchown(fd, old_stat.st_uid, old_stat.st_gid)
            except OSError:
                pass
        with os.fdopen(fd, "wb") as handle:
            fd_owned = False
            handle.write(data)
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
    return True


# ---- KConfig reading (kwinrc) -------------------------------------------------


def decode_kconfig(value):
    out = []
    i = 0
    n = len(value)
    while i < n:
        ch = value[i]
        if ch == "\\" and i + 1 < n:
            nxt = value[i + 1]
            if nxt == "x" and i + 3 < n:
                try:
                    out.append(chr(int(value[i + 2:i + 4], 16)))
                    i += 4
                    continue
                except ValueError:
                    pass
            mapping = {"n": "\n", "t": "\t", "r": "\r", "\\": "\\", "s": " ", ",": ","}
            out.append(mapping.get(nxt, nxt))
            i += 2
        else:
            out.append(ch)
            i += 1
    return "".join(out)


def parse_kconfig(path, wanted):
    groups = {name: {} for name in wanted}
    try:
        text = Path(path).read_text(encoding="utf-8", errors="replace")
    except OSError:
        return groups
    current = None
    for raw in text.splitlines():
        line = raw.strip()
        if not line or line.startswith("#") or line.startswith(";"):
            continue
        if line.startswith("[") and line.endswith("]"):
            current = groups.get(line[1:-1])
            continue
        if current is None or "=" not in raw:
            continue
        key, value = raw.split("=", 1)
        current[key.strip()] = decode_kconfig(value)
    return groups


def parse_rgb(text, fallback=None):
    """Accept 'r,g,b', 'r,g,b,a', '#RRGGBB', '#AARRGGBB' or '#RRGGBBAA' (Qt/KDE forms)."""
    if text is None:
        return fallback
    if isinstance(text, (tuple, list)):
        parts = list(text)
    else:
        raw = str(text).strip()
        if not raw:
            return fallback
        if raw.startswith("#"):
            hx = raw[1:]
            if len(hx) == 6:
                try:
                    return tuple(int(hx[i:i + 2], 16) for i in (0, 2, 4))
                except ValueError:
                    return fallback
            if len(hx) == 8:
                try:
                    # KDE/Qt writes #AARRGGBB (e.g. TintColor=#50b07200); take RGB
                    # after the alpha byte, matching KConfig colour parsing.
                    nums = [int(hx[i:i + 2], 16) for i in (0, 2, 4, 6)]
                except ValueError:
                    return fallback
                return (nums[1], nums[2], nums[3])
            return fallback
        parts = [p for p in re.split(r"[,;\s]+", raw) if p]
        if all(re.fullmatch(r"\d{1,3}", part) for part in parts) and len(parts) >= 3:
            return tuple(max(0, min(255, int(part))) for part in parts[:3])
        return fallback
    if len(parts) >= 3:
        nums = [_finite_float(part) for part in parts[:3]]
        if any(v is None for v in nums):
            return fallback
        return tuple(max(0, min(255, int(v))) for v in nums)
    return fallback


def kwin_defaults(kwinrc=None):
    cfg_path = Path(kwinrc) if kwinrc else (xdg_config() / "kwinrc")
    cfg = parse_kconfig(cfg_path, ("Round-Corners", "Effect-blurplus"))
    corner = cfg.get("Round-Corners", {})
    blur = cfg.get("Effect-blurplus", {})
    active = parse_rgb(corner.get("OutlineColor"))
    if active is None:
        active = parse_rgb(corner.get("ShadowColor"))
    if active is None:
        active = parse_rgb(blur.get("TintColor"))
    if active is None:
        active = FALLBACK_ACTIVE
    inactive = parse_rgb(corner.get("InactiveOutlineColor"))
    if inactive is None:
        inactive = parse_rgb(corner.get("InactiveShadowColor"))
    if inactive is None:
        inactive = FALLBACK_INACTIVE
    radius = None
    for key in ("Size", "ActiveCornerRadius", "CornerRadius"):
        raw = corner.get(key)
        if raw:
            num = _finite_float(raw)
            if num is not None:
                radius = int(round(num))
                break
    inactive_radius = None
    raw = corner.get("InactiveCornerRadius")
    if raw:
        num = _finite_float(raw)
        if num is not None:
            inactive_radius = int(round(num))
    if radius is None:
        radius = 8
    if inactive_radius is None:
        inactive_radius = radius
    return {
        "active": active,
        "inactive": inactive,
        "radius": max(0, min(32, radius)),
        "inactive_radius": max(0, min(32, inactive_radius)),
    }


# ---- base theme discovery -----------------------------------------------------


def is_generated_theme_dir(path):
    try:
        marker = Path(path) / THEME_MARKER
        if not marker.is_file():
            return False
        data = json.loads(marker.read_text(encoding="utf-8"))
        return isinstance(data, dict) and data.get("generator") == "theme-gtk.py"
    except Exception:
        return False


def _base_candidates(config_home, theme_name):
    """Return candidate base theme dirs in priority order."""
    names = []
    for version in ("3.0", "4.0"):
        current = None
        try:
            text = (config_home / ("gtk-" + version) / "settings.ini").read_text(encoding="utf-8", errors="replace")
            current = read_ini_value(text, "Settings", "gtk-theme-name")
        except OSError:
            pass
        if current and current not in names:
            names.append(current)
    env_base = os.environ.get("KLASS_GTK_BASE_THEME", "").strip()
    if env_base and env_base.lower() not in ("auto", "none", "off"):
        names.insert(0, env_base)

    candidates = []
    seen = set()

    def add(path):
        key = str(path.resolve()) if path.exists() else str(path)
        if key in seen:
            return
        seen.add(key)
        if path.is_dir() and not is_generated_theme_dir(path) and path.name != theme_name:
            candidates.append(path)

    for name in names:
        p = Path(name).expanduser()
        if p.is_dir() and ((p / "gtk-3.0").is_dir() or (p / "gtk-4.0").is_dir()):
            add(p)
            continue
        for root in theme_roots():
            add(root / name)

    extra = []
    for root in theme_roots():
        try:
            entries = sorted(root.iterdir())
        except OSError:
            continue
        for entry in entries:
            if "we10x" in entry.name.lower() and "round" in entry.name.lower():
                extra.append(entry)
    # Prefer the compact dark We10X that Klass installs, then other round variants.
    extra.sort(key=lambda p: (0 if p.name == "We10X-round-grey-Dark-compact" else 1, p.name))
    for entry in extra:
        add(entry)
    return candidates


def find_base_theme(explicit, config_home, theme_name, version):
    """Find a structural base for gtk-<version>.0 (CSS file must exist)."""
    if explicit is not None and str(explicit).lower() in ("none", "off", ""):
        return None
    if explicit is not None and str(explicit).lower() != "auto":
        p = Path(str(explicit)).expanduser()
        if not p.is_dir():
            for root in theme_roots():
                cand = root / str(explicit)
                if cand.is_dir():
                    p = cand
                    break
        return p if (p / ("gtk-%s.0" % version) / "gtk.css").is_file() else None
    for cand in _base_candidates(config_home, theme_name):
        if (cand / ("gtk-%s.0" % version) / "gtk.css").is_file():
            return cand
    return None


# ---- settings.ini editing -----------------------------------------------------


def read_ini_value(text, section, key):
    current = None
    for raw in text.splitlines():
        stripped = raw.strip()
        if not stripped or stripped.startswith(("#", ";")):
            continue
        if stripped.startswith("[") and stripped.endswith("]"):
            current = stripped[1:-1]
            continue
        if current == section and "=" in stripped:
            name, value = stripped.split("=", 1)
            if name.strip() == key:
                return value.strip()
    return None


def edit_settings_ini(text, updates):
    """Update/delete keys in [Settings] while preserving comments, ordering and other keys."""
    lines = text.splitlines()
    start = None
    end = None
    for index, line in enumerate(lines):
        stripped = line.strip()
        if stripped.startswith("[") and stripped.endswith("]"):
            if start is not None and end is None:
                end = index
            if stripped == "[Settings]":
                start = index + 1
                end = None
    if start is None:
        if lines and lines[-1].strip() != "":
            lines.append("")
        lines.append("[Settings]")
        for key, value in updates.items():
            if value is not None:
                lines.append("%s=%s" % (key, value))
        return "\n".join(lines) + "\n"
    if end is None:
        end = len(lines)
    seen = set()
    body = []
    for line in lines[start:end]:
        stripped = line.strip()
        if stripped and not stripped.startswith(("#", ";")) and "=" in stripped:
            key = stripped.split("=", 1)[0].strip()
            if key in updates and key not in seen:
                seen.add(key)
                value = updates[key]
                if value is not None:
                    body.append("%s=%s" % (key, value))
                continue
        body.append(line)
    missing = [(key, value) for key, value in updates.items() if key not in seen and value is not None]
    if missing:
        tail = []
        while body and body[-1].strip() == "":
            tail.append(body.pop())
        for key, value in missing:
            body.append("%s=%s" % (key, value))
        body.extend(tail)
    new_lines = lines[:start] + body + lines[end:]
    return "\n".join(new_lines) + ("\n" if new_lines else "")


def settings_has_keys(text):
    current = None
    for raw in text.splitlines():
        stripped = raw.strip()
        if not stripped or stripped.startswith(("#", ";")):
            continue
        if stripped.startswith("[") and stripped.endswith("]"):
            current = stripped[1:-1]
            continue
        if "=" in stripped:
            return True
    return False


# ---- GSettings (best effort) ----------------------------------------------------


def gsettings_get_theme():
    exe = shutil.which("gsettings")
    if not exe:
        return None
    try:
        res = subprocess.run([exe, "get", "org.gnome.desktop.interface", "gtk-theme"],
                             capture_output=True, text=True, timeout=4)
    except Exception:
        return None
    if res.returncode != 0:
        return None
    raw = res.stdout.strip()
    if raw.startswith("'") and raw.endswith("'"):
        return raw[1:-1]
    if raw.startswith('"') and raw.endswith('"'):
        return raw[1:-1]
    return raw or None


def gsettings_set_theme(name):
    exe = shutil.which("gsettings")
    if not exe:
        return False
    try:
        res = subprocess.run([exe, "set", "org.gnome.desktop.interface", "gtk-theme", name],
                             capture_output=True, text=True, timeout=4)
    except Exception:
        return False
    return res.returncode == 0


# ---------------------------------------------------------------------------
# Theme generation
# ---------------------------------------------------------------------------


def build_theme_files(args, palette, theme_name, output_dir, base_explicit):
    """Return (theme_dir, files{rel: bytes}, assets{rel: Path}, bases{version: dir|None})."""
    theme_dir = Path(output_dir).expanduser() / theme_name
    files = {}
    assets = {}
    bases = {}
    config_home = xdg_config()

    for version in (3, 4):
        base_dir = find_base_theme(base_explicit, config_home, theme_name, version)
        bases[version] = base_dir
        base_css = None
        if base_dir is not None:
            css_path = base_dir / ("gtk-%s.0" % version) / "gtk.css"
            try:
                base_css = css_path.read_text(encoding="utf-8", errors="replace")
            except OSError:
                base_css = None
            if base_css is None:
                bases[version] = None
            # Assets are not copied: sanitize_base_css() strips every url()
            # declaration from the base, so the theme has no external assets.
        css = generate_css(version, palette, base_css)
        data = css.encode("utf-8")
        files["gtk-%s.0/gtk.css" % version] = data
        files["gtk-%s.0/gtk-dark.css" % version] = data

    mode = palette["_meta"]["mode"]
    files["index.theme"] = index_theme_text(theme_name, palette).encode("utf-8")
    marker = {
        "generator": "theme-gtk.py",
        "format": STATE_VERSION,
        "theme": theme_name,
        "glass": palette["_meta"]["glass"],
        "mode": mode,
        "lightness": palette["_meta"]["lightness"],
        "active": palette["_meta"]["active"],
        "inactive": palette["_meta"]["inactive"],
        "radius": palette["_meta"]["radius"],
        "base": {str(v): (str(b) if b else None) for v, b in bases.items()},
    }
    files[THEME_MARKER] = (json.dumps(marker, indent=2, sort_keys=True) + "\n").encode("utf-8")
    manifest = sorted(list(files.keys()) + list(assets.keys()) + [THEME_MANIFEST])
    files[THEME_MANIFEST] = (json.dumps({"files": manifest}, indent=2, sort_keys=True) + "\n").encode("utf-8")
    return theme_dir, files, assets, bases


def index_theme_text(theme_name, palette):
    meta = palette["_meta"]
    desc = "Klass unified GTK theme (mode=%s, glass=%s, lightness=%s)" % (
        meta["mode"], "on" if meta["glass"] else "off", meta["lightness"])
    return (
        "[Desktop Entry]\n"
        "Type=X-GNOME-Metatheme\n"
        "Name=%s\n"
        "Comment=%s\n"
        "Encoding=UTF-8\n"
        "\n"
        "[X-GNOME-Metatheme]\n"
        "GtkTheme=%s\n"
        "ButtonLayout=icon:minimize,maximize,close\n"
    ) % (theme_name, desc, theme_name)


def plan_theme_writes(theme_dir, files, assets, manifest_prev):
    """Return list of (rel, kind, source_bytes/size, changed) and obsolete rels."""
    plan = []
    for rel in sorted(files):
        data = files[rel]
        target = theme_dir / rel
        try:
            existing = target.read_bytes()
        except OSError:
            existing = None
        plan.append({"path": rel, "kind": "css" if rel.endswith(".css") else "file",
                     "size": len(data), "changed": existing != data})
    for rel in sorted(assets):
        src = assets[rel]
        target = theme_dir / rel
        try:
            src_data = src.read_bytes()
        except OSError:
            continue
        try:
            existing = target.read_bytes()
        except OSError:
            existing = None
        plan.append({"path": rel, "kind": "asset", "size": len(src_data), "changed": existing != src_data})
    current = set(files) | set(assets) | {THEME_MANIFEST}
    obsolete = sorted(rel for rel in manifest_prev if rel not in current)
    return plan, obsolete


def _safe_theme_entry(theme_dir, rel, allow_final_symlink=False):
    if not isinstance(rel, str) or not rel or "\\" in rel:
        return None
    parts = rel.split("/")
    if any(part in ("", ".", "..") for part in parts):
        return None
    root = Path(theme_dir).resolve(strict=False)
    target = root.joinpath(*parts)
    try:
        resolved = target.resolve(strict=False)
    except OSError:
        return None
    if resolved == root or not resolved.is_relative_to(root):
        return None
    current = root
    for part in parts[:-1]:
        current = current / part
        try:
            if current.is_symlink():
                return None
        except OSError:
            return None
    if not allow_final_symlink:
        try:
            if target.is_symlink():
                return None
        except OSError:
            return None
    return target


def _allowed_theme_roots():
    return [Path(root).resolve(strict=False) for root in theme_roots()]


def _removable_theme_dir(theme_dir):
    theme_dir = Path(theme_dir)
    try:
        if theme_dir.is_symlink():
            return None
        resolved = theme_dir.resolve(strict=False)
    except OSError:
        return None
    if not resolved.name or not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]*", resolved.name):
        return None
    if not any(resolved != root and resolved.is_relative_to(root)
               for root in _allowed_theme_roots()):
        return None
    if not is_generated_theme_dir(resolved):
        return None
    return resolved


def write_theme(theme_dir, files, assets, obsolete):
    changed = []
    for rel in sorted(files):
        target = _safe_theme_entry(theme_dir, rel)
        if target is None:
            continue
        src_mode = None
        try:
            src_mode = stat.S_IMODE((assets[rel]).stat().st_mode) if rel in assets else None
        except OSError:
            pass
        if atomic_write(target, files[rel], mode=src_mode or 0o644):
            changed.append(rel)
    for rel in sorted(assets):
        target = _safe_theme_entry(theme_dir, rel)
        if target is None:
            continue
        src = assets[rel]
        try:
            data = src.read_bytes()
        except OSError:
            continue
        mode = None
        try:
            mode = stat.S_IMODE(src.stat().st_mode)
        except OSError:
            pass
        if atomic_write(target, data, mode=mode):
            changed.append(rel)
    # Remove stale files listed by a previous manifest (only inside theme_dir).
    for rel in obsolete:
        target = _safe_theme_entry(theme_dir, rel, allow_final_symlink=True)
        if target is None:
            continue
        try:
            if target.is_file() or target.is_symlink():
                target.unlink()
                changed.append(rel + " (removed)")
        except OSError:
            pass
    # Prune now-empty directories below theme_dir.
    try:
        for path in sorted(theme_dir.rglob("*"), key=lambda q: len(q.parts), reverse=True):
            if path.is_dir():
                try:
                    path.rmdir()
                except OSError:
                    pass
    except OSError:
        pass
    return changed


def remove_theme_dir(theme_dir):
    resolved = _removable_theme_dir(theme_dir)
    if resolved is None:
        return False
    shutil.rmtree(resolved, ignore_errors=True)
    return True


# ---------------------------------------------------------------------------
# Apply / restore
# ---------------------------------------------------------------------------


def _state_entry_for(state, version):
    gtk_state = state.setdefault("gtk", {})
    entry = gtk_state.get(version)
    if not isinstance(entry, dict):
        entry = {}
        gtk_state[version] = entry
    return entry


def apply_theme(args, palette):
    theme_name = args.theme_name
    theme_dir = Path(args.output_dir).expanduser() / theme_name
    state_file = Path(args.state).expanduser() if args.state else default_state_file()
    state = load_state(state_file)

    # Remember which generated dirs belong to us so --restore can clean them up.
    theme_dirs = set(d for d in state.get("theme_dirs", []) if isinstance(d, str))
    prev_dirs = set(theme_dirs)
    theme_dirs.add(str(theme_dir))

    if args.dry_run:
        old_manifest = read_manifest(theme_dir)
        _td, files, assets, bases = build_theme_files(args, palette, theme_name, args.output_dir, args.base_theme)
        plan, obsolete = plan_theme_writes(theme_dir, files, assets, old_manifest)
        changed = [item["path"] for item in plan if item["changed"]]
        summary = {
            "dry_run": True,
            "theme_dir": str(theme_dir),
            "theme_name": theme_name,
            "glass": palette["_meta"]["glass"],
            "mode": palette["_meta"]["mode"],
            "lightness": palette["_meta"]["lightness"],
            "radius": palette["_meta"]["radius"],
            "bases": {str(v): (str(b) if b else None) for v, b in bases.items()},
            "files": plan,
            "would_change": changed,
            "would_remove": obsolete,
            "changed": bool(changed or obsolete),
        }
        return summary

    state_file.parent.mkdir(parents=True, exist_ok=True)
    _td, files, assets, bases = build_theme_files(args, palette, theme_name, args.output_dir, args.base_theme)
    old_manifest = read_manifest(theme_dir)
    _plan, obsolete = plan_theme_writes(theme_dir, files, assets, old_manifest)
    changed_files = write_theme(theme_dir, files, assets, obsolete)

    prefer_dark = "true" if palette["_meta"]["prefer_dark"] else "false"
    config_home = xdg_config()
    changed_settings = []
    for version in ("3.0", "4.0"):
        settings_path = config_home / ("gtk-" + version) / "settings.ini"
        try:
            existed = settings_path.exists()
            old_text = (settings_path.read_text(encoding="utf-8", errors="surrogateescape")
                        if existed else "")
        except (OSError, UnicodeError):
            existed = False
            old_text = ""
        entry = _state_entry_for(state, version)
        if "theme_name" not in entry:
            entry["settings"] = str(settings_path)
            entry["existed"] = existed
            entry["theme_name"] = read_ini_value(old_text, "Settings", "gtk-theme-name")
            entry["prefer_dark"] = read_ini_value(old_text, "Settings", "gtk-application-prefer-dark-theme")
        new_text = edit_settings_ini(old_text, {
            "gtk-theme-name": theme_name,
            "gtk-application-prefer-dark-theme": prefer_dark,
        })
        mode = stat.S_IMODE(settings_path.stat().st_mode) if existed else 0o644
        if atomic_write(settings_path, new_text.encode("utf-8", errors="surrogateescape"), mode=mode):
            changed_settings.append(str(settings_path))
        entry["applied_theme_name"] = theme_name
        entry["applied_prefer_dark"] = prefer_dark

    changed_gsettings = False
    if not args.no_gsettings:
        current_gs = gsettings_get_theme()
        gs = state.get("gsettings")
        if not isinstance(gs, dict) or "previous" not in gs:
            gs = {"previous": current_gs, "changed": False}
            state["gsettings"] = gs
        gs["applied"] = theme_name
        if current_gs != theme_name:
            if gsettings_set_theme(theme_name):
                gs["changed"] = True
                changed_gsettings = True
        # else: already applied (idempotent); keep the recorded history as-is.

    # Remove formerly generated theme dirs if the theme name changed.
    removed = []
    for old in sorted(prev_dirs):
        if old != str(theme_dir) and remove_theme_dir(Path(old)):
            removed.append(old)
            theme_dirs.discard(old)
    state["theme_dirs"] = sorted(theme_dirs)
    state["theme_name"] = theme_name
    state["version"] = STATE_VERSION
    state["applied"] = {
        "glass": palette["_meta"]["glass"],
        "mode": palette["_meta"]["mode"],
        "lightness": palette["_meta"]["lightness"],
        "radius": palette["_meta"]["radius"],
        "inactive_radius": palette["_meta"]["inactive_radius"],
        "active": palette["_meta"]["active"],
        "inactive": palette["_meta"]["inactive"],
        "theme_dir": str(theme_dir),
    }
    save_state(state_file, state)

    return {
        "dry_run": False,
        "theme_dir": str(theme_dir),
        "theme_name": theme_name,
        "glass": palette["_meta"]["glass"],
        "mode": palette["_meta"]["mode"],
        "lightness": palette["_meta"]["lightness"],
        "prefer_dark": palette["_meta"]["prefer_dark"],
        "radius": palette["_meta"]["radius"],
        "inactive_radius": palette["_meta"]["inactive_radius"],
        "bases": {str(v): (str(b) if b else None) for v, b in bases.items()},
        "changed_files": changed_files,
        "changed_settings": changed_settings,
        "changed_gsettings": changed_gsettings,
        "removed_dirs": removed,
        "state_file": str(state_file),
        "changed": bool(changed_files or changed_settings or changed_gsettings or removed),
    }


def read_manifest(theme_dir):
    try:
        data = json.loads((Path(theme_dir) / THEME_MANIFEST).read_text(encoding="utf-8"))
        files = data.get("files", [])
        return [f for f in files if isinstance(f, str)]
    except Exception:
        return []


def restore_theme(args):
    dry_run = bool(getattr(args, "dry_run", False))
    state_file = Path(args.state).expanduser() if args.state else default_state_file()
    state = load_state(state_file)
    if not state:
        return {"restored": False, "reason": "no state", "state_file": str(state_file)}
    theme_name = state.get("theme_name")
    if (not isinstance(theme_name, str)
            or not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]*", theme_name)
            or theme_name in (".", "..")):
        theme_name = args.theme_name
    config_home = xdg_config()
    config_home_res = config_home.resolve(strict=False)
    changed_settings = []
    gtk_state = state.get("gtk")
    if not isinstance(gtk_state, dict):
        gtk_state = {}
    for version in ("3.0", "4.0"):
        entry = gtk_state.get(version)
        if not isinstance(entry, dict):
            entry = {}
        settings_path = Path(entry.get("settings") or (config_home / ("gtk-" + version) / "settings.ini"))
        try:
            resolved_settings = settings_path.resolve(strict=False)
        except OSError:
            continue
        if resolved_settings == config_home_res or not resolved_settings.is_relative_to(config_home_res):
            continue
        if not settings_path.exists():
            continue
        try:
            text = settings_path.read_text(encoding="utf-8", errors="surrogateescape")
            mode = stat.S_IMODE(settings_path.stat().st_mode)
        except (OSError, UnicodeError):
            continue
        updates = {}
        cur_theme = read_ini_value(text, "Settings", "gtk-theme-name")
        applied_theme = entry.get("applied_theme_name")
        if applied_theme and cur_theme == applied_theme:
            updates["gtk-theme-name"] = entry.get("theme_name")
        cur_pref = read_ini_value(text, "Settings", "gtk-application-prefer-dark-theme")
        applied_pref = entry.get("applied_prefer_dark")
        if applied_pref and cur_pref == applied_pref:
            updates["gtk-application-prefer-dark-theme"] = entry.get("prefer_dark")
        if updates:
            new_text = edit_settings_ini(text, updates)
            if not entry.get("existed", True) and not settings_has_keys(new_text):
                if dry_run:
                    changed_settings.append(str(settings_path) + " (would remove)")
                else:
                    try:
                        settings_path.unlink()
                        changed_settings.append(str(settings_path) + " (removed)")
                    except OSError:
                        pass
            elif new_text != text:
                if dry_run:
                    changed_settings.append(str(settings_path) + " (dry-run)")
                elif atomic_write(settings_path, new_text.encode("utf-8", errors="surrogateescape"), mode=mode):
                    changed_settings.append(str(settings_path))

    gs = state.get("gsettings")
    if not isinstance(gs, dict):
        gs = {}
    changed_gsettings = False
    if not args.no_gsettings and gs.get("changed"):
        current = gsettings_get_theme()
        previous = gs.get("previous")
        applied = gs.get("applied") or theme_name
        if current == applied and previous and previous != applied:
            if dry_run:
                changed_gsettings = True
            elif gsettings_set_theme(previous):
                changed_gsettings = True

    removed_dirs = []
    recorded_dirs = state.get("theme_dirs")
    if not isinstance(recorded_dirs, list):
        recorded_dirs = []
    for recorded in recorded_dirs:
        if not isinstance(recorded, str):
            continue
        if dry_run:
            if _removable_theme_dir(Path(recorded)) is not None:
                removed_dirs.append(recorded)
        elif remove_theme_dir(Path(recorded)):
            removed_dirs.append(recorded)
    # Also remove the currently configured theme dir if it carries our marker.
    current_dir = Path(args.output_dir).expanduser() / theme_name
    if str(current_dir) not in removed_dirs:
        if dry_run:
            if _removable_theme_dir(current_dir) is not None:
                removed_dirs.append(str(current_dir))
        elif remove_theme_dir(current_dir):
            removed_dirs.append(str(current_dir))

    if not dry_run:
        # Drop our records but keep anything else saved in the state file.
        for key in ("gtk", "gsettings", "applied", "theme_dirs", "theme_name", "version"):
            state.pop(key, None)
        if state:
            save_state(state_file, state)
        else:
            try:
                state_file.unlink()
            except OSError:
                pass
    return {
        "restored": True,
        "dry_run": dry_run,
        "state_file": str(state_file),
        "changed_settings": changed_settings,
        "changed_gsettings": changed_gsettings,
        "removed_dirs": removed_dirs,
        "restored_theme_name": {
            ver: (gtk_state.get(ver) or {}).get("theme_name")
            if isinstance(gtk_state.get(ver), dict) else None
            for ver in ("3.0", "4.0")
        },
    }


def load_state(path):
    try:
        data = json.loads(Path(path).read_text(encoding="utf-8"))
        return data if isinstance(data, dict) else {}
    except Exception:
        return {}


def save_state(path, state):
    text = json.dumps(state, indent=2, sort_keys=True) + "\n"
    return atomic_write(Path(path), text.encode("utf-8"), mode=0o600)


# ---------------------------------------------------------------------------
# CLI
# ---------------------------------------------------------------------------


def build_parser():
    parser = argparse.ArgumentParser(
        prog="theme-gtk.py",
        description="Generate and install the unified Klass GTK3/GTK4 theme.",
    )
    parser.add_argument("--glass", choices=["on", "off"], default="on",
                        help="Glass mode: translucent rgba surfaces (on) or fully opaque (off).")
    parser.add_argument("--active", default=None,
                        help="Active Klass theme colour as R,G,B (default: read from kwinrc).")
    parser.add_argument("--inactive", default=None,
                        help="Inactive Klass theme colour as R,G,B (default: kwinrc or active).")
    parser.add_argument("--lightness", type=float, default=None,
                        help="Opaque theme lightness 0..100 (0 dark, 100 light).")
    parser.add_argument("--mode", choices=["dark", "light"], default=None,
                        help="Compatibility alias: dark -> lightness 0, light -> lightness 100 (used when --lightness is absent).")
    parser.add_argument("--radius", type=int, default=None,
                        help="Window corner radius in px (default: kwinrc [Round-Corners] Size, else 8).")
    parser.add_argument("--inactive-radius", type=int, default=None,
                        help="Inactive/backdrop window radius (default: kwinrc InactiveCornerRadius or radius).")
    parser.add_argument("--theme-name", default="Klass",
                        help="GTK theme id to install (default: Klass).")
    parser.add_argument("--output-dir", default=None,
                        help="Theme root directory (default: $XDG_DATA_HOME/themes); the theme is written to <output-dir>/<theme-name>.")
    parser.add_argument("--base-theme", default="auto",
                        help="Structural base theme: auto (installed We10X if present), none, or a theme name/path.")
    parser.add_argument("--state", default=None,
                        help="State file (default: $XDG_STATE_HOME/klass/gtk-theme.json).")
    parser.add_argument("--no-gsettings", action="store_true",
                        help="Do not read/write org.gnome.desktop.interface gtk-theme via gsettings.")
    parser.add_argument("--kwinrc", default=None, help="kwinrc path used for colour/radius defaults.")
    parser.add_argument("--dry-run", action="store_true",
                        help="Compute and report what would change; do not write anything.")
    parser.add_argument("--print-palette", action="store_true",
                        help="Print the derived palette as JSON and exit without installing.")
    parser.add_argument("--restore", action="store_true",
                        help="Restore previous GTK theme settings and remove the generated Klass theme.")
    parser.add_argument("--json", action="store_true", help="Force JSON output for apply/dry-run summaries.")
    parser.add_argument("--quiet", action="store_true", help="Suppress non-error human output.")
    return parser


def resolve_cli_palette(args):
    defaults = kwin_defaults(args.kwinrc)
    active = parse_rgb(args.active, None) if args.active is not None else defaults["active"]
    if active is None:
        active = defaults["active"]
    inactive = parse_rgb(args.inactive, None) if args.inactive is not None else (defaults["inactive"] if args.inactive is None and args.active is None else active)
    if inactive is None:
        inactive = active
    if args.lightness is not None:
        level = _finite_float(args.lightness)
        lightness = 0.0 if level is None else level
    elif args.mode is not None:
        lightness = 0.0 if args.mode == "dark" else 100.0
    else:
        lightness = 0.0
    lightness = max(0.0, min(100.0, lightness))
    radius = args.radius if args.radius is not None else defaults["radius"]
    inactive_radius = args.inactive_radius if args.inactive_radius is not None else (
        defaults["inactive_radius"] if args.radius is None else args.radius)
    radius = max(0, min(32, int(radius)))
    inactive_radius = max(0, min(32, int(inactive_radius)))
    glass = args.glass == "on"
    return build_palette(active, inactive, lightness=lightness, glass=glass,
                         radius=radius, inactive_radius=inactive_radius), active, inactive, lightness


def print_summary(summary, as_json=False):
    if as_json:
        print(json.dumps(summary, indent=2, sort_keys=True))
        return
    if summary.get("dry_run"):
        print("Klass GTK theme (dry run)")
        print("  theme dir : %s" % summary["theme_dir"])
        print("  palette   : mode=%s glass=%s lightness=%s radius=%s" % (
            summary["mode"], "on" if summary["glass"] else "off", summary["lightness"], summary["radius"]))
        for version, base in summary.get("bases", {}).items():
            print("  base GTK%s : %s" % (version, base or "bundled Klass layer"))
        print("  would change: %s" % (", ".join(summary["would_change"]) or "nothing"))
        if summary.get("would_remove"):
            print("  would remove: %s" % ", ".join(summary["would_remove"]))
        return
    print("Klass GTK theme: %s" % summary["theme_name"])
    print("  theme dir : %s" % summary["theme_dir"])
    print("  palette   : mode=%s glass=%s lightness=%s radius=%s" % (
        summary["mode"], "on" if summary["glass"] else "off", summary["lightness"], summary["radius"]))
    for version, base in summary.get("bases", {}).items():
        print("  base GTK%s : %s" % (version, base or "bundled Klass layer"))
    print("  files changed: %s" % (len(summary.get("changed_files", [])) or "none"))
    print("  settings changed: %s" % (", ".join(summary.get("changed_settings", [])) or "none"))
    if summary.get("changed_gsettings"):
        print("  gsettings gtk-theme updated")


def main(argv=None):
    parser = build_parser()
    args = parser.parse_args(argv)
    if args.output_dir is None:
        args.output_dir = str(xdg_data() / "themes")
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]*", args.theme_name) or args.theme_name in (".", ".."):
        parser.error("--theme-name must be a simple directory name (letters, digits, '.', '_', '-')")
    if args.lightness is not None and not math.isfinite(args.lightness):
        parser.error("--lightness must be a finite number")

    if args.restore:
        result = restore_theme(args)
        if args.json:
            print(json.dumps(result, indent=2, sort_keys=True))
        elif not args.quiet:
            if result.get("restored"):
                prefix = "Would restore" if result.get("dry_run") else "Restored"
                print("%s GTK theme settings (state: %s)" % (prefix, result["state_file"]))
                if result.get("changed_settings"):
                    print("  settings %s: %s" % ("that would change" if result.get("dry_run") else "updated",
                                                ", ".join(result["changed_settings"])))
                if result.get("removed_dirs"):
                    print("  %s theme dirs: %s" % ("would remove" if result.get("dry_run") else "removed",
                                                   ", ".join(result["removed_dirs"])))
                if result.get("changed_gsettings"):
                    print("  gsettings gtk-theme %s" % ("would be restored" if result.get("dry_run") else "restored"))
            else:
                print("Nothing to restore (%s)." % result.get("reason", "no state"))
        return 0

    palette, active, inactive, lightness = resolve_cli_palette(args)
    if args.print_palette:
        report = palette_report(palette)
        print(json.dumps(report, indent=2, sort_keys=True))
        return 0

    summary = apply_theme(args, palette)
    if args.json:
        print(json.dumps(summary, indent=2, sort_keys=True))
    elif not args.quiet:
        print_summary(summary, as_json=False)
    return 0


if __name__ == "__main__":
    sys.exit(main())
