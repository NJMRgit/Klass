#!/bin/sh
# Test of the translation lookup of klass-mode and klass-update (i18n): the first data folder that has klass.mo is used, not the
# first one with a locale/ folder. gettext is replaced by a function that prints the folder it was given.
# Run: sh tools/test-locale.sh
set -u
here=$(cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d) || exit 1
trap 'rm -rf "$tmp"' EXIT
fail=0
mkdir -p "$tmp/user/locale/xx/LC_MESSAGES" "$tmp/sys/locale/xx/LC_MESSAGES" "$tmp/other/locale/xx/LC_MESSAGES"
: >"$tmp/sys/locale/xx/LC_MESSAGES/klass.mo"
: >"$tmp/other/locale/xx/LC_MESSAGES/klass.mo"
for tool in klass-mode klass-update; do
    sed -n '/^i18n() {/,/^}/p' "$here/$tool" >"$tmp/fn.sh"
    [ -s "$tmp/fn.sh" ] || { echo "FAIL $tool: could not cut i18n out"; fail=1; continue; }
    got=$(XDG_DATA_HOME="$tmp/user" XDG_DATA_DIRS="$tmp/other:$tmp/sys" sh -c 'gettext() { printf "%s" "${TEXTDOMAINDIR:-none}"; }; . "$1"; i18n Hello' sh "$tmp/fn.sh")
    if [ "$got" = "$tmp/other/locale" ]; then echo "ok   $tool: first folder with klass.mo"; else echo "FAIL $tool: got '$got', want '$tmp/other/locale'"; fail=1; fi
done
exit $fail
