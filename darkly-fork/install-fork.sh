#!/usr/bin/env bash
# Build and install the Dorkly fork into the user's home so upstream Darkly
# updates in /usr cannot overwrite it.  The fork registers itself under the
# style key "Dorkly" and plugin filename dorkly6.so.
set -euo pipefail
cd "$(dirname "$0")"

cmake -B build -S . \
    -DBUILD_QT5=OFF -DBUILD_QT6=ON -DBUILD_TESTING=OFF -DWITH_DECORATIONS=OFF \
    -DKDE_INSTALL_USE_QT_SYS_PATHS=ON \
    -DCMAKE_INSTALL_PREFIX="$HOME/.local" \
    -DCMAKE_BUILD_TYPE=Release -Wno-dev
cmake --build build --target darkly6 -j "$(nproc)"

install -Dm755 build/bin/dorkly6.so "$HOME/.local/lib/qt6/plugins/styles/dorkly6.so"
install -Dm644 kstyle/dorkly.themerc "$HOME/.local/share/kstyle/themes/dorkly.themerc"
install -Dm644 colors/glassd.colors "$HOME/.local/share/color-schemes/glassd.colors"
install -Dm644 colors/glassd-opaque.colors "$HOME/.local/share/color-schemes/glassd-opaque.colors"
if [ -d desktoptheme ]; then
    theme_dir="$HOME/.local/share/plasma/desktoptheme/klass"
    if [ -f ../tools/theme-desktoptheme.py ]; then
        python3 ../tools/theme-desktoptheme.py --source-dir desktoptheme \
            --install-dir "$theme_dir" --glass auto
    else
        rm -rf "$theme_dir"
        mkdir -p "$theme_dir"
        cp -r desktoptheme/dialogs desktoptheme/widgets "$theme_dir/"
        for variant in opaque solid translucent; do
            [ -d "desktoptheme/$variant" ] && cp -r "desktoptheme/$variant" "$theme_dir/"
        done
        install -m 644 desktoptheme/plasmarc "$theme_dir/plasmarc"
        version=$(cat VERSION 2>/dev/null || echo 1.0)
        sed "s/@PROJECT_VERSION@/$version/g" desktoptheme/metadata.json.in > "$theme_dir/metadata.json"
    fi
fi

mkdir -p "$HOME/.config/environment.d" "$HOME/.config/plasma-workspace/env"
cat > "$HOME/.config/environment.d/50-dorkly.conf" <<EOF
QT_PLUGIN_PATH=$HOME/.local/lib/qt6/plugins
EOF
cat > "$HOME/.config/plasma-workspace/env/50-dorkly.sh" <<EOF
export QT_PLUGIN_PATH="$HOME/.local/lib/qt6/plugins\${QT_PLUGIN_PATH:+:\$QT_PLUGIN_PATH}"
EOF
if command -v systemctl >/dev/null && systemctl --user show-environment >/dev/null 2>&1; then
    systemctl --user set-environment QT_PLUGIN_PATH="$HOME/.local/lib/qt6/plugins"
fi
if command -v kwriteconfig6 >/dev/null; then
    kwriteconfig6 --file "$HOME/.config/kdeglobals" --group KDE --key widgetStyle Dorkly
fi
if command -v plasma-apply-colorscheme >/dev/null 2>&1; then
    plasma-apply-colorscheme glassd >/dev/null 2>&1 || true
elif command -v kwriteconfig6 >/dev/null; then
    kwriteconfig6 --file "$HOME/.config/kdeglobals" --group General --key ColorScheme glassd
fi
