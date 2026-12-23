#!/usr/bin/env python3
"""Installation helpers for the Klass Zen extension."""
import argparse
import configparser
import json
import os
import re
import shutil
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
EXT_ID = "klass-zen@local"
HOST_NAME = "zen_klass"
BEGIN_UC = "/* BEGIN KLASS ZEN EXTENSION */"
END_UC = "/* END KLASS ZEN EXTENSION */"
BEGIN_UJS = "// BEGIN KLASS ZEN EXTENSION"
END_UJS = "// END KLASS ZEN EXTENSION"

USER_JS_PREFS = [
    ("toolkit.legacyUserProfileCustomizations.stylesheets", "true"),
    ("zen.widget.linux.transparency", "true"),
    ("browser.tabs.allow_transparent_browser", "true"),
    ("zen.theme.content-element-separation", "0"),
    ("xpinstall.signatures.required", "false"),
    ("extensions.autoDisableScopes", "0"),
]


def zen_base():
    return Path(os.environ.get("XDG_CONFIG_HOME") or (Path.home() / ".config")) / "zen"


def candidate_profiles():
    base = zen_base()
    profiles = []
    ini = base / "profiles.ini"
    if ini.exists():
        parser = configparser.ConfigParser(interpolation=None)
        try:
            parser.read(ini, encoding="utf-8")
            for section in parser.sections():
                if not section.lower().startswith("profile"):
                    continue
                raw = parser.get(section, "Path", fallback="").strip()
                if not raw:
                    continue
                relative = parser.get(section, "IsRelative", fallback="1").strip() != "0"
                path = base / raw if relative else Path(raw)
                path = path.expanduser()
                if path not in profiles:
                    profiles.append(path)
        except Exception:
            pass
    if base.exists():
        for prefs in base.glob("*/prefs.js"):
            path = prefs.parent
            if path not in profiles:
                profiles.append(path)
    return [p for p in profiles if (p / "prefs.js").exists()]


def zen_pids():
    pids = set()
    proc = Path("/proc")
    if not proc.exists():
        return pids
    for entry in proc.iterdir():
        if not entry.name.isdigit():
            continue
        try:
            comm = (entry / "comm").read_text().strip()
        except Exception:
            continue
        if comm in ("zen-bin", "zen"):
            pids.add(int(entry.name))
    return pids


def active_profile(profiles):
    pids = zen_pids()
    if not pids:
        return None
    for profile in profiles:
        try:
            target = os.readlink(profile / "lock")
        except OSError:
            continue
        match = re.search(r":\+(\d+)$", target)
        if match and int(match.group(1)) in pids:
            return profile
    return None


def select_profile(explicit=None):
    if explicit:
        path = Path(explicit).expanduser().resolve()
        if not (path / "prefs.js").exists():
            raise SystemExit("not a Zen profile (missing prefs.js): %s" % path)
        return path
    profiles = candidate_profiles()
    if not profiles:
        raise SystemExit("no Zen profile with prefs.js found under %s" % zen_base())
    active = active_profile(profiles)
    if active is not None:
        return active
    for profile in profiles:
        if (profile / "zen-themes.json").exists() or (profile / "chrome" / "zen-themes.css").exists():
            return profile
    return profiles[0]


def package_extension(out_path):
    out_path = Path(out_path)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    files = [
        ROOT / "manifest.json",
        ROOT / "background.js",
        ROOT / "content.js",
        ROOT / "options.html",
        ROOT / "options.css",
        ROOT / "options.js",
    ]
    files.extend(sorted((ROOT / "icons").glob("*.png")))
    with zipfile.ZipFile(out_path, "w", zipfile.ZIP_DEFLATED) as archive:
        for path in files:
            archive.write(path, path.relative_to(ROOT))
    return out_path


def set_block(path, begin, end, body_lines):
    path.parent.mkdir(parents=True, exist_ok=True)
    lines = []
    if path.exists():
        lines = path.read_text(encoding="utf-8").splitlines()
    block = [begin, *body_lines, end]
    out = []
    replaced = False
    i = 0
    while i < len(lines):
        if lines[i].strip() == begin:
            out.extend(block)
            replaced = True
            i += 1
            while i < len(lines) and lines[i].strip() != end:
                i += 1
            if i < len(lines):
                i += 1
            continue
        out.append(lines[i])
        i += 1
    if not replaced:
        if out and out[-1].strip() != "":
            out.append("")
        out.extend(block)
    path.write_text("\n".join(out) + "\n", encoding="utf-8")


def remove_block(path, begin, end):
    if not path.exists():
        return False
    lines = path.read_text(encoding="utf-8").splitlines()
    out = []
    removed = False
    i = 0
    while i < len(lines):
        if lines[i].strip() == begin:
            removed = True
            i += 1
            while i < len(lines) and lines[i].strip() != end:
                i += 1
            if i < len(lines):
                i += 1
            continue
        out.append(lines[i])
        i += 1
    if removed:
        text = "\n".join(out).rstrip("\n")
        path.write_text((text + "\n") if text else "", encoding="utf-8")
    return removed


def apply_profile(profile):
    profile = Path(profile)
    chrome_css = profile / "chrome" / "userChrome.css"
    template = (ROOT / "userChrome.css").read_text(encoding="utf-8")
    body = []
    inside = False
    for line in template.splitlines():
        stripped = line.strip()
        if stripped == BEGIN_UC:
            inside = True
            continue
        if stripped == END_UC:
            inside = False
            continue
        if inside:
            body.append(line)
    set_block(chrome_css, BEGIN_UC, END_UC, body)

    user_js_lines = [
        'user_pref("%s", %s);' % (key, value) for key, value in USER_JS_PREFS
    ]
    set_block(profile / "user.js", BEGIN_UJS, END_UJS, user_js_lines)


def undo_profile(profile):
    profile = Path(profile)
    remove_block(profile / "chrome" / "userChrome.css", BEGIN_UC, END_UC)
    remove_block(profile / "user.js", BEGIN_UJS, END_UJS)


def find_built_host():
    """Return the compiled Rust host (if built) so it can replace the Python bridge."""
    candidates = []
    override = os.environ.get("KLASS_ZEN_HOST", "")
    if override:
        candidates.append(Path(override))
    candidates.extend((
        ROOT / "native" / "target" / "release" / "zen_klass_host",
        ROOT / "native" / "zen_klass_host",
    ))
    return next((path for path in candidates if path.is_file()), None)


def register_host():
    host_dir = Path.home() / ".local" / "lib" / "zen-klass"
    host_dir.mkdir(parents=True, exist_ok=True)
    built = find_built_host()
    if built is not None:
        host_path = host_dir / "zen_klass_host"
        staged = host_dir / ".zen_klass_host.tmp"
        shutil.copy2(built, staged)
        staged.chmod(0o755)
        os.replace(staged, host_path)
        old = host_dir / "zen_klass_host.py"
    else:
        host_path = host_dir / "zen_klass_host.py"
        staged = host_dir / ".zen_klass_host.py.tmp"
        shutil.copy2(ROOT / "native" / "zen_klass_host.py", staged)
        staged.chmod(0o755)
        os.replace(staged, host_path)
        old = host_dir / "zen_klass_host"
    try:
        old.unlink()
    except OSError:
        pass

    manifest_dir = Path.home() / ".mozilla" / "native-messaging-hosts"
    manifest_dir.mkdir(parents=True, exist_ok=True)
    manifest = {
        "name": HOST_NAME,
        "description": "Klass Zen theme and transparency bridge",
        "path": str(host_path),
        "type": "stdio",
        "allowed_extensions": [EXT_ID],
    }
    (manifest_dir / (HOST_NAME + ".json")).write_text(
        json.dumps(manifest, indent=2) + "\n", encoding="utf-8"
    )
    return host_path


def unregister_host():
    manifest = Path.home() / ".mozilla" / "native-messaging-hosts" / (HOST_NAME + ".json")
    try:
        manifest.unlink()
    except OSError:
        pass
    for candidate in (
        Path.home() / ".local" / "lib" / "zen-klass" / "zen_klass_host",
        Path.home() / ".local" / "lib" / "zen-klass" / "zen_klass_host.py",
    ):
        try:
            candidate.unlink()
        except OSError:
            pass


def main():
    parser = argparse.ArgumentParser()
    sub = parser.add_subparsers(dest="command", required=True)

    sub.add_parser("profile")
    p_package = sub.add_parser("package")
    p_package.add_argument("out")
    p_apply = sub.add_parser("apply-profile")
    p_apply.add_argument("profile")
    p_undo = sub.add_parser("undo-profile")
    p_undo.add_argument("profile")
    sub.add_parser("register-host")
    sub.add_parser("unregister-host")

    args = parser.parse_args()
    if args.command == "profile":
        print(select_profile())
    elif args.command == "package":
        print(package_extension(args.out))
    elif args.command == "apply-profile":
        apply_profile(args.profile)
    elif args.command == "undo-profile":
        undo_profile(args.profile)
    elif args.command == "register-host":
        print(register_host())
    elif args.command == "unregister-host":
        unregister_host()


if __name__ == "__main__":
    main()
