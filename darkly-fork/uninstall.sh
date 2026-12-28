#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=uninstall-common.sh
source "$SCRIPT_DIR/uninstall-common.sh"

if [ "$(id -u)" -ne 0 ]; then
    echo "[ERROR]: This script needs sudo/root access to remove system files." >&2
    exit 1
fi

darkly_remove_all_files

echo "Removed Dorkly/Darkly system files."
echo "If you installed the user-local fork with install-fork.sh, run:"
echo "    \"$SCRIPT_DIR/install-fork.sh\" --uninstall"
