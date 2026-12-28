import QtQuick 6.0
import QtQuick.Window 6.0 as QtWin
import org.kde.kwin 3.0
import "Panels.js" as Panels

// niri's tab indicator of a tabbed column: a strip beside the column, split into one segment per tab.
// Like Ring, it is a frameless, transparent, input-transparent window that sits below every other window,
// and it leaves out the parts that a panel above the windows covers.
QtWin.Window {
    id: indicator

    property string tag: "0"
    // info.tabs: niri's tab_rects in screen coordinates (the window covers their bounding box, info.x/y/width/height)
    property var info: ({ x: 0, y: 0, width: 1, height: 1, vertical: true, count: 1, active: 0, tabs: [] })
    property real cornerRadius: 0
    property color activeColor: "#7fc8ff"
    property color inactiveColor: "#505050"
    property bool wanted: true

    property var kw: null
    property var lastActive: null

    // what the panel's strut leaves of its screen
    function panelArea(panel) {
        return Workspace.clientArea(Workspace.MaximizeArea, panel);
    }

    // bumped by main.qml when the stacking order changes (KWin sends no signal when Workspace.stackingOrder changes), see Ring
    property int windowsTick: 0

    // what is left of the window after the panels (and notifications, popups) above the windows are taken off;
    // updated by hand, not a binding, see Ring
    property var parts: []
    function updateParts() {
        if (!wanted) {
            watchCovering([]);
            return;
        }
        if (!Panels.hasStacking()) {
            return;
        }
        const above = Panels.above(null, panelArea);
        watchCovering(above.windows);
        const next = Panels.visibleParts(info.x, info.y, width, height, above.covers);
        if (!Panels.sameRects(parts, next)) {
            parts = next;
        }
    }
    // panels slide in and out and float or defloat on their own: the windows that cover the ring are watched, and
    // `parts` is worked out again when one of them moves, resizes, hides or shows
    property var watched: []
    function watchCovering(list) {
        if (list.length === watched.length && list.every((w, i) => w === watched[i])) {
            return;
        }
        for (const w of watched) {
            unwatch(w);
        }
        for (const w of list) {
            w.frameGeometryChanged.connect(updateParts);
            w.minimizedChanged.connect(updateParts);
            w.hiddenChanged.connect(updateParts);
        }
        watched = list;
    }
    function unwatch(w) {
        try {
            w.frameGeometryChanged.disconnect(updateParts);
            w.minimizedChanged.disconnect(updateParts);
            w.hiddenChanged.disconnect(updateParts);
        } catch (e) {
            // the window is already gone
        }
    }
    Component.onDestruction: watchCovering([])

    onWindowsTickChanged: updateParts()
    onInfoChanged: updateParts()
    onWidthChanged: updateParts()
    onHeightChanged: updateParts()

    title: "klass-ring-tab-" + tag + "#"
    flags: Qt.FramelessWindowHint | Qt.WindowTransparentForInput | Qt.WindowDoesNotAcceptFocus | Qt.Tool
    color: "transparent"
    x: info.x
    y: info.y
    width: Math.max(1, info.width)
    height: Math.max(1, info.height)

    Repeater {
        model: indicator.parts
        Item {
            id: part
            readonly property var area: modelData
            x: area.x
            y: area.y
            width: area.width
            height: area.height
            clip: true
            Repeater {
                model: indicator.info.tabs ?? []
                Rectangle {
                    x: modelData.x - indicator.info.x - part.area.x
                    y: modelData.y - indicator.info.y - part.area.y
                    width: modelData.width
                    height: modelData.height
                    radius: indicator.cornerRadius
                    color: index === indicator.info.active ? indicator.activeColor : indicator.inactiveColor
                }
            }
        }
    }

    onWantedChanged: {
        if (wanted) {
            updateParts();
            show();
        } else {
            hide();
            updateParts();
        }
    }
    Component.onCompleted: if (wanted) show()

    function attach(w) {
        kw = w;
        w.skipTaskbar = true;
        w.skipPager = true;
        w.skipSwitcher = true;
        w.noBorder = true;
        w.keepBelow = true;
        w.onAllDesktops = true;
    }

    Connections {
        target: Workspace
        // hiding the indicator closes its KWin window and showing it makes a new one, so every
        // window with the indicator's title is its window now (not only the first one), or one
        // that was hidden once stays unattached. KWin disambiguates duplicate captions with
        // " <2>"; "klass-ring-tab-0#" must not match "klass-ring-tab-0#10" (titles end in #).
        function onWindowAdded(w) {
            if (w.caption === indicator.title || w.caption.indexOf(indicator.title + " <") === 0) {
                indicator.attach(w);
            }
        }
        function onWindowRemoved(w) {
            if (w === indicator.kw) {
                indicator.kw = null;
            }
        }
        function onWindowActivated(w) {
            if (w === null || w !== indicator.kw) {
                indicator.lastActive = w;
            } else if (indicator.lastActive !== null) {
                Workspace.activeWindow = indicator.lastActive; // never keep focus on the indicator
            }
        }
    }
}
