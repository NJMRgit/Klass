#!/bin/sh
# Isolated tests for tools/klass: private state schedule (never sourced/from /tmp), mode saved atomically with
# restrictive permissions, failing config writes exit non-zero without saving the mode, and fastfetch updates
# stay in the user's own config with no cwd tmp.json.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT

export HOME="$tmp/home"
export XDG_CONFIG_HOME="$tmp/config"
export XDG_STATE_HOME="$tmp/state"
export XDG_DATA_HOME="$tmp/data"
export XDG_CACHE_HOME="$tmp/cache"
mkdir -p "$HOME" "$XDG_CONFIG_HOME" "$XDG_STATE_HOME" "$XDG_DATA_HOME" "$XDG_CACHE_HOME" "$tmp/bin"
cp "$here/klass" "$tmp/klass"
chmod +x "$tmp/klass"

cat >"$tmp/bin/kwriteconfig6" <<'SH'
#!/bin/sh
[ "${FAIL_KWRITE:-0}" = 1 ] && exit 7
exit 0
SH
chmod +x "$tmp/bin/kwriteconfig6"

fail=0
ok=0
check() { desc=$1; shift; if "$@" >/dev/null 2>&1; then ok=$((ok + 1)); echo "ok   $desc"; else fail=$((fail + 1)); echo "FAIL $desc"; fi; }

# A legacy ~/.klass-schedule file with shell code must never be sourced
printf 'touch "%s/pwned"\n' "$tmp" >"$HOME/.klass-schedule"
PATH="$tmp/bin:/usr/bin:/bin" sh "$tmp/klass" morning >"$tmp/out1" 2>"$tmp/err1"
check "legacy ~/.klass-schedule is not sourced" test ! -e "$tmp/pwned"
check "mode saved in private state dir" sh -c '[ "$(cat "$1")" = "_MODE=morning" ]' sh "$XDG_STATE_HOME/klass/schedule"
check "state dir mode is 700" sh -c '[ "$(stat -c %a "$1")" = 700 ]' sh "$XDG_STATE_HOME/klass"
check "schedule file mode is 600" sh -c '[ "$(stat -c %a "$1")" = 600 ]' sh "$XDG_STATE_HOME/klass/schedule"
check "schedule not written in HOME" test ! -e "$HOME/.klass-schedule.new"

# XDG_STATE_HOME fallback under HOME when unset
rm -rf "$tmp/state" "$tmp/state2"
env -u XDG_STATE_HOME PATH="$tmp/bin:/usr/bin:/bin" HOME="$HOME" XDG_CONFIG_HOME="$XDG_CONFIG_HOME" XDG_DATA_HOME="$XDG_DATA_HOME" XDG_CACHE_HOME="$XDG_CACHE_HOME" \
    sh "$tmp/klass" noon >/dev/null 2>&1
check "default state location is ~/.local/state/klass/schedule" sh -c '[ "$(cat "$1")" = "_MODE=noon" ]' sh "$HOME/.local/state/klass/schedule"

# Failing config writes must fail the run and not overwrite the saved mode
set +e
FAIL_KWRITE=1 PATH="$tmp/bin:/usr/bin:/bin" sh "$tmp/klass" night >"$tmp/out2" 2>"$tmp/err2"
rc=$?
set -e
check "failed writes exit non-zero" test "$rc" -ne 0
check "failed writes keep previous mode marker" sh -c '[ "$(cat "$1")" = "_MODE=noon" ]' sh "$HOME/.local/state/klass/schedule"

# fastfetch: edit only the user's JSONC config, pass values safely, leave a cwd tmp.json alone
cp "$here/klass" "$tmp/klass-ff"
python3 - "$tmp/klass-ff" <<'PY'
import sys
from pathlib import Path
p = Path(sys.argv[1]); s = p.read_text()
s = s.replace('MORNING_FF_LOGO=""', 'MORNING_FF_LOGO="a \\"quoted\\" logo"', 1)
s = s.replace('MORNING_FF_LOGO_COLOR=""', 'MORNING_FF_LOGO_COLOR="#123456"', 1)
p.write_text(s)
PY
mkdir -p "$XDG_CONFIG_HOME/fastfetch"
cat >"$XDG_CONFIG_HOME/fastfetch/config.jsonc" <<'JSONC'
{
  // a URL-like string must survive comment stripping: https://example.com/logo
  "$schema": "https://example.com/schema.json",
  "logo": { "source": "", "color": { "1": "" } },
  /* block comment */
}
JSONC
printf 'keep me\n' >"$tmp/tmp.json"
(cd "$tmp" && PATH="$tmp/bin:/usr/bin:/bin" sh "$tmp/klass-ff" morning >/dev/null 2>&1)
check "cwd tmp.json is not touched" sh -c '[ "$(cat "$1")" = "keep me" ]' sh "$tmp/tmp.json"
check "fastfetch config updated as valid JSON" python3 - "$XDG_CONFIG_HOME/fastfetch/config.jsonc" <<'PY'
import json, sys
with open(sys.argv[1], encoding="utf-8") as f:
    d = json.load(f)
assert d["logo"]["source"] == 'a "quoted" logo', d
assert d["logo"]["color"] == {"1": "#123456"}, d
assert d["$schema"] == "https://example.com/schema.json", d
PY

echo "klass schedule tests: $ok passed, $fail failed"
[ "$fail" -eq 0 ]
