// Optional (not in niri): the pointer pushed against the left or right edge of the screen focuses the neighbouring
// column, so a mouse-only user can reach windows that are off screen. Done in the script: cursorPosChanged starts a
// timer when the pointer reaches an outer edge and stops it when it leaves; the timer, not the pointer events, makes
// the steps (a resting pointer sends none). The effect is not needed, which keeps it working in the store version.
class EdgeScroll {
    private static readonly EDGE_PX = 2;
    private side = 0; // -1 left, 1 right, 0: the pointer is not at an edge
    private readonly timer: QmlTimer | null;
    private readonly signalManager = new SignalManager();

    // `step(dx)`: focuses the column on that side, false if there is none; `busy`: a swipe is on or settling
    constructor(
        private readonly step: (dx: number) => boolean,
        private readonly busy: () => boolean,
        private readonly delay: number,
        private readonly repeat: number,
        private readonly inner = false, // also the edges another output continues past
        private readonly modifier = "off", // "Meta", "Alt", "Ctrl" or "Shift": edge scroll only while that key is held
    ) {
        this.timer = initQmlTimer();
        this.timer?.triggered.connect(() => this.onTimer());
        this.signalManager.connect(Workspace.cursorPosChanged, () => this.onPointerMoved());
    }

    public destroy() {
        this.signalManager.destroy();
        try {
            this.timer?.destroy();
        } catch (e) {
            // the QML parent is already gone while the script unloads
        }
    }

    private onPointerMoved() {
        const side = this.edgeAt(Workspace.cursorPos);
        if (side === this.side) {
            return;
        }
        this.side = side;
        if (this.timer === null) {
            return;
        }
        this.timer.stop();
        if (side !== 0) {
            this.timer.interval = this.delay;
            this.timer.repeat = false;
            this.timer.restart();
        }
    }

    private onTimer() {
        const side = this.edgeAt(Workspace.cursorPos);
        if (side === 0 || side !== this.side || this.timer === null) {
            this.side = side;
            return;
        }
        // the next step comes after `repeat` as long as the pointer stays; a refused step (a button held, the overview)
        // is tried again then
        this.timer.interval = this.repeat;
        this.timer.restart();
        if (overviewActive() || this.busy() || !EdgeScroll.focusedOnPointerScreen(Workspace.cursorPos)) {
            return;
        }
        const dx = side;
        queryPointerButtons((buttons, modifiers) => {
            if (buttons === 0 && this.modifierHeld(modifiers) && side === this.side && !overviewActive() && this.edgeAt(Workspace.cursorPos) === side) {
                this.step(dx);
            }
        });
    }

    // without the effect the keys are unknown (undefined or -1) and the option acts as if it were off
    private modifierHeld(modifiers: number | undefined) {
        const bit = EdgeScroll.MODIFIER_BITS[this.modifier];
        if (bit === undefined || modifiers === undefined || modifiers < 0) {
            return true;
        }
        return (modifiers & bit) !== 0;
    }

    // Qt::KeyboardModifier values
    private static readonly MODIFIER_BITS: Record<string, number> = { Shift: 0x02000000, Ctrl: 0x04000000, Alt: 0x08000000, Meta: 0x10000000 };

    // -1 / 1 when the pointer is at the left / right edge of an output; unless `inner`, one that no other output continues past
    private edgeAt(pos: { x: number, y: number }) {
        const areas = Workspace.screens.map(output => Workspace.clientArea(ClientAreaOption.ScreenArea, output, currentDesktopOn(output)));
        const contains = (x: number, y: number) => areas.some(a => x >= a.x && x < a.x + a.width && y >= a.y && y < a.y + a.height);
        for (const area of areas) {
            if (pos.y < area.y || pos.y >= area.y + area.height) {
                continue;
            }
            if (pos.x >= area.x && pos.x < area.x + EdgeScroll.EDGE_PX && (this.inner || !contains(area.x - 1, pos.y))) {
                return -1;
            }
            const right = area.x + area.width;
            if (pos.x >= right - EdgeScroll.EDGE_PX && pos.x < right && (this.inner || !contains(right, pos.y))) {
                return 1;
            }
        }
        return 0;
    }

    // a tiled window with the focus on the output under the pointer, not full screen (a game)
    private static focusedOnPointerScreen(pos: { x: number, y: number }) {
        const active = Workspace.activeWindow;
        if (active === null || active.fullScreen || active.minimized) {
            return false;
        }
        const area = Workspace.clientArea(ClientAreaOption.ScreenArea, active.output, currentDesktopOn(active.output));
        return pos.x >= area.x && pos.x < area.x + area.width && pos.y >= area.y && pos.y < area.y + area.height;
    }
}
