const tabIndicatorsByDesktop = new Map<Desktop, TabIndicator[]>();
let lastWarpTime = 0;
let lastWarpTarget: { x: number, y: number } | null = null;

function loadConfig(): Config {
    const config: any = {};
    for (const entry of getConfigDef()) {
        config[entry.name] = sanitizeConfigNumber(entry.type, KWin.readConfig(entry.name, entry.default), entry.default);
    }
    config.shortcutKeys = readShortcutKeys(name => KWin.readConfig(name, ""));
    NiriImport.apply(config);
    return config;
}

// the appearance settings, the overview's look and the wheel and mouse button binds as JSON for the compiled effects
function decorationsConfig(config: Config) {
    const out: Record<string, any> = {};
    for (const [name, value] of Object.entries(resolveTabIndicator(config))) {
        if (/^(cornerRadius|tiledState|focusRing|focusFollowsMouse|border|shadow|insertHint|tabIndicator|fullscreenBackdropColor|backgroundColor|pointerBinds|overview(Zoom|Backdrop|Shadow|Desktop|Window|Minimap))/.test(name)) {
            out[name] = value;
        }
    }
    return out;
}

// What the compiled effects are told goes in one message per channel and event loop turn: the setters below only note
// that a channel changed, World.update() sends every changed channel once when it is done (and a timer does it for a
// setter that no update follows). A channel whose content is the same as the last send is not sent at all.
const dirtyChannels = new Set<() => void>();
let channelFlushTimer: Delayer | null | undefined;

function markChannelDirty(send: () => void) {
    const wasClean = dirtyChannels.size === 0;
    dirtyChannels.add(send);
    if (typeof qmlBase === "undefined") {
        flushEffectChannels(); // no effects to batch for (the tests look at what would have been sent)
        return;
    }
    if (!wasClean) {
        return;
    }
    if (channelFlushTimer === undefined) {
        channelFlushTimer = new Delayer(0, () => flushEffectChannels());
    }
    channelFlushTimer?.run();
}

function flushEffectChannels() {
    if (dirtyChannels.size === 0) {
        return;
    }
    channelFlushTimer?.stop();
    const sends = Array.from(dirtyChannels);
    dirtyChannels.clear();
    for (const send of sends) {
        try {
            send();
        } catch (error: any) {
            log("failed to send an effect channel:", error, error?.stack);
        }
    }
}

let lastDecorationsConfigJson = "";

// niri's layout.background-color per output: output name -> colour
let outputBackgrounds: Record<string, string> = {};
let baseDecorations: Record<string, any> = {};

function setOutputBackgrounds(colors: Record<string, string>) {
    if (JSON.stringify(colors) === JSON.stringify(outputBackgrounds)) {
        return;
    }
    outputBackgrounds = colors;
    sendDecorationsConfig();
}

function sendDecorationsConfig() {
    const out = Object.assign({}, baseDecorations);
    if (Object.keys(outputBackgrounds).length > 0) {
        out["outputBackgrounds"] = outputBackgrounds;
    }
    lastDecorationsConfigJson = JSON.stringify(out);
    if (typeof qmlBase !== "undefined") {
        (qmlBase as any).decorationsConfig = lastDecorationsConfigJson;
    }
}

function setRingConfig(config: Config) {
    baseDecorations = decorationsConfig(config);
    sendDecorationsConfig();
    if (typeof qmlBase === "undefined") {
        return;
    }
    // the continuous gestures need a handler each so that KWin hands the swipe to the script; bad lines go to the log
    const gestures = GestureBinds.effective(config);
    for (const error of gestures.errors) {
        log("gestureBinds, skipped:", error);
    }
    (qmlBase as any).gestureConfig = {
        handlers: GestureBinds.handlers(gestures.binds),
    };
    (qmlBase as any).ringConfig = {
        cornerRadius: config.cornerRadius,
        focusRingEnabled: config.focusRingEnabled,
        focusRingWidth: config.focusRingWidth,
        focusRingUseAccent: config.focusRingUseAccent,
        focusRingActiveColor: config.focusRingActiveColor,
        focusRingInactiveColor: config.focusRingInactiveColor,
        borderEnabled: config.borderEnabled,
        borderWidth: config.borderWidth,
        borderUseAccent: config.borderUseAccent,
        borderActiveColor: config.borderActiveColor,
        borderInactiveColor: config.borderInactiveColor,
        tabIndicatorEnabled: config.tabIndicatorEnabled,
        tabIndicatorHideWhenSingleTab: config.tabIndicatorHideWhenSingleTab,
        tabIndicatorCornerRadius: resolveTabIndicator(config).tabIndicatorCornerRadius,
        tabIndicatorActiveColor: config.tabIndicatorActiveColor !== "" ? config.tabIndicatorActiveColor : config.focusRingActiveColor,
        tabIndicatorInactiveColor: config.tabIndicatorInactiveColor !== "" ? config.tabIndicatorInactiveColor : config.focusRingInactiveColor,
    };
}

// per-window overrides of the appearance settings, for niri's window rules; a missing field keeps the global setting
interface WindowDecorationRule {
    cornerRadius?: number;
    fullscreenBackdropColor?: string;
    drawBorderWithBackground?: boolean;
    babaIsFloat?: boolean;
    tiledState?: boolean; // niri's tiled-state: tell the window it is tiled, so it draws square corners and no shadow
    floating?: boolean; // set by Klass for a window that is not tiled
    focusRing?: { enabled?: boolean, width?: number, useAccent?: boolean, activeColor?: string, inactiveColor?: string, urgentColor?: string, activeGradient?: string, inactiveGradient?: string, urgentGradient?: string };
    border?: { enabled?: boolean, width?: number, useAccent?: boolean, activeColor?: string, inactiveColor?: string, urgentColor?: string, activeGradient?: string, inactiveGradient?: string, urgentGradient?: string };
    shadow?: { enabled?: boolean, offsetX?: number, offsetY?: number, softness?: number, spread?: number, drawBehindWindow?: boolean, color?: string, inactiveColor?: string };
    tabIndicator?: { activeColor?: string, inactiveColor?: string, urgentColor?: string, activeGradient?: string, inactiveGradient?: string, urgentGradient?: string };
}

const windowDecorations = new Map<string, WindowDecorationRule>();
const urgentWindows = new Set<string>();
let lastWindowDecorationsJson = "{}";
let lastUrgentWindowsJson = "[]";

// windows that are not tiled (floating, pinned): the effect keeps their shadows above the tiled windows
const floatingWindows = new Set<string>();

function setWindowFloating(id: string, floating: boolean) {
    if (floating === floatingWindows.has(id)) {
        return;
    }
    if (floating) {
        floatingWindows.add(id);
    } else {
        floatingWindows.delete(id);
    }
    publishWindowDecorations();
}

function publishWindowDecorations() {
    markChannelDirty(sendWindowDecorations);
}

function sendWindowDecorations() {
    const obj: Record<string, WindowDecorationRule> = {};
    windowDecorations.forEach((v, k) => { obj[k] = v; });
    floatingWindows.forEach(id => { obj[id] = Object.assign({}, obj[id], { floating: true }); });
    const json = JSON.stringify(obj);
    if (json !== lastWindowDecorationsJson) {
        lastWindowDecorationsJson = json;
        if (typeof qmlBase !== "undefined") {
            (qmlBase as any).windowDecorations = json;
        }
    }
}

function setWindowDecorations(id: string, rule: WindowDecorationRule | null) {
    if (rule === null || Object.keys(rule).length === 0) {
        windowDecorations.delete(id);
    } else {
        windowDecorations.set(id, rule);
    }
    publishWindowDecorations();
}

function setWindowUrgent(id: string, urgent: boolean) {
    if (urgent === urgentWindows.has(id)) {
        return;
    }
    if (urgent) {
        urgentWindows.add(id);
    } else {
        urgentWindows.delete(id);
    }
    markChannelDirty(sendUrgentWindows);
}

function sendUrgentWindows() {
    const json = JSON.stringify(Array.from(urgentWindows));
    if (json !== lastUrgentWindowsJson) {
        lastUrgentWindowsJson = json;
        if (typeof qmlBase !== "undefined") {
            (qmlBase as any).urgentWindows = json;
        }
    }
}

interface TabIndicator {
    x: number;
    y: number;
    width: number;
    height: number;
    vertical: boolean;
    count: number;
    active: number;
    windows: string[];
    tabs: { x: number, y: number, width: number, height: number }[];
}

let lastTabIndicatorsJson = "[]";
// the indicators of the desktops that are shown now (one per output), not of the ones hidden behind them
function shownTabIndicators() {
    const shown: TabIndicator[] = [];
    tabIndicatorsByDesktop.forEach((list, owner) => {
        if (owner.isShown()) {
            shown.push(...list);
        }
    });
    return shown;
}

function isOverTabIndicator(x: number, y: number) {
    for (const indicator of shownTabIndicators()) {
        if (x >= indicator.x && x < indicator.x + indicator.width && y >= indicator.y && y < indicator.y + indicator.height) {
            return true;
        }
    }
    return false;
}

let lastTabGroupsJson = "[]";

// `tabIndicators` for the script's fallback windows, `tabGroups` as JSON for the compiled effect
function publishTabIndicators(owner: Desktop, indicators: TabIndicator[]) {
    if (typeof qmlBase === "undefined") {
        return;
    }
    if (indicators.length > 0) {
        tabIndicatorsByDesktop.set(owner, indicators);
    } else {
        tabIndicatorsByDesktop.delete(owner);
    }
    markChannelDirty(sendTabIndicators);
}

function sendTabIndicators() {
    if (typeof qmlBase === "undefined") {
        return;
    }
    // the fallback windows of the script show the indicators of every output
    const shown = shownTabIndicators();
    const json = JSON.stringify(shown);
    if (json !== lastTabIndicatorsJson) {
        lastTabIndicatorsJson = json;
        (qmlBase as any).tabIndicators = shown;
    }
    const groups: { windows: string[]; active: number }[] = [];
    tabIndicatorsByDesktop.forEach(list => {
        for (const indicator of list) {
            groups.push({ windows: indicator.windows, active: indicator.active });
        }
    });
    const groupsJson = JSON.stringify(groups);
    if (groupsJson !== lastTabGroupsJson) {
        lastTabGroupsJson = groupsJson;
        (qmlBase as any).tabGroups = groupsJson;
    }
}

// where Klass wants a window painted during KWin's interactive resize (id -> [x, y])
const visualPositions = new Map<string, [number, number]>();
let lastVisualPositionsJson = "{}";

// where Klass wants a full-screen X11 window painted while its real geometry is parked at the screen's corner (id -> [x, y])
const parkedPositions = new Map<string, [number, number]>();
let lastParkedPositionsJson = "{}";

// the output whose strip a tiled window belongs to (id -> output name), only sent when there is more than one output:
// the decorations effect clips the window to that output, like niri clips a workspace to its monitor
const windowOutputs = new Map<string, string>();
let lastWindowOutputsJson = "{}";

function setWindowOutput(id: string, name: string | null) {
    if (name === null ? !windowOutputs.has(id) : windowOutputs.get(id) === name) {
        return;
    }
    if (name === null) {
        windowOutputs.delete(id);
    } else {
        windowOutputs.set(id, name);
    }
    markChannelDirty(sendWindowOutputs);
}

function sendWindowOutputs() {
    if (typeof qmlBase === "undefined") {
        return;
    }
    const obj: Record<string, string> = {};
    windowOutputs.forEach((v, k) => { obj[k] = v; });
    const json = JSON.stringify(obj);
    if (json !== lastWindowOutputsJson) {
        lastWindowOutputsJson = json;
        (qmlBase as any).windowOutputs = json;
    }
}

// how much Klass dims a window (id -> opacity below 1: the off-screen opacity times an opacity rule), painted by the
// decorations effect after KWin's blur: KWin's own window opacity fades the blur behind the window as well
const windowOpacities = new Map<string, number>();
let lastWindowOpacitiesJson = "{}";

function opacityByEffect() {
    return typeof qmlBase !== "undefined" && (qmlBase as any).decorationsEffect === true;
}

function setWindowOpacity(id: string, opacity: number | null) {
    if (opacity === null || opacity >= 1 ? !windowOpacities.has(id) : windowOpacities.get(id) === opacity) {
        return;
    }
    if (opacity === null || opacity >= 1) {
        windowOpacities.delete(id);
    } else {
        windowOpacities.set(id, opacity);
    }
    markChannelDirty(sendWindowOpacities);
}

function sendWindowOpacities() {
    if (typeof qmlBase === "undefined") {
        return;
    }
    const obj: Record<string, number> = {};
    windowOpacities.forEach((v, k) => { obj[k] = v; });
    const json = JSON.stringify(obj);
    if (json !== lastWindowOpacitiesJson) {
        lastWindowOpacitiesJson = json;
        (qmlBase as any).windowOpacities = json;
    }
}

function canParkWindows() {
    return typeof qmlBase === "undefined" || (qmlBase as any).decorationsEffect === true;
}

function setParkedPosition(id: string, position: [number, number] | null) {
    const old = parkedPositions.get(id);
    if (position === null ? old === undefined : (old !== undefined && old[0] === position[0] && old[1] === position[1])) {
        return;
    }
    if (position === null) {
        parkedPositions.delete(id);
    } else {
        parkedPositions.set(id, position);
    }
    markChannelDirty(sendParkedPositions);
}

function sendParkedPositions() {
    if (typeof qmlBase === "undefined") {
        return;
    }
    const obj: Record<string, [number, number]> = {};
    parkedPositions.forEach((v, k) => { obj[k] = v; });
    const json = JSON.stringify(obj);
    if (json !== lastParkedPositionsJson) {
        lastParkedPositionsJson = json;
        (qmlBase as any).parkedPositions = json;
    }
}

function setVisualPosition(id: string, position: [number, number] | null) {
    const old = visualPositions.get(id);
    if (position === null ? old === undefined : (old !== undefined && old[0] === position[0] && old[1] === position[1])) {
        return;
    }
    if (position === null) {
        visualPositions.delete(id);
    } else {
        visualPositions.set(id, position);
    }
    markChannelDirty(sendVisualPositions);
}

function sendVisualPositions() {
    if (typeof qmlBase === "undefined") {
        return;
    }
    const obj: Record<string, [number, number]> = {};
    visualPositions.forEach((v, k) => { obj[k] = v; });
    const json = JSON.stringify(obj);
    if (json !== lastVisualPositionsJson) {
        lastVisualPositionsJson = json;
        (qmlBase as any).visualPositions = json;
    }
}

let lastInsertHintJson = "null";

function setInsertHint(rect: { x: number, y: number, width: number, height: number } | null, windowId = "") {
    if (typeof qmlBase === "undefined") {
        return;
    }
    // `windowId` is the window being dragged out of the grid; the effect fades it
    const json = rect === null && windowId === "" ? "null" : JSON.stringify({
        r: rect === null ? [] : [Math.round(rect.x), Math.round(rect.y), Math.round(rect.width), Math.round(rect.height)],
        w: windowId,
    });
    if (json !== lastInsertHintJson) {
        lastInsertHintJson = json;
        (qmlBase as any).insertHint = json;
    }
}

// the compiled effect klass_overview is driven through main.qml with JSON calls {m, a, n}; answers come back through
// Klass.overviewPoll()
let overviewCallSeq = 0;
const overviewCalls: { member: string, arg: string }[] = [];
let overviewPollingFlag = false;

// the compiled effect klass_swipe paints a raw swipe itself: the script tells it how the swipe scrolls and settles
let swipeCallSeq = 0;
const swipeCalls: { member: string, arg: string }[] = [];
let swipeVisualForTests = true;

function setSwipeVisualForTests(on: boolean) {
    swipeVisualForTests = on;
}

function swipeVisualActive() {
    return typeof qmlBase === "undefined" ? swipeVisualForTests : (qmlBase as any).swipeVisual === true;
}

function swipeCall(member: string, arg: object) {
    if (typeof qmlBase === "undefined") {
        swipeCalls.push({ member: member, arg: JSON.stringify(arg) });
        if (swipeCalls.length > 200) {
            swipeCalls.shift();
        }
        return;
    }
    (qmlBase as any).swipeCall = JSON.stringify({ m: member, a: JSON.stringify(Object.assign({ m: member }, arg)), n: ++swipeCallSeq });
}

function overviewEffectLoaded() {
    return typeof qmlBase === "undefined" ? true : (qmlBase as any).overviewEffect === true;
}

// true while Plasma's panel or desktop edit mode is on (qml polls plasmashell); the overview must not open then
let plasmaEditModeFlag = false;
// the tests set it; the script reads it from qml
function setPlasmaEditModeForTests(on: boolean) {
    plasmaEditModeFlag = on;
}
function plasmaEditMode() {
    return typeof qmlBase === "undefined" ? plasmaEditModeFlag : (qmlBase as any).plasmaEditMode === true;
}

// true while KWin shows the desktop (Peek at Desktop, Meta+D, the screen edge or the panel widget). The scripting API has
// no property for it (windows hidden that way are not `hidden`), so qml asks KWin's D-Bus showingDesktop when needed
// (queryShowingDesktop). Activating a window would end it.
let showingDesktopFlag = false;
// the tests set it; the script reads it from qml
function setShowingDesktopForTests(on: boolean) {
    showingDesktopFlag = on;
}
// calls `callback` with the current state, asked from KWin right now
function queryShowingDesktop(callback: (showing: boolean) => void) {
    if (typeof qmlBase === "undefined" || typeof (qmlBase as any).queryShowingDesktop !== "function") {
        callback(showingDesktopFlag);
        return;
    }
    (qmlBase as any).queryShowingDesktop(callback);
}

// true while the overview is open: the pointer is not warped and does not give the focus away
function overviewActive() {
    return typeof qmlBase === "undefined" ? overviewPollingFlag : (qmlBase as any).overviewPolling === true;
}

let cursorFollowsFocusOn = false;
let warpPending = false;
let warpBoth = false;
let warpRequestedAt = 0;
const warpFrame: { provider: (kwinClient: KwinClient) => QmlRect|null|undefined } = { provider: () => undefined };

function setCursorWarpConfig(config: Config) {
    cursorFollowsFocusOn = config.cursorFollowsFocus;
    lastWarpTarget = null;
    if (!cursorFollowsFocusOn) {
        warpPending = false;
    }
}

// niri's maybe_warp_cursor_to_focus, done by flushCursorWarp once the layout has settled; `both` is the centered variant
function requestCursorWarp(both = false) {
    if (cursorFollowsFocusOn) {
        warpPending = true;
        warpRequestedAt = Date.now();
        warpBoth = warpBoth || both;
    }
}

// while an action hands the focus around on its way (a column sent to another output first gives the focus to its
// neighbour), the pending warp waits for the focus that stays
let cursorWarpHolds = 0;
function holdCursorWarp<T>(action: () => T): T {
    cursorWarpHolds++;
    try {
        return action();
    } finally {
        cursorWarpHolds--;
    }
}

function cancelCursorWarp() {
    warpPending = false;
    warpBoth = false;
}

// niri's move_cursor_to_rect: only the coordinate that is outside the window is moved to its middle
function cursorWarpTarget(cursor: { x: number, y: number }, rect: { x: number, y: number, width: number, height: number }, both: boolean) {
    const xIn = cursor.x >= rect.x && cursor.x <= rect.x + rect.width;
    const yIn = cursor.y >= rect.y && cursor.y <= rect.y + rect.height;
    if (xIn && yIn) {
        return null;
    }
    const centerX = rect.x + rect.width / 2;
    const centerY = rect.y + rect.height / 2;
    if (!both && yIn) {
        return { x: centerX, y: cursor.y };
    }
    if (!both && xIn) {
        return { x: cursor.x, y: centerY };
    }
    return { x: centerX, y: centerY };
}

function warpView(frame: { x: number, y: number, width: number, height: number }, own: Output) {
    const centerX = frame.x + frame.width / 2;
    const centerY = frame.y + frame.height / 2;
    for (const output of Workspace.screens) {
        const area = Workspace.clientArea(ClientAreaOption.ScreenArea, output, currentDesktopOn(output));
        if (centerX >= area.x && centerX < area.x + area.width && centerY >= area.y && centerY < area.y + area.height) {
            return area;
        }
    }
    return Workspace.clientArea(ClientAreaOption.ScreenArea, own, currentDesktopOn(own));
}

function flushCursorWarp() {
    if (!warpPending || cursorWarpHolds > 0) {
        return;
    }
    const both = warpBoth;
    const active = Workspace.activeWindow;
    if (Date.now() - warpRequestedAt > 1000) {
        warpPending = false;
        warpBoth = false;
        return;
    }
    if (active !== null && active.desktops.length > 0 && !isOnShownDesktop(active)) {
        return;
    }
    // KWin may still name the desktop it is removing as the current one; the warp waits for the one it switches to
    if (Workspace.screens.some(output => !Workspace.desktops.includes(currentDesktopOn(output)))) {
        return;
    }
    // niri does not warp while the overview is up
    if (overviewActive() || active === null || active.desktopWindow || active.dock || active.minimized || Clients.isShellUi(active)) {
        warpPending = false;
        warpBoth = false;
        return;
    }
    // niri warps to the place the window ends up in
    const placed = warpFrame.provider(active);
    if (placed === null) {
        return;
    }
    warpPending = false;
    warpBoth = false;
    const frame = placed ?? active.frameGeometry;
    // the output the window is going to be on: its own may still be the one it left
    const view = warpView(frame, active.output);
    const x1 = Math.max(frame.x, view.x);
    const y1 = Math.max(frame.y, view.y);
    const x2 = Math.min(frame.x + frame.width, view.x + view.width);
    const y2 = Math.min(frame.y + frame.height, view.y + view.height);
    if (x2 <= x1 || y2 <= y1) {
        return;
    }
    const target = cursorWarpTarget(Workspace.cursorPos, { x: x1, y: y1, width: x2 - x1, height: y2 - y1 }, both);
    if (target !== null) {
        warpPointerTo(target.x, target.y);
    }
}

// starts Klass's settings window; only the compiled effect can start programs, so without it nothing happens
let settingsOpenedForTests = 0;
function openSettingsWindow() {
    if (typeof qmlBase === "undefined") {
        settingsOpenedForTests++;
        return;
    }
    (qmlBase as any).openSettings();
}

let hotkeyOverlayToggledForTests = 0;
function toggleHotkeyOverlay() {
    if (typeof qmlBase === "undefined") {
        hotkeyOverlayToggledForTests++;
        return;
    }
    (qmlBase as any).toggleHotkeyOverlay();
}

function getHotkeyOverlayToggledForTests() {
    return hotkeyOverlayToggledForTests;
}

function getSettingsOpenedForTests() {
    return settingsOpenedForTests;
}

// moves the pointer through the compiled effect; without it the pointer goes to the centre of the focused window
function warpPointerTo(x: number, y: number) {
    lastWarpTime = Date.now();
    lastWarpTarget = { x: x, y: y };
    if (typeof qmlBase === "undefined") {
        (Workspace as any).warpPointerTo(x, y);
        return;
    }
    (qmlBase as any).warpPointer(x, y);
}

// true when a pointer move is probably the echo of our own warp, which must not run focus-follows-mouse: niri's warp
// is no pointer motion. The echo is known by where it lands, as the windows there may not have taken their new places
// yet (a window that changes size keeps its old frame until it commits); the active window is looked up where Klass
// put it for the same reason
function recentlyWarped(pos: Readonly<QmlPoint>) {
    const sinceWarp = Date.now() - lastWarpTime;
    const target = lastWarpTarget;
    lastWarpTarget = null; // the first pointer event after the warp is its echo or none comes
    if (target !== null && sinceWarp <= 500 && Math.abs(pos.x - target.x) <= 1 && Math.abs(pos.y - target.y) <= 1) {
        return true;
    }
    const active = Workspace.activeWindow;
    if (sinceWarp > 200 || active === null) {
        return false;
    }
    const g = warpFrame.provider(active) ?? active.frameGeometry;
    return pos.x >= g.x && pos.x < g.x + g.width && pos.y >= g.y && pos.y < g.y + g.height;
}

function overviewCall(member: string, arg: string) {
    if (typeof qmlBase === "undefined") {
        overviewCalls.push({ member: member, arg: arg });
        if (overviewCalls.length > 200) {
            overviewCalls.shift();
        }
        return;
    }
    (qmlBase as any).overviewCall = JSON.stringify({ m: member, a: arg, n: ++overviewCallSeq });
}

function overviewWarmPoke() {
    if (typeof qmlBase !== "undefined") {
        (qmlBase as any).overviewWarmPoke = ((qmlBase as any).overviewWarmPoke ?? 0) + 1;
    }
}

function setOverviewPolling(polling: boolean) {
    overviewPollingFlag = polling;
    if (typeof qmlBase !== "undefined") {
        (qmlBase as any).overviewPolling = polling;
    }
}

function setDesktopRows(rows: number) {
    if (typeof qmlBase === "undefined") {
        return;
    }
    (qmlBase as any).setDesktopRows(rows);
}

// calls `callback` with the held pointer buttons (Qt::MouseButtons bits) and the held keyboard modifiers
// (Qt::KeyboardModifiers bits, -1 when unknown), asked from the effect in one call
function queryPointerButtons(callback: (buttons: number, modifiers?: number) => void) {
    if (typeof qmlBase === "undefined") {
        callback(0, -1);
        return;
    }
    (qmlBase as any).queryPointerButtons(callback);
}

// calls `callback` with whether the window is an X11 window, asked from the effect
function queryX11Window(kwinClient: KwinClient, callback: (x11: boolean) => void) {
    if (typeof qmlBase === "undefined") {
        callback((kwinClient as any).x11 !== false);
        return;
    }
    if (/X11Window/.test(String(kwinClient))) {
        callback(true);
        return;
    }
    (qmlBase as any).queryX11Window(String(kwinClient.internalId), callback);
}

class Klass {
    private world: World;
    private configJson: string;
    private focusFollowsMouse: FocusFollowsMouse | null;
    private edgeScroll: EdgeScroll | null;

    constructor(private config: Config, world = new World(config)) {
        setRingConfig(config);
        this.configJson = JSON.stringify(config);
        this.world = world;
        this.focusFollowsMouse = null;
        this.setFocusFollowsMouse(config);
        this.edgeScroll = this.makeEdgeScroll(config);
    }

    private makeFocusFollowsMouse(config: Config, world: World) {
        return config.focusFollowsMouse ? new FocusFollowsMouse(() => world.isScrollBusy(), config.focusFollowsMouseMaxScroll, config.focusFollowsMouseModifier, from => world.focusOutputAtPointer(from), config.followMinVisiblePercent, config.focusFollowsMouseShortcutDelay) : null;
    }

    private setFocusFollowsMouse(config: Config) {
        this.focusFollowsMouse?.destroy();
        this.focusFollowsMouse = this.makeFocusFollowsMouse(config, this.world);
        this.world.focusFollowsMouse = this.focusFollowsMouse;
    }

    private makeEdgeScroll(config: Config, world: World = this.world) {
        return config.edgeScroll ? new EdgeScroll(dx => world.edgeScrollStep(dx), () => world.isScrollBusy(), config.edgeScrollDelay, config.edgeScrollRepeat, config.edgeScrollInner, config.focusFollowsMouseModifier) : null;
    }

    public gestureScroll(amount: number) {
        this.world.gestureScroll(amount);
    }

    public gestureRaw(json: string) {
        this.world.gestureRaw(json);
    }

    public gestureScrollFinish(delayed: boolean) {
        this.world.gestureScrollFinish(delayed);
    }

    public gestureRawLost() {
        this.world.gestureRawLost();
    }

    public overviewWarm() {
        this.world.overviewWarm();
    }

    // the decorations effect was loaded or unloaded: the window opacities move between it and KWin
    public decorationsEffectChanged() {
        this.world.reapplyOpacities();
    }

    public overviewPoll(json: string) {
        this.world.overviewPoll(json);
    }

    public gestureSwipeDesktop(down: boolean, natural: boolean) {
        this.world.gestureSwipeDesktop(down, natural);
    }

    // re-reads the settings and rebuilds the World with the same layout if any changed
    public reloadConfig() {
        const config = loadConfig();
        const configJson = JSON.stringify(config);
        if (configJson === this.configJson) {
            return false;
        }
        log("settings changed, reloading");

        const oldConfig = this.config;
        const oldConfigJson = this.configJson;
        const oldWorld = this.world;
        const oldFocusFollowsMouse = this.focusFollowsMouse;
        const oldEdgeScroll = this.edgeScroll;
        const layout = oldWorld.captureLayout();
        let keyBindings: KeyBindings|null = oldWorld.releaseKeyBindings();
        if (JSON.stringify(config.shortcutKeys) !== JSON.stringify(oldConfig.shortcutKeys)) {
            keyBindings.destroy();
            keyBindings = null;
            const removed = Object.keys(oldConfig.shortcutKeys).filter(name => !(name in config.shortcutKeys));
            KeyBindings.resetToDefaultKeys(removed);
        }
        let nextWorld: World | null = null;
        let nextFocusFollowsMouse: FocusFollowsMouse | null = null;
        let nextEdgeScroll: EdgeScroll | null = null;
        try {
            // the old world has to be gone (its signal handlers too) before the replacement registers its own
            oldWorld.destroy(true);
            nextWorld = new World(config, keyBindings, layout);
            nextFocusFollowsMouse = this.makeFocusFollowsMouse(config, nextWorld);
            nextEdgeScroll = this.makeEdgeScroll(config, nextWorld);
            setRingConfig(config);
            // everything succeeded: commit the new configuration and objects together
            this.world = nextWorld;
            this.config = config;
            this.configJson = configJson;
            oldFocusFollowsMouse?.destroy();
            this.focusFollowsMouse = nextFocusFollowsMouse;
            nextWorld.focusFollowsMouse = nextFocusFollowsMouse;
            oldEdgeScroll?.destroy();
            this.edgeScroll = nextEdgeScroll;
        } catch (error: any) {
            log("failed to apply the new settings, going back to the old ones:", error, error?.stack);
            nextFocusFollowsMouse?.destroy();
            nextEdgeScroll?.destroy();
            if (nextWorld !== null) {
                try {
                    nextWorld.destroy(true);
                } catch (destroyError: any) {
                    log("failed to clean up the replacement world:", destroyError, destroyError?.stack);
                }
            }
            try {
                setRingConfig(oldConfig);
            } catch (ringError: any) {
                log("failed to restore the ring config:", ringError, ringError?.stack);
            }
            // restore the old configuration and objects consistently
            this.config = oldConfig;
            this.configJson = oldConfigJson;
            let fallbackWorld: World | null = null;
            let fallbackFocus: FocusFollowsMouse | null = null;
            let fallbackEdge: EdgeScroll | null = null;
            try {
                fallbackWorld = new World(oldConfig, keyBindings, layout);
                fallbackFocus = this.makeFocusFollowsMouse(oldConfig, fallbackWorld);
                fallbackEdge = this.makeEdgeScroll(oldConfig, fallbackWorld);
                oldFocusFollowsMouse?.destroy();
                oldEdgeScroll?.destroy();
                this.world = fallbackWorld;
                this.focusFollowsMouse = fallbackFocus;
                fallbackWorld.focusFollowsMouse = fallbackFocus;
                this.edgeScroll = fallbackEdge;
            } catch (fallbackError: any) {
                log("failed to rebuild the previous world:", fallbackError, fallbackError?.stack);
                fallbackFocus?.destroy();
                fallbackEdge?.destroy();
                oldFocusFollowsMouse?.destroy();
                oldEdgeScroll?.destroy();
                // leave a usable world in place even if optional helpers could not be created
                if (fallbackWorld !== null) {
                    this.world = fallbackWorld;
                    fallbackWorld.focusFollowsMouse = null;
                } else {
                    this.world = nextWorld ?? oldWorld;
                    if (this.world.focusFollowsMouse !== null) {
                        this.world.focusFollowsMouse = null;
                    }
                }
                this.focusFollowsMouse = null;
                this.edgeScroll = null;
            }
        }
        return true;
    }

    // the hotkey overlay's lists, read from kglobalaccel when it opens
    public hotkeyOverlayModel(done: (rows: HotkeyRow[], all: HotkeyRow[]) => void) {
        HotkeyOverlay.collect(this.config.hotkeyOverlayHideNotBound, this.config.hotkeyOverlayEntries, done);
    }

    public hotkeyOverlaySkipAtStartup() {
        return this.config.hotkeyOverlaySkipAtStartup;
    }

    // the layout and the view as JSON for the next run of the script
    // only the save at exit is stamped: a stamp in the periodic saves would make every one of them differ from the last
    public saveState(atExit = false): string {
        return JSON.stringify(this.world.captureLayout(atExit ? Date.now() : 0));
    }

    private static isStateObject(value: unknown): value is Record<string, any> {
        return value !== null && typeof value === "object" && !Array.isArray(value);
    }

    private static finiteNumber(value: unknown): value is number {
        return typeof value === "number" && Number.isFinite(value);
    }

    private static validFrame(value: unknown): boolean {
        return Array.isArray(value) && value.length === 4 && value.every(item => Klass.finiteNumber(item));
    }

    public static parseState(json: string): World.Layout | null {
        if (typeof json !== "string" || json === "") {
            return null;
        }
        try {
            const data: unknown = JSON.parse(json);
            if (!Klass.isStateObject(data) || !Array.isArray(data.columns)) {
                return null;
            }
            const columns: World.Layout["columns"] = [];
            for (const rawColumn of data.columns) {
                if (!Klass.isStateObject(rawColumn) || !Array.isArray(rawColumn.windows)) {
                    continue;
                }
                const windows: World.Layout["columns"][number]["windows"] = [];
                for (const rawWindow of rawColumn.windows) {
                    if (!Klass.isStateObject(rawWindow) || typeof rawWindow.id !== "string" || rawWindow.id === "") {
                        continue;
                    }
                    const maximizedMode = Number.isInteger(rawWindow.maximizedMode) && rawWindow.maximizedMode >= MaximizedMode.Unmaximized && rawWindow.maximizedMode <= MaximizedMode.Maximized
                        ? rawWindow.maximizedMode as MaximizedMode
                        : MaximizedMode.Unmaximized;
                    const window: World.Layout["columns"][number]["windows"][number] = {
                        id: rawWindow.id,
                        fullScreen: rawWindow.fullScreen === true,
                        windowedFullScreen: rawWindow.windowedFullScreen === true,
                        maximizedMode: maximizedMode,
                    };
                    if (rawWindow.fixedHeight === null || (Klass.finiteNumber(rawWindow.fixedHeight) && rawWindow.fixedHeight > 0)) {
                        window.fixedHeight = rawWindow.fixedHeight;
                    }
                    if (rawWindow.presetHeightIndex === null || (Number.isInteger(rawWindow.presetHeightIndex) && rawWindow.presetHeightIndex >= 0)) {
                        window.presetHeightIndex = rawWindow.presetHeightIndex;
                    }
                    if (Klass.finiteNumber(rawWindow.heightWeight) && rawWindow.heightWeight > 0) {
                        window.heightWeight = rawWindow.heightWeight;
                    }
                    windows.push(window);
                }
                if (windows.length === 0) {
                    continue;
                }
                const heightRatios = Array.isArray(rawColumn.heightRatios) &&
                    rawColumn.heightRatios.every((ratio: unknown) => Klass.finiteNumber(ratio) && ratio > 0)
                    ? rawColumn.heightRatios.slice() as number[]
                    : [];
                let width: World.Layout["columns"][number]["width"];
                if (Klass.isStateObject(rawColumn.width)) {
                    const rawWidth = rawColumn.width;
                    if (Klass.finiteNumber(rawWidth.width) && typeof rawWidth.fixed === "boolean" && typeof rawWidth.setByUser === "boolean" &&
                        Klass.finiteNumber(rawWidth.areaWidth) && Klass.finiteNumber(rawWidth.gap)) {
                        width = {
                            width: rawWidth.width,
                            fixed: rawWidth.fixed,
                            setByUser: rawWidth.setByUser,
                            areaWidth: rawWidth.areaWidth,
                            gap: rawWidth.gap,
                        };
                        if (Klass.finiteNumber(rawWidth.beforeMaximize)) {
                            width.beforeMaximize = rawWidth.beforeMaximize;
                        }
                        if (Number.isInteger(rawWidth.presetIndex) && rawWidth.presetIndex >= 0) {
                            width.presetIndex = rawWidth.presetIndex;
                        }
                        if (Number.isInteger(rawWidth.presetOrderIndex) && rawWidth.presetOrderIndex >= 0) {
                            width.presetOrderIndex = rawWidth.presetOrderIndex;
                        }
                    }
                }
                columns.push({
                    output: typeof rawColumn.output === "string" ? rawColumn.output : undefined,
                    windows: windows,
                    heightRatios: heightRatios,
                    tabbed: rawColumn.tabbed === true,
                    width: width,
                });
            }
            const floating = Array.isArray(data.floating)
                ? data.floating.filter((id: unknown): id is string => typeof id === "string")
                : [];
            const manual = Array.isArray(data.manual)
                ? data.manual.filter((id: unknown): id is string => typeof id === "string")
                : [];
            const floatingFrames: World.Layout["floatingFrames"] = [];
            if (Array.isArray(data.floatingFrames)) {
                for (const frame of data.floatingFrames) {
                    if (Klass.isStateObject(frame) && typeof frame.id === "string" &&
                        Klass.finiteNumber(frame.x) && Klass.finiteNumber(frame.y) &&
                        Klass.finiteNumber(frame.width) && Klass.finiteNumber(frame.height)) {
                        floatingFrames.push({ id: frame.id, x: frame.x, y: frame.y, width: frame.width, height: frame.height });
                    }
                }
            }
            const views: World.Layout["views"] = [];
            if (Array.isArray(data.views)) {
                for (const view of data.views) {
                    if (Klass.isStateObject(view) && typeof view.desktop === "string" &&
                        Klass.finiteNumber(view.scrollX) && (view.focused === null || typeof view.focused === "string")) {
                        views.push({ desktop: view.desktop, scrollX: view.scrollX, focused: view.focused });
                    }
                }
            }
            const ownFrames: World.Layout["ownFrames"] = [];
            if (Array.isArray(data.ownFrames)) {
                for (const frame of data.ownFrames) {
                    if (Klass.isStateObject(frame) && typeof frame.id === "string" &&
                        Klass.validFrame(frame.own) && Klass.validFrame(frame.tile) && Klass.finiteNumber(frame.at)) {
                        ownFrames.push({ id: frame.id, own: frame.own.slice(), tile: frame.tile.slice(), at: frame.at });
                    }
                }
            }
            return {
                columns: columns,
                floating: floating,
                manual: manual,
                floatingFrames: floatingFrames,
                views: views,
                namedDesktops: Array.isArray(data.namedDesktops) ? data.namedDesktops.filter((id: unknown): id is string => typeof id === "string") : [],
                previousDesktop: typeof data.previousDesktop === "string" ? data.previousDesktop : undefined,
                ownFrames: ownFrames,
                rememberedColumns: Klass.parseRememberedColumns(data.rememberedColumns),
            };
        } catch (error: any) {
            log("the saved state is not valid:", error);
            return null;
        }
    }

    private static parseRememberedColumns(data: unknown): Record<string, SavedColumnWidth> {
        const columns: Record<string, SavedColumnWidth> = Object.create(null);
        if (data === null || typeof data !== "object" || Array.isArray(data)) {
            return columns;
        }
        for (const [key, value] of Object.entries(data as Record<string, unknown>)) {
            if (key === "" || value === null || typeof value !== "object") {
                continue;
            }
            const saved = value as any;
            if (typeof saved.width !== "number" || !isFinite(saved.width) || saved.width <= 0 ||
                typeof saved.areaWidth !== "number" || !isFinite(saved.areaWidth) || saved.areaWidth <= 0 ||
                typeof saved.gap !== "number" || !isFinite(saved.gap) || saved.gap < 0) {
                continue;
            }
            columns[key] = {
                width: saved.width,
                fixed: saved.fixed === true,
                setByUser: saved.setByUser === true,
                areaWidth: saved.areaWidth,
                gap: saved.gap,
                beforeMaximize: typeof saved.beforeMaximize === "number" && isFinite(saved.beforeMaximize) && saved.beforeMaximize > 0 ? saved.beforeMaximize : undefined,
                presetIndex: typeof saved.presetIndex === "number" && Number.isInteger(saved.presetIndex) && saved.presetIndex >= 0 ? saved.presetIndex : undefined,
            };
        }
        return columns;
    }

    public destroy() {
        this.focusFollowsMouse?.destroy();
        this.focusFollowsMouse = null;
        this.world.focusFollowsMouse = null;
        this.edgeScroll?.destroy();
        this.edgeScroll = null;
        this.world.destroy();
    }
}

// for the tests: KWin gives every script run fresh module state, a test run that goes on in the same process does not
function resetModuleStateForTests() {
    for (const map of [windowDecorations, visualPositions, parkedPositions, windowOutputs, windowOpacities, tabIndicatorsByDesktop] as Map<any, any>[]) {
        map.clear();
    }
    urgentWindows.clear();
    floatingWindows.clear();
    lastWindowDecorationsJson = "{}";
    lastUrgentWindowsJson = "[]";
    lastVisualPositionsJson = "{}";
    lastParkedPositionsJson = "{}";
    lastWindowOutputsJson = "{}";
    lastWindowOpacitiesJson = "{}";
    dirtyChannels.clear();
    lastTabIndicatorsJson = "[]";
    lastTabGroupsJson = "[]";
    lastInsertHintJson = "null";
    lastWarpTime = 0;
    lastWarpTarget = null;
    warpPending = false;
    warpBoth = false;
    warpRequestedAt = 0;
    cursorWarpHolds = 0;
    showingDesktopFlag = false;
    plasmaEditModeFlag = false;
    klassSwitchOutput = null;
    kwinSwitch = null;
    desktopCause = null;
    shortcutEvent = null;
    lastDesktopLabels.clear();
    resetActivationGuard();
}
