#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
HELPER="$ROOT/tools/install_helper.py"
PROFILE="${1:-$(python3 "$HELPER" profile)}"

rm -f "$PROFILE/extensions/klass-zen@local.xpi"
python3 "$HELPER" undo-profile "$PROFILE"
python3 "$HELPER" unregister-host
echo "Removed Klass Zen from $PROFILE. Restart Zen to finish."
