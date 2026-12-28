#!/usr/bin/env python3
"""Isolated tests for tools/niri2klass.py (run with python3 tools/test-niri2klass.py)."""
import importlib.util
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parent
TOOL = HERE / "niri2klass.py"

passed = 0
failed = 0


def check(description, condition, *extra):
    global passed, failed
    if condition:
        passed += 1
        print("ok  ", description)
    else:
        failed += 1
        print("FAIL", description)


def load_module(path=TOOL):
    from importlib.machinery import SourceFileLoader
    loader = SourceFileLoader("niri2klass_test", str(path))
    spec = importlib.util.spec_from_loader("niri2klass_test", loader)
    mod = importlib.util.module_from_spec(spec)
    loader.exec_module(mod)
    return mod


def run_tool(args, env):
    return subprocess.run([sys.executable, str(TOOL), *args], env=env, text=True, capture_output=True)


def main():
    mod = load_module()

    # embedded default rules stay in sync with definition.ts
    definition = (REPO / "src/lib/config/definition.ts").read_text()
    m = re.search(r"defaultWindowRules = `(.*?)`;", definition, re.S)
    source_rules = json.loads(m.group(1).replace("\\\\", "\\"))
    embedded = json.loads(mod.BUILTIN_DEFAULT_WINDOW_RULES_JSON)
    check("embedded default window rules match definition.ts", embedded == source_rules)

    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        # installed copy (no source tree next to it) still gets defaults
        installed = td / "bin" / "niri2klass"
        installed.parent.mkdir()
        shutil.copy2(TOOL, installed)
        installed_mod = load_module(installed)
        check("installed copy finds default windowRules", installed_mod.default_rules() == source_rules)

        env = dict(os.environ)
        env.update({
            "HOME": str(td / "home"),
            "XDG_CONFIG_HOME": str(td / "config"),
            "XDG_STATE_HOME": str(td / "state"),
            "XDG_DATA_HOME": str(td / "data"),
        })
        for p in ("home", "config", "state", "data"):
            (td / p).mkdir()

        # malformed KDL aborts everywhere and writes nothing
        bad = td / "bad.kdl"
        bad.write_text('input {\n  mod-key "Alt"\n')
        for args in (["--json", str(bad)], ["--settings", str(bad)], ["--apply", str(bad)], [str(bad)]):
            r = run_tool(args, env)
            check(f"malformed KDL aborts {' '.join(args[:1])}", r.returncode == 1 and "malformed KDL" in r.stderr)
        try:
            mod.parse_kdl(bad)
            raised = False
        except mod.KDLParseError:
            raised = True
        check("parse_kdl raises KDLParseError on malformed input", raised)
        check("malformed --apply wrote no kwinrc", not (td / "config" / "kwinrc").exists())

        # booleans and colors
        check("KDL #true/#false booleans are normalized", mod.bool_value("#true") is True and mod.bool_value("#false") is False
              and mod.bool_value("true") is True and mod.bool_value("false") is False and mod.bool_value("maybe") is None)
        check("flag accepts bare, #false and false", mod.flag(("x", [], {}, [])) is True
              and mod.flag(("x", ["#false"], {}, [])) is False and mod.flag(("x", ["false"], {}, [])) is False)
        check("rgb percentages scale 0-255", mod.parse_color("rgb(100%, 0%, 50%)") == "#ff0080")
        check("rgb negative/overflow clamped", mod.parse_color("rgb(-10, 300, 20)") == "#00ff14")
        check("rgba alpha percent", mod.parse_color("rgba(255, 0, 0, 50%)") == "#ff000080")
        check("hsl percent lightness and degree hue", mod.parse_color("hsl(180, 100%, 50%)") == "#00ffff"
              and mod.parse_color("hsl(50%, 100%, 50%)") == mod.parse_color("hsl(50, 100%, 50%)"))
        check("malformed colors are rejected, not raising", mod.parse_color("rgb(1, nope, 3)") is None
              and mod.parse_color("hsl(1 2)") is None and mod.parse_color("#zzzzzz") is None)

        # mod-key + spawns including press { spawn ... }
        cfg = td / "spawn.kdl"
        cfg.write_text('''
input {
    mod-key "Alt"
}
binds {
    Mod+Return { spawn "foot"; }
    Mod+E { press { spawn "alacritty"; } }
    Mod+X { spawn-sh "echo one | cat"; }
}
window-rule {
    match is-floating=#true app-id="foo"
    shadow { draw-behind-window #false }
    border { active-color "rgb(100%, 0%, 0%)" }
}
layout { always-center-single-column #false }
''')
        nodes = mod.parse_kdl(cfg)
        check("spawn_key honors input mod-key", mod.spawn_key("Mod+Return", "Alt") == "Alt+Return")
        mod_from_cfg = mod.mod_key(nodes, lambda _m: None)
        spawns = mod.read_spawns(cfg, lambda _m: None, nodes=nodes, mod=mod_from_cfg)
        keys = [k for k, _ in spawns]
        check("spawn includes mod-key and press block", keys == ["Alt+Return", "Alt+E", "Alt+X"])
        j = run_tool(["--json", str(cfg)], env)
        data = json.loads(j.stdout)
        rule = json.loads(data["settings"]["windowRules"])[0]
        check("#true matcher and #false shadow flag parsed", rule.get("isFloating") is True
              and rule.get("shadow", {}).get("drawBehindWindow") is False)
        check("always-center-single-column #false parsed", data["settings"].get("alwaysCenterSingleColumn") is False)

        # conflicting flags exit 2
        for args in (["--json", "--apply", str(cfg)], ["--remove-spawn", "--apply"],
                     ["--no-spawn", str(cfg)], ["--settings", "--apply", str(cfg)]):
            r = run_tool(args, env)
            check(f"conflicting flags rejected: {' '.join(args[:2])}", r.returncode == 2)

        # stale key fields: only keys written by an earlier import are removed; user keys stay
        kwinrc = td / "config" / "kwinrc"
        c1 = td / "c1.kdl"
        c1.write_text('binds { Mod+Q { close-window; } Mod+Return { spawn "foot"; } }\n')
        r = run_tool(["--apply", str(c1)], env)
        check("first --apply succeeds", r.returncode == 0, r.stderr)
        applications = td / "data" / "applications"
        desktop_files = list(applications.glob("klass-bind-*.desktop")) if applications.exists() else []
        check("spawn shortcut created", len(desktop_files) == 1)
        subprocess.run(["kwriteconfig6", "--file", "kwinrc", "--group", "Script-klass", "--key", "key1_my_custom", "Meta+X"],
                       env=env, check=True)
        subprocess.run(["kwriteconfig6", "--file", "kwinrc", "--group", "Script-klass", "--key", "key1_close", "Meta+Z"],
                       env=env, check=True)
        c2 = td / "c2.kdl"
        c2.write_text('binds { Mod+W { focus-column-left; } }\n')
        r = run_tool(["--apply", str(c2)], env)
        check("second --apply succeeds", r.returncode == 0, r.stderr)
        text = kwinrc.read_text()
        check("previous import key removed", "key1_window_close=" not in text)
        check("user-configured key preserved", "key1_my_custom=Meta+X" in text)
        check("new import key written", "key1_focus_left=Meta+W" in text)
        check("stale spawn shortcut removed", not list(applications.glob("klass-bind-*.desktop")))
        manifest = json.loads((td / "state" / "klass" / "niri2klass-keys.json").read_text())
        check("manifest records only imported keys", manifest == ["key1_focus_left"], manifest)

        # --no-spawn removes previously generated shortcuts
        r = run_tool(["--apply", str(c1)], env)
        check("spawn recreated", len(list(applications.glob("klass-bind-*.desktop"))) == 1)
        r = run_tool(["--apply", "--no-spawn", str(c1)], env)
        check("--no-spawn removes generated spawn shortcuts", r.returncode == 0
              and not list(applications.glob("klass-bind-*.desktop")))

        # non-UTF-8 klass-bind file does not crash --remove-spawn or apply
        bad_desktop = applications / "klass-bind-bogus.desktop"
        bad_desktop.write_bytes(b"[Desktop Entry]\nX-Klass-Niri-Bind=true\n\xff\xfe\n")
        r = run_tool(["--remove-spawn"], env)
        check("--remove-spawn tolerates non-UTF-8 generated file", r.returncode == 0 and not bad_desktop.exists())

        # unclosed type annotation does not hang or crash with a traceback
        weird = td / "weird.kdl"
        weird.write_text("(")
        r = run_tool(["--json", str(weird)], env)
        check("malformed annotation returns a clean error", r.returncode == 1 and "Traceback" not in r.stderr)

    print(f"niri2klass tests: {passed} passed, {failed} failed")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
