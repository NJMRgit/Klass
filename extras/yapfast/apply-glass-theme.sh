#!/usr/bin/env bash
# Enable the optional Klass theme in an existing Yapfast profile.
# Close Yapfast first: it writes layout.json when it exits, which would undo this.
set -euo pipefail
cd "$(dirname "$0")"

DATA="${XDG_DATA_HOME:-$HOME/.local/share}"
LAYOUT="$DATA/yapfast/layout.json"
THEME="$PWD/glass-theme.json"

if [ ! -f "$THEME" ]; then
    echo "apply-glass-theme.sh: glass-theme.json not found beside this script." >&2
    exit 1
fi
if pgrep -x yapfast >/dev/null 2>&1; then
    echo "apply-glass-theme.sh: close Yapfast first; it writes layout.json when it exits." >&2
    exit 1
fi

mkdir -p "$DATA/yapfast"
if [ ! -f "$LAYOUT" ]; then
    cp "$THEME" "$LAYOUT"
    echo "Klass theme and its see-through window set in $LAYOUT (new profile)."
    exit 0
fi

python3 - "$LAYOUT" "$THEME" <<'PY'
import json
import os
import stat
import sys
import tempfile

layout_path, theme_path = sys.argv[1], sys.argv[2]
with open(layout_path) as f:
    layout = json.load(f)
with open(theme_path) as f:
    wanted = json.load(f)
    glass = wanted["custom_themes"][0]

customs = layout.setdefault("custom_themes", [])
existing = next((t for t in customs if t.get("name") == "Klass"), None)
if existing is not None:
    glass["id"] = existing["id"]
    customs[customs.index(existing)] = glass
else:
    ids = {t.get("id") for t in customs}
    if glass["id"] in ids:
        n = 1
        while f"custom:{n}" in ids:
            n += 1
        glass["id"] = f"custom:{n}"
    customs.append(glass)

layout["theme"] = glass["id"]
layout["gpu_rendering"] = True
# The window's see-through settings: the grounds' alpha comes from the app now,
# so the theme's own colours stay solid and menus, cards and tooltips do too.
layout["see_through"] = wanted["see_through"]
payload = json.dumps(layout, separators=(",", ":"))
directory = os.path.dirname(os.path.abspath(layout_path))
mode = stat.S_IMODE(os.stat(layout_path).st_mode)
fd, tmp_path = tempfile.mkstemp(prefix=".layout.", suffix=".tmp", dir=directory)
try:
    with os.fdopen(fd, "w") as f:
        f.write(payload)
        f.flush()
        os.fsync(f.fileno())
    os.chmod(tmp_path, mode)
    os.replace(tmp_path, layout_path)
    try:
        dfd = os.open(directory, os.O_RDONLY)
        try:
            os.fsync(dfd)
        finally:
            os.close(dfd)
    except OSError:
        pass
except BaseException:
    try:
        os.unlink(tmp_path)
    except OSError:
        pass
    raise
print(f"Klass theme and its see-through window set in {layout_path}.")
PY

echo "Restart Yapfast; Settings -> Appearance should show Klass selected and See-through on."
