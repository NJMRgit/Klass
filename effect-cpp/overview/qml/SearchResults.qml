/*
    KRunner's results under the overview's search field. License: GPL-3.0-or-later.

    The list is Plasma's own (Milou), the one KRunner and Plasma's Overview show, so it follows System Settings > Plasma Search.
    It is a file of its own, loaded on the first search: without Milou installed only the results are missing, not the overview.
*/
import QtQuick
import org.kde.kirigami as Kirigami
import org.kde.milou as Milou

Kirigami.ShadowedRectangle {
    id: panel
    required property QtObject effect
    required property real maxHeight
    readonly property real pad: Kirigami.Units.smallSpacing

    Kirigami.Theme.colorSet: Kirigami.Theme.View
    Kirigami.Theme.inherit: false
    readonly property color themeBackground: Kirigami.Theme.backgroundColor
    // Klass's Glass colour scheme makes BackgroundNormal almost transparent and leaves the blur to the compositor
    // behind a window. This panel lives inside the overview scene, where there is no window blur to reveal: give it
    // its own frosted backing layer so the results never float directly over the wallpaper.
    color: Qt.rgba(themeBackground.r, themeBackground.g, themeBackground.b, Math.max(themeBackground.a, 0.88))
    radius: Kirigami.Units.cornerRadius
    border.width: 1
    border.color: Qt.rgba(Kirigami.Theme.textColor.r, Kirigami.Theme.textColor.g, Kirigami.Theme.textColor.b, 0.12)
    shadow.size: Kirigami.Units.gridUnit
    shadow.color: Qt.rgba(0, 0, 0, 0.4)

    height: Math.min(maxHeight, list.contentHeight + 2 * pad)
    visible: list.count > 0

    function move(down) {
        if (list.count > 0) {
            down ? list.incrementCurrentIndex() : list.decrementCurrentIndex();
        }
    }
    // Enter before the first result is there runs it when it comes (Milou does that itself)
    function run(event) {
        list.runCurrentIndex(event);
    }

    // clicks and the wheel stop here instead of reaching the windows and desktops under the panel
    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.AllButtons
        hoverEnabled: true
        onWheel: wheel => { wheel.accepted = true; }
    }

    Milou.ResultsView {
        id: list
        anchors.fill: parent
        anchors.margins: panel.pad
        clip: true
        // the keyboard focus stays in the search field
        activeFocusOnTab: false
        // only bound once the model is made, like in Plasma's Overview
        property bool ready: false
        queryString: ready ? panel.effect.searchText : ""
        Component.onCompleted: ready = true
        onActivated: panel.effect.requestClose()
        onUpdateQueryString: (text, cursorPosition) => { panel.effect.searchText = text; }
    }
}
