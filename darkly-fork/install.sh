#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=uninstall-common.sh
source "$SCRIPT_DIR/uninstall-common.sh"

QT_BUILD="${1:-}"
SRC_DIR="$SCRIPT_DIR"
BUILD_DIR="$SRC_DIR/build"
CMAKE_OPTS=(
    -B "$BUILD_DIR"
    -S "$SRC_DIR"
    -DBUILD_TESTING=OFF
    -Wno-dev
    -DKDE_INSTALL_USE_QT_SYS_PATHS=ON
)

run_privileged() {
    if [ "$(id -u)" -eq 0 ]; then
        "$@"
    else
        sudo "$@"
    fi
}

configure_and_build() {
    if ! cmake "${CMAKE_OPTS[@]}" "$@"; then
        echo "Configuration failed!" >&2
        return 1
    fi
    if ! cmake --build "$BUILD_DIR" -j "$(nproc)"; then
        echo "Build failed!" >&2
        return 1
    fi
}

install_build() {
    if ! run_privileged cmake --install "$BUILD_DIR"; then
        echo "Installation failed!" >&2
        return 1
    fi
    echo "Installation completed!"
}

build_qt6() {
    echo " *** Building with QT6 *** "
    remove_build
    configure_and_build -DBUILD_QT6=ON -DBUILD_QT5=OFF
    # Only touch the existing installation after a successful build.
    darkly_remove_qt6_files
    darkly_remove_common_files
    install_build
    cd -- "$SRC_DIR"
}

build_qt5() {
    echo " *** Building with QT5 *** "
    remove_build
    configure_and_build -DBUILD_QT6=OFF -DBUILD_QT5=ON
    darkly_remove_qt5_files
    install_build
    cd -- "$SRC_DIR"
}

# build using QT5 and QT6
build_default() {
    echo " *** Building with QT5 && QT6 *** "
    remove_build
    configure_and_build
    darkly_remove_qt5_files
    darkly_remove_qt6_files
    darkly_remove_common_files
    install_build
    cd -- "$SRC_DIR"
}

remove_build() {
    if [ -d "$BUILD_DIR" ]; then
        echo "Removing existing build directory"
        run_privileged rm -rf -- "$BUILD_DIR"
    fi
    cd -- "$SRC_DIR"
}

case "$QT_BUILD" in
qt5 | QT5)
    build_qt5
    ;;
qt6 | QT6)
    build_qt6
    ;;
remove)
    darkly_remove_qt5_files
    darkly_remove_qt6_files
    darkly_remove_common_files
    ;;
*)
    build_default
    ;;
esac
