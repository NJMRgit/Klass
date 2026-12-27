#!/usr/bin/env python3
"""Design-constraint checks for the Klass theme generators.

These tests encode the rules that keep the theme system coherent while it grows:

* opaque colour schemes and themes never leak translucent surfaces
* foreground/background contrast targets stay readable in every mode
* kitty/s2udio, Yapfast and Steam palettes keep their documented constraints
* Plasma style variants keep opaque/translucent roles and corner radii aligned
* Appearance defaults/overrides keep the effective KWin radius invariant
* generated files are deterministic and idempotent

The tests are pure/isolated: they use temporary directories and never touch the
live desktop configuration.

Run with: python3 tools/test-theme-design.py
"""
import configparser
import contextlib
import fcntl
import hashlib
import importlib.util
import json
import os
import re
import shutil
import tempfile
import threading
import time
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
FAILS = []
BASE = Path(tempfile.mkdtemp(prefix="klass-design-test-"))

MODES = [
    ("evening", (176, 114, 0), (112, 86, 37)),
    ("night", (76, 91, 91), (67, 74, 74)),
    ("noon", (234, 133, 170), (191, 121, 147)),
    ("afternoon", (73, 205, 255), (82, 166, 197)),
]
LEVELS = (0, 25, 50, 75, 100)
HEX_RE = re.compile(r"^#[0-9a-f]{6}$")

S2UDIO_TEMPLATE = '''Theme(
    text_color: "#8f8f8f",
    borders_style: (fg: "#4b4b4b"),
    highlight_border_style: (fg: "#a8a8a8"),
    highlighted_item_style: (fg: "#a8a8a8", modifiers: "Bold"),
    current_item_style: (fg: "#8f8f8f", bg: "#4b4b4b", modifiers: "Bold"),
    active_style: (fg: "#8f8f8f", bg: "#4b4b4b", modifiers: "Bold"),
    scrollbar: (
        track_style: (),
        ends_style: (),
        thumb_style: (fg: "#a8a8a8"),
    ),
    normal: (match: "Normal", replace: (kind: Text(" NORMAL "), style: (fg: "black", bg: "#8f8f8f"))),
    insert: (match: "Insert", replace: (kind: Text(" INSERT "), style: (fg: "black", bg: "green"))),
    table: ["#8f8f8f", "#4b4b4b", "#a8a8a8", "#575757", "yellow", "white", "red", "green", "light_green", "magenta"],
    bg: "black",
)
'''

S2UDIO_CONFIG = '''Config(
    theme: "default",
    auto_theme: (
        source: Auto,
        desaturate: 0.0,
    ),
)
'''

S2UDIO_STATE = '''State(
    appearance: Some([
        Some("#8f8f8f"),
        Some("#8f8f8f"),
        Some("#8f8f8f"),
        Some("#474747"),
        Some("#8f8f8f"),
        None,
        Some("#8f8f8f"),
    ]),
    theme_flags: Some([true, false]),
    auto_theme_source: Some("auto"),
)
'''

STEAM_FIXTURE = """/* fixture */
.alpha { background-color: rgba(0, 0, 0, 0.5); }
.solid { color: #dfe3e6; }
.hover:hover { color: rgb(1, 2, 3); }
.clear { background: transparent; }
"""


def check(name, cond, detail=""):
    if cond:
        print("ok   " + name)
    else:
        print("FAIL " + name + (" :: " + str(detail) if detail else ""))
        FAILS.append(name)


def load_tool(name, filename):
    spec = importlib.util.spec_from_file_location(name, REPO / "tools" / filename)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


@contextlib.contextmanager
def temp_env(root, **updates):
    previous = {}
    for key, value in updates.items():
        previous[key] = os.environ.get(key)
        if value is None:
            os.environ.pop(key, None)
        else:
            os.environ[key] = str(value)
    try:
        yield
    finally:
        for key, value in previous.items():
            if value is None:
                os.environ.pop(key, None)
            else:
                os.environ[key] = value


def test_kitty_design():
    print("\n-- kitty + s2udio design constraints --")
    tk = load_tool("design_kitty", "theme-kitty.py")

    # Documented reference point.
    p = tk.build_palette("off", (176, 114, 0), (112, 86, 37), 50)
    check("kitty evening L50 reference palette",
          (p["background"], p["foreground"], p["selection_background"], p["selection_foreground"])
          == ("#816e48", "#ffffff", "#bfa77a", "#3f3f3f"), p)
    block = tk.palette_block_lines(p)
    check("kitty opaque block begins with background_opacity 1.0",
          block[0] == "background_opacity 1.0" and "background #816e48" in block, block)
    check("kitty glass block omits opacity and blur",
          all("background_opacity" not in line and "background_blur" not in line
              for line in tk.palette_block_lines(tk.build_palette("on", (176, 114, 0), (112, 86, 37), 50))))

    violations = []
    worst = {"fg": 99, "ansi": 99, "sel_fg": 99, "sel_bg": 99}
    for mode, active, inactive in MODES:
        for level in range(0, 101, 5):
            for glass in ("on", "off"):
                pal = tk.build_palette(glass, active, inactive, level)
                ratios = tk.palette_contrasts(pal)
                bg = tk.parse_hex(pal["background"])
                ansi_target = tk.ansi_target_for(bg, glass)
                worst["fg"] = min(worst["fg"], ratios["foreground"])
                worst["ansi"] = min(worst["ansi"], min(ratios[k] for k in tk.ANSI_KEYS))
                worst["sel_fg"] = min(worst["sel_fg"], ratios["selection_fg"])
                worst["sel_bg"] = min(worst["sel_bg"], ratios["selection_bg_vs_bg"])
                if ratios["foreground"] < 4.58:
                    violations.append(("foreground", mode, level, glass, ratios["foreground"]))
                if ratios["cursor"] < 4.58 or ratios["cursor_text"] < 4.58:
                    violations.append(("cursor", mode, level, glass, ratios["cursor"], ratios["cursor_text"]))
                if any(ratios[k] < ansi_target - 1e-6 for k in tk.ANSI_KEYS):
                    violations.append(("ansi", mode, level, glass, ansi_target,
                                       min(ratios[k] for k in tk.ANSI_KEYS)))
                if min(ratios[k] for k in tk.ANSI_KEYS) < 2.2 - 1e-6:
                    violations.append(("ansi floor", mode, level, glass))
                if ratios["selection_fg"] < 4.5 - 1e-6:
                    violations.append(("selection fg", mode, level, glass, ratios["selection_fg"]))
                if ratios["selection_bg_vs_bg"] < 2.0 - 1e-6:
                    violations.append(("selection bg", mode, level, glass, ratios["selection_bg_vs_bg"]))
                if pal["cursor"] != pal["foreground"] or pal["cursor_text_color"] != pal["background"]:
                    violations.append(("cursor mapping", mode, level, glass))
                if glass == "off":
                    if tk.rgb_hex(tk.opaque_background(active, level)) != pal["background"]:
                        violations.append(("opaque formula", mode, level, pal["background"]))
                else:
                    if any(channel > 60 for channel in bg):
                        violations.append(("glass bg too bright", mode, level, pal["background"]))
    check("kitty contrast sweep meets documented targets",
          not violations, f"{len(violations)} violations, worst={worst}, first={violations[:3]}")
    check("kitty worst ratios match documented floors",
          worst["fg"] >= 4.58 and worst["ansi"] >= 2.2 and worst["sel_fg"] >= 4.5 and worst["sel_bg"] >= 2.0,
          worst)
    import colorsys
    mid = tk.build_palette("off", (176, 114, 0), (112, 86, 37), 50)
    sats = []
    for key in ("color1", "color2", "color3", "color4", "color5", "color6"):
        r, g, b = [v / 255.0 for v in tk.parse_hex(mid[key])]
        sats.append(colorsys.rgb_to_hsv(r, g, b)[1])
    check("kitty mid-tone ANSI palette stays saturated",
          sum(sats) / len(sats) >= 0.50 and min(sats) >= 0.40, [round(v, 3) for v in sats])

    # Background lightness increases monotonically with the opaque slider.
    mono_bad = []
    for mode, active, inactive in MODES:
        values = [tk.relative_luminance(tk.parse_hex(tk.build_palette("off", active, inactive, lvl)["background"]))
                  for lvl in range(0, 101, 5)]
        if any(values[i] > values[i + 1] + 1e-9 for i in range(len(values) - 1)):
            mono_bad.append((mode, values))
    check("kitty opaque background luminance is monotonic in lightness", not mono_bad, mono_bad)

    # Managed block preserves user content, permissions and restores exactly.
    env_root = BASE / "kitty-files"
    cfg = env_root / "kitty"
    cfg.mkdir(parents=True)
    main = cfg / "kitty.conf"
    quick = cfg / "quick-access-terminal.conf"
    original_main = "font_family monospace\nbackground_opacity 0.4\n# user tail\n"
    original_quick = "background_opacity 0.4\nfont_size 11\n"
    main.write_text(original_main)
    quick.write_text(original_quick)
    main.chmod(0o640)
    changed = tk.apply_kitty_integration("off", (176, 114, 0), (112, 86, 37), 50, config_dir=str(cfg))
    text = main.read_text()
    check("kitty apply adds one managed block at the end",
          changed[str(main)] is True and text.count(tk.BEGIN) == 1 and text.rstrip().endswith(tk.END)
          and original_main.rstrip("\n") in text and quick.read_text().count(tk.BEGIN) == 1)
    check("kitty managed block preserves user lines and file mode",
          text.startswith(original_main.rstrip("\n")) and (main.stat().st_mode & 0o777) == 0o640,
          oct(main.stat().st_mode & 0o777))
    changed2 = tk.apply_kitty_integration("off", (176, 114, 0), (112, 86, 37), 50, config_dir=str(cfg))
    check("kitty second apply reports no changes",
          not any(changed2.values()), changed2)
    tk.apply_kitty_integration("off", (73, 205, 255), (82, 166, 197), 25, config_dir=str(cfg))
    check("kitty palette change replaces rather than duplicates the block",
          main.read_text().count(tk.BEGIN) == 1 and main.read_text().count(tk.END) == 1)
    tk.apply_kitty_integration("on", (73, 205, 255), (82, 166, 197), 25, config_dir=str(cfg))
    glass_text = main.read_text()
    check("kitty glass block omits opacity, keeps user background_opacity",
          glass_text.count(tk.BEGIN) == 1
          and "background_opacity" not in glass_text.split(tk.BEGIN)[-1]
          and "background_opacity 0.4" in glass_text.split(tk.BEGIN)[0])
    tk.restore_kitty(config_dir=str(cfg))
    check("kitty restore returns the exact original files",
          main.read_text() == original_main and quick.read_text() == original_quick,
          (repr(main.read_text()), repr(original_main)))
    empty_cfg = BASE / "empty-kitty"
    empty_cfg.mkdir()
    check("kitty apply does not create missing config files",
          tk.apply_kitty_integration("off", (176, 114, 0), (112, 86, 37), 50, config_dir=str(empty_cfg)) == {}
          and not any(empty_cfg.iterdir()))

    # s2udio palette is derived from kitty and meets documented contrast floors.
    # s2udio derives row backgrounds from text_color (0.5/0.58/0.65x); the
    # derived accent also becomes the effective body/list/border colour.
    s2_worst = {k: 99 for k in ("text", "body", "muted", "accent", "border",
                                "selection_fg", "current_fg", "highlighted_fg",
                                "hovered_fg", "tab_fg", "badge_fg", "error",
                                "success", "magenta")}
    for mode, active, inactive in MODES:
        for glass in ("on", "off"):
            for level in LEVELS:
                pal = tk.build_palette(glass, active, inactive, level)
                derived = tk.build_s2udio_colours(pal, active, inactive)
                for key in s2_worst:
                    s2_worst[key] = min(s2_worst[key], derived["contrasts"][key])
    check("s2udio contrast sweep meets documented floors",
          s2_worst["text"] >= 4.58 and s2_worst["body"] >= 4.50
          and s2_worst["muted"] >= 4.50
          and s2_worst["accent"] >= 4.50 and s2_worst["border"] >= 4.50
          and s2_worst["selection_fg"] >= 4.50 and s2_worst["current_fg"] >= 4.50
          and s2_worst["highlighted_fg"] >= 4.50
          and s2_worst["hovered_fg"] >= 4.50 and s2_worst["tab_fg"] >= 4.50
          and s2_worst["badge_fg"] >= 4.50
          and s2_worst["error"] >= 4.50 and s2_worst["success"] >= 4.50
          and s2_worst["magenta"] >= 4.50, s2_worst)

    # Opaque afternoon light: accent is the mode accent (blue-dominant), body
    # text is deeper than the accent, hover fill is brighter than the old
    # 0.58x accent but darker than selection, and selected-item ink is dark.
    light_pal = tk.build_palette("off", (73, 205, 255), (82, 166, 197), 100)
    light_colours = tk.build_s2udio_colours(light_pal, (73, 205, 255), (82, 166, 197))
    light_accent = tk.parse_hex(light_colours["accent"])
    light_body = tk.parse_hex(light_colours["body_text"])
    check("s2udio opaque light accent follows the mode accent hue",
          light_accent is not None and light_accent[2] > light_accent[1] > light_accent[0]
          and light_accent[2] - light_accent[0] >= 60
          and light_colours["contrasts"]["accent"] >= 4.50,
          (light_colours["accent"], light_colours["contrasts"]))
    check("s2udio opaque light body text is darker than the accent",
          light_body is not None and light_body[0] < light_accent[0]
          and light_body[1] < light_accent[1] and light_body[2] < light_accent[2]
          and light_colours["contrasts"]["body"] >= 4.50,
          (light_colours["body_text"], light_colours["accent"], light_colours["contrasts"]["body"]))
    check("s2udio hover highlight is brighter than old hover, darker than selection",
          light_colours["old_hover_luminance"] < light_colours["hover_luminance"]
          < light_colours["selection_luminance"]
          and light_colours["contrasts"]["hovered_fg"] >= 4.50
          and light_colours["current_foreground"] == "#ffffff"
          and light_colours["highlighted_foreground"] == "#000000",
          (light_colours["old_hover_luminance"], light_colours["hover_luminance"],
           light_colours["selection_luminance"], light_colours["contrasts"]["hovered_fg"]))
    check("s2udio opaque light selection supports both white and dark ink",
          light_colours["contrasts"]["selection_fg"] >= 4.50
          and light_colours["contrasts"]["highlighted_fg"] >= 4.50
          and light_colours["derived_current_background"] == light_colours["selection_background"]
          and light_colours["derived_hovered_background"] == light_colours["hover_background"],
          (light_colours["selection_background"], light_colours["contrasts"]))
    check("s2udio active-tab highlight text is readable baby blue",
          light_colours["tab_active_foreground"] == "#bcecff"
          and light_colours["tab_active_background"] == light_colours["hover_background"]
          and light_colours["contrasts"]["tab_fg"] >= 4.50,
          (light_colours["tab_active_foreground"], light_colours["tab_active_background"],
           light_colours["contrasts"]["tab_fg"]))

    s2_root = BASE / "s2udio"
    s2_dir = s2_root / "config" / "s2udio"
    (s2_dir / "themes").mkdir(parents=True)
    (s2_dir / "themes" / "default.ron").write_text(S2UDIO_TEMPLATE)
    (s2_dir / "config.ron").write_text(S2UDIO_CONFIG)
    (s2_dir / "state.ron").write_text(S2UDIO_STATE)
    with temp_env(s2_root, XDG_STATE_HOME=str(s2_root / "state"),
                  XDG_CONFIG_HOME=str(s2_root / "config"), HOME=str(s2_root / "home")):
        result = tk.apply_s2udio((176, 114, 0), (112, 86, 37), lightness=50, glass="off",
                                 s2udio_dir=str(s2_dir), config_dir=str(cfg))
        theme_text = (s2_dir / "themes" / "klass.ron").read_text()
        config_text = (s2_dir / "config.ron").read_text()
        state_text = (s2_dir / "state.ron").read_text()
        expected = tk.build_s2udio_colours(
            tk.build_palette("off", (176, 114, 0), (112, 86, 37), 50),
            (176, 114, 0), (112, 86, 37))
        check("s2udio apply writes theme and selects it",
              "klass.ron" in str(result) and 'theme: "klass"' in config_text
              and 'auto_theme_source: Some("off")' in state_text, result)
        check("s2udio apply replaces stale state appearance with managed colours",
              "appearance: Some([" in state_text and "theme_flags: None" in state_text
              and state_text.count('Some("#') == 4
              and 'Some("%s")' % expected["body_text"] in state_text
              and 'Some("%s")' % expected["selection_background"] in state_text
              and 'Some("%s")' % expected["highlighted_foreground"] in state_text
              and '"#8f8f8f"' not in state_text and '"#474747"' not in state_text, state_text)
        check("s2udio theme disables automatic accent derivation and carries explicit roles",
              "text_color: None" in theme_text
              and 'borders_style: (fg: "%s")' % expected["accent"] in theme_text
              and 'highlighted_item_style: (fg: "%s", modifiers: "Bold")' % (
                  expected["highlighted_foreground"]) in theme_text
              and 'current_item_style: (fg: "%s", bg: "%s", modifiers: "Bold")' % (
                  expected["current_foreground"], expected["hover_background"]) in theme_text
              and 'active_style: (fg: "%s", bg: "%s", modifiers: "Bold")' % (
                  expected["tab_active_foreground"], expected["tab_active_background"]) in theme_text)
        check("s2udio theme replaces legacy low-contrast literals",
              all(old not in theme_text for old in ('"#8f8f8f"', '"#4b4b4b"', '"#a8a8a8"', '"#575757"'))
              and 'preview_label_style: (fg: "%s"' % expected["body_text"] in theme_text)
        check("s2udio theme adds explicit preview and scrollbar colours",
              'preview_label_style: (fg: "%s"' % expected["body_text"] in theme_text
              and 'preview_metadata_group_style: (fg: "%s"' % expected["muted"] in theme_text
              and 'track_style: (fg: "%s")' % expected["muted"] in theme_text
              and 'ends_style: (fg: "%s")' % expected["accent"] in theme_text, theme_text[:400])
        before = (s2_dir / "themes" / "klass.ron").read_text()
        state_before = (s2_dir / "state.ron").read_text()
        tk.apply_s2udio((176, 114, 0), (112, 86, 37), lightness=50, glass="off",
                        s2udio_dir=str(s2_dir), config_dir=str(cfg))
        check("s2udio second apply is idempotent",
              (s2_dir / "themes" / "klass.ron").read_text() == before
              and (s2_dir / "state.ron").read_text() == state_before)
        backup = s2_root / "state" / "klass" / "theme-kitty-s2udio.json"
        check("s2udio backup recorded", backup.is_file() and backup.read_text().strip() != "")
        tk.restore_s2udio(s2udio_dir=str(s2_dir))
        check("s2udio restore removes generated theme and restores config/state",
              not (s2_dir / "themes" / "klass.ron").exists()
              and (s2_dir / "config.ron").read_text() == S2UDIO_CONFIG
              and (s2_dir / "state.ron").read_text() == S2UDIO_STATE)

    # Opaque themes derive the selection fill from Dolphin/KDE Colors:Selection
    # (balanced so white current ink and black selected-chapter ink both pass).
    dolphin_root = BASE / "s2udio-dolphin"
    dolphin_dir = dolphin_root / "config" / "s2udio"
    (dolphin_dir / "themes").mkdir(parents=True)
    (dolphin_dir / "themes" / "default.ron").write_text(S2UDIO_TEMPLATE)
    (dolphin_dir / "config.ron").write_text(S2UDIO_CONFIG)
    (dolphin_dir / "state.ron").write_text(S2UDIO_STATE)
    (dolphin_root / "config" / "kdeglobals").write_text(
        "[Colors:Selection]\nBackgroundNormal=58,139,170\nForegroundNormal=0,0,0\n")
    with temp_env(dolphin_root, XDG_STATE_HOME=str(dolphin_root / "state"),
                  XDG_CONFIG_HOME=str(dolphin_root / "config"),
                  HOME=str(dolphin_root / "home")):
        tk.apply_s2udio((73, 205, 255), (82, 166, 197), lightness=100, glass="off",
                        s2udio_dir=str(dolphin_dir), config_dir=str(cfg))
        dolphin_theme = (dolphin_dir / "themes" / "klass.ron").read_text()
        dolphin_state = (dolphin_dir / "state.ron").read_text()
        dolphin_colours = tk.build_s2udio_colours(
            tk.build_palette("off", (73, 205, 255), (82, 166, 197), 100),
            (73, 205, 255), (82, 166, 197),
            highlight_background=(58, 139, 170))
        check("s2udio opaque highlight derives Dolphin selection with balanced contrast",
              dolphin_colours["selection_background"] == "#347e99"
              and dolphin_colours["current_foreground"] == "#ffffff"
              and dolphin_colours["highlighted_foreground"] == "#000000"
              and 'current_item_style: (fg: "#ffffff", bg: "%s"' % (
                  dolphin_colours["hover_background"]) in dolphin_theme
              and 'Some("#347e99")' in dolphin_state
              and 'Some("#204f61")' in dolphin_state
              and 'Some("#000000")' in dolphin_state
              and dolphin_colours["contrasts"]["current_fg"] >= 4.50
              and dolphin_colours["contrasts"]["highlighted_fg"] >= 4.50
              and dolphin_colours["contrasts"]["hovered_fg"] >= 4.50,
              (dolphin_colours["selection_background"], dolphin_colours["selection_foreground"],
               dolphin_colours["hover_background"], dolphin_colours["contrasts"], dolphin_state))


def test_yapfast_design():
    print("\n-- Yapfast design constraints --")
    ti = load_tool("design_integrate", "theme-integrate.py")
    template = ti.load_glass_template()["custom_themes"][0]
    required = (set(template["colours"]) - {"danger", "danger-hover", "on-danger"}) | {
        "accent-text", "on-accent", "text", "secondary", "muted", "link",
        "menu", "composer", "code", "embed", "members", "account", "actions",
        "tooltip", "row-selected", "on-tooltip", "row-selected-text", "mention-chip",
        "live", "loud", "faint",
    }
    ground_targets = {
        "raised": 1.44, "field": 1.44, "menu": 1.44, "actions": 1.44,
        "composer": 1.44, "embed": 1.44, "tooltip": 1.44,
        "code": 1.38, "sunken": 1.31, "button-default": 1.55,
        "button-default-hover": 1.80, "hover": 1.40, "row-hover": 1.38,
        "active": 1.60, "row-selected": 1.60, "accent-soft": 1.50,
    }
    outline_targets = {"line": 2.36, "outline": 2.36, "outline-chat": 2.36,
                       "outline-field": 2.36, "edge": 2.95}
    colors = [m[1] for m in MODES] + [(220, 40, 40), (73, 205, 120),
                                      (150, 60, 200), (250, 220, 30), (255, 255, 255), (20, 20, 20)]
    bad = []
    worst_contrast = 99
    for active in colors:
        for level in LEVELS:
            for glass in ("on", "off"):
                theme = (ti.make_glass_yapfast_theme(template, active, active, "test")
                         if glass == "on" else
                         ti.make_opaque_yapfast_theme(template, active, "test", lightness=level))
                cs = theme["colours"]
                if not required.issubset(cs):
                    bad.append(("missing keys", active, level, glass, sorted(required - set(cs))))
                    continue
                if any(not isinstance(v, str) or not HEX_RE.match(v) for v in cs.values()):
                    bad.append(("invalid colour", active, level, glass))
                if (cs["live"], cs["loud"], cs["faint"]) != ("#3ecf7e", "#ff8c42", "#8c8fa1"):
                    bad.append(("status colours changed", active, level, glass))
                if any(k in cs for k in ("danger", "danger-hover", "on-danger")):
                    bad.append(("disabled danger keys present", active, level, glass))
                rgb = {k: ti.parse_hex(v) for k, v in cs.items() if ti.parse_hex(v)}
                grounds = [rgb[k] for k in ti.YAPFAST_TEXT_SURFACES if k in rgb]
                dark_worst = min(ti.contrast_ratio((0, 0, 0), g) for g in grounds)
                light_worst = min(ti.contrast_ratio((255, 255, 255), g) for g in grounds)
                feasible = max(dark_worst, light_worst)
                # Mid-tone bright accents make 4.5 unreachable on every surface simultaneously;
                # the palette then falls back to the best achievable contrast (never mid-grey mush).
                limit = 4.5 if feasible >= 4.55 else max(3.0, feasible - 0.03)
                roles = [("text", 4.5), ("secondary", 4.5), ("muted", 4.5),
                         ("link", 4.5), ("accent-text", 4.5)]
                for key, target in roles:
                    value = min(ti.contrast_ratio(rgb[key], g) for g in grounds)
                    worst_contrast = min(worst_contrast, value)
                    if value < min(target, limit) - 1e-6:
                        bad.append(("contrast", key, active, level, glass, round(value, 3)))
                on_accent = min(ti.contrast_ratio(rgb["on-accent"], rgb["accent"]),
                                ti.contrast_ratio(rgb["on-accent"], rgb["accent-hover"]))
                if on_accent < 4.5 - 1e-6:
                    bad.append(("on-accent", active, level, glass, round(on_accent, 3)))
                panel = rgb["panel"]
                for key, target in ground_targets.items():
                    value = ti.contrast_ratio(rgb[key], panel)
                    if value < target - 1e-6:
                        bad.append(("surface separation", key, active, level, glass, round(value, 3)))
                for key, target in outline_targets.items():
                    value = ti.contrast_ratio(rgb[key], panel)
                    if value < target - 1e-6:
                        bad.append(("outline separation", key, active, level, glass, round(value, 3)))
                if glass == "on":
                    if not theme.get("dark") or ti.relative_luminance(rgb["panel"]) > 0.12:
                        bad.append(("glass must stay dark", active, level))
                else:
                    if level == 0 and not theme.get("dark"):
                        bad.append(("L0 opaque should be dark", active))
                    if level == 100 and theme.get("dark"):
                        bad.append(("L100 opaque should be light", active))
    check("Yapfast palette sweep keeps tokens, contrast and surface hierarchy",
          not bad, f"{len(bad)} violations, worst text contrast={worst_contrast:.2f}, first={bad[:4]}")

    # Package structure and window layer differ correctly between glass and opaque.
    glass_theme = ti.make_glass_yapfast_theme(template, (176, 114, 0), (112, 86, 37), "live")
    opaque_theme = ti.make_opaque_yapfast_theme(template, (176, 114, 0), "live", lightness=0)
    glass_manifest = json.loads(dict(ti.yapfast_package_files(glass_theme, 80))["theme.json"])
    opaque_manifest = json.loads(dict(ti.yapfast_package_files(opaque_theme, 0))["theme.json"])
    gsurf = glass_manifest["art"]["surfaces"]
    osurf = opaque_manifest["art"]["surfaces"]
    check("Yapfast glass package: 80% see-through, composer overlay, no opaque slabs",
          glass_manifest["window"]["see_through"] == 80
          and gsurf.get("composer", {}).get("opacity") == 0
          and "account" not in gsurf and "profile-pane" not in gsurf and "card" in gsurf)
    check("Yapfast opaque package: 0% see-through, opaque account/profile art, no composer overlay",
          opaque_manifest["window"]["see_through"] == 0
          and all(k in osurf for k in ("account", "profile-pane", "card"))
          and "composer" not in osurf)
    png_entries = [(name, data) for name, data in ti.yapfast_package_files(glass_theme, 80)
                   if name.endswith(".png")]
    check("Yapfast package artwork is deterministic PNG",
          {name for name, _ in png_entries} == {"art/panel.png", "art/sidebar.png"}
          and all(data.startswith(b"\x89PNG\r\n\x1a\n") for _, data in png_entries)
          and ti.yapfast_package_files(glass_theme, 80) == ti.yapfast_package_files(glass_theme, 80))
    for manifest in (glass_manifest, opaque_manifest):
        check("Yapfast manifest keeps metadata/version/shape",
              manifest.get("id", "").startswith("local.klass.")
              and manifest.get("theme_api") == 1
              and manifest.get("shape", {}).get("outline_width") == 2
              and manifest.get("shape", {}).get("card", {}).get("border") == 2)

    # Lightness endpoints and monotonic panel luminance for opaque themes.
    mono_bad = []
    for active in [m[1] for m in MODES]:
        lum = [ti.relative_luminance(ti.parse_hex(
            ti.make_opaque_yapfast_theme(template, active, "x", lightness=level)["colours"]["panel"]))
            for level in range(0, 101, 5)]
        if any(lum[i] > lum[i + 1] + 0.005 for i in range(len(lum) - 1)):
            mono_bad.append(active)
    check("Yapfast opaque panel luminance is monotonic in lightness", not mono_bad, mono_bad)

    # Launcher patching: exactly one --theme-dev, quoted paths with spaces, idempotent.
    root = BASE / "home with space"
    data = root / "data"
    cfg = root / "config"
    (data / "applications").mkdir(parents=True)
    (cfg / "autostart").mkdir(parents=True)
    menu = data / "applications" / "io.github.yapfast.Yapfast.desktop"
    auto = cfg / "autostart" / "io.github.yapfast.Yapfast.desktop"
    menu.write_text("[Desktop Entry]\nExec=/opt/yapfast --theme-dev=/old/path --open-link %u\n")
    auto.write_text("[Desktop Entry]\nExec=/opt/yapfast --background\n")
    with temp_env(root, HOME=str(root), XDG_DATA_HOME=str(data), XDG_CONFIG_HOME=str(cfg)):
        changed = ti.ensure_yapfast_theme_dev()
        live = str((data / "yapfast" / "themes" / "klass" / "live").resolve())
        menu_exec = next(l for l in menu.read_text().splitlines() if l.startswith("Exec="))
        auto_exec = next(l for l in auto.read_text().splitlines() if l.startswith("Exec="))
        check("Yapfast theme-dev runs once and is idempotent",
              changed is True and ti.ensure_yapfast_theme_dev() is False)
        check("Yapfast menu entry replaces old flag and quotes spaced path",
              menu_exec.count("--theme-dev") == 1 and f'--theme-dev "{live}"' in menu_exec
              and "--open-link %u" in menu_exec, menu_exec)
        check("Yapfast autostart appends the quoted flag", auto_exec == f'Exec=/opt/yapfast --background --theme-dev "{live}"',
              auto_exec)


def test_steam_design():
    print("\n-- Steam/Millennium design constraints --")
    ti = load_tool("design_integrate_steam", "theme-integrate.py")
    bad = []
    worst = {"sel_fg": 99, "text_bg": 99}
    mono_bad = []
    for mode, active, inactive in MODES:
        lum = []
        for level in range(0, 101, 5):
            pal = ti.steam_palette_colors(active, inactive, level)
            lum.append(ti.relative_luminance(pal["bg"]))
        if any(lum[i] > lum[i + 1] + 1e-9 for i in range(len(lum) - 1)) or lum[0] >= lum[-1]:
            mono_bad.append((mode, lum[0], lum[-1]))
        for level in LEVELS:
            pal = ti.steam_palette_colors(active, inactive, level)
            if any(not isinstance(v, tuple) or len(v) != 3 for v in pal.values()):
                bad.append(("shape", mode, level))
            sel = ti.contrast_ratio(pal["selectionFg"], pal["selectionBg"])
            worst["sel_fg"] = min(worst["sel_fg"], sel)
            dark_ink = ti.contrast_ratio((20, 22, 24), pal["selectionBg"])
            light_ink = ti.contrast_ratio((245, 245, 245), pal["selectionBg"])
            if sel < max(dark_ink, light_ink) - 1e-9:
                bad.append(("selection uses weaker ink", mode, level, round(sel, 2)))
            if level in (0, 100):
                text_c = ti.contrast_ratio(pal["text"], pal["bg"])
                worst["text_bg"] = min(worst["text_bg"], text_c)
                if text_c < 4.5 - 1e-6:
                    bad.append(("endpoint text contrast", mode, level, round(text_c, 2)))
            if (level == 0 or level < 50) and ti.relative_luminance(pal["bg"]) >= 0.18:
                bad.append(("dark endpoint/level should be dark", mode, level))
            if level == 100 and ti.relative_luminance(pal["bg"]) < 0.18:
                bad.append(("light endpoint should be light", mode, level))
    check("Steam palette sweep: endpoints, light threshold and selection ink",
          not bad, f"worst={worst}, first={bad[:4]}")
    check("Steam background luminance is monotonic in lightness", not mono_bad, mono_bad)

    pal = ti.steam_palette_colors((176, 114, 0), (112, 86, 37), 50)
    css = ti.steam_opaque_css(STEAM_FIXTURE, pal)
    check("Steam opaque CSS replaces transparent keyword and nonzero-alpha rgba",
          "transparent" not in css and "rgba(0, 0, 0, 0.5)" not in css
          and ti.rgb_hex(pal["bg"]) in css and ti.rgb_hex(pal["text"]) in css, css)
    check("Steam opaque CSS adds a scoped opaque theme override",
          "Klass opaque theme (Steam/Millennium)" in css and "html.MillenniumWindow_MainSteamWindow" in css)
    light_css = ti.steam_opaque_css(STEAM_FIXTURE, ti.steam_palette_colors((176, 114, 0), (112, 86, 37), 100))
    check("Steam light theme declares color-scheme: light",
          "color-scheme: light" in light_css and "color-scheme: dark" not in light_css)

    # apply_steam writes state and CSS consistently and is idempotent.
    root = BASE / "steam"
    data = root / "data"
    state_dir = root / "state"
    (data / "klass").mkdir(parents=True)
    (data / "klass" / "steam-theme.css").write_text(STEAM_FIXTURE)
    with temp_env(root, HOME=str(root), XDG_DATA_HOME=str(data), XDG_STATE_HOME=str(state_dir)):
        ti.apply_steam("off", (176, 114, 0), (112, 86, 37), {}, lightness=25)
        st_path = state_dir / "klass" / "steam-theme.json"
        css_path = state_dir / "klass" / "steam-theme.css"
        st = json.loads(st_path.read_text())
        check("Steam state payload is complete and matches palette",
              st.get("glass") is False and st.get("lightness") == 25
              and st.get("light") is False and all(HEX_RE.match(v) for v in st.get("palette", {}).values())
              and st.get("steamuiBuild") is not None)
        check("Steam generated CSS starts with build header",
              css_path.read_text().startswith("/* Steam UI build: "))
        first_mtime = (st_path.stat().st_mtime_ns, css_path.stat().st_mtime_ns)
        ti.apply_steam("off", (176, 114, 0), (112, 86, 37), {}, lightness=25)
        check("Steam second apply is a no-op",
              (st_path.stat().st_mtime_ns, css_path.stat().st_mtime_ns) == first_mtime)


def test_colorscheme_design():
    print("\n-- opaque KDE colour scheme design constraints --")
    tc = load_tool("design_colorscheme", "theme-colorscheme.py")
    tg = load_tool("design_gtk", "theme-gtk.py")
    source = REPO / "darkly-fork" / "colors" / "klass.colors"
    source_hash = hashlib.sha256(source.read_bytes()).hexdigest()
    out = BASE / "scheme" / "klass-opaque.colors"
    out.parent.mkdir(parents=True)
    bad = []
    mono_bad = []
    cross_bad = []
    sel_worst = 99
    for mode, active, inactive in MODES:
        windows = []
        first_bytes = None
        for level in LEVELS:
            tc.generate(str(source), str(out), active, inactive, lightness=level)
            data = out.read_bytes()
            if level == 0:
                first_bytes = data
                tc.generate(str(source), str(out), active, inactive, lightness=level)
                if out.read_bytes() != first_bytes:
                    bad.append(("non-deterministic", mode))
            parser = configparser.ConfigParser(interpolation=None)
            parser.optionxform = str
            parser.read(out, encoding="utf-8")
            if parser.get("General", "ColorScheme", fallback="") != "klass-opaque":
                bad.append(("ColorScheme key", mode, level))
            name = parser.get("General", "Name", fallback="")
            if name != "Klass Opaque":
                bad.append(("Name should be Klass Opaque", mode, level, name))
            # Klass source sections and keys all survive; no alpha channel remains.
            src = configparser.ConfigParser(interpolation=None)
            src.optionxform = str
            src.read(source, encoding="utf-8")
            if parser.sections() != src.sections():
                bad.append(("sections changed", mode, level))
            for sec in parser.sections():
                if not sec.startswith("Colors:"):
                    continue
                if set(parser.options(sec)) != set(src.options(sec)):
                    bad.append(("keys changed", mode, level, sec))
                for key in parser.options(sec):
                    value = parser.get(sec, key)
                    parts = value.split(",")
                    if len(parts) != 3 or not all(p.strip().lstrip("-").isdigit() for p in parts):
                        bad.append(("colour not opaque rgb", mode, level, sec, key, value))
            # Main KDE layers must stay in lockstep with the shared GTK palette model.
            model = tg.kde_main_layers(active, level / 100.0)
            mapped = {
                "window_normal": ("Colors:Window", "BackgroundNormal"),
                "header_normal": ("Colors:Header", "BackgroundNormal"),
                "window_alternate": ("Colors:Window", "BackgroundAlternate"),
            }
            for model_key, (sec, key) in mapped.items():
                actual = tuple(int(x) for x in parser.get(sec, key).split(","))
                if tuple(model[model_key]) != actual:
                    cross_bad.append((mode, level, model_key, actual, tuple(model[model_key])))
            windows.append(parser.get("Colors:Window", "BackgroundNormal"))
            # Selection text must be readable.
            sel_bg = tuple(int(x) for x in parser.get("Colors:Selection", "BackgroundNormal").split(","))
            sel_fg = tuple(int(x) for x in parser.get("Colors:Selection", "ForegroundNormal").split(","))
            ratio = tc.contrast_ratio(sel_fg, sel_bg)
            sel_worst = min(sel_worst, ratio)
            if ratio < 4.5 - 1e-6:
                bad.append(("selection contrast", mode, level, round(ratio, 3)))
        lum = [ti_relative_luminance(tuple(int(x) for x in value.split(","))) for value in windows]
        if any(lum[i] > lum[i + 1] + 1e-9 for i in range(len(lum) - 1)):
            mono_bad.append(mode)
    check("opaque colour schemes are complete, opaque and deterministic", not bad,
          f"{len(bad)} violations, first={bad[:5]}")
    check("opaque colour scheme main layers match shared KDE/GTK model", not cross_bad,
          cross_bad[:5])
    check("opaque colour scheme lightness is monotonic", not mono_bad, mono_bad)
    check("opaque selection foreground meets AA contrast across modes/levels",
          sel_worst >= 4.5 - 1e-6, sel_worst)
    check("theme-colorscheme leaves the source Klass scheme untouched",
          hashlib.sha256(source.read_bytes()).hexdigest() == source_hash)


def ti_relative_luminance(rgb):
    def channel(value):
        value = max(0.0, min(1.0, value / 255.0))
        if value <= 0.03928:
            return value / 12.92
        return ((value + 0.055) / 1.055) ** 2.4
    r, g, b = rgb
    return 0.2126 * channel(r) + 0.7152 * channel(g) + 0.0722 * channel(b)


def test_desktoptheme_design():
    print("\n-- Plasma desktop theme design constraints --")
    dt = load_tool("design_desktoptheme", "theme-desktoptheme.py")
    bad = []

    for glass in ("auto", "on", "off"):
        for kind in ("dialog", "panel", "tooltip", "widget", "translucent"):
            for variant in ("base", "translucent"):
                style = dt.style_for(kind, variant, glass)
                if glass == "off":
                    if style["alpha"] != 1.0:
                        bad.append(("glass off must be opaque", kind, variant, style))
                elif variant == "base":
                    if abs(style["alpha"] - dt.GLASS_ALPHA[kind]) > 1e-9:
                        bad.append(("glass base alpha", kind, style))
                    if not 0.4 <= style["alpha"] <= 0.7:
                        bad.append(("glass alpha range", kind, style))
                else:
                    expected = max(0.24, dt.GLASS_ALPHA[kind] - dt.TRANSLUCENT_DELTA)
                    if abs(style["alpha"] - expected) > 1e-9 or style["alpha"] >= dt.GLASS_ALPHA[kind]:
                        bad.append(("translucent variant", kind, style))
            for variant in ("solid", "opaque"):
                style = dt.style_for(kind, variant, "on")
                if style["alpha"] != 1.0:
                    bad.append(("opaque variant", kind, variant, style))
    check("Plasma style opacity matrix: opaque variants 1.0, glass variants translucent", not bad, bad[:4])

    source = BASE / "dt-source"
    source.mkdir(parents=True)
    (source / "extra.svg").write_text("<svg/>\n")
    (source / "metadata.json.in").write_text('{"KPlugin": {"Name": "Source"}}\n')
    (source / "VERSION").write_text("2.0\n")
    files = dt.build_theme_files(source, "klass", 12, "on", "2.0", include_extras=True)
    manifest = json.loads(files[dt.MANIFEST_NAME])
    check("desktoptheme manifest records generator inputs",
          manifest == {"schema": 1, "theme": "klass", "radius": 12, "glass": "on",
                       "version": "2.0", "generator": "tools/theme-desktoptheme.py"}, manifest)
    expected_surface = ["dialogs/background.svg", "widgets/background.svg",
                        "widgets/panel-background.svg", "widgets/tooltip.svg",
                        "widgets/translucentbackground.svg"]
    check("desktoptheme generates all base/variant surfaces and keeps source extras",
          all(rel in files for rel in expected_surface)
          and all(f"{variant}/{rel}" in files for variant in dt.VARIANTS for rel in expected_surface)
          and "widgets/lineedit.svg" in files and "extra.svg" in files
          and not any(rel.startswith("solid/") and rel == "extra.svg" for rel in files))

    # Variant alpha roles are visibly encoded in SVGs.
    def background_opacities(svg_bytes):
        text = svg_bytes.decode()
        return [float(x) for x in re.findall(
            r'class="ColorScheme-Background" fill-opacity="([0-9.]+)"', text)]

    base_ops = background_opacities(files["dialogs/background.svg"])
    opaque_ops = background_opacities(files["opaque/dialogs/background.svg"])
    translucent_ops = background_opacities(files["translucent/dialogs/background.svg"])
    check("desktoptheme glass base/opaque/translucent SVG roles use expected alphas",
          set(base_ops) <= {0.64} and set(base_ops) == {0.64}
          and set(opaque_ops) <= {1.0} and 1.0 in opaque_ops
          and set(translucent_ops) <= {0.46} and set(translucent_ops) == {0.46},
          (set(base_ops), set(opaque_ops), set(translucent_ops)))
    off_files = dt.build_theme_files(source, "klass", 12, "off", "2.0", include_extras=False)
    off_ops = background_opacities(off_files["dialogs/background.svg"])
    off_variant = background_opacities(off_files["translucent/dialogs/background.svg"])
    check("desktoptheme glass=off pins every variant to opaque backgrounds",
          set(off_ops) == {1.0} and set(off_variant) == {1.0}, (set(off_ops), set(off_variant)))
    check("desktoptheme glass=off disables BlurBehind, on/auto enables it",
          b"enabled=false" in off_files["plasmarc"]
          and b"enabled=true" in files["plasmarc"]
          and b"enabled=true" in dt.build_theme_files(source, "klass", 12, "auto", "2.0", False)["plasmarc"])
    check("desktoptheme metadata carries package identity",
          json.loads(files["metadata.json"])["KPlugin"]["Id"] == "klass"
          and json.loads(files["metadata.json"])["KPlugin"]["Name"] == "Klass"
          and json.loads(files["metadata.json"])["KPackageStructure"] == "Plasma/Theme")
    check("desktoptheme build output is deterministic",
          dt.build_theme_files(source, "klass", 12, "on", "2.0", include_extras=True) == files)
    small = dt.build_theme_files(source, "klass", 8, "on", "2.0", include_extras=False)
    large = dt.build_theme_files(source, "klass", 24, "on", "2.0", include_extras=False)
    check("desktoptheme radius reaches generated SVGs and manifest",
          small["dialogs/background.svg"] != large["dialogs/background.svg"]
          and json.loads(small[dt.MANIFEST_NAME])["radius"] == 8
          and json.loads(large[dt.MANIFEST_NAME])["radius"] == 24)

    # compare_or_write check mode detects drift and is idempotent after writing.
    install = BASE / "dt-install"
    changed, unchanged = dt.compare_or_write(install, files, check=False)
    check("desktoptheme first write installs all files",
          len(changed) == len(files) and unchanged == 0, (len(changed), len(files)))
    check("desktoptheme check mode passes immediately after write",
          dt.compare_or_write(install, files, check=True) == ([], len(files)))
    target = install / "dialogs" / "background.svg"
    target.write_text("<svg/>\n")
    drift, _ = dt.compare_or_write(install, files, check=True)
    check("desktoptheme check mode reports a hand-edited file", drift == ["dialogs/background.svg"], drift)

    kwinrc = BASE / "dt-kwinrc"
    kwinrc.write_text("[Effect-blurplus]\nTopCornerRadius=8\nBottomCornerRadius=8\n"
                      "UseDeclaredCornerRadius=false\n")
    changed = dt.sync_glass_corner_radius(kwinrc, 24, "on")
    text = kwinrc.read_text()
    check("desktoptheme syncs Glass window radius to style radius",
          changed is True and "TopCornerRadius=24" in text and "BottomCornerRadius=24" in text
          and dt.sync_glass_corner_radius(kwinrc, 24, "on") is False)
    check("desktoptheme does not change window radii when Glass is off",
          dt.sync_glass_corner_radius(kwinrc, 30, "off") is False
          and "TopCornerRadius=24" in kwinrc.read_text())
    kwinrc.write_text("[Effect-blurplus]\nTopCornerRadius=8\nBottomCornerRadius=8\n"
                      "UseDeclaredCornerRadius=true\n")
    check("desktoptheme respects UseDeclaredCornerRadius",
          dt.sync_glass_corner_radius(kwinrc, 30, "on") is False
          and "TopCornerRadius=8" in kwinrc.read_text())


def test_integration_order():
    print("\n-- integration concurrency --")
    ti = load_tool("design_integrate_order", "theme-integrate.py")
    calls = []
    barrier_errors = []
    barrier = threading.Barrier(3)  # KDE sync + kitty + Yapfast must overlap
    names = ("apply_darkly", "apply_kde", "apply_kitty", "apply_s2udio_tool",
             "apply_zen", "apply_gtk", "apply_yapfast", "apply_steam",
             "apply_plasma_style", "save_state")
    originals = {name: getattr(ti, name) for name in names}
    originals["load_state"] = ti.load_state
    root = BASE / "order"
    try:
        with temp_env(root, HOME=str(root), XDG_STATE_HOME=str(root / "state"),
                      XDG_DATA_HOME=str(root / "data"), XDG_CONFIG_HOME=str(root / "config")):
            for name in names:
                setattr(ti, name, lambda *a, _name=name, **k: calls.append(_name))
            for name in ("apply_kde", "apply_kitty", "apply_yapfast"):
                def synced(*a, _name=name, **k):
                    try:
                        barrier.wait(timeout=1.5)
                    except threading.BrokenBarrierError:
                        barrier_errors.append(_name)
                    calls.append(_name)
                setattr(ti, name, synced)
            ti.load_state = lambda: {}
            ti.apply_glass("on", (176, 114, 0), (112, 86, 37), "klass", False, lightness=0)
    finally:
        for name, fn in originals.items():
            setattr(ti, name, fn)
    check("independent integrations run concurrently (KDE, kitty, Yapfast overlap)",
          not barrier_errors and all(n in calls for n in ("apply_kde", "apply_kitty", "apply_yapfast")),
          (calls, barrier_errors))
    check("all integration steps run and state is saved",
          set(names).issubset(calls), calls)


def test_kde_repair_design():
    print("\n-- KDE repair debounce design constraints --")
    tkde = load_tool("design_theme_kde", "theme-kde.py")
    cfg = BASE / "repair-kdeglobals"
    cfg.write_text("[General]\nColorScheme=klass\n")
    started = time.monotonic()
    tkde.wait_for_config_settle(str(cfg), 0.0)
    check("theme-kde settle=0 returns immediately", time.monotonic() - started < 0.15)
    started = time.monotonic()
    tkde.wait_for_config_settle(str(cfg), 0.2)
    elapsed = time.monotonic() - started
    check("theme-kde settle waits for a quiet kdeglobals window",
          0.18 <= elapsed < 1.5, round(elapsed, 3))
    lock_root = BASE / "kde-lock"
    with temp_env(lock_root, HOME=str(lock_root), XDG_STATE_HOME=str(lock_root / "state")):
        with tkde.mono_icon_lock():
            with tkde.mono_icon_lock():
                pass
        check("theme-kde icon lock is reentrant within one process", True)
        transition_path = lock_root / "state" / "klass" / "theme-transition.lock"
        transition_path.parent.mkdir(parents=True, exist_ok=True)
        with open(transition_path, "a") as handle:
            fcntl.flock(handle.fileno(), fcntl.LOCK_SH)
            active = tkde.integration_in_progress()
            fcntl.flock(handle.fileno(), fcntl.LOCK_UN)
        check("theme-kde repair skips while a transition holds the shared marker",
              active is True and tkde.integration_in_progress() is False)
    klass_text = (REPO / "tools" / "klass").read_text(encoding="utf-8")
    set_accent_at = klass_text.index("--set-accent")
    prepare_at = klass_text.index("--prepare-icons")
    check("klass writes the new accent before applying a colour scheme",
          set_accent_at < klass_text.index("apply_klass_colorscheme klass-opaque")
          and set_accent_at < klass_text.index("apply_klass_colorscheme klass"))
    check("klass switches cached icons before applying a colour scheme",
          prepare_at < klass_text.index("apply_klass_colorscheme klass-opaque")
          and prepare_at < klass_text.index("apply_klass_colorscheme klass"))
    prepare_darkly_at = klass_text.index("--prepare-darkly")
    check("klass restores Dorkly's Glass state before applying klass",
          set_accent_at < prepare_darkly_at < klass_text.index("apply_klass_colorscheme klass"))
    check("klass refreshes the Klass scheme when only the accent changed",
          "accent_changed" in klass_text
          and 'apply_klass_colorscheme klass "$current_scheme"' in klass_text)
    check("klass rejects unknown/option-like mode arguments safely",
          "unknown mode" in klass_text and "_mode_upper" in klass_text)
    integrate_text = (REPO / "tools" / "theme-integrate.py").read_text(encoding="utf-8")
    check("KDE integration rechecks request token under the icon lock",
          "with helper.mono_icon_lock():" in integrate_text
          and "transition_request_current(request_token)" in integrate_text)


def test_gui_nonblocking():
    print("\n-- settings GUI non-blocking D-Bus --")
    reconf = (REPO / "effect-cpp" / "common" / "ReconfigureEffects.h").read_text(encoding="utf-8")
    panels = (REPO / "effect-cpp" / "config" / "EffectPanels.cpp").read_text(encoding="utf-8")
    check("effect reconfigure helper uses async D-Bus calls only",
          "QDBus::Block" not in reconf and "bus.call(" not in reconf
          and "asyncCall(" in reconf and "QDBusPendingCallWatcher" in reconf)
    check("KCM waits for integration only under the explicit scheduler marker",
          'KLASS_WAIT_FOR_INTEGRATE' in (REPO / "tools" / "klass").read_text(encoding="utf-8")
          and 'if [ -n "${INVOCATION_ID:-}" ]' not in (REPO / "tools" / "klass").read_text(encoding="utf-8"))
    check("ShapeCorners window list query is async",
          'interface.call(QStringLiteral("get_window_titles"))' not in panels
          and 'asyncCall(QStringLiteral("get_window_titles"))' in panels)


def test_effective_design():
    print("\n-- theme-effective design constraints --")
    eff = load_tool("design_effective", "theme-effective.py")
    root = BASE / "effective"
    cfg = root / "config"
    cfg.mkdir(parents=True)
    kwinrc = cfg / "kwinrc"
    kwinrc.write_text("# user comment\n[General]\nKeep=1\n\n[Round-Corners]\nSize=18\n"
                      "ShadowColor=1,2,3\n\n[Effect-blurplus]\nUseDeclaredCornerRadius=false\n"
                      "TintColor=4,5,6\n")
    (cfg / "klass-theme-defaults").write_text(
        "[Round-Corners]\nSize=18\nOutlineColor=9,9,9\n\n"
        "[Effect-blurplus]\nUseDeclaredCornerRadius=false\nTintColor=8,8,8\n")
    (cfg / "klass-theme-overrides.json").write_text(json.dumps({
        "EVENING": {"advanced": True,
                    "Round-Corners": {"Size": 22, "OutlineColor": "10,11,12"},
                    "Effect-blurplus": {"TintColor": "13,14,15"}},
        "NIGHT": {"advanced": False, "Round-Corners": {"Size": 30}},
    }))
    kwinrc.chmod(0o640)
    with temp_env(root, HOME=str(root), XDG_CONFIG_HOME=str(cfg)):
        merged_evening, current = eff.desired_groups("EVENING")
        check("theme-effective preserves current snapshot and unrelated groups",
              current["Round-Corners"]["Size"] == "18"
              and eff.parse_kconfig(kwinrc, ("General",))["General"]["Keep"] == "1")
        check("theme-effective applies advanced non-colour overrides",
              merged_evening["Round-Corners"]["Size"] == "22",
              merged_evening)
        # Mode colour keys are owned by the theme script, even if an override or default sets them.
        check("theme-effective strips default and override colour keys from the merge",
              "ShadowColor" not in merged_evening["Round-Corners"]
              and "OutlineColor" not in merged_evening["Round-Corners"]
              and "TintColor" not in merged_evening["Effect-blurplus"]
              and "OutlineColor" not in eff.desired_groups("NIGHT")[0]["Round-Corners"])
        check("theme-effective syncs blur corner radius to corner Size",
              merged_evening["Effect-blurplus"]["TopCornerRadius"] == "22"
              and merged_evening["Effect-blurplus"]["BottomCornerRadius"] == "22")
        merged_night, _ = eff.desired_groups("NIGHT")
        check("theme-effective ignores overrides unless advanced is true",
              merged_night["Round-Corners"]["Size"] == "18"
              and merged_night["Effect-blurplus"]["TopCornerRadius"] == "18")
        # Apply and verify the file/atomic/idempotent/radius invariants.
        eff.apply_effective("EVENING", notify=False)
        text = kwinrc.read_text()
        check("theme-effective writes kwinrc while preserving comments/unrelated keys/mode",
              "# user comment" in text and "[General]\nKeep=1" in text
              and (kwinrc.stat().st_mode & 0o777) == 0o640, oct(kwinrc.stat().st_mode & 0o777))
        parsed = eff.parse_kconfig(kwinrc, eff.GROUPS)
        check("theme-effective written values satisfy radius invariant",
              parsed["Round-Corners"]["Size"] == "22"
              and parsed["Effect-blurplus"]["TopCornerRadius"] == "22"
              and parsed["Effect-blurplus"]["BottomCornerRadius"] == "22"
              and parsed["Round-Corners"]["ShadowColor"] == "1,2,3"
              and parsed["Effect-blurplus"]["TintColor"] == "4,5,6", parsed)
        check("theme-effective second apply has no operations",
              eff.effective_operations("EVENING") == [])

        # UseDeclaredCornerRadius disables the radius copy.
        (cfg / "klass-theme-defaults").write_text(
            "[Round-Corners]\nSize=18\n\n[Effect-blurplus]\nUseDeclaredCornerRadius=true\n")
        kwinrc.write_text("[Round-Corners]\nSize=18\n\n"
                          "[Effect-blurplus]\nUseDeclaredCornerRadius=true\n")
        merged_declared, _ = eff.desired_groups("MORNING")
        check("theme-effective skips radius copy when UseDeclaredCornerRadius is true",
              "TopCornerRadius" not in merged_declared["Effect-blurplus"]
              and "BottomCornerRadius" not in merged_declared["Effect-blurplus"],
              merged_declared["Effect-blurplus"])


def main():
    try:
        test_kitty_design()
        test_yapfast_design()
        test_steam_design()
        test_colorscheme_design()
        test_desktoptheme_design()
        test_integration_order()
        test_kde_repair_design()
        test_gui_nonblocking()
        test_effective_design()
    finally:
        shutil.rmtree(BASE, ignore_errors=True)
    if FAILS:
        print(f"\n{len(FAILS)} failure(s): {', '.join(FAILS)}")
        return 1
    print("\nALL THEME-DESIGN TESTS PASSED")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
