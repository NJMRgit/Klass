import QtQuick 6.0
import QtQml 6.0
import org.kde.kwin 3.0
import org.kde.notification 1.0
import QtCore as QC
import org.kde.plasma.workspace.dbus as DBus
import "../code/main.js" as Karousel
import "Panels.js" as Panels

Item {
    id: qmlBase

    // the Plasma accent colour, for the rings when the decorations effect is not there
    SystemPalette { id: accentPalette }

    // The colour scheme roles a colour setting can name ("accent", "text 20%"), for
    // the plain rings; the effects read them from the colour scheme itself
    // (effect-cpp/common/KlassColor.h). Base roles come from SystemPalette; the
    // Kirigami-only roles load SchemeColors.qml on first use so Kirigami is not
    // pulled in at every KWin start when those names are not used.
    readonly property var baseSchemeRoles: ({
        "accent": accentPalette.highlight, "highlight": accentPalette.highlight, "highlighted-text": accentPalette.highlightedText,
        "window": accentPalette.window, "header": accentPalette.window, "titlebar": accentPalette.window, "inactive-titlebar": accentPalette.window,
        "window-text": accentPalette.windowText, "header-text": accentPalette.windowText, "titlebar-text": accentPalette.windowText,
        "view": accentPalette.base, "text": accentPalette.text,
        "button": accentPalette.button, "button-text": accentPalette.buttonText,
    })
    readonly property var extraSchemeRoles: ({
        "inactive-text": "disabledText", "inactive-titlebar-text": "disabledText",
        "link": "link", "visited-link": "visitedLink",
        "focus": "focus", "hover": "hover",
        "negative": "negative", "neutral": "neutral", "positive": "positive",
    })
    Loader {
        id: schemeColors
        source: ""
    }
    function schemeRole(name) {
        if (name in baseSchemeRoles) {
            return baseSchemeRoles[name];
        }
        if (!(name in extraSchemeRoles)) {
            return undefined;
        }
        if (schemeColors.item === null) {
            schemeColors.source = "SchemeColors.qml";
        }
        return schemeColors.item === null ? undefined : schemeColors.item[extraSchemeRoles[name]];
    }
    function schemeColor(value) {
        const m = /^\s*([a-z][a-z-]*)(?:\s+(\d*\.?\d+)(%?))?\s*$/.exec(String(value ?? "").toLowerCase());
        if (m === null || (!(m[1] in baseSchemeRoles) && !(m[1] in extraSchemeRoles))) {
            return value;
        }
        const c = schemeRole(m[1]);
        if (c === undefined) {
            return value;
        }
        return m[2] === undefined ? c : Qt.alpha(c, Math.min(1, Number(m[2]) / (m[3] === "%" ? 100 : 1)));
    }

    // the tile springs (Glider/Timed): stepped by one driver per frame instead of one Connections per spring
    property var glideSteppers: []
    function registerGlide(stepper) {
        if (qmlBase.glideSteppers.indexOf(stepper) === -1) {
            qmlBase.glideSteppers.push(stepper);
        }
    }
    function unregisterGlide(stepper) {
        const i = qmlBase.glideSteppers.indexOf(stepper);
        if (i !== -1) {
            qmlBase.glideSteppers.splice(i, 1);
        }
    }
    function stepGlides() {
        const list = qmlBase.glideSteppers;
        for (let i = list.length - 1; i >= 0; i--) {
            const stepper = list[i];
            if (stepper && stepper.handle >= 0) {
                stepper.stepGlide();
            }
        }
    }

    property var karouselInstance
    property var ringConfig: ({})
    // which touchpad gestures are on: {scroll, desktopSwitch, overview}
    property var gestureConfig: ({})
    property var borderRings: ({})
    property int ringCounter: 0
    // bumped when the windows above the other windows change, so the rings and tab indicators recompute their cut-outs
    property int windowsTick: 0
    property var tabIndicators: []
    // JSON of every desktop's tabbed columns, for the compiled effect that paints their indicators
    property string tabGroups: "[]"
    property string visualPositions: "{}"
    property string parkedPositions: "{}"
    property string windowOutputs: "{}"
    property string windowOpacities: "{}"
    property string insertHint: "null"
    // JSON for the compiled effect: every appearance setting as the script resolves it (niri import included), the per-window
    // overrides of niri's window rules, and the ids of the windows that ask for attention
    property string decorationsConfig: ""
    property string windowDecorations: "{}"
    property string urgentWindows: "[]"
    // true while the C++ effect klass_decorations is loaded: it paints the ring and borders (and rounds corners)
    // with the window itself, so these QML windows are only the fallback
    property bool decorationsEffect: false
    // with borders on, the focus ring goes around the border, like in niri
    readonly property int ringInset: ringConfig.borderEnabled === true ? (ringConfig.borderWidth ?? 0) : 0

    Instantiator {
        model: qmlBase.ringConfig.tabIndicatorEnabled === true && !qmlBase.decorationsEffect ? qmlBase.tabIndicators.length : 0
        delegate: TabIndicator {
            tag: String(index)
            windowsTick: qmlBase.windowsTick
            info: qmlBase.tabIndicators[index] ?? ({ x: 0, y: 0, width: 1, height: 1, vertical: true, count: 0, active: 0 })
            wanted: info.count >= 1 && (info.count >= 2 || qmlBase.ringConfig.tabIndicatorHideWhenSingleTab !== true)
            activeColor: qmlBase.schemeColor(qmlBase.ringConfig.tabIndicatorActiveColor)
            inactiveColor: qmlBase.schemeColor(qmlBase.ringConfig.tabIndicatorInactiveColor)
            cornerRadius: qmlBase.ringConfig.tabIndicatorCornerRadius ?? 0
        }
    }

    Ring {
        id: focusRing
        tag: "focus"
        windowsTick: qmlBase.windowsTick
        wanted: qmlBase.ringConfig.focusRingEnabled === true && !qmlBase.decorationsEffect
        target: Workspace.activeWindow
        ringWidth: qmlBase.ringConfig.focusRingWidth ?? 0
        inset: qmlBase.ringInset
        ringColor: qmlBase.schemeColor(qmlBase.ringConfig.focusRingUseAccent === true ? "accent" : qmlBase.ringConfig.focusRingActiveColor)
    }

    Component {
        id: borderRingComponent
        Ring {
            windowsTick: qmlBase.windowsTick
            property bool isActive: target === Workspace.activeWindow
            // a hidden tab sits right under the active one, its border would cover the active border
            readonly property bool coveredByActive: {
                const a = Workspace.activeWindow;
                if (isActive || a === null || target === null) {
                    return false;
                }
                const g = target.frameGeometry, ag = a.frameGeometry;
                return g.x === ag.x && g.y === ag.y && g.width === ag.width && g.height === ag.height;
            }
            wanted: qmlBase.ringConfig.borderEnabled === true && !coveredByActive && !qmlBase.decorationsEffect
            ringWidth: qmlBase.ringConfig.borderWidth ?? 0
            ringColor: qmlBase.schemeColor(isActive ? (qmlBase.ringConfig.borderUseAccent === true ? "accent" : qmlBase.ringConfig.borderActiveColor) : qmlBase.ringConfig.borderInactiveColor)
        }
    }

    // true while the compiled effect klass_swipe is loaded: it hands over the raw, uncapped 3-finger swipe,
    // which replaces KWin's handler progress (capped at 200 units) for scrolling
    property bool swipeEffect: false
    // true while the compiled effect klass_overview (niri's overview) is loaded. The script drives it: a call is a
    // JSON {m: method, a: string argument, n: counter}, and while it is open the script polls it for what happened
    property bool overviewEffect: false
    property string overviewCall: ""
    property bool overviewPolling: false
    // true while Plasma's panel or desktop edit mode is on: the overview does not open then
    property bool plasmaEditMode: false
    // KWin shows the desktop (Peek at Desktop); the scripting API cannot tell: the last answer of queryShowingDesktop
    property bool showingDesktop: false
    property bool overviewPollPending: false
    property double overviewPollSince: 0
    property bool swipePollPending: false
    property bool swipeFast: false
    // the script's calls to klass_swipe (begin / release / cancel of a raw swipe it paints itself): JSON {m, a, n};
    // swipeVisual is the effect's answer to the last begin: true when it paints this swipe
    property string swipeCall: ""
    property bool swipeVisual: false
    onSwipeCallChanged: {
        if (swipeCall === "") {
            return;
        }
        const call = JSON.parse(swipeCall);
        qmlBase.dbusCall(
            {
                service: "org.kde.KWin",
                path: "/KlassSwipe",
                iface: "org.kde.kwin.KWin.SwipeEffect",
                member: "command",
                arguments: [new DBus.string(call.a)],
                signature: "(s)",
            },
            (reply) => {
                if (call.m === "begin") {
                    const value = reply && reply.value !== undefined && reply.value !== null && typeof reply.value === "object" && "value" in reply.value ? reply.value.value : reply.value;
                    qmlBase.swipeVisual = value === true;
                }
            },
            (error) => { if (call.m === "begin") { qmlBase.swipeVisual = false; } },
        );
    }
    // KWin before 6.7 (Kubuntu 26.04): the DBus module of plasma-workspace 6.6 crashes KWin when KWin itself answers a call with a
    // string or a number, so calls to KWin (the effects, its own interfaces) go through KWin's DBusCall there. The reply is
    // handed over like the module's: an object whose value is the first return value.
    readonly property bool kwinOldDBus: {
        const v = String(Qt.application.version).split(".");
        return v.length >= 2 && (Number(v[0]) < 6 || (Number(v[0]) === 6 && Number(v[1]) < 7));
    }
    function dbusCall(spec, resolve, reject) {
        if (!kwinOldDBus || spec.service !== "org.kde.KWin") {
            DBus.SessionBus.asyncCall(spec, resolve, reject);
            return;
        }
        const call = Qt.createQmlObject("import QtQuick; import org.kde.kwin 3.0; DBusCall {}", qmlBase, "klassDBusCall");
        call.service = spec.service;
        call.path = spec.path;
        call.dbusInterface = spec.iface;
        call.method = spec.member;
        call.arguments = (spec.arguments || []).map((a) => a !== null && typeof a === "object" && "value" in a ? a.value : a);
        call.finished.connect((values) => {
            call.destroy();
            if (resolve) { resolve({ value: values.length > 0 ? values[0] : undefined }); }
        });
        call.failed.connect(() => {
            call.destroy();
            if (reject) { reject({ error: { message: "the D-Bus call failed" } }); }
        });
        call.call();
    }

    // The effects keep what the script told them in the instance of the effect, and the effect can be unloaded and loaded
    // again between two checks (a mode switch): isEffectLoaded says true both times. generation() tells the instances
    // apart; callback(generation) is called with -1 when the effect does not answer (an older build, or not there).
    function effectGeneration(path, iface, callback) {
        qmlBase.dbusCall(
            {
                service: "org.kde.KWin",
                path: path,
                iface: iface,
                member: "generation",
                arguments: [],
                signature: "()",
            },
            (reply) => {
                const value = reply && reply.value !== undefined && reply.value !== null && typeof reply.value === "object" && "value" in reply.value ? reply.value.value : reply.value;
                callback(typeof value === "number" ? value : -1);
            },
            (error) => { callback(-1); },
        );
    }
    function checkSwipeEffect() {
        qmlBase.dbusCall(
            {
                service: "org.kde.KWin",
                path: "/Effects",
                iface: "org.kde.kwin.Effects",
                member: "isEffectLoaded",
                arguments: [new DBus.string("klass_swipe")],
                signature: "(s)",
            },
            (reply) => {
                const value = reply && reply.value !== undefined && reply.value !== null && typeof reply.value === "object" && "value" in reply.value ? reply.value.value : reply.value;
                const loaded = value === true;
                if (!loaded && qmlBase.swipeEffect) {
                    qmlBase.resetEffectHeal();
                }
                qmlBase.swipeEffect = loaded;
            },
            (error) => { if (qmlBase.swipeEffect) { qmlBase.resetEffectHeal(); } qmlBase.swipeEffect = false; },
        );
    }
    function checkOverviewEffect() {
        qmlBase.dbusCall(
            {
                service: "org.kde.KWin",
                path: "/Effects",
                iface: "org.kde.kwin.Effects",
                member: "isEffectLoaded",
                arguments: [new DBus.string("klass_overview")],
                signature: "(s)",
            },
            (reply) => {
                const value = reply && reply.value !== undefined && reply.value !== null && typeof reply.value === "object" && "value" in reply.value ? reply.value.value : reply.value;
                const loaded = value === true;
                if (!loaded && qmlBase.overviewEffect) {
                    qmlBase.resetEffectHeal();
                }
                if (loaded && !qmlBase.overviewEffect) {
                    overviewWarmTimer.restart();
                }
                qmlBase.overviewEffect = loaded;
                if (loaded) {
                    qmlBase.effectGeneration("/KlassOverview", "org.kde.klass.Overview", (generation) => {
                        if (generation >= 0 && generation !== qmlBase.overviewGeneration) {
                            qmlBase.overviewGeneration = generation;
                            qmlBase.sendOverviewStyle(); // a new instance of the effect: it has no style yet
                        }
                    });
                }
            },
            (error) => { /* a busy compositor times out: keep what is known, or Meta+O would fall back to Plasma's overview */ },
        );
    }
    // a while (15 s) after the effect has loaded, when the first frames are long shown: it builds its scene once, invisibly.
    // Not at login: the compositor is busy with the splash, the panel and the hand-over from the login screen then
    Timer {
        id: overviewWarmTimer
        interval: 15000
        onTriggered: if (qmlBase.overviewEffect && !qmlBase.overviewPolling) qmlBase.karouselInstance.overviewWarm()
    }
    // windows that came after the warm-up: build their tiles while nothing is on screen, once things have been quiet for 2 s
    Timer {
        id: overviewRewarmTimer
        interval: 2000
        onTriggered: if (qmlBase.overviewEffect && !qmlBase.overviewPolling) qmlBase.karouselInstance.overviewWarm()
    }
    property int overviewWarmPoke: 0
    onOverviewWarmPokeChanged: {
        // not before the first warm-up (it has its own timer), and not while the overview is open
        if (qmlBase.overviewEffect && !overviewWarmTimer.running && !qmlBase.overviewPolling) {
            overviewRewarmTimer.restart();
        }
    }
    property int overviewPollErrors: 0
    property int overviewGeneration: -1
    property int overviewStyleSeq: 0
    onOverviewCallChanged: {
        if (overviewCall === "") {
            return;
        }
        const call = JSON.parse(overviewCall);
        qmlBase.dbusCall(
            {
                service: "org.kde.KWin",
                path: "/KlassOverview",
                iface: "org.kde.klass.Overview",
                member: call.m,
                arguments: call.a === "" ? [] : [new DBus.string(call.a)],
                signature: call.a === "" ? "()" : "(s)",
            },
            () => {},
            (error) => {},
        );
    }
    function pollOverview() {
        // a reply that never arrives must not stop the polling for good
        if (overviewPollPending && Date.now() - overviewPollSince < 500) {
            return;
        }
        overviewPollPending = true;
        overviewPollSince = Date.now();
        qmlBase.dbusCall(
            {
                service: "org.kde.KWin",
                path: "/KlassOverview",
                iface: "org.kde.klass.Overview",
                member: "poll",
                arguments: [],
                signature: "()",
            },
            (reply) => {
                qmlBase.overviewPollPending = false;
                qmlBase.overviewPollErrors = 0;
                const value = reply && reply.value !== undefined && reply.value !== null && typeof reply.value === "object" && "value" in reply.value ? reply.value.value : reply.value;
                if (typeof value === "string") {
                    qmlBase.karouselInstance.overviewPoll(value);
                }
            },
            (error) => {
                qmlBase.overviewPollPending = false;
                // a vanished effect must not leave the script in overview mode (no cursor warps) for ever
                if (++qmlBase.overviewPollErrors >= 25) { qmlBase.overviewPollErrors = 0; qmlBase.overviewPolling = false; }
            },
        );
    }
    // plasmashell sends no signal when the edit mode changes, so it is asked (no D-Bus activation exists for it):
    // twice a second while the overview or a raw swipe needs it, and only every 2 s when idle
    property bool editModePending: false
    Timer {
        interval: qmlBase.overviewPolling || swipeTimer.running ? 500 : 2000
        repeat: true
        running: true
        onTriggered: {
            if (qmlBase.editModePending) {
                return; // plasmashell has not answered the last question
            }
            qmlBase.editModePending = true;
            qmlBase.dbusCall(
            {
                service: "org.kde.plasmashell",
                path: "/PlasmaShell",
                iface: "org.freedesktop.DBus.Properties",
                member: "Get",
                arguments: [new DBus.string("org.kde.PlasmaShell"), new DBus.string("editMode")],
                signature: "(ss)",
            },
            (reply) => {
                let value = reply ? reply.value : undefined;
                while (value !== undefined && value !== null && typeof value === "object" && "value" in value) {
                    value = value.value;
                }
                qmlBase.editModePending = false;
                qmlBase.plasmaEditMode = value === true;
            },
            (error) => { qmlBase.editModePending = false; qmlBase.plasmaEditMode = false; },
            );
        }
    }
    function queryShowingDesktop(callback) {
        qmlBase.dbusCall(
            {
                service: "org.kde.KWin",
                path: "/KWin",
                iface: "org.freedesktop.DBus.Properties",
                member: "Get",
                arguments: [new DBus.string("org.kde.KWin"), new DBus.string("showingDesktop")],
                signature: "(ss)",
            },
            (reply) => {
                let value = reply ? reply.value : undefined;
                while (value !== undefined && value !== null && typeof value === "object" && "value" in value) {
                    value = value.value;
                }
                qmlBase.showingDesktop = value === true;
                callback(value === true);
            },
            (error) => callback(qmlBase.showingDesktop),
        );
    }
    Timer {
        interval: 40
        repeat: true
        running: qmlBase.overviewPolling
        onTriggered: qmlBase.pollOverview()
    }

    // Scripts cannot receive calls, so while fingers are on the touchpad the script asks the effect for the
    // swipe events it has seen since the last question. Started by any 3-finger handler below.
    function startSwipePoll() {
        if (swipeEffect) {
            swipeTimer.running = true;
        }
    }
    function askNatural(callback) {
        if (!swipeEffect) {
            callback(false);
            return;
        }
        qmlBase.dbusCall(
            {
                service: "org.kde.KWin",
                path: "/KlassSwipe",
                iface: "org.kde.kwin.KWin.SwipeEffect",
                member: "natural",
                arguments: [],
                signature: "()",
            },
            (reply) => {
                const value = reply && reply.value !== undefined && reply.value !== null && typeof reply.value === "object" && "value" in reply.value ? reply.value.value : reply.value;
                callback(value === true);
            },
            (error) => { callback(false); },
        );
    }
    function pollSwipe() {
        if (swipePollPending) {
            return;
        }
        swipePollPending = true;
        qmlBase.dbusCall(
            {
                service: "org.kde.KWin",
                path: "/KlassSwipe",
                iface: "org.kde.kwin.KWin.SwipeEffect",
                member: "poll",
                arguments: [],
                signature: "()",
            },
            (reply) => {
                qmlBase.swipePollPending = false;
                const value = reply && reply.value !== undefined && reply.value !== null && typeof reply.value === "object" && "value" in reply.value ? reply.value.value : reply.value;
                if (typeof value !== "string") {
                    return;
                }
                qmlBase.karouselInstance.gestureRaw(value);
                qmlBase.swipeFast = value.indexOf("\"a\":\"w\"") !== -1;
                if (value.indexOf("\"phase\":\"i\"") !== -1) {
                    qmlBase.swipeFast = false;
                    swipeTimer.running = false;
                }
            },
            (error) => {
                qmlBase.swipePollPending = false;
                swipeTimer.running = false;
                // the effect is gone: a swipe that was running will never end
                if (qmlBase.karouselInstance) qmlBase.karouselInstance.gestureRawLost();
            },
        );
    }
    Timer {
        id: swipeTimer
        // batched to display rate: the fast path follows a window drag, the normal one a touchpad swipe
        interval: qmlBase.swipeFast ? 8 : 16
        repeat: true
        onTriggered: qmlBase.pollSwipe()
    }
    property int decorationsChecks: 0
    property bool decorationsWarned: false
    property int decorationsGeneration: -1
    property string desktopRows: ""
    // the compiled effect not being there is normal on a script-only install (the KDE Store build says nothing); a KWin update can also break it. Warned only
    // when loading it was tried and failed (healKlassEffects reloads one that went missing).
    function noteDecorationsEffect(loaded) {
        decorationsChecks++;
        if (decorationsChecks >= 3 && !loaded && !decorationsWarned && !edition.light && (effectFailed["klass_decorations"] || 0) > 0) {
            decorationsWarned = true;
            console.warn("Klass: the compiled effect klass_decorations is not loaded, drawing the rings with the script. If you installed it, a KWin update may have broken it: run install.sh again.");
        }
    }

    function checkDecorationsEffect(counted) {
        qmlBase.dbusCall(
            {
                service: "org.kde.KWin",
                path: "/Effects",
                iface: "org.kde.kwin.Effects",
                member: "isEffectLoaded",
                arguments: [new DBus.string("klass_decorations")],
                signature: "(s)",
            },
            (reply) => {
                const value = reply && reply.value !== undefined && reply.value !== null && typeof reply.value === "object" && "value" in reply.value ? reply.value.value : reply.value;
                const loaded = value === true;
                if (!loaded && qmlBase.decorationsEffect) {
                    qmlBase.resetEffectHeal();
                }
                qmlBase.decorationsEffect = loaded;
                if (counted) { qmlBase.noteDecorationsEffect(loaded); }
                if (loaded) {
                    qmlBase.sendTabGroups(); // also after the effect was reloaded
                    qmlBase.effectGeneration("/KlassDecorations", "org.kde.klass.Decorations", (generation) => {
                        if (generation >= 0 && generation !== qmlBase.decorationsGeneration) {
                            qmlBase.decorationsGeneration = generation;
                            qmlBase.sendDecorationsState(); // a new instance of the effect: it knows nothing yet
                        }
                    });
                }
            },
            (error) => { if (qmlBase.decorationsEffect) { qmlBase.resetEffectHeal(); } qmlBase.decorationsEffect = false; },
        );
    }

    function sendTabGroups() {
        qmlBase.dbusCall(
            {
                service: "org.kde.KWin",
                path: "/KlassDecorations",
                iface: "org.kde.klass.Decorations",
                member: "setTabGroups",
                arguments: [new DBus.string(qmlBase.tabGroups)],
                signature: "(s)",
            },
            () => {},
            (error) => {},
        );
    }

    // the compiled effect reads the ring, border and corner settings from kwinrc too
    function reloadDecorationsSettings() {
        qmlBase.dbusCall(
            {
                service: "org.kde.KWin",
                path: "/KlassDecorations",
                iface: "org.kde.klass.Decorations",
                member: "reloadSettings",
                arguments: [new DBus.string("")],
                signature: "(s)",
            },
            () => {},
            (error) => {},
        );
    }

    function sendToDecorations(member, json) {
        qmlBase.dbusCall(
            {
                service: "org.kde.KWin",
                path: "/KlassDecorations",
                iface: "org.kde.klass.Decorations",
                member: member,
                arguments: [new DBus.string(json)],
                signature: "(s)",
            },
            () => {},
            (error) => {},
        );
    }

    function sendInsertHint() {
        qmlBase.dbusCall(
            {
                service: "org.kde.KWin",
                path: "/KlassDecorations",
                iface: "org.kde.klass.Decorations",
                member: "setInsertHint",
                arguments: [new DBus.string(qmlBase.insertHint)],
                signature: "(s)",
            },
            () => {},
            (error) => {},
        );
    }

    // Whether a window is an X11 one, from the compiled effect (scripts cannot tell). Calls callback(false) when the
    // effect is not loaded or does not answer.
    function setDesktopRows(rows) {
        desktopRows = String(rows);
        if (!decorationsEffect) {
            return;
        }
        qmlBase.dbusCall(
            {
                service: "org.kde.KWin",
                path: "/KlassDecorations",
                iface: "org.kde.klass.Decorations",
                member: "setDesktopRows",
                arguments: [new DBus.string(String(rows))],
                signature: "(s)",
            },
            (reply) => {},
            (error) => {},
        );
    }

    function queryX11Window(id, callback) {
        if (!decorationsEffect) {
            callback(false);
            return;
        }
        qmlBase.dbusCall(
            {
                service: "org.kde.KWin",
                path: "/KlassDecorations",
                iface: "org.kde.klass.Decorations",
                member: "isX11Window",
                arguments: [new DBus.string(id)],
                signature: "(s)",
            },
            (reply) => {
                const value = reply && reply.value !== undefined && reply.value !== null && typeof reply.value === "object" && "value" in reply.value ? reply.value.value : reply.value;
                callback(value === true);
            },
            (error) => callback(false),
        );
    }

    // Qt::MouseButtons and Qt::KeyboardModifiers held right now, from the compiled effect (it sees the input; scripts
    // don't). Calls callback(buttons, modifiers); modifiers is -1 when the effect is not loaded or does not answer.
    function queryPointerButtons(callback) {
        if (!decorationsEffect) {
            callback(0, -1);
            return;
        }
        qmlBase.dbusCall(
            {
                service: "org.kde.KWin",
                path: "/KlassDecorations",
                iface: "org.kde.klass.Decorations",
                member: "pointerState",
                arguments: [],
                signature: "()",
            },
            (reply) => {
                const value = reply && reply.value !== undefined && reply.value !== null && typeof reply.value === "object" && "value" in reply.value ? reply.value.value : reply.value;
                const parts = typeof value === "string" ? value.split(" ") : [];
                if (parts.length === 2) {
                    callback(Number(parts[0]), Number(parts[1]));
                } else {
                    callback(0, -1);
                }
            },
            (error) => callback(0, -1),
        );
    }

    // Moves the pointer to (x, y) (niri's warp-mouse-to-focus puts it at an exact place), by the compiled effect: KWin's
    // script API has no way to. Without the effect, or when it does not know the call, the pointer goes to the centre
    // of the focused window (KWin's own MoveMouseToFocus shortcut).
    function warpPointer(x, y) {
        if (!decorationsEffect) {
            moveCursorToFocus.call();
            return;
        }
        qmlBase.dbusCall(
            {
                service: "org.kde.KWin",
                path: "/KlassDecorations",
                iface: "org.kde.klass.Decorations",
                member: "warpPointer",
                arguments: [new DBus.string(x + "," + y)],
                signature: "(s)",
            },
            (reply) => {},
            (error) => moveCursorToFocus.call(),
        );
    }

    // starts Klass's settings window through the compiled effect (the script cannot start programs); `action` (a
    // shortcut's name) opens the Shortcuts tab on it. A settings window that is open already is brought forward and
    // asked to show the action.
    function openSettings(action) {
        if (!decorationsEffect) {
            return;
        }
        if (action) {
            const open = Workspace.windows.filter(w => /^(org\.kde\.)?kcm_klass$/.test(w.resourceClass));
            if (open.length > 0) {
                Workspace.activeWindow = open[0];
                qmlBase.dbusCall(
                    {
                        service: "org.kde.klass.Settings",
                        path: "/Settings",
                        iface: "org.kde.klass.Settings",
                        member: "showShortcut",
                        arguments: [new DBus.string(action)],
                        signature: "(s)",
                    },
                    (reply) => {},
                    (error) => {},
                );
                return;
            }
        }
        qmlBase.dbusCall(
            {
                service: "org.kde.KWin",
                path: "/KlassDecorations",
                iface: "org.kde.klass.Decorations",
                member: "openSettings",
                arguments: [new DBus.string(action || "")],
                signature: "(s)",
            },
            (reply) => {},
            (error) => {},
        );
    }

    // System Settings' Shortcuts page on a kglobalaccel component, through the compiled effect like Klass's settings
    function openShortcutSettings(component) {
        if (!decorationsEffect) {
            return;
        }
        qmlBase.dbusCall(
            {
                service: "org.kde.KWin",
                path: "/KlassDecorations",
                iface: "org.kde.klass.Decorations",
                member: "openShortcutSettings",
                arguments: [new DBus.string(component)],
                signature: "(s)",
            },
            (reply) => {},
            (error) => {},
        );
    }

    function sendVisualPositions() {
        qmlBase.dbusCall(
            {
                service: "org.kde.KWin",
                path: "/KlassDecorations",
                iface: "org.kde.klass.Decorations",
                member: "setVisualPositions",
                arguments: [new DBus.string(qmlBase.visualPositions)],
                signature: "(s)",
            },
            () => {},
            (error) => {},
        );
    }

    function sendParkedPositions() {
        qmlBase.dbusCall(
            {
                service: "org.kde.KWin",
                path: "/KlassDecorations",
                iface: "org.kde.klass.Decorations",
                member: "setParkedPositions",
                arguments: [new DBus.string(qmlBase.parkedPositions)],
                signature: "(s)",
            },
            () => {},
            (error) => {},
        );
    }

    function sendWindowOutputs() {
        qmlBase.dbusCall(
            {
                service: "org.kde.KWin",
                path: "/KlassDecorations",
                iface: "org.kde.klass.Decorations",
                member: "setWindowOutputs",
                arguments: [new DBus.string(qmlBase.windowOutputs)],
                signature: "(s)",
            },
            () => {},
            (error) => {},
        );
    }

    function sendWindowOpacities() {
        qmlBase.dbusCall(
            {
                service: "org.kde.KWin",
                path: "/KlassDecorations",
                iface: "org.kde.klass.Decorations",
                member: "setWindowOpacities",
                arguments: [new DBus.string(qmlBase.windowOpacities)],
                signature: "(s)",
            },
            () => {},
            (error) => {},
        );
    }

    onParkedPositionsChanged: if (decorationsEffect) sendParkedPositions()
    onWindowOutputsChanged: if (decorationsEffect) sendWindowOutputs()
    onWindowOpacitiesChanged: if (decorationsEffect) sendWindowOpacities()
    onTabGroupsChanged: if (decorationsEffect) sendTabGroups()
    onVisualPositionsChanged: if (decorationsEffect) sendVisualPositions()
    onInsertHintChanged: if (decorationsEffect) sendInsertHint()
    onDecorationsConfigChanged: {
        if (decorationsEffect && decorationsConfig !== "") sendToDecorations("setConfig", decorationsConfig);
        sendOverviewStyle();
    }
    onOverviewEffectChanged: sendOverviewStyle()
    function sendOverviewStyle() {
        if (overviewEffect && decorationsConfig !== "") {
            qmlBase.overviewCall = JSON.stringify({ m: "setStyle", a: decorationsConfig, n: -(++qmlBase.overviewStyleSeq) });
        }
    }
    onWindowDecorationsChanged: if (decorationsEffect) sendToDecorations("setWindowDecorations", windowDecorations)
    onUrgentWindowsChanged: if (decorationsEffect) sendToDecorations("setUrgentWindows", urgentWindows)
    // everything the effect is told, for an effect that has just loaded (also a second instance between two checks)
    function sendDecorationsState() {
        sendTabGroups(); sendVisualPositions(); sendParkedPositions(); sendWindowOutputs(); sendWindowOpacities();
        if (decorationsConfig !== "") sendToDecorations("setConfig", decorationsConfig);
        sendToDecorations("setWindowDecorations", windowDecorations);
        sendToDecorations("setUrgentWindows", urgentWindows);
        sendInsertHint();
        if (desktopRows !== "") setDesktopRows(desktopRows);
    }
    onDecorationsEffectChanged: {
        if (decorationsEffect) sendDecorationsState();
        qmlBase.refreshStacking();
        // the window opacities move between the effect and KWin
        if (qmlBase.karouselInstance) qmlBase.karouselInstance.decorationsEffectChanged();
    }

    // Effects that are healthy are checked less and less often after startup: still catches an unload/reload and heals it,
    // without a D-Bus round trip (and generation checks) every 3 s for the whole session.
    property int effectHealCount: 0
    function resetEffectHeal() {
        qmlBase.effectHealCount = 0;
        if (effectHealTimer.interval !== 3000) {
            effectHealTimer.interval = 3000;
        }
    }
    Timer {
        id: effectHealTimer
        interval: 3000
        running: true
        repeat: true
        triggeredOnStart: true
        onTriggered: {
            qmlBase.effectHealCount++;
            const next = qmlBase.effectHealCount < 10 ? 3000 : qmlBase.effectHealCount < 20 ? 15000 : 30000;
            if (interval !== next) {
                interval = next;
            }
            qmlBase.healKlassEffects();
            qmlBase.checkDecorationsEffect(true);
            qmlBase.checkSwipeEffect();
            qmlBase.checkOverviewEffect();
        }
    }

    // borders switched on or off in the settings
    onRingConfigChanged: {
        if (ringConfig.borderEnabled === true) {
            for (const w of Workspace.windows) {
                addBorderRing(w);
            }
        } else {
            for (const id in borderRings) {
                borderRings[id].destroy();
            }
            borderRings = {};
        }
        qmlBase.refreshStacking();
    }

    function addBorderRing(w) {
        if (qmlBase.borderRings[w.internalId] !== undefined || w.caption.indexOf("klass-ring-") === 0 || !(w.normalWindow || w.dialog)) {
            return;
        }
        qmlBase.ringCounter++;
        qmlBase.borderRings[w.internalId] = borderRingComponent.createObject(qmlBase, {target: w, tag: "b" + qmlBase.ringCounter});
    }

    function removeBorderRing(w) {
        const r = qmlBase.borderRings[w.internalId];
        if (r !== undefined) {
            delete qmlBase.borderRings[w.internalId];
            r.destroy();
        }
    }

    function fallbackOverlaysActive() {
        const c = qmlBase.ringConfig;
        return !qmlBase.decorationsEffect &&
            (c.focusRingEnabled === true || c.borderEnabled === true || c.tabIndicatorEnabled === true);
    }

    // shared by Ring.qml and TabIndicator.qml: the stacking order is read and indexed once for all overlays, and they
    // only recompute when the relevant order actually changed (activation that does not restack is ignored)
    function refreshStacking() {
        if (!qmlBase.fallbackOverlaysActive()) {
            return;
        }
        if (Panels.updateStacking(Workspace.stackingOrder)) {
            qmlBase.windowsTick++;
        }
    }

    Connections {
        target: Workspace
        function onWindowAdded(w) {
            if (qmlBase.ringConfig.borderEnabled === true) {
                qmlBase.addBorderRing(w);
            }
            if (!w.caption.startsWith("klass-ring-")) {
                qmlBase.refreshStacking();
            }
        }
        function onWindowRemoved(w) {
            qmlBase.removeBorderRing(w);
            if (!w.caption.startsWith("klass-ring-")) {
                qmlBase.refreshStacking();
            }
        }
        function onWindowActivated(w) {
            if (w === null || !w.caption.startsWith("klass-ring-")) {
                qmlBase.refreshStacking();
            }
        }
    }

    // Klass mode: while the script runs, Plasma's own animation effects are unloaded and the klass_* effects are loaded
    // (at runtime only; kwinrc keeps the user's Plasma settings). Stopping the script reverses it. `klass-mode`
    // (tools/klass-mode) does the same from outside and covers a script that was stopped without getting to do it.
    property var unloadedPlasmaEffects: []
    readonly property var plasmaEffects: ["slide", "overview", "kwin4_effect_geometry_change", "fade", "scale", "glide", "maximize", "fullscreen"]
    readonly property var klassEffects: ["klass_decorations", "klass_desktop_switch", "klass_motion", "klass_swipe", "klass_mirror", "klass_overview"]

    function effectCall(member, name, callback) {
        qmlBase.dbusCall(
            {
                service: "org.kde.KWin",
                path: "/Effects",
                iface: "org.kde.kwin.Effects",
                member: member,
                arguments: [new DBus.string(name)],
                signature: "(s)",
            },
            (reply) => {
                const value = reply && reply.value !== undefined && reply.value !== null && typeof reply.value === "object" && "value" in reply.value ? reply.value.value : reply.value;
                if (callback) { callback(value === true); }
            },
            (error) => { if (callback) { callback(false); } },
        );
    }

    // Plasma's Overview is only given up once klass_overview is loaded to replace it: the light (KDE Store) version has no
    // compiled effects, and unloading Overview there left Meta+W / Plasma's own shortcut dead until it was toggled again
    function unloadPlasmaEffect(name) {
        effectCall("isEffectLoaded", name, (loaded) => {
            if (loaded) {
                if (!qmlBase.unloadedPlasmaEffects.includes(name)) {
                    qmlBase.unloadedPlasmaEffects.push(name);
                }
                qmlBase.effectCall("unloadEffect", name, null);
            }
        });
    }

    function unloadPlasmaEffects() {
        for (const name of plasmaEffects) {
            if (name === "overview" && !effectEverLoaded["klass_overview"]) {
                continue;
            }
            effectCall("isEffectLoaded", name, (loaded) => {
                if (loaded) {
                    if (!qmlBase.unloadedPlasmaEffects.includes(name)) {
                        qmlBase.unloadedPlasmaEffects.push(name);
                    }
                    qmlBase.effectCall("unloadEffect", name, null);
                }
            });
        }
    }

    // KWin loads some of its effects after the scripts when a session starts (the full-screen effect scales a window from its
    // old to its new size on top of klass_motion's animation and left black frames), so the unloading is repeated for a while
    Timer {
        interval: 2000
        repeat: true
        property int runs: 0
        running: true
        onTriggered: {
            qmlBase.unloadPlasmaEffects();
            if (++runs >= 5) {
                running = false;
            }
        }
    }

    // Which klass_* effects loaded at least once in this run (so they are installed) and how often loading one failed
    property var effectEverLoaded: ({})
    property var effectFailed: ({})
    property int healTicks: 0

    function loadKlassEffect(name) {
        effectCall("loadEffect", name, (ok) => {
            if (ok) {
                qmlBase.effectEverLoaded[name] = true;
                qmlBase.effectFailed[name] = 0;
                if (name === "klass_motion" && qmlBase.effectEverLoaded["klass_animations"]) {
                    qmlBase.effectCall("unloadEffect", "klass_animations", null); // the script effect was only the stand-in
                }
                if (name === "klass_decorations") {
                    qmlBase.checkDecorationsEffect(false);
                }
                if (name === "klass_overview") {
                    qmlBase.unloadPlasmaEffect("overview");
                }
            } else {
                const attempts = (qmlBase.effectFailed[name] || 0) + 1;
                qmlBase.effectFailed[name] = attempts;
                // still retrying: keep the healing interval fast; once KWin keeps refusing, let it back off
                if (attempts < (qmlBase.effectEverLoaded[name] ? 5 : 3)) {
                    qmlBase.resetEffectHeal();
                }
                // the script effect is only the fallback where the compiled one is not installed
                if (name === "klass_motion" && !qmlBase.effectEverLoaded["klass_motion"]) {
                    qmlBase.effectCall("loadEffect", "klass_animations", (ok2) => {
                        if (ok2) { qmlBase.effectEverLoaded["klass_animations"] = true; }
                    });
                }
            }
        });
    }

    // While Klass mode is on a klass_* effect that is installed has to be loaded: one that went missing (a script of the mode
    // just left that unloads late, a KWin reload, a failed first load) is loaded again. An effect that never loaded is tried
    // a few times only, so a script-only install does not retry for ever; so is one that loaded before but KWin now refuses.
    function healKlassEffects() {
        if (healTicks++ < 1) {
            return; // the loads of enterKlassMode are still on their way
        }
        for (const name of klassEffects.concat(["klass_animations"])) {
            if (name === "klass_animations" && !effectEverLoaded[name]) {
                continue;
            }
            // an effect KWin refuses (built for another KWin than the running one, issue 153) is not tried for ever either
            if ((effectFailed[name] || 0) >= (effectEverLoaded[name] ? 5 : 3)) {
                continue;
            }
            effectCall("isEffectLoaded", name, (loaded) => {
                if (!loaded) {
                    qmlBase.loadKlassEffect(name);
                }
            });
        }
    }

    function enterKlassMode() {
        unloadPlasmaEffects();
        for (const name of klassEffects) {
            loadKlassEffect(name);
        }
    }

    // Plasma's kwinrc setting of Klass mode, read now: false once `klass-mode plasma` or the KWin Scripts page switched it off
    QC.Settings {
        id: kwinrcPlugins
        category: "Plugins"
        location: QC.StandardPaths.writableLocation(QC.StandardPaths.GenericConfigLocation) + "/kwinrc"
    }
    function klassModeWanted() {
        try {
            kwinrcPlugins.sync();
            return String(kwinrcPlugins.value("klassEnabled", "false")) === "true";
        } catch (error) {
            return false;
        }
    }

    // The settings klass-mode switches in kwinrc (focus policy, wrap-around, snapping, edge tiling) are set in KWin here:
    // Klass's values when the script starts, the user's when it stops in Plasma mode. KWin's full reconfigure would do it
    // too, but it holds the compositor for a second and loads every effect of kwinrc again. Starting, only keys that are
    // there and differ from KWin's value are set (a start at login changes nothing); stopping, a key that is not there
    // is KWin's default (kwin.kcfg).
    QC.Settings {
        id: kwinrcWindows
        category: "Windows"
        location: QC.StandardPaths.writableLocation(QC.StandardPaths.GenericConfigLocation) + "/kwinrc"
    }
    function applyWindowSettings(stopping) {
        if (typeof Options === "undefined" || Options === null) {
            return;
        }
        const asBool = (v) => v === "true" ? true : v === "false" ? false : undefined;
        const asInt = (v) => /^[0-9]+$/.test(v) ? Number(v) : undefined;
        const focusPolicies = { ClickToFocus: 0, FocusFollowsMouse: 1, FocusUnderMouse: 2, FocusStrictlyUnderMouse: 3 };
        // [key, property, parse, KWin's default]; the focus policy first: click to focus switches auto raise and the focus delay off
        const keys = [
            ["FocusPolicy", "focusPolicy", (v) => focusPolicies[v], 0],
            ["NextFocusPrefersMouse", "nextFocusPrefersMouse", asBool, false],
            ["RollOverDesktops", "rollOverDesktops", asBool, false],
            ["BorderSnapZone", "borderSnapZone", asInt, 10],
            ["WindowSnapZone", "windowSnapZone", asInt, 10],
            ["CenterSnapZone", "centerSnapZone", asInt, 0],
            ["ElectricBorderMaximize", "electricBorderMaximize", asBool, true],
            ["ElectricBorderTiling", "electricBorderTiling", asBool, true],
        ];
        if (stopping) {
            keys.push(["AutoRaise", "autoRaise", asBool, false], ["AutoRaiseInterval", "autoRaiseInterval", asInt, 750],
                ["DelayFocusInterval", "delayFocusInterval", asInt, 300], ["ClickRaise", "clickRaise", asBool, true]);
        }
        try {
            kwinrcWindows.sync();
            for (const [key, property, parse, fallback] of keys) {
                const raw = kwinrcWindows.value(key);
                let value = raw === undefined || raw === null ? undefined : parse(String(raw));
                if (value === undefined && stopping) {
                    value = fallback;
                }
                if (value !== undefined && Options[property] !== undefined && Options[property] !== value) {
                    Options[property] = value;
                }
            }
        } catch (error) {
            console.log("Klass: could not apply the window settings:", error);
        }
    }

    function leaveKlassMode() {
        // A script that is stopped while Klass mode is still on (a reload, a stop that came late after a switch to Plasma
        // mode and back) must not unload the effects of the script that is running or about to: they would stay off.
        if (klassModeWanted()) {
            return;
        }
        for (const name of klassEffects.concat(["klass_animations"])) {
            effectCall("unloadEffect", name, null);
        }
        for (const name of unloadedPlasmaEffects) {
            effectCall("loadEffect", name, null);
        }
        unloadedPlasmaEffects = [];
        applyWindowSettings(true);
    }

    // What Klass keeps of its layout between two runs of the script (Klass mode off and on again): floating
    // windows, column heights, the focus and the scroll of every desktop. Windows are named by internal id.
    QC.Settings {
        id: stateStore
        category: "KlassState"
        location: QC.StandardPaths.writableLocation(QC.StandardPaths.GenericCacheLocation) + "/klass-state.conf"
        property string state: ""
    }

    // The keys Klass gave to KWin's own actions (see syncTwins), so they can be told from the user's and taken back
    QC.Settings {
        id: twinStore
        category: "Twins"
        location: QC.StandardPaths.writableLocation(QC.StandardPaths.GenericConfigLocation) + "/klass-twins.conf"
        property string given: ""
    }

    // Read only: KWin's own default keys (see kwinDefaultKeys), so Klass can tell them from keys the user set
    QC.Settings {
        id: kglobalshortcutsrc
        category: "kwin"
        location: QC.StandardPaths.writableLocation(QC.StandardPaths.GenericConfigLocation) + "/kglobalshortcutsrc"
    }

    // what was last handed to the store (QC.Settings' own value is not touched while running: setting it makes Qt write the
    // file, with an fsync, on this thread, which is KWin's compositor thread)
    property string stateSaved: ""
    function saveState(atExit) {
        try {
            const json = qmlBase.karouselInstance.saveState(atExit === true);
            // the last write, at the end of the script, is made here and now; the file may have an older state by then
            if (atExit === true ? json === stateStore.state : json === qmlBase.stateSaved) {
                return;
            }
            qmlBase.stateSaved = json;
            if (atExit !== true && qmlBase.overviewEffect) {
                // the overview effect writes the file on a thread of its own: an fsync on a busy disk (a compile) held the
                // compositor, and every frame with it, for up to a second or two
                qmlBase.dbusCall(
                    {
                        service: "org.kde.KWin",
                        path: "/KlassOverview",
                        iface: "org.kde.klass.Overview",
                        member: "storeState",
                        arguments: [new DBus.string(JSON.stringify({ path: String(stateStore.location), state: json }))],
                        signature: "(s)",
                    },
                    () => {},
                    (error) => { stateStore.state = json; stateStore.sync(); },
                );
                return;
            }
            stateStore.state = json;
            stateStore.sync();
        } catch (error) {
            console.log("Klass: could not save the state:", error);
        }
    }

    // in case the script is stopped without a chance to save
    Timer {
        interval: 20000
        repeat: true
        running: true
        onTriggered: qmlBase.saveState()
    }

    // the texts of the script (src/lib/utils/i18n.ts) are looked up here: i18nd is KWin's ki18n, "klass" the domain of Klass's
    // own messages (klass.mo, installed by install.sh under the user's or the system's locale folder)
    function translate(context, text, plural, count) {
        if (plural !== "") {
            return context !== "" ? i18ndcp("klass", context, text, plural, count) : i18ndp("klass", text, plural, count);
        }
        return context !== "" ? i18ndc("klass", context, text) : i18nd("klass", text);
    }

    Component.onCompleted: {
        qmlBase.refreshStacking();
        Karousel.setTranslator(qmlBase.translate);
        if (qmlBase.klassModeWanted()) {
            qmlBase.applyWindowSettings(false);
        }
        qmlBase.stateSaved = stateStore.state;
        qmlBase.karouselInstance = Karousel.init(stateStore.state);
        qmlBase.enterKlassMode();
    }

    Component.onDestruction: {
        qmlBase.saveState(true);
        qmlBase.karouselInstance.destroy();
        qmlBase.leaveKlassMode();
    }

    // Applying settings without restarting: when kwinrc changes, KWin is asked to re-read it
    // (the same call the KWin Scripts settings page makes), then Klass compares its settings and
    // rebuilds its layout if they differ. If the file watcher can't be loaded, settings apply on restart only.
    Timer {
        id: reloadTimer
        interval: 700
        onTriggered: {
            qmlBase.karouselInstance.reloadConfig();
            qmlBase.reloadDecorationsSettings();
        }
    }

    Loader {
        source: "ConfigWatcher.qml"
        onLoaded: item.changed.connect(qmlBase.onConfigFileChanged)
        onStatusChanged: {
            if (status === Loader.Error) {
                console.log("Klass: can't watch kwinrc, settings apply after a restart");
            }
        }
    }

    function onConfigFileChanged() {
        qmlBase.dbusCall(
            {
                service: "org.kde.KWin",
                path: "/Scripting",
                iface: "org.kde.kwin.Scripting",
                member: "start",
                arguments: [],
                signature: "()",
            },
            () => {},
            (error) => console.log("Klass: asking KWin to re-read its settings failed"),
        );
        reloadTimer.restart();
        if (lightInstall.item !== null) {
            lightInstall.item.checkRequest();
        }
    }

    Notification {
        id: notificationInvalidTiledDesktops
        componentName: "plasma_workspace"
        eventId: "notification"
        title: "Klass"
        // i18n: a notification; the name in the text is the setting of the same name in Klass's settings, translate it the same way
        text: i18nd("klass", "Your Tiled Desktops regex is malformed, please review your Klass configuration")
        flags: Notification.Persistent
        urgency: Notification.HighUrgency
    }

    Notification {
        id: notificationInvalidWindowRules
        componentName: "plasma_workspace"
        eventId: "notification"
        title: "Klass"
        // i18n: a notification; the name in the text is the setting of the same name in Klass's settings, translate it the same way
        text: i18nd("klass", "Your Window Rules JSON is malformed, please review your Klass configuration")
        flags: Notification.Persistent
        urgency: Notification.HighUrgency
    }

    Notification {
        id: notificationInvalidPresetWidths
        componentName: "plasma_workspace"
        eventId: "notification"
        title: "Klass"
        // i18n: a notification; the name in the text is the setting of the same name in Klass's settings, translate it the same way
        text: i18nd("klass", "Your preset widths are malformed, please review your Klass configuration")
        flags: Notification.Persistent
        urgency: Notification.HighUrgency
    }


    // The continuous gestures of the gestureBinds setting (the default is niri's: 3 fingers horizontal scrolls the view,
    // 3 vertical switches desktops, 4 vertical opens the overview). Each one gets handlers: a registered handler takes
    // the swipe away from KWin's own gestures and from other tools such as InputActions, and a gesture without a bind
    // gets none. Discrete binds are the compiled klass_swipe effect's own, it consumes those swipes.
    //
    // KWin reports each handler's progress as 0..1 over the first 200 units of finger travel, per direction
    // (no raw deltas, no progress past 1). Both horizontal handlers share one gesture; a change of direction
    // cancels one and starts the other, so `cancelled` ends the gesture only after a short delay. The handlers
    // of the vertical gestures only start the polling of klass_swipe, which sees the raw swipe (the script then drives
    // klass_overview; klass_desktop_switch animates the desktops). With desktops in rows, KWin's own vertical swipe already
    // switches desktops, so the desktop handlers only act when there is a single row and KWin's swipe does nothing.
    // KWin's own Overview must be off (install.sh does that), it has the same 4-finger binding.
    Instantiator {
        model: qmlBase.gestureConfig.handlers !== undefined ? qmlBase.gestureConfig.handlers : []
        delegate: SwipeGestureHandler {
            direction: modelData.d === "l" ? SwipeGestureHandler.Direction.Left
                : modelData.d === "r" ? SwipeGestureHandler.Direction.Right
                : modelData.d === "u" ? SwipeGestureHandler.Direction.Up : SwipeGestureHandler.Direction.Down
            fingerCount: modelData.f
            onActivated: {
                if (modelData.k === "s" && !qmlBase.swipeEffect) {
                    qmlBase.karouselInstance.gestureScrollFinish(false);
                } else if (modelData.k === "d" && Workspace.desktopGridHeight <= 1) {
                    // same direction as the effect's own swipe (a single column): fingers down go below, natural scrolling flips it
                    qmlBase.askNatural((natural) => qmlBase.karouselInstance.gestureSwipeDesktop(modelData.d === "d", natural));
                }
            }
            onCancelled: if (modelData.k === "s" && !qmlBase.swipeEffect) qmlBase.karouselInstance.gestureScrollFinish(true)
            onProgressChanged: {
                if (modelData.k === "s") {
                    if (qmlBase.swipeEffect) qmlBase.startSwipePoll(); else qmlBase.karouselInstance.gestureScroll(modelData.d === "l" ? -progress : progress);
                } else {
                    qmlBase.startSwipePoll();
                }
            }
        }
    }

    KGlobalAccelBridge {
        id: kglobalaccel
    }

    // The hotkey overlay is a Plasma popup and pulling in Plasma/Kirigami costs tens
    // of MB, so it is loaded only when it is actually shown (at the first start or
    // by its shortcut) and unloaded again a little after it closes. A Plasma without
    // the Plasma QML modules still runs Klass, only without the overlay.
    QC.Settings {
        id: hotkeyOverlayStore
        category: "HotkeyOverlay"
        location: QC.StandardPaths.writableLocation(QC.StandardPaths.GenericConfigLocation) + "/klassrc"
        property bool shown: false
    }
    Loader {
        id: hotkeyOverlay
        source: ""
        property bool toggleAfterLoad: false
        property bool startupAfterLoad: false
        property bool startupSkip: true
        onLoaded: {
            item.hotkeys = Karousel.HotkeyOverlay;
            item.loadModel = (done) => qmlBase.karouselInstance.hotkeyOverlayModel(done);
            item.openAction.connect((name) => qmlBase.openSettings(name));
            item.openShortcuts.connect((component) => qmlBase.openShortcutSettings(component));
            item.openedChanged.connect(() => {
                if (item.opened) {
                    hotkeyOverlayUnloadTimer.stop();
                } else {
                    hotkeyOverlayUnloadTimer.restart();
                }
            });
            if (startupAfterLoad) {
                startupAfterLoad = false;
                item.showAtStartupIfWanted(startupSkip);
            }
            if (toggleAfterLoad) {
                toggleAfterLoad = false;
                item.toggle();
            }
        }
        onStatusChanged: {
            if (status === Loader.Error) {
                console.log("Klass: the hotkey overlay could not be loaded");
                toggleAfterLoad = false;
                startupAfterLoad = false;
            }
        }
    }
    Timer {
        id: hotkeyOverlayUnloadTimer
        interval: 2500
        onTriggered: {
            if (hotkeyOverlay.item !== null && !hotkeyOverlay.item.opened) {
                hotkeyOverlay.startupAfterLoad = false;
                hotkeyOverlay.toggleAfterLoad = false;
                hotkeyOverlay.source = "";
            }
        }
    }

    function toggleHotkeyOverlay() {
        hotkeyOverlayUnloadTimer.stop();
        if (hotkeyOverlay.item !== null) {
            hotkeyOverlay.item.toggle();
        } else {
            hotkeyOverlay.toggleAfterLoad = true;
            hotkeyOverlay.source = "HotkeyOverlay.qml";
        }
    }

    // after the windows are laid out, so the overlay is not the first thing KWin draws
    Timer {
        interval: 1500
        running: true
        onTriggered: {
            const skip = qmlBase.karouselInstance.hotkeyOverlaySkipAtStartup();
            if (hotkeyOverlay.item !== null) {
                hotkeyOverlay.item.showAtStartupIfWanted(skip);
                return;
            }
            hotkeyOverlayStore.sync();
            if (!Karousel.HotkeyOverlay.showNow(skip, hotkeyOverlayStore.shown)) {
                return;
            }
            hotkeyOverlay.startupSkip = skip;
            hotkeyOverlay.startupAfterLoad = true;
            hotkeyOverlay.source = "HotkeyOverlay.qml";
        }
    }

    // The KDE Store build (Edition.qml says light) has no compiled effects: once, a popup offers the full install
    Edition {
        id: edition
    }
    Loader {
        id: lightInstall
        source: edition.light ? "LightInstall.qml" : ""
        onLoaded: {
            item.launcher = decodeURIComponent(Qt.resolvedUrl("../tools/install-full.sh").toString().replace(/^file:\/\//, ""));
            item.checkRequest();
        }
        onStatusChanged: {
            if (status === Loader.Error) {
                console.log("Klass: the install offer could not be loaded");
            }
        }
    }
    // right after the start: install-full.sh status looks at the disk for the effects, there is no need to wait for them to load
    // (and not on top of the hotkey overlay, which opens by itself on a first start: it asks again once that is closed)
    Timer {
        interval: 1500
        repeat: true
        running: edition.light
        onTriggered: {
            if (hotkeyOverlay.item !== null && hotkeyOverlay.item.opened) {
                interval = 500;
                return;
            }
            running = false;
            if (lightInstall.item !== null) {
                lightInstall.item.offerIfWanted();
            }
        }
    }

    DBusCall {
        id: moveCursorToFocus

        service: "org.kde.kglobalaccel"
        path: "/component/kwin"
        method: "invokeShortcut"
        arguments: ["MoveMouseToFocus"]
    }
}
