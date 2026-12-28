#!/usr/bin/env python3
"""Build and maintain Klass's single Plasma style ("klass").

The old setup used two Plasma styles: an opaque ``klass-opaque`` style and the
external ``Iridescent-round`` theme for Glass mode.  This tool turns the
bundled, colour-scheme-following Darkly desktoptheme source into one ``klass``
style that contains:

  * glass assets in ``widgets/`` and ``dialogs/`` (translucent, with a visible
    scheme-aware border and a subtle top highlight),
  * extra-transparent ``translucent/`` assets (used by KSvg when background
    contrast/blur is active),
  * fully opaque ``solid/`` assets (used by Plasma panels/tooltips when the
    panel is set to Opaque/Adaptive or a window is maximized), and
  * fully opaque ``opaque/`` assets (non-compositing environments).

All colours still come from ``currentColor``/``ColorScheme-*`` CSS classes, so
the style follows the active KDE colour scheme (dark, light, custom lightness).

``--glass on|auto`` keeps the glass base above.  ``--glass off`` pins *every*
variant, including the base, to opaque surfaces (and disables BlurBehind in
plasmarc), which is what a Glass-off integration should apply to the same
``klass`` theme directory.  No theme switch is needed - only regenerated files.

Corner geometry
---------------
The top-level background frames (``dialogs/background.svg``,
``widgets/background.svg``, ``widgets/panel-background.svg``,
``widgets/tooltip.svg`` and ``widgets/translucentbackground.svg`` plus their
variant copies) are generated with the requested logical corner radius.
KWin's Rounded Corners effect stores its radius in kwinrc as
``[Round-Corners] Size`` (logical pixels, scaled by KWin per output); Plasma
SVG user units are also logical pixels at 1x, so the mapping is 1:1 after
accounting for viewBox scale (the generated SVGs use width == viewBox width).
If kwinrc is unavailable the default is 20 px.

The frame SVGs are rebuilt as clean 9-slice frames: corner element bounds and
side thickness equal the radius (clamped to at least 1 px), centre tiles stay
constant, mask corners are inset by 1 px as required for non-antialiased
shape masks, and hint margins are emitted consistently.  Control-internal
SVGs (buttons, tabs, sliders, ...) are copied verbatim from the source theme;
their small radii are part of the control design, not window corners.  The
exception is ``widgets/lineedit.svg``: the source one paints its fill with
``ColorScheme-ButtonBackground``, which becomes opaque black under the Klass
colour scheme, so text fields (including KRunner's search field) are generated
as the same scheme-following translucent frames with base/hover/focus states.

Usage
-----
    # Build/replace a complete user theme (default path is
    # $XDG_DATA_HOME/plasma/desktoptheme/klass):
    theme-desktoptheme.py --radius 12
    theme-desktoptheme.py --install-dir ~/.local/share/plasma/desktoptheme/klass
    theme-desktoptheme.py --kwinrc ~/.config/kwinrc --glass auto

    # Re-sync corners/brightness in place (idempotent, atomic writes):
    theme-desktoptheme.py --sync-radius
    theme-desktoptheme.py --sync --glass off
    theme-desktoptheme.py --sync --radius 8 --check   # exit 1 if stale

    # Watch kwinrc and keep the installed theme matched to [Round-Corners] Size:
    theme-desktoptheme.py --watch --interval 1

Integration notes
-----------------
* Switch/apply only one Plasma style name: ``klass``.
* On a Glass toggle, run ``theme-desktoptheme.py --sync --glass on|off`` and
  then refresh Plasma (``plasma-apply-desktoptheme klass``) if desired; the
  theme name never changes.
* Whenever the Rounded Corners Size changes (settings UI, ``klass`` theme
  apply, or per-mode overrides), run ``--sync-radius`` (optionally with
  ``--kwinrc``), or run ``--watch`` as a small user service.  Changes are
  detected by content, so repeated calls do not rewrite files.
* The generator only uses the Python standard library and reads the bundled
  ``darkly-fork/desktoptheme`` source tree; it does not need Iridescent-round.
"""
from __future__ import annotations

import argparse
import importlib.util
import json
import math
import os
import re
import signal
import subprocess
import sys
import tempfile
import time
from pathlib import Path

THEME_NAME_DEFAULT = "klass"
THEME_NAME_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._-]{0,127}$")


def validate_theme_name(theme_name, what="theme name") -> str:
    """Return a safe single-component Plasma style name or raise ValueError."""
    if (not isinstance(theme_name, str)
            or not THEME_NAME_RE.fullmatch(theme_name)
            or theme_name in (".", "..")):
        raise ValueError("invalid %s: %r" % (what, theme_name))
    return theme_name


def is_valid_theme_name(theme_name) -> bool:
    try:
        validate_theme_name(theme_name)
        return True
    except ValueError:
        return False


def _load_tokens():
    path = Path(__file__).resolve().parent / "theme-tokens.py"
    spec = importlib.util.spec_from_file_location("theme_tokens", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


tokens = _load_tokens()
DEFAULT_RADIUS = 20.0
MAX_RADIUS = 512.0
CENTER = 32.0
SHADOW = 10.0
MANIFEST_NAME = ".klass-theme.json"

# Glass fill alphas per surface kind.  Variant "translucent" subtracts 0.18.
GLASS_ALPHA = {
    "dialog": 0.64,
    "panel": 0.62,
    "tooltip": 0.68,
    "widget": 0.60,
    "translucent": 0.42,
}
TRANSLUCENT_DELTA = 0.18

GENERATED_SURFACES = (
    # relative path, kind, options
    ("dialogs/background.svg", "dialog", {"thick": False, "mask": True, "shadow": True, "tile_center": True}),
    ("widgets/background.svg", "widget", {"thick": False, "mask": False, "shadow": True, "tile_center": True}),
    ("widgets/panel-background.svg", "panel", {"thick": True, "mask": True, "shadow": True, "tile_center": True}),
    ("widgets/tooltip.svg", "tooltip", {"thick": True, "mask": True, "shadow": True, "tile_center": True}),
    ("widgets/translucentbackground.svg", "translucent", {"thick": True, "mask": True, "shadow": True, "tile_center": True}),
)

VARIANTS = ("solid", "opaque", "translucent")


# ---- small helpers -------------------------------------------------------------------------------


def fmt(value: float) -> str:
    """Compact, exact-enough decimal for SVG attributes/paths."""
    if value == 0:
        return "0"
    if abs(value) < 1e-4:
        # Keep non-zero hint/inset dimensions strictly positive for QRectF validity.
        return f"{value:.8g}"
    text = f"{value:.4f}".rstrip("0").rstrip(".")
    return "0" if text in ("", "-0") else text


def xdg_data_home() -> Path:
    return Path(os.environ.get("XDG_DATA_HOME") or (Path.home() / ".local" / "share"))


def xdg_config_home() -> Path:
    return Path(os.environ.get("XDG_CONFIG_HOME") or (Path.home() / ".config"))


def desktoptheme_root() -> Path:
    return xdg_data_home() / "plasma" / "desktoptheme"


def default_install_dir(theme_name: str) -> Path:
    validate_theme_name(theme_name)
    return desktoptheme_root() / theme_name


def ensure_install_dir_contained(install_dir: Path, root: Path | None = None) -> Path:
    """Resolve an install directory and require it inside the desktoptheme root."""
    root = desktoptheme_root() if root is None else root
    root_resolved = root.resolve(strict=False)
    resolved = Path(install_dir).resolve(strict=False)
    if resolved == root_resolved or not resolved.is_relative_to(root_resolved):
        raise ValueError("theme install directory escapes desktoptheme root: %s" % install_dir)
    return resolved


def default_kwinrc() -> Path:
    return xdg_config_home() / "kwinrc"


def default_source_dir() -> Path:
    here = Path(__file__).resolve().parent
    candidates = [
        here / "desktoptheme",
        here.parent / "darkly-fork" / "desktoptheme",
        here / "darkly-fork" / "desktoptheme",
        Path("/usr/share/klass/desktoptheme"),
    ]
    for candidate in candidates:
        if candidate.is_dir():
            return candidate
    return candidates[0]


def read_kwin_radius(path: Path, default: float = DEFAULT_RADIUS) -> float:
    """Read [Round-Corners] Size from a KConfig/kwinrc file."""
    try:
        text = path.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return default
    section = ""
    value = None
    for raw in text.splitlines():
        line = raw.strip()
        if not line or line[0] in "#;":
            continue
        if line.startswith("[") and line.endswith("]"):
            section = line[1:-1].strip()
            continue
        if section != "Round-Corners" or "=" not in line:
            continue
        key, val = line.split("=", 1)
        if key.strip() != "Size":
            continue
        # KConfig allows an optional inline comment after whitespace/;.
        val = val.split("#", 1)[0].strip().strip('"')
        try:
            num = float(val)
        except (TypeError, ValueError, OverflowError):
            continue
        if math.isfinite(num) and num >= 0:
            value = num
    return default if value is None else value


def normalize_radius(value: float) -> float:
    try:
        number = float(value)
    except (TypeError, ValueError, OverflowError):
        raise ValueError("corner radius must be a non-negative number")
    if not math.isfinite(number) or number < 0:  # NaN/inf or negative
        raise ValueError("corner radius must be a non-negative number")
    return min(number, MAX_RADIUS)


def _kwin_group_values(path: Path, group: str, keys: tuple[str, ...]) -> dict[str, str]:
    try:
        lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
    except OSError:
        return {}
    current = None
    found: dict[str, str] = {}
    for raw in lines:
        line = raw.strip()
        if not line or line[0] in "#;":
            continue
        if line.startswith("[") and line.endswith("]"):
            current = line[1:-1].strip()
            continue
        if current != group or "=" not in raw:
            continue
        key, value = raw.split("=", 1)
        key = key.strip()
        if key in keys:
            found[key] = value.split("#", 1)[0].strip().strip('"')
    return found


def _resolve_write_target(path: Path) -> Path:
    """Resolve symlinks (including parents) so writes update the real target."""
    return Path(path).resolve(strict=False)


def _atomic_write_data(path: Path, data: bytes, mode: int | None = None,
                       default_mode: int = 0o644) -> None:
    target = _resolve_write_target(path)
    target.parent.mkdir(parents=True, exist_ok=True)
    try:
        old_stat = target.stat()
    except OSError:
        old_stat = None
    fd, tmp_name = tempfile.mkstemp(prefix=f".{target.name}.", suffix=".tmp", dir=str(target.parent))
    tmp = Path(tmp_name)
    fd_owned = True
    try:
        final_mode = mode if mode is not None else (
            old_stat.st_mode & 0o7777 if old_stat is not None else default_mode)
        os.fchmod(fd, final_mode)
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


def _set_kwin_group_values(path: Path, group: str, updates: dict[str, str]) -> bool:
    """Update simple scalar keys in one KConfig group, preserving the rest.

    Returns True when the file changed.  Uses a temp file + atomic replace so
    KWin/KConfig never observes a partially written kwinrc.
    """
    try:
        text = path.read_text(encoding="utf-8", errors="surrogateescape")
    except OSError:
        return False
    if text and not text.endswith("\n"):
        text += "\n"
    lines = text.splitlines(keepends=True)
    group_start = None
    group_end = len(lines)
    for i, raw in enumerate(lines):
        stripped = raw.strip()
        if stripped.startswith("[") and stripped.endswith("]"):
            if group_start is not None:
                group_end = i
                break
            if stripped[1:-1].strip() == group:
                group_start = i
    changed = False
    if group_start is None:
        if lines and lines[-1].strip():
            lines.append("\n")
        lines.append(f"[{group}]\n")
        group_start = len(lines) - 1
        group_end = len(lines)
    pending = dict(updates)
    for i in range(group_start + 1, group_end):
        raw = lines[i]
        stripped = raw.strip()
        if not stripped or stripped[0] in "#;" or "=" not in raw:
            continue
        key = raw.split("=", 1)[0].strip()
        if key not in pending:
            continue
        newline = raw.endswith("\r\n") and "\r\n" or "\n"
        new_raw = f"{key}={pending.pop(key)}{newline}"
        if raw.rstrip("\r\n") != new_raw.rstrip("\r\n"):
            lines[i] = new_raw
            changed = True
    if pending:
        insert_at = group_end
        while insert_at > group_start + 1 and not lines[insert_at - 1].strip():
            insert_at -= 1
        additions = [f"{k}={v}\n" for k, v in pending.items()]
        lines[insert_at:insert_at] = additions
        changed = True
    if not changed:
        return False
    _atomic_write_data(path, "".join(lines).encode("utf-8", "surrogateescape"))
    return True


def sync_glass_corner_radius(kwinrc: Path, radius: float, glass_mode: str) -> bool:
    """Keep Glass's blur radius on Plasma windows aligned with the style corners.

    Plasma backgrounds (KRunner, dialogs, popups) are rounded by the style SVG
    itself while the Glass effect rounds its blurred backdrop with its own
    window top/bottom corner radius.  If those differ, the blur corners poke
    out past (or leave gaps inside) the SVG corners.  Only touch the Glass
    window radii when Glass is active and they are configured explicitly (not
    "use declared corner radius", where the declared value wins).
    """
    if glass_mode not in ("auto", "on"):
        return False
    values = _kwin_group_values(kwinrc, "Effect-blurplus",
                                ("TopCornerRadius", "BottomCornerRadius", "UseDeclaredCornerRadius"))
    if not values:
        return False
    if values.get("UseDeclaredCornerRadius", "false").lower() in ("true", "1", "yes", "on"):
        return False
    wanted = fmt(radius)
    updates = {}
    for key in ("TopCornerRadius", "BottomCornerRadius"):
        current = values.get(key)
        try:
            if current is not None and abs(float(current) - float(radius)) < 1e-6:
                continue
        except ValueError:
            pass
        updates[key] = wanted
    if not updates:
        return False
    if not _set_kwin_group_values(kwinrc, "Effect-blurplus", updates):
        return False
    try:
        subprocess.run(
            ["qdbus6", "org.kde.KWin", "/Effects", "org.kde.kwin.Effects.reconfigureEffect", "glassfix"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=2, check=False,
        )
    except Exception:
        pass
    return True


# ---- SVG generation ------------------------------------------------------------------------------


def corner_fill_path(r: float, tile: float) -> str:
    """Top-left corner tile region of a rounded rectangle (canonical local coords).

    ``tile`` is normally equal to ``r``.  Masks use a slightly smaller arc
    radius than their tile thickness so the mask covers the antialiased SVG
    edge at the corners.
    """
    if r <= 0:
        return f"M 0,0 H {fmt(tile)} V {fmt(tile)} H 0 Z"
    return (
        f"M 0,{fmt(r)} A {fmt(r)},{fmt(r)} 0 0 1 {fmt(r)},0 "
        f"L {fmt(tile)},0 L {fmt(tile)},{fmt(tile)} L 0,{fmt(tile)} Z"
    )


def corner_band_path(r: float) -> str | None:
    """1 px band along the outside arc of the canonical top-left corner."""
    if r <= 1:
        return None
    ri = r - 1.0
    return (
        f"M 0,{fmt(r)} A {fmt(r)},{fmt(r)} 0 0 1 {fmt(r)},0 "
        f"L {fmt(r)},1 A {fmt(ri)},{fmt(ri)} 0 0 0 1,{fmt(r)} Z"
    )


def mask_fill_attrs() -> str:
    # KSvg/Plasma require mask elements to be plain opaque black; never a
    # colour-scheme class, currentColor, opacity, or gradient.
    return 'fill="#000000"'


def fill_attrs(alpha: float) -> str:
    return (
        'fill="currentColor" class="ColorScheme-Background" '
        f'fill-opacity="{fmt(alpha)}"'
    )


def border_attrs(opacity: float) -> str:
    return (
        'fill="currentColor" class="ColorScheme-Text" '
        f'fill-opacity="{fmt(opacity)}"'
    )


def corner_group(prefix: str, name: str, x: float, y: float, tile: float, r: float,
                 alpha: float, border_op: float, mask: bool) -> str:
    """A corner element with exact [x, x+tile] x [y, y+tile] bounds.

    Canonical geometry is authored for the top-left corner in local [0,tile];
    other corners mirror it with a transform, so element bounds stay exact.
    """
    if name == "topleft":
        transform = f"translate({fmt(x)},{fmt(y)})"
    elif name == "topright":
        transform = f"translate({fmt(x + tile)},{fmt(y)}) scale(-1,1)"
    elif name == "bottomleft":
        transform = f"translate({fmt(x)},{fmt(y + tile)}) scale(1,-1)"
    else:  # bottomright
        transform = f"translate({fmt(x + tile)},{fmt(y + tile)}) scale(-1,-1)"

    if mask:
        body = f'    <path d="{corner_fill_path(r, tile)}" fill="#000000" />'
    else:
        body = f'    <path d="{corner_fill_path(r, tile)}" {fill_attrs(alpha)} />'
        if border_op > 0:
            band = corner_band_path(r)
            if band is None:
                band = f"M 0,0 H {fmt(tile)} V {fmt(tile)} H 0 Z"
            body += f'\n    <path d="{band}" {border_attrs(border_op)} />'
    return (
        f'  <g id="{prefix}{name}" transform="{transform}">\n'
        f"{body}\n"
        f"  </g>"
    )


def rect(x: float, y: float, w: float, h: float, attrs: str) -> str:
    return (
        f'    <rect x="{fmt(x)}" y="{fmt(y)}" width="{fmt(w)}" height="{fmt(h)}" '
        f"{attrs} />"
    )


def frame_block(prefix: str, ox: float, oy: float, radius: float, center: float,
                alpha: float, border_op: float, highlight_op: float,
                mask: bool = False, tile: float | None = None,
                inner_shadow_op: float = 0.0) -> tuple[str, float, float]:
    """Emit a 9-slice rounded frame block; returns (svg, width, height)."""
    r = max(0.0, radius)
    tile = max(r, 1.0) if tile is None else tile
    wf = 2.0 * tile + center
    hf = wf
    out: list[str] = []
    side_fill = mask_fill_attrs() if mask else fill_attrs(alpha)

    # sides (each contains its fill plus an inner border/highlight, clipped to the tile bounds)
    top = [
        f'  <g id="{prefix}top">',
        rect(ox + tile, oy, center, tile, side_fill),
    ]
    if not mask:
        top.append(rect(ox + tile, oy, center, 1, border_attrs(border_op)))
        if highlight_op > 0 and tile > 2:
            top.append(rect(ox + tile, oy + 1, center, 1,
                            f'fill="#ffffff" fill-opacity="{fmt(highlight_op)}"'))
        if inner_shadow_op > 0 and tile > 3:
            top.append(rect(ox + tile, oy + 2, center, 1,
                            f'fill="#000000" fill-opacity="{fmt(inner_shadow_op * 0.55)}"'))
            if tile > 4:
                top.append(rect(ox + tile, oy + 3, center, 1,
                                f'fill="#000000" fill-opacity="{fmt(inner_shadow_op * 0.25)}"'))
    top.append("  </g>")
    out.append("\n".join(top))

    bottom = [
        f'  <g id="{prefix}bottom">',
        rect(ox + tile, oy + tile + center, center, tile, side_fill),
    ]
    if not mask:
        bottom.append(rect(ox + tile, oy + 2 * tile + center - 1, center, 1, border_attrs(border_op)))
    bottom.append("  </g>")
    out.append("\n".join(bottom))

    left = [
        f'  <g id="{prefix}left">',
        rect(ox, oy + tile, tile, center, side_fill),
    ]
    if not mask:
        left.append(rect(ox, oy + tile, 1, center, border_attrs(border_op)))
        if highlight_op > 0 and tile > 2:
            left.append(rect(ox + 1, oy + tile, 1, center,
                             f'fill="#ffffff" fill-opacity="{fmt(highlight_op * 0.6)}"'))
        if inner_shadow_op > 0 and tile > 3:
            left.append(rect(ox + 2, oy + tile, 1, center,
                             f'fill="#000000" fill-opacity="{fmt(inner_shadow_op * 0.45)}"'))
    left.append("  </g>")
    out.append("\n".join(left))

    right = [
        f'  <g id="{prefix}right">',
        rect(ox + tile + center, oy + tile, tile, center, side_fill),
    ]
    if not mask:
        right.append(rect(ox + 2 * tile + center - 1, oy + tile, 1, center, border_attrs(border_op)))
    right.append("  </g>")
    out.append("\n".join(right))

    out.append(
        f'  <rect id="{prefix}center" x="{fmt(ox + tile)}" y="{fmt(oy + tile)}" '
        f'width="{fmt(center)}" height="{fmt(center)}" {side_fill} />'
    )

    for name, cx, cy in (
        ("topleft", ox, oy),
        ("topright", ox + tile + center, oy),
        ("bottomleft", ox, oy + tile + center),
        ("bottomright", ox + tile + center, oy + tile + center),
    ):
        out.append(corner_group(prefix, name, cx, cy, tile, r, alpha, border_op, mask))

    return "\n".join(out), wf, hf


def shadow_gradient_defs(shadow_op: float, tile: float) -> str:
    """Gradients for a shadow frame whose tiles are (tile + SHADOW) thick.

    The tiles extend ``tile`` px under the (rounded) window edge and SHADOW px
    outside it; the visible shadow fades over the outer SHADOW px.  It must be
    zero underneath the frame itself: Klass's frames are translucent in Glass
    mode, so a shadow carried under the frame edge would show through as a
    dark band/outline the width of the corner radius.  The gradient has a hard
    cutoff at the window edge (duplicate stops), keeping the shadow only outside
    the frame while blending exactly at the side/corner seams.  The radial
    corner gradients are centred on the rounded corner's arc centre.
    """
    total = tile + SHADOW
    inner = min(1.0, max(0.0, tile / total))
    outer = SHADOW / total
    defs = []
    # Each gradient is expressed in the side element's own local coordinates
    # (top-left = 0,0; bottom-right = 1,1) and matches the corner radial
    # gradients at both tile seams.  Orientation: top/left start at the outer
    # shadow edge and end under the frame; bottom/right start under the frame
    # and end at the outer shadow edge.
    for name, x1, y1, x2, y2 in (
        # top: y=0 outer edge (transparent), y=SHADOW window edge, y=total under frame
        ("top", 0, 0, 0, 1),
        # bottom: y=0 under frame, y=tile window edge, y=total outer edge
        ("bottom", 0, 0, 0, 1),
        # left: x=0 outer edge, x=SHADOW window edge, x=total under frame
        ("left", 0, 0, 1, 0),
        # right: x=0 under frame, x=tile window edge, x=total outer edge
        ("right", 0, 0, 1, 0),
    ):
        if name in ("top", "left"):
            stops = [
                (0.0, 0.0),
                (outer, 1.0),
                (outer, 0.0),
                (1.0, 0.0),
            ]
        else:
            stops = [
                (0.0, 0.0),
                (inner, 0.0),
                (inner, 1.0),
                (1.0, 0.0),
            ]
        stop_svg = "\n".join(
            f'      <stop offset="{fmt(pos)}" stop-color="#000000" stop-opacity="{fmt(shadow_op * op)}" />'
            for pos, op in stops
            if pos <= 1.0
        )
        defs.append(
            f'    <linearGradient id="shadow-grad-{name}" x1="{x1}" y1="{y1}" x2="{x2}" y2="{y2}">\n'
            f"{stop_svg}\n"
            f"    </linearGradient>"
        )
    for name, cx, cy in (
        ("topleft", 1, 1),
        ("topright", 0, 1),
        ("bottomleft", 1, 0),
        ("bottomright", 0, 0),
    ):
        # r=0..inner is under the rounded frame corner; the shadow lives only
        # in the outer quarter-ring (r=inner..1).
        stop_svg = "\n".join(
            f'      <stop offset="{fmt(pos)}" stop-color="#000000" stop-opacity="{fmt(shadow_op * op)}" />'
            for pos, op in (
                (0.0, 0.0),
                (inner, 0.0),
                (inner, 1.0),
                (1.0, 0.0),
            )
        )
        defs.append(
            f'    <radialGradient id="shadow-grad-{name}" cx="{cx}" cy="{cy}" r="1">\n'
            f"{stop_svg}\n"
            f"    </radialGradient>"
        )
    return "\n".join(defs)


def shadow_block(ox: float, oy: float, center: float, tile: float) -> tuple[str, float, float]:
    total = tile + SHADOW
    block = 2.0 * total + center
    out = [
        f'  <rect id="shadow-topleft" x="{fmt(ox)}" y="{fmt(oy)}" width="{fmt(total)}" height="{fmt(total)}" fill="url(#shadow-grad-topleft)" />',
        f'  <rect id="shadow-topright" x="{fmt(ox + total + center)}" y="{fmt(oy)}" width="{fmt(total)}" height="{fmt(total)}" fill="url(#shadow-grad-topright)" />',
        f'  <rect id="shadow-bottomleft" x="{fmt(ox)}" y="{fmt(oy + total + center)}" width="{fmt(total)}" height="{fmt(total)}" fill="url(#shadow-grad-bottomleft)" />',
        f'  <rect id="shadow-bottomright" x="{fmt(ox + total + center)}" y="{fmt(oy + total + center)}" width="{fmt(total)}" height="{fmt(total)}" fill="url(#shadow-grad-bottomright)" />',
        f'  <rect id="shadow-top" x="{fmt(ox + total)}" y="{fmt(oy)}" width="{fmt(center)}" height="{fmt(total)}" fill="url(#shadow-grad-top)" />',
        f'  <rect id="shadow-bottom" x="{fmt(ox + total)}" y="{fmt(oy + total + center)}" width="{fmt(center)}" height="{fmt(total)}" fill="url(#shadow-grad-bottom)" />',
        f'  <rect id="shadow-left" x="{fmt(ox)}" y="{fmt(oy + total)}" width="{fmt(total)}" height="{fmt(center)}" fill="url(#shadow-grad-left)" />',
        f'  <rect id="shadow-right" x="{fmt(ox + total + center)}" y="{fmt(oy + total)}" width="{fmt(total)}" height="{fmt(center)}" fill="url(#shadow-grad-right)" />',
        f'  <rect id="shadow-center" x="{fmt(ox + total)}" y="{fmt(oy + total)}" width="{fmt(center)}" height="{fmt(center)}" fill="#000000" fill-opacity="0" />',
    ]
    return "\n".join(out), block, block


STYLE_BLOCK = """    <style type="text/css" id="current-color-scheme">
      .ColorScheme-Text { color:#232629; stop-color:#232629; }
      .ColorScheme-Background { color:#eff0f1; stop-color:#eff0f1; }
      .ColorScheme-ButtonBackground { color:#eff0f1; stop-color:#eff0f1; }
      .ColorScheme-Highlight { color:#3daee9; stop-color:#3daee9; }
      .ColorScheme-NegativeText { color:#da4453; stop-color:#da4453; }
      .ColorScheme-PositiveText { color:#27ae60; stop-color:#27ae60; }
      .ColorScheme-NeutralText { color:#f67400; stop-color:#f67400; }
    </style>"""


def hint_rects(kind: str, opts: dict, radius: float) -> list[tuple[str, float, float]]:
    """(id, width, height) for every hint rectangle. Only dimensions matter to KSvg."""
    hints: list[tuple[str, float, float]] = []
    tile = max(radius, 1.0) if radius >= 1.0 else 1.0

    if kind == "widget":
        # Content margin tracks the corner radius, as in the bundled source.
        hints += [
            ("hint-top-margin", 4.0, tile),
            ("hint-bottom-margin", 4.0, tile),
            ("hint-left-margin", tile, 4.0),
            ("hint-right-margin", tile, 4.0),
        ]
    else:
        # Panel/dialog/tooltip content padding stays 4 px; corner tiles grow with the radius.
        hints += [
            ("hint-top-margin", 4.0, 4.0),
            ("hint-bottom-margin", 4.0, 4.0),
            ("hint-left-margin", 4.0, 4.0),
            ("hint-right-margin", 4.0, 4.0),
        ]
        eps = 1e-6
        hints += [
            ("hint-top-inset", 4.0, eps),
            ("hint-bottom-inset", 4.0, eps),
            ("hint-left-inset", eps, 4.0),
            ("hint-right-inset", eps, 4.0),
        ]

    if opts.get("tile_center"):
        hints.append(("hint-tile-center", 7.0 if kind == "widget" else 5.0, 7.0 if kind == "widget" else 5.0))

    if opts.get("thick"):
        hints += [
            ("thick-hint-top-margin", 4.0, 8.0),
            ("thick-hint-bottom-margin", 4.0, 8.0),
            ("thick-hint-left-margin", 4.0, 8.0),
            ("thick-hint-right-margin", 4.0, 8.0),
        ]

    if opts.get("shadow"):
        eps = 1e-6
        hints += [
            ("shadow-hint-top-margin", 2.0, SHADOW),
            ("shadow-hint-bottom-margin", 2.0, SHADOW),
            ("shadow-hint-left-margin", SHADOW, 2.0),
            ("shadow-hint-right-margin", SHADOW, 2.0),
            ("shadow-hint-top-inset", 2.0, eps),
            ("shadow-hint-bottom-inset", 2.0, eps),
            ("shadow-hint-left-inset", eps, 2.0),
            ("shadow-hint-right-inset", eps, 2.0),
        ]
    return hints


def build_surface_svg(kind: str, radius: float, style: dict, opts: dict) -> str:
    """Generate one top-level background SVG with exact 9-slice geometry."""
    r = max(0.0, radius)
    if r < 1.0:
        # KWin's Size is an integer; anything below 1 px is a square 1 px tile.
        r = 0.0
    tile = max(r, 1.0)
    center = CENTER
    alpha = float(style["alpha"])
    border_op = float(style["border"])
    highlight_op = float(style["highlight"])
    shadow_op = float(style["shadow"])

    blocks: list[str] = []
    cursor_x = 0.0
    gap = 4.0
    max_h = 0.0

    def add_block(svg: str, w: float, h: float) -> None:
        nonlocal cursor_x, max_h
        blocks.append(svg)
        cursor_x += w + gap
        max_h = max(max_h, h)

    if opts.get("shadow"):
        svg, w, h = shadow_block(cursor_x, 0.0, center, tile)
        add_block(svg, w, h)

    main_x = cursor_x
    svg, w, h = frame_block("", main_x, 0.0, r, center, alpha, border_op, highlight_op)
    add_block(svg, w, h)

    if opts.get("thick"):
        svg, w, h = frame_block("thick-", cursor_x, 0.0, r, center, alpha, border_op, highlight_op)
        add_block(svg, w, h)

    if opts.get("mask"):
        mask_r = max(0.0, r - 1.0) if r >= 1.0 else 0.0
        # Mask tiles keep the frame's corner thickness; only the rounded arc
        # radius is 1 px smaller so the non-antialiased mask never clips the
        # antialiased SVG edge. Every mask piece is plain opaque black.
        svg, w, h = frame_block("mask-", cursor_x, 0.0, mask_r, center, 1.0, 0.0, 0.0,
                                mask=True, tile=tile)
        add_block(svg, w, h)

    base_w = max(0.0, cursor_x - gap)
    base_h = max_h

    # Reserve a clean strip for hint rectangles so they cannot overlap frame elements.
    hint_layout: list[tuple[str, float, float, float]] = []
    hx = 0.0
    max_hint_h = 0.0
    for hid, hw, hh in hint_rects(kind, opts, r):
        hint_layout.append((hid, hx, hw, hh))
        step = max(hw, 4.0) + 2.0
        hx += step
        max_hint_h = max(max_hint_h, hh)
    hint_top = base_h + gap
    canvas_w = max(base_w, max(0.0, hx - 2.0))
    canvas_h = hint_top + max_hint_h + gap

    defs = [STYLE_BLOCK]
    if opts.get("shadow"):
        defs.append(shadow_gradient_defs(shadow_op, tile))

    out = [
        '<?xml version="1.0" encoding="UTF-8"?>',
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{fmt(canvas_w)}" height="{fmt(canvas_h)}" '
        f'viewBox="0 0 {fmt(canvas_w)} {fmt(canvas_h)}" version="1.1">',
        "  <defs>",
        *defs,
        "  </defs>",
        *blocks,
    ]
    for i, (hid, x, w, h) in enumerate(hint_layout):
        colour = "#ff00ff" if not hid.startswith("shadow-") and not hid.startswith("thick-") else ("#800080" if hid.startswith("thick-") else "#00ff00")
        if "inset" in hid:
            colour = "#00ff00"
        out.append(
            f'  <rect id="{hid}" x="{fmt(x)}" y="{fmt(hint_top)}" width="{fmt(w)}" height="{fmt(h)}" '
            f'fill="{colour}" />'
        )
    out.append("</svg>")
    return "\n".join(out) + "\n"


LINEEDIT_MAX_RADIUS = 6.0


def build_lineedit_svg(radius: float, glass_mode: str) -> str:
    """Generate the Plasma text-field/widget asset (widgets/lineedit.svg).

    The bundled Darkly lineedit is a legacy hard-coded asset: its base fill uses
    ``ColorScheme-ButtonBackground``, which resolves to opaque black under the
    Klass colour scheme (0,0,0 with a low alpha that KSvg drops), so KRunner's
    search field and other Plasma text fields become solid black slabs whenever
    Glass is enabled.  Build the control as a normal scheme-following 9-slice
    instead, with the base/hover/focus prefixes KSvg's TextField requests.

    The field keeps a small, fixed-ish corner radius (never the full window
    radius) and uses the same translucent fill/border/highlight language as the
    generated surfaces.  Hover/focus are transparent overlays (no second fill)
    so focusing a field does not darken it twice.
    """
    r = min(max(0.0, radius), LINEEDIT_MAX_RADIUS)
    if r < 1.0:
        r = 0.0
    tile = max(r, 1.0)
    center = CENTER
    glass = glass_mode in ("auto", "on")
    base_style = style_for("widget", "translucent", glass_mode)
    base_alpha = float(base_style["alpha"])
    base_border = float(base_style["border"])
    base_highlight = float(base_style["highlight"])
    if glass:
        hover_border, hover_highlight = 0.46, 0.20
        focus_border, focus_highlight = 0.56, 0.22
    else:
        hover_border, hover_highlight = 0.26, 0.12
        focus_border, focus_highlight = 0.38, 0.14

    # Inset field: one step deeper than the surface around it, with a hairline
    # and a soft inner shadow; focus stays a transparent overlay.
    if glass:
        base_alpha = tokens.FROST_ALPHA
    base_border = max(base_border, 0.30)
    base_highlight = max(base_highlight, 0.14)
    hover_border, hover_highlight = 0.44, 0.18
    focus_border, focus_highlight = 0.62, 0.22
    well_shadow = tokens.WELL_INNER_SHADOW_ALPHA
    states = (
        ("base", base_alpha, base_border, base_highlight),
        ("hover", 0.0, hover_border, hover_highlight),
        ("focus", 0.0, focus_border, focus_highlight),
    )

    blocks: list[str] = []
    placements: list[tuple[str, float]] = []
    cursor_x = 0.0
    gap = 4.0
    max_h = 0.0
    for prefix, alpha, border_op, highlight_op in states:
        svg, w, h = frame_block(prefix + "-", cursor_x, 0.0, r, center,
                                alpha, border_op, highlight_op,
                                inner_shadow_op=well_shadow if prefix == "base" else 0.0)
        blocks.append(svg)
        placements.append((prefix, cursor_x))
        cursor_x += w + gap
        max_h = max(max_h, h)
    base_w = max(0.0, cursor_x - gap)

    eps = 1e-6
    hint_layout: list[tuple[str, float, float]] = []
    hx = 0.0
    max_hint_h = 0.0
    for prefix, ox in placements:
        margin = tile if prefix == "base" else eps
        for hid, hw, hh in (
            (f"{prefix}-hint-top-margin", 2.0, margin),
            (f"{prefix}-hint-bottom-margin", 2.0, margin),
            (f"{prefix}-hint-left-margin", margin, 2.0),
            (f"{prefix}-hint-right-margin", margin, 2.0),
        ):
            hint_layout.append((hid, hx, hw, hh))
            hx += max(hw, 4.0) + 2.0
            max_hint_h = max(max_hint_h, hh)
    for hid, hw, hh in (("hint-focus-over-base", 2.0, 2.0), ("hint-tile-center", 5.0, 5.0)):
        hint_layout.append((hid, hx, hw, hh))
        hx += max(hw, 4.0) + 2.0
        max_hint_h = max(max_hint_h, hh)

    hint_top = max_h + gap
    canvas_w = max(base_w, max(0.0, hx - 2.0))
    canvas_h = hint_top + max_hint_h + gap
    out = [
        '<?xml version="1.0" encoding="UTF-8"?>',
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{fmt(canvas_w)}" height="{fmt(canvas_h)}" '
        f'viewBox="0 0 {fmt(canvas_w)} {fmt(canvas_h)}" version="1.1">',
        "  <defs>",
        STYLE_BLOCK,
        "  </defs>",
        *blocks,
    ]
    for hid, x, w, h in hint_layout:
        out.append(
            f'  <rect id="{hid}" x="{fmt(x)}" y="{fmt(hint_top)}" width="{fmt(w)}" height="{fmt(h)}" '
            f'fill="#ff00ff" />'
        )
    out.append("</svg>")
    return "\n".join(out) + "\n"


# ---- theme assembly ------------------------------------------------------------------------------


def style_for(kind: str, variant: str, glass_mode: str) -> dict:
    """Pick fill/border/shadow opacity for a surface variant."""
    glass = glass_mode in ("auto", "on")
    opaque_variant = variant in ("solid", "opaque")
    if opaque_variant or not glass:
        return {"alpha": 1.0, "border": 0.14 if not glass else 0.13, "highlight": 0.08, "shadow": 0.24}
    # Keep the classic per-surface Glass alphas (panel 62%, dialog 64%,
    # tooltip 68%, widget 60%, translucent +18% less) and add the tuned
    # hairline/highlight/shadow values on top.
    base = GLASS_ALPHA[kind]
    alpha = base if variant == "base" else max(0.24, base - TRANSLUCENT_DELTA)
    return {"alpha": round(alpha, 3), "border": tokens.FROST_BORDER_ALPHA,
            "highlight": tokens.FROST_HIGHLIGHT_ALPHA, "shadow": tokens.FROST_SHADOW_ALPHA}


def version_from_source(source_dir: Path, override: str | None) -> str:
    if override:
        return override
    for candidate in (source_dir.parent / "VERSION", source_dir / "VERSION"):
        try:
            text = candidate.read_text(encoding="utf-8").strip()
            if text:
                return text.splitlines()[0]
        except OSError:
            pass
    return "1.0"


def metadata_for(source_dir: Path, theme_name: str, version: str) -> str:
    template = source_dir / "metadata.json.in"
    if template.is_file():
        try:
            data = json.loads(template.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError):
            data = {}
    else:
        data = {}
    plugin = data.setdefault("KPlugin", {})
    data.setdefault("KPackageStructure", "Plasma/Theme")
    data.setdefault("X-Plasma-API", "5.0")
    plugin.setdefault("Authors", [{"Email": "serabali10050@gmail.com", "Name": "Bali10050"}])
    plugin["Category"] = "Plasma Theme"
    plugin["Description"] = (
        "Klass Plasma style: colour-scheme-following translucent Glass surfaces "
        "with opaque solid fallbacks and corners matched to KWin's Rounded Corners setting."
    )
    plugin["EnabledByDefault"] = True
    plugin["Id"] = theme_name
    plugin["License"] = plugin.get("License", "GPLv2")
    plugin["Name"] = "Klass" if theme_name == "klass" else theme_name
    plugin["Version"] = version
    plugin.setdefault("Website", "https://github.com/NJMRgit/Klass")
    return json.dumps(data, indent=4, ensure_ascii=False) + "\n"


def plasmarc_for(glass_mode: str) -> str:
    blur = "true" if glass_mode in ("auto", "on") else "false"
    return (
        "[BlurBehindEffect]\n"
        f"enabled={blur}\n"
        "\n"
        "[Settings]\n"
        "FallbackTheme=breeze\n"
        "\n"
        "[AdaptiveTransparency]\n"
        "enabled=true\n"
    )


def build_theme_files(source_dir: Path, theme_name: str, radius: float, glass_mode: str,
                      version: str, include_extras: bool) -> dict[str, bytes]:
    validate_theme_name(theme_name)
    files: dict[str, bytes] = {}

    for rel, kind, opts in GENERATED_SURFACES:
        style_opts = style_for(kind, "base", glass_mode)
        files[rel] = build_surface_svg(kind, radius, style_opts, opts).encode("utf-8")
    for variant in VARIANTS:
        for rel, kind, opts in GENERATED_SURFACES:
            style_opts = style_for(kind, variant, glass_mode)
            files[f"{variant}/{rel}"] = build_surface_svg(kind, radius, style_opts, opts).encode("utf-8")

    # Control-internal assets normally come verbatim from the source theme,
    # except lineedit.svg: its legacy ButtonBackground fill turns into an opaque
    # black block under the Klass scheme, so it is generated like the frames.
    files["widgets/lineedit.svg"] = build_lineedit_svg(radius, glass_mode).encode("utf-8")

    files["metadata.json"] = metadata_for(source_dir, theme_name, version).encode("utf-8")
    files["plasmarc"] = plasmarc_for(glass_mode).encode("utf-8")

    if include_extras:
        skipped_top = set(VARIANTS)
        skip_names = {"CMakeLists.txt", "metadata.json.in", "metadata.json", "metadata.desktop", MANIFEST_NAME}
        for root, dirs, names in os.walk(source_dir):
            rel_root = Path(root).relative_to(source_dir)
            if rel_root.parts and rel_root.parts[0] in skipped_top:
                dirs[:] = []
                continue
            dirs[:] = sorted(d for d in dirs if not d.startswith(".") and not (not rel_root.parts and d in VARIANTS))
            for name in sorted(names):
                if name.startswith(".") or name in skip_names or name.endswith(".in"):
                    continue
                rel = (rel_root / name).as_posix()
                if rel in files:
                    continue
                try:
                    files[rel] = (Path(root) / name).read_bytes()
                except OSError:
                    continue

    manifest = {
        "schema": 1,
        "theme": theme_name,
        "radius": radius,
        "glass": glass_mode,
        "version": version,
        "generator": "tools/theme-desktoptheme.py",
    }
    files[MANIFEST_NAME] = (json.dumps(manifest, indent=2, sort_keys=True) + "\n").encode("utf-8")
    return files


# ---- atomic file output --------------------------------------------------------------------------


def atomic_write_bytes(path: Path, data: bytes) -> None:
    _atomic_write_data(path, data, default_mode=0o644)


def _safe_install_path(install_dir: Path, rel: str) -> Path:
    if not isinstance(rel, str) or not rel:
        raise ValueError("invalid theme file path: %r" % (rel,))
    raw_parts = rel.split("/")
    if rel.startswith("/") or "\\" in rel or any(part in ("", ".", "..") for part in raw_parts):
        raise ValueError("invalid theme file path: %r" % (rel,))
    root_resolved = install_dir.resolve(strict=False)
    target = install_dir / Path(*raw_parts)
    resolved = target.resolve(strict=False)
    if resolved == root_resolved or not resolved.is_relative_to(root_resolved):
        raise ValueError("theme file escapes install directory: %r" % (rel,))
    return target


def compare_or_write(install_dir: Path, files: dict[str, bytes], check: bool) -> tuple[list[str], int]:
    changed: list[str] = []
    unchanged = 0
    for rel in sorted(files):
        data = files[rel]
        path = _safe_install_path(install_dir, rel)
        try:
            if path.is_file() and path.read_bytes() == data:
                unchanged += 1
                continue
        except OSError:
            pass
        changed.append(rel)
        if not check:
            atomic_write_bytes(path, data)
    return changed, unchanged


def read_manifest(install_dir: Path) -> dict:
    try:
        data = json.loads((install_dir / MANIFEST_NAME).read_text(encoding="utf-8"))
        return data if isinstance(data, dict) else {}
    except (OSError, ValueError):
        return {}


def existing_generated_theme(install_dir: Path, theme_name: str) -> bool:
    if not install_dir.is_dir():
        return False
    if (install_dir / MANIFEST_NAME).is_file():
        return True
    try:
        meta = json.loads((install_dir / "metadata.json").read_text(encoding="utf-8"))
        if not isinstance(meta, dict):
            return False
        kplugin = meta.get("KPlugin")
        return isinstance(kplugin, dict) and kplugin.get("Id") == theme_name
    except (OSError, ValueError):
        return False


# ---- commands ------------------------------------------------------------------------------------


def _manifest_theme(manifest: dict, fallback: str) -> str:
    value = manifest.get("theme") if isinstance(manifest, dict) else None
    if is_valid_theme_name(value):
        return value
    return fallback


def _manifest_radius(manifest: dict, fallback: float) -> float:
    value = manifest.get("radius") if isinstance(manifest, dict) else None
    if (isinstance(value, (int, float)) and not isinstance(value, bool)
            and math.isfinite(value) and value >= 0):
        return float(value)
    return fallback


def resolve_config(args: argparse.Namespace, sync: bool) -> dict:
    """Resolve theme name/install dir/radius/glass for build or sync."""
    explicit_install = bool(args.install_dir)
    install_dir = Path(args.install_dir).expanduser() if explicit_install else None
    if args.theme_name is not None:
        theme_name = validate_theme_name(args.theme_name)
    else:
        theme_name = THEME_NAME_DEFAULT
    root = desktoptheme_root()
    if install_dir is None:
        # For --sync on the default location, infer the theme name from a manifest first.
        manifest_probe = read_manifest(default_install_dir(theme_name)) if sync else {}
        theme_name = _manifest_theme(manifest_probe, theme_name)
        install_dir = default_install_dir(theme_name)
    manifest: dict = read_manifest(install_dir) if sync else {}
    if not args.theme_name:
        theme_name = _manifest_theme(manifest, theme_name)
    if not explicit_install:
        install_dir = ensure_install_dir_contained(install_dir, root)
    kwinrc = Path(args.kwinrc).expanduser() if args.kwinrc else default_kwinrc()
    if args.radius is not None:
        radius = normalize_radius(args.radius)
    else:
        fallback = _manifest_radius(manifest, DEFAULT_RADIUS) if sync else DEFAULT_RADIUS
        radius = normalize_radius(read_kwin_radius(kwinrc, fallback))

    if args.glass:
        glass_mode = args.glass
    elif sync:
        manifest_glass = manifest.get("glass", "auto") if isinstance(manifest, dict) else "auto"
        glass_mode = manifest_glass if isinstance(manifest_glass, str) else "auto"
    else:
        glass_mode = "auto"
    if glass_mode not in ("auto", "on", "off"):
        glass_mode = "auto"

    source_dir = Path(args.source_dir).expanduser() if args.source_dir else default_source_dir()
    version = version_from_source(source_dir, args.version)
    return {
        "install_dir": install_dir,
        "theme_name": theme_name,
        "radius": radius,
        "glass": glass_mode,
        "source_dir": source_dir,
        "version": version,
        "kwinrc": kwinrc,
        "sync": sync,
    }


def current_plasma_theme() -> str:
    config = Path(os.environ.get("XDG_CONFIG_HOME") or (Path.home() / ".config")) / "plasmarc"
    try:
        text = config.read_text(encoding="utf-8")
    except OSError:
        return ""
    in_theme = False
    for raw in text.splitlines():
        line = raw.strip()
        if line.startswith("[") and line.endswith("]"):
            in_theme = line == "[Theme]"
            continue
        if in_theme and line.startswith("name="):
            return line.split("=", 1)[1].strip()
    return ""


def _plasma_apply_theme(name: str) -> int:
    try:
        return subprocess.run(
            ["plasma-apply-desktoptheme", name],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=10, check=False,
        ).returncode
    except Exception:
        return 1


def reload_plasma_theme(theme_name: str, install_dir: Path | None = None) -> bool:
    """Make Plasma/KSvg re-read a theme whose files changed in place.

    plasma-apply-desktoptheme refuses to reload a theme that is already active, which
    left open popups/tooltips with stale Glass surfaces after switching to opaque.
    Bounce through a temporary same-content symlink alias so the theme name changes
    and Plasma reloads its SVGs without flashing another style.
    """
    if current_plasma_theme() != theme_name and _plasma_apply_theme(theme_name) == 0:
        return True
    base = Path(install_dir) if install_dir else default_install_dir(theme_name)
    if not base.is_dir():
        system_base = Path("/usr/share/plasma/desktoptheme") / theme_name
        if system_base.is_dir():
            base = system_base
    alias_parent = default_install_dir(theme_name).parent
    alias_name = f"{theme_name}-reload-{os.getpid()}"
    alias = alias_parent / alias_name
    try:
        alias_parent.mkdir(parents=True, exist_ok=True)
        try:
            alias.unlink()
        except OSError:
            pass
        alias.symlink_to(base.resolve(), target_is_directory=True)
        if _plasma_apply_theme(alias_name) == 0 and _plasma_apply_theme(theme_name) == 0:
            return current_plasma_theme() == theme_name
    except OSError:
        pass
    finally:
        try:
            alias.unlink()
        except OSError:
            pass
    # Last resort: bounce through any other installed theme, then restore.
    for fallback in ("breeze-dark", "breeze", "breeze-light"):
        if fallback == theme_name:
            continue
        if (Path("/usr/share/plasma/desktoptheme") / fallback).is_dir():
            if _plasma_apply_theme(fallback) == 0 and _plasma_apply_theme(theme_name) == 0:
                return current_plasma_theme() == theme_name
    try:
        subprocess.run(
            ["kwriteconfig6", "--file", "plasmarc", "--group", "Theme", "--key", "name",
             theme_name, "--notify"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=5, check=False,
        )
    except Exception:
        pass
    return current_plasma_theme() == theme_name


def run_once(args: argparse.Namespace, sync: bool) -> int:
    cfg = resolve_config(args, sync)
    source_dir: Path = cfg["source_dir"]
    if not source_dir.is_dir():
        print(f"error: desktoptheme source directory not found: {source_dir}", file=sys.stderr)
        return 2
    install_dir: Path = cfg["install_dir"]
    theme_name: str = cfg["theme_name"]

    existing = sync and existing_generated_theme(install_dir, theme_name)
    files = build_theme_files(source_dir, theme_name, cfg["radius"], cfg["glass"], cfg["version"],
                              include_extras=not existing)
    if args.check:
        changed, unchanged = compare_or_write(install_dir, files, check=True)
        if changed:
            print(f"{theme_name}: {len(changed)} file(s) out of date in {install_dir} "
                  f"(radius {fmt(cfg['radius'])}, glass {cfg['glass']})")
            for rel in changed:
                print(f"  {rel}")
            return 1
        if not args.quiet:
            print(f"{theme_name}: up to date in {install_dir} "
                  f"(radius {fmt(cfg['radius'])}, glass {cfg['glass']})")
        return 0

    changed, unchanged = compare_or_write(install_dir, files, check=False)
    # Keep the Glass blur's window corner radius in sync with the Plasma frames.
    try:
        kwinrc_path = Path(args.kwinrc).expanduser() if args.kwinrc else default_kwinrc()
        sync_glass_corner_radius(kwinrc_path, float(cfg["radius"]), str(cfg["glass"]))
    except Exception:
        pass
    if changed and getattr(args, "reload", False):
        # Tell Plasma/KSvg to re-read the regenerated SVGs, including when this style is already active.
        reload_plasma_theme(theme_name, install_dir)
    if not args.quiet:
        state = f"radius {fmt(cfg['radius'])}, glass {cfg['glass']}"
        if changed:
            action = "updated" if existing else "installed"
            print(f"{theme_name}: {action} {len(changed)} file(s) in {install_dir} ({state}), "
                  f"{unchanged} unchanged")
        else:
            print(f"{theme_name}: unchanged in {install_dir} ({state})")
    return 0


def watch_kwinrc(args: argparse.Namespace, interval: float) -> int:
    stop = False

    def handler(signum, frame):  # noqa: ARG001
        nonlocal stop
        stop = True

    signal.signal(signal.SIGINT, handler)
    signal.signal(signal.SIGTERM, handler)

    def snapshot() -> tuple:
        kwinrc = Path(args.kwinrc).expanduser() if args.kwinrc else default_kwinrc()
        try:
            st = kwinrc.stat()
            file_sig = (st.st_mtime_ns, st.st_size)
        except OSError:
            file_sig = None
        theme_name = validate_theme_name(args.theme_name) if args.theme_name else THEME_NAME_DEFAULT
        install_dir = (Path(args.install_dir).expanduser() if args.install_dir
                       else default_install_dir(theme_name))
        manifest = read_manifest(install_dir)
        manifest_theme = manifest.get("theme") if isinstance(manifest, dict) else None
        if is_valid_theme_name(manifest_theme):
            theme_name = manifest_theme
            if not args.install_dir:
                install_dir = default_install_dir(theme_name)
        manifest_glass = manifest.get("glass") if isinstance(manifest, dict) else None
        manifest_radius = manifest.get("radius") if isinstance(manifest, dict) else None
        return (file_sig, read_kwin_radius(kwinrc, DEFAULT_RADIUS), theme_name, str(install_dir),
                manifest_glass if isinstance(manifest_glass, str) else None,
                manifest_radius if isinstance(manifest_radius, (int, float)) else None)

    last = None
    while not stop:
        current = snapshot()
        if current != last:
            # Only act immediately when the effective inputs changed; first pass always syncs.
            try:
                run_once(args, sync=True)
            except Exception as exc:  # keep watching after transient errors
                print(f"error: sync failed: {exc}", file=sys.stderr)
            last = current
        # Sleep in short slices so SIGINT/SIGTERM stop promptly.
        deadline = time.monotonic() + interval
        while not stop and time.monotonic() < deadline:
            time.sleep(min(0.1, max(0.0, deadline - time.monotonic())))
    return 0


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Build or sync the single Klass Plasma style (translucent glass + opaque variants, "
                    "corners matched to KWin's Rounded Corners radius).",
    )
    parser.add_argument("--install-dir", metavar="PATH",
                        help="theme directory to write (default: $XDG_DATA_HOME/plasma/desktoptheme/<theme>)")
    parser.add_argument("--theme-name", default=None, metavar="NAME",
                        help=f"Plasma style id/folder name (default: {THEME_NAME_DEFAULT})")
    parser.add_argument("--source-dir", metavar="PATH",
                        help="bundled desktoptheme source (default: ../darkly-fork/desktoptheme next to this tool)")
    parser.add_argument("--radius", type=float, metavar="PX",
                        help="corner radius in logical px (default: read [Round-Corners] Size from kwinrc, else 20)")
    parser.add_argument("--kwinrc", metavar="PATH",
                        help="kwinrc to read [Round-Corners] Size from (default: $XDG_CONFIG_HOME/kwinrc)")
    parser.add_argument("--glass", choices=("auto", "on", "off"), default=None,
                        help="auto/on: glass base + opaque solid/opaque fallbacks; off: pin every variant opaque")
    parser.add_argument("--version", metavar="VER", help="version written to metadata.json (default: source VERSION)")
    parser.add_argument("--sync", "--sync-radius", dest="sync", action="store_true",
                        help="update an already installed theme in place (keeps its glass mode unless --glass is given)")
    parser.add_argument("--check", action="store_true",
                        help="do not write; exit 1 when the installed theme differs from the desired state")
    parser.add_argument("--reload", action="store_true",
                        help="after updating, ask Plasma to reload the plasma style")
    parser.add_argument("--watch", action="store_true",
                        help="keep the installed theme synced whenever kwinrc / the corner radius changes")
    parser.add_argument("--interval", type=float, default=1.0, metavar="SEC",
                        help="poll interval for --watch (default: 1.0)")
    parser.add_argument("--quiet", action="store_true", help="only report errors")
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    if args.theme_name is not None:
        try:
            validate_theme_name(args.theme_name)
        except ValueError as exc:
            print(f"error: {exc}", file=sys.stderr)
            return 2
    if args.radius is not None and (not math.isfinite(args.radius) or args.radius < 0):
        print("error: --radius must be a non-negative number", file=sys.stderr)
        return 2
    if args.radius is not None and args.radius > MAX_RADIUS:
        print(f"error: --radius is too large (maximum {fmt(MAX_RADIUS)} px)", file=sys.stderr)
        return 2
    if not math.isfinite(args.interval) or args.interval <= 0:
        print("error: --interval must be a positive finite number", file=sys.stderr)
        return 2
    try:
        if args.watch:
            return watch_kwinrc(args, args.interval)
        return run_once(args, sync=args.sync or args.check)
    except ValueError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2
    except OSError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
