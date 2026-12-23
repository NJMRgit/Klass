#!/usr/bin/env python3
"""Merge Klass appearance defaults and a mode's Advanced overrides into kwinrc.

Appearance (Glass and Outlines) is stored in klass-theme-defaults. A mode that
enables Advanced keeps only the settings it changed from those defaults in
klass-theme-overrides.json. This helper writes the merged values into kwinrc's
[Effect-blurplus] and [Round-Corners] groups before the theme script writes the
mode's own tint/outline/shadow colours.
"""
import json
import os
import subprocess
import sys
from pathlib import Path

GROUPS = ("Effect-blurplus", "Round-Corners")

# The selected mode's tint, outline and shadow colours belong to the theme
# script, which writes them itself right after this merge. Do not copy the
# Appearance defaults' copies of these keys into kwinrc first: the defaults may
# hold another mode's colours, and reloading effects in between visibly flashes
# that other theme before the chosen one is applied.
MODE_COLOR_KEYS = {
    "Effect-blurplus": {"TintColor"},
    "Round-Corners": {
        "ShadowColor",
        "InactiveShadowColor",
        "OutlineColor",
        "InactiveOutlineColor",
        "SecondOutlineColor",
        "InactiveSecondOutlineColor",
    },
}


def config_home():
    return Path(os.environ.get("XDG_CONFIG_HOME") or (Path.home() / ".config"))


def decode_kconfig(value):
    out = []
    i = 0
    while i < len(value):
        if value[i] == "\\" and i + 1 < len(value):
            nxt = value[i + 1]
            mapping = {"n": "\n", "t": "\t", "r": "\r", "\\": "\\", "s": " ", ",": ","}
            out.append(mapping.get(nxt, nxt))
            i += 2
        else:
            out.append(value[i])
            i += 1
    return "".join(out)


def parse_kconfig(path, wanted_groups):
    groups = {name: {} for name in wanted_groups}
    try:
        text = path.read_text(encoding="utf-8")
    except OSError:
        return groups
    current = None
    for raw in text.splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        if line.startswith("[") and line.endswith("]"):
            name = line[1:-1]
            current = groups.get(name)
            continue
        if current is None or "=" not in raw:
            continue
        key, value = raw.split("=", 1)
        current[key.strip()] = decode_kconfig(value)
    return groups


def format_value(value):
    if isinstance(value, bool):
        return "true" if value else "false"
    if isinstance(value, (int, float)):
        if isinstance(value, float) and value.is_integer():
            return str(int(value))
        return str(value)
    if isinstance(value, list):
        return ",".join(str(item) for item in value)
    return str(value)


def desired_groups(mode):
    home = config_home()
    defaults_path = home / "klass-theme-defaults"
    kwin_path = home / "kwinrc"
    current = parse_kconfig(kwin_path, GROUPS)
    if defaults_path.exists():
        defaults = parse_kconfig(defaults_path, GROUPS)
    else:
        defaults = current
    merged = {group: dict(defaults.get(group, {})) for group in GROUPS}
    if mode:
        try:
            data = json.loads((home / "klass-theme-overrides.json").read_text(encoding="utf-8"))
        except Exception:
            data = {}
        entry = data.get(mode.upper()) if isinstance(data, dict) else None
        if isinstance(entry, dict) and entry.get("advanced") is True:
            for group in GROUPS:
                overrides = entry.get(group)
                if isinstance(overrides, dict):
                    for key, value in overrides.items():
                        merged[group][str(key)] = format_value(value)
    for group in GROUPS:
        for key in MODE_COLOR_KEYS.get(group, ()):
            merged[group].pop(key, None)
    return merged, current


def write_group(group, desired, current):
    changed = 0
    for key, value in desired.items():
        if current.get(key) == value:
            continue
        args = ["kwriteconfig6", "--file", "kwinrc", "--group", group, "--key", key]
        if "\n" not in value and "\r" not in value and "\t" not in value:
            args.append(value)
        else:
            args.append(value)
        try:
            subprocess.run(args, check=False, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            changed += 1
        except Exception:
            pass
    return changed


def main():
    mode = sys.argv[1] if len(sys.argv) > 1 else ""
    if mode in ("auto", "smart"):
        mode = ""
        try:
            for line in (Path.home() / ".klass-schedule").read_text(encoding="utf-8").splitlines():
                if line.startswith("_MODE="):
                    mode = line.split("=", 1)[1].strip().strip('"')
                    break
        except OSError:
            mode = ""
    merged, current = desired_groups(mode)
    for group in GROUPS:
        write_group(group, merged.get(group, {}), current.get(group, {}))
    return 0


if __name__ == "__main__":
    sys.exit(main())
