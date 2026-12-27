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

python3 "$HELPER" patch-extensions "$PROFILE"
echo "Prepared Zen Internet bridge"

python3 "$HELPER" install-watch "$PROFILE" >/dev/null
if command -v systemctl >/dev/null 2>&1 && systemctl --user list-units >/dev/null 2>&1; then
  systemctl --user daemon-reload >/dev/null 2>&1 || true
  systemctl --user enable --now klass-zen-extension-watch.path >/dev/null 2>&1 || true
fi
echo "Installed extension update watcher"

# The Rust native-messaging host is tiny and stays at a couple of MB RSS while Zen is running.
# There are no crate dependencies, so building works offline; without a Rust toolchain the Python
# bridge is installed as a fallback.
zen_build="${XDG_CACHE_HOME:-$HOME/.cache}/klass-zen-build"
host_bin=""
if command -v cargo >/dev/null 2>&1 && cargo build --release --offline --quiet \
        --manifest-path "$ROOT/native/Cargo.toml" --target-dir "$zen_build"; then
    host_bin="$zen_build/release/zen_klass_host"
elif command -v rustc >/dev/null 2>&1; then
    mkdir -p "$zen_build"
    if rustc --edition 2021 -O "$ROOT/native/zen_klass_host.rs" -o "$zen_build/zen_klass_host"; then
        host_bin="$zen_build/zen_klass_host"
    fi
fi
if [ -n "$host_bin" ] && [ -x "$host_bin" ]; then
    host="$(KLASS_ZEN_HOST="$host_bin" python3 "$HELPER" register-host)"
else
    host="$(python3 "$HELPER" register-host)"
fi
echo "Registered native host zen_klass -> $host"

if pgrep -x zen-bin >/dev/null 2>&1 || pgrep -x zen >/dev/null 2>&1; then
  echo
  echo "Zen is running. Restart Zen to load the extension and userChrome.css."
  echo "If the extension is not active after the first restart, restart Zen once more"
  echo "(Firefox registers a newly side-loaded profile extension before starting it)."
  echo "After that: click the toolbar icon or press Alt+Shift+T to enable or disable Klass Zen."
fi
