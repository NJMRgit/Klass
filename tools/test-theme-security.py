#!/usr/bin/env python3
"""Regression tests for theme tooling security and robustness findings.

Run with: python3 tools/test-theme-security.py
Everything uses temporary HOME/XDG roots; the live configuration is untouched.
"""
import contextlib
import importlib.util
import json
import os
import shutil
import stat
import subprocess
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
TOOLS = REPO / "tools"
FAILS = []


def check(name, cond, detail=""):
    if cond:
        print("ok   " + name)
    else:
        print("FAIL " + name + (" :: " + str(detail) if detail else ""))
        FAILS.append(name)


def load_tool(name, filename):
    spec = importlib.util.spec_from_file_location(name, TOOLS / filename)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


@contextlib.contextmanager
def temp_env(root):
    old = os.environ.copy()
    env = dict(old)
    dirs = {
        "HOME": root / "home",
        "XDG_CONFIG_HOME": root / "config",
        "XDG_DATA_HOME": root / "data",
        "XDG_STATE_HOME": root / "state",
        "XDG_CACHE_HOME": root / "cache",
        "XDG_DATA_DIRS": root / "sys",
    }
    for key, value in dirs.items():
        Path(value).mkdir(parents=True, exist_ok=True)
        env[key] = str(value)
    env["GSETTINGS_BACKEND"] = "memory"
    env.pop("DBUS_SESSION_BUS_ADDRESS", None)
    env.pop("XDG_RUNTIME_DIR", None)
    env.pop("KLASS_DESIGN_STYLE", None)
    os.environ.clear()
    os.environ.update(env)
    try:
        yield env
    finally:
        os.environ.clear()
        os.environ.update(old)


def run(env, *args, cwd=None, timeout=90):
    return subprocess.run([sys.executable, *(str(a) for a in args)],
                          env=env, cwd=cwd, capture_output=True, text=True, timeout=timeout)


def file_snapshot(root):
    out = {}
    root = Path(root)
    if not root.exists():
        return out
    for p in sorted(root.rglob("*")):
        try:
            if p.is_symlink():
                out[p.relative_to(root).as_posix()] = ("link", os.readlink(p))
            elif p.is_file():
                out[p.relative_to(root).as_posix()] = ("file", p.read_bytes())
            elif p.is_dir():
                out[p.relative_to(root).as_posix()] = ("dir", None)
        except OSError:
            pass
    return out


def test_desktoptheme_traversal(base):
    print("\n-- desktoptheme name/manifest traversal --")
    dt = load_tool("sec_dt", "theme-desktoptheme.py")
    for bad in ("../../x", "/tmp/x", "a/b", "", ".", "..", "bad\nname", "x y", "\x00"):
        try:
            dt.validate_theme_name(bad)
            ok = False
        except ValueError:
            ok = True
        check("rejects bad theme name %r" % bad, ok)
    for good in ("klass", "klass-2", "Theme_1.0"):
        check("accepts theme name %r" % good, dt.validate_theme_name(good) == good)

    root = base / "dt-cli"
    with temp_env(root) as env:
        src = REPO / "darkly-fork" / "desktoptheme"
        for bad in ("../../outside", "/tmp/outside", "a/b", "", ".", ".."):
            res = run(env, TOOLS / "theme-desktoptheme.py", "--theme-name", bad,
                      "--source-dir", src, "--quiet")
            check("CLI rejects --theme-name %r" % bad, res.returncode != 0, res.stderr)
        outside = root / "outside"
        check("CLI traversal writes nothing outside", not outside.exists())

        theme_root = Path(env["XDG_DATA_HOME"]) / "plasma" / "desktoptheme" / "klass"
        theme_root.mkdir(parents=True, exist_ok=True)
        (theme_root / dt.MANIFEST_NAME).write_text(
            json.dumps({"schema": 1, "theme": "../../../../.config", "glass": "off",
                        "radius": 12}), encoding="utf-8")
        before = set(p.relative_to(root).as_posix() for p in root.rglob("*"))
        res = run(env, TOOLS / "theme-desktoptheme.py", "--sync", "--source-dir", src, "--quiet")
        check("sync with malicious manifest succeeds", res.returncode == 0, res.stderr + res.stdout)
        after = set(p.relative_to(root).as_posix() for p in root.rglob("*"))
        new_files = sorted(after - before)
        expected_prefix = "data/plasma/desktoptheme/klass/"
        check("malicious manifest theme ignored (stays in theme root)",
              all(rel.startswith(expected_prefix) for rel in new_files), new_files[:5])
        manifest = json.loads((theme_root / dt.MANIFEST_NAME).read_text(encoding="utf-8"))
        check("malicious manifest theme replaced by klass", manifest.get("theme") == "klass", manifest)
        res_norm = run(env, TOOLS / "theme-desktoptheme.py", "--sync", "--source-dir", src, "--quiet")
        check("normal --sync still works", res_norm.returncode == 0, res_norm.stderr)

        # Malformed non-string manifest theme must be ignored, not crash.
        (theme_root / dt.MANIFEST_NAME).write_text(json.dumps({"theme": 12345}), encoding="utf-8")
        res_type = run(env, TOOLS / "theme-desktoptheme.py", "--sync", "--source-dir", src, "--quiet")
        check("non-string manifest theme ignored without crash", res_type.returncode == 0, res_type.stderr)
        manifest = json.loads((theme_root / dt.MANIFEST_NAME).read_text(encoding="utf-8"))
        check("non-string manifest theme normalized to klass", manifest.get("theme") == "klass", manifest)

        # compare_or_write rejects escaping relative paths.
        install = root / "safe-install"
        install.mkdir()
        for rel in ("../evil", "/tmp/evil", "a/../../evil", "", "a//b"):
            try:
                dt.compare_or_write(install, {rel: b"x"}, check=False)
                rejected = False
            except ValueError:
                rejected = True
            check("compare_or_write rejects rel %r" % rel, rejected)
        check("compare_or_write escape wrote nothing", not (root / "evil").exists())

        # theme-integrate validates --desktop-theme before doing anything.
        res_bad = run(env, TOOLS / "theme-integrate.py", "--glass", "on",
                      "--active", "73,205,255", "--desktop-theme", "../../evil")
        check("theme-integrate rejects bad --desktop-theme", res_bad.returncode != 0, res_bad.stderr)
        check("theme-integrate wrote no outside theme", not (root / "evil").exists()
              and not (Path(env["XDG_DATA_HOME"]) / "evil").exists())


def test_effective_injection(base):
    print("\n-- theme-effective key/JSON injection and symlinks --")
    te = load_tool("sec_eff", "theme-effective.py")
    root = base / "eff"
    with temp_env(root):
        cfg = Path(os.environ["XDG_CONFIG_HOME"])
        kwinrc = cfg / "kwinrc"
        kwinrc.write_text("# comment\n[Round-Corners]\nSize=18\n\n[Effect-blurplus]\nSaturation=0.5\n",
                          encoding="utf-8")
        (cfg / "klass-theme-defaults").write_text("[Round-Corners]\nSize=18\n", encoding="utf-8")
        bad_overrides = {
            "EVENING": {
                "advanced": True,
                "Effect-blurplus": {
                    "Saturation": 1.25,
                    "Bad\n[General]\nPwned": "1",
                    "a=b": "2",
                    "[x]": "3",
                    "Null": None,
                    "List": [1, 2],
                    "Dict": {"x": 1},
                },
            }
        }
        (cfg / "klass-theme-overrides.json").write_text(json.dumps(bad_overrides), encoding="utf-8")
        te.apply_effective("EVENING", notify=False)
        text = kwinrc.read_text(encoding="utf-8")
        check("valid override still applies", "Saturation=1.25" in text, text)
        check("malicious override keys not injected",
              "Pwned" not in text and "a=b" not in text and "Null" not in text
              and "[x]" not in text and "Dict" not in text and "List" not in text, text)

        # Non-finite numbers rejected; all non-scalar/null values rejected by format_value.
        for label, value in (("NaN", float("nan")), ("Infinity", float("inf")),
                             ("null", None), ("list", [1]), ("dict", {"a": 1})):
            try:
                te.format_value(value)
                ok = False
            except ValueError:
                ok = True
            check("format_value rejects %s" % label, ok)
        (cfg / "klass-theme-overrides.json").write_text(
            '{"EVENING":{"advanced":true,"Effect-blurplus":{"Saturation":NaN}}}', encoding="utf-8")
        te.apply_effective("EVENING", notify=False)
        check("non-finite JSON override does not reach kwinrc",
              "NaN" not in kwinrc.read_text(encoding="utf-8").lower())

        # Internal _apply_operation rejects injection keys/groups.
        lines = ["[Effect-blurplus]\n"]
        for group, key in (("Effect-blurplus", "k\n[General]\nfoo"),
                           ("Effect-blurplus", "a=b"),
                           ("Effect-blurplus", "[x]"),
                           ("Effect-blurplus\n[General]", "Saturation")):
            try:
                te._apply_operation(list(lines), group, key, "1")
                rejected = False
            except ValueError:
                rejected = True
            check("_apply_operation rejects %r/%r" % (group, key), rejected)

        snapshot = kwinrc.read_bytes()
        for args in (["--mode", "EVENING", "--set", "Effect-blurplus", "bad\nkey", "1"],
                     ["--mode", "EVENING", "--set", "[x]", "key", "1"],
                     ["--mode", "EVENING", "--delete", "Effect-blurplus", "a=b"]):
            rc = te.main(args)
            check("CLI rejects bad --set/--delete %r" % (args[-2:],), rc != 0)
        check("rejected CLI edits leave kwinrc unchanged", kwinrc.read_bytes() == snapshot)

        # Newlines in values are encoded with KConfig escapes.
        te.write_config_ops("kwinrc", [("Effect-blurplus", "Note", "one\ntwo")], notify=False)
        raw = kwinrc.read_text(encoding="utf-8")
        check("value newline encoded as KConfig escape",
              "Note=one\\ntwo" in raw and "\nNote=one\ntwo" not in raw.replace("\r", ""), raw)
        parsed = te.parse_kconfig(kwinrc, te.GROUPS)
        check("encoded value decodes back to newline", parsed["Effect-blurplus"].get("Note") == "one\ntwo")

        # Symlinked kwinrc: link preserved, target updated, mode preserved.
        real = cfg / "real-kwinrc"
        shutil.copy2(kwinrc, real)
        real.chmod(0o640)
        kwinrc.unlink()
        kwinrc.symlink_to(real.name)
        te.write_config_ops("kwinrc", [("Effect-blurplus", "Saturation", "0.8")], notify=False)
        check("symlinked kwinrc stays a symlink", kwinrc.is_symlink()
              and os.readlink(kwinrc) == real.name)
        check("symlinked kwinrc target updated", "Saturation=0.8" in real.read_text(encoding="utf-8"))
        check("symlinked kwinrc target mode preserved", (real.stat().st_mode & 0o777) == 0o640)


def test_symlink_writers(base):
    print("\n-- symlink-preserving atomic writers --")
    dt = load_tool("sec_dt2", "theme-desktoptheme.py")
    cs = load_tool("sec_cs", "theme-colorscheme.py")
    tk = load_tool("sec_tk", "theme-kitty.py")
    tg = load_tool("sec_tg", "theme-gtk.py")
    ti = load_tool("sec_ti", "theme-integrate.py")

    root = base / "symlinks"
    root.mkdir(parents=True, exist_ok=True)

    target = root / "dt-target"
    target.write_bytes(b"old")
    target.chmod(0o640)
    link = root / "dt-link"
    link.symlink_to(target.name)
    dt.atomic_write_bytes(link, b"new")
    check("desktoptheme writer keeps symlink", link.is_symlink() and os.readlink(link) == target.name)
    check("desktoptheme writer updates target/mode", target.read_bytes() == b"new"
          and (target.stat().st_mode & 0o777) == 0o640)

    target = root / "colors-target"
    target.write_text("old", encoding="utf-8")
    target.chmod(0o600)
    link = root / "out.colors"
    link.symlink_to(target.name)
    cs.generate(str(REPO / "darkly-fork" / "colors" / "klass.colors"), str(link),
                (176, 114, 0), (112, 86, 37), lightness=0)
    check("colorscheme writer keeps symlink", link.is_symlink() and os.readlink(link) == target.name)
    check("colorscheme writer updates target/mode",
          "ColorScheme=klass-opaque" in target.read_text(encoding="utf-8")
          and (target.stat().st_mode & 0o777) == 0o600)

    env_root = root / "env-kitty"
    with temp_env(env_root):
        cfg = Path(os.environ["XDG_CONFIG_HOME"]) / "kitty"
        cfg.mkdir(parents=True)
        real = env_root / "real-kitty.conf"
        real.write_text("font_family monospace\n", encoding="utf-8")
        real.chmod(0o640)
        link = cfg / "kitty.conf"
        link.symlink_to(real)
        tk.apply_kitty_integration("off", (176, 114, 0), (112, 86, 37), 50, config_dir=str(cfg))
        check("kitty writer keeps symlink", link.is_symlink() and os.readlink(link) == str(real))
        check("kitty writer updates target/mode",
              "# BEGIN KLASS GLASS" in real.read_text(encoding="utf-8")
              and (real.stat().st_mode & 0o777) == 0o640)

    env_root = root / "env-kde"
    with temp_env(env_root) as env:
        cfg = Path(env["XDG_CONFIG_HOME"])
        real = cfg / "real-kdeglobals"
        real.write_text("[General]\nAccentColor=10,20,30\nColorScheme=klass\n", encoding="utf-8")
        real.chmod(0o640)
        link = cfg / "kdeglobals"
        link.symlink_to(real.name)
        res = run(env, TOOLS / "theme-kde.py", "--glass", "on", "--active", "73,205,255",
                  "--lightness", "0", "--no-icons", "--no-notify")
        check("theme-kde symlink run succeeds", res.returncode == 0, res.stderr)
        check("kde writer keeps symlink", link.is_symlink() and os.readlink(link) == real.name)
        check("kde writer updates target/mode",
              "AccentColor=" in real.read_text(encoding="utf-8")
              and (real.stat().st_mode & 0o777) == 0o640)

    env_root = root / "env-gtk"
    with temp_env(env_root) as env:
        cfg = Path(env["XDG_CONFIG_HOME"]) / "gtk-3.0"
        cfg.mkdir(parents=True)
        real = env_root / "real-gtk-settings"
        real.write_text("[Settings]\ngtk-theme-name=Other\n", encoding="utf-8")
        real.chmod(0o640)
        link = cfg / "settings.ini"
        link.symlink_to(real)
        res = run(env, TOOLS / "theme-gtk.py", "--glass", "off", "--active", "176,114,0",
                  "--lightness", "50", "--base-theme", "none", "--no-gsettings", "--json")
        check("theme-gtk symlink run succeeds", res.returncode == 0, res.stderr)
        check("gtk writer keeps symlink", link.is_symlink() and os.readlink(link) == str(real))
        check("gtk writer updates target/mode",
              "gtk-theme-name=Klass" in real.read_text(encoding="utf-8")
              and (real.stat().st_mode & 0o777) == 0o640)

    p = root / "integrate-text"
    real = root / "integrate-text-real"
    real.write_text("old", encoding="utf-8")
    real.chmod(0o640)
    p.symlink_to(real.name)
    ti._write_text_atomic(p, "new")
    check("integrate writer keeps symlink", p.is_symlink() and os.readlink(p) == real.name)
    check("integrate writer updates target/mode",
          real.read_text(encoding="utf-8") == "new"
          and (real.stat().st_mode & 0o777) == 0o640)


def test_predictable_temp(base):
    print("\n-- predictable temp files not followed --")
    cs = load_tool("sec_cs2", "theme-colorscheme.py")
    ti = load_tool("sec_ti2", "theme-integrate.py")
    root = base / "tmpfiles"
    root.mkdir(parents=True, exist_ok=True)
    victim = root / "victim"
    victim.write_text("VICTIM", encoding="utf-8")
    out = root / "out.colors"
    fixed_tmp = Path(str(out) + ".tmp")
    fixed_tmp.symlink_to(victim)
    cs.generate(str(REPO / "darkly-fork" / "colors" / "klass.colors"), str(out),
                (176, 114, 0), (112, 86, 37), lightness=0)
    check("colorscheme ignores planted .tmp symlink", victim.read_text(encoding="utf-8") == "VICTIM")
    check("colorscheme output written", "ColorScheme=klass-opaque" in out.read_text(encoding="utf-8"))

    target = root / "config.ini"
    target.write_text("old", encoding="utf-8")
    planted = target.with_name(target.name + ".klass-tmp")
    planted.symlink_to(victim)
    ti.write_text_if_changed(target, "new")
    check("integrate ignores planted .klass-tmp symlink",
          victim.read_text(encoding="utf-8") == "VICTIM"
          and target.read_text(encoding="utf-8") == "new")
    leftovers = [p.name for p in root.iterdir()
                 if p.name.startswith(".") and p.name.endswith(".tmp")]
    check("no random temp files left behind", not leftovers, leftovers)


def test_gtk_restore_dry_run(base):
    print("\n-- GTK restore --dry-run --")
    root = base / "gtk-dry"
    with temp_env(root) as env:
        cfg = Path(env["XDG_CONFIG_HOME"]) / "gtk-3.0"
        cfg.mkdir(parents=True)
        settings = cfg / "settings.ini"
        settings.write_text("[Settings]\ngtk-theme-name=Other\n", encoding="utf-8")
        res = run(env, TOOLS / "theme-gtk.py", "--glass", "off", "--active", "176,114,0",
                  "--lightness", "50", "--base-theme", "none", "--no-gsettings", "--json")
        check("gtk setup apply succeeds", res.returncode == 0, res.stderr)
        before = file_snapshot(root)
        res = run(env, TOOLS / "theme-gtk.py", "--restore", "--dry-run",
                  "--no-gsettings", "--json")
        check("gtk restore --dry-run succeeds", res.returncode == 0, res.stderr)
        try:
            result = json.loads(res.stdout)
        except Exception:
            result = {}
        check("gtk restore --dry-run reports dry_run", result.get("dry_run") is True, result)
        check("gtk restore --dry-run mutates nothing", file_snapshot(root) == before)

        # In-process GSettings dry-run must not call the setter.
        tg = load_tool("sec_tg2", "theme-gtk.py")
        state_file = Path(env["XDG_STATE_HOME"]) / "klass" / "gtk-theme.json"
        state = json.loads(state_file.read_text(encoding="utf-8"))
        state["gsettings"] = {"changed": True, "previous": "OldTheme", "applied": "Klass"}
        state_file.write_text(json.dumps(state), encoding="utf-8")
        calls = []
        tg.gsettings_get_theme = lambda: "Klass"
        tg.gsettings_set_theme = lambda value: calls.append(value) or True
        args = type("Args", (), {
            "state": str(state_file), "theme_name": "Klass",
            "output_dir": str(Path(env["XDG_DATA_HOME"]) / "themes"),
            "no_gsettings": False, "dry_run": True,
        })()
        before = file_snapshot(root)
        result = tg.restore_theme(args)
        check("gtk restore --dry-run does not call gsettings setter", calls == [], calls)
        check("gtk restore --dry-run leaves state/theme untouched", file_snapshot(root) == before)
        check("gtk restore --dry-run would change gsettings", result.get("changed_gsettings") is True)


def test_kitty_s2udio_containment(base):
    print("\n-- kitty s2udio backup containment --")
    tk = load_tool("sec_tk2", "theme-kitty.py")
    root = base / "s2udio"
    with temp_env(root):
        cfg = Path(os.environ["XDG_CONFIG_HOME"])
        s2 = cfg / "s2udio"
        (s2 / "themes").mkdir(parents=True)
        (s2 / "config.ron").write_text("PATCHED", encoding="utf-8")
        (s2 / "state.ron").write_text("state", encoding="utf-8")
        sibling = cfg / "s2udio-evil"
        sibling.mkdir()
        (sibling / "config.ron").write_text("OUTSIDE", encoding="utf-8")
        outside = cfg / "outside"
        (outside / "themes").mkdir(parents=True)
        (outside / "themes" / "klass.ron").write_text("OUTSIDE", encoding="utf-8")
        backup = Path(os.environ["XDG_STATE_HOME"]) / "klass" / "theme-kitty-s2udio.json"
        backup.parent.mkdir(parents=True)
        backup.write_text(json.dumps({
            "version": 1,
            "files": {
                str(sibling / "config.ron"): {"original": None, "patched": "OUTSIDE"},
                str(outside / "themes" / "klass.ron"): {"original": None, "patched": "OUTSIDE"},
                "themes/../../outside/themes/klass.ron": {"original": None, "patched": "OUTSIDE"},
                str(s2 / "config.ron"): {"original": "ORIGINAL", "patched": "PATCHED"},
            },
        }), encoding="utf-8")
        result = tk.restore_s2udio(s2udio_dir=str(s2))
        check("s2udio restore ignores sibling-prefix and traversal entries",
              (sibling / "config.ron").read_text(encoding="utf-8") == "OUTSIDE"
              and (outside / "themes" / "klass.ron").read_text(encoding="utf-8") == "OUTSIDE",
              result)
        check("s2udio restore still restores a valid contained file",
              (s2 / "config.ron").read_text(encoding="utf-8") == "ORIGINAL", result)
        check("s2udio unsafe entries are not reported as restored",
              all("unsafe" in status for status in result.values() if "skipped" in status))

        # Symlinked themes directory is refused too.
        s2b = cfg / "s2udio-sym"
        (s2b / "themes").mkdir(parents=True)
        real_out = cfg / "real-themes"
        real_out.mkdir()
        (real_out / "klass.ron").write_text("OUTSIDE", encoding="utf-8")
        shutil.rmtree(s2b / "themes")
        (s2b / "themes").symlink_to(real_out, target_is_directory=True)
        backup.write_text(json.dumps({
            "version": 1,
            "files": {
                str(s2b / "themes" / "klass.ron"): {"original": None, "patched": "OUTSIDE"},
            },
        }), encoding="utf-8")
        tk.restore_s2udio(s2udio_dir=str(s2b))
        check("s2udio restore refuses symlinked themes directory",
              (real_out / "klass.ron").read_text(encoding="utf-8") == "OUTSIDE")

        # Backup is written with mode 0600.
        tk._save_s2udio_backup({"version": 1, "files": {"config.ron": {"original": "a", "patched": "b"}}})
        check("s2udio backup mode is 0600", (backup.stat().st_mode & 0o777) == 0o600)


def test_state_containment_kde(base):
    print("\n-- theme-kde state containment / malformed state --")
    root = base / "kde-state"
    with temp_env(root) as env:
        outside = root / "outside"
        outside.mkdir()
        outside_kde = outside / "kdeglobals"
        outside_kde.write_text("[General]\nAccentColor=9,9,9\n", encoding="utf-8")
        mono = outside / "icons" / "Klass-Mono-dead"
        mono.mkdir(parents=True)
        (mono / ".klass-mono.json").write_text("{}", encoding="utf-8")
        pack = outside / "pack" / "Papirus"
        places = pack / "48x48" / "places"
        places.mkdir(parents=True)
        (places / "folder-klass-accent.svg").write_text("GEN", encoding="utf-8")
        (places / "folder.svg").symlink_to("folder-klass-accent.svg")
        state_dir = Path(env["XDG_STATE_HOME"]) / "klass"
        state_dir.mkdir(parents=True)
        state_file = state_dir / "theme-kde.json"
        state_file.write_text(json.dumps({
            "version": 1,
            "configs": {
                str(outside_kde): {"accent": {"applied": "1,2,3", "value": "9,9,9", "had_key": True}},
            },
            "mono": {"dir": str(mono)},
            "papirus": {
                "Papirus": {
                    "dir": str(pack),
                    "links": {"48x48/places/folder.svg": "folder-blue.svg"},
                    "generated": ["48x48/places/folder-klass-accent.svg"],
                }
            },
        }), encoding="utf-8")
        res = run(env, TOOLS / "theme-kde.py", "--restore-all", "--no-notify")
        check("theme-kde restore-all succeeds with crafted state", res.returncode == 0, res.stderr)
        check("crafted state does not modify outside kdeglobals",
              outside_kde.read_text(encoding="utf-8") == "[General]\nAccentColor=9,9,9\n")
        check("crafted state does not delete outside mono dir", mono.is_dir())
        check("crafted state does not delete outside Papirus files",
              (places / "folder-klass-accent.svg").read_text(encoding="utf-8") == "GEN"
              and (places / "folder.svg").is_symlink())

        # Symlinked subdir inside a real pack root is rejected.
        real_pack = Path(env["XDG_DATA_HOME"]) / "icons" / "Papirus"
        (real_pack / "48x48").mkdir(parents=True)
        real_places = real_pack / "48x48" / "places"
        real_places.symlink_to(outside / "pack" / "Papirus" / "48x48" / "places", target_is_directory=True)
        state_file.write_text(json.dumps({
            "version": 1, "configs": {}, "papirus": {
                "Papirus": {
                    "dir": str(real_pack),
                    "links": {"48x48/places/folder.svg": "folder-blue.svg"},
                    "generated": ["48x48/places/folder-klass-accent.svg"],
                }
            },
        }), encoding="utf-8")
        res = run(env, TOOLS / "theme-kde.py", "--restore-all", "--no-notify")
        check("theme-kde restore rejects symlinked pack subdir", res.returncode == 0, res.stderr)
        check("symlinked pack subdir target untouched",
              (places / "folder-klass-accent.svg").read_text(encoding="utf-8") == "GEN")

        # Malformed papirus state type must not crash status/restore (finding 15).
        state_file.write_text(json.dumps({
            "version": 1, "configs": {}, "papirus": "not-a-dict",
        }), encoding="utf-8")
        res_status = run(env, TOOLS / "theme-kde.py", "--status")
        check("theme-kde status tolerates non-dict papirus state",
              res_status.returncode == 0 and "Traceback" not in res_status.stderr,
              res_status.stderr)
        res_restore = run(env, TOOLS / "theme-kde.py", "--restore-all", "--no-notify")
        check("theme-kde restore tolerates non-dict papirus state",
              res_restore.returncode == 0 and "Traceback" not in res_restore.stderr,
              res_restore.stderr)


def test_state_containment_gtk(base):
    print("\n-- theme-gtk state/manifest containment --")
    root = base / "gtk-state"
    with temp_env(root) as env:
        outside = root / "outside"
        outside.mkdir()
        evil_theme = outside / "EvilTheme"
        evil_theme.mkdir()
        (evil_theme / ".klass-gtk-theme").write_text(
            json.dumps({"generator": "theme-gtk.py", "format": 1}), encoding="utf-8")
        evil_settings = outside / "settings.ini"
        evil_settings.write_text("[Settings]\ngtk-theme-name=Klass\n", encoding="utf-8")
        state_file = Path(env["XDG_STATE_HOME"]) / "klass" / "gtk-theme.json"
        state_file.parent.mkdir(parents=True)
        state_file.write_text(json.dumps({
            "theme_name": "Klass",
            "theme_dirs": [str(evil_theme)],
            "gtk": {
                "3.0": {
                    "settings": str(evil_settings),
                    "theme_name": "Old",
                    "applied_theme_name": "Klass",
                    "prefer_dark": "true",
                    "applied_prefer_dark": "false",
                    "existed": True,
                }
            },
        }), encoding="utf-8")
        res = run(env, TOOLS / "theme-gtk.py", "--restore", "--no-gsettings", "--json")
        check("gtk restore succeeds with crafted state", res.returncode == 0, res.stderr)
        check("gtk restore does not touch outside settings/theme",
              evil_settings.read_text(encoding="utf-8") == "[Settings]\ngtk-theme-name=Klass\n"
              and evil_theme.is_dir())

        # Manifest obsolete path through a symlinked subdir must not delete outside file.
        theme_dir = Path(env["XDG_DATA_HOME"]) / "themes" / "Klass"
        theme_dir.mkdir(parents=True)
        (theme_dir / ".klass-gtk-theme").write_text(
            json.dumps({"generator": "theme-gtk.py", "format": 1}), encoding="utf-8")
        victim = outside / "victim.txt"
        victim.write_text("KEEP", encoding="utf-8")
        escape = theme_dir / "escape"
        escape.symlink_to(outside, target_is_directory=True)
        (theme_dir / ".klass-manifest.json").write_text(json.dumps({
            "files": ["gtk-3.0/gtk.css", "escape/victim.txt", "../outside/victim.txt"],
        }), encoding="utf-8")
        res = run(env, TOOLS / "theme-gtk.py", "--glass", "off", "--active", "176,114,0",
                  "--lightness", "50", "--base-theme", "none", "--no-gsettings", "--json")
        check("gtk apply succeeds with malicious previous manifest", res.returncode == 0, res.stderr)
        check("gtk apply does not delete outside file through symlink/manifest",
              victim.read_text(encoding="utf-8") == "KEEP")


def test_i18n_placeholder(base):
    print("\n-- i18n-ui-extract placeholder filtering --")
    root = base / "i18n"
    root.mkdir(parents=True, exist_ok=True)
    fixture = root / "config.ui"
    fixture.write_text(
        '<?xml version="1.0"?><ui><widget>'
        '<property name="text"><string>Real label</string></property>'
        '<property name="placeholderText"><string>Example placeholder</string></property>'
        '<property name="placeholderText"><string>wallpaper</string></property>'
        '</widget></ui>\n', encoding="utf-8")
    res = run({**os.environ}, TOOLS / "i18n-ui-extract.py", fixture)
    check("i18n fixture extraction succeeds", res.returncode == 0, res.stderr)
    check("i18n keeps real text and placeholder-word",
          'tr("Real label");' in res.stdout and 'tr("wallpaper");' in res.stdout, res.stdout)
    check("i18n skips example placeholder", "Example placeholder" not in res.stdout, res.stdout)

    res = run({**os.environ}, TOOLS / "i18n-ui-extract.py",
              REPO / "package" / "contents" / "ui" / "config.ui")
    check("i18n config.ui extraction succeeds", res.returncode == 0, res.stderr)
    check("i18n config.ui skips placeholder examples",
          "33.333%" not in res.stdout and "50%, 800" not in res.stdout
          and 'tr("Between columns");' in res.stdout, res.stdout[:500])


def test_zen_glass_flag(base):
    print("\n-- apply_zen passes glass to Tokamak Zen palette --")
    ti = load_tool("sec_ti3", "theme-integrate.py")
    root = base / "zen"
    with temp_env(root):
        os.environ["KLASS_DESIGN_STYLE"] = "tokamak"
        profile = Path(os.environ["XDG_CONFIG_HOME"]) / "zen" / "p.default"
        (profile / "chrome").mkdir(parents=True)
        (profile / "prefs.js").write_text("", encoding="utf-8")
        (profile / "chrome" / "userChrome.css").write_text("", encoding="utf-8")
        (profile / "extensions").mkdir(parents=True)
        (profile / "extensions" / "klass-zen@local.xpi").write_bytes(b"klass-zen")
        ti.zen_processes = lambda: []
        ti.apply_zen("off", {}, active=(176, 114, 0), inactive=(112, 86, 37),
                     light=False, lightness=0)
        css_path = Path(os.environ["XDG_STATE_HOME"]) / "klass" / "zen-palette.css"
        css = css_path.read_text(encoding="utf-8") if css_path.is_file() else ""
        check("Zen opaque Tokamak CSS uses opaque Frost alpha (1.0)",
              "--klass-frost-tint:" in css and "1.000)" in css and "0.900)" not in css,
              css[-600:])
        ti.apply_zen("on", {}, active=(176, 114, 0), inactive=(112, 86, 37),
                     light=False, lightness=0)
        css_on = css_path.read_text(encoding="utf-8")
        check("Zen glass Tokamak CSS uses translucent Frost alpha (0.9)",
              "0.900)" in css_on, css_on[-600:])


def test_mono_index_hardlink(base):
    print("\n-- cached Klass-Mono index.theme not hardlinked --")
    kde = load_tool("sec_kde2", "theme-kde.py")
    root = base / "mono-index"
    template = root / "template"
    template.mkdir(parents=True)
    index = "[Icon Theme]\nName=Old Name\nFollowsColorScheme=false\n"
    (template / "index.theme").write_text(index, encoding="utf-8")
    marker = {
        "version": kde.KLASS_MONO_VERSION,
        "source": "char-white",
        "index_mtime_ns": 1,
        "index_size": 1,
        "icon_color": "255,0,0",
    }
    tmp = root / "built"
    kde._build_mono_from_template(template, marker, tmp, b"00ff00")
    check("template and built index.theme are different inodes",
          (template / "index.theme").stat().st_ino != (tmp / "index.theme").stat().st_ino)
    kde._write_mono_metadata(tmp, marker)
    check("writing built metadata does not mutate cached template",
          (template / "index.theme").read_text(encoding="utf-8") == index)
    check("built metadata rewritten",
          "Name=Klass Mono" in (tmp / "index.theme").read_text(encoding="utf-8")
          and "FollowsColorScheme=true" in (tmp / "index.theme").read_text(encoding="utf-8"))


def test_gtk_sanitizer():
    print("\n-- GTK base CSS sanitizer --")
    tg = load_tool("sec_tg3", "theme-gtk.py")
    css = '''
@define-color good #112233;
@define-color evil url(assets/x.png);
@define-color escaped \\75rl(assets/x.png);
button {
  padding: 4px 6px;
  min-height: 24px;
  background-image: \\75rl("assets/x.png");
  color: red;
}
entry {
  margin: 1px;
  font-family: "A; B";
  content: "x; background: url(y)";
  padding: url(assets/x.png);
  width: calc(100% - 2px);
  foo: unknownfunc(1);
}
'''
    out = tg.sanitize_base_css(css)
    check("sanitizer keeps safe structural declarations",
          "padding: 4px 6px;" in out and "min-height: 24px;" in out
          and "margin: 1px;" in out, out)
    check("sanitizer keeps quoted semicolon inside single declaration",
          'font-family: "A; B";' in out, out)
    check("sanitizer drops escaped url and visual properties",
          "75rl" not in out and "url" not in out.lower() and "background" not in out.lower()
          and "color: red" not in out, out)
    check("sanitizer validates @define-color values",
          "@define-color good #112233;" in out and "evil" not in out, out)
    check("sanitizer drops unknown functions/properties", "unknownfunc" not in out
          and "content:" not in out and "width:" not in out, out)


def test_color_scheme_traversal(base):
    print("\n-- theme-kde _color_scheme_file traversal --")
    kde = load_tool("sec_kde3", "theme-kde.py")
    root = base / "cs-trav"
    with temp_env(root):
        schemes = Path(os.environ["XDG_DATA_HOME"]) / "color-schemes"
        schemes.mkdir(parents=True)
        (schemes / "klass.colors").write_text("[General]\n", encoding="utf-8")
        outside = root / "outside.colors"
        outside.write_text("[General]\n", encoding="utf-8")
        check("valid scheme resolves", kde._color_scheme_file("klass") == schemes / "klass.colors")
        for bad in ("../outside", str(outside), "../../outside", "sub/klass", "..", ".", ""):
            check("rejects scheme path %r" % bad, kde._color_scheme_file(bad) is None)


def test_numeric_nonfinite(base):
    print("\n-- non-finite numeric inputs --")
    cs = load_tool("sec_cs3", "theme-colorscheme.py")
    tk = load_tool("sec_tk3", "theme-kitty.py")
    kde = load_tool("sec_kde4", "theme-kde.py")
    ti = load_tool("sec_ti4", "theme-integrate.py")
    tg = load_tool("sec_tg4", "theme-gtk.py")
    check("colorscheme lightness inf/nan fall back",
          cs.resolve_lightness(False, float("inf")) == 0
          and cs.resolve_lightness(True, float("nan")) == 100)
    check("kitty parse_rgb rejects non-finite",
          tk.parse_rgb((float("inf"), 0, 0), (1, 2, 3)) == (1, 2, 3)
          and tk.parse_rgb("nan,0,0", (1, 2, 3)) == (1, 2, 3))
    check("kitty resolve_lightness rejects non-finite",
          tk.resolve_lightness(float("inf")) == 0 and tk.resolve_lightness(float("nan")) == 0)
    check("kde resolve_lightness/parse rejects non-finite",
          kde.resolve_lightness(False, float("inf"), "dark") == 0
          and kde._parse_mode_lightness("inf") == 0
          and kde._rgba_components("inf,0,0") is None)
    check("integrate resolve_lightness rejects non-finite",
          ti.resolve_lightness(False, float("inf")) == 0)
    check("gtk parse_rgb/build_palette reject non-finite",
          tg.parse_rgb((float("inf"), 0, 0), (1, 2, 3)) == (1, 2, 3)
          and tg.build_palette((10, 20, 30), lightness=float("inf"))["_meta"]["lightness"] == 0.0)

    root = base / "nonfinite"
    with temp_env(root) as env:
        bad_cli = [
            (TOOLS / "theme-desktoptheme.py", ["--interval", "nan"]),
            (TOOLS / "theme-desktoptheme.py", ["--radius", "inf"]),
            (TOOLS / "theme-colorscheme.py", ["opaque", "--base", str(REPO / "darkly-fork/colors/klass.colors"),
                                               "--output", str(root / "x.colors"), "--lightness", "nan"]),
            (TOOLS / "theme-kitty.py", ["--glass", "off", "--active", "1,2,3", "--lightness", "inf"]),
            (TOOLS / "theme-kde.py", ["--glass", "on", "--active", "1,2,3", "--lightness", "nan", "--no-notify"]),
            (TOOLS / "theme-gtk.py", ["--glass", "off", "--active", "1,2,3", "--lightness", "inf", "--no-gsettings"]),
        ]
        for tool, args in bad_cli:
            res = run(env, tool, *args)
            check("%s rejects non-finite CLI arg" % tool.name, res.returncode != 0, res.stderr)

    # malformed s2udio config desaturate huge number does not crash
    root2 = base / "s2-info"
    with temp_env(root2):
        s2 = Path(os.environ["XDG_CONFIG_HOME"]) / "s2udio"
        s2.mkdir(parents=True)
        (s2 / "config.ron").write_text(
            "Config(theme: \"default\", auto_theme: (source: Auto, desaturate: %s,))\n"
            % ("9" * 400), encoding="utf-8")
        info = tk.read_s2udio_info(s2udio_dir=str(s2))
        check("s2udio info handles overflowing desaturate", info.get("desaturate") == 0.4, info.get("desaturate"))


def test_non_utf8(base):
    print("\n-- non-UTF-8 config files --")
    tk = load_tool("sec_tk4", "theme-kitty.py")
    ti = load_tool("sec_ti5", "theme-integrate.py")
    root = base / "nonutf"
    with temp_env(root):
        cfg = Path(os.environ["XDG_CONFIG_HOME"]) / "kitty"
        cfg.mkdir(parents=True)
        conf = cfg / "kitty.conf"
        raw = b"font_family mono\n# comment \xff\xfe\n"
        conf.write_bytes(raw)
        changed = tk.apply_kitty_integration("off", (176, 114, 0), (112, 86, 37), 50,
                                             config_dir=str(cfg))
        content = conf.read_bytes()
        check("kitty applies on non-UTF-8 config", changed.get(str(conf)) is True, changed)
        check("kitty preserves non-UTF-8 bytes", raw in content and b"# BEGIN KLASS GLASS" in content)

        cfg_file = root / "config" / "darklyrc"
        cfg_file.parent.mkdir(parents=True, exist_ok=True)
        cfg_file.write_bytes(raw)
        lines = ti.read_lines(cfg_file)
        text = ti.read_text(cfg_file)
        check("integrate read_lines tolerates non-UTF-8", bool(lines) and "\ufffd" not in "".join(lines))
        check("integrate read_text tolerates non-UTF-8", isinstance(text, str) and "\n" in text)
        ti.write_text_if_changed(cfg_file, "ok\n")
        check("integrate can replace non-UTF-8 config", cfg_file.read_text(encoding="utf-8") == "ok\n")


def test_yapfast_malformed(base):
    print("\n-- Yapfast malformed persisted colours --")
    ti = load_tool("sec_ti6", "theme-integrate.py")
    root = base / "yapfast-bad"
    with temp_env(root):
        layout = {
            "theme": "custom:user",
            "see_through": {"amount": 50},
            "custom_themes": [
                {"id": "custom:user", "name": "User", "base": "yap", "dark": True,
                 "colours": {"panel": "#101010"}},
                {"id": "custom:1", "name": "Klass", "base": "yap", "dark": True,
                 "folder": "themes/klass/klass", "colours": "not-a-dict"},
            ],
        }
        after, _changes = ti.yapfast_transform(layout, "off", (176, 114, 0), {})
        check("Yapfast transform survives non-dict colours", isinstance(after, dict), after)
        check("Yapfast repaired colours dict",
              isinstance(next(t for t in after["custom_themes"] if t.get("name") == "Klass")["colours"], dict))
        theme = ti._yapfast_finalize_palette({"colours": "bad"}, (176, 114, 0))
        check("Yapfast finalize survives non-dict colours", isinstance(theme.get("colours"), dict), theme)


def test_palette_cache(base):
    print("\n-- theme-palette cache key and method validation --")
    try:
        from PIL import Image
    except Exception:
        print("skip theme-palette cache test (PIL unavailable)")
        return
    root = base / "palette"
    root.mkdir(parents=True, exist_ok=True)
    img_path = root / "wall.bmp"
    Image.new("RGB", (20, 20), (200, 40, 40)).save(img_path, format="BMP")
    env = dict(os.environ)
    env["HOME"] = str(root / "home")
    env["XDG_CACHE_HOME"] = str(root / "cache")
    env["XDG_DATA_HOME"] = str(root / "data")
    Path(env["HOME"]).mkdir(parents=True, exist_ok=True)
    Path(env["XDG_CACHE_HOME"]).mkdir(parents=True, exist_ok=True)
    res1 = run(env, TOOLS / "theme-palette.py", img_path, "average")
    check("palette first extraction succeeds", res1.returncode == 0, res1.stderr)
    colour1 = res1.stdout.strip()
    old_stat = img_path.stat()
    Image.new("RGB", (20, 20), (40, 40, 200)).save(img_path, format="BMP")
    os.utime(img_path, ns=(old_stat.st_atime_ns, old_stat.st_mtime_ns))
    res2 = run(env, TOOLS / "theme-palette.py", img_path, "average")
    check("palette content change with same mtime/size is not stale",
          res2.returncode == 0 and res2.stdout.strip() != colour1,
          (colour1, res2.stdout.strip(), old_stat.st_size, img_path.stat().st_size))
    res_bad = run(env, TOOLS / "theme-palette.py", img_path, "bad\tmethod\n")
    check("palette rejects undocumented method", res_bad.returncode != 0)
    cache = Path(env["XDG_CACHE_HOME"]) / "klass" / "theme-palette-cache.txt"
    try:
        data = json.loads(cache.read_text(encoding="utf-8"))
        check("palette cache is JSON and uncorrupted", data.get("version") == 2
              and isinstance(data.get("entries"), list), data)
    except Exception as exc:
        check("palette cache is JSON and uncorrupted", False, exc)


def main():
    with tempfile.TemporaryDirectory(prefix="klass-theme-security-") as tmp:
        base = Path(tmp)
        test_desktoptheme_traversal(base)
        test_effective_injection(base)
        test_symlink_writers(base)
        test_predictable_temp(base)
        test_gtk_restore_dry_run(base)
        test_kitty_s2udio_containment(base)
        test_state_containment_kde(base)
        test_state_containment_gtk(base)
        test_i18n_placeholder(base)
        test_zen_glass_flag(base)
        test_mono_index_hardlink(base)
        test_gtk_sanitizer()
        test_color_scheme_traversal(base)
        test_numeric_nonfinite(base)
        test_non_utf8(base)
        test_yapfast_malformed(base)
        test_palette_cache(base)
    if FAILS:
        print("\n%d failure(s): %s" % (len(FAILS), ", ".join(FAILS)))
        return 1
    print("\nALL THEME-SECURITY TESTS PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
