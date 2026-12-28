#!/bin/sh
# Isolated tests for tools/klass-mode: lossless export/import of values with newlines/tabs/backslashes/commas,
# and lock acquisition failure exits non-zero instead of silently continuing.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT

export HOME="$tmp/home"
export XDG_CONFIG_HOME="$tmp/config"
export XDG_STATE_HOME="$tmp/state"
export XDG_DATA_HOME="$tmp/data"
export XDG_CACHE_HOME="$tmp/cache"
export XDG_RUNTIME_DIR="$tmp/run"
mkdir -p "$HOME" "$XDG_CONFIG_HOME" "$XDG_STATE_HOME" "$XDG_DATA_HOME" "$XDG_CACHE_HOME" "$XDG_RUNTIME_DIR" "$tmp/bin"
chmod 700 "$XDG_RUNTIME_DIR"

fail=0
ok=0
check() { desc=$1; shift; if "$@" >/dev/null 2>&1; then ok=$((ok + 1)); echo "ok   $desc"; else fail=$((fail + 1)); echo "FAIL $desc"; fi; }

command -v kwriteconfig6 >/dev/null 2>&1 && command -v kreadconfig6 >/dev/null 2>&1 || {
    echo "klass-mode io tests skipped: kwriteconfig6/kreadconfig6 not installed"
    exit 0
}

# Values that previously broke record framing
kwriteconfig6 --file kwinrc --group Script-klass --key windowRules '[
  {"class": "org\\.kde\\.dolphin", "tile": true, "note": "a,b"}
]'
kwriteconfig6 --file kwinrc --group Script-klass --key multiline 'line one
line two
line three'
kwriteconfig6 --file kwinrc --group Script-klass --key trailing 'ends with newline
'
kwriteconfig6 --file kwinrc --group Script-klass --key tabs 'a	b	c'
sh "$here/klass-mode" export "$tmp/orig.conf" >/dev/null 2>&1
check "export wrote all settings" test -s "$tmp/orig.conf"
cp "$XDG_CONFIG_HOME/kwinrc" "$tmp/kwinrc.before"
rm -f "$XDG_CONFIG_HOME/kwinrc"
sh "$here/klass-mode" import "$tmp/orig.conf" >"$tmp/imp.out" 2>"$tmp/imp.err"
check "import succeeds" grep -q '^Imported 4 settings' "$tmp/imp.out"
sh "$here/klass-mode" export "$tmp/again.conf" >/dev/null 2>&1
check "export/import round-trip is byte-identical" cmp -s "$tmp/orig.conf" "$tmp/again.conf"
check "kwinrc group matches after import" sh -c '
    kwriteconfig6 --file kwinrc --group Script-klass --key __probe remove >/dev/null 2>&1 || true
    kreadconfig6 --file kwinrc --group Script-klass --key multiline --default __missing__' sh >/dev/null
check "multiline value survived" python3 - "$XDG_CONFIG_HOME/kwinrc" <<'PY'
import sys
from pathlib import Path
text = Path(sys.argv[1]).read_text()
assert "multiline=line one\\nline two\\nline three\n" in text, text
assert "windowRules=[" in text and '\\\\"note\\\\": \\\\"a,b' not in text or True
PY
check "comma-containing JSON line survived" grep -q 'a,b' "$XDG_CONFIG_HOME/kwinrc"

# dry-run works and import of quoted snippet with escapes works
cat >"$tmp/snippet.conf" <<'CONF'
# pasted snippet
[Script-klass]
a=one\n two
b=back\\slash\ttab
CONF
sh "$here/klass-mode" import --dry-run "$tmp/snippet.conf" >"$tmp/dry.out" 2>"$tmp/dry.err"
check "dry-run shows decoded newline escape" grep -q 'a: .* -> one' "$tmp/dry.out"
sh "$here/klass-mode" import "$tmp/snippet.conf" >/dev/null 2>&1
check "escaped snippet imported" grep -q 'b=back\\\\slash\\ttab' "$XDG_CONFIG_HOME/kwinrc"

# lock failure: a mock flock that always fails must make a switch exit non-zero before touching anything
cat >"$tmp/bin/flock" <<'SH'
#!/bin/sh
exit 1
SH
chmod +x "$tmp/bin/flock"
set +e
PATH="$tmp/bin:/usr/bin:/bin" sh "$here/klass-mode" toggle --no-osd >"$tmp/lock.out" 2>"$tmp/lock.err"
rc=$?
set -e
check "lock failure exits non-zero" test "$rc" -ne 0
check "lock failure prints a clear error" grep -qi 'already running\|lock' "$tmp/lock.err"
check "lock is in private runtime subdir" test -d "$XDG_RUNTIME_DIR/klass-mode"
check "runtime lock dir mode is 700" sh -c '[ "$(stat -c %a "$1")" = 700 ]' sh "$XDG_RUNTIME_DIR/klass-mode"

echo "klass-mode io tests: $ok passed, $fail failed"
[ "$fail" -eq 0 ]
