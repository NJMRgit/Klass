#!/usr/bin/env python3
"""Isolated checks for the Klass design layer.

Run with: python3 tools/test-theme-layer.py
"""
import configparser
import importlib.util
import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
FAILS = []


def check(name, cond, detail=""):
    if cond:
        print("ok   " + name)
    else:
        print("FAIL " + name + (" :: " + str(detail) if detail else ""))
        FAILS.append(name)


def load_tool(name, filename):
    spec = importlib.util.spec_from_file_location(name, REPO / "tools" / filename)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def test_tokens():
    print("\n-- Klass design tokens --")
    tm = load_tool("design_tokens", "theme-tokens.py")
    tokens = tm.tokens()
    check("all four materials plus wells are present",
          {"pastel", "well", "frost", "glaze", "veil"} <= set(tokens["materials"]))
    check("Frost is the 90% tint with blur and boosts",
          tm.FROST_ALPHA == 0.90 and tm.FROST_BLUR_PX > 0
          and tm.FROST_SATURATION > 1 and tm.FROST_BRIGHTNESS > 1 and tm.FROST_CONTRAST > 1)
    check("Glaze proximity and timing tokens match the proposal",
          tm.GLAZE_PROXIMITY_RADIUS_PX == 88 and tm.GLAZE_PROXIMITY_RANGE_PX == 60
          and tm.GLAZE_FADE_MS == 120 and tm.GLAZE_SCALE_MS == 140)
    check("Veil is 2 px blur / up to 50% desaturation / 900 px gradual falloff / optional triggers",
          tm.VEIL_BLUR_PX == 2 and tm.VEIL_SATURATION == 0.50 and tm.VEIL_RADIUS_PX == 900
          and tm.VEIL_TARGET == "KRunner, optional polkit and child popups")
    check("motion: 60% arc, 72 px direction, 94% leave, 90 ms gap, 25% gesture",
          tm.ARC_LEADING_FRACTION == 0.60 and tm.DIRECTION_DISTANCE_PX == 72
          and tm.MAKING_ROOM_LEAVE_SCALE == 0.94 and tm.MAKING_ROOM_GAP_DELAY_MS == 90
          and tm.GESTURE_COMMIT_FRACTION == 0.25 and tm.GESTURE_FLICK_SECONDS == 1.0)
    check("symbolic icon grid and fills match the proposal",
          tm.SYMBOLIC_OBJECT_FILL == 0.10 and tm.SYMBOLIC_STATE_FILL == 0.25
          and tm.SYMBOLIC_LEVEL_MISSING_OPACITY == 0.40
          and tm.SYMBOLIC_SIZES[16] == {"drawing": 12, "margin": 2, "corner_radius": 1, "badge": 7})
    check("folder darkening is 10%", tm.COLORFUL_FOLDER_DARKEN == 0.10)
    check("Klass keeps configured springs and only gently scales distance timing",
          tm.MOTION_USES_CONFIGURED_SPRING
          and abs(tm.distance_time_factor(500) - 1.0) < 0.01
          and tm.distance_time_factor(0) == 0.86
          and tm.distance_time_factor(5000) == 1.18
          and tm.distance_time_factor(800) > tm.distance_time_factor(200))


def test_colorscheme():
    print("\n-- Opaque colour scheme --")
    tcs = load_tool("design_colorscheme", "theme-colorscheme.py")
    with tempfile.TemporaryDirectory() as tmp:
        base = REPO / "darkly-fork" / "colors" / "klass.colors"
        for level in (0, 50, 100):
            out = Path(tmp) / ("tok-%d.colors" % level)
            tcs.generate(str(base), str(out), (176, 114, 0), (112, 86, 37),
                         lightness=level)
            parser = configparser.ConfigParser(interpolation=None)
            parser.optionxform = str
            parser.read(out)
            opaque = True
            for section in parser.sections():
                if not section.startswith("Colors:"):
                    continue
                for key, value in parser.items(section):
                    if key.startswith("Background") or key.startswith("Decoration"):
                        parts = [p for p in value.split(",") if p.strip()]
                        if len(parts) not in (3,):
                            opaque = False
            check("opaque scheme at L%d is fully opaque (no alpha roles)" % level, opaque)
            window = tuple(int(x) for x in parser["Colors:Window"]["BackgroundNormal"].split(","))
            dark_expected = (60, 49, 29)   # 18% of (176,114,0) over the (35,35,35) Klass base
            light_expected = (218, 189, 135)  # 47% of (176,114,0) into white
            expected = tuple(round(dark_expected[i] * (1.0 - level / 100.0) + light_expected[i] * (level / 100.0))
                             for i in range(3))
            check("L%d window keeps Klass's saturated active-colour tint" % level,
                  max(abs(window[i] - expected[i]) for i in range(3)) <= 1, (window, expected))
        out = Path(tmp) / "light.colors"
        tcs.generate(str(base), str(out), (176, 114, 0), (112, 86, 37), lightness=100)
        parser = configparser.ConfigParser(interpolation=None)
        parser.optionxform = str
        parser.read(out)
        check("light Klass scheme keeps dark readable text",
              tcs.contrast_ratio(tcs.parse_color(parser["Colors:Window"]["ForegroundNormal"])[:3],
                                 tcs.parse_color(parser["Colors:Window"]["BackgroundNormal"])[:3]) >= 4.5)
        cli_out = Path(tmp) / "cli-light.colors"
        result = subprocess.run(
            [sys.executable, str(REPO / "tools" / "theme-colorscheme.py"), "opaque",
             "--base", str(base), "--output", str(cli_out),
             "--active", "176,114,0", "--inactive", "112,86,37", "--lightness", "100"],
            capture_output=True, text=True)
        cli_window = None
        if result.returncode == 0 and cli_out.is_file():
            cli = configparser.ConfigParser(interpolation=None)
            cli.optionxform = str
            cli.read(cli_out)
            cli_window = tuple(int(x) for x in cli["Colors:Window"]["BackgroundNormal"].split(","))
        check("theme-colorscheme CLI accepts --lightness to build a light opaque scheme",
              result.returncode == 0 and cli_window is not None
              and cli_window == (218, 189, 135),
              (result.returncode, result.stderr.strip(), cli_window))


def test_gtk():
    print("\n-- GTK design layer --")
    tg = load_tool("design_gtk", "theme-gtk.py")
    palette = tg.build_palette((176, 114, 0), (112, 86, 37), lightness=0, glass=True)
    css = tg.generate_css(3, palette)
    check("GTK design layer is present",
          all(x in css for x in ("Klass design layer", "Inset fields", "Glass tint", "Pointer glow")))
    check("GTK inset fields use an inset shadow and a hairline",
          "inset 0 1px" in css and "box-shadow:" in css)
    check("GTK pointer glow uses the 120ms linear fade and focus ring",
          "120ms linear" in css and "outline-width: 2px" in css)
    check("GTK glass surfaces use the 90% tint rule",
          "background-color: rgba" in css and "0.900)" in css)


def test_desktoptheme():
    print("\n-- Plasma style --")
    dt = load_tool("design_desktoptheme", "theme-desktoptheme.py")
    with tempfile.TemporaryDirectory() as tmp:
        source = REPO / "darkly-fork" / "desktoptheme"
        files = dt.build_theme_files(source, "klass", 12, "auto", "2.0", include_extras=True)
        manifest = json.loads(files[dt.MANIFEST_NAME])
        check("manifest records no legacy style override", "style" not in manifest)
        import re
        def alpha_set(rel):
            svg = files[rel].decode()
            return set(float(x) for x in re.findall(
                r'class="ColorScheme-Background" fill-opacity="([0-9.]+)"', svg))
        check("Plasma style keeps the classic per-surface Glass alphas (no 90% panel override)",
              alpha_set("widgets/panel-background.svg") == {0.62}
              and alpha_set("dialogs/background.svg") == {0.64}
              and alpha_set("widgets/tooltip.svg") == {0.68}
              and alpha_set("widgets/background.svg") == {0.60},
              (alpha_set("widgets/panel-background.svg"), alpha_set("dialogs/background.svg")))
        lineedit = files["widgets/lineedit.svg"].decode()
        check("lineedit is a Well with inner shadow bands",
              lineedit.count('fill="#000000"') >= 3)
        args = dt.parse_args(["--theme-name", "klass",
                              "--install-dir", str(Path(tmp) / "klass"),
                              "--source-dir", str(source),
                              "--glass", "auto", "--radius", "12", "--quiet"])
        dt.run_once(args, sync=False)
        args = dt.parse_args(["--sync", "--theme-name", "klass",
                              "--install-dir", str(Path(tmp) / "klass"),
                              "--glass", "auto", "--radius", "12", "--quiet"])
        dt.run_once(args, sync=True)
        dt.run_once(args, sync=True)
        synced = json.loads((Path(tmp) / "klass" / dt.MANIFEST_NAME).read_text())
        check("sync keeps the installed manifest", synced.get("theme") == "klass")
        check("synced lineedit keeps its inset bands",
              (Path(tmp) / "klass" / "widgets" / "lineedit.svg").read_text().count('fill="#000000"') >= 3)


def test_effective():
    print("\n-- Appearance defaults vs per-mode Advanced overrides --")
    te = load_tool("design_effective", "theme-effective.py")
    with tempfile.TemporaryDirectory() as tmp:
        env = dict(os.environ, XDG_CONFIG_HOME=tmp)
        home = Path(tmp)
        (home / "klass-theme-defaults").write_text(
            "[Effect-blurplus]\n"
            "BlurStrength=7\n"
            "Saturation=0.75\n"
            "Brightness=0.8\n"
            "Contrast=1.2\n"
            "BlurMenus=false\n"
        )
        overrides = {"EVENING": {"advanced": False, "Effect-blurplus": {"Saturation": 1.3, "BlurStrength": 12}}}
        (home / "klass-theme-overrides.json").write_text(json.dumps(overrides))
        subprocess.run([sys.executable, str(REPO / "tools" / "theme-effective.py"),
                        "--mode", "evening", "--set", "Effect-blurplus", "TintColor", "#50b07200"],
                       env=env, check=True)
        text = (home / "kwinrc").read_text()
        check("Appearance-tab defaults reach kwinrc when Advanced is off",
              all(x in text for x in ("Saturation=0.75", "Brightness=0.8", "Contrast=1.2",
                                      "BlurStrength=7", "BlurMenus=false")))
        check("a theme with Advanced off cannot override global Appearance settings",
              "Saturation=1.3" not in text and "BlurStrength=12" not in text)
        overrides["EVENING"]["advanced"] = True
        (home / "klass-theme-overrides.json").write_text(json.dumps(overrides))
        subprocess.run([sys.executable, str(REPO / "tools" / "theme-effective.py"), "--mode", "evening"],
                       env=env, check=True)
        text = (home / "kwinrc").read_text()
        check("Advanced on applies only that theme's overrides",
              "Saturation=1.3" in text and "BlurStrength=12" in text
              and "Brightness=0.8" in text and "BlurMenus=false" in text)
        check("theme-effective has no design defaults override",
              not hasattr(te, "design_defaults"))


def test_integrate_and_icons():
    print("\n-- Steam / Zen CSS and folder icons --")
    ti = load_tool("design_integrate", "theme-integrate.py")
    palette = ti.steam_palette_colors((176, 114, 0), (112, 86, 37), 0)
    css = ti.design_steam_css(palette, "on")
    check("Steam design layer carries material variables and focus blur",
          "--klass-frost-tint" in css and "backdrop-filter" in css and "--klass-veil-blur" in css)
    check("Steam inset fields use inner shadow + hairline",
          "box-shadow: inset 0 1px 2px" in css and "border-color: var(--klass-well-hairline)" in css)
    check("Steam pointer glow uses radial gradient and Klass transitions",
          "radial-gradient(var(--klass-glaze-radius)" in css and "120ms linear" in css)
    zen = ti.design_zen_css(palette, "on")
    check("Zen palette gets Klass design tokens",
          "--klass-pastel-bg" in zen and "--klass-glaze-fade" in zen and "--klass-veil-saturation" in zen)

    tkde = load_tool("design_kde", "theme-kde.py")
    sample = '<svg><path fill="#5294e2"/></svg>'
    tok = tkde._recolor_svg(sample, (200, 100, 50))
    check("folders take the accent darkened by 10%",
          tok == '<svg><path fill="#b45a2d"/></svg>', tok)


def main():
    test_tokens()
    test_colorscheme()
    test_gtk()
    test_desktoptheme()
    test_effective()
    test_integrate_and_icons()
    print("\n%s (%d failure(s))" % ("ALL DESIGN LAYER TESTS PASSED" if not FAILS else "FAILED", len(FAILS)))
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
