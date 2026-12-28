# shellcheck shell=bash
# Shared system-install paths for install.sh and uninstall.sh.  Keep this list in
# one place so the cleanup before an upgrade and the uninstaller remove the same
# Dorkly/Klass and legacy Darkly/Lightly artifacts.

darkly_privileged_rm() {
    local target
    for target in "$@"; do
        if [ "$(id -u)" -eq 0 ]; then
            rm -rf -- "$target"
        else
            sudo rm -rf -- "$target"
        fi
    done
}

# Expand globs safely (including paths with spaces when quoted by compgen).
darkly_remove_patterns() {
    local pattern match
    for pattern in "$@"; do
        while IFS= read -r match; do
            [ -n "$match" ] || continue
            darkly_privileged_rm "$match"
        done < <(compgen -G "$pattern" || true)
    done
}

darkly_remove_qt6_files() {
    local root name lib
    local plugin_roots=(
        /usr/lib/qt6/plugins
        /usr/lib64/qt6/plugins
        /usr/lib/x86_64-linux-gnu/qt6/plugins
        /usr/lib/aarch64-linux-gnu/qt6/plugins
    )
    local lib_dirs=(
        /usr/lib
        /usr/lib64
        /usr/lib/x86_64-linux-gnu
        /usr/lib/aarch64-linux-gnu
    )

    for root in "${plugin_roots[@]}"; do
        for name in dorkly6 darkly6 lightly6; do
            darkly_remove_patterns "$root/styles/${name}.so*"
        done
        for name in darklystyleconfig libdarklystyleconfig dorklystyleconfig libdorklystyleconfig lightlystyleconfig liblightlystyleconfig; do
            darkly_remove_patterns "$root/kstyle_config/${name}.so*"
        done
        for name in org.kde.darkly org.kde.lightly org.kde.dorkly; do
            darkly_remove_patterns "$root/org.kde.kdecoration3/${name}.so*"
        done
        for name in kcm_darklydecoration kcm_lightlydecoration kcm_dorklydecoration; do
            darkly_remove_patterns "$root/org.kde.kdecoration3.kcm/${name}.so*"
        done
    done

    for lib in "${lib_dirs[@]}"; do
        for name in darklycommon lightlycommon dorklycommon; do
            darkly_remove_patterns "$lib/lib${name}6.so*"
        done
        for name in Darkly darkly Dorkly; do
            darkly_remove_patterns "$lib/cmake/${name}"
        done
    done

    for name in dorkly darkly lightly; do
        darkly_remove_patterns "/usr/share/kstyle/themes/${name}.themerc"
    done
}

darkly_remove_qt5_files() {
    local root name lib
    local plugin_roots=(
        /usr/lib/qt5/plugins
        /usr/lib64/qt5/plugins
        /usr/lib/x86_64-linux-gnu/qt5/plugins
        /usr/lib/aarch64-linux-gnu/qt5/plugins
        /usr/lib/qt/plugins
    )
    local lib_dirs=(
        /usr/lib
        /usr/lib64
        /usr/lib/x86_64-linux-gnu
        /usr/lib/aarch64-linux-gnu
    )

    for root in "${plugin_roots[@]}"; do
        for name in dorkly5 darkly5 lightly5; do
            darkly_remove_patterns "$root/styles/${name}.so*"
        done
    done
    for lib in "${lib_dirs[@]}"; do
        for name in darklycommon lightlycommon dorklycommon; do
            darkly_remove_patterns "$lib/lib${name}5.so*"
        done
    done
}

darkly_remove_common_files() {
    local lib
    local lib_dirs=(
        /usr/lib
        /usr/lib64
        /usr/lib/x86_64-linux-gnu
        /usr/lib/aarch64-linux-gnu
    )

    for lib in "${lib_dirs[@]}"; do
        for name in Darkly darkly Dorkly; do
            darkly_remove_patterns "$lib/cmake/${name}"
        done
    done

    darkly_remove_patterns \
        /usr/share/color-schemes/Darkly.colors \
        /usr/share/color-schemes/Lightly.colors \
        /usr/share/color-schemes/klass.colors \
        /usr/share/color-schemes/klass-opaque.colors \
        /usr/share/plasma/desktoptheme/klass \
        /usr/share/applications/darklystyleconfig.desktop \
        /usr/share/applications/lightlystyleconfig.desktop \
        /usr/share/applications/dorklystyleconfig.desktop \
        /usr/share/applications/kcm_darklydecoration.desktop \
        /usr/share/applications/kcm_lightlydecoration.desktop \
        /usr/share/kservices6/darklydecorationconfig.desktop \
        /usr/share/kservices6/lightlydecorationconfig.desktop \
        /usr/bin/darkly-settings6 \
        /usr/bin/lightly-settings6 \
        /usr/bin/dorkly-settings6 \
        /usr/share/icons/hicolor/scalable/apps/darkly-settings.svgz \
        /usr/share/icons/hicolor/scalable/apps/sc-apps-darkly-settings.svgz \
        /usr/share/icons/hicolor/scalable/apps/lightly-settings.svgz \
        /usr/share/icons/hicolor/scalable/apps/sc-apps-lightly-settings.svgz \
        "/usr/share/locale/*/LC_MESSAGES/darkly_style_config.mo" \
        "/usr/share/locale/*/LC_MESSAGES/darkly_kwin_deco.mo"
}

darkly_remove_all_files() {
    darkly_remove_qt5_files
    darkly_remove_qt6_files
    darkly_remove_common_files
}
