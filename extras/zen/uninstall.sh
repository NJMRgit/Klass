#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
HELPER="$ROOT/tools/install_helper.py"
PROFILE="${1:-$(python3 "$HELPER" profile)}"

rm -f "$PROFILE/extensions/klass-zen@local.xpi"
python3 "$HELPER" undo-profile "$PROFILE"
if command -v systemctl >/dev/null 2>&1 && systemctl --user list-units >/dev/null 2>&1; then
  systemctl --user disable --now klass-zen-extension-watch.path >/dev/null 2>&1 || true
  systemctl --user daemon-reload >/dev/null 2>&1 || true
fi
python3 "$HELPER" uninstall-watch
python3 "$HELPER" unpatch-extensions "$PROFILE"
python3 "$HELPER" unregister-host
echo "Removed Klass Zen from $PROFILE. Restart Zen to finish."
