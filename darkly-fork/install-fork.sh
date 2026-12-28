#!/usr/bin/env bash
# Build and install the Dorkly fork into the user's home so upstream Darkly
# updates in /usr cannot overwrite it.  The fork registers itself under the
# style key "Dorkly" and plugin filename dorkly6.so.
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
PLUGIN_DIR="$HOME/.local/lib/qt6/plugins"

remove_path_entry() {
    local value="$1" entry="$2" result="" part old_ifs="$IFS"
    IFS=':'
    for part in $value; do
        [ -n "$part" ] || continue
        [ "$part" = "$entry" ] && continue
        result="${result:+$result:}$part"
    done
    IFS="$old_ifs"
    printf '%s' "$result"
}

prepend_path_entry() {
    local value="$1" entry="$2"
    local rest
    rest="$(remove_path_entry "$value" "$entry")"
    if [ -n "$rest" ]; then
        printf '%s:%s' "$entry" "$rest"
    else
        printf '%s' "$entry"
    fi
}

uninstall_user() {
    local home="${HOME:?}"
    local plugin_dir="$home/.local/lib/qt6/plugins"
    local theme_parent="$home/.local/share/plasma/desktoptheme"

    rm -f -- "$plugin_dir/styles/dorkly6.so"
    rm -f -- "$plugin_dir/kstyle_config/darklystyleconfig.so" \
             "$plugin_dir/kstyle_config/libdarklystyleconfig.so"
    rm -f -- "$home/.local/share/kstyle/themes/dorkly.themerc"
    rm -f -- "$home/.local/share/color-schemes/klass.colors" \
             "$home/.local/share/color-schemes/klass-opaque.colors"
    rm -rf -- "$theme_parent/klass"
    rm -f -- "$home/.config/environment.d/50-dorkly.conf"
    rm -f -- "$home/.config/plasma-workspace/env/50-dorkly.sh"

    if command -v systemctl >/dev/null 2>&1 && systemctl --user show-environment >/dev/null 2>&1; then
        local current stripped
        current="$(systemctl --user show-environment | sed -n 's/^QT_PLUGIN_PATH=//p' | head -n 1 || true)"
        stripped="$(remove_path_entry "$current" "$plugin_dir")"
        if [ "$stripped" != "$current" ]; then
            if [ -n "$stripped" ]; then
                systemctl --user set-environment "QT_PLUGIN_PATH=$stripped"
            else
                systemctl --user unset-environment QT_PLUGIN_PATH
            fi
        fi
    fi

    if command -v kreadconfig6 >/dev/null 2>&1 && command -v kwriteconfig6 >/dev/null 2>&1; then
        local widget_style color_scheme
        widget_style="$(kreadconfig6 --file "$home/.config/kdeglobals" --group KDE --key widgetStyle 2>/dev/null || true)"
        if [ "$widget_style" = "Dorkly" ]; then
            kwriteconfig6 --file "$home/.config/kdeglobals" --group KDE --key widgetStyle --delete
        fi
        color_scheme="$(kreadconfig6 --file "$home/.config/kdeglobals" --group General --key ColorScheme 2>/dev/null || true)"
        case "$color_scheme" in
        klass | klass-opaque)
            kwriteconfig6 --file "$home/.config/kdeglobals" --group General --key ColorScheme --delete
            ;;
        esac
    fi

    echo "Removed Dorkly user-local style, colors, Plasma theme and environment entries."
    echo "Log out and back in to clear the running session's environment."
}

install_user() {
    local theme_source="$SCRIPT_DIR/desktoptheme"
    local theme_parent="$HOME/.local/share/plasma/desktoptheme"
    local theme_dir="$theme_parent/klass"
    local theme_tmp=""

    cd -- "$SCRIPT_DIR"

    cmake -B "$SCRIPT_DIR/build" -S "$SCRIPT_DIR" \
        -DBUILD_QT5=OFF -DBUILD_QT6=ON -DBUILD_TESTING=OFF -DWITH_DECORATIONS=OFF \
        -DKDE_INSTALL_USE_QT_SYS_PATHS=ON \
        -DCMAKE_INSTALL_PREFIX="$HOME/.local" \
        -DCMAKE_BUILD_TYPE=Release -Wno-dev
    cmake --build "$SCRIPT_DIR/build" --target darkly6 -j "$(nproc)"

    install -Dm755 "$SCRIPT_DIR/build/bin/dorkly6.so" "$PLUGIN_DIR/styles/dorkly6.so"
    install -Dm644 "$SCRIPT_DIR/kstyle/dorkly.themerc" "$HOME/.local/share/kstyle/themes/dorkly.themerc"
    install -Dm644 "$SCRIPT_DIR/colors/klass.colors" "$HOME/.local/share/color-schemes/klass.colors"
    install -Dm644 "$SCRIPT_DIR/colors/klass-opaque.colors" "$HOME/.local/share/color-schemes/klass-opaque.colors"

    # Build and install the style configuration module referenced by dorkly.themerc.
    if cmake --build "$SCRIPT_DIR/build" --target darklystyleconfig -j "$(nproc)"; then
        local config_plugin=""
        for candidate in \
            "$SCRIPT_DIR/build/bin/darklystyleconfig.so" \
            "$SCRIPT_DIR/build/bin/libdarklystyleconfig.so" \
            "$SCRIPT_DIR/build/bin/kstyle_config/darklystyleconfig.so" \
            "$SCRIPT_DIR/build/kstyle/config/darklystyleconfig.so" \
            "$SCRIPT_DIR/build/kstyle6/config/darklystyleconfig.so"; do
            if [ -f "$candidate" ]; then
                config_plugin="$candidate"
                break
            fi
        done
        if [ -z "$config_plugin" ]; then
            config_plugin="$(find "$SCRIPT_DIR/build" -type f \( -name 'darklystyleconfig.so' -o -name 'libdarklystyleconfig.so' \) -print -quit 2>/dev/null || true)"
        fi
        if [ -n "$config_plugin" ]; then
            install -Dm755 "$config_plugin" "$PLUGIN_DIR/kstyle_config/$(basename -- "$config_plugin")"
        else
            echo "install-fork.sh: warning: built darklystyleconfig plugin was not found; ConfigPage will be unavailable." >&2
        fi
    else
        echo "install-fork.sh: warning: darklystyleconfig target could not be built; ConfigPage will be unavailable." >&2
    fi

    if [ -d "$theme_source" ]; then
        mkdir -p "$theme_parent"
        theme_tmp="$(mktemp -d "$theme_parent/.klass.tmp.XXXXXX")"
        if [ -f "$SCRIPT_DIR/../tools/theme-desktoptheme.py" ]; then
            if ! command -v python3 >/dev/null 2>&1; then
                rm -rf -- "$theme_tmp"
                echo "install-fork.sh: python3 is required to generate the Klass Plasma theme." >&2
                return 1
            fi
            if ! python3 "$SCRIPT_DIR/../tools/theme-desktoptheme.py" \
                --source-dir "$theme_source" \
                --install-dir "$theme_tmp" --glass auto; then
                rm -rf -- "$theme_tmp"
                echo "install-fork.sh: theme generation failed; keeping existing theme." >&2
                return 1
            fi
        else
            cp -r "$theme_source/dialogs" "$theme_source/widgets" "$theme_tmp/"
            local variant
            for variant in opaque solid translucent; do
                if [ -d "$theme_source/$variant" ]; then
                    cp -r "$theme_source/$variant" "$theme_tmp/"
                fi
            done
            install -m 644 "$theme_source/plasmarc" "$theme_tmp/plasmarc"
            local version
            version="$(cat "$SCRIPT_DIR/VERSION" 2>/dev/null || echo 1.0)"
            sed "s/@PROJECT_VERSION@/$version/g" "$theme_source/metadata.json.in" > "$theme_tmp/metadata.json"
        fi
        # Replace the generated theme only after it was generated successfully.
        if [ -e "$theme_dir" ]; then
            local theme_old="${theme_dir}.old.$$"
            rm -rf -- "$theme_old"
            mv -- "$theme_dir" "$theme_old"
            if ! mv -- "$theme_tmp" "$theme_dir"; then
                mv -- "$theme_old" "$theme_dir"
                rm -rf -- "$theme_tmp"
                echo "install-fork.sh: could not replace the Klass Plasma theme." >&2
                return 1
            fi
            rm -rf -- "$theme_old"
        else
            mv -- "$theme_tmp" "$theme_dir"
        fi
        theme_tmp=""
    fi

    mkdir -p "$HOME/.config/environment.d" "$HOME/.config/plasma-workspace/env"

    local combined_env envd_value quoted_plugin_dir
    combined_env="$(prepend_path_entry "${QT_PLUGIN_PATH:-}" "$PLUGIN_DIR")"
    envd_value="$(printf '%s' "$combined_env" | sed 's/\\/\\\\/g; s/"/\\"/g')"
    printf 'QT_PLUGIN_PATH="%s"\n' "$envd_value" > "$HOME/.config/environment.d/50-dorkly.conf"
    quoted_plugin_dir="$(printf '%q' "$PLUGIN_DIR")"
    cat > "$HOME/.config/plasma-workspace/env/50-dorkly.sh" <<EOF_PLASMA
case ":\${QT_PLUGIN_PATH:-}:" in
    *":${PLUGIN_DIR}:"*) ;;
    *) export QT_PLUGIN_PATH=${quoted_plugin_dir}\${QT_PLUGIN_PATH:+:\$QT_PLUGIN_PATH} ;;
esac
EOF_PLASMA

    if command -v systemctl >/dev/null 2>&1 && systemctl --user show-environment >/dev/null 2>&1; then
        local current_systemd new_env
        current_systemd="$(systemctl --user show-environment | sed -n 's/^QT_PLUGIN_PATH=//p' | head -n 1 || true)"
        new_env="$(prepend_path_entry "${current_systemd:-${QT_PLUGIN_PATH:-}}" "$PLUGIN_DIR")"
        systemctl --user set-environment "QT_PLUGIN_PATH=$new_env"
    fi

    if command -v kwriteconfig6 >/dev/null 2>&1; then
        kwriteconfig6 --file "$HOME/.config/kdeglobals" --group KDE --key widgetStyle Dorkly
    fi
    if command -v plasma-apply-colorscheme >/dev/null 2>&1; then
        if ! plasma-apply-colorscheme klass >/dev/null 2>&1; then
            if command -v kwriteconfig6 >/dev/null 2>&1; then
                kwriteconfig6 --file "$HOME/.config/kdeglobals" --group General --key ColorScheme klass
            fi
        fi
    elif command -v kwriteconfig6 >/dev/null 2>&1; then
        kwriteconfig6 --file "$HOME/.config/kdeglobals" --group General --key ColorScheme klass
    fi
}

case "${1:-}" in
--uninstall | uninstall)
    uninstall_user
    ;;
--help | -h)
    echo "Usage: $0 [--uninstall|--help]"
    ;;
"")
    install_user
    ;;
*)
    echo "Unknown option: $1" >&2
    echo "Usage: $0 [--uninstall|--help]" >&2
    exit 2
    ;;
esac
