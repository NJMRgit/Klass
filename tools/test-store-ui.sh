#!/bin/sh
# Tests of the KDE Store version's settings page (tools/store-config-ui.mjs): the "Install full version" button is there,
# wired to the hidden kcfg_installFullRequest, the full page has neither, and main.xml has the entry. Run: sh tools/test-store-ui.sh
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$(dirname "$here")
tmp=$(mktemp -d) || exit 1
trap 'rm -rf "$tmp"' EXIT
fail=0
has() { # name file text
    if grep -qF -- "$3" "$2"; then echo "ok   $1"; else echo "FAIL $1"; fail=1; fi
}
hasnot() {
    if grep -qF -- "$3" "$2"; then echo "FAIL $1"; fail=1; else echo "ok   $1"; fi
}
node "$here/store-config-ui.mjs" "$root/package/contents/ui/config.ui" "$tmp/store.ui" || exit 1
has "store page: the button" "$tmp/store.ui" 'name="button_installFull"'
has "store page: the button text" "$tmp/store.ui" '<string>Install full version</string>'
has "store page: the hidden setting widget" "$tmp/store.ui" 'name="kcfg_installFullRequest"'
has "store page: the click flips it" "$tmp/store.ui" '<sender>button_installFull</sender><signal>clicked()</signal><receiver>kcfg_installFullRequest</receiver><slot>toggle()</slot>'
has "store page: the other connections are kept" "$tmp/store.ui" '<sender>list_shortcutGroups</sender>'
has "store page: the Credits page is kept" "$tmp/store.ui" 'name="group_Credits"'
has "store page: the Credits links are kept" "$tmp/store.ui" 'https://ko-fi.com/s7oned'
python3 -I -c "import xml.dom.minidom, sys; xml.dom.minidom.parse(sys.argv[1])" "$tmp/store.ui" && echo "ok   store page: valid XML" || { echo "FAIL store page: valid XML"; fail=1; }
hasnot "full page: no button" "$root/package/contents/ui/config.ui" 'installFull'
(cd "$root" && ./run-ts.sh ./src/generators/config) >"$tmp/main.xml" 2>/dev/null
has "main.xml: the entry" "$tmp/main.xml" '<entry name="installFullRequest" type="Bool">'
exit $fail
