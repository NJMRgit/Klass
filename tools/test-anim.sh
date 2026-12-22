#!/bin/sh
# Unit test of the animation maths (effect-cpp/common/NiriAnim.h): no Qt or KWin needed, only a C++20 compiler.
# Usage: tools/test-anim.sh   (run from anywhere)
here=$(cd "$(dirname "$0")" && pwd)
out=${TMPDIR:-/tmp}/klass-niri-anim-test.$$
${CXX:-g++} -std=c++20 -O1 -Wall -Wextra -I"$here/../effect-cpp/common" "$here/test/niri_anim_test.cpp" -o "$out" || exit 1
"$out"; status=$?
rm -f "$out"
exit $status
