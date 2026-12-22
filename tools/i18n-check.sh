#!/bin/sh
# Checks the translations in po/*.po (run it before every release; make package does):
#   - the files are valid (msgfmt --check) and every text is translated and not fuzzy
#   - they have exactly the texts of po/klass.pot (and the template is up to date, tools/i18n-extract.sh --check)
#   - the placeholders of a text (%1 %2 ... {} <b> ... \n) are the same in every translation
#   - what must never be translated is still there: niri words (focus-column-left, ease-out-expo, cubic-bezier,
#     window-rule ...), Mod+Key names, commands and file names, and the product names Klass, niri, KWin, KDE, Plasma, Karousel
#   - "Group: what it does" texts keep their ": "
#   tools/i18n-check.sh [LANG...]     (default: every po/*.po)
set -e
here=$(cd "$(dirname "$0")" && pwd)
root=$(dirname "$here")
cd "$root"
# without gettext nothing can be checked: fine on a dev machine, but CI=true must not let a release go out unchecked
command -v msgfmt >/dev/null 2>&1 && command -v xgettext >/dev/null 2>&1 || {
    echo "i18n-check: gettext is not installed, nothing checked" >&2
    [ "${CI:-}" = true ] && exit 1
    exit 0
}
fail=0
langs=${*:-$(ls po/*.po | sed 's#po/\(.*\)\.po#\1#')}

sh tools/i18n-extract.sh --check 2>/dev/null || { echo "FAIL po/klass.pot is out of date: run tools/i18n-extract.sh"; fail=1; }
for l in $langs; do
    po=po/$l.po
    msgfmt --check --check-format -o /dev/null "$po" || { echo "FAIL $po is not valid"; fail=1; continue; }
    n=$(msgattrib --untranslated "$po" | grep -c '^msgid ' || true)
    [ "$n" -le 1 ] || { echo "FAIL $po: $((n - 1)) texts are not translated"; msgattrib --untranslated "$po" | grep '^msgid ' | sed 1d | head -5; fail=1; }
    n=$(msgattrib --only-fuzzy "$po" | grep -c '^msgid ' || true)
    [ "$n" -eq 0 ] || { echo "FAIL $po: $n fuzzy texts"; fail=1; }
    msgcmp --use-untranslated "$po" po/klass.pot 2>&1 | grep -v '^$' && { echo "FAIL $po does not match po/klass.pot: run tools/i18n-extract.sh"; fail=1; } || true
    python3 -I "$here/i18n-check.py" "$po" || fail=1
done
[ "$fail" -eq 0 ] && echo "i18n-check: ok ($(echo $langs))"
exit $fail
