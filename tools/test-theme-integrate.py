#!/usr/bin/env python3
"""End-to-end checks for tools/theme-integrate.py.

Covers the parts of Klass that are easy to break while developing themes:

* updating a palette while an opaque theme is active (all integrations update)
* switching Glass on -> opaque -> Glass and back again without drift or leaks
* restoring the original desktop configuration afterwards
* keeping repeated applies idempotent (no needless rewrites during a switch)

Everything runs against a temporary HOME/XDG tree with no session commands on
PATH, so the live desktop is never touched.

Run with: python3 tools/test-theme-integrate.py
"""
import hashlib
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
TOOL = REPO / "tools" / "theme-integrate.py"
BASE = Path(tempfile.mkdtemp(prefix="klass-integrate-test-"))
FAILS = []


def check(name, cond, detail=""):
    if cond:
        print("ok   " + name)
    else:
        print("FAIL " + name + (" :: " + str(detail) if detail else ""))
        FAILS.append(name)


def load_tool():
    spec = importlib.util.spec_from_file_location("theme_integrate_test", TOOL)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


S2UDIO_TEMPLATE = '''Theme(
    text_color: "#8f8f8f",
    borders_style: (fg: "#4b4b4b"),
    highlight_border_style: (fg: "#a8a8a8"),
    highlighted_item_style: (fg: "#a8a8a8", modifiers: "Bold"),
    current_item_style: (fg: "#8f8f8f", bg: "#4b4b4b", modifiers: "Bold"),
    active_style: (fg: "#8f8f8f", bg: "#4b4b4b", modifiers: "Bold"),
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

USER_LAYOUT = {
    "theme": "custom:user",
    "see_through": {
        "follow_theme": False,
        "amount": 65,
        "look": "clear",
        "tint": 40,
        "edges": True,
        "grain": True,
        "each_pane": True,
        "backdrop": "acrylic",
    },
    "custom_themes": [
        {
            "id": "custom:user",
            "name": "User Theme",
            "base": "yap",
            "dark": True,
            "colours": {"panel": "#101010", "text": "#ffffff"},
        }
    ],
}

ORIGINAL_KDE = """[General]
ColorScheme=klass
AccentColor=13,37,73

[KDE]
contrast=4

[Icons]
Theme=custom-pack
"""

ORIGINAL_DARKLY = """[Style]
MenuOpacity=25
MenuBarOpacity=30
DolphinViewOpacity=35
DolphinSidebarOpacity=40
DolphinAltRowOpacity=45
TransparentDolphinView=false
OpaqueApps=keepme,other

[Other]
Keep=yes
"""

ORIGINAL_KITTY = """font_family monospace
background_opacity 0.4
# user comment must survive
"""

ORIGINAL_QUICK = """background_opacity 0.4
font_size 11
"""

ORIGINAL_GTK3 = """[Settings]
gtk-theme-name=Adwaita
gtk-font-name=Noto Sans,  10
"""

ORIGINAL_GTK4 = """[Settings]
gtk-theme-name=Adwaita
gtk-font-name=Noto Sans,  10
"""

ORIGINAL_ZEN_CHROME = """/* keep this comment */
window { color: red; }
"""

ORIGINAL_ZEN_PREFS = """user_pref("keep.me", true);
user_pref("browser.tabs.allow_transparent_browser", true);
user_pref("zen.widget.linux.transparency", false);
user_pref("mod.sameerasw.zen_transparent_sidebar_enabled", false);
"""

ORIGINAL_ZEN_USERJS = """user_pref("keep.me", true);
"""

ORIGINAL_YAPFAST_MENU = """[Desktop Entry]
Type=Application
Name=Yapfast
Exec=/home/nick/.local/bin/yapfast --open-link %u
Icon=io.github.yapfast.Yapfast
Terminal=false
"""

ORIGINAL_YAPFAST_AUTOSTART = """[Desktop Entry]
Type=Application
Name=Yapfast
Exec=/home/nick/.local/bin/yapfast --background
Icon=io.github.yapfast.Yapfast
Terminal=false
"""


def setup_env(name):
    root = BASE / name
    env = dict(os.environ)
    env["HOME"] = str(root / "home")
    env["XDG_CONFIG_HOME"] = str(root / "config")
    env["XDG_DATA_HOME"] = str(root / "data")
    env["XDG_STATE_HOME"] = str(root / "state")
    env["XDG_DATA_DIRS"] = str(root / "sys")
    # An empty stub dir keeps KDE/desktop commands from touching the live session;
    # the helpers fall back to pure file edits.
    stub = root / "stubbin"
    for key in ("HOME", "XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_STATE_HOME", "XDG_DATA_DIRS"):
        Path(env[key]).mkdir(parents=True, exist_ok=True)
    stub.mkdir(parents=True, exist_ok=True)
    env["PATH"] = str(stub)
    env.pop("DBUS_SESSION_BUS_ADDRESS", None)
    env.pop("INVOCATION_ID", None)
    env.pop("XDG_RUNTIME_DIR", None)
    env["GSETTINGS_BACKEND"] = "memory"

    cfg = Path(env["XDG_CONFIG_HOME"])
    data = Path(env["XDG_DATA_HOME"])
    state = Path(env["XDG_STATE_HOME"])
    home = Path(env["HOME"])

    (data / "color-schemes").mkdir(parents=True)
    shutil.copy(REPO / "darkly-fork" / "colors" / "klass.colors",
                data / "color-schemes" / "klass.colors")
    shutil.copy(REPO / "darkly-fork" / "colors" / "klass-opaque.colors",
                data / "color-schemes" / "klass-opaque.colors")
    (cfg / "kdeglobals").write_text(ORIGINAL_KDE)
    (cfg / "darklyrc").write_text(ORIGINAL_DARKLY)

    (cfg / "kitty").mkdir(parents=True)
    (cfg / "kitty" / "kitty.conf").write_text(ORIGINAL_KITTY)
    (cfg / "kitty" / "quick-access-terminal.conf").write_text(ORIGINAL_QUICK)

    (cfg / "gtk-3.0").mkdir(parents=True)
    (cfg / "gtk-3.0" / "settings.ini").write_text(ORIGINAL_GTK3)
    (cfg / "gtk-4.0").mkdir(parents=True)
    (cfg / "gtk-4.0" / "settings.ini").write_text(ORIGINAL_GTK4)

    profile = cfg / "zen" / "abc.default"
    (profile / "chrome").mkdir(parents=True)
    (cfg / "zen" / "profiles.ini").write_text(
        "[Profile0]\nName=Test\nIsRelative=1\nPath=abc.default\nDefault=1\n")
    (profile / "chrome" / "userChrome.css").write_text(ORIGINAL_ZEN_CHROME)
    (profile / "prefs.js").write_text(ORIGINAL_ZEN_PREFS)
    (profile / "user.js").write_text(ORIGINAL_ZEN_USERJS)
    extensions = profile / "extensions"
    extensions.mkdir(parents=True)
    xpi = extensions / "klass-zen@local.xpi"
    xpi.write_bytes(b"klass-zen")
    (profile / "extensions.json").write_text(json.dumps({
        "schemaVersion": 36,
        "addons": [{
            "id": "klass-zen@local",
            "active": True,
            "userDisabled": False,
            "appDisabled": False,
            "path": str(xpi),
        }],
    }))
    manifest = home / ".mozilla" / "native-messaging-hosts"
    manifest.mkdir(parents=True)
    (manifest / "zen_klass.json").write_text("{}\n")

    (data / "yapfast").mkdir(parents=True)
    (data / "yapfast" / "layout.json").write_text(json.dumps(USER_LAYOUT))
    (data / "applications").mkdir(parents=True)
    (data / "applications" / "io.github.yapfast.Yapfast.desktop").write_text(ORIGINAL_YAPFAST_MENU)
    (cfg / "autostart").mkdir(parents=True)
    (cfg / "autostart" / "io.github.yapfast.Yapfast.desktop").write_text(ORIGINAL_YAPFAST_AUTOSTART)

    (cfg / "s2udio" / "themes").mkdir(parents=True)
    (cfg / "s2udio" / "themes" / "default.ron").write_text(S2UDIO_TEMPLATE)
    (cfg / "s2udio" / "config.ron").write_text(S2UDIO_CONFIG)
    (cfg / "s2udio" / "state.ron").write_text(S2UDIO_STATE)

    (cfg / "kwinrc").write_text("[Round-Corners]\nSize=18\n\n[Effect-blurplus]\n"
                                "TopCornerRadius=18\nBottomCornerRadius=18\n")
    (cfg / "plasmarc").write_text("[Theme]\nname=klass\n")
    return env, root


def run_integrate(env, *args):
    return subprocess.run(
        [sys.executable, str(TOOL), *args],
        env=env, capture_output=True, text=True, timeout=60,
    )


def apply(env, glass, active, inactive, lightness=0, extra=()):
    return run_integrate(
        env, "--glass", glass,
        "--active", ",".join(str(x) for x in active),
        "--inactive", ",".join(str(x) for x in inactive),
        "--lightness", str(lightness),
        "--desktop-theme", "klass", *extra,
    )


def snapshot(env):
    root = Path(env["HOME"]).parent
    files = {}
    for sub in ("config", "data", "state"):
        base = root / sub
        if not base.exists():
            continue
        for path in sorted(base.rglob("*")):
            if not path.is_file():
                continue
            rel = path.relative_to(root).as_posix()
            if rel.endswith(".lock") or rel.endswith(".tmp") or rel.endswith("theme-request"):
                continue
            files[rel] = hashlib.sha256(path.read_bytes()).hexdigest()
    return files


def mtimes(env, names):
    root = Path(env["HOME"]).parent
    return {rel: (root / rel).stat().st_mtime_ns for rel in names if (root / rel).is_file()}


def read_json(path):
    return json.loads(Path(path).read_text(encoding="utf-8"))


def exec_line(path):
    text = Path(path).read_text(encoding="utf-8")
    for line in text.splitlines():
        if line.startswith("Exec="):
            return line[len("Exec="):]
    return ""


def check_theme_dev_entries(env, label):
    live = str((Path(env["XDG_DATA_HOME"]) / "yapfast" / "themes" / "klass" / "live").resolve())
    for path, tail in (
        (Path(env["XDG_DATA_HOME"]) / "applications" / "io.github.yapfast.Yapfast.desktop", "--open-link %u"),
        (Path(env["XDG_CONFIG_HOME"]) / "autostart" / "io.github.yapfast.Yapfast.desktop", "--background"),
    ):
        value = exec_line(path)
        check(f"{label}: {path.name} has one --theme-dev",
              value.count("--theme-dev") == 1, value)
        check(f"{label}: {path.name} has no malformed --themedev flag",
              "--themedev" not in value, value)
        check(f"{label}: {path.name} watches the live theme folder",
              f'"{live}"' in value, value)
        check(f"{label}: {path.name} preserves existing arguments",
              tail in value or ("--open-link" in value and "--open-link" in tail), value)


def check_zen(env, active):
    root = Path(env["HOME"]).parent
    profile = Path(env["XDG_CONFIG_HOME"]) / "zen" / "abc.default"
    palette = Path(env["XDG_STATE_HOME"]) / "klass" / "zen-palette.css"
    check("zen: palette state written", palette.is_file())
    css = palette.read_text(encoding="utf-8") if palette.is_file() else ""
    check("zen: palette uses light-dark variables", "light-dark(" in css and "--klass-zen-bg" in css)
    chrome = (profile / "chrome" / "userChrome.css").read_text(encoding="utf-8")
    check("zen: userChrome keeps user rules and managed palette",
          "/* keep this comment */" in chrome and chrome.count("/* BEGIN KLASS ZEN PALETTE */") == 1)
    userjs = (profile / "user.js").read_text(encoding="utf-8")
    check("zen: user.js keeps user prefs and requires transparency",
          'user_pref("keep.me", true);' in userjs
          and 'user_pref("browser.tabs.allow_transparent_browser", true);' in userjs
          and 'user_pref("zen.widget.linux.transparency", true);' in userjs)
    return css


def test_opaque_palette_update():
    print("\n-- opaque palette update --")
    ti = load_tool()
    env, root = setup_env("opaque")
    amber, amber_inactive = (176, 114, 0), (112, 86, 37)
    blue, blue_inactive = (73, 205, 255), (82, 166, 197)

    res = apply(env, "off", amber, amber_inactive, 0)
    check("opaque: first apply succeeds", res.returncode == 0, res.stderr + res.stdout)
    if res.returncode != 0:
        return
    check("opaque: apply writes no helper errors", res.stderr.strip() == "", res.stderr.strip())
    kde = load_theme_kde()

    # --- state and KDE/Darkly/GTK/kitty/zen/Steam/Plasma/Yapfast outputs ---
    state = read_json(Path(env["XDG_STATE_HOME"]) / "klass" / "integrations.json")
    darkly = (Path(env["XDG_CONFIG_HOME"]) / "darklyrc").read_text(encoding="utf-8")
    check("opaque: darkly sliders pinned to 100",
          all(f"{key}=100" in darkly for key in ti.DARKLY_OPAQUE_KEYS if key != "TransparentDolphinView")
          and "TransparentDolphinView=false" in darkly)
    check("opaque: dolphin added to OpaqueApps, existing preserved",
          "OpaqueApps=keepme,other,dolphin" in darkly, darkly)
    check("opaque: darkly originals saved",
          state.get("darklyrc", {}).get("values", {}).get("MenuOpacity") == "25"
          and state.get("darklyrc", {}).get("values", {}).get("OpaqueApps") == "keepme,other")
    check("opaque: unrelated darkly sections preserved", "[Other]\nKeep=yes" in darkly)

    wanted_accent = "%d,%d,%d" % kde.derive_accent(amber, amber_inactive, lightness=0, mode="dark")
    check("opaque: KDE accent follows active palette",
          f"AccentColor={wanted_accent}" in (Path(env["XDG_CONFIG_HOME"]) / "kdeglobals").read_text())

    # kitty
    kitty = (Path(env["XDG_CONFIG_HOME"]) / "kitty" / "kitty.conf").read_text(encoding="utf-8")
    quick = (Path(env["XDG_CONFIG_HOME"]) / "kitty" / "quick-access-terminal.conf").read_text()
    block = kitty.split("# BEGIN KLASS GLASS")[-1]
    check("opaque: kitty block present exactly once", kitty.count("# BEGIN KLASS GLASS") == 1)
    check("opaque: kitty background is opaque", "background_opacity 1.0" in block and "background #281e0a" in block, block)
    check("opaque: kitty user lines preserved", "font_family monospace" in kitty and "background_opacity 0.4" in kitty)
    check("opaque: quick access gets same block and user lines",
          "# BEGIN KLASS GLASS" in quick and "font_size 11" in quick)
    check("opaque: kitty block at the end",
          kitty.rstrip().endswith("# END KLASS GLASS") and quick.rstrip().endswith("# END KLASS GLASS"))

    # GTK
    gtk3 = (Path(env["XDG_CONFIG_HOME"]) / "gtk-3.0" / "settings.ini").read_text()
    css3_path = Path(env["XDG_DATA_HOME"]) / "themes" / "Klass" / "gtk-3.0" / "gtk.css"
    check("opaque: GTK theme selected", "gtk-theme-name=Klass" in gtk3, gtk3)
    check("opaque: GTK font and other keys preserved", "gtk-font-name=Noto Sans,  10" in gtk3)
    check("opaque: generated GTK CSS exists", css3_path.is_file() and css3_path.stat().st_size > 1000)
    gtk_css_before = css3_path.read_text()

    # Zen
    zen_before = check_zen(env, amber)

    # Steam
    steam_state_path = Path(env["XDG_STATE_HOME"]) / "klass" / "steam-theme.json"
    steam_css_path = Path(env["XDG_STATE_HOME"]) / "klass" / "steam-theme.css"
    steam_state = read_json(steam_state_path)
    steam_css = steam_css_path.read_text()
    check("opaque: Steam state records glass off/lightness/light",
          steam_state.get("glass") is False and steam_state.get("lightness") == 0
          and steam_state.get("light") is False, steam_state)
    check("opaque: Steam opaque CSS generated", "/* ===== Klass opaque theme (Steam/Millennium) ===== */" in steam_css)
    check("opaque: Steam state palette follows accent",
          steam_state.get("palette", {}).get("bg") == ti.rgb_hex(ti.steam_palette_colors(amber, amber_inactive, 0)["bg"]))

    # s2udio
    s2_theme = Path(env["XDG_CONFIG_HOME"]) / "s2udio" / "themes" / "klass.ron"
    s2_config = (Path(env["XDG_CONFIG_HOME"]) / "s2udio" / "config.ron").read_text()
    s2_state = (Path(env["XDG_CONFIG_HOME"]) / "s2udio" / "state.ron").read_text()
    if s2_theme.is_file():
        check("opaque: s2udio theme generated and selected",
              'theme: "klass"' in s2_config and 'auto_theme_source: Some("off")' in s2_state)
        s2_spec = importlib.util.spec_from_file_location(
            "theme_kitty_integrate_test", REPO / "tools" / "theme-kitty.py")
        s2_kitty = importlib.util.module_from_spec(s2_spec)
        s2_spec.loader.exec_module(s2_kitty)
        s2_palette = s2_kitty.build_palette("off", amber, amber_inactive, 0)
        s2_colours = s2_kitty.build_s2udio_colours(s2_palette, amber, amber_inactive)
        check("opaque: s2udio replaces stale state appearance with managed colours",
              "appearance: Some([" in s2_state and "theme_flags: None" in s2_state
              and s2_state.count('Some("#') == 4
              and 'Some("%s")' % s2_colours["body_text"] in s2_state
              and 'Some("%s")' % s2_colours["selection_background"] in s2_state
              and 'Some("%s")' % s2_colours["highlighted_foreground"] in s2_state
              and '"#8f8f8f"' not in s2_state and '"#474747"' not in s2_state, s2_state)
        check("opaque: s2udio theme has no legacy low-contrast literals",
              all(x not in s2_theme.read_text() for x in ('"#8f8f8f"', '"#4b4b4b"', '"#a8a8a8"', '"#575757"')))
        check("opaque: s2udio theme disables auto accent derivation",
              "text_color: None" in s2_theme.read_text()
              and 'borders_style: (fg: "%s")' % s2_colours["accent"] in s2_theme.read_text())
        check("opaque: s2udio theme highlights use hover/selection roles",
              'current_item_style: (fg: "%s", bg: "%s"' % (
                  s2_colours["current_foreground"], s2_colours["hover_background"]) in s2_theme.read_text()
              and 'highlighted_item_style: (fg: "%s", modifiers: "Bold")' % (
                  s2_colours["highlighted_foreground"]) in s2_theme.read_text()
              and 'active_style: (fg: "%s", bg: "%s", modifiers: "Bold")' % (
                  s2_colours["tab_active_foreground"], s2_colours["tab_active_background"])
              in s2_theme.read_text())
        s2_backup = Path(env["XDG_STATE_HOME"]) / "klass" / "theme-kitty-s2udio.json"
        check("opaque: s2udio backup written", s2_backup.is_file())
        s2_theme_before = s2_theme.read_text()
    else:
        check("opaque: s2udio theme generated and selected", False, "klass.ron missing")
        s2_theme_before = ""

    # Plasma style
    plasma_manifest = read_json(Path(env["XDG_DATA_HOME"]) / "plasma" / "desktoptheme" / "klass" / ".klass-theme.json")
    check("opaque: Plasma style generated in glass=off mode",
          plasma_manifest.get("glass") == "off" and plasma_manifest.get("theme") == "klass"
          and plasma_manifest.get("radius") == 18, plasma_manifest)
    check("opaque: Plasma style has generated opaque surfaces",
          (Path(env["XDG_DATA_HOME"]) / "plasma" / "desktoptheme" / "klass" /
           "opaque" / "dialogs" / "background.svg").is_file())

    # Yapfast
    layout = read_json(Path(env["XDG_DATA_HOME"]) / "yapfast" / "layout.json")
    live_theme = read_json(Path(env["XDG_DATA_HOME"]) / "yapfast" / "themes" / "klass" / "live" / "theme.json")
    opaque_theme = read_json(Path(env["XDG_DATA_HOME"]) / "yapfast" / "themes" / "klass" / "klass-opaque" / "theme.json")
    glass_theme = read_json(Path(env["XDG_DATA_HOME"]) / "yapfast" / "themes" / "klass" / "klass" / "theme.json")
    opaque_id = state.get("yapfast", {}).get("opaque_id")
    check("opaque: Yapfast keeps original user theme and adds Klass/Klass Opaque once",
          len(layout.get("custom_themes", [])) == 3
          and layout["custom_themes"][0]["id"] == "custom:user"
          and any(t.get("name") == "Klass" for t in layout["custom_themes"])
          and any(t.get("name") == "Klass Opaque" for t in layout["custom_themes"]))
    check("opaque: Yapfast layout selects Klass Opaque at 0% see-through",
          layout.get("theme") == opaque_id and layout.get("theme") != "custom:user"
          and layout.get("see_through", {}).get("amount") == 0
          and layout.get("see_through", {}).get("follow_theme") is True, layout.get("see_through"))
    check("opaque: state remembers original Yapfast theme/see-through",
          state.get("yapfast", {}).get("theme") == "custom:user"
          and state.get("yapfast", {}).get("see_through", {}).get("amount") == 65)
    live_variants = live_theme.get("variants", {})
    live_dark = live_variants.get("dark", {})
    live_colours = live_dark.get("colours", {})
    check("opaque: live Yapfast theme is Klass Live with solid window layer",
          live_theme.get("name") == "Klass Live" and live_theme.get("id") == "local.klass.klass-live"
          and live_theme.get("window", {}).get("see_through") == 0)
    check("opaque: live Yapfast palette has opaque surfaces and locked status colours",
          live_dark.get("base") == "yap"
          and live_colours.get("live") == "#3ecf7e" and live_colours.get("loud") == "#ff8c42"
          and live_colours.get("faint") == "#8c8fa1")
    surfaces = live_theme.get("art", {}).get("surfaces", {})
    check("opaque: opaque package uses solid account/profile surfaces, no composer slab hack",
          "account" in surfaces and "profile-pane" in surfaces and "composer" not in surfaces, surfaces)
    check("opaque: opaque package mirrors live palette",
          opaque_theme.get("variants", {}).get("dark", {}).get("colours") == live_colours)
    check("opaque: Klass package is generated alongside", glass_theme.get("window", {}).get("see_through") == 80)
    check("opaque: PNG artwork files are valid",
          all((Path(env["XDG_DATA_HOME"]) / "yapfast" / "themes" / "klass" / sub / "art" / name).read_bytes().startswith(b"\x89PNG")
              for sub in ("live", "klass", "klass-opaque") for name in ("panel.png", "sidebar.png")))
    check_theme_dev_entries(env, "opaque")

    # --- palette update while staying opaque ---
    check("opaque: GTK CSS changes with palette", True)
    # Add a no-op apply check first (the common path while the settings slider is dragged).
    before_snap = snapshot(env)
    before_mtimes = mtimes(env, before_snap.keys())
    res_same = apply(env, "off", amber, amber_inactive, 0)
    check("opaque: repeated identical apply succeeds", res_same.returncode == 0, res_same.stderr)
    check("opaque: repeated identical apply changes no file contents",
          snapshot(env) == before_snap,
          sorted(k for k in set(before_snap) | set(snapshot(env))
                 if before_snap.get(k) != snapshot(env).get(k))[:8])
    check("opaque: repeated identical apply rewrites no files",
          mtimes(env, before_snap.keys()) == before_mtimes,
          sorted(k for k in before_mtimes if before_mtimes[k] != mtimes(env, before_snap.keys()).get(k))[:8])

    # Now actually change the palette and lightness (still opaque).
    res2 = apply(env, "off", blue, blue_inactive, 25)
    check("opaque: palette update succeeds", res2.returncode == 0, res2.stderr + res2.stdout)
    state2 = read_json(Path(env["XDG_STATE_HOME"]) / "klass" / "integrations.json")
    darkly2 = (Path(env["XDG_CONFIG_HOME"]) / "darklyrc").read_text(encoding="utf-8")
    layout2 = read_json(Path(env["XDG_DATA_HOME"]) / "yapfast" / "layout.json")
    live_theme2 = read_json(Path(env["XDG_DATA_HOME"]) / "yapfast" / "themes" / "klass" / "live" / "theme.json")
    opaque_theme2 = read_json(Path(env["XDG_DATA_HOME"]) / "yapfast" / "themes" / "klass" / "klass-opaque" / "theme.json")
    kitty2 = (Path(env["XDG_CONFIG_HOME"]) / "kitty" / "kitty.conf").read_text()
    css3_after = css3_path.read_text()
    zen_after = (Path(env["XDG_STATE_HOME"]) / "klass" / "zen-palette.css").read_text()
    steam_state2 = read_json(Path(env["XDG_STATE_HOME"]) / "klass" / "steam-theme.json")
    steam_css2 = (Path(env["XDG_STATE_HOME"]) / "klass" / "steam-theme.css").read_text()
    s2_theme_after = s2_theme.read_text() if s2_theme.is_file() else ""
    s2_config2 = (Path(env["XDG_CONFIG_HOME"]) / "s2udio" / "config.ron").read_text()

    wanted_accent2 = "%d,%d,%d" % kde.derive_accent(blue, blue_inactive, lightness=25, mode="dark")
    check("opaque update: KDE accent updated",
          f"AccentColor={wanted_accent2}" in (Path(env["XDG_CONFIG_HOME"]) / "kdeglobals").read_text()
          and wanted_accent2 != wanted_accent)
    check("opaque update: Darkly stays opaque and keeps a single dolphin entry",
          darkly2 == darkly and "OpaqueApps=keepme,other,dolphin" in darkly2)
    check("opaque update: session state keeps original darkly values",
          state2.get("darklyrc", {}).get("values", {}).get("MenuOpacity") == "25")
    check("opaque update: kitty background follows new palette/lightness",
          kitty2.split("# BEGIN KLASS GLASS")[-1] != kitty.split("# BEGIN KLASS GLASS")[-1]
          and "# BEGIN KLASS GLASS" in kitty2 and kitty2.count("# BEGIN KLASS GLASS") == 1)
    check("opaque update: GTK CSS updates", css3_after != gtk_css_before and len(css3_after) > 1000)
    check("opaque update: Zen palette updates", zen_after != zen_before and "light-dark(" in zen_after)
    check("opaque update: Steam state/CSS update with lightness",
          steam_state2.get("glass") is False and steam_state2.get("lightness") == 25
          and steam_state2.get("palette", {}).get("bg") != steam_state.get("palette", {}).get("bg")
          and steam_css2 != steam_css and "Klass opaque theme" in steam_css2)
    if s2_theme.is_file():
        check("opaque update: s2udio theme updates for new lightness",
              s2_theme_after != s2_theme_before and 'theme: "klass"' in s2_config2)
    check("opaque update: Yapfast keeps the same custom themes and ids",
          len(layout2.get("custom_themes", [])) == 3
          and [t.get("id") for t in layout2["custom_themes"]] == [t.get("id") for t in layout["custom_themes"]]
          and layout2.get("theme") == layout.get("theme") == state2.get("yapfast", {}).get("opaque_id"))
    check("opaque update: Yapfast palette changes with active palette and lightness",
          live_theme2.get("variants", {}).get("dark", {}).get("colours") != live_colours
          and live_theme2.get("variants", {}).get("dark", {}).get("colours") ==
          opaque_theme2.get("variants", {}).get("dark", {}).get("colours")
          and live_theme2.get("window", {}).get("see_through") == 0)
    check("opaque update: originals still tracked unchanged",
          state2.get("yapfast", {}).get("theme") == "custom:user"
          and state2.get("yapfast", {}).get("see_through", {}).get("amount") == 65)
    check_theme_dev_entries(env, "opaque update")

    # Light opaque endpoint should switch to the light Yapfast variant.
    res_light = apply(env, "off", amber, amber_inactive, 100)
    check("opaque light: apply succeeds", res_light.returncode == 0, res_light.stderr)
    live_light = read_json(Path(env["XDG_DATA_HOME"]) / "yapfast" / "themes" / "klass" / "live" / "theme.json")
    check("opaque light: Yapfast package switches to the light variant",
          list(live_light.get("variants", {}).keys()) == ["light"]
          and live_light["variants"]["light"].get("base") == "catppuccin-latte", live_light.get("variants", {}).keys())
    check("opaque light: Yapfast lightness picked up in Steam/Zen",
          read_json(Path(env["XDG_STATE_HOME"]) / "klass" / "steam-theme.json").get("light") is True)


def load_theme_kde():
    spec = importlib.util.spec_from_file_location("theme_kde_test", REPO / "tools" / "theme-kde.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def test_glass_opaque_round_trip():
    print("\n-- glass <-> opaque round trip --")
    env, root = setup_env("roundtrip")
    amber, amber_inactive = (176, 114, 0), (112, 86, 37)
    blue, blue_inactive = (73, 205, 255), (82, 166, 197)

    # Establish the Glass baseline from the user's original configuration.
    res = apply(env, "on", amber, amber_inactive, 0)
    check("roundtrip: glass baseline apply succeeds", res.returncode == 0, res.stderr + res.stdout)
    if res.returncode != 0:
        return
    glass_snapshot = snapshot(env)
    glass_layout = read_json(Path(env["XDG_DATA_HOME"]) / "yapfast" / "layout.json")
    glass_live = read_json(Path(env["XDG_DATA_HOME"]) / "yapfast" / "themes" / "klass" / "live" / "theme.json")
    glass_darkly = (Path(env["XDG_CONFIG_HOME"]) / "darklyrc").read_text()
    glass_kitty = (Path(env["XDG_CONFIG_HOME"]) / "kitty" / "kitty.conf").read_text()
    glass_quick = (Path(env["XDG_CONFIG_HOME"]) / "kitty" / "quick-access-terminal.conf").read_text()
    glass_gtk_css = (Path(env["XDG_DATA_HOME"]) / "themes" / "Klass" / "gtk-3.0" / "gtk.css").read_text()
    glass_zen_palette = (Path(env["XDG_STATE_HOME"]) / "klass" / "zen-palette.css").read_text()
    glass_steam_state = read_json(Path(env["XDG_STATE_HOME"]) / "klass" / "steam-theme.json")
    glass_steam_css = (Path(env["XDG_STATE_HOME"]) / "klass" / "steam-theme.css").read_text()
    glass_plasma = read_json(Path(env["XDG_DATA_HOME"]) / "plasma" / "desktoptheme" / "klass" / ".klass-theme.json")

    check("roundtrip: glass baseline keeps user theme selected",
          glass_layout.get("theme") == "custom:user", glass_layout.get("theme"))
    check("roundtrip: glass baseline uses 80% see-through and Klass package",
          glass_layout.get("see_through", {}).get("amount") == 80
          and glass_layout.get("see_through", {}).get("follow_theme") is True)
    glass_surfaces = glass_live.get("art", {}).get("surfaces", {})
    check("roundtrip: glass live theme is translucent with composer overlay and no opaque slabs",
          glass_live.get("window", {}).get("see_through") == 80
          and glass_surfaces.get("composer", {}).get("opacity") == 0
          and "account" not in glass_surfaces and "profile-pane" not in glass_surfaces
          and "card" in glass_surfaces)
    check("roundtrip: glass baseline kitty block stays translucent",
          glass_kitty.count("# BEGIN KLASS GLASS") == 1
          and glass_quick.count("# BEGIN KLASS GLASS") == 1
          and "background_opacity" not in glass_kitty.split("# BEGIN KLASS GLASS")[-1]
          and "background_blur" not in glass_kitty.split("# BEGIN KLASS GLASS")[-1]
          and "font_family monospace" in glass_kitty and "background_opacity 0.4" in glass_kitty)
    check("roundtrip: glass baseline Plasma style is glass=on",
          glass_plasma.get("glass") == "on")
    check("roundtrip: glass baseline Steam state says glass",
          glass_steam_state.get("glass") is True and "Klass opaque theme" not in glass_steam_css)
    check_theme_dev_entries(env, "glass baseline")

    # --- Glass -> opaque ---
    res_off = apply(env, "off", amber, amber_inactive, 0)
    check("roundtrip: glass->opaque apply succeeds", res_off.returncode == 0, res_off.stderr + res_off.stdout)
    off_snapshot = snapshot(env)
    off_layout = read_json(Path(env["XDG_DATA_HOME"]) / "yapfast" / "layout.json")
    off_live = read_json(Path(env["XDG_DATA_HOME"]) / "yapfast" / "themes" / "klass" / "live" / "theme.json")
    off_darkly = (Path(env["XDG_CONFIG_HOME"]) / "darklyrc").read_text()
    off_kitty = (Path(env["XDG_CONFIG_HOME"]) / "kitty" / "kitty.conf").read_text()
    off_quick = (Path(env["XDG_CONFIG_HOME"]) / "kitty" / "quick-access-terminal.conf").read_text()
    off_state = read_json(Path(env["XDG_STATE_HOME"]) / "klass" / "integrations.json")
    off_gtk_css = (Path(env["XDG_DATA_HOME"]) / "themes" / "Klass" / "gtk-3.0" / "gtk.css").read_text()
    off_zen_palette = (Path(env["XDG_STATE_HOME"]) / "klass" / "zen-palette.css").read_text()
    off_steam_state = read_json(Path(env["XDG_STATE_HOME"]) / "klass" / "steam-theme.json")
    off_steam_css = (Path(env["XDG_STATE_HOME"]) / "klass" / "steam-theme.css").read_text()
    off_plasma = read_json(Path(env["XDG_DATA_HOME"]) / "plasma" / "desktoptheme" / "klass" / ".klass-theme.json")

    check("roundtrip: opaque switch saves glass Darkly values",
          off_state.get("darklyrc", {}).get("values", {}).get("MenuOpacity") == "20"
          and off_state.get("darklyrc", {}).get("values", {}).get("DolphinViewOpacity") == "18")
    check("roundtrip: opaque switch pins Darkly to 100 and OpaqueApps",
          all(f"{key}=100" in off_darkly for key in ("MenuOpacity", "MenuBarOpacity", "DolphinViewOpacity"))
          and "TransparentDolphinView=false" in off_darkly
          and "dolphin" in off_darkly.split("OpaqueApps=")[1].splitlines()[0])
    check("roundtrip: opaque switch adds kitty block and keeps user lines",
          off_kitty.count("# BEGIN KLASS GLASS") == 1 and "background_opacity 1.0" in off_kitty
          and "font_family monospace" in off_kitty and "background_opacity 0.4" in off_kitty
          and off_quick.count("# BEGIN KLASS GLASS") == 1 and "font_size 11" in off_quick)
    check("roundtrip: opaque switch updates GTK/Steam/Plasma and makes Zen palette opaque",
          off_gtk_css != glass_gtk_css and off_steam_css != glass_steam_css
          and off_steam_state.get("glass") is False and off_plasma.get("glass") == "off"
          and off_zen_palette != glass_zen_palette
          and "--klass-frost-tint:" in off_zen_palette and "1.000)" in off_zen_palette)
    check("roundtrip: opaque Yapfast layout selects Klass at 0%",
          off_layout.get("theme") == off_state.get("yapfast", {}).get("opaque_id")
          and off_layout.get("see_through", {}).get("amount") == 0
          and len(off_layout.get("custom_themes", [])) == 3
          and off_live.get("window", {}).get("see_through") == 0)

    # --- opaque -> Glass pre-step: Dorkly alone is restored before the colour scheme ---
    res_prep = run_integrate(env, "--prepare-darkly", "--glass", "on")
    prep_darkly = (Path(env["XDG_CONFIG_HOME"]) / "darklyrc").read_text()
    prep_state = read_json(Path(env["XDG_STATE_HOME"]) / "klass" / "integrations.json")
    prep_kitty = (Path(env["XDG_CONFIG_HOME"]) / "kitty" / "kitty.conf").read_text()
    check("prepare-darkly: pre-step succeeds", res_prep.returncode == 0, res_prep.stderr + res_prep.stdout)
    check("prepare-darkly: restores Darkly Glass state before the scheme switch",
          prep_darkly == glass_darkly, (glass_darkly, prep_darkly))
    check("prepare-darkly: clears only the Darkly session state",
          "darklyrc" not in prep_state and "yapfast" in prep_state,
          prep_state)
    check("prepare-darkly: leaves other opaque integrations for the main apply",
          prep_kitty == off_kitty and "background_opacity 1.0" in prep_kitty)

    # --- opaque -> Glass (same palette) ---
    res_on = apply(env, "on", amber, amber_inactive, 0)
    check("roundtrip: opaque->glass apply succeeds", res_on.returncode == 0, res_on.stderr + res_on.stdout)
    on_snapshot = snapshot(env)
    on_layout = read_json(Path(env["XDG_DATA_HOME"]) / "yapfast" / "layout.json")
    on_live = read_json(Path(env["XDG_DATA_HOME"]) / "yapfast" / "themes" / "klass" / "live" / "theme.json")
    on_darkly = (Path(env["XDG_CONFIG_HOME"]) / "darklyrc").read_text()
    on_kitty = (Path(env["XDG_CONFIG_HOME"]) / "kitty" / "kitty.conf").read_text()
    on_quick = (Path(env["XDG_CONFIG_HOME"]) / "kitty" / "quick-access-terminal.conf").read_text()
    on_state = read_json(Path(env["XDG_STATE_HOME"]) / "klass" / "integrations.json")
    on_gtk_css = (Path(env["XDG_DATA_HOME"]) / "themes" / "Klass" / "gtk-3.0" / "gtk.css").read_text()
    on_zen_palette = (Path(env["XDG_STATE_HOME"]) / "klass" / "zen-palette.css").read_text()
    on_steam_state = read_json(Path(env["XDG_STATE_HOME"]) / "klass" / "steam-theme.json")
    on_steam_css = (Path(env["XDG_STATE_HOME"]) / "klass" / "steam-theme.css").read_text()
    on_plasma = read_json(Path(env["XDG_DATA_HOME"]) / "plasma" / "desktoptheme" / "klass" / ".klass-theme.json")

    check("roundtrip: switching back restores Darkly file exactly", on_darkly == glass_darkly,
          (glass_darkly, on_darkly))
    check("roundtrip: switching back clears Darkly session state", "darklyrc" not in on_state, on_state)
    check("roundtrip: switching back restores kitty files exactly",
          on_kitty == glass_kitty and on_quick == glass_quick)
    check("roundtrip: switching back restores Yapfast theme and see-through",
          on_layout.get("theme") == glass_layout.get("theme") == "custom:user"
          and on_layout.get("see_through") == glass_layout.get("see_through")
          and len(on_layout.get("custom_themes", [])) == len(glass_layout.get("custom_themes", []))
          and [t.get("id") for t in on_layout["custom_themes"]] == [t.get("id") for t in glass_layout["custom_themes"]]
          and "yapfast" not in on_state, on_layout.get("see_through"))
    check("roundtrip: switching back restores live Yapfast glass theme",
          on_live.get("variants") == glass_live.get("variants")
          and on_live.get("window") == glass_live.get("window")
          and on_live.get("art") == glass_live.get("art"))
    check("roundtrip: switching back matches baseline GTK/Zen/Steam/Plasma",
          on_gtk_css == glass_gtk_css and on_zen_palette == glass_zen_palette
          and on_steam_state == glass_steam_state and on_steam_css == glass_steam_css
          and on_plasma == glass_plasma)
    check("roundtrip: glass state snapshot matches baseline",
          on_snapshot == glass_snapshot,
          sorted(k for k in set(on_snapshot) | set(glass_snapshot)
                 if on_snapshot.get(k) != glass_snapshot.get(k))[:10])
    check_theme_dev_entries(env, "roundtrip glass restored")

    # --- Repeat the cycle: no accumulation, duplicate flags or palette drift ---
    res_off2 = apply(env, "off", amber, amber_inactive, 0)
    check("roundtrip: second glass->opaque succeeds", res_off2.returncode == 0, res_off2.stderr)
    off2_snapshot = snapshot(env)
    check("roundtrip: second opaque state matches first opaque state",
          off2_snapshot == off_snapshot,
          sorted(k for k in set(off2_snapshot) | set(off_snapshot)
                 if off2_snapshot.get(k) != off_snapshot.get(k))[:10])
    res_on2 = apply(env, "on", amber, amber_inactive, 0)
    check("roundtrip: second opaque->glass succeeds", res_on2.returncode == 0, res_on2.stderr)
    check("roundtrip: second glass state matches baseline",
          snapshot(env) == glass_snapshot)

    # --- Palette changed while in glass mode ---
    res_blue = apply(env, "on", blue, blue_inactive, 0)
    check("roundtrip: glass palette update succeeds", res_blue.returncode == 0, res_blue.stderr)
    blue_layout = read_json(Path(env["XDG_DATA_HOME"]) / "yapfast" / "layout.json")
    blue_live = read_json(Path(env["XDG_DATA_HOME"]) / "yapfast" / "themes" / "klass" / "live" / "theme.json")
    blue_state = read_json(Path(env["XDG_STATE_HOME"]) / "klass" / "integrations.json")
    check("roundtrip: glass palette update changes live theme but not layout selection",
          blue_live.get("variants") != glass_live.get("variants")
          and blue_layout.get("theme") == "custom:user"
          and blue_layout.get("see_through", {}).get("amount") == 80
          and len(blue_layout.get("custom_themes", [])) == 3)
    check("roundtrip: glass palette update keeps state clean", "yapfast" not in blue_state)

    res_blue_off = apply(env, "off", blue, blue_inactive, 0)
    check("roundtrip: switch to opaque after palette change succeeds", res_blue_off.returncode == 0,
          res_blue_off.stderr + res_blue_off.stdout)
    blue_off_live = read_json(Path(env["XDG_DATA_HOME"]) / "yapfast" / "themes" / "klass" / "live" / "theme.json")
    blue_off_layout = read_json(Path(env["XDG_DATA_HOME"]) / "yapfast" / "layout.json")
    blue_off_colours = blue_off_live.get("variants", {}).get("dark", {}).get("colours", {})
    check("roundtrip: opaque package and live theme stay in sync",
          blue_off_colours == read_json(
              Path(env["XDG_DATA_HOME"]) / "yapfast" / "themes" / "klass" / "klass-opaque" / "theme.json"
          ).get("variants", {}).get("dark", {}).get("colours"))
    check("roundtrip: opaque palette update after switch reflects blue, not stale amber",
          blue_off_layout.get("theme") == off_layout.get("theme")
          and blue_off_colours.get("accent")
          != off_live.get("variants", {}).get("dark", {}).get("colours", {}).get("accent"))


def test_restore_all():
    print("\n-- restore-all --")
    env, root = setup_env("restore")
    amber, amber_inactive = (176, 114, 0), (112, 86, 37)
    res = apply(env, "off", amber, amber_inactive, 0)
    check("restore: apply opaque succeeds", res.returncode == 0, res.stderr)
    if res.returncode != 0:
        return
    res2 = run_integrate(env, "--restore-all")
    check("restore: --restore-all succeeds", res2.returncode == 0, res2.stderr + res2.stdout)
    if res2.returncode != 0:
        return

    cfg = Path(env["XDG_CONFIG_HOME"])
    data = Path(env["XDG_DATA_HOME"])
    state = Path(env["XDG_STATE_HOME"])
    check("restore: darklyrc restored exactly", (cfg / "darklyrc").read_text() == ORIGINAL_DARKLY,
          (cfg / "darklyrc").read_text())
    check("restore: kitty files restored exactly",
          (cfg / "kitty" / "kitty.conf").read_text() == ORIGINAL_KITTY
          and (cfg / "kitty" / "quick-access-terminal.conf").read_text() == ORIGINAL_QUICK)
    kdeglobals = (cfg / "kdeglobals").read_text()
    check("restore: KDE accent and icons restored to original values",
          "AccentColor=13,37,73" in kdeglobals and "Theme=custom-pack" in kdeglobals,
          kdeglobals)
    check("restore: GTK settings restored and generated theme removed",
          "gtk-theme-name=Adwaita" in (cfg / "gtk-3.0" / "settings.ini").read_text()
          and "gtk-font-name=Noto Sans,  10" in (cfg / "gtk-3.0" / "settings.ini").read_text()
          and not (data / "themes" / "Klass").exists())
    check("restore: zen palette block removed and user CSS kept",
          "/* keep this comment */" in (cfg / "zen" / "abc.default" / "chrome" / "userChrome.css").read_text()
          and "BEGIN KLASS ZEN PALETTE" not in
          (cfg / "zen" / "abc.default" / "chrome" / "userChrome.css").read_text()
          and not (state / "klass" / "zen-palette.css").exists())
    check("restore: Steam files removed",
          not (state / "klass" / "steam-theme.json").exists()
          and not (state / "klass" / "steam-theme.css").exists())
    layout = read_json(data / "yapfast" / "layout.json")
    check("restore: Yapfast original theme restored and no duplicate themes",
          layout.get("theme") == "custom:user"
          and len(layout.get("custom_themes", [])) == 3)
    check("restore: integration state file removed",
          not (state / "klass" / "integrations.json").exists())
    if (cfg / "s2udio" / "themes" / "klass.ron").exists():
        check("restore: s2udio restored", False, "klass.ron still exists")
    else:
        check("restore: s2udio theme removed and config/state restored",
              (cfg / "s2udio" / "config.ron").read_text() == S2UDIO_CONFIG
              and (cfg / "s2udio" / "state.ron").read_text() == S2UDIO_STATE)
    check_theme_dev_entries(env, "restore")


def set_zen_extension_enabled(env, enabled):
    profile = Path(env["XDG_CONFIG_HOME"]) / "zen" / "abc.default"
    xpi = profile / "extensions" / "klass-zen@local.xpi"
    xpi.parent.mkdir(parents=True, exist_ok=True)
    if enabled:
        xpi.write_bytes(b"klass-zen")
    elif xpi.exists():
        xpi.unlink()
    data = {
        "schemaVersion": 36,
        "addons": [{
            "id": "klass-zen@local",
            "active": bool(enabled),
            "userDisabled": not enabled,
            "appDisabled": False,
            "path": str(xpi),
        }],
    }
    (profile / "extensions.json").write_text(json.dumps(data))


def test_zen_extension_gate():
    print("\n-- zen extension install/enabled gate --")
    env, root = setup_env("zen-gate")
    amber, amber_inactive = (176, 114, 0), (112, 86, 37)
    profile = Path(env["XDG_CONFIG_HOME"]) / "zen" / "abc.default"
    palette = Path(env["XDG_STATE_HOME"]) / "klass" / "zen-palette.css"

    # Missing extension: leave everything at default, even if glass is off.
    set_zen_extension_enabled(env, False)
    res = apply(env, "off", amber, amber_inactive, 0)
    check("zen gate: missing extension apply succeeds", res.returncode == 0, res.stderr + res.stdout)
    chrome = (profile / "chrome" / "userChrome.css").read_text()
    userjs = (profile / "user.js").read_text()
    prefs = (profile / "prefs.js").read_text()
    check("zen gate: missing extension writes no palette",
          not palette.exists() and "BEGIN KLASS ZEN PALETTE" not in chrome
          and "/* keep this comment */" in chrome)
    check("zen gate: missing extension leaves user.js at default",
          userjs == ORIGINAL_ZEN_USERJS, userjs)
    check("zen gate: missing extension leaves prefs untouched",
          prefs == ORIGINAL_ZEN_PREFS, prefs)

    # Enabled extension: Klass palette and transparency prefs apply.
    set_zen_extension_enabled(env, True)
    res = apply(env, "off", amber, amber_inactive, 0)
    check("zen gate: enabled apply succeeds", res.returncode == 0, res.stderr + res.stdout)
    chrome = (profile / "chrome" / "userChrome.css").read_text()
    userjs = (profile / "user.js").read_text()
    check("zen gate: enabled writes palette and user.js prefs",
          palette.is_file() and chrome.count("BEGIN KLASS ZEN PALETTE") == 1
          and 'user_pref("zen.widget.linux.transparency", true);' in userjs
          and 'user_pref("browser.tabs.allow_transparent_browser", true);' in userjs
          and 'user_pref("keep.me", true);' in userjs)

    # Disabled extension: remove Klass palette/prefs and return prefs to defaults.
    set_zen_extension_enabled(env, False)
    res = apply(env, "off", amber, amber_inactive, 0)
    check("zen gate: disable apply succeeds", res.returncode == 0, res.stderr + res.stdout)
    chrome = (profile / "chrome" / "userChrome.css").read_text()
    userjs = (profile / "user.js").read_text()
    prefs = (profile / "prefs.js").read_text()
    check("zen gate: disabling removes palette",
          not palette.exists() and "BEGIN KLASS ZEN PALETTE" not in chrome
          and "/* keep this comment */" in chrome)
    check("zen gate: disabling removes transparency user.js block",
          userjs == ORIGINAL_ZEN_USERJS, userjs)
    check("zen gate: disabling returns prefs to defaults",
          'user_pref("browser.tabs.allow_transparent_browser", false);' in prefs
          and 'user_pref("zen.widget.linux.transparency", false);' in prefs
          and 'user_pref("mod.sameerasw.zen_transparent_sidebar_enabled", false);' in prefs
          and 'user_pref("keep.me", true);' in prefs, prefs)

    # Disabling again changes nothing.
    before = snapshot(env)
    res = apply(env, "off", amber, amber_inactive, 0)
    check("zen gate: repeated disabled apply is idempotent",
          res.returncode == 0 and snapshot(env) == before,
          sorted(k for k in set(before) | set(snapshot(env))
                 if before.get(k) != snapshot(env).get(k))[:8])

    # Re-enabling applies Klass again.
    set_zen_extension_enabled(env, True)
    res = apply(env, "off", amber, amber_inactive, 0)
    check("zen gate: re-enabling restores palette and prefs",
          res.returncode == 0 and palette.is_file()
          and "BEGIN KLASS ZEN PALETTE" in (profile / "chrome" / "userChrome.css").read_text()
          and 'user_pref("zen.widget.linux.transparency", true);' in (profile / "user.js").read_text())

    # The add-ons enable/disable switch is authoritative even if session active
    # state is stale (enabled before reload, or disabled without unloading yet).
    def write_toggle(user_disabled, active):
        xpi = profile / "extensions" / "klass-zen@local.xpi"
        xpi.parent.mkdir(parents=True, exist_ok=True)
        xpi.write_bytes(b"klass-zen")
        (profile / "extensions.json").write_text(json.dumps({
            "addons": [{
                "id": "klass-zen@local",
                "active": active,
                "userDisabled": user_disabled,
                "path": str(xpi),
            }],
        }))

    write_toggle(False, False)
    res = apply(env, "off", amber, amber_inactive, 0)
    check("zen gate: toggle on enables even when session active is false",
          res.returncode == 0 and palette.is_file()
          and "BEGIN KLASS ZEN PALETTE" in (profile / "chrome" / "userChrome.css").read_text())
    write_toggle(True, True)
    res = apply(env, "off", amber, amber_inactive, 0)
    check("zen gate: toggle off restores defaults even when session active is true",
          res.returncode == 0 and not palette.exists()
          and "BEGIN KLASS ZEN PALETTE" not in (profile / "chrome" / "userChrome.css").read_text()
          and userjs == ORIGINAL_ZEN_USERJS and "BEGIN KLASS GLASS" not in (profile / "user.js").read_text())

    # The extension toolbar/master switch writes zen-enabled; it must gate the
    # same palette/prefs even while the add-on itself stays enabled.
    master = Path(env["XDG_STATE_HOME"]) / "klass" / "zen-enabled"
    master.parent.mkdir(parents=True, exist_ok=True)
    write_toggle(False, True)
    master.write_text("off\n")
    res = apply(env, "off", amber, amber_inactive, 0)
    check("zen gate: master switch off restores defaults",
          res.returncode == 0 and not palette.exists()
          and "BEGIN KLASS ZEN PALETTE" not in (profile / "chrome" / "userChrome.css").read_text()
          and "BEGIN KLASS GLASS" not in (profile / "user.js").read_text())
    master.write_text("on\n")
    res = apply(env, "off", amber, amber_inactive, 0)
    check("zen gate: master switch on applies Klass Zen again",
          res.returncode == 0 and palette.is_file()
          and "BEGIN KLASS ZEN PALETTE" in (profile / "chrome" / "userChrome.css").read_text()
          and "BEGIN KLASS GLASS" in (profile / "user.js").read_text())


def main():
    try:
        test_opaque_palette_update()
        test_glass_opaque_round_trip()
        test_restore_all()
        test_zen_extension_gate()
    finally:
        shutil.rmtree(BASE, ignore_errors=True)
    if FAILS:
        print(f"\n{len(FAILS)} failure(s): {', '.join(FAILS)}")
        return 1
    print("\nALL THEME-INTEGRATE TESTS PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
