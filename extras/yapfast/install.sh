#!/usr/bin/env bash
# Install the patched Yapfast for this user under $PREFIX (default ~/.local).
# Usage: ./install.sh [--no-mime]
set -euo pipefail
cd "$(dirname "$0")"

PREFIX="${PREFIX:-$HOME/.local}"
DATA="${XDG_DATA_HOME:-$HOME/.local/share}"
NO_MIME=0
for arg in "$@"; do
    case "$arg" in
        --no-mime) NO_MIME=1 ;;
        *) echo "usage: $0 [--no-mime]" >&2; exit 2 ;;
    esac
done

BIN="${YAPFAST_BIN:-}"
if [ -z "$BIN" ]; then
    for candidate in "$PWD/.build/target/release/yapfast" "$PWD/target/release/yapfast"; do
        if [ -x "$candidate" ]; then BIN="$candidate"; break; fi
    done
fi
if [ -z "$BIN" ] || [ ! -x "$BIN" ]; then
    echo "install.sh: no built binary found; run ./build.sh first or set YAPFAST_BIN." >&2
    exit 1
fi

mkdir -p "$PREFIX/opt/yapfast" "$PREFIX/bin" "$PREFIX/share/applications" \
         "$PREFIX/share/icons/hicolor/scalable/apps" "$DATA/yapfast"
install -m755 "$BIN" "$PREFIX/opt/yapfast/yapfast"
ln -sfn "$PREFIX/opt/yapfast/yapfast" "$PREFIX/bin/yapfast"
install -m644 assets/icons/app/icon.svg "$PREFIX/share/icons/hicolor/scalable/apps/io.github.yapfast.Yapfast.svg"

cat > "$PREFIX/share/applications/io.github.yapfast.Yapfast.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=Yapfast
GenericName=Chat
Comment=Chat and voice for Matrix and Discord
Exec="$PREFIX/bin/yapfast" --theme-dev "$DATA/yapfast/themes/klass/live" --open-link %u
TryExec=$PREFIX/bin/yapfast
Icon=io.github.yapfast.Yapfast
Terminal=false
Categories=Network;InstantMessaging;Chat;
MimeType=x-scheme-handler/yapfast;x-scheme-handler/discord;
Keywords=Matrix;Discord;Voice;
StartupWMClass=io.github.yapfast.Yapfast
EOF

# Leave layout.json to Yapfast: a fresh profile starts on the default Yap
# theme. The Glass'd theme is an optional extra; see apply-glass-theme.sh.

if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database "$PREFIX/share/applications" >/dev/null 2>&1 || true
fi

if [ "$NO_MIME" -eq 0 ] && command -v xdg-mime >/dev/null 2>&1; then
    previous=$(xdg-mime query default x-scheme-handler/discord 2>/dev/null || true)
    if [ -n "$previous" ] && [ ! -f "$DATA/yapfast/discord-protocol-previous" ]; then
        printf 'x-scheme-handler/discord=%s\n' "$previous" > "$DATA/yapfast/discord-protocol-previous"
    fi
    xdg-mime default io.github.yapfast.Yapfast.desktop x-scheme-handler/discord || true
    xdg-mime default io.github.yapfast.Yapfast.desktop x-scheme-handler/yapfast || true
fi

echo
echo "installed: $PREFIX/bin/yapfast"
echo "run:       $PREFIX/bin/yapfast"
echo "Sign in by scanning Discord's QR code. Yapfast starts with its default Yap theme."
echo "For the optional Glass'd glass theme, close Yapfast and run: $PWD/apply-glass-theme.sh"
echo "Glass'd is the theme and Appearance's See-through window (apply-glass-theme.sh sets both); it needs GPU rendering, which that enables, and a compositor blur effect such as KWin's Glass."
