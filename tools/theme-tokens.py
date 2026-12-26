#!/usr/bin/env python3
"""Shared design tokens for Klass.

This module is the single source of truth for Klass's visual tokens and
motion constants:

  * materials: opaque surfaces, inset fields, glass tints, pointer glow and
    the KRunner focus blur,
  * motion: the configured springs with gentle distance timing, arcs,
    direction, making room and gesture thresholds,
  * iconography: symbolic icon sizes, line fills and roles.

The theme helpers import this module directly; no environment switch is
needed.  The module has no third-party dependencies so the isolated theme
tests can import it without PIL or KConfig.

Usage:
    python3 tools/theme-tokens.py --print-tokens
    python3 tools/theme-tokens.py --print-tokens --compact
"""
from __future__ import annotations

import argparse
import json
import sys

# ---------------------------------------------------------------------------
# Materials
# ---------------------------------------------------------------------------

# Opaque surfaces: fully opaque, saturated active-tinted backgrounds.  Klass's application backgrounds keep their
# saturated active-colour tint (18% theme over the dark Klass base, 37-55%
# theme into white for light surfaces) instead of being washed out to a
# neutral white/grey base; users preferred the saturated backgrounds.
PASTEL_TINTS_DARK = {
    "window": 0.18,
    "view": 0.14,
    "button": 0.20,
    "header": 0.22,
    "inactive_header": 0.16,
    "tooltip": 0.22,
    "complementary": 0.28,
    "alternate_delta": 0.06,
}

PASTEL_TINTS_LIGHT = {
    "window": 0.47,
    "view": 0.37,
    "button": 0.49,
    "header": 0.51,
    "inactive_header": 0.45,
    "tooltip": 0.29,
    "complementary": 0.55,
    "alternate_delta": 0.07,
}

PASTEL_BASE_DARK = (35, 35, 35)
PASTEL_BASE_LIGHT = (255, 255, 255)

# Wells: one step deeper than the enclosing Pastel, a hairline border and a
# soft inner shadow: one step deeper than the surrounding surface, with a
# hairline and a soft inner shadow.
WELL_DEPTH = 0.055            # mix toward black on dark, toward the ink on light
WELL_HAIRLINE_ALPHA = 0.18    # border opacity
WELL_INNER_SHADOW_ALPHA = 0.22
WELL_INNER_SHADOW_BLUR = 2.0  # px
WELL_INNER_SHADOW_DEPTH = 1.0 # px

# Frost: surfaces that come and go (popups, menus, tooltips, dialogs,
# notifications, OSDs) and the panel / header / status bars.  Strong blur,
# saturation/brightness/contrast boost, then a 90% opaque tint.
FROST_ALPHA = 0.90
FROST_TRANSLUCENT_ALPHA = 0.78
FROST_BORDER_ALPHA = 0.20
FROST_HIGHLIGHT_ALPHA = 0.14
FROST_SHADOW_ALPHA = 0.28
FROST_BLUR_PX = 28.0
FROST_SATURATION = 1.12
FROST_BRIGHTNESS = 1.04
FROST_CONTRAST = 1.08
FROST_GLASS = {
    # kwinrc [Effect-blurplus] values used as the default for a fresh Klass
    # install (seeded into klass-theme-defaults; Appearance-tab edits win).
    "BlurStrength": 9,
    "BlurFinetune": 10,
    "DockBlurStrength": 9,
    "DockBlurFinetune": 10,
    "BlurSaturationCompensation": True,
    "Saturation": FROST_SATURATION,
    "Brightness": FROST_BRIGHTNESS,
    "Contrast": FROST_CONTRAST,
    "OklabSaturation": True,
    "BlurMenus": True,
    "BlurDocks": True,
    "BlurDecorations": True,
    "TransparentBlur": True,
    "TintAlpha": FROST_ALPHA,
}

# Glaze: controls directly under the pointer (buttons, list/menu items, tabs,
# toggles), lit from the pointer and reacting as it gets closer.
GLAZE_PROXIMITY_RADIUS_PX = 88.0
GLAZE_PROXIMITY_RANGE_PX = 60.0
GLAZE_PROXIMITY_STRENGTH = 0.55
GLAZE_GRADIENT_INNER_ALPHA = 0.20   # ~#0003
GLAZE_GRADIENT_OUTER_ALPHA = 0.07   # ~#0001
GLAZE_HOVER_LIFT = 0.06
GLAZE_ACTIVE_SINK = 0.08
GLAZE_FOCUS_WIDTH_PX = 2.0
GLAZE_TOGGLE_ACCENT = True
GLAZE_FADE_MS = 120
GLAZE_SCALE_MS = 140
GLAZE_CSS_EASE = "linear"
GLAZE_CSS_SCALE_EASE = "cubic-bezier(0.2, 0, 0, 1)"

# Veil: while KRunner is active, blur, desaturation and brightness ramp up
# gradually with distance from KRunner, reaching their maxima at the radius.
# Implemented per pixel in effect-cpp/shaders/klass_corners_core.frag.
VEIL_BLUR_PX = 2.0              # max blur sigma at and beyond the radius
VEIL_SATURATION = 0.50          # down to 50% saturation at and beyond the radius
VEIL_BRIGHTNESS = 0.97
VEIL_RADIUS_PX = 900.0
VEIL_FADE_MS = 160
VEIL_MAX_DESATURATION = 1.0 - VEIL_SATURATION
VEIL_MAX_BRIGHTNESS_DROP = 1.0 - VEIL_BRIGHTNESS
VEIL_TARGET = "KRunner, optional polkit and child popups"

# ---------------------------------------------------------------------------
# Motion
# ---------------------------------------------------------------------------

# Fades only change colour/opacity; anything that moves or changes size uses a
# spring.  Klass keeps the user's configured spring (damping, stiffness,
# epsilon), so its springiness stays intact, and only layers a gentle
# distance-based timing multiplier on top: typical moves keep the configured
# speed, short moves are a bit quicker, very long ones slightly slower.
MOTION_FADE_MS = 120
MOTION_SCALE_MS = 140
MOTION_SCALE_EASE = GLAZE_CSS_SCALE_EASE
MOTION_USES_CONFIGURED_SPRING = True
DISTANCE_TIME_FACTOR_BASE = 0.86       # at 0 px
DISTANCE_TIME_FACTOR_PER_PX = 0.00028  # +0.28 per 1000 px
DISTANCE_TIME_FACTOR_MIN = 0.86
DISTANCE_TIME_FACTOR_MAX = 1.18

# Arcs: when moving/growing on both axes, one axis leads and finishes in 60%
# of the duration; vertical leads by default, horizontal when starting from
# the left/right screen edge; the leading axis swaps on the way back.
ARC_LEADING_FRACTION = 0.60

# Direction: replacing views moves content 72px in the navigation direction;
# the old view fades out during the first 2/3, the new one fades in during
# the last 2/3.
DIRECTION_DISTANCE_PX = 72.0
DIRECTION_OLD_FADE = (0.0, 2.0 / 3.0)
DIRECTION_NEW_FADE = (1.0 / 3.0, 1.0)

# Making room: a leaving item fades out and shrinks to 94%; the remaining
# items close the gap 90 ms later.
MAKING_ROOM_LEAVE_SCALE = 0.94
MAKING_ROOM_GAP_DELAY_MS = 90

# Gestures: complete if past 25% of the way, or if a flick can cover the whole
# remaining way in one second.
GESTURE_COMMIT_FRACTION = 0.25
GESTURE_FLICK_SECONDS = 1.0

# ---------------------------------------------------------------------------
# Iconography
# ---------------------------------------------------------------------------

SYMBOLIC_LINE_WIDTH = 1
SYMBOLIC_SIZES = {
    # size: {drawing, margin, corner_radius, badge}
    16: {"drawing": 12, "margin": 2, "corner_radius": 1, "badge": 7},
    22: {"drawing": 16, "margin": 3, "corner_radius": 1.5, "badge": 9},
    32: {"drawing": 26, "margin": 3, "corner_radius": 2, "badge": 12},
    48: {"drawing": 40, "margin": 4, "corner_radius": 3, "badge": 16},
}
SYMBOLIC_OBJECT_FILL = 0.10
SYMBOLIC_ACTION_ROLE = "accent"
SYMBOLIC_STATE_FILL = 0.25
SYMBOLIC_OFF_GAP = 1
SYMBOLIC_LEVEL_MISSING_OPACITY = 0.40

COLORFUL_APP_BOX = 40
COLORFUL_APP_CANVAS = 48
COLORFUL_APP_MARGIN = 4
COLORFUL_PLACE_HEIGHT_SHARE = 0.75
COLORFUL_FOLDER_DARKEN = 0.10
COLORFUL_PLACE_SIZES = {
    32: {"height": 24, "folder_width": 28, "folder_radius": 2},
    48: {"height": 36, "folder_width": 42, "folder_radius": 2},
    64: {"height": 48, "folder_width": 56, "folder_radius": 3},
    96: {"height": 72, "folder_width": 84, "folder_radius": 4},
}
COLORFUL_MAX_LAYERS = 3
COLORFUL_EDGE_ALPHA = 0.30
COLORFUL_SYMBOL_SHADOW = 0.40
COLORFUL_FOLDER_BACK_DARKEN = 0.40
COLORFUL_FOLDER_SYMBOL = (0x31, 0x36, 0x3B)
COLORFUL_FOLDER_SYMBOL_ALPHA = 0.60


def tokens():
    """Return all tokens as a JSON-serialisable dictionary."""
    data = {
        "materials": {
            "pastel": {
                "opaque": True,
                "base_dark": list(PASTEL_BASE_DARK),
                "base_light": list(PASTEL_BASE_LIGHT),
                "tints_dark": dict(PASTEL_TINTS_DARK),
                "tints_light": dict(PASTEL_TINTS_LIGHT),
            },
            "well": {
                "depth": WELL_DEPTH,
                "hairline_alpha": WELL_HAIRLINE_ALPHA,
                "inner_shadow_alpha": WELL_INNER_SHADOW_ALPHA,
                "inner_shadow_blur_px": WELL_INNER_SHADOW_BLUR,
                "inner_shadow_depth_px": WELL_INNER_SHADOW_DEPTH,
            },
            "frost": {
                "alpha": FROST_ALPHA,
                "translucent_alpha": FROST_TRANSLUCENT_ALPHA,
                "border_alpha": FROST_BORDER_ALPHA,
                "highlight_alpha": FROST_HIGHLIGHT_ALPHA,
                "shadow_alpha": FROST_SHADOW_ALPHA,
                "blur_px": FROST_BLUR_PX,
                "saturation": FROST_SATURATION,
                "brightness": FROST_BRIGHTNESS,
                "contrast": FROST_CONTRAST,
                "glass": dict(FROST_GLASS),
            },
            "glaze": {
                "proximity_radius_px": GLAZE_PROXIMITY_RADIUS_PX,
                "proximity_range_px": GLAZE_PROXIMITY_RANGE_PX,
                "proximity_strength": GLAZE_PROXIMITY_STRENGTH,
                "gradient_inner_alpha": GLAZE_GRADIENT_INNER_ALPHA,
                "gradient_outer_alpha": GLAZE_GRADIENT_OUTER_ALPHA,
                "hover_lift": GLAZE_HOVER_LIFT,
                "active_sink": GLAZE_ACTIVE_SINK,
                "focus_width_px": GLAZE_FOCUS_WIDTH_PX,
                "toggle_accent": GLAZE_TOGGLE_ACCENT,
                "fade_ms": GLAZE_FADE_MS,
                "scale_ms": GLAZE_SCALE_MS,
            },
            "veil": {
                "target": VEIL_TARGET,
                "blur_px": VEIL_BLUR_PX,
                "saturation": VEIL_SATURATION,
                "desaturation": VEIL_MAX_DESATURATION,
                "brightness": VEIL_BRIGHTNESS,
                "radius_px": VEIL_RADIUS_PX,
                "fade_ms": VEIL_FADE_MS,
            },
        },
        "motion": {
            "fade_ms": MOTION_FADE_MS,
            "scale_ms": MOTION_SCALE_MS,
            "spring": {
                "uses_configured_spec": MOTION_USES_CONFIGURED_SPRING,
                "distance_factor_base": DISTANCE_TIME_FACTOR_BASE,
                "distance_factor_per_px": DISTANCE_TIME_FACTOR_PER_PX,
                "distance_factor_min": DISTANCE_TIME_FACTOR_MIN,
                "distance_factor_max": DISTANCE_TIME_FACTOR_MAX,
            },
            "arc": {"leading_fraction": ARC_LEADING_FRACTION},
            "direction": {
                "distance_px": DIRECTION_DISTANCE_PX,
                "old_fade": list(DIRECTION_OLD_FADE),
                "new_fade": list(DIRECTION_NEW_FADE),
            },
            "making_room": {
                "leave_scale": MAKING_ROOM_LEAVE_SCALE,
                "gap_delay_ms": MAKING_ROOM_GAP_DELAY_MS,
            },
            "gestures": {
                "commit_fraction": GESTURE_COMMIT_FRACTION,
                "flick_seconds": GESTURE_FLICK_SECONDS,
            },
        },
        "iconography": {
            "symbolic": {
                "line_width_px": SYMBOLIC_LINE_WIDTH,
                "sizes": {str(k): v for k, v in SYMBOLIC_SIZES.items()},
                "object_fill": SYMBOLIC_OBJECT_FILL,
                "action_role": SYMBOLIC_ACTION_ROLE,
                "state_fill": SYMBOLIC_STATE_FILL,
                "off_gap_px": SYMBOLIC_OFF_GAP,
                "level_missing_opacity": SYMBOLIC_LEVEL_MISSING_OPACITY,
            },
            "colorful": {
                "app_box": COLORFUL_APP_BOX,
                "app_canvas": COLORFUL_APP_CANVAS,
                "app_margin": COLORFUL_APP_MARGIN,
                "place_height_share": COLORFUL_PLACE_HEIGHT_SHARE,
                "folder_darken": COLORFUL_FOLDER_DARKEN,
                "place_sizes": {str(k): v for k, v in COLORFUL_PLACE_SIZES.items()},
                "max_layers": COLORFUL_MAX_LAYERS,
                "edge_alpha": COLORFUL_EDGE_ALPHA,
                "symbol_shadow": COLORFUL_SYMBOL_SHADOW,
                "folder_back_darken": COLORFUL_FOLDER_BACK_DARKEN,
                "folder_symbol": list(COLORFUL_FOLDER_SYMBOL),
                "folder_symbol_alpha": COLORFUL_FOLDER_SYMBOL_ALPHA,
            },
        },
    }
    return data


def distance_time_factor(distance_px):
    """Gentle time multiplier applied to the user's configured spring."""
    d = abs(float(distance_px))
    return max(DISTANCE_TIME_FACTOR_MIN,
               min(DISTANCE_TIME_FACTOR_MAX,
                   DISTANCE_TIME_FACTOR_BASE + DISTANCE_TIME_FACTOR_PER_PX * d))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--print-tokens", action="store_true",
                        help="print the Klass design tokens as JSON")
    parser.add_argument("--compact", action="store_true", help="compact JSON")
    args = parser.parse_args(argv)
    data = tokens()
    if args.compact:
        print(json.dumps(data, separators=(",", ":"), sort_keys=True))
    else:
        print(json.dumps(data, indent=2, sort_keys=True))
    return 0


if __name__ == "__main__":
    sys.exit(main())
