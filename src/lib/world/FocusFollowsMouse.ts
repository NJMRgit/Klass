// niri's focus-follows-mouse, done by Kiri (KWin is set to click-to-focus); not while a Plasma popup or KRunner is open,
// Plasma's edit mode is on, a Plasma dialog (panel settings, widget explorer) has the focus, or a button is held
class FocusFollowsMouse {
    // where the pointer was at the previous event; the window "left" is looked up with the layout as it is now, like niri
    private prevPos: { x: number, y: number } | null = null;
    private readonly signalManager = new SignalManager();

    // `busy`: a swipe is on or settling; `maxScroll` is niri's max-scroll-amount in percent of the screen width;
    // `minVisible`: percent of the window that must be visible for the focus to leave the view where it is (0: always scroll);
    // `modifier`: "Meta", "Alt", "Ctrl" or "Shift" = focus follows the mouse only while that key is held ("off": always)
    constructor(private readonly busy: () => boolean, private readonly maxScroll: number, private readonly modifier = "off", private readonly onEmptyOutput: (from: { x: number, y: number }) => void = () => {}, private readonly minVisible = 0) {
        const pos = Workspace.cursorPos;
        this.prevPos = { x: pos.x, y: pos.y };
        this.signalManager.connect(Workspace.cursorPosChanged, () => this.onPointerMoved());
    }

    public destroy() {
        this.signalManager.destroy();
    }

    private onPointerMoved() {
        const pos = Workspace.cursorPos;
        const prev = this.prevPos;
        this.prevPos = { x: pos.x, y: pos.y };
        if (overviewActive() || plasmaEditMode() || FocusFollowsMouse.shellHoldsFocus()) {
            return;
        }
        if (recentlyWarped(pos) || FocusFollowsMouse.windowDragged()) {
            return;
        }
        const window = FocusFollowsMouse.topWindowAt(pos);
        if (prev !== null && (window === null || window.dock || window.desktopWindow)) {
            // niri focuses the output the pointer enters, whether there is a window or not
            this.onEmptyOutput(prev);
            return;
        }
        if (window === null || !(window.normalWindow || window.dialog) || Clients.isPhantom(window) || window === Workspace.activeWindow) {
            return;
        }
        if (prev !== null && FocusFollowsMouse.topWindowAt(prev) === window) {
            return;
        }
        if (FocusFollowsMouse.popupOpen() || this.busy() || isOverTabIndicator(pos.x, pos.y)) {
            return;
        }
        if (this.maxScroll < 100 && FocusFollowsMouse.scrollAmount(window) > this.maxScroll) {
            return;
        }
        // niri does nothing while the pointer is grabbed
        const activeAtEvent = Workspace.activeWindow;
        queryPointerButtons((buttons, modifiers) => queryShowingDesktop(showing => {
            // the answer comes later: it must not take away a focus given since the pointer event.
            // The key has to be down while the pointer moves onto the window; holding it later does not refocus the
            // window the pointer already rests on.
            if (!showing && buttons === 0 && !FocusFollowsMouse.windowDragged() && this.modifierHeld(modifiers) && !overviewActive() && window !== Workspace.activeWindow && Workspace.activeWindow === activeAtEvent &&
                FocusFollowsMouse.topWindowAt(Workspace.cursorPos) === window) {
                if (this.minVisible > 0 && FocusFollowsMouse.visiblePercent(window) >= this.minVisible) {
                    KiriFocus.holdView(window);
                }
                activateWindow(window, "focus-follows-mouse");
            }
        }));
    }

    // without the effect the keys are unknown (undefined or -1) and the option acts as if it were off
    private modifierHeld(modifiers: number | undefined) {
        const bit = FocusFollowsMouse.MODIFIER_BITS[this.modifier];
        if (bit === undefined || modifiers === undefined || modifiers < 0) {
            return true;
        }
        return (modifiers & bit) !== 0;
    }

    // Qt::KeyboardModifier values
    private static readonly MODIFIER_BITS: Record<string, number> = { Shift: 0x02000000, Ctrl: 0x04000000, Alt: 0x08000000, Meta: 0x10000000 };

    // how much of the window is on its screen, in percent of its width
    static visiblePercent(window: KwinClient) {
        const strip = windowOutputs.get(String(window.internalId));
        const output = Workspace.screens.find(screen => screen.name === strip) ?? window.output;
        const area = Workspace.clientArea(ClientAreaOption.PlacementArea, output, currentDesktopOn(output));
        const g = FocusFollowsMouse.shownGeometry(window);
        if (g.width <= 0) {
            return 100;
        }
        const shown = Math.min(g.x + g.width, area.x + area.width) - Math.max(g.x, area.x);
        return 100 * Math.max(0, shown) / g.width;
    }

    private static scrollAmount(window: KwinClient) {
        // a column that peeks over the edge of its output may be reported on the next one: its own strip's output counts
        const strip = windowOutputs.get(String(window.internalId));
        const output = Workspace.screens.find(screen => screen.name === strip) ?? window.output;
        const area = Workspace.clientArea(ClientAreaOption.PlacementArea, output, currentDesktopOn(output));
        const g = FocusFollowsMouse.shownGeometry(window);
        const left = Math.max(0, area.x - g.x);
        const right = Math.max(0, g.x + g.width - (area.x + area.width));
        return 100 * Math.max(left, right) / area.width;
    }

    // like a niri layer surface with exclusive keyboard focus: hovering does not take the focus from Plasma's dialogs and
    // popups (the panel and the desktop do give it up, like niri's on-demand layers)
    private static shellHoldsFocus() {
        const active = Workspace.activeWindow;
        return active !== null && !active.dock && !active.desktopWindow && Clients.isShellUi(active);
    }

    // niri never moves the focus (and so the view) while a window is being dragged, floating ones included; the
    // pointer button may be hidden from the effect during KWin's own move
    private static windowDragged() {
        for (const window of Workspace.windows) {
            if (window.move || window.resize) {
                return true;
            }
        }
        return false;
    }

    private static popupOpen() {
        for (const window of Workspace.windows) {
            if (!window.minimized && (window.appletPopup || window.resourceClass === "org.kde.krunner")) {
                return true;
            }
        }
        return false;
    }

    public static topWindowAt(point: { x: number, y: number }) {
        // the cheap geometry test comes first
        const stack = Workspace.stackingOrder;
        // a panel wins wherever it is, like a niri layer surface: a full-screen game can be stacked above it (KWin's active
        // layer) while Kiri shows it elsewhere, and the pointer on the panel (on its way to the hot corner) must not focus it
        for (const window of stack) {
            const g = window.frameGeometry;
            if (window.dock && !window.minimized && !window.hidden && point.x >= g.x && point.x < g.x + g.width && point.y >= g.y && point.y < g.y + g.height) {
                return window;
            }
        }
        for (let i = stack.length - 1; i >= 0; i--) {
            const window = stack[i];
            const g = FocusFollowsMouse.shownGeometry(window);
            if (point.x < g.x || point.x >= g.x + g.width || point.y < g.y || point.y >= g.y + g.height) {
                continue;
            }
            if (!window.minimized && !window.hidden && isOnShownDesktop(window) && FocusFollowsMouse.isInOwnOutput(window, point)) {
                return window;
            }
        }
        return null;
    }

    // where the window is drawn: a parked full-screen X11 window keeps its real geometry at the screen's corner while the
    // effect paints it at its column, so the pointer on the empty desktop there is not on it
    private static shownGeometry(window: KwinClient) {
        const g = window.frameGeometry;
        const parked = parkedPositions.get(String(window.internalId));
        return parked === undefined ? g : { x: parked[0], y: parked[1], width: g.width, height: g.height };
    }

    // a column that peeks over the edge of its output lies over the next output, but only its picture is clipped there:
    // the pointer on that output is not on the column
    private static isInOwnOutput(window: KwinClient, point: { x: number, y: number }) {
        const strip = windowOutputs.get(String(window.internalId));
        if (strip === undefined) {
            return true;
        }
        const output = Workspace.screens.find(screen => screen.name === strip);
        if (output === undefined) {
            return true;
        }
        const area = Workspace.clientArea(ClientAreaOption.ScreenArea, output, currentDesktopOn(output));
        return point.x >= area.x && point.x < rectRight(area) && point.y >= area.y && point.y < rectBottom(area);
    }
}
