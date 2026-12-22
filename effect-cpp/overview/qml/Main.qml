/*
    Kiri overview scene. License: GPL-3.0-or-later.

    Draws niri's overview: every desktop zoomed out and stacked vertically, windows where Kiri placed them (the layout
    JSON comes from the Kiri script through the effect). The geometry follows niri's src/layout/monitor.rs:
      workspace size = view size * zoom, gap = view height * 0.1 * zoom, the active one centred, the backdrop #262626,
      zoom goes from 1 to 0.5 with the open/close spring (run by the effect, `progress`).
    The search field and the wallpaper under each desktop are Plasma's.
*/
import QtQuick
import QtQuick.Effects
import org.kde.kirigami as Kirigami
import org.kde.kwin as KWinComponents
import org.kde.plasma.extras as PlasmaExtras

FocusScope {
    id: root
    focus: true

    readonly property QtObject effect: KWinComponents.SceneView.effect
    readonly property QtObject targetScreen: KWinComponents.SceneView.screen
    // SceneView.currentDesktop is KWin 6.7 (per-screen desktops); 6.6 has the one current desktop
    property QtObject currentDesktop: KWinComponents.SceneView.currentDesktop ?? KWinComponents.Workspace.currentDesktop
    readonly property string outName: targetScreen ? targetScreen.name : ""
    // this screen's own position among the desktops (each screen has one when the desktops are per screen)
    readonly property real wsIndex: { effect.wsIndex; return effect.wsIndexOf(outName); }

    // niri's output { backdrop-color } wins over the overview's
    readonly property color backdropColor: { effect.backdropColor; return effect.backdropFor(targetScreen ? targetScreen.name : ""); }
    readonly property color hintColor: effect.hintColor
    readonly property color ringColor: effect.ringColor
    // the colour scheme's warning colour, the task manager's for attention; Breeze's orange when the scheme's is grey
    readonly property color attentionColor: Kirigami.Theme.neutralTextColor.hslSaturation >= 0.4 ? Kirigami.Theme.neutralTextColor : "#f67400"
    function highlightAlpha(a) {
        const c = Kirigami.Theme.highlightColor;
        return Qt.rgba(c.r, c.g, c.b, a);
    }
    readonly property real moveThreshold: 256 // layout px of pointer travel (scaled by the zoom)
    readonly property real moveAlpha: 1 // the held window stays fully opaque, so it always reads as on top (niri uses 0.75)
    // the screen's scale: KWin's blur works in device pixels
    readonly property real dpr: Screen.devicePixelRatio > 0 ? Screen.devicePixelRatio : 1

    // counts the desktop windows (the wallpaper) that came or went, e.g. plasmashell restarting
    property int deskGen: 0
    Connections {
        target: KWinComponents.Workspace
        function onWindowAdded(w) { if (w && w.desktopWindow) root.deskGen++; }
        function onWindowRemoved(w) { if (w && w.desktopWindow) root.deskGen++; }
    }
    // a DesktopBackground only looks its window up once, so it is made again when the desktop windows change
    component DeskWall: Loader {
        id: dw
        property QtObject desk
        readonly property int gen: root.deskGen
        sourceComponent: bgComp
        onGenChanged: { sourceComponent = null; sourceComponent = bgComp; }
        Component {
            id: bgComp
            KWinComponents.DesktopBackground {
                anchors.fill: parent
                activity: KWinComponents.Workspace.currentActivity
                desktop: dw.desk
                outputName: root.outName
            }
        }
    }

    // a piece of a desktop's shadow (niri's workspace-shadow): the shadowed desktop `box`, cut to px, py, pw, ph of it
    component WsShadowPart: Item {
        id: part
        required property Item box
        required property real px
        required property real py
        required property real pw
        required property real ph
        x: px; y: py; width: pw; height: ph
        clip: true
        Kirigami.ShadowedRectangle {
            x: -part.px
            y: -part.py
            width: part.box.width
            height: part.box.height
            // square desktops keep the old black filling; rounded ones get only the shadow, a filling would show through the
            // wallpaper's antialiased rounded corners as a dark ring
            color: root.effect.desktopCornerRadius > 0 ? "transparent" : "black"
            radius: root.deskRadius
            shadow.size: Math.max(0, root.effect.shadowSoftness + root.effect.shadowSpread) * root.shadowK
            shadow.xOffset: root.effect.shadowOffsetX * root.shadowK
            shadow.yOffset: root.effect.shadowOffsetY * root.shadowK
            shadow.color: Qt.rgba(root.effect.shadowColor.r, root.effect.shadowColor.g, root.effect.shadowColor.b, root.effect.shadowColor.a * root.pc)
        }
    }

    // The window shadow of the normal view, drawn the same (kiri_decorations' shader, its size, offset and spread scaled with the
    // tile): it is there in every frame of the opening and closing, so the hand-over has nothing to pop in. Put in an item that
    // has the window's frame size; it lies under the item's other children.
    component WinShadow: Loader {
        id: sh
        property bool shown: false
        property bool litActive: false
        property real radius: 0
        readonly property real fw: parent.width
        readonly property real fh: parent.height
        readonly property real dev: 1 / root.dpr
        function ceilPx(v) { return Math.ceil(v / dev - 1e-6) * dev; }
        readonly property real sigma: root.effect.winShadowSoftness / 2 * root.zm
        readonly property real reach: ceilPx(sigma * 3)
        readonly property real spread: (root.effect.winShadowSpread < 0 ? -1 : 1) * ceilPx(Math.abs(root.effect.winShadowSpread) * root.zm)
        readonly property real offX: ceilPx(root.effect.winShadowOffsetX * root.zm) - spread
        readonly property real offY: ceilPx(root.effect.winShadowOffsetY * root.zm) - spread
        readonly property real boxW: spread >= 0 ? fw + 2 * spread : Math.max(0, fw - 2 * -spread)
        readonly property real boxH: spread >= 0 ? fh + 2 * spread : Math.max(0, fh - 2 * -spread)
        readonly property real rad: Math.min(radius, Math.min(fw, fh) / 2)
        active: shown && root.effect.winShadowOn
        z: -1
        x: Math.min(0, offX) - reach
        y: Math.min(0, offY) - reach
        width: Math.max(fw, offX + boxW) + reach - x
        height: Math.max(fh, offY + boxH) + reach - y
        sourceComponent: ShaderEffect {
            property vector2d size: Qt.vector2d(width, height)
            // in this item's px: the item starts at (x, y) of the frame
            property vector4d box: Qt.vector4d(sh.offX - sh.x, sh.offY - sh.y, sh.boxW, sh.boxH)
            property real boxRadius: sh.rad > 0 ? Math.max(0, sh.rad + sh.spread) : 0
            property real sigma: sh.sigma
            property vector4d window: Qt.vector4d(-sh.x, -sh.y, sh.fw, sh.fh)
            property real windowRadius: sh.rad
            property real cutout: root.effect.winShadowBehind ? 0 : 1
            property color color: sh.litActive ? root.effect.winShadowColor : root.effect.winShadowInactiveColor
            property real pixel: sh.dev
            fragmentShader: "shadow.frag.qsb"
        }
    }

    // one pass of KWin's dual Kawase blur: reads `input` (inSize px) and draws it at outSize, half or twice the size
    component KawasePass: Item {
        id: kp
        property var input
        property bool up: false
        property bool on: true
        property size inSize
        property size outSize
        property real offset: 1
        readonly property alias tex: out
        ShaderEffect {
            id: fx
            width: kp.on ? kp.outSize.width : 1
            height: kp.on ? kp.outSize.height : 1
            visible: false
            property var src: kp.input
            property real offset: kp.offset
            property vector2d halfpixel: Qt.vector2d(0.5 / kp.inSize.width, 0.5 / kp.inSize.height)
            fragmentShader: kp.up ? "kawase_up.frag.qsb" : "kawase_down.frag.qsb"
        }
        ShaderEffectSource {
            id: out
            sourceItem: kp.on ? fx : null
            textureSize: kp.on ? kp.outSize : Qt.size(1, 1)
            hideSource: true
            visible: false
        }
    }

    property var lay: ({ screen: { x: 0, y: 0, w: 1, h: 1 }, current: 0, active: "", desktops: [] })
    readonly property real p: effect.progress
    readonly property real pc: Math.max(0, Math.min(1, effect.progress))
    readonly property real zm: 1 - p * (1 - effect.zoom)
    readonly property real wsW: width * zm
    readonly property real wsH: height * zm
    readonly property real gap: height * 0.1 * zm
    readonly property real x0: (width - wsW) / 2
    readonly property bool mine: lay.desktops.length > 0 && targetScreen !== null
        && Math.round(targetScreen.geometry.x) === Math.round(lay.screen.x)
        && Math.round(targetScreen.geometry.y) === Math.round(lay.screen.y)
    readonly property string query: effect.searchText.toLowerCase()
    // the desktop shadow's scale: niri's values are for 1080 px, sized for the open zoom
    readonly property real shadowK: (height / 1080) * effect.zoom
    // overviewDesktopCornerRadius, scaled with the zoom like the windows' corners and grown from square with the opening, so the
    // hand-over to the real (square) screen does not pop
    readonly property real deskRadius: Math.min(effect.desktopCornerRadius * zm * pc, Math.min(wsW, wsH) / 2)

    function wsY(i) {
        return (height - wsH) / 2 + (i - wsIndex) * (wsH + gap);
    }
    function offsetOf(did, scroll) {
        const o = effect.viewOffsets[outName + "/" + did];
        return o === undefined ? scroll : o;
    }

    // the corner radius or the blur setting changed: look at every window again
    Connections {
        target: root.effect
        function onOptionsChanged() { root.syncModel(); }
    }

    // a window changed size or shadow after the layout was made: its tile crops the thumbnail to the frame again
    Connections {
        target: root.effect
        function onWindowLookChanged(windowId) {
            const key = windowId.replace(/[{}]/g, "");
            for (let i = 0; i < winModel.count; i++) {
                const w = winModel.get(i);
                if (w.wid.replace(/[{}]/g, "") !== key) {
                    continue;
                }
                const k = root.effect.tileLook(w.wid);
                const c = k.crop || [0, 0, 1, 1];
                if (w.cx !== c[0] || w.cy !== c[1] || w.cw !== c[2] || w.ch !== c[3] || w.bare !== (k.bare === true)) {
                    winModel.set(i, { cx: c[0], cy: c[1], cw: c[2], ch: c[3], bare: k.bare === true, shadow: k.shadow === true });
                }
            }
        }
    }

    // The tiles' springs. A number that follows its target with niri's spring when the layout moves it (window-movement for a
    // position, window-resize for a size). Like niri's animate_move_*_from and kiri_motion, a retarget starts from the value
    // it has now, at rest. `live` false (or animations off) makes it jump. The effect steps all of them once per frame, on
    // the clock of the view's scroll, and only while one is moving.
    component Glider: QtObject {
        id: g
        property real target: 0
        property bool live: false
        property bool resize: false
        property real value: target
        property int handle: -1
        onTargetChanged: {
            if (!live) {
                finish();
                value = target;
                return;
            }
            glide();
        }
        function finish() {
            if (handle >= 0) {
                root.effect.glideFree(handle);
                handle = -1;
            }
        }
        function jump(v) {
            finish();
            value = v;
        }
        // from where the value is now to the target, the spring starting this frame
        function glide() {
            finish();
            if (value === target) {
                return;
            }
            const h = root.effect.glideStart(resize ? 1 : 0, value, target);
            if (h < 0) {
                value = target;
                return;
            }
            handle = h;
        }
        property Connections stepper: Connections {
            target: root.effect
            function onGlideTick() {
                if (g.handle < 0) {
                    return;
                }
                if (root.effect.glideDone(g.handle)) {
                    g.value = g.target;
                    g.finish();
                } else {
                    g.value = root.effect.glideValue(g.handle);
                }
            }
        }
        Component.onDestruction: finish()
    }

    // A window-open (kind 2) or window-close (kind 3) of a tile: `value` runs 0 -> 1 on niri's curve and the effect's frame clock,
    // from the moment it is asked for; `finished` comes when it is over. Animations off (or no time at all) end it at once.
    component Timed: QtObject {
        id: tm
        property int kind: 2
        property real value: 0
        property bool running: false
        property int handle: -1
        signal finished()
        function start() {
            stop();
            value = 0;
            const h = root.effect.glideStart(kind, 0, 1);
            if (h < 0) {
                value = 1;
                finished();
                return;
            }
            handle = h;
            running = true;
        }
        function stop() {
            if (handle >= 0) {
                root.effect.glideFree(handle);
                handle = -1;
            }
            running = false;
        }
        property Connections stepper: Connections {
            target: root.effect
            function onGlideTick() {
                if (tm.handle < 0) {
                    return;
                }
                if (root.effect.glideDone(tm.handle)) {
                    // it stays at 1 (and `running`), so the last frame is the animation's end, not a blink back to the start
                    tm.value = 1;
                    root.effect.glideFree(tm.handle);
                    tm.handle = -1;
                    tm.finished();
                } else {
                    tm.value = root.effect.glideValue(tm.handle);
                }
            }
        }
        Component.onDestruction: stop()
    }

    ListModel { id: winModel }
    property var modelIndex: ({})

    // the desktops (by index) that have a window to blur behind
    property var blurDesktops: []

    function flatten(l) {
        const out = [];
        const blurs = [];
        const look = w => {
            const k = effect.tileLook(w.id);
            const c = k.crop || [0, 0, 1, 1];
            return { blur: k.blur, round: k.round, bare: k.bare === true, shadow: k.shadow === true, cx: c[0], cy: c[1], cw: c[2], ch: c[3] };
        };
        l.desktops.forEach((d, di) => {
            d.cols.forEach((c, ci) => {
                c.wins.forEach((w, wi) => {
                    const k = look(w);
                    out.push({ wid: w.id, did: d.id, di: di, lscroll: d.scroll,
                        rx: w.x - l.screen.x, ry: w.y - l.screen.y, rw: w.w, rh: w.h, col: ci, row: wi,
                        colw: c.w, floating: false, shown: !c.tab || w.top === true, active: w.id === l.active, title: w.t || "", cls: w.c || "",
                        blur: k.blur, round: k.round, bare: k.bare, shadow: k.shadow, cx: k.cx, cy: k.cy, cw: k.cw, ch: k.ch });
                    blurs[di] = blurs[di] || (k.blur && (!c.tab || w.top === true));
                });
            });
            (d.floats || []).forEach((w, wi) => {
                const k = look(w);
                out.push({ wid: w.id, did: d.id, di: di, lscroll: d.scroll,
                    rx: w.x - l.screen.x, ry: w.y - l.screen.y, rw: w.w, rh: w.h, col: -1, row: wi,
                    colw: 0, floating: true, shown: true, active: w.id === l.active, title: w.t || "", cls: w.c || "",
                    blur: k.blur, round: k.round, bare: k.bare, shadow: k.shadow, cx: k.cx, cy: k.cy, cw: k.cw, ch: k.ch });
                blurs[di] = blurs[di] || k.blur;
            });
        });
        blurDesktops = blurs;
        return out;
    }

    function syncModel() {
        const want = flatten(lay);
        const seen = {};
        want.forEach(w => { seen[w.wid] = true; });
        for (let i = winModel.count - 1; i >= 0; i--) {
            const row = winModel.get(i);
            if (seen[row.wid]) {
                continue;
            }
            // a window that was closed (not moved elsewhere) plays niri's window-close where it was; its tile removes itself
            // when that is over, and the rest of the layout slides meanwhile
            if (p > 0 && effect.windowGone(row.wid) && effect.closeDuration() > 0) {
                closeTile(row.wid);
            } else if (!row.closing || p <= 0) {
                winModel.remove(i);
            }
        }
        const idx = {};
        for (let i = 0; i < winModel.count; i++) {
            idx[winModel.get(i).wid] = i;
        }
        want.forEach(w => {
            if (idx[w.wid] === undefined) {
                winModel.append(Object.assign({ closing: false }, w));
            } else {
                winModel.set(idx[w.wid], w);
            }
        });
    }

    function closeTile(wid) {
        for (let i = 0; i < winModel.count; i++) {
            if (winModel.get(i).wid === wid) {
                if (!winModel.get(i).closing) {
                    winModel.setProperty(i, "closing", true);
                }
                return;
            }
        }
    }

    function removeRow(wid) {
        for (let i = 0; i < winModel.count; i++) {
            if (winModel.get(i).wid === wid) {
                winModel.remove(i);
                return;
            }
        }
    }

    function applyStartRects() {
        const r = effect.startRects;
        for (let i = 0; i < tiles.count; i++) {
            const t = tiles.itemAt(i);
            if (t && r[t.wid] !== undefined) {
                t.startFrom(r[t.wid]);
            }
        }
    }

    function tileOf(wid) {
        for (let i = 0; i < tiles.count; i++) {
            const t = tiles.itemAt(i);
            if (t && t.wid === wid) {
                return t;
            }
        }
        return null;
    }

    // whether the tiles animate layout changes
    function setTilesReady(on) {
        for (let i = 0; i < tiles.count; i++) {
            const t = tiles.itemAt(i);
            if (t) {
                t.ready = on;
            }
        }
    }

    function reload() {
        // the dropped window is still where the pointer let go: the offset that keeps it there eases away with the layout's animation
        const held = dropHold !== "" ? tileOf(dropHold) : null;
        const hx = held ? held.x : 0, hy = held ? held.y : 0;
        // one dropped on a minimap card is hidden: its springs jump to the new place, and it fades in there
        const landing = held !== null && dropPending && cardDrop === dropHold;
        if (landing) {
            held.ready = false;
        }
        try {
            let l = JSON.parse(effect.layout);
            if (l.screens) {
                // one layout per screen: this scene shows the one of its own screen
                const g = targetScreen.geometry;
                l = l.screens.find(s => Math.round(s.screen.x) === Math.round(g.x) && Math.round(s.screen.y) === Math.round(g.y))
                    || { screen: { x: 0, y: 0, w: 1, h: 1 }, current: 0, active: "", desktops: [] };
            }
            lay = l;
            // A layout that comes while nothing is shown is where an opening starts: the tiles are still where the last
            // opening left them, and must go straight to their places instead of sliding there from a stale layout
            const fresh = root.p <= 0;
            if (fresh) {
                setTilesReady(false);
            }
            syncModel();
            if (fresh) {
                Qt.callLater(() => setTilesReady(true));
            }
            if (dragWid !== "") {
                updateHint();
            }
        } catch (e) {
            console.warn("kiri overview: bad layout", e);
        }
        if (landing) {
            cardDrop = "";
            dropPending = false;
            holdTimer.interval = 350;
            holdTimer.restart();
            Qt.callLater(() => {
                held.ready = true;
                held.fadeIn();
            });
        } else if (held && dropPending) {
            held.settleAnim = false;
            held.offX = hx - (held.x - held.shownOffX);
            held.offY = hy - (held.y - held.shownOffY);
            held.settleAnim = true;
            held.offX = 0;
            held.offY = 0;
            dropPending = false;
            holdTimer.interval = 350;
            holdTimer.restart();
        }
    }

    Connections {
        target: root.effect
        function onLayoutChanged() { root.reload(); }
        // a closed window's tile starts its close animation on this very frame, the layout without it follows
        function onWindowClosed(windowId) { if (root.p > 0) root.closeTile(windowId); }
        function onStartRectsChanged() { Qt.callLater(root.applyStartRects); }
        // only a real open or close touches a drag: gesture frames emit this signal too
        function onClosingChanged() {
            const closing = root.effect.closing;
            if (closing === root.lastClosing) {
                return;
            }
            root.lastClosing = closing;
            if (root.dragWid !== "") {
                root.dlog("end: overview " + (closing ? "closing" : "opened"));
                root.abandonDrag();
            }
            if (!closing) {
                root.forceActiveFocus();
            }
        }
        // The cached view's window keeps Qt's keyboard focus after the overview stops (KWin only unmaps it), and with it
        // the focused search field, which accepts input methods: KWin's input method then counts as active for good and
        // routes every physical key through the virtual keyboard (issue 108). So the focus is let go on stop and taken on start.
        function onDeactivated() { root.focus = false; }
        function onActivated() { root.forceActiveFocus(); }
        // the drag follows the pointer and the left button as KWin reports them, not a Qt pointer grab
        function onPointerChanged() {
            if ((root.dragWid !== "" || root.pressWid !== "") && root.targetScreen) {
                const g = root.targetScreen.geometry, p = root.effect.pointerPos;
                root.dragX = p.x - g.x;
                root.dragY = p.y - g.y;
                if (root.pressWid !== "" && root.dragWid === "") {
                    root.pressMoved();
                } else {
                    root.updateHint();
                }
            }
        }
        // the touchpad's window-drag (kiri_swipe): a virtual pointer carries a tile, the drag is the mouse's own
        function onTouchBegan() { root.touchBegin(); }
        function onTouchMoved() { root.touchMoved(); }
        function onTouchEnded(cancelled) { root.touchEnded(cancelled); }
        function onLeftHeldChanged() {
            if (root.effect.leftHeld) {
                return;
            }
            root.dragCancelled = false;
            root.pressWid = "";
            root.pressTile = null;
            if (root.dragWid !== "") {
                root.dlog("end: left button up");
                root.dropHeld();
            }
        }
    }
    Component.onCompleted: {
        if (effect.layout !== "") {
            reload();
            Qt.callLater(applyStartRects);
        }
        forceActiveFocus();
    }

    // the windows of column `c` without the dragged one share the column's height as in niri; the hint and the tiles use these rects
    function filled(d, c, dragWid) {
        const rest = c.wins.filter(w => w.id !== dragWid);
        if (rest.length === c.wins.length || rest.length === 0 || c.tab) {
            return rest;
        }
        const total = rest.reduce((sum, w) => sum + w.h, 0);
        const k = total > 0 ? (d.area[3] - d.gapV * (rest.length - 1)) / total : 1;
        let y = d.area[1];
        return rest.map(w => {
            const r = { id: w.id, x: w.x, y: y, w: w.w, h: w.h * k };
            y += r.h + d.gapV;
            return r;
        });
    }

    // niri's insert position (like ClientManager.insertTarget), in layout space
    function insertTarget(d, cur, dragWid) {
        const sx = lay.screen.x, sy = lay.screen.y;
        const gapH = d.gapH, gapV = d.gapV;
        const cols = [];
        let shift = 0;
        d.cols.forEach(c => {
            const wins = filled(d, c, dragWid);
            if (wins.length === 0) {
                shift += c.w + gapH;
            } else {
                cols.push({ x: c.x - sx - shift, w: c.w, tab: c.tab, wins: wins });
            }
        });
        const ay = d.area[1] - sy, ah = d.area[3];
        if (cols.length === 0) {
            return { col: 0, tile: -1, rect: null };
        }
        const xs = cols.map(c => c.x - gapH / 2);
        xs.push(cols[cols.length - 1].x + cols[cols.length - 1].w + gapH / 2);
        let closest = 0;
        for (let i = 1; i < xs.length; i++) {
            if (Math.abs(xs[i] - cur.x) < Math.abs(xs[closest] - cur.x)) {
                closest = i;
            }
        }
        let columnIndex = -1;
        for (let i = 0; i < cols.length; i++) {
            if (cur.x >= xs[i]) {
                columnIndex = i;
            }
        }
        let tileGap = null;
        if (columnIndex >= 0 && cur.x < xs[cols.length]) {
            const c = cols[columnIndex];
            if (c.tab) {
                const top = c.wins[0].y - sy - gapV / 2;
                const bottom = c.wins[0].y - sy + c.wins[0].h + gapV / 2;
                tileGap = Math.abs(top - cur.y) <= Math.abs(bottom - cur.y)
                    ? { index: 0, distance: Math.abs(top - cur.y), y: top + gapV / 2 }
                    : { index: 1, distance: Math.abs(bottom - cur.y), y: bottom - gapV / 2 };
            } else {
                let y = ay - gapV / 2;
                for (let j = 0; j <= c.wins.length; j++) {
                    const distance = Math.abs(y - cur.y);
                    if (tileGap === null || distance < tileGap.distance) {
                        tileGap = { index: j, distance: distance, y: y + gapV / 2 };
                    }
                    if (j < c.wins.length) {
                        y += c.wins[j].h + gapV;
                    }
                }
            }
        }
        const columnDistance = Math.abs(xs[closest] - cur.x);
        if (tileGap !== null && columnDistance > tileGap.distance) {
            const c = cols[columnIndex];
            const count = c.tab ? 1 : c.wins.length;
            let h = 150, y = tileGap.y;
            if (tileGap.index === 0) {
            } else if (tileGap.index === count) {
                y = tileGap.y - 150 - gapV;
                if (c.tab) {
                    y = tileGap.y + gapV / 2 - 150;
                }
            } else {
                h = 300;
                y = tileGap.y - gapV / 2 - 150;
            }
            return { col: columnIndex, tile: tileGap.index, rect: { x: c.x, y: y, w: c.w, h: h } };
        }
        let hx = xs[closest] + gapH / 2 - 150 - gapH / 2;
        if (closest === 0) {
            hx = xs[0] + gapH / 2 - 300 - gapH;
        } else if (closest === cols.length) {
            hx = xs[closest] + gapH / 2;
        }
        return { col: closest, tile: -1, rect: { x: hx, y: ay + gapV, w: 300, h: ah - gapV * 2 } };
    }

    property string dragWid: ""
    property string dropHold: ""
    property bool dropPending: false
    Timer {
        id: holdTimer
        interval: 700
        onTriggered: {
            const t = root.dropHold !== "" ? root.tileOf(root.dropHold) : null;
            root.dropPending = false;
            root.dropHold = "";
            root.cardDrop = "";
            if (t) {
                t.settleAnim = true;
                t.offX = 0;
                t.offY = 0;
                t.fadeIn();
            }
        }
    }
    // a window dropped on a minimap card, until its new layout has come: then it jumps there instead of flying across the rows
    property string cardDrop: ""
    // the held window shrinking and fading into the card it was dropped on, from where the pointer let go to the card's middle
    property string sinkWid: ""
    property real sinkDX: 0
    property real sinkDY: 0
    property real sinkT: 0
    function sinkInto(i) {
        sinkAnim.stop();
        sinkDX = minimap.restX + minimap.pad + minimap.cardW / 2 - dragX;
        sinkDY = minimap.y + minimap.pad + i * (minimap.cardH + minimap.spacing) + minimap.cardH / 2 - dragY;
        sinkT = 0;
        sinkWid = dragWid;
        sinkAnim.start();
    }
    NumberAnimation {
        id: sinkAnim
        target: root
        property: "sinkT"
        from: 0
        to: 1
        duration: Math.max(0, root.effect.animMs(200))
        easing.type: Easing.InCubic
        onFinished: root.sinkWid = ""
    }
    property bool dragFloating: false
    // The held tiled window's opacity: it fades to moveAlpha as the drag starts and back as it ends, with the spring the normal
    // view fades a dragged window with (DecorationsEffect::fadeTo), instead of jumping
    readonly property real dragAlphaTarget: dragWid !== "" && !dragFloating ? moveAlpha : 1
    property real dragAlphaFrom: 1
    property real dragAlphaTo: 1
    property real dragAlphaMs: 0
    readonly property real dragAlpha: dragAlphaTo + (dragAlphaFrom - dragAlphaTo) * effect.moveCurve(dragAlphaMs)
    onDragAlphaTargetChanged: {
        const now = dragAlpha;
        dragAlphaAnim.stop();
        dragAlphaFrom = now;
        dragAlphaTo = dragAlphaTarget;
        dragAlphaMs = 0;
        dragAlphaAnim.duration = Math.max(0, effect.moveDuration());
        dragAlphaAnim.to = dragAlphaAnim.duration;
        dragAlphaAnim.start();
    }
    NumberAnimation {
        id: dragAlphaAnim
        target: root
        property: "dragAlphaMs"
        from: 0
    }
    // a window the blur effect blurs is held: every desktop it can be dragged over keeps its blurred wallpaper ready
    readonly property bool dragBlur: grabbed.src !== null && grabbed.src.blur
    // blurring tiles that are away from the desktop they belong to (on their way to another desktop): every desktop keeps its
    // blurred wallpaper ready for them, like for a dragged window
    property int strayN: 0
    property bool lastClosing: effect.closing
    function dlog(msg) {
        if (effect.debugDrag) {
            console.warn("kiri overview " + outName + " drag: " + msg + " (ws " + wsIndex.toFixed(2) + ", pointer " + dragX.toFixed(0) + "," + dragY.toFixed(0) + ")");
        }
    }
    // the drag ends without a drop (the overview closed or opened again): the window goes back
    function abandonDrag() {
        const wid = dragWid;
        const t = tileOf(wid);
        dragWid = "";
        hint = null;
        effect.setDrag({});
        if (!dragFloating) {
            effect.dragCancelled(wid, outName);
        }
        if (t) {
            t.settleAnim = false;
            t.offX = 0;
            t.offY = 0;
        }
    }
    // a press on a tile: the window is lifted off its desktop at once, so a desktop switch cannot take it along; the drag proper
    // (script side, drop targets) starts when the pointer has moved the move threshold or a desktop switches
    property string pressWid: ""
    property Item pressTile: null
    property real pressX0: 0
    property real pressY0: 0
    property real pressPX: 0
    property real pressPY: 0
    property real pressOffX: 0
    property real pressOffY: 0
    function pointerHere() {
        const g = targetScreen.geometry, p = effect.cursorPosition();
        return Qt.point(p.x - g.x, p.y - g.y);
    }
    // a press on a window on the minimap's card: it is held centred under the pointer, and a short move starts the drag
    property bool pressFromMinimap: false
    function pressOn(tile, fromMinimap) {
        if (dragCancelled || dragWid !== "" || !mine) {
            return;
        }
        if (sinkWid !== "") {
            sinkAnim.stop();
            sinkWid = "";
        }
        const p = pointerHere();
        pressFromMinimap = fromMinimap === true;
        pressTile = tile;
        pressX0 = pressFromMinimap ? p.x - tile.width / 2 : tile.x;
        pressY0 = pressFromMinimap ? p.y - tile.height / 2 : tile.y;
        pressPX = p.x;
        pressPY = p.y;
        pressOffX = 0;
        pressOffY = 0;
        dragX = p.x;
        dragY = p.y;
        grabbed.width = tile.width;
        grabbed.height = tile.height;
        dragFloating = tile.floating;
        pressWid = tile.wid;
        dlog("press " + tile.wid);
    }
    function pressMoved() {
        const dx = dragX - pressPX, dy = dragY - pressPY;
        const dist = Math.hypot(dx, dy);
        const thr = pressFromMinimap ? Qt.styleHints.startDragDistance : pressTile.floating ? 0 : moveThreshold * effect.zoom;
        const f = thr === 0 ? 1 : 0.5 + 0.5 * Math.min(1, dist / thr);
        pressOffX = dx * f;
        pressOffY = dy * f;
        if (dist >= thr) {
            startDrag();
        }
    }
    function startDrag() {
        const tile = pressTile;
        if (!tile) {
            return;
        }
        const p = pointerHere();
        dragX = p.x;
        dragY = p.y;
        grabbed.grabX = p.x - (pressX0 + pressOffX);
        grabbed.grabY = p.y - (pressY0 + pressOffY);
        dragWid = tile.wid;
        pressWid = "";
        pressTile = null;
        dlog("start " + tile.wid);
        if (!tile.floating) {
            effect.dragStarted(tile.wid, outName);
        }
    }
    onWsIndexChanged: {
        updateHint();
        if (pressWid !== "" && dragWid === "") {
            dlog("desktop switch while pressed");
            startDrag();
        }
    }
    // the left button went up: the window lands where the pointer is now, recomputed from the current desktops
    function dropHeld() {
        const wid = dragWid;
        const tile = tileOf(wid);
        if (!tile) {
            dlog("end: held window is gone");
            abandonDrag();
            return;
        }
        updateHint();
        const h = hint;
        const floating = dragFloating;
        const ox = dragX - grabbed.grabX, oy = dragY - grabbed.grabY;
        const mi = minimapIndex;
        const fdi = floating && dragInside && mi < 0 ? desktopAt(dragY) : -1;
        // let go over another output: its scene has published where the drop goes
        const away = dragInside ? {} : effect.dropTarget();
        // a minimap card: the window goes to the end of that desktop, a floating one keeps its place on the screen
        const md = mi >= 0 ? lay.desktops[mi] : null;
        tile.settleAnim = false;
        if (md) {
            // the small held window sinks into the card; the tile, hidden, waits at its place and jumps to the new one
            sinkInto(mi);
            tile.landA = 0;
            tile.offX = 0;
            tile.offY = 0;
        } else {
            tile.offX = ox - tile.baseX;
            tile.offY = oy - tile.baseY;
        }
        dragWid = "";
        hint = null;
        effect.setDrag({});
        const hold = () => {
            dropHold = wid;
            dropPending = true;
            holdTimer.interval = 700;
            holdTimer.restart();
        };
        const back = () => {
            tile.settleAnim = true;
            tile.offX = 0;
            tile.offY = 0;
        };
        if (md && md.id === tile.did) {
            if (!floating) {
                effect.dragCancelled(wid, outName);
            }
            tile.fadeIn();
        } else if (md && floating) {
            hold();
            cardDrop = wid;
            effect.dropFloating(wid, md.id, tile.rx + lay.screen.x, tile.ry + lay.screen.y, outName);
        } else if (md) {
            hold();
            cardDrop = wid;
            effect.dropWindow(wid, md.id, md.cols.length, -1, outName);
        } else if (floating && away.did !== undefined) {
            hold();
            effect.dropFloating(wid, away.did, away.x, away.y, away.out);
        } else if (floating) {
            if (fdi >= 0) {
                hold();
                effect.dropFloating(wid, lay.desktops[fdi].id, (ox - x0) / zm + lay.screen.x, (oy - wsY(fdi)) / zm + lay.screen.y, outName);
            } else {
                back();
            }
        } else if (h !== null) {
            hold();
            effect.dropWindow(wid, h.did, h.col, h.tile, outName);
        } else if (away.did !== undefined) {
            hold();
            effect.dropWindow(wid, away.did, away.col, away.tile, away.out);
        } else {
            effect.dragCancelled(wid, outName);
            back();
        }
    }
    // The virtual pointer (effect.cursorPosition() is it while the fingers drag) starts on the tile under the real pointer, or
    // else on the focused one; the scene of the screen it is on takes the drag, the other scenes let it go.
    function touchBegin() {
        if (!mine || !targetScreen || dragWid !== "" || pressWid !== "") {
            return;
        }
        const g = targetScreen.geometry, p = effect.cursorPosition();
        const px = p.x - g.x, py = p.y - g.y;
        const inside = px >= 0 && py >= 0 && px < width && py < height;
        let under = null, active = null;
        for (let i = 0; i < tiles.count; i++) {
            const t = tiles.itemAt(i);
            if (!t || !t.visible || t.closing || t.wid === "") {
                continue;
            }
            if (inside && px >= t.x && px < t.x + t.width && py >= t.y && py < t.y + t.height && (under === null || t.z >= under.z)) {
                under = t;
            }
            if (t.active) {
                active = t;
            }
        }
        const tile = under !== null ? under : active;
        if (tile === null) {
            if (inside) {
                effect.touchRelease();
            }
            return;
        }
        dragCancelled = false;
        if (under === null) {
            effect.moveTouch(g.x + tile.x + tile.width / 2, g.y + tile.y + tile.height / 2);
        }
        pressOn(tile);
        if (pressWid === "") {
            effect.touchRelease();
            return;
        }
        startDrag();
    }
    function touchMoved() {
        if (dragWid === "" || !targetScreen) {
            return;
        }
        const g = targetScreen.geometry, p = effect.cursorPosition();
        dragX = p.x - g.x;
        dragY = p.y - g.y;
        updateHint();
    }
    function touchEnded(cancelled) {
        pressWid = "";
        pressTile = null;
        if (dragWid === "") {
            return;
        }
        if (cancelled) {
            cancelDrag();
        } else {
            dropHeld();
        }
        dragCancelled = false;
    }
    // Escape during a drag: the window goes back and the rest of the drag does nothing
    property bool dragCancelled: false
    function cancelDrag() {
        const wid = dragWid;
        const t = tileOf(wid);
        dlog("end: cancelled");
        if (t) {
            t.settleAnim = false;
            t.offX = dragX - grabbed.grabX - t.baseX;
            t.offY = dragY - grabbed.grabY - t.baseY;
        }
        dragWid = "";
        hint = null;
        dragCancelled = true;
        effect.setDrag({});
        if (!dragFloating) {
            effect.dragCancelled(wid, outName);
        }
        if (t) {
            t.settleAnim = true;
            t.offX = 0;
            t.offY = 0;
        }
    }
    property real dragX: 0
    property real dragY: 0
    property var hint: null

    function desktopAt(y) {
        for (let i = 0; i < lay.desktops.length; i++) {
            if (y >= wsY(i) - gap / 2 && y < wsY(i) + wsH + gap / 2) {
                return i;
            }
        }
        return -1;
    }
    readonly property bool dragInside: dragX >= 0 && dragX < width && dragY >= 0 && dragY < height
    // another output's window is dragged over this one (pointer and tile in global coordinates)
    readonly property var foreignDrag: { const d = effect.drag; return d.wid !== undefined && d.out !== outName && dragWid === "" ? d : null; }
    onForeignDragChanged: updateHint()
    function updateHint() {
        const fd = foreignDrag;
        const own = dragWid !== "" && dragInside;
        const floating = fd ? fd.floating : (dragWid !== "" && dragFloating);
        const g = targetScreen ? targetScreen.geometry : null;
        const px = fd ? fd.x - g.x : dragX;
        const py = fd ? fd.y - g.y : dragY;
        // over the minimap its cards are the targets, not the desktop behind it
        const di = minimapIndex < 0 && (own || (fd && mine && px >= 0 && px < width && py >= 0 && py < height)) ? desktopAt(py) : -1;
        const target = di < 0 ? {} : { out: outName, did: lay.desktops[di].id, floating: floating };
        if (di >= 0 && floating) {
            if (fd) {
                target.x = (fd.tx - g.x - x0) / zm + lay.screen.x;
                target.y = (fd.ty - g.y - wsY(di)) / zm + lay.screen.y;
            }
            hint = null;
        } else if (di < 0) {
            hint = null;
        } else {
            const d = lay.desktops[di];
            const shift = d.scroll - offsetOf(d.id, d.scroll);
            const cur = { x: (px - x0) / zm - shift, y: (py - wsY(di)) / zm };
            const t = insertTarget(d, cur, fd ? fd.wid : dragWid);
            hint = { di: di, did: d.id, col: t.col, tile: t.tile, rect: t.rect, shift: shift };
            target.col = t.col;
            target.tile = t.tile;
        }
        if (fd) {
            effect.setDropTarget(target);
        } else if (dragWid !== "") {
            const gs = targetScreen.geometry;
            effect.setDrag({ out: outName, wid: dragWid, floating: dragFloating, x: gs.x + dragX, y: gs.y + dragY, tx: gs.x + dragX - grabbed.grabX, ty: gs.y + dragY - grabbed.grabY, tw: grabbed.width, th: grabbed.height, sw: width });
        }
    }

    // The real desktop, the base of everything: the backdrop fades in over it, so no frame of the opening or closing shows
    // the black screen through a half-faded backdrop (the picture went dark in between and jumped back at the end).
    // Never scaled or moved: the blurred backdrop is the same picture at the same size, so the cross-fade is only a blur
    // coming in, with no doubled image and no zoom.
    DeskWall {
        anchors.fill: parent
        visible: root.mine
        desk: root.currentDesktop
    }
    Rectangle {
        anchors.fill: parent
        color: root.backdropColor
        // not under the blurred wallpaper, which has the colour as its tint: fading both in darkened the screen in between
        visible: !(root.effect.backdropBlur && root.mine)
        opacity: root.pc
        // niri: a click on no desktop and no window does nothing
    }

    // The wallpaper, blurred once into a small texture that is kept while the overview is open. Not created at all when off.
    // It lies under the desktops, which keep their own sharp wallpaper and zoom with their windows: it only fades in and out
    // behind them and never scales or moves, and shows in the gaps and around the rows.
    Loader {
        anchors.fill: parent
        active: root.effect.backdropBlur && root.mine
        opacity: root.pc
        sourceComponent: Item {
            // a quarter of the screen size, so the blur is cheap and happens once
            readonly property real quarter: 0.25
            // the picture is blurred on a larger canvas that repeats its edges, so the blur is the same all the way to the screen
            // edges and the picture itself keeps its size and place: it lies exactly on the sharp one under it
            readonly property real grow: 1.2
            Item {
                id: wall
                width: root.width
                height: root.height
                DeskWall {
                    anchors.fill: parent
                    desk: root.currentDesktop
                }
            }
            ShaderEffectSource {
                id: wallTex
                sourceItem: wall
                hideSource: true
                textureSize: Qt.size(Math.max(1, root.width * quarter), Math.max(1, root.height * quarter))
                visible: false
            }
            ShaderEffect {
                id: canvas
                anchors.centerIn: parent
                width: parent.width * grow
                height: parent.height * grow
                property var src: wallTex
                property real grow: parent.grow
                fragmentShader: "pad.frag.qsb"
            }
            ShaderEffectSource {
                id: snapshot
                sourceItem: canvas
                // Live while the overview is on screen, frozen otherwise (nothing renders the view then, so the wallpaper
                // cannot be followed anyway). A live source only draws again when its picture changes, so a still wallpaper
                // costs nothing, and one that changes while the overview is open (Plasma fades to a new one over about a
                // second, and loads it late) is followed instead of staying at the picture of the opening, and the first
                // frame of an opening draws the current wallpaper, not the one of the last opening.
                live: root.p > 0
                hideSource: true
                textureSize: Qt.size(Math.max(1, root.width * grow * quarter), Math.max(1, root.height * grow * quarter))
            }
            MultiEffect {
                anchors.fill: canvas
                source: snapshot
                blurEnabled: true
                blurMax: 64
                blur: Math.min(1, root.effect.backdropBlurRadius / 64)
                autoPaddingEnabled: false
                // the blurred result is kept as one small texture, so nothing is blurred again while the overview animates
                layer.enabled: true
                layer.smooth: true
                layer.textureSize: snapshot.textureSize
            }
            // the backdrop colour on top: a tint when it has an alpha, nothing when it is fully transparent
            Rectangle {
                anchors.fill: parent
                color: root.backdropColor
                opacity: root.backdropColor.a < 1 ? 1 : 0
            }
        }
    }

    // rounded desktops: the shadow in the corners the rounding cuts off, under the wallpaper, which covers the rest of each piece
    Repeater {
        model: root.mine && root.effect.shadowOn && root.effect.desktopCornerRadius > 0 ? desktopModel : null
        delegate: Item {
            id: cornerShadow
            required property int index
            x: root.x0
            y: root.wsY(index)
            width: root.wsW
            height: root.wsH
            visible: y < root.height && y + height > 0
            readonly property real r: Math.ceil(root.deskRadius)
            component Corner: WsShadowPart {
                box: cornerShadow
                pw: cornerShadow.r
                ph: cornerShadow.r
            }
            Corner { px: 0; py: 0 }
            Corner { px: cornerShadow.width - cornerShadow.r; py: 0 }
            Corner { px: 0; py: cornerShadow.height - cornerShadow.r }
            Corner { px: cornerShadow.width - cornerShadow.r; py: cornerShadow.height - cornerShadow.r }
        }
    }

    Repeater {
        id: wsRows
        model: root.mine ? desktopModel : null
        delegate: Item {
            id: ws
            required property var desktop // KWin 6.6 has no KWinComponents.VirtualDesktop type (the model gives the desktop object)
            required property int index
            x: root.x0
            y: root.wsY(index)
            width: root.wsW
            height: root.wsH
            visible: y < root.height && y + height > 0

            DeskWall {
                id: wallpaper
                anchors.fill: parent
                desk: ws.desktop
                layer.enabled: root.effect.desktopCornerRadius > 0
                layer.smooth: true
                layer.effect: ShaderEffect {
                    property vector2d itemSize: Qt.vector2d(wallpaper.width, wallpaper.height)
                    property real radius: root.deskRadius
                    fragmentShader: "desk.frag.qsb"
                }
            }
            // The wallpaper of this desktop blurred the way KWin's blur effect blurs what is behind a window, for the windows it
            // blurs in the normal view: each of their tiles shows its part of it. The passes are KWin's (dual Kawase at the
            // screen's full size, see plugins/blur/blur.cpp), so the blur looks the same at every zoom; the last upsample pass,
            // the saturation and the noise are in tile.frag. Live, so it is there from the first frame and never swaps to a
            // later capture.
            // Not created at all while no tile needs it.
            property Item blurTex: blurLoader.item ? blurLoader.item.level1 : null
            property var blurInfo: blurLoader.item ? blurLoader.item.info : null
            readonly property bool blurReady: blurLoader.status === Loader.Ready
            Loader {
                id: blurLoader
                active: root.mine && (root.blurDesktops[ws.index] === true || root.dragBlur || root.strayN > 0)
                sourceComponent: Item {
                    id: blurSet
                    readonly property var passes: root.effect.blurPasses()
                    readonly property int iterations: passes.iterations
                    // the screen's size in device pixels, KWin's level 0
                    readonly property size size0: Qt.size(Math.max(1, Math.round(root.width * root.dpr)),
                                                           Math.max(1, Math.round(root.height * root.dpr)))
                    function sizeAt(i) {
                        return Qt.size(Math.max(1, Math.floor(size0.width / (1 << i))), Math.max(1, Math.floor(size0.height / (1 << i))));
                    }
                    // what tile.frag needs for KWin's onscreen pass, which reads level 1
                    readonly property var info: ({ size1: sizeAt(1), offset: passes.offset, saturation: passes.saturation, noise: passes.noise })
                    // level 1 after the upsample passes (or the only downsample when there is one iteration)
                    readonly property Item level1: iterations === 1 ? down1.tex : up1.tex
                    // the wallpaper at the screen's size, not the row's: its picture only changes when the wallpaper does, so
                    // the passes run again only then, not on every frame of a zoom
                    DeskWall {
                        id: fullWall
                        width: root.width
                        height: root.height
                        desk: ws.desktop
                    }
                    ShaderEffectSource {
                        id: copy
                        sourceItem: fullWall
                        hideSource: true
                        textureSize: blurSet.size0
                        visible: false
                    }
                    KawasePass { id: down1; offset: blurSet.passes.offset; input: copy; inSize: blurSet.size0; outSize: blurSet.sizeAt(1) }
                    KawasePass { id: down2; offset: blurSet.passes.offset; on: blurSet.iterations >= 2; input: down1.tex; inSize: blurSet.sizeAt(1); outSize: blurSet.sizeAt(2) }
                    KawasePass { id: down3; offset: blurSet.passes.offset; on: blurSet.iterations >= 3; input: down2.tex; inSize: blurSet.sizeAt(2); outSize: blurSet.sizeAt(3) }
                    KawasePass { id: down4; offset: blurSet.passes.offset; on: blurSet.iterations >= 4; input: down3.tex; inSize: blurSet.sizeAt(3); outSize: blurSet.sizeAt(4) }
                    KawasePass { id: up3; offset: blurSet.passes.offset; up: true; on: blurSet.iterations >= 4; input: down4.tex; inSize: blurSet.sizeAt(4); outSize: blurSet.sizeAt(3) }
                    KawasePass {
                        id: up2; up: true; offset: blurSet.passes.offset; on: blurSet.iterations >= 3
                        input: blurSet.iterations >= 4 ? up3.tex : down3.tex; inSize: blurSet.sizeAt(3); outSize: blurSet.sizeAt(2)
                    }
                    KawasePass {
                        id: up1; up: true; offset: blurSet.passes.offset; on: blurSet.iterations >= 2
                        input: blurSet.iterations >= 3 ? up2.tex : down2.tex; inSize: blurSet.sizeAt(2); outSize: blurSet.sizeAt(1)
                    }
                }
            }
            TapHandler {
                acceptedButtons: Qt.LeftButton
                onTapped: root.effect.activateDesktop(ws.index, root.outName)
            }
        }
    }

    // niri's workspace-shadow, only around each desktop: nothing is drawn where the desktop itself is, so the backdrop (blurred
    // wallpaper or colour) shows there as everywhere else; normalised to 1080 px and sized for the open zoom
    Repeater {
        model: root.mine && root.effect.shadowOn ? desktopModel : null
        delegate: Item {
            id: wsShadow
            required property int index
            x: root.x0
            y: root.wsY(index)
            width: root.wsW
            height: root.wsH
            visible: y - ext < root.height && y + height + ext > 0
            readonly property real ext: Math.ceil(Math.max(0, root.effect.shadowSoftness + root.effect.shadowSpread) * root.shadowK
                                                  + Math.max(Math.abs(root.effect.shadowOffsetX), Math.abs(root.effect.shadowOffsetY)) * root.shadowK) + 2
            component Part: WsShadowPart {
                box: wsShadow
            }
            Part { px: -wsShadow.ext; py: -wsShadow.ext; pw: wsShadow.width + 2 * wsShadow.ext; ph: wsShadow.ext }
            Part { px: -wsShadow.ext; py: wsShadow.height; pw: wsShadow.width + 2 * wsShadow.ext; ph: wsShadow.ext }
            Part { px: -wsShadow.ext; py: 0; pw: wsShadow.ext; ph: wsShadow.height }
            Part { px: wsShadow.width; py: 0; pw: wsShadow.ext; ph: wsShadow.height }
        }
    }

    KWinComponents.VirtualDesktopModel { id: desktopModel }

    Repeater {
        id: tiles
        model: winModel
        delegate: Item {
            id: tile
            required property string wid
            required property string did
            required property int di
            required property real lscroll
            required property real rx
            required property real ry
            required property real rw
            required property real rh
            required property int col
            required property bool floating
            required property bool shown
            required property bool active
            required property string title
            required property string cls
            required property bool blur
            required property bool round
            required property bool bare
            required property bool shadow
            // the window was closed: the tile plays niri's window-close and then goes
            required property bool closing
            // where the frame is in the thumbnail's texture, which also holds the shadow
            required property real cx
            required property real cy
            required property real cw
            required property real ch

            // the corner radius of the normal view; the tile is a plain thumbnail (no extra pass) with neither a radius nor a blur
            readonly property real rad: round ? Math.min(root.effect.cornerRadius * root.zm, Math.min(width, height) / 2) : 0
            // the desktop's row the tile is painted over, which is its own one except while it glides to another desktop: the
            // blur behind it is that row's wallpaper, and the tile's place in it is where it is painted
            readonly property int paintDi: Math.max(0, Math.round(gdi.value / 1000))
            readonly property Item wsRow: { wsRows.count; return wsRows.itemAt(Math.min(paintDi, wsRows.count - 1)); }
            readonly property bool straying: blur && Math.abs(gdi.value / 1000 - di) > 0.001
            property bool strayCounted: false
            onStrayingChanged: {
                if (straying !== strayCounted) {
                    strayCounted = straying;
                    root.strayN += straying ? 1 : -1;
                }
            }
            Component.onDestruction: {
                if (strayCounted) {
                    root.strayN -= 1;
                }
            }
            readonly property bool blurOn: blur && wsRow !== null && wsRow.blurReady
            // the window's own (decoration) shadow, in the thumbnail's texture around the frame: drawn when Kiri's is off, as the
            // normal view shows it, instead of cropping it away
            readonly property bool nativeShadow: !shadow && !bare && (cw < 0.9999 || ch < 0.9999)
            readonly property real padL: nativeShadow ? cx / cw * width : 0
            readonly property real padT: nativeShadow ? cy / ch * height : 0
            readonly property real padR: nativeShadow ? (1 - cx - cw) / cw * width : 0
            readonly property real padB: nativeShadow ? (1 - cy - ch) / ch * height : 0
            readonly property bool shaded: rad > 0 || blurOn || nativeShadow

            property bool ready: false
            Component.onCompleted: {
                settledDid = did;
                settledShift = shift;
                Qt.callLater(() => { ready = true; });
                if (root.p > 0) {
                    openHold = true;
                    if (openFits) {
                        startOpen();
                    } else {
                        openWait.start();
                    }
                }
            }
            // A window that opens while the overview is on screen maps at its own size and gets its tile's size a few frames
            // later: the tile waits for that (half a second at most, like kiri_motion's open hold) and then plays niri's
            // window-open animation (it grows from half its size and fades in), instead of showing the window squeezed into
            // the tile for a frame and then jumping to the tile's size
            property bool openHold: false
            // window-open and window-close run on the effect's frame clock, like the springs below and like kiri_motion's open and
            // close of a real window: the same curve, on the same frames, from the frame they start on
            Timed { id: openTm; kind: 2 }
            // alpha follows the clamped value, the scale the raw one (niri's opening_window.rs)
            readonly property real openRaw: openHold ? 0 : (openTm.running ? openTm.value : 1)
            readonly property real openT: Math.min(1, Math.max(0, openRaw))
            readonly property bool openFits: kwinWindow !== null && Math.abs(kwinWindow.frameGeometry.width - rw) < 2
                && Math.abs(kwinWindow.frameGeometry.height - rh) < 2
            onOpenFitsChanged: {
                if (openHold && openFits) {
                    startOpen();
                }
            }
            function startOpen() {
                root.dlog("window opens: " + tile.wid + (openFits ? "" : " (without its tile's size)"));
                openWait.stop();
                openTm.start();
                openHold = false;
            }
            Timer {
                id: openWait
                interval: 500
                onTriggered: tile.startOpen()
            }
            Timed {
                id: closeTm
                kind: 3
                onFinished: root.removeRow(tile.wid)
            }
            readonly property real closeT: closeTm.running ? Math.min(1, Math.max(0, closeTm.value)) : 0
            onClosingChanged: {
                if (closing) {
                    closeTm.start();
                }
            }
            // niri: window-open scales from half size, window-close down to 0.8
            scale: Math.max(0, 0.5 + openRaw / 2) * ((1 - closeT) / 5 + 0.8)
            // layout-driven changes animate; zoom and scrolling do not, the effect's offset spring moves the tiles on a scroll
            readonly property real lsc: floating ? 0 : lscroll
            readonly property var fillRect: {
                const wid = root.dragWid !== "" ? root.dragWid : (root.dropPending ? root.dropHold : "");
                if (wid === "" || wid === tile.wid || tile.floating) {
                    return null;
                }
                const d = root.lay.desktops[tile.di];
                for (let i = 0; i < d.cols.length; i++) {
                    const c = d.cols[i];
                    if (c.wins.some(w => w.id === wid) && c.wins.some(w => w.id === tile.wid)) {
                        const f = root.filled(d, c, wid).find(w => w.id === tile.wid);
                        return f ? f : null;
                    }
                }
                return null;
            }
            readonly property real eRy: fillRect ? fillRect.y - root.lay.screen.y : ry
            readonly property real eRh: fillRect ? fillRect.h : rh
            // a tile follows its layout rect with niri's springs: window-movement for the position (rx + lsc is the place in the
            // scrolled content, so a scroll does not move it), window-resize for the size, and not at all while animations are off
            Glider { id: gx; target: tile.rx + tile.lsc; live: tile.ready }
            Glider { id: gy; target: tile.eRy; live: tile.ready }
            Glider { id: gw; target: tile.rw; live: tile.ready; resize: true }
            Glider { id: gh; target: tile.eRh; live: tile.ready; resize: true }
            // the desktop's row, in thousandths of a row: a window sent to another desktop slides there
            Glider { id: gdi; target: tile.di * 1000; live: tile.ready }
            readonly property real ax: gx.value
            readonly property real ay: gy.value
            readonly property real aw: gw.value
            readonly property real ah: gh.value

            function startFrom(r) {
                ready = false;
                gx.jump(r.x - root.lay.screen.x + lsc);
                gy.jump(r.y - root.lay.screen.y);
                gw.jump(r.width);
                gh.jump(r.height);
                Qt.callLater(() => {
                    ready = true;
                    gx.glide();
                    gy.glide();
                    gw.glide();
                    gh.glide();
                });
            }

            readonly property bool dragging: root.dragWid === wid
            readonly property bool held: root.dropHold === wid
            // 0 while a window dropped on a minimap card is on its way to its new place
            property real landA: 1
            NumberAnimation on landA {
                id: landAnim
                running: false
                to: 1
                duration: Math.max(0, root.effect.animMs(150))
                easing.type: Easing.OutCubic
            }
            function fadeIn() {
                landAnim.restart();
            }
            property real offX: 0
            property real offY: 0
            property bool settleAnim: false
            // offX/offY are where the drop offset goes; the tile eases there (instantly while settleAnim is off)
            Glider { id: gox; target: tile.offX; live: tile.settleAnim }
            Glider { id: goy; target: tile.offY; live: tile.settleAnim }
            readonly property real shownOffX: gox.value
            readonly property real shownOffY: goy.value
            readonly property real closeUp: gcu.value
            Glider { id: gcu; target: tile.closeUpTarget; live: true }
            readonly property real closeUpTarget: {
                if ((root.dragWid === "" && !root.dropPending) || tile.floating) {
                    return 0;
                }
                const d = root.lay.desktops[tile.di];
                let s = 0;
                for (let i = 0; i < d.cols.length; i++) {
                    const c = d.cols[i];
                    if (c.wins.length === 1 && c.wins[0].id === (root.dragWid !== "" ? root.dragWid : root.dropHold)) {
                        return i < tile.col ? -(c.w + d.gapH) : 0;
                    }
                }
                return 0;
            }

            readonly property real shift: floating ? 0 : -root.offsetOf(did, lscroll)
            // A window sent to another desktop: its content-space place (ax) glides from the old place to the new one, but the
            // view offset it is added to is the new desktop's from the first frame, so the tile jumped by the difference of
            // the two desktops' offsets and then glided. `carry` starts at the old shift minus the new one and glides to 0 with
            // the same spring, so the tile leaves the place it was shown at.
            Glider { id: gcar; target: 0; live: true }
            property string settledDid: ""
            property real settledShift: 0
            // The model changes the desktop first and the shift after it (the shift binding is not yet re-evaluated inside
            // onDidChanged), so the carry is worked out in onShiftChanged until the event loop has caught up. All of it runs
            // before the next frame is drawn, so no frame paints the jump.
            property bool carrying: false
            property real carryBase: 0
            onShiftChanged: {
                if (carrying) {
                    gcar.jump(carryBase - shift);
                    gcar.glide();
                }
                if (did === settledDid || carrying) {
                    settledShift = shift;
                }
            }
            onDidChanged: {
                if (settledDid !== "" && ready && !floating) {
                    carryBase = gcar.value + settledShift;
                    carrying = true;
                    Qt.callLater(() => { carrying = false; });
                }
                settledDid = did;
            }
            // where the tile is without the drop offset, which eases away after a drop
            readonly property real baseX: root.x0 + (ax + shift + gcar.value + closeUp) * root.zm
            readonly property real baseY: root.wsY(gdi.value / 1000) + ay * root.zm
            x: baseX + shownOffX
            y: baseY + shownOffY
            width: aw * root.zm
            height: ah * root.zm
            // the window as KWin stacks it: above the panels when it is (an active full-screen window is)
            readonly property QtObject kwinWindow: root.windowById[tile.wid] || null
            readonly property bool overDocks: kwinWindow !== null && root.dockTop >= 0 && kwinWindow.stackingOrder > root.dockTop
            // inside its layer the focused window is always on top, the rest as KWin stacks them, so a tile moving past another
            // keeps the order the real windows have (niri draws the active window above the others while they move)
            readonly property real stackZ: tile.active ? 0.9 : (kwinWindow !== null ? Math.min(Math.max(kwinWindow.stackingOrder, 0), 8000) / 10000 : 0)
            z: held ? 100 : (overDocks ? 45 : (floating ? 10 : 0) + stackZ)
            // the held window is drawn by the overlay; this one stays (opacity, never visible) so its place and handlers live on
            opacity: dragging || root.pressWid === wid ? 0 : (held && !floating ? root.dragAlpha : 1) * openT * (1 - closeT) * filterAlpha
                * (root.effect.closing ? 1 : landA)
            // the search: tiles that do not match fade to a fifth, and back, in a short ease instead of snapping on each key; a tile
            // that is pressed, dragged or on its way to the desktop is never dimmed, and at the closed end of the zoom every tile is
            // fully opaque whatever the query, so the close ends on the real desktop with nothing to pop in
            readonly property bool matches: root.query === "" || title.toLowerCase().indexOf(root.query) !== -1 || cls.toLowerCase().indexOf(root.query) !== -1
            property real dim: matches || root.effect.closing || root.pressWid === wid || root.dragWid === wid ? 1 : 0.2
            Behavior on dim { NumberAnimation { duration: Math.max(0, root.effect.animMs(150)); easing.type: Easing.OutCubic } }
            readonly property real filterAlpha: dim + (1 - dim) * (1 - root.pc)
            visible: root.mine && (shown || dragging || held) && x < root.width && x + width > 0 && y < root.height && y + height > 0

            WinShadow {
                shown: tile.shadow
                litActive: tile.active
                radius: tile.rad
            }
            KWinComponents.WindowThumbnail {
                id: thumb
                anchors.fill: parent
                wId: tile.wid
                visible: !tile.shaded
            }
            // rounds the corners and draws the blurred wallpaper behind a translucent window, in one pass
            Loader {
                x: -tile.padL
                y: -tile.padT
                width: tile.width + tile.padL + tile.padR
                height: tile.height + tile.padT + tile.padB
                active: tile.shaded
                sourceComponent: ShaderEffect {
                    property var source: thumb
                    property var blurred: tile.blurOn ? tile.wsRow.blurTex : null
                    property vector2d tileSize: Qt.vector2d(tile.width, tile.height)
                    property vector2d pad: Qt.vector2d(tile.padL, tile.padT)
                    property vector2d itemSize: Qt.vector2d(width, height)
                    property real nativeShadow: tile.nativeShadow ? 1 : 0
                    property real outlineWidth: Math.ceil(root.dpr) / root.dpr * root.zm
                    property real radius: tile.rad
                    property real blurMix: tile.blurOn ? 1 : 0
                    readonly property var info: tile.blurOn ? tile.wsRow.blurInfo : null
                    property vector2d halfpixel: info ? Qt.vector2d(0.5 / info.size1.width, 0.5 / info.size1.height) : Qt.vector2d(0, 0)
                    property real offset: info ? info.offset : 0
                    property real saturation: info ? info.saturation : 1
                    property real noise: info ? info.noise : 0
                    // where this tile is in the desktop's texture
                    property vector4d blurRect: tile.blurOn
                        ? Qt.vector4d((tile.x - tile.wsRow.x) / tile.wsRow.width, (tile.y - tile.wsRow.y) / tile.wsRow.height,
                                      tile.width / tile.wsRow.width, tile.height / tile.wsRow.height)
                        : Qt.vector4d(0, 0, 1, 1)
                    property vector4d crop: Qt.vector4d(tile.cx, tile.cy, tile.cw, tile.ch)
                    fragmentShader: "tile.frag.qsb"
                }
            }
            // the border along the frame and the ring around it, as the normal view paints them; a window that fills its
            // screen or maximize area has neither there, so they fade out towards the hand-over instead of popping
            readonly property real bw: effect.borderOn && effect.borderWidth > 0 ? Math.max(1, effect.borderWidth * root.zm) : 0
            readonly property real decoAlpha: bare ? root.p : 1
            Rectangle {
                visible: tile.bw > 0
                opacity: tile.decoAlpha
                anchors.fill: parent
                anchors.margins: -border.width
                radius: tile.rad > 0 ? tile.rad + border.width : 0
                color: "transparent"
                border.width: tile.bw
                border.color: tile.active ? effect.borderActiveColor : effect.borderInactiveColor
            }
            Rectangle {
                // niri: the ring belongs to the focused window and goes with it while it is dragged and dropped
                visible: effect.ringOn && (tile.active || tile.held)
                opacity: tile.decoAlpha
                anchors.fill: parent
                anchors.margins: -(tile.bw + border.width)
                radius: tile.rad > 0 ? tile.rad + tile.bw + border.width : 0
                color: "transparent"
                border.width: Math.max(1, effect.ringWidth * root.zm)
                border.color: root.ringColor
            }

            HoverHandler { id: hover }
            // the app's icon and the window's title; hidden at once on a click or a close instead of shrinking with the zoom
            Rectangle {
                id: caption
                // only with icons or titles turned on: both off draws no pill at all
                readonly property bool attention: (root.effect.windowIcons || root.effect.windowTitles !== "off")
                    && root.attentionIds[tile.wid] === true
                readonly property bool showIcon: root.effect.windowIcons || attention
                readonly property bool showTitle: root.effect.windowTitles === "always" || attention
                    || (root.effect.windowTitles === "hover" && hover.hovered && root.dragWid === "")
                readonly property real maxWidth: tile.width - 2 * Kirigami.Units.smallSpacing
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.bottom: parent.bottom
                anchors.bottomMargin: Kirigami.Units.smallSpacing
                width: Math.min(captionRow.implicitWidth + 2 * Kirigami.Units.smallSpacing, maxWidth)
                height: captionRow.implicitHeight + Kirigami.Units.smallSpacing
                radius: Kirigami.Units.cornerRadius
                // a muted orange with a bell in place of the app's icon when it asks for attention
                color: attention ? Qt.alpha(Qt.darker(root.attentionColor, 1.8), 0.85) : Qt.rgba(0, 0, 0, 0.7)
                opacity: root.pc
                visible: (showIcon || showTitle) && maxWidth > Kirigami.Units.iconSizes.small + Kirigami.Units.smallSpacing
                    && !root.effect.closing && !tile.closing && !tile.dragging && !tile.held && root.pressWid !== tile.wid

                Row {
                    id: captionRow
                    anchors.centerIn: parent
                    spacing: Kirigami.Units.smallSpacing

                    Kirigami.Icon {
                        anchors.verticalCenter: parent.verticalCenter
                        width: Kirigami.Units.iconSizes.small
                        height: width
                        source: caption.attention ? "notifications" : tile.kwinWindow?.icon ?? ""
                        color: caption.attention ? "white" : "transparent"
                        isMask: caption.attention
                        visible: caption.showIcon
                    }
                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        width: Math.min(implicitWidth, caption.maxWidth - 2 * Kirigami.Units.smallSpacing
                            - (caption.showIcon ? Kirigami.Units.iconSizes.small + parent.spacing : 0))
                        text: tile.title
                        elide: Text.ElideRight
                        color: "white"
                        visible: caption.showTitle
                    }
                }
            }

            TapHandler {
                gesturePolicy: TapHandler.ReleaseWithinBounds
                acceptedButtons: Qt.LeftButton
                onPressedChanged: {
                    if (pressed) {
                        root.pressOn(tile);
                    }
                }
                onTapped: root.effect.activateWindow(tile.wid, tile.did, tile.di, root.outName)
            }
            // a middle click closes the window, as in Plasma's overview
            TapHandler {
                acceptedButtons: Qt.MiddleButton
                onTapped: tile.kwinWindow?.closeWindow()
            }
            // only takes the grab so that a drag is not also a click; the drag itself follows KWin's pointer
            DragHandler {
                target: null
                acceptedButtons: Qt.LeftButton
            }
        }
    }

    // niri's dnd-edge-view-scroll and dnd-edge-workspace-switch: near the left/right edge the view scrolls, near the top/bottom the desktops move
    Timer {
        id: dndEdge
        interval: 16
        repeat: true
        running: root.dragWid !== ""
        property real last: 0
        property real viewSince: 0
        property real wsSince: 0
        onRunningChanged: {
            last = Date.now();
            viewSince = 0;
            wsSince = 0;
            if (!running) {
                root.effect.dndEdgeEnd(root.outName);
            }
        }
        onTriggered: {
            const t = Date.now();
            const dt = (t - last) / 1000;
            last = t;
            if (root.minimapIndex >= 0) {
                viewSince = 0;
                wsSince = 0;
                return;
            }
            const o = root.effect.dnd;
            const speed = 1 / root.zm;
            let moved = false;
            {
                const h = root.height;
                const strip = root.wsW;
                const x = root.dragX - root.x0;
                const y = Math.max(0, Math.min(h, root.dragY));
                const trig = Math.max(0, Math.min(o.wsHeight, h / 2));
                let d = 0;
                if (!root.dragInside || x < 0 || x >= strip) {
                    d = 0;
                } else if (y < trig) {
                    d = -(trig - y);
                } else if (h - y < trig) {
                    d = trig - (h - y);
                }
                d = trig < 0.01 ? 0 : d / trig * speed;
                if (d === 0) {
                    wsSince = 0;
                } else {
                    if (wsSince === 0) {
                        wsSince = t;
                    }
                    moved = true;
                    if (t - wsSince >= o.wsDelay) {
                        root.effect.dndEdgeWorkspace(d * dt * o.wsSpeed / 1500, root.outName);
                    }
                }
            }
            const di = root.desktopAt(root.dragY);
            if (!root.dragFloating && di >= 0 && root.dragInside) {
                // beside the minimap the right edge zone ends where the minimap starts
                const w = minimap.shown ? minimap.restX : root.width;
                const x = Math.max(0, Math.min(w, root.dragX));
                const trig = Math.max(0, Math.min(o.viewWidth, w / 2));
                let d = 0;
                if (x < trig) {
                    d = -(trig - x);
                } else if (w - x < trig) {
                    d = trig - (w - x);
                }
                d = trig < 0.01 ? 0 : d / trig * speed;
                if (d === 0) {
                    viewSince = 0;
                } else {
                    if (viewSince === 0) {
                        viewSince = t;
                    }
                    if (t - viewSince >= o.viewDelay) {
                        root.effect.scrollView(root.lay.desktops[di].id, d * dt * o.viewSpeed, root.outName);
                        root.updateHint();
                    }
                }
            }
        }
    }

    // niri's DnD hold: a drag-and-drop from another application held for 750 ms over a window activates it, over a desktop switches to it; the pointer is polled because KWin sends no pointer events
    Timer {
        id: dndHold
        interval: 50
        repeat: true
        running: root.mine && root.effect.seatDrag && !root.effect.closing && root.dragWid === ""
        property string target: ""
        property real since: 0
        // the minimap's card it is held over
        readonly property int card: running && target.startsWith("m") ? parseInt(target.substring(1)) : -1
        onRunningChanged: target = ""
        onTriggered: {
            const g = root.targetScreen.geometry;
            const c = root.effect.cursorPosition();
            const px = c.x - g.x;
            const py = c.y - g.y;
            if (px < 0 || py < 0 || px >= root.width || py >= root.height) {
                target = "";
                return;
            }
            const mi = minimap.indexAt(px, py);
            let hit = null;
            for (let i = 0; mi < 0 && i < tiles.count; i++) {
                const t = tiles.itemAt(i);
                if (t && t.visible && px >= t.x && px < t.x + t.width && py >= t.y && py < t.y + t.height
                    && (hit === null || t.z >= hit.z)) {
                    hit = t;
                }
            }
            let key = "";
            if (mi >= 0) {
                key = "m" + mi;
            } else if (hit !== null) {
                key = "w" + hit.wid;
            } else {
                const di = root.desktopAt(py);
                if (di >= 0 && px >= root.x0 && px < root.x0 + root.wsW
                    && py >= root.wsY(di) && py < root.wsY(di) + root.wsH) {
                    key = "d" + di;
                }
            }
            if (key === "") {
                target = "";
                return;
            }
            const t = Date.now();
            if (key !== target) {
                target = key;
                since = t;
            } else if (t - since >= 750) {
                // over the minimap it shows that desktop, and stays on the card
                if (mi >= 0) {
                    since = Infinity;
                    root.effect.goToDesktop(mi, root.outName);
                    return;
                }
                target = "";
                if (hit !== null) {
                    root.effect.activateWindow(hit.wid, hit.did, hit.di, root.outName);
                } else {
                    root.effect.activateDesktop(root.desktopAt(py), root.outName);
                }
            }
        }
    }

    // the window held in a drag: one item above everything, pinned to the pointer by its grab offset
    Item {
        id: grabbed
        property real grabX: 0
        property real grabY: 0
        readonly property string wid: root.dragWid !== "" ? root.dragWid : root.pressWid !== "" ? root.pressWid : root.sinkWid
        readonly property bool sinking: root.dragWid === "" && root.pressWid === "" && root.sinkWid !== ""
        readonly property Item src: { tiles.count; return wid !== "" ? root.tileOf(wid) : null; }
        readonly property bool shaded: src !== null && (src.rad > 0 || blurOn || src.nativeShadow)
        // the desktop under the window's middle: its blurred wallpaper is what is behind the window, as in the normal view
        readonly property Item under: {
            wsRows.count;
            const i = Math.round((y + height / 2 - root.height / 2) / (root.wsH + root.gap) + root.wsIndex);
            return wsRows.itemAt(Math.max(0, Math.min(wsRows.count - 1, i)));
        }
        readonly property bool blurOn: src !== null && src.blur && under !== null && under.blurReady
        x: root.dragWid !== "" || sinking ? root.dragX - grabX : root.pressX0 + root.pressOffX
        y: root.dragWid !== "" || sinking ? root.dragY - grabY : root.pressY0 + root.pressOffY
        visible: wid !== "" && root.mine && x < root.width && x + width > 0 && y < root.height && y + height > 0
        opacity: (root.dragFloating ? 1 : root.dragAlpha) * (src ? src.filterAlpha : 1) * (sinking ? 1 - root.sinkT : 1)
        z: 1000
        // over the minimap it shrinks around the pointer, so it does not hide the cards
        property real ghostScale: wid !== "" && (sinking || minimap.covers(root.dragX, root.dragY)) ? 0.3 : 1
        Behavior on ghostScale { NumberAnimation { duration: Math.max(0, root.effect.animMs(150)); easing.type: Easing.OutCubic } }
        readonly property real sinkScale: sinking ? 1 - 0.8 * root.sinkT : 1
        transform: [
            Scale {
                origin.x: root.dragX - grabbed.x
                origin.y: root.dragY - grabbed.y
                xScale: grabbed.ghostScale * grabbed.sinkScale
                yScale: grabbed.ghostScale * grabbed.sinkScale
            },
            Translate {
                x: grabbed.sinking ? root.sinkDX * root.sinkT : 0
                y: grabbed.sinking ? root.sinkDY * root.sinkT : 0
            }
        ]
        // built afresh for every press, so a thumbnail never keeps the previous window
        Loader {
            anchors.fill: parent
            active: grabbed.wid !== ""
            sourceComponent: Item {
                WinShadow {
                    shown: grabbed.src !== null && grabbed.src.shadow
                    litActive: true
                    radius: grabbed.src ? grabbed.src.rad : 0
                }
                KWinComponents.WindowThumbnail {
                    id: heldThumb
                    anchors.fill: parent
                    wId: grabbed.wid
                    visible: !grabbed.shaded
                }
                Loader {
                    x: grabbed.src ? -grabbed.src.padL : 0
                    y: grabbed.src ? -grabbed.src.padT : 0
                    width: parent.width + (grabbed.src ? grabbed.src.padL + grabbed.src.padR : 0)
                    height: parent.height + (grabbed.src ? grabbed.src.padT + grabbed.src.padB : 0)
                    active: grabbed.shaded
                    sourceComponent: ShaderEffect {
                        property var source: heldThumb
                        property var blurred: grabbed.blurOn ? grabbed.under.blurTex : null
                        property vector2d tileSize: Qt.vector2d(grabbed.width, grabbed.height)
                        property vector2d pad: grabbed.src ? Qt.vector2d(grabbed.src.padL, grabbed.src.padT) : Qt.vector2d(0, 0)
                        property vector2d itemSize: Qt.vector2d(width, height)
                        property real nativeShadow: grabbed.src && grabbed.src.nativeShadow ? 1 : 0
                        property real outlineWidth: Math.ceil(root.dpr) / root.dpr * root.zm
                        property real radius: grabbed.src ? grabbed.src.rad : 0
                        property real blurMix: grabbed.blurOn ? 1 : 0
                        property vector4d blurRect: grabbed.blurOn
                            ? Qt.vector4d((grabbed.x - grabbed.under.x) / grabbed.under.width, (grabbed.y - grabbed.under.y) / grabbed.under.height,
                                          grabbed.width / grabbed.under.width, grabbed.height / grabbed.under.height)
                            : Qt.vector4d(0, 0, 1, 1)
                        readonly property var info: grabbed.blurOn ? grabbed.under.blurInfo : null
                        property vector2d halfpixel: info ? Qt.vector2d(0.5 / info.size1.width, 0.5 / info.size1.height) : Qt.vector2d(0, 0)
                        property real offset: info ? info.offset : 0
                        property real saturation: info ? info.saturation : 1
                        property real noise: info ? info.noise : 0
                        property vector4d crop: grabbed.src ? Qt.vector4d(grabbed.src.cx, grabbed.src.cy, grabbed.src.cw, grabbed.src.ch) : Qt.vector4d(0, 0, 1, 1)
                        fragmentShader: "tile.frag.qsb"
                    }
                }
                Rectangle {
                    visible: grabbed.src !== null && grabbed.src.bw > 0
                    opacity: grabbed.src ? grabbed.src.decoAlpha : 1
                    anchors.fill: parent
                    anchors.margins: -border.width
                    radius: grabbed.src && grabbed.src.rad > 0 ? grabbed.src.rad + border.width : 0
                    color: "transparent"
                    border.width: grabbed.src ? grabbed.src.bw : 0
                    border.color: effect.borderActiveColor
                }
                Rectangle {
                    visible: effect.ringOn && grabbed.src !== null && (root.dragWid !== "" || grabbed.src.active)
                    opacity: grabbed.src ? grabbed.src.decoAlpha : 1
                    anchors.fill: parent
                    anchors.margins: -((grabbed.src ? grabbed.src.bw : 0) + border.width)
                    radius: grabbed.src && grabbed.src.rad > 0 ? grabbed.src.rad + grabbed.src.bw + border.width : 0
                    color: "transparent"
                    border.width: Math.max(1, effect.ringWidth * root.zm)
                    border.color: root.ringColor
                }
            }
        }
    }

    // the window dragged from another output, drawn under the pointer while it is over this one
    Item {
        id: ghost
        readonly property var fd: root.foreignDrag
        readonly property real k: fd ? root.width / fd.sw : 1
        // the tile grows from its size on the other output to this one's instead of jumping
        property real kk: k
        Behavior on kk { enabled: ghost.fd !== null; NumberAnimation { duration: Math.max(0, root.effect.animMs(150)); easing.type: Easing.OutCubic } }
        readonly property real px: fd ? fd.x - root.targetScreen.geometry.x : 0
        readonly property real py: fd ? fd.y - root.targetScreen.geometry.y : 0
        visible: fd !== null && root.mine && px >= 0 && px < root.width && py >= 0 && py < root.height
        x: px - (fd ? fd.x - fd.tx : 0) * kk
        y: py - (fd ? fd.y - fd.ty : 0) * kk
        width: fd ? fd.tw * kk : 0
        height: fd ? fd.th * kk : 0
        opacity: fd && !fd.floating ? root.moveAlpha : 1
        z: 100
        KWinComponents.WindowThumbnail {
            anchors.fill: parent
            wId: ghost.fd ? ghost.fd.wid : ""
        }
    }

    Rectangle {
        visible: root.hint !== null && root.hint.rect !== null
        color: root.hintColor
        radius: root.effect.cornerRadius * root.zm
        x: root.hint && root.hint.rect ? root.x0 + (root.hint.rect.x + root.hint.shift) * root.zm : 0
        y: root.hint && root.hint.rect ? root.wsY(root.hint.di) + root.hint.rect.y * root.zm : 0
        width: root.hint && root.hint.rect ? root.hint.rect.w * root.zm : 0
        height: root.hint && root.hint.rect ? root.hint.rect.h * root.zm : 0
        z: 50
    }

    // the minimap's card under the dragged window, -1 when it is not over one
    readonly property int minimapIndex: dragWid !== "" && dragInside ? minimap.indexAt(dragX, dragY) : -1
    // the card a drop would move the dragged window to: not the one of the desktop it is already on
    readonly property int minimapTarget: minimapIndex >= 0 && grabbed.src !== null && lay.desktops[minimapIndex]
        && lay.desktops[minimapIndex].id !== grabbed.src.did ? minimapIndex : -1

    // the pointer at the right edge brings the minimap out
    Item {
        anchors.right: parent.right
        width: Kirigami.Units.gridUnit
        height: parent.height
        visible: root.mine && root.effect.minimap
        z: 149
        HoverHandler { id: edgeHover }
    }

    // Every desktop as a small card at the right edge, shown while a window is dragged or the pointer is at that edge: a window
    // dropped on a card goes to the end of that desktop however far away it is, a click on a card brings the overview there
    Item {
        id: minimap
        // room for the frames around the cards
        readonly property real pad: Kirigami.Units.largeSpacing * 2
        readonly property real spacing: Kirigami.Units.largeSpacing * 1.5
        readonly property real cardRadius: Kirigami.Units.smallSpacing * 1.5
        // between a card and its frame, so the frame does not run into the windows on it
        readonly property real frameGap: 3
        readonly property real frameWidth: 3
        // the frames' white inner edge, only in a light theme: in a dark one it is too bright
        readonly property bool darkTheme: Kirigami.Theme.backgroundColor.hslLightness < 0.5
        readonly property color attentionColor: Kirigami.Theme.neutralTextColor
        readonly property int count: Math.max(1, root.lay.desktops.length)
        readonly property real aspect: root.width / Math.max(1, root.height)
        // smaller with many desktops, so all of them fit
        readonly property real cardH: Math.max(1, Math.min(Kirigami.Units.gridUnit * 7, (root.height - 4 * pad - (count - 1) * spacing) / count))
        readonly property real cardW: cardH * aspect
        // where the dragged window, or something dragged from an app, would go
        readonly property int dropIndex: root.minimapTarget >= 0 ? root.minimapTarget : dndHold.card
        readonly property bool wanted: root.effect.minimap && root.mine && !root.effect.closing && root.p > 0
            && (root.dragWid !== "" || root.effect.seatDrag || edgeHover.hovered || panelHover.hovered)
        property bool shown: false
        onWantedChanged: {
            if (wanted) {
                hideTimer.stop();
                shown = true;
            } else if (root.effect.closing) {
                shown = false;
            } else {
                hideTimer.restart();
            }
        }
        // stays a moment after the pointer leaves it, so it does not hide on the way back to it
        Timer {
            id: hideTimer
            interval: 600
            onTriggered: minimap.shown = false
        }
        property real appear: shown ? 1 : 0
        Behavior on appear { NumberAnimation { duration: Math.max(0, root.effect.animMs(150)); easing.type: Easing.OutCubic } }

        // where it is when fully out
        readonly property real restX: root.width - width - pad
        width: cardW + 2 * pad
        height: cards.implicitHeight + 2 * pad
        x: restX + (1 - appear) * (width + pad)
        y: (root.height - height) / 2
        visible: appear > 0
        opacity: appear * root.pc
        z: 150

        function covers(px, py) {
            return shown && px >= restX && px < restX + width && py >= y && py < y + height;
        }

        // the card at (px, py) in the scene's coordinates, -1 outside the minimap; the spacing counts as the nearest card's
        function indexAt(px, py) {
            if (!covers(px, py)) {
                return -1;
            }
            const i = Math.floor((py - y - pad + spacing / 2) / (cardH + spacing));
            return Math.max(0, Math.min(root.lay.desktops.length - 1, i));
        }

        HoverHandler { id: panelHover }
        // takes the clicks, so none reaches a window under it; a press that became a drag is not a click
        MouseArea {
            anchors.fill: parent
            property point pressAt
            onPressed: mouse => pressAt = Qt.point(mouse.x, mouse.y)
            onClicked: mouse => {
                const i = minimap.indexAt(minimap.x + mouse.x, minimap.y + mouse.y);
                if (i >= 0 && Math.hypot(mouse.x - pressAt.x, mouse.y - pressAt.y) < Qt.styleHints.startDragDistance) {
                    root.effect.goToDesktop(i, root.outName);
                }
            }
        }

        Rectangle {
            anchors.fill: parent
            radius: minimap.cardRadius + minimap.pad
            color: Qt.rgba(0, 0, 0, 0.35)
        }

        Column {
            id: cards
            x: minimap.pad
            y: minimap.pad
            spacing: minimap.spacing

            Repeater {
                model: root.mine && root.effect.minimap ? desktopModel : null
                delegate: Item {
                    id: card
                    required property var desktop
                    required property int index
                    readonly property var d: root.lay.desktops[index] ?? null
                    readonly property bool target: index === minimap.dropIndex
                        || (root.dragWid === "" && root.pressWid === "" && !root.effect.seatDrag && cardHover.hovered)
                    readonly property bool selected: index === Math.round(root.wsIndex)
                    // a window on the desktop asks for attention, also a minimized one
                    readonly property bool attention: {
                        for (let i = 0; i < allWindows.count; i++) {
                            const o = allWindows.objectAt(i);
                            if (o && o.window && o.window.demandsAttention && o.window.desktops.includes(card.desktop)) {
                                return true;
                            }
                        }
                        return false;
                    }
                    // screen px to card px
                    readonly property real k: width / Math.max(1, root.width)
                    width: minimap.cardW
                    height: minimap.cardH
                    z: target ? 1 : 0
                    // while one card is the target the others step back
                    opacity: minimap.dropIndex >= 0 && !target ? 0.55 : 1
                    Behavior on opacity { NumberAnimation { duration: Math.max(0, root.effect.animMs(150)) } }

                    HoverHandler { id: cardHover }

                    Item {
                        id: face
                        anchors.fill: parent
                        layer.enabled: true
                        layer.smooth: true
                        layer.effect: ShaderEffect {
                            property vector2d itemSize: Qt.vector2d(face.width, face.height)
                            property real radius: minimap.cardRadius
                            fragmentShader: "desk.frag.qsb"
                        }
                        Rectangle {
                            anchors.fill: parent
                            color: Kirigami.Theme.backgroundColor
                        }
                        DeskWall {
                            width: root.width
                            height: root.height
                            scale: card.k
                            transformOrigin: Item.TopLeft
                            desk: card.desktop
                        }
                        // the windows where Kiri has them on that desktop, in the theme's colours with their app's icon
                        Repeater {
                            model: {
                                const d = card.d;
                                if (!d) {
                                    return [];
                                }
                                const out = [];
                                d.cols.forEach(c => c.wins.forEach(w => {
                                    if (!c.tab || w.top === true) {
                                        out.push(w);
                                    }
                                }));
                                (d.floats || []).forEach(w => out.push(w));
                                return out;
                            }
                            delegate: Rectangle {
                                id: miniWin
                                required property var modelData
                                readonly property QtObject win: root.windowById[modelData.id] || null
                                readonly property bool attention: win !== null && win.demandsAttention
                                x: (modelData.x - root.lay.screen.x) * card.k
                                y: (modelData.y - root.lay.screen.y) * card.k
                                width: modelData.w * card.k
                                height: modelData.h * card.k
                                radius: 3
                                color: Qt.rgba(Kirigami.Theme.backgroundColor.r, Kirigami.Theme.backgroundColor.g, Kirigami.Theme.backgroundColor.b, 0.9)
                                border.width: attention ? 2 : 1
                                border.color: attention ? minimap.attentionColor
                                    : modelData.id === root.lay.active ? root.ringColor
                                    : Qt.rgba(Kirigami.Theme.textColor.r, Kirigami.Theme.textColor.g, Kirigami.Theme.textColor.b, 0.3)
                                // dimmed while it is held, like its tile
                                opacity: modelData.id === root.dragWid || modelData.id === root.pressWid ? 0.3 : 1
                                Kirigami.Icon {
                                    anchors.centerIn: parent
                                    width: Math.min(minimap.cardH * 0.35, Math.min(parent.width, parent.height) * 0.8)
                                    height: width
                                    source: miniWin.win ? miniWin.win.icon : ""
                                }
                                // dragged from here like from its tile, e.g. from a desktop far away to the one shown
                                TapHandler {
                                    acceptedButtons: Qt.LeftButton
                                    onPressedChanged: {
                                        const t = root.tileOf(miniWin.modelData.id);
                                        if (pressed && t !== null && !t.closing) {
                                            root.pressOn(t, true);
                                        }
                                    }
                                }
                            }
                        }
                    }

                    // the desktop the overview is on: a light tint that shows on a desktop full of white windows too, and a frame
                    Rectangle {
                        anchors.fill: parent
                        radius: minimap.cardRadius
                        color: root.highlightAlpha(0.2)
                        visible: card.selected && !card.target
                    }
                    Rectangle {
                        anchors.fill: parent
                        anchors.margins: -(minimap.frameGap + minimap.frameWidth)
                        radius: minimap.cardRadius + minimap.frameGap + minimap.frameWidth
                        color: "transparent"
                        border.width: minimap.frameWidth
                        border.color: Kirigami.Theme.highlightColor
                        visible: card.selected && !card.target
                        Rectangle {
                            anchors.fill: parent
                            anchors.margins: minimap.frameWidth
                            radius: minimap.cardRadius + minimap.frameGap
                            color: "transparent"
                            border.width: 1
                            border.color: "white"
                            visible: !minimap.darkTheme
                        }
                    }

                    // where the drop goes, or the hovered card: a thicker frame with a fill and a glow, which stands out on any
                    // wallpaper and does not mix up with the selected desktop's
                    Kirigami.ShadowedRectangle {
                        anchors.fill: parent
                        anchors.margins: -(minimap.frameGap + minimap.frameWidth + 1)
                        radius: minimap.cardRadius + minimap.frameGap + minimap.frameWidth + 1
                        color: root.highlightAlpha(0.35)
                        border.width: minimap.frameWidth + 1
                        border.color: Kirigami.Theme.highlightColor
                        shadow.size: Kirigami.Units.gridUnit
                        shadow.color: root.highlightAlpha(0.8)
                        opacity: card.target ? 1 : 0
                        visible: opacity > 0
                        Behavior on opacity { NumberAnimation { duration: Math.max(0, root.effect.animMs(150)) } }
                        Rectangle {
                            anchors.fill: parent
                            anchors.margins: minimap.frameWidth + 1
                            radius: minimap.cardRadius + minimap.frameGap
                            color: "transparent"
                            border.width: 1
                            border.color: "white"
                            visible: !minimap.darkTheme
                        }
                    }

                    // the desktop's number, with its name while it is the target
                    Rectangle {
                        x: Kirigami.Units.smallSpacing
                        y: Kirigami.Units.smallSpacing
                        width: Math.max(height, label.implicitWidth + Kirigami.Units.smallSpacing * (card.target ? 3 : 1))
                        height: label.implicitHeight
                        radius: height / 2
                        color: card.target || card.selected ? Kirigami.Theme.highlightColor : Qt.rgba(0, 0, 0, 0.6)
                        Text {
                            id: label
                            anchors.centerIn: parent
                            text: card.target ? (card.index + 1) + "  " + card.desktop.name : card.index + 1
                            color: card.target || card.selected ? Kirigami.Theme.highlightedTextColor : "white"
                            font.pointSize: Kirigami.Theme.smallFont.pointSize
                            font.bold: card.target
                        }
                    }

                    // a window there asks for attention; last, over the frames
                    Rectangle {
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: Kirigami.Units.smallSpacing
                        width: Kirigami.Units.smallSpacing * 3
                        height: width
                        radius: width / 2
                        color: minimap.attentionColor
                        border.width: 1
                        border.color: "white"
                        visible: card.attention
                    }
                }
            }
        }
    }

    // the panels, fading out as the overview opens. Over the tiles, like over windows in the normal view, but under the
    // windows KWin stacks above them (an active full-screen window), so such a window covers them as it grows back.
    // A panel under a full-screen window is not on screen before or after the overview, so it does not fade in at all
    Repeater {
        id: docks
        model: KWinComponents.WindowFilterModel {
            desktop: root.currentDesktop
            screenName: root.targetScreen ? root.targetScreen.name : ""
            windowModel: stackModel
            windowType: KWinComponents.WindowFilterModel.Dock
        }
        KWinComponents.WindowThumbnail {
            readonly property int order: model.window.stackingOrder
            visible: !model.window.hidden && opacity > 0
            wId: model.window.internalId
            x: model.window.x - root.targetScreen.geometry.x
            y: model.window.y - root.targetScreen.geometry.y
            z: 40 + order / 10000
            width: model.window.width
            height: model.window.height
            opacity: order < root.fullScreenTop ? 0 : 1 - Math.min(1, root.pc * 2)
        }
    }
    KWinComponents.WindowModel { id: stackModel }
    // KWin's windows by id, kept up to date through the model (Workspace.windows has no change signal for bindings)
    Instantiator {
        id: allWindows
        model: stackModel
        delegate: QtObject {
            readonly property QtObject window: model.window
        }
    }
    readonly property var windowById: {
        const m = {};
        for (let i = 0; i < allWindows.count; i++) {
            const o = allWindows.objectAt(i);
            if (o && o.window) {
                m[String(o.window.internalId)] = o.window;
            }
        }
        return m;
    }
    // ids of the windows that ask for attention, themselves or through a dialog (also a dialog's dialog)
    readonly property var attentionIds: {
        const m = {};
        for (let i = 0; i < allWindows.count; i++) {
            let w = allWindows.objectAt(i)?.window;
            if (!w || !w.demandsAttention) {
                continue;
            }
            for (let n = 0; n < 10 && w.transientFor; n++) {
                w = w.transientFor;
            }
            m[String(w.internalId)] = true;
        }
        return m;
    }
    Instantiator {
        id: fullScreens
        model: KWinComponents.WindowFilterModel {
            desktop: root.currentDesktop
            screenName: root.targetScreen ? root.targetScreen.name : ""
            windowModel: stackModel
        }
        delegate: QtObject {
            readonly property int order: model.window.fullScreen && !model.window.minimized ? model.window.stackingOrder : -1
        }
    }
    // the stacking order of the topmost full-screen window on this screen's current desktop, -1 without one
    readonly property int fullScreenTop: {
        let top = -1;
        for (let i = 0; i < fullScreens.count; i++) {
            const f = fullScreens.objectAt(i);
            if (f) {
                top = Math.max(top, f.order);
            }
        }
        return top;
    }
    readonly property int dockTop: {
        let top = -1;
        for (let i = 0; i < docks.count; i++) {
            const d = docks.itemAt(i);
            if (d) {
                top = Math.max(top, d.order);
            }
        }
        return top;
    }

    readonly property bool onMainScreen: effect.mainScreen === "" || effect.mainScreen === outName
    PlasmaExtras.SearchField {
        id: searchField
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: parent.top
        // Only the main screen shows it. On the others it is moved out of view instead of hidden: the active screen gets the
        // keys, and an invisible field would not take the typed text
        anchors.topMargin: root.onMainScreen ? Kirigami.Units.largeSpacing * 2 : -2 * height
        width: Math.min(parent.width, 20 * Kirigami.Units.gridUnit)
        opacity: root.pc
        visible: opacity > 0
        focus: true
        text: root.effect.searchText
        onTextChanged: root.effect.searchText = text
        z: 200
    }

    // what KRunner finds for the typed text: applications, files, settings, sums...
    Loader {
        id: searchResults
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: searchField.bottom
        anchors.topMargin: Kirigami.Units.largeSpacing
        width: Math.min(parent.width - 2 * Kirigami.Units.gridUnit, 36 * Kirigami.Units.gridUnit)
        opacity: root.pc
        visible: opacity > 0
        z: 200
        readonly property bool wanted: root.onMainScreen && root.effect.searchText.trim() !== ""
        onItemChanged: {
            if (root.onMainScreen) {
                root.effect.searchResults = item !== null;
            }
        }
        Connections {
            target: root.effect
            enabled: searchResults.item !== null
            function onSearchMove(down) { searchResults.item.move(down); }
            function onSearchRun(modifiers) { searchResults.item.run({ modifiers: modifiers }); }
        }
        onWantedChanged: {
            if (wanted) {
                setSource("SearchResults.qml", {
                    effect: root.effect,
                    maxHeight: Qt.binding(() => Math.max(0, root.height - searchResults.y - 2 * Kirigami.Units.gridUnit)),
                });
            } else {
                source = "";
            }
        }
    }

    property real wheelY: 0
    property real wheelX: 0
    property real wheelLast: 0
    // niri: the wheel steps the desktops (50 ms cooldown), Shift+wheel and the horizontal wheel focus columns; touchpad scrolling is the overview scroll swipe
    WheelHandler {
        acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
        onWheel: event => {
            const inv = event.inverted ? -1 : 1;
            const mods = event.modifiers & ~Qt.KeypadModifier;
            const under = root.desktopAt(point.position.y);
            const underId = under >= 0 ? root.lay.desktops[under].id : "";
            if (event.pixelDelta.x !== 0 || event.pixelDelta.y !== 0) {
                if (mods === Qt.NoModifier && underId !== "") {
                    root.effect.touchpadScroll(-inv * event.pixelDelta.x * root.width / 1200, -inv * event.pixelDelta.y, underId, root.outName);
                }
                return;
            }
            if (mods !== Qt.NoModifier && mods !== Qt.ShiftModifier) {
                return;
            }
            let vertical = -inv * event.angleDelta.y, horizontal = inv * event.angleDelta.x;
            if (mods === Qt.ShiftModifier) {
                horizontal = vertical !== 0 ? vertical : -horizontal;
                vertical = 0;
            }
            root.wheelY += vertical;
            root.wheelX += horizontal;
            while (Math.abs(root.wheelY) >= 120) {
                const dir = root.wheelY > 0 ? 1 : -1;
                root.wheelY -= dir * 120;
                const t = Date.now();
                if (t - root.wheelLast >= 50) {
                    root.wheelLast = t;
                    root.effect.stepDesktop(dir, root.outName);
                }
            }
            while (Math.abs(root.wheelX) >= 120) {
                const dir = root.wheelX > 0 ? 1 : -1;
                root.wheelX -= dir * 120;
                if (underId !== "") {
                    root.effect.focusColumn(underId, dir, root.outName);
                }
            }
        }
    }
    DragHandler {
        id: rightDrag
        target: null
        acceptedButtons: Qt.RightButton
        // niri's SpatialMovementGrab moves the view from the press on: no threshold to cross, so no catch-up jump
        dragThreshold: 0
        property real last: 0
        onActiveChanged: last = 0
        onTranslationChanged: {
            if (!active) {
                return;
            }
            const i = root.desktopAt(centroid.position.y);
            if (i >= 0) {
                root.effect.scrollView(root.lay.desktops[i].id, -(translation.x - last) / root.zm, root.outName);
            }
            last = translation.x;
        }
    }

    Keys.priority: Keys.BeforeItem
    Keys.onPressed: event => {
        if (event.key === Qt.Key_Escape) {
            if (root.dragWid !== "") {
                root.cancelDrag();
            } else if (root.effect.searchText !== "") {
                root.effect.searchText = "";
            } else {
                root.effect.requestClose();
            }
            event.accepted = true;
        } else if (root.effect.searchResults && (event.key === Qt.Key_Up || event.key === Qt.Key_Down)) {
            // with a search typed, the arrows and Enter are for KRunner's results
            root.effect.searchMove(event.key === Qt.Key_Down);
            event.accepted = true;
        } else if (root.effect.searchResults && (event.key === Qt.Key_Return || event.key === Qt.Key_Enter)) {
            root.effect.searchRun(event.modifiers & ~Qt.KeypadModifier);
            event.accepted = true;
        } else if (event.key === Qt.Key_Left && (event.modifiers & ~Qt.KeypadModifier) === Qt.NoModifier) {
            root.effect.invokeKiriAction("focus-left");
            event.accepted = true;
        } else if (event.key === Qt.Key_Right && (event.modifiers & ~Qt.KeypadModifier) === Qt.NoModifier) {
            root.effect.invokeKiriAction("focus-right");
            event.accepted = true;
        } else if (event.key === Qt.Key_Up && (event.modifiers & ~Qt.KeypadModifier) === Qt.NoModifier) {
            root.effect.invokeKiriAction("focus-window-or-desktop-up");
            event.accepted = true;
        } else if (event.key === Qt.Key_Down && (event.modifiers & ~Qt.KeypadModifier) === Qt.NoModifier) {
            root.effect.invokeKiriAction("focus-window-or-desktop-down");
            event.accepted = true;
        } else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
            const a = root.lay.active;
            let activated = false;
            for (let i = 0; i < winModel.count; i++) {
                const w = winModel.get(i);
                if (w.wid === a && (root.query === "" || w.title.toLowerCase().indexOf(root.query) !== -1)) {
                    root.effect.activateWindow(w.wid, w.did, w.di, root.outName);
                    activated = true;
                    break;
                }
            }
            // nothing to activate (an empty desktop reached with Up/Down): close the overview there, as niri does;
            // with a search typed, a miss just does nothing
            if (!activated && root.query === "") {
                root.effect.requestClose();
            }
            event.accepted = true;
        }
    }
    Keys.forwardTo: [searchField]
}
