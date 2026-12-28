#!/bin/sh
# Unit test of the animation maths (effect-cpp/common/NiriAnim.h): no Qt or KWin needed, only a C++20 compiler.
# Usage: tools/test-anim.sh   (run from anywhere)
set -u
here=$(cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/klass-niri-anim-test.XXXXXX") || exit 1
chmod 700 "$tmp"
trap 'rm -rf -- "$tmp"' 0 1 2 15 HUP
out="$tmp/niri_anim_test"
${CXX:-g++} -std=c++20 -O1 -Wall -Wextra -I"$here/../effect-cpp/common" "$here/test/niri_anim_test.cpp" -o "$out" || exit 1
"$out"; status=$?
exit $status
