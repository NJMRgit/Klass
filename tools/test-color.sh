#!/bin/sh
# Unit test of the colour values (effect-cpp/common/KlassColor.h: CSS colours and Plasma colour scheme roles). Needs the
# Qt6 Gui and KF6Config development files (the effects' build container has them), skipped without them.
# Run: sh tools/test-color.sh
set -e
here=$(cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cat >"$tmp/CMakeLists.txt" <<CM
cmake_minimum_required(VERSION 3.16)
project(klass_color_test CXX)
find_package(Qt6 REQUIRED COMPONENTS Gui)
find_package(KF6Config REQUIRED)
set(CMAKE_CXX_STANDARD 20)
add_executable(t "$here/test/klass_color_test.cpp")
target_include_directories(t PRIVATE "$here/../effect-cpp/common")
target_link_libraries(t Qt6::Gui KF6::ConfigCore KF6::ConfigGui)
CM
if ! cmake -S "$tmp" -B "$tmp/b" >/dev/null 2>&1; then
    echo "test-color: no Qt6 Gui / KF6Config development files, skipped"
    exit 0
fi
cmake --build "$tmp/b" -j4 >/dev/null
"$tmp/b/t"
