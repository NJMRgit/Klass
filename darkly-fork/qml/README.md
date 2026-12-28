# QML menu style overrides

`org.kde.desktop/` and `org.kde.breeze/` contain the QtQuick Controls style
`Menu.qml` files whose popup menu background is changed to use
`KlassPopup.surface()` instead of the raw colour-scheme background colour. This is
deliberately limited to menus: dialogs, drawers and tooltips keep their normal
translucent appearance.

Klass gives window backgrounds alpha 1 so KWin's Glass effect can show through
them. QML menus are normally rendered inside the application window, over the app's
other content, so that alpha makes them see-through and unreadable. `surface()`
composites the colour-scheme colour over the Klass dark base (35, 35, 35) and
returns an opaque colour; opaque colour schemes (including Light themes) already
have alpha 1 and are unchanged.

`KlassPopup.js` is kept next to each `Menu.qml` (`org.kde.desktop/` and
`org.kde.breeze/`) so the default `import "KlassPopup.js" as KlassPopup`
resolves from the repository layout as well as from an installed copy; the
copies at `qml/KlassPopup.js` and in each style directory must stay in sync.
CMake installs the QML overrides together under
`${KDE_INSTALL_DATADIR}/klass/qml` (normally `/usr/share/klass/qml`).

`tools/install.sh` builds a shadow QML module from the installed
`/usr/lib/qt6/qml/org/kde/{desktop,breeze}` files (symlinking unmodified files,
copying these overrides and stripping the style plugin embedding lines from
`qmldir`) under `~/.local/share/lib/qt6/qml`, then prepends that directory to
`QML_IMPORT_PATH` through `environment.d` and `plasma-workspace/env`. It also
copies `qml/KlassPopup.js` beside the shadow `Menu.qml`, so keep that source
file as well as the per-style copies.
