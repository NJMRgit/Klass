#!/usr/bin/env bash
# Build Yapfast from a source checkout (unpatched upstream or with local patches).
# Everything it downloads stays in <source>/.build/, and the binary lands in
# <source>/.build/target/release/yapfast.
# Usage: ./build.sh [YAPFAST_SRC]
set -euo pipefail

HERE=$(cd "$(dirname "$0")" && pwd)
SRC="${1:-${YAPFAST_SRC:-}}"
if [ -z "$SRC" ]; then
    if [ -f "$HERE/Cargo.toml" ]; then
        SRC="$HERE"
    else
        echo "build.sh: run this from a Yapfast checkout, or pass YAPFAST_SRC=/path/to/yapfast." >&2
        exit 2
    fi
fi
if [ ! -d "$SRC" ]; then
    echo "build.sh: source directory not found: $SRC" >&2
    exit 2
fi
SRC=$(cd "$SRC" && pwd)
if [ ! -f "$SRC/Cargo.toml" ]; then
    echo "build.sh: $SRC is not a Yapfast source checkout (no Cargo.toml)." >&2
    exit 2
fi
cd "$SRC"

WORK="${YAPFAST_BUILD_DIR:-$PWD/.build}"
NATIVE="$WORK/native"
CARGO_TARGET_DIR="$WORK/target"
export CARGO_TARGET_DIR
export CARGO_HOME="$WORK/cargo"
# Use the checkout's rust-toolchain.toml via rustup if present; do not force a
# different toolchain on an unpatched upstream checkout.
# The window's C++ media stack takes a few GiB to compile; on a smaller
# machine set CARGO_BUILD_JOBS=2, as docs/building.md says.
export CARGO_BUILD_JOBS="${CARGO_BUILD_JOBS:-$(nproc)}"

WEBRTC_URL="https://github.com/livekit/rust-sdks/releases/download/webrtc-51ef663/webrtc-linux-x64-release.zip"
WEBRTC_SHA="dce9d9414cd8e2cc9a471c054481851b257ad2a879112ce5be56369b4fefdaed"

need() {
    command -v "$1" >/dev/null 2>&1 || {
        echo "build.sh: missing '$1'. Install the build dependencies listed in BUILD.md." >&2
        exit 1
    }
}
for tool in cargo rustc clang clang++ cmake nasm pkgconf protoc python3 curl sha256sum; do
    need "$tool"
done

mkdir -p "$NATIVE"

fetch() {
    local url=$1 sha=$2 out=$3
    if [ -f "$out" ] && ! echo "$sha  $out" | sha256sum -c - >/dev/null 2>&1; then
        echo "checksum mismatch for $(basename "$out"), re-downloading" >&2
        rm -f "$out"
    fi
    if [ ! -f "$out" ]; then
        echo "fetching $(basename "$out")"
        if ! curl -fL --retry 3 --retry-delay 2 -o "$out.part" "$url"; then
            rm -f "$out.part"
            echo "build.sh: download failed: $url" >&2
            return 1
        fi
        if ! echo "$sha  $out.part" | sha256sum -c -; then
            rm -f "$out.part"
            echo "build.sh: checksum mismatch for $(basename "$out")" >&2
            return 1
        fi
        mv "$out.part" "$out"
    else
        echo "$sha  $out" | sha256sum -c -
    fi
}

fetch "$WEBRTC_URL" "$WEBRTC_SHA" "$NATIVE/webrtc.zip"

if [ ! -d "$NATIVE/linux-x64-release" ]; then
    python3 - "$NATIVE/webrtc.zip" "$NATIVE" <<'PY'
import sys, zipfile
with zipfile.ZipFile(sys.argv[1]) as archive:
    archive.extractall(sys.argv[2])
PY
fi

export CC=clang CXX=clang++
export PROTOC="${PROTOC:-$(command -v protoc)}"
export LK_CUSTOM_WEBRTC="$NATIVE/linux-x64-release"

echo "building $SRC (this takes a while on a first build)"
cargo build --locked --release --no-default-features --features desktop,discord

BIN="$CARGO_TARGET_DIR/release/yapfast"
echo
echo "built: $BIN"
echo "install for this user with: $HERE/install.sh"
