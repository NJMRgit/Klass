#!/bin/sh
# Compiles the translations of po/ into <dir>/<lang>/LC_MESSAGES/klass.mo (default dir: ./locale, the layout of a locale
# folder: install.sh copies it to ~/.local/share/locale, where KWin's ki18n finds it for the script and the effects):
#   tools/i18n-build.sh [DIR]
# Languages whose file has texts left untranslated are still built (a missing text is shown in English).
set -e
here=$(cd "$(dirname "$0")" && pwd)
root=$(dirname "$here")
dir=${1:-$root/locale}
mkdir -p "$dir"
command -v msgfmt >/dev/null 2>&1 || { echo "i18n-build: msgfmt (gettext) is not installed, the translations are left out" >&2; exit 0; }
for po in "$root"/po/*.po; do
    [ -f "$po" ] || continue
    lang=$(basename "$po" .po)
    mkdir -p "$dir/$lang/LC_MESSAGES"
    msgfmt --check -o "$dir/$lang/LC_MESSAGES/klass.mo" "$po"
done
