import QtQuick
import QtCore as QC
import org.kde.kwin
import org.kde.plasma.core as PlasmaCore
import org.kde.plasma.components as PlasmaComponents3
import org.kde.plasma.extras as PlasmaExtras
import org.kde.kirigami as Kirigami

// The hotkey overlay (niri's "Important Hotkeys"), drawn as a Plasma popup: a title and a plain list, the key on the
// left and what it does on the right. A Qt.Popup window is the only kind of window drawn by a KWin script that gets
// the keyboard (KWin's popup grab), and KWin closes it on a click outside; the active window stays the same, so the
// focus is back where it was when it closes. KWin shows and hides the window itself (its blur follows the window).
Item {
    id: overlay

    // set by main.qml: HotkeyOverlay from main.js, a function that reads the rows, and what Enter on a row does
    property var hotkeys: null
    property var loadModel: null
    signal openAction(string name)
    // an action of another component: System Settings' Shortcuts page on that component
    signal openShortcuts(string component)

    property var rows: []
    // what a search looks through: the rows above and every other action of Klass with a key
    property var allRows: []
    // matches left out of the window while searching (only as many as the list holds are shown)
    property int hidden: 0
    property string query: searchField.text
    // the columns on screen: the rows that match the search, `perColumn` to a column
    property var view: []
    property var matches: []
    // the layout of the whole list, kept while searching so the window does not jump around
    property int columnCount: 1
    property int perColumn: 1
    // the widest key and title of each column of the whole list: the columns line up on their own
    property var fullColumns: []
    property real contentWidth: 0
    // while searching: the widest entry of the whole list or the search field, so the window does not jump on each key
    property real searchWidth: 0
    // the width of the columns on screen
    property real shownWidth: 0
    // the screen it opens on, set when it opens (KWin does not say when the active screen changes)
    property rect screenRect: Qt.rect(0, 0, 1280, 720)

    readonly property int rowHeight: Math.round(Kirigami.Units.gridUnit * 1.7)
    readonly property int keyPadding: Kirigami.Units.smallSpacing * 2
    readonly property int columnGap: Kirigami.Units.gridUnit * 2
    function columnWidth(column) {
        return column.key + keyPadding * 2 + Kirigami.Units.largeSpacing + column.title;
    }

    // the widest key and title of a list of rows
    function measure(list) {
        let key = 0;
        let title = 0;
        for (const row of list) {
            keyMetrics.text = row.keys.join(" + ");
            key = Math.max(key, keyMetrics.advanceWidth);
            titleMetrics.text = row.title;
            title = Math.max(title, titleMetrics.advanceWidth);
        }
        return { key: Math.ceil(key), title: Math.ceil(title) };
    }

    function chunks(list) {
        const result = [];
        for (let i = 0; i < list.length; i += perColumn) {
            result.push(list.slice(i, i + perColumn));
        }
        return result;
    }

    // the first start (see HotkeyOverlay.showNow); a file of Klass's own, as QSettings would rewrite all of kwinrc
    QC.Settings {
        id: store
        category: "HotkeyOverlay"
        location: QC.StandardPaths.writableLocation(QC.StandardPaths.GenericConfigLocation) + "/klassrc"
        property bool shown: false
    }
    property bool skipSetting: true
    // true while the window is up (the Store build's install offer waits for it to close)
    readonly property bool opened: dialog.visible

    function showAtStartupIfWanted(skip) {
        skipSetting = skip;
        if (hotkeys.showNow(skip, store.shown)) {
            open();
        }
    }

    function toggle() {
        if (dialog.visible) {
            close();
        } else {
            open();
        }
    }

    function open() {
        if (loadModel === null) {
            return;
        }
        if (Workspace.activeScreen) {
            screenRect = Workspace.activeScreen.geometry;
        }
        loadModel((model, all) => {
            overlay.rows = model;
            overlay.allRows = all ?? model;
            searchField.text = "";
            overlay.layoutAll();
            overlay.rebuild();
            if (!store.shown) {
                store.shown = true;
                store.sync();
            }
            dialog.visible = true;
            overlay.place();
            content.forceActiveFocus();
        });
    }

    function close() {
        dialog.visible = false;
    }

    // the columns of the whole list: as few as fit the screen, the same height each
    function layoutAll() {
        const room = screenRect.height * 0.8 - content.padding * 2 - Kirigami.Units.gridUnit * 3;
        const fit = Math.max(4, Math.floor(room / rowHeight));
        const widest = measure(rows);
        const wide = Math.max(1, Math.floor((screenRect.width * 0.92 - content.padding * 2 + columnGap) / (columnWidth(widest) + columnGap)));
        columnCount = Math.max(1, Math.min(wide, Math.ceil(rows.length / fit)));
        perColumn = Math.max(1, Math.ceil(rows.length / columnCount));
        fullColumns = chunks(rows).map(measure);
        searchWidth = Math.max(Math.min(columnWidth(widest), screenRect.width * 0.6 - content.padding * 2), Kirigami.Units.gridUnit * 16);
        contentWidth = fullColumns.reduce((sum, column) => sum + columnWidth(column), 0) + (fullColumns.length - 1) * columnGap;
    }

    function rebuild() {
        if (hotkeys === null) {
            return;
        }
        const all = hotkeys.filter(query.trim() === "" ? rows : allRows, query);
        // the window keeps the size of the whole list: the first matches fill it, the rest is a count
        const room = Math.max(columnCount * perColumn, 12);
        const found = query.trim() === "" ? all : all.slice(0, room);
        hidden = all.length - found.length;
        matches = found;
        view = chunks(found).map((list, i) => {
            const own = measure(list);
            const full = fullColumns[i] ?? own;
            return { rows: list, key: Math.max(own.key, full.key), title: Math.max(own.title, full.title) };
        });
        if (query.trim() === "") {
            shownWidth = contentWidth;
        } else {
            const shown = view.reduce((sum, column) => sum + columnWidth(column), 0) + (view.length - 1) * columnGap;
            shownWidth = view.length > 1 ? Math.max(searchWidth, shown) : searchWidth;
        }
        place();
    }

    onQueryChanged: rebuild()

    // centered on the screen with the focus (KWin's active output: the one of the pointer or of the focused window,
    // as Plasma's settings say)
    // from the size the content asks for, not the window's, which follows a moment later: the position and the size
    // then change together. Not while it closes: KWin fades the window out and it must stay as it is
    function place() {
        if (!dialog.visible) {
            return;
        }
        const area = screenRect;
        dialog.x = Math.round(area.x + (area.width - content.width) / 2);
        dialog.y = Math.round(area.y + (area.height - content.height) / 2);
    }

    function activate() {
        const row = matches[0];
        if (row === undefined) {
            return;
        }
        if (row.klass) {
            openAction(row.id);
        } else {
            openShortcuts(row.component);
        }
        close();
    }

    // Esc closes, like niri's (the window stays as it is while KWin fades it out); Enter opens the settings of the first match; the other keys are the search
    function handleKey(event) {
        if (event.key === Qt.Key_Escape) {
            close();
            event.accepted = true;
        } else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
            activate();
            event.accepted = true;
        } else if (!searchField.activeFocus && event.text !== "" && event.text.charCodeAt(0) >= 0x20
            && (event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier)) === 0) {
            searchField.text += event.text;
            searchField.forceActiveFocus();
            searchField.cursorPosition = searchField.text.length;
            event.accepted = true;
        }
    }

    TextMetrics {
        id: keyMetrics
        font: Kirigami.Theme.fixedWidthFont
    }
    TextMetrics {
        id: titleMetrics
        font: Kirigami.Theme.defaultFont
    }

    PlasmaCore.Dialog {
        id: dialog
        title: "klass-hotkeys"
        flags: Qt.Popup | Qt.FramelessWindowHint
        location: PlasmaCore.Types.Floating
        visible: false

        // plain positioners and sizes worked out from the rows: a Layout here and the Dialog, which sizes itself
        // from this item, size each other in a loop
        mainItem: FocusScope {
            id: content
            focus: true
            readonly property int padding: Kirigami.Units.gridUnit
            width: Math.max(overlay.shownWidth, Kirigami.Units.gridUnit * 14) + padding * 2
            height: padding * 2 + stack.height
            Keys.onPressed: (event) => overlay.handleKey(event)
            onWidthChanged: overlay.place()
            onHeightChanged: overlay.place()

            TapHandler {
                onTapped: overlay.close()
            }

            Column {
                id: stack
                x: content.padding
                y: content.padding
                width: parent.width - content.padding * 2
                spacing: Kirigami.Units.largeSpacing

                Kirigami.Heading {
                    id: heading
                    level: 3
                    font.weight: Font.Bold
                    // i18n: the title of the list of the most important keyboard shortcuts (niri's "Important Hotkeys")
                    text: i18nd("klass", "Important Hotkeys")
                    width: parent.width
                    horizontalAlignment: Text.AlignHCenter
                }

                PlasmaExtras.SearchField {
                    id: searchField
                    anchors.horizontalCenter: parent.horizontalCenter
                    width: Math.min(parent.width, Kirigami.Units.gridUnit * 16)
                    visible: text !== ""
                    onVisibleChanged: {
                        if (!visible) {
                            content.forceActiveFocus();
                        }
                    }
                    Keys.onPressed: (event) => overlay.handleKey(event)
                }

                Item {
                    width: parent.width
                    height: Math.max(overlay.rowHeight, overlay.view.length > 0 ? overlay.view[0].rows.length * overlay.rowHeight : 0) + (overlay.hidden > 0 ? overlay.rowHeight : 0)

                    Row {
                        id: columnsRow
                        anchors.horizontalCenter: parent.horizontalCenter
                        spacing: overlay.columnGap

                        Repeater {
                            model: overlay.view
                            delegate: Column {
                                id: columnItem
                                required property var modelData
                                required property int index

                                Repeater {
                                    model: columnItem.modelData.rows
                                    delegate: Item {
                                        id: rowItem
                                        required property var modelData
                                        required property int index
                                        width: overlay.view.length === 1 ? Math.min(overlay.columnWidth(columnItem.modelData), overlay.shownWidth) : overlay.columnWidth(columnItem.modelData)
                                        height: overlay.rowHeight

                                        // the row Enter opens while searching
                                        Rectangle {
                                            anchors.fill: parent
                                            anchors.margins: 1
                                            radius: Kirigami.Units.cornerRadius
                                            color: Kirigami.Theme.highlightColor
                                            opacity: 0.2
                                            visible: overlay.query !== "" && columnItem.index === 0 && rowItem.index === 0
                                        }
                                        Rectangle {
                                            visible: rowItem.modelData.keys.length > 0
                                            x: columnItem.modelData.key + overlay.keyPadding * 2 - width
                                            anchors.verticalCenter: parent.verticalCenter
                                            width: keyText.implicitWidth + overlay.keyPadding * 2
                                            height: Math.round(overlay.rowHeight * 0.8)
                                            radius: Kirigami.Units.cornerRadius
                                            color: Qt.alpha(Kirigami.Theme.textColor, 0.1)
                                            PlasmaComponents3.Label {
                                                id: keyText
                                                anchors.centerIn: parent
                                                font: Kirigami.Theme.fixedWidthFont
                                                text: rowItem.modelData.keys.join(" + ")
                                            }
                                        }
                                        PlasmaComponents3.Label {
                                            x: columnItem.modelData.key + overlay.keyPadding * 2 + Kirigami.Units.largeSpacing
                                            anchors.verticalCenter: parent.verticalCenter
                                            width: rowItem.width - x
                                            elide: Text.ElideRight
                                            text: rowItem.modelData.title
                                            opacity: rowItem.modelData.keys.length > 0 ? 1 : 0.6
                                        }
                                    }
                                }
                            }
                        }
                    }

                    PlasmaComponents3.Label {
                        visible: overlay.hidden > 0
                        anchors.bottom: parent.bottom
                        anchors.horizontalCenter: parent.horizontalCenter
                        // i18n: below the list when it is cut off; %1 is the number of shortcuts that are not shown
                        text: i18ndp("klass", "%1 more, type to narrow down", "%1 more, type to narrow down", overlay.hidden)
                        opacity: 0.6
                    }

                    PlasmaComponents3.Label {
                        visible: overlay.matches.length === 0
                        anchors.centerIn: parent
                        // i18n: shown in the list of keyboard shortcuts when nothing is found / when there are none
                        text: overlay.query !== "" ? i18nd("klass", "No hotkey matches") : i18nd("klass", "No hotkeys")
                        opacity: 0.7
                    }
                }
            }
        }
    }
}
