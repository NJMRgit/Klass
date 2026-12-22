#!/bin/sh
# Tests of the version a git build shows (install.sh git_build_version / set_script_version) and of how klass-update
# reads it (version, version_full, newer). Run: sh tools/test-version.sh
set -u
here=$(cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d) || exit 1
trap 'rm -rf "$tmp"' EXIT
fail=0
eq() { # name got want
    if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got '$2', want '$3'"; fail=1; fi
}

# the functions under test, cut out of the real scripts
sed -n '/^# KLASS-VERSION-BEGIN/,/^# KLASS-VERSION-END/p' "$here/install.sh" >"$tmp/fn.sh"
sed -n '/^set_script_version() {/,/^}/p' "$here/install.sh" >>"$tmp/fn.sh"
grep -E '^(version_full|version|newer)\(\)' "$here/klass-update" >>"$tmp/fn.sh"
[ "$(grep -c '()' "$tmp/fn.sh")" -ge 5 ] || { echo "FAIL could not cut the functions out"; exit 1; }
# shellcheck disable=SC1090
. "$tmp/fn.sh"

repo=$tmp/repo
mkdir -p "$repo/package"
printf '{\n    "KPlugin": {\n        "Version": "1.3",\n        "Name": "Klass"\n    }\n}\n' >"$repo/package/metadata.json"

# no git: a release tarball keeps the plain version
eq "tarball" "$(git_build_version "$repo")" "1.3"

git -C "$repo" init -q
git -C "$repo" -c user.name=t -c user.email=t@t add -A
git -C "$repo" -c user.name=t -c user.email=t@t commit -q -m one
sha=$(git -C "$repo" rev-parse --short=7 HEAD)
eq "commit without tag" "$(git_build_version "$repo")" "1.3+git.$sha"
git -C "$repo" tag v1.2
eq "other tag" "$(git_build_version "$repo")" "1.3+git.$sha"
git -C "$repo" tag v1.3
eq "exactly at the release tag" "$(git_build_version "$repo")" "1.3"
printf x >"$repo/f"; git -C "$repo" -c user.name=t -c user.email=t@t add -A
git -C "$repo" -c user.name=t -c user.email=t@t commit -q -m two
sha2=$(git -C "$repo" rev-parse --short=7 HEAD)
eq "after the tag" "$(git_build_version "$repo")" "1.3+git.$sha2"

# a directory inside some other git repository (no .git of its own) is not a git build
mkdir -p "$repo/sub/package"; cp "$repo/package/metadata.json" "$repo/sub/package/"
eq "unrelated parent repo" "$(git_build_version "$repo/sub")" "1.3"
# an already stamped copy (klass-update's release copy) keeps its version
mkdir -p "$tmp/rel/package"; sed 's/"1.3"/"1.3+git.abc1234"/' "$repo/package/metadata.json" >"$tmp/rel/package/metadata.json"
eq "release copy" "$(git_build_version "$tmp/rel")" "1.3+git.abc1234"

# stamping touches only the copy
build_version="1.3+git.$sha2"
mkdir -p "$tmp/inst"; cp "$repo/package/metadata.json" "$tmp/inst/metadata.json"
set_script_version "$tmp/inst/metadata.json"
eq "stamped copy" "$(sed -n 's/.*"Version": *"\([^"]*\)".*/\1/p' "$tmp/inst/metadata.json")" "1.3+git.$sha2"
eq "tracked file untouched" "$(sed -n 's/.*"Version": *"\([^"]*\)".*/\1/p' "$repo/package/metadata.json")" "1.3"
eq "rest of the file" "$(grep -c '"Name": "Klass"' "$tmp/inst/metadata.json")" "1"

# klass-update: the "+git" part is dropped where versions are compared
state=$tmp/state; data=$tmp/data; mkdir -p "$state"
echo "1.3+git.abc1234" >"$state/version"
eq "version" "$(version)" "1.3"
eq "version_full" "$(version_full)" "1.3+git.abc1234"
newer 1.3 "$(version)" && r=yes || r=no
eq "git build of 1.3 is not offered 1.3" "$r" no
newer 1.4 "$(version)" && r=yes || r=no
eq "git build of 1.3 is offered 1.4" "$r" yes
echo "1.3" >"$state/version"
eq "plain version" "$(version)" "1.3"
rm "$state/version"; mkdir -p "$data/kwin/scripts/klass"; cp "$tmp/inst/metadata.json" "$data/kwin/scripts/klass/metadata.json"
eq "from the installed metadata.json" "$(version)" "1.3"

exit $fail
