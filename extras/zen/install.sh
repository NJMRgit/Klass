#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
HELPER="$ROOT/tools/install_helper.py"

if ! command -v python3 >/dev/null 2>&1; then
  echo "python3 is required" >&2
  exit 1
fi

PROFILE="${1:-$(python3 "$HELPER" profile)}"
if [ ! -f "$PROFILE/prefs.js" ]; then
  echo "Not a Zen profile: $PROFILE" >&2
  exit 1
fi

echo "Zen profile: $PROFILE"
XPI="$ROOT/dist/klass-zen@local.xpi"
python3 "$HELPER" package "$XPI" >/dev/null
mkdir -p "$PROFILE/extensions"
cp "$XPI" "$PROFILE/extensions/klass-zen@local.xpi"
echo "Installed extension -> $PROFILE/extensions/klass-zen@local.xpi"

python3 "$HELPER" apply-profile "$PROFILE"
echo "Updated userChrome.css and user.js in profile"

python3 "$HELPER" register-host
echo "Registered native host zen_klass -> $HOME/.local/lib/zen-klass/zen_klass_host.py"

if pgrep -x zen-bin >/dev/null 2>&1 || pgrep -x zen >/dev/null 2>&1; then
  echo
  echo "Zen is running. Restart Zen to load the extension and userChrome.css."
  echo "If the extension is not active after the first restart, restart Zen once more"
  echo "(Firefox registers a newly side-loaded profile extension before starting it)."
  echo "After that: click the toolbar icon or press Alt+Shift+T to toggle transparency."
fi
