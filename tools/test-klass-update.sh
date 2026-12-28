#!/bin/sh
# Isolated tests for tools/klass-update: missing/invalid digest aborts before unpacking or running anything,
# checksum mismatch aborts, busy interactive lock fails clearly, and status --json escapes control characters.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/.." && pwd)
tool=$here/klass-update
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT

export HOME="$tmp/home"
export XDG_DATA_HOME="$tmp/data"
export XDG_CACHE_HOME="$tmp/cache"
export XDG_STATE_HOME="$tmp/state"
export XDG_RUNTIME_DIR="$tmp/run"
mkdir -p "$HOME" "$XDG_DATA_HOME" "$XDG_CACHE_HOME" "$XDG_STATE_HOME" "$XDG_RUNTIME_DIR"
chmod 700 "$XDG_RUNTIME_DIR"

fail=0
ok=0
check() { # description command...
    desc=$1; shift
    if "$@" >/dev/null 2>&1; then ok=$((ok + 1)); echo "ok   $desc"; else fail=$((fail + 1)); echo "FAIL $desc"; fi
}

# mock curl: file:// URLs go through real curl; downloads write a harmless archive and record that they ran
mkdir -p "$tmp/mockbin"
cat >"$tmp/mockbin/curl" <<'SH'
#!/bin/sh
out=
url=
prev=
for a in "$@"; do
    if [ "$prev" = -o ]; then out=$a; fi
    case $a in file://*|https://*) url=$a ;; esac
    prev=$a
done
case $url in
    file://*) exec /usr/bin/curl "$@" ;;
    *)
        [ -n "$out" ] || exit 22
        mkdir -p "$MOCK_DOWNLOAD_DIR"
        : >"$MOCK_DOWNLOAD_DIR/downloaded"
        cp "$MOCK_ARCHIVE" "$out"
        ;;
esac
SH
chmod +x "$tmp/mockbin/curl"
mkdir -p "$tmp/archive/klass_test"
cat > "$tmp/archive/klass_test/install.sh" <<'SH'
#!/bin/sh
: >"$MOCK_INSTALL_MARKER"
exit 0
SH
chmod +x "$tmp/archive/klass_test/install.sh"
tar -czf "$tmp/klass_test.tar.gz" -C "$tmp/archive" klass_test

# a release with an asset but no sha256 digest
cat > "$tmp/release-nodigest.json" <<'JSON'
{"tag_name":"v9.9.9","assets":[{"name":"klass_9_9_9.tar.gz","browser_download_url":"https://github.com/NJMRgit/klass/releases/download/v9.9.9/klass_9_9_9.tar.gz"}]}
JSON
export MOCK_DOWNLOAD_DIR="$tmp/downloads" MOCK_ARCHIVE="$tmp/klass_test.tar.gz" MOCK_INSTALL_MARKER="$tmp/installed"
mkdir -p "$MOCK_DOWNLOAD_DIR"
set +e
PATH="$tmp/mockbin:/usr/bin:/bin" KLASS_UPDATE_API="file://$tmp/release-nodigest.json" \
    sh "$tool" -y install >"$tmp/out" 2>"$tmp/err"
rc=$?
set -e
check "missing digest: install exits non-zero" test "$rc" -ne 0
check "missing digest: nothing downloaded" test ! -e "$MOCK_DOWNLOAD_DIR/downloaded"
check "missing digest: no install.sh executed" test ! -e "$MOCK_INSTALL_MARKER"
check "missing digest: last-check not written" test ! -e "$XDG_DATA_HOME/klass/last-check"

# a release with a well-formed but wrong digest
cat > "$tmp/release-badsum.json" <<'JSON'
{"tag_name":"v9.9.9","assets":[{"name":"klass_9_9_9.tar.gz","browser_download_url":"https://github.com/NJMRgit/klass/releases/download/v9.9.9/klass_9_9_9.tar.gz","digest":"sha256:0000000000000000000000000000000000000000000000000000000000000000"}]}
JSON
set +e
PATH="$tmp/mockbin:/usr/bin:/bin" KLASS_UPDATE_API="file://$tmp/release-badsum.json" \
    sh "$tool" -y install >"$tmp/out" 2>"$tmp/err2"
rc=$?
set -e
check "wrong digest: install exits non-zero" test "$rc" -ne 0
check "wrong digest: download happened, install.sh did not run" sh -c '[ -e "$1" ] && [ ! -e "$2" ]' - "$MOCK_DOWNLOAD_DIR/downloaded" "$MOCK_INSTALL_MARKER"

# non-GitHub URL is refused even with a valid digest
cat > "$tmp/release-badurl.json" <<'JSON'
{"tag_name":"v9.9.9","assets":[{"name":"klass_9_9_9.tar.gz","browser_download_url":"https://example.com/klass_9_9_9.tar.gz","digest":"sha256:0000000000000000000000000000000000000000000000000000000000000000"}]}
JSON
set +e
PATH="$tmp/mockbin:/usr/bin:/bin" KLASS_UPDATE_API="file://$tmp/release-badurl.json" \
    sh "$tool" -y install >/dev/null 2>&1
rc=$?
set -e
check "unexpected download host: refused" test "$rc" -ne 0

# status --json escapes newlines and other control characters in state files
mkdir -p "$XDG_DATA_HOME/klass"
printf '1.0\n"line"\t\r\001\n' >"$XDG_DATA_HOME/klass/latest"
sh "$tool" status --json >"$tmp/status.json"
check "status --json stays valid JSON with control characters" python3 -m json.tool "$tmp/status.json"
check "status --json keeps the newline inside the string" python3 -c 'import json,sys; d=json.load(open(sys.argv[1])); assert "\n" in d["latest"] and "\"" in d["latest"]' "$tmp/status.json"
check "status -q --json still prints JSON" sh -c '[ "$(sh "$1" -q status --json | python3 -c "import json,sys; json.load(sys.stdin)")" = "" ]' sh "$tool"

# busy lock: interactive command fails non-zero (mock flock always reports busy)
cat >"$tmp/mockbin/flock" <<'SH'
#!/bin/sh
exit 1
SH
chmod +x "$tmp/mockbin/flock"
set +e
PATH="$tmp/mockbin:/usr/bin:/bin" sh "$tool" install >"$tmp/out3" 2>"$tmp/err3"
rc=$?
set -e
check "busy lock: interactive install exits non-zero" test "$rc" -ne 0
check "busy lock: error message mentions lock" sh -c 'grep -qi lock "$1"' sh "$tmp/err3"
set +e
PATH="$tmp/mockbin:/usr/bin:/bin" KLASS_UPDATE_BG=1 sh "$tool" check >"$tmp/out4" 2>"$tmp/err4"
rc=$?
set -e
check "busy lock: background scheduled run exits 0" test "$rc" -eq 0

rm -f "$tmp/mockbin/flock"
echo "klass-update tests: $ok passed, $fail failed"
[ "$fail" -eq 0 ]
