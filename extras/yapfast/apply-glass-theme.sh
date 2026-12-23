#!/usr/bin/env bash
# Enable the optional Glass'd theme in an existing Yapfast profile.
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
    echo "Glass'd theme and its see-through window set in $LAYOUT (new profile)."
    exit 0
fi

python3 - "$LAYOUT" "$THEME" <<'PY'
import json
import sys

layout_path, theme_path = sys.argv[1], sys.argv[2]
with open(layout_path) as f:
    layout = json.load(f)
with open(theme_path) as f:
    wanted = json.load(f)
    glass = wanted["custom_themes"][0]

customs = layout.setdefault("custom_themes", [])
existing = next((t for t in customs if t.get("name") == "Glass'd"), None)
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
with open(layout_path, "w") as f:
    json.dump(layout, f, separators=(",", ":"))
print(f"Glass'd theme and its see-through window set in {layout_path}.")
PY

echo "Restart Yapfast; Settings -> Appearance should show Glass'd selected and See-through on."
