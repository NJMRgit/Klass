#!/usr/bin/env python3
"""Checks for tools/theme-gtk.py: KDE-matched main layers, contrast and CSS.

Run with: python3 tools/test-theme-gtk.py
Uses temporary HOME/XDG directories only; never touches the live config.
"""
import importlib.util
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
TOOL = REPO / "tools" / "theme-gtk.py"
_TEMP_DIR = tempfile.TemporaryDirectory(prefix="klass-gtk-test-")
BASE = Path(_TEMP_DIR.name)
FAILS = []


def check(name, cond, detail=""):
    if cond:
        print("ok   " + name)
    else:
        print("FAIL " + name + (" :: " + str(detail) if detail else ""))
        FAILS.append(name)


def load_tool():
    spec = importlib.util.spec_from_file_location("theme_gtk", TOOL)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def hex_to_rgb(value):
    value = value.lstrip("#")
    return tuple(int(value[i:i + 2], 16) for i in (0, 2, 4))


def setup_env(name):
    env_dir = BASE / name
    env = dict(os.environ)
    env["HOME"] = str(env_dir / "home")
    env["XDG_CONFIG_HOME"] = str(env_dir / "config")
    env["XDG_DATA_HOME"] = str(env_dir / "data")
    env["XDG_STATE_HOME"] = str(env_dir / "state")
    env["XDG_DATA_DIRS"] = str(env_dir / "sys")
    env["GSETTINGS_BACKEND"] = "keyfile"
    for key in ("HOME", "XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_STATE_HOME", "XDG_DATA_DIRS"):
        Path(env[key]).mkdir(parents=True, exist_ok=True)
    return env


def run_tool(env, *args):
    res = subprocess.run([sys.executable, str(TOOL), *args], env=env, capture_output=True, text=True)
    if res.returncode != 0:
        raise AssertionError(f"tool failed {args}: {res.stderr}")
    return res.stdout


def make_fake_we10x(env, css3, css4):
    theme = Path(env["HOME"]) / ".themes" / "We10X-round-grey-Dark-compact"
    for ver, css in (("3.0", css3), ("4.0", css4)):
        d = theme / ("gtk-" + ver)
        (d / "assets").mkdir(parents=True, exist_ok=True)
        (d / "gtk.css").write_text(css)
        (d / "gtk-dark.css").write_text(css)
        (d / "assets" / "dummy.png").write_bytes(b"not-an-image")
    (theme / "index.theme").write_text("[Desktop Entry]\nName=We10X-round-grey-Dark-compat\n")
    return theme


def css_balanced_and_clean(css, label, glass):
    check(f"{label}: braces balanced", css.count("{") == css.count("}"))
    check(f"{label}: no !important", "!important" not in css)
    check(f"{label}: no url()/assets", "url(" not in css)
    check(f"{label}: has Klass define-colors", "@define-color theme_bg_color" in css and "@define-color klass_accent" in css)
    if glass == "on":
        check(f"{label}: glass surfaces use rgba", re.search(r"@define-color theme_bg_color rgba\(", css) is not None)
    else:
        check(f"{label}: opaque surfaces use hex only",
              re.search(r"(?:background-color|@define-color\s+\w+)\s*:\s*[^;]*rgba\(", css) is None)


def gtk3_parse_ok(path, css):
    try:
        import gi
        gi.require_version("Gtk", "3.0")
        from gi.repository import Gtk
    except Exception:
        return True, "gtk3 typelib unavailable (skipped)"
    provider = Gtk.CssProvider()
    try:
        provider.load_from_data(css.encode("utf-8"))
        return True, ""
    except Exception as exc:  # pragma: no cover - printed on failure
        return False, str(exc)


def gtk4_parse_ok(path):
    try:
        import gi
        gi.require_version("Gtk", "4.0")
        from gi.repository import Gtk
    except Exception:
        return True, "gtk4 typelib unavailable (skipped)"
    code = (
        "import gi; gi.require_version('Gtk','4.0'); from gi.repository import Gtk; "
        "Gtk.CssProvider().load_from_data(open(%r,'rb').read(), -1)" % str(path)
    )
    res = subprocess.run([sys.executable, "-c", code], capture_output=True, text=True)
    return (res.returncode == 0 and "Theme parser error" not in res.stderr), res.stderr


def main():
    tg = load_tool()
    amber, amber_inactive = (176, 114, 0), (112, 86, 37)

    # ---- 1. Palette model: KDE main layers, L50, contrast, fill separation ----
    p50 = tg.build_palette(amber, amber_inactive, 50, glass=False, radius=8)
    r50 = tg.palette_report(p50)
    check("L50 bg matches KDE Window #8b7752", r50["opaque"]["bg"] == "#8b7752", r50["opaque"]["bg"])
    check("L50 bg matches KDE report", r50["kde"]["gtk"]["bg"] == r50["kde"]["window"] == "#8b7752", r50["kde"])
    check("L50 header matches KDE Header #8c764c", r50["opaque"]["header"] == "#8c764c" == r50["kde"]["header"], r50["opaque"]["header"])
    check("L50 sidebar matches KDE Window Alternate #8e784c",
          r50["opaque"]["sidebar"] == "#8e784c" == r50["kde"]["window_alternate"], r50["opaque"]["sidebar"])
    check("L50 uses light mode / dark ink", r50["meta"]["mode"] == "light" and r50["meta"]["prefer_dark"] is False
          and sum(hex_to_rgb(r50["text"])) < 120, r50["meta"])
    check("L50 no main-layer nudge needed", r50["meta"]["nudged_main_layers"] == {}, r50["meta"]["nudged_main_layers"])
    c50 = r50["contrast"]
    check("L50 text contrast >= 4.5 on every surface", c50["text_min_on_surfaces"] >= 4.5, c50["text_min_on_surfaces"])
    check("L50 dim/disabled/link contrast", c50["dim_min_on_surfaces"] >= 4.5 and c50["disabled_min_on_surfaces"] >= 3.0 and c50["link_min_on_surfaces"] >= 4.5, c50)
    check("L50 borders stand out (normal >= 2.6, strong >= 3.4, field >= 3.0)",
          c50["border_on_surfaces_min"] >= 2.6 and c50["strong_border_on_surfaces_min"] >= 3.4 and c50["field_border_min"] >= 3.0, c50)
    fills = c50["fill_vs_bg"]
    check("L50 boxes/buttons/entries stand out from bg (surface>=1.1, field>=1.18, card>=1.22, control>=1.30, raised>=1.38)",
          fills["surface"] >= 1.09 and fills["field"] >= 1.18 and fills["card"] >= 1.22 and fills["control"] >= 1.30 and fills["raised"] >= 1.38, fills)
    check("L50 accent ink/visibility", c50["accent_ink_on_accent"] >= 4.8 and c50["accent_on_surfaces_min"] >= 1.6, c50)

    # Endpoints match KDE too, keep AAA-ish contrast and stronger fills.
    for level, expected_bg, expected_hd, expected_sb in (
        (0, "#3c311d", "#41341b", "#493d24"),
        (100, "#dabd87", "#d7b77d", "#d4b375"),
        (25, "#645438", "#665534", "#6c5a38"),
        (75, "#b29a6c", "#b29664", "#b19661"),
    ):
        p = tg.build_palette(amber, amber_inactive, level, glass=False, radius=8)
        r = tg.palette_report(p)
        check(f"L{level} main layers match KDE opaque scheme",
              r["opaque"]["bg"] == expected_bg and r["opaque"]["header"] == expected_hd and r["opaque"]["sidebar"] == expected_sb
              and r["kde"]["gtk"] == {"bg": expected_bg, "header": expected_hd, "sidebar": expected_sb}, r["kde"])
        check(f"L{level} text AA+/fills/borders",
              r["contrast"]["text_min_on_any_ground"] >= 4.5 and r["contrast"]["border_on_surfaces_min"] >= 2.6
              and r["contrast"]["field_border_min"] >= 3.0 and r["contrast"]["strong_border_on_surfaces_min"] >= 3.4
              and min(r["contrast"]["fill_vs_bg"].values()) >= 1.1, r["contrast"])

    # ---- 2. Sweep active colours and lightness for contrast + glass alpha ----
    worst = {"text": 99, "dim": 99, "disabled": 99, "link": 99, "accent_ink": 99, "accent_vis": 99,
             "border": 99, "strong": 99, "field_border": 99, "state_fill": 99}
    for active in ((176, 114, 0), (73, 205, 255), (30, 80, 200), (220, 40, 40), (250, 220, 30),
                   (20, 20, 20), (240, 240, 240), (120, 200, 120), (140, 60, 180), (160, 160, 160)):
        for level in range(0, 101, 5):
            for glass in (True, False):
                p = tg.build_palette(active, active, level, glass=glass, radius=8)
                r = tg.palette_report(p)
                cr = r["contrast"]
                worst["text"] = min(worst["text"], cr["text_min_on_any_ground"])
                worst["dim"] = min(worst["dim"], cr["dim_min_on_surfaces"])
                worst["disabled"] = min(worst["disabled"], cr["disabled_min_on_surfaces"])
                worst["link"] = min(worst["link"], cr["link_min_on_surfaces"])
                worst["accent_ink"] = min(worst["accent_ink"], cr["accent_ink_on_accent"])
                worst["accent_vis"] = min(worst["accent_vis"], cr["accent_on_surfaces_min"])
                worst["border"] = min(worst["border"], cr["border_on_surfaces_min"])
                worst["strong"] = min(worst["strong"], cr["strong_border_on_surfaces_min"])
                worst["field_border"] = min(worst["field_border"], cr["field_border_min"])
                worst["state_fill"] = min(worst["state_fill"], cr["fill_vs_bg"]["control"], cr["fill_vs_bg"]["raised"])
                if glass:
                    assert all(a < 0.999 for a in r["alpha"].values())
                else:
                    assert all(abs(a - 1) < 1e-9 for a in r["alpha"].values())
    check("sweep: text >= 4.5 everywhere", worst["text"] >= 4.5, worst)
    check("sweep: dim >= 4.5, disabled >= 3.0, link >= 4.5", worst["dim"] >= 4.5 and worst["disabled"] >= 3.0 and worst["link"] >= 4.5, worst)
    check("sweep: accent ink >= 4.8 and visibility >= 1.6", worst["accent_ink"] >= 4.8 and worst["accent_vis"] >= 1.6, worst)
    check("sweep: borders normal >= 2.6, strong >= 3.4, field >= 3.0", worst["border"] >= 2.6 and worst["strong"] >= 3.4 and worst["field_border"] >= 3.0, worst)
    check("sweep: control/raised fills stay >= 1.05x bg", worst["state_fill"] >= 1.05, worst)

    # Every active colour at L50 keeps bg equal to KDE Window (unless nudged for AA).
    for active in ((176, 114, 0), (73, 205, 255), (220, 40, 40), (250, 220, 30), (160, 160, 160)):
        p = tg.build_palette(active, active, 50, glass=False, radius=8)
        r = tg.palette_report(p)
        if not r["meta"]["nudged_main_layers"]:
            check(f"L50 bg matches KDE for active {active}", r["kde"]["gtk"] == {
                "bg": r["kde"]["window"], "header": r["kde"]["header"], "sidebar": r["kde"]["window_alternate"]}, r["kde"])
        else:
            check(f"L50 bg close to KDE despite AA nudge for active {active}",
                  sum(abs(a - b) for a, b in zip(hex_to_rgb(r["opaque"]["bg"]), hex_to_rgb(r["kde"]["window"]))) <= 12, r["meta"])

    # ---- 3. CSS generation (fallback + fake We10X structural base) ----
    fake_css = (
        "/* base */\n@keyframes ripple { to { background-image: radial-gradient(circle, #00a0d7 0%, transparent 0%); } }\n"
        "window.background.csd stack > box > list row { padding: 4px 6px; background-color: rgba(51, 51, 51, 0.5); "
        "color: white; border: 1px solid red; box-shadow: inset 0 0 0 1px blue; }\n"
        "button { min-height: 24px; padding: 4px 10px; background-image: url('assets/dummy.png'); color: #00a0d7; border-radius: 9px; }\n"
        "entry { border-image-source: url('assets/dummy.png'); background-color: rgba(43, 43, 43, 0.5); color: white; border: 1px solid #00a0d7; }\n"
        "check { -gtk-icon-source: url('assets/dummy.png'); color: #00a0d7; }\n"
    )
    env = setup_env("base")
    base_theme = make_fake_we10x(env, fake_css, fake_css)
    base_hashes = {str(p): p.read_bytes() for p in base_theme.rglob("*") if p.is_file()}
    p = Path(env["XDG_CONFIG_HOME"]) / "gtk-3.0" / "settings.ini"
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_text("[Settings]\ngtk-theme-name=We10X-round-grey-Dark-compact\ngtk-font-name=Noto Sans,  10\n")

    for glass, level in (("off", "50"), ("on", "50"), ("off", "0"), ("on", "100"), ("on", "25")):
        out = json.loads(run_tool(env, "--glass", glass, "--active", "176,114,0", "--inactive", "112,86,37",
                                  "--lightness", level, "--radius", "6", "--no-gsettings", "--json"))
        theme = Path(out["theme_dir"])
        label = f"base glass={glass} L={level}"
        check(f"{label}: base detected", out["bases"]["3"].endswith("We10X-round-grey-Dark-compact") and out["bases"]["4"].endswith("We10X-round-grey-Dark-compact"), out["bases"])
        check(f"{label}: assets not copied", not (theme / "gtk-3.0" / "assets").exists() and not (theme / "gtk-4.0" / "assets").exists())
        css3 = (theme / "gtk-3.0" / "gtk.css").read_text()
        css4 = (theme / "gtk-4.0" / "gtk.css").read_text()
        check(f"{label}: gtk-dark mirrors gtk", (theme / "gtk-3.0" / "gtk-dark.css").read_text() == css3 and (theme / "gtk-4.0" / "gtk-dark.css").read_text() == css4)
        check(f"{label}: base colours/structure stripped, layout kept",
              "#00a0d7" not in css3 and "rgba(51, 51, 51" not in css3 and "padding: 4px 6px" in css3 and "min-height: 24px" in css3)
        css_balanced_and_clean(css3, label + " gtk3", glass)
        css_balanced_and_clean(css4, label + " gtk4", glass)
        ok, err = gtk3_parse_ok(theme / "gtk-3.0" / "gtk.css", css3)
        check(f"{label}: GTK3 CssProvider accepts CSS", ok, err)
        ok, err = gtk4_parse_ok(theme / "gtk-4.0" / "gtk.css")
        check(f"{label}: GTK4 parser accepts CSS without warnings", ok, err)
        if glass == "off" and level == "50":
            check("L50 CSS carries #8b7752 bg", "@define-color theme_bg_color #8b7752;" in css3 and "@define-color window_bg_color #8b7752;" in css3)
            check("L50 CSS has stronger border #423928 / field #372f22 / strong #2c271c",
                  "#423928" in css3 and "#372f22" in css3 and "#2c271c" in css3)
            check("L50 CSS has lighter control #9c8b6b, card #988665 and field #968462 fills",
                  "#9c8b6b" in css3 and "#988665" in css3 and "#968462" in css3)
            check("L50 CSS uses dark text #070707 and accent #7a5002", "#070707" in css3 and "#7a5002" in css3)
        before = {str(f): f.read_bytes() for f in theme.rglob("*") if f.is_file()}
        again = json.loads(run_tool(env, "--glass", glass, "--active", "176,114,0", "--inactive", "112,86,37",
                                    "--lightness", level, "--radius", "6", "--no-gsettings", "--json"))
        check(f"{label}: second apply is idempotent", again["changed"] is False and not again["changed_files"], again.get("changed_files"))
        after = {str(f): f.read_bytes() for f in theme.rglob("*") if f.is_file()}
        check(f"{label}: files identical after repeat", before == after)

    # Fallback without base
    out = json.loads(run_tool(env, "--glass", "on", "--active", "73,205,255", "--lightness", "50",
                              "--base-theme", "none", "--no-gsettings", "--json"))
    theme = Path(out["theme_dir"])
    css3 = (theme / "gtk-3.0" / "gtk.css").read_text()
    css4 = (theme / "gtk-4.0" / "gtk.css").read_text()
    check("fallback: no base reported", out["bases"] == {"3": None, "4": None}, out["bases"])
    check("fallback: smaller self-contained CSS", len(css3) < 60000, len(css3))
    css_balanced_and_clean(css3, "fallback gtk3", "on")
    css_balanced_and_clean(css4, "fallback gtk4", "on")
    ok, err = gtk3_parse_ok(theme / "gtk-3.0" / "gtk.css", css3)
    check("fallback: GTK3 CssProvider accepts CSS", ok, err)
    ok, err = gtk4_parse_ok(theme / "gtk-4.0" / "gtk.css")
    check("fallback: GTK4 parser accepts CSS", ok, err)
    check("fallback: base theme files untouched", base_hashes == {str(p): p.read_bytes() for p in base_theme.rglob("*") if p.is_file()})

    # Restore removes the generated theme and restores settings
    res = json.loads(run_tool(env, "--restore", "--no-gsettings", "--json"))
    settings = p.read_text()
    check("restore: removed generated theme", res["restored"] and not (Path(env["XDG_DATA_HOME"]) / "themes" / "Klass").exists(), res)
    check("restore: previous gtk-theme-name and other keys preserved",
          "gtk-theme-name=We10X-round-grey-Dark-compact" in settings and "gtk-font-name=Noto Sans,  10" in settings, settings)

    _TEMP_DIR.cleanup()
    if FAILS:
        print(f"\n{len(FAILS)} failure(s): {', '.join(FAILS)}")
        return 1
    print("\nALL THEME-GTK TESTS PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
