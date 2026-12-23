#!/usr/bin/env bash
# Build this patched Yapfast from source. Everything it downloads stays in
# .build/, and the binary lands in .build/target/release/yapfast.
set -euo pipefail
cd "$(dirname "$0")"

WORK="${YAPFAST_BUILD_DIR:-$PWD/.build}"
NATIVE="$WORK/native"
CARGO_TARGET_DIR="$WORK/target"
export CARGO_TARGET_DIR
export CARGO_HOME="$WORK/cargo"
# The toolchain the repository pins (rust-toolchain.toml).
export RUSTUP_TOOLCHAIN=1.100.1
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
    if [ ! -f "$out" ]; then
        echo "fetching $(basename "$out")"
        curl -fL --retry 3 --retry-delay 2 -o "$out.part" "$url"
        mv "$out.part" "$out"
    fi
    echo "$sha  $out" | sha256sum -c -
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

echo "building (this takes a while on a first build)"
cargo build --locked --release --no-default-features --features desktop,discord

BIN="$CARGO_TARGET_DIR/release/yapfast"
echo
echo "built: $BIN"
echo "install for this user with: ./install.sh"
