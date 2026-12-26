// A seeded random stress test with invariants checked after every operation; `FUZZ_SEEDS=2000 make fuzz`, `FUZZ_ONLY=<seed>` replays one seed
// Klass's journal lines ("Klass: desktop 1 -> 2 (KWin)") are not wanted in the output of a stress run
function withoutKlassLog<T>(f: () => T): T {
    const original = console.log;
    console.log = (...args: any[]) => { if (args[0] !== "Klass:" || process.env.FUZZ_KLASS_LOG !== undefined) { original(...args); } };
    try {
        return f();
    } finally {
        console.log = original;
    }
}

{
    function mulberry32(seed: number) {
        let a = seed >>> 0;
        return () => {
            a = (a + 0x6D2B79F5) >>> 0;
            let t = a;
            t = Math.imul(t ^ (t >>> 15), t | 1);
            t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
            return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
        };
    }

    function env(name: string, fallback: number) {
        const value = Number(process.env[name]);
        return process.env[name] !== undefined && process.env[name] !== "" && isFinite(value) ? value : fallback;
    }

    const noDigitShortcuts = /^(window-close|overview)$/; // closing is done by the fuzzer (the mock's closeWindow is a no-op), the overview below

    class FuzzFailure extends Error {}

    class FuzzRun {
        public world: World;
        public readonly workspaceMock: MockWorkspace;
        public readonly qtMock: MockQt;
        public config: Config;
        private readonly closed = new Set<MockKwinClient>();
        private pendingClose: MockKwinClient[] = [];
        private ffm: FocusFollowsMouse | null = null;
        private readonly shortcuts: string[];
        public readonly log: string[] = [];
        private counter = 0;
        private viewDetached: string | null = null;
        private readonly twoOutputs: boolean; // every third seed has a second output to the right of the first one
        private secondOutput = true;
        private readonly extended: boolean; // the second set of actions (special windows, desktops, activities, panels, flags of the clients)
        private extraCounter = 0;
        private readonly selfResized = new Set<MockKwinClient>(); // asked to change by the app: a client that answers with another size keeps it (niri's tile that does not fit), Klass does not fight it
        private readonly changedHidden = new Set<MockKwinClient>(); // resized or moved by the app while its desktop was not shown: the layout catches up when it is shown

        private signature() {
            const current = this.workspaceMock.currentDesktop;
            return `${(this.workspaceMock.activeWindow as MockKwinClient | null)?.internalId}/${current.id}`; // the view stays where the user scrolled it until the focus moves
        }
        private readonly fullScreenSize = { width: 800, height: 600 };

        constructor(private readonly seed: number, dynamic: boolean, ffm: boolean) {
            resetModuleStateForTests(); // so that a seed replays alone like it did in the series
            this.extended = process.env.FUZZ_EXTENDED !== "0" && seed % 5 !== 0;
            this.config = getDefaultConfig();
            this.config.dynamicDesktops = dynamic;
            this.config.focusFollowsMouse = ffm;
            if (this.rnd() < 0.3) {
                this.config.presetHeights = "25%, 50%, 75%";
            }
            if (seed % 4 !== 0) {
                // the other settings that change the layout; every fourth seed keeps the defaults of the other tests
                const config: any = this.config;
                const modes = ["scrollingLazy", "scrollingCentered", "scrollingGrouped", "scrollingOnOverflow"];
                const mode = this.pick(modes);
                modes.forEach(name => config[name] = name === mode);
                config.tileMaximized = this.chance(0.5);
                config.tileFullScreen = this.chance(0.5);
                config.hideTitlebars = this.chance(0.3);
                config.centerGridWhenFits = this.chance(0.5);
                config.alwaysCenterSingleColumn = this.chance(0.3);
                config.tabbedColumnsByDefault = this.chance(0.2);
                config.cursorFollowsFocus = this.chance(0.3);
                config.untileOnDrag = this.chance(0.5);
                config.dropToTile = this.chance(0.5);
                config.reMaximize = this.chance(0.5);
                config.gapsOuterLeft = this.pick([0, 8, 16]);
                config.gapsOuterRight = this.pick([0, 8, 16]);
                config.gapsInnerHorizontal = this.pick([0, 4, 8]);
                config.defaultColumnWidth = this.pick(["", "50%", "400px", "0.8"]);
            }
            if (seed % 3 === 0) {
                // rules with matchers that change all the time must not upset the layout
                this.config.windowRules = JSON.stringify([
                    { isFocused: false, opacity: 0.9 },
                    { isActiveInColumn: false, isFloating: false, opacity: 0.8, cornerRadius: 4, shadow: { enabled: true } },
                    { isUrgent: true, focusRing: { activeColor: "#ff0000" } },
                    { atStartup: true, clipToGeometry: true },
                ]);
            }
            const { qtMock, workspaceMock, world } = init(this.config);
            this.twoOutputs = seed % 3 === 1;
            if (this.twoOutputs) {
                workspaceMock.setOutputs(["DP-1", screen], ["DP-2", new MockQmlRect(screen.width, 0, screen.width, screen.height)]);
            }
            this.qtMock = qtMock;
            this.workspaceMock = workspaceMock;
            this.world = world;
            if (ffm) {
                this.ffm = new FocusFollowsMouse(() => false, 100);
            }
            this.shortcuts = [...kglobalaccel.registered.keys()].filter(name => !noDigitShortcuts.test(name));
            Assert.assert(this.shortcuts.length > 50, { message: "the shortcuts are registered" });
        }

        public isClosed(w: MockKwinClient) { return this.closed.has(w); }

        public destroy() {
            this.ffm?.destroy();
            this.world.destroy();
        }

        private rnd() { return Math.random(); }
        private int(n: number) { return Math.floor(this.rnd() * n); }
        private pick<T>(items: T[]): T { return items[this.int(items.length)]; }
        private chance(p: number) { return this.rnd() < p; }

        private open() {
            const n = 1 + this.int(2);
            const widths = Array.from({ length: n }, () => 80 + this.int(700));
            const second = this.twoOutputs && this.secondOutput && this.chance(0.5);
            const clients = second ?
                this.workspaceMock.createClientsWithFrames(...widths.map(width => new MockQmlRect(screen.width + this.int(100), this.int(100), width, 100 + this.int(400)))) :
                this.workspaceMock.createClientsWithWidths(...widths);
            for (const client of clients) {
                client.caption = "W" + (this.counter++);
                client.closeWindow = () => { this.pendingClose.push(client); };
                this.workspaceMock.stackingOrder.push(client);
            }
            return `open ${n} on ${this.workspaceMock.desktops.indexOf(this.workspaceMock.currentDesktop)}`;
        }

        private liveWindows() {
            return this.workspaceMock.windows.filter(w => !this.closed.has(w));
        }

        private close(client: MockKwinClient) {
            if (this.closed.has(client)) {
                return;
            }
            this.closed.add(client);
            const stacking = this.workspaceMock.stackingOrder;
            const index = stacking.indexOf(client);
            if (index >= 0) {
                stacking.splice(index, 1);
            }
            this.workspaceMock.removeWindow(client);
            if (process.env.FUZZ_TRACE2 !== undefined) { console.log(`  closed ${client}, active ${this.workspaceMock.activeWindow}\n${this.dump()}`); }
        }

        // what KWin does that the mock does not: a desktop switch moves the activation to a window of the new desktop
        private settleActivation() {
            const active = this.workspaceMock.activeWindow as MockKwinClient | null;
            const current = this.workspaceMock.currentDesktop;
            if (active !== null && (this.closed.has(active) || active.minimized || !this.onCurrent(active))) {
                const candidates = this.liveWindows().filter(w => this.onCurrent(w) && !w.minimized && this.activatable(w));
                this.workspaceMock.activeWindow = candidates.length > 0 ? this.pick(candidates) : null;
            }
        }

        public step(): string {
            const wm = this.workspaceMock;
            const live = this.liveWindows();
            const roll = this.int(100);
            let description: string;
            if (this.gestureOpen !== null && this.chance(0.5)) {
                description = this.gestureStep();
            } else if (this.chance(0.06)) {
                description = this.gestureStep();
            } else if (this.extended && this.chance(0.15)) {
                description = this.hostileStep();
            } else if (this.extended && this.chance(0.3)) {
                description = this.extraStep();
            } else if (roll < (live.length > 24 ? 3 : 12)) {
                description = this.open();
            } else if (roll < 17) {
                const active = wm.activeWindow as MockKwinClient | null;
                if (active !== null && !this.closed.has(active)) {
                    description = "close focused";
                    this.close(active);
                } else { description = "close nothing"; }
            } else if (roll < 22) {
                if (live.length > 0) {
                    const victim = this.pick(live);
                    description = "close " + victim;
                    this.close(victim);
                } else { description = "close nothing"; }
            } else if (roll < 24) {
                const victims = live.filter(() => this.chance(0.4));
                description = `close ${victims.length} at once`;
                victims.forEach(w => this.close(w));
            } else if (roll < 32) {
                if (live.length > 0) {
                    const target = this.pick(live);
                    description = "activate " + target;
                    if (target.desktops.length > 0 && !target.desktops.includes(wm.currentDesktop) && this.chance(0.8)) {
                        wm.currentDesktop = target.desktops[0]; // KWin follows the window to its desktop
                    }
                    if (target.minimized) {
                        target.minimized = false; // KWin restores a minimized window that is activated
                    }
                    wm.activeWindow = target;
                } else { description = "activate nothing"; }
            } else if (roll < 68) {
                const name = this.pick(this.shortcuts);
                description = "shortcut " + name;
                if (process.env.FUZZ_PRE !== undefined) { console.log("PRE " + description); }
                this.qtMock.fireShortcut(name);
                // niri keeps the view when a window consumes into the column to its right, even if that column sticks out
                if (name.startsWith("grid-scroll") || name.startsWith("columns-squeeze") || name === "window-consume-or-expel-right") {
                    this.viewDetached = this.signature(); // niri's scroll actions move the view without the focus
                }
            } else if (roll < 70) {
                description = "shortcut overview";
                this.qtMock.fireShortcut("overview");
                if (this.chance(0.5)) {
                    description += " + close";
                    this.world.overviewPoll(JSON.stringify({ open: false, p: 0, events: [] }));
                }
            } else if (roll < 74) {
                if (live.length > 0) {
                    const target = this.pick(live);
                    const wantFull = !target.fullScreen;
                    description = `${target} full-screen ${wantFull}`;
                    if (!this.onCurrent(target)) { this.changedHidden.add(target); } // its frame changes while its desktop is not shown: the layout catches up when it is
                    // a window that leaves full-screen mode with a windowed frame as big as the screen (the screen shrank
                    // meanwhile) is taken for a full-screen frame, and its frame is left to KWin until the next layout
                    if (!wantFull) { this.selfResized.add(target); }
                    target.fullScreen = wantFull;
                } else { description = "full-screen nothing"; }
            } else if (roll < 77) {
                if (live.length > 0) {
                    const target = this.pick(live);
                    const v = this.chance(0.7), h = this.chance(0.7);
                    description = `${target} maximize ${v} ${h}`;
                    target.setMaximize(v, h);
                } else { description = "maximize nothing"; }
            } else if (roll < 79) {
                if (live.length > 0) {
                    const target = this.pick(live);
                    description = `${target} minimized ${!target.minimized}`;
                    target.minimized = !target.minimized;
                } else { description = "minimize nothing"; }
            } else if (roll < 82) {
                const tiled = live.filter(w => w.desktops.includes(wm.currentDesktop) && !w.minimized && !w.fullScreen);
                if (tiled.length > 0) {
                    const target = this.pick(tiled);
                    const dx = this.int(200) - 100, dy = this.int(200) - 100;
                    if (this.chance(0.5)) {
                        description = `user resizes ${target} by ${dx},${dy}`;
                        wm.resizeWindow(target, this.chance(0.5), this.chance(0.5), this.chance(0.5), new MockQmlSize(dx, dy), new MockQmlSize(dx, 0));
                    } else {
                        description = `user drags ${target} by ${dx * 4},${dy * 4}`;
                        wm.moveWindow(target, new MockQmlPoint(dx * 4, dy * 4), new MockQmlPoint(dx, dy));
                    }
                } else { description = "user moves nothing"; }
            } else if (roll < 84) {
                const desktop = this.pick(wm.desktops);
                description = "KWin switches to " + desktop.name;
                wm.currentDesktop = desktop;
            } else if (roll < 92) {
                const size = this.chance(0.5) ? this.fullScreenSize : { width: 400 + this.int(1500), height: 300 + this.int(900) };
                description = `screen ${size.width}x${size.height}`;
                screen = new MockQmlRect(0, 0, size.width, size.height);
                if (this.twoOutputs && this.chance(0.4)) {
                    description = this.secondOutput ? "unplug the second output" : "plug in the second output";
                    this.toggleSecondOutput();
                } else if (this.twoOutputs) {
                    wm.outputRects.set("DP-1", screen);
                    if (this.secondOutput) {
                        wm.outputRects.set("DP-2", new MockQmlRect(screen.width, 0, size.width, size.height));
                    }
                }
                wm.virtualScreenSizeChanged.fire();
            } else if (roll < 94) {
                this.config = Object.assign({}, this.config);
                if (this.chance(0.3)) {
                    this.config.dynamicDesktops = !this.config.dynamicDesktops;
                }
                if (this.extended && this.chance(0.6)) {
                    // the settings page changed something that shapes the layout
                    const config: any = this.config;
                    const changes = [
                        () => { const modes = ["scrollingLazy", "scrollingCentered", "scrollingGrouped", "scrollingOnOverflow"]; const mode = this.pick(modes); modes.forEach(name => config[name] = name === mode); },
                        () => config.tileMaximized = !config.tileMaximized,
                        () => config.tileFullScreen = !config.tileFullScreen,
                        () => config.hideTitlebars = !config.hideTitlebars,
                        () => config.centerGridWhenFits = !config.centerGridWhenFits,
                        () => config.alwaysCenterSingleColumn = !config.alwaysCenterSingleColumn,
                        () => config.gapsInnerHorizontal = this.pick([0, 4, 8, 16]),
                        () => config.gapsInnerVertical = this.pick([0, 4, 8, 16]),
                        () => config.gapsOuterTop = this.pick([0, 8, 24]),
                        () => config.gapsOuterBottom = this.pick([0, 8, 24]),
                        () => config.gapsOuterLeft = this.pick([0, 8, 32]),
                        () => config.defaultColumnWidth = this.pick(["", "50%", "400px", "0.8"]),
                        () => config.presetWidths = this.pick(["50%, 100%", "33.333%, 50%, 66.667%", "300px, 600px"]),
                        () => config.skipSwitcher = !config.skipSwitcher,
                        () => config.focusFollowsMouse = !config.focusFollowsMouse,
                        () => config.cursorFollowsFocus = !config.cursorFollowsFocus,
                        () => config.windowRules = this.pick(["[]", JSON.stringify([{ isFocused: false, opacity: 0.9 }]), JSON.stringify([{ isFloating: true, shadow: { enabled: true } }, { isUrgent: true, focusRing: { activeColor: "#ff0000" } }])]),
                    ];
                    for (let i = 0; i < 1 + this.int(3); i++) { this.pick(changes)(); }
                }
                description = "reload, dynamic desktops " + this.config.dynamicDesktops;
                const json = JSON.stringify(this.world.captureLayout());
                this.world.destroy();
                this.gestureOpen = null;
                this.world = new World(this.config, null, Klass.parseState(json));
            } else {
                description = "pointer";
            }
            if (description === "pointer" || this.chance(0.15)) {
                const area = screen;
                const targets = this.liveWindows();
                const onWindow = targets.length > 0 && this.chance(0.7);
                const frame = onWindow ? this.pick(targets).getActualFrameGeometry() : area;
                wm.cursorPos = new MockQmlPoint(frame.x + this.int(Math.max(1, frame.width)), frame.y + this.int(Math.max(1, frame.height)));
                description += " + pointer";
                wm.cursorPosChanged.fire();
            }
            // windows that asked to be closed (the shortcut) are gone a moment later
            while (this.pendingClose.length > 0) {
                const client = this.pendingClose.shift()!;
                description += " (closed " + client + ")";
                this.close(client);
            }
            this.settleActivation();
            // a window that was closed and may come back (X11 apps that re-map) holds its slot for 300 ms, with the view
            // where it was and the focus where KWin put it; the timer is not run by the mock when the slot is made inside
            // a signal, so the fuzzer lets the hold end before it checks
            this.world.do((cm) => {
                if (cm.hasClosedSlot() && this.chance(0.85)) {
                    description += " + slot hold ends";
                    cm.expireClosedSlot();
                }
            });
            this.answerStubborn();
            this.settleActivation();
            return description;
        }


        // on the current desktop (a window on all desktops included) and activity
        private onCurrent(w: MockKwinClient) {
            const wm = this.workspaceMock;
            return (w.desktops.length === 0 || w.desktops.includes(wm.currentDesktop)) &&
                (w.activities.length === 0 || w.activities.includes(wm.currentActivity));
        }

        // KWin never picks a dock, a popup or a splash screen for the focus
        private activatable(w: MockKwinClient) {
            return !w.dock && !w.popupWindow && w.normalWindow || w.dialog;
        }

        private addWindow(client: MockKwinClient, activate: boolean) {
            client.caption = "X" + (this.extraCounter++);
            client.closeWindow = () => { this.pendingClose.push(client); };
            this.workspaceMock.stackingOrder.push(client);
            if (activate) {
                this.workspaceMock.createWindows(client);
            } else {
                this.workspaceMock.windows.push(client);
                this.workspaceMock.windowAdded.fire(client);
            }
        }

        private randomFrame() {
            return new MockQmlRect(this.int(300), this.int(300), 60 + this.int(700), 60 + this.int(500));
        }

        // a touchpad swipe that may stay open across other operations (fingers still down), end, get cancelled or be lost
        private gestureOpen: { id: number, action: string, t: number } | null = null;
        private gestureId = 1;

        private gestureStep(): string {
            const world = this.world;
            const realNow = Date.now;
            let t = realNow();
            const send = (action: string, events: number[][], end: boolean, cancel = false) => {
                const phase = "h";
                world.gestureRaw(JSON.stringify({ id: this.gestureOpen!.id, phase: phase, end: end, ev: events, a: action, c: cancel }));
            };
            const events = (action: string): number[][] => {
                const n = 1 + this.int(5);
                const out: number[][] = [];
                for (let i = 0; i < n; i++) {
                    t += 8;
                    out.push(action === "w" ? [t, this.int(120) - 60, this.int(120) - 60] : [t, this.int(160) - 80]);
                }
                return out;
            };
            Date.now = () => t;
            setSwipeVisualForTests(this.chance(0.5));
            try {
                if (this.gestureOpen === null) {
                    const action = this.pick(["s", "s", "s", "w"]);
                    this.gestureOpen = { id: this.gestureId++, action: action, t: t };
                    send(action, events(action), false);
                    return "swipe " + action + " begins";
                }
                const open = this.gestureOpen;
                const roll = this.int(10);
                if (roll < 4) {
                    send(open.action, events(open.action), false);
                    return "swipe " + open.action + " goes on";
                } else if (roll < 8) {
                    const cancel = this.chance(0.3);
                    send(open.action, open.action === "w" ? [] : [[t + 8, 0]], true, cancel);
                    this.gestureOpen = null;
                    // the settle runs out
                    for (let i = 0; i < 40 && world.isScrollBusy(); i++) {
                        t += 16;
                        (world as any).gestureAnimationTimer.triggered.fire();
                    }
                    return "swipe " + open.action + " ends" + (cancel ? " cancelled" : "");
                } else if (roll < 9) {
                    for (let i = 0; i < 3; i++) {
                        t += 16;
                        (world as any).gestureAnimationTimer.triggered.fire();
                    }
                    return "swipe settle ticks";
                } else {
                    this.gestureOpen = null;
                    world.gestureRawLost();
                    return "swipe lost";
                }
            } finally {
                Date.now = realNow;
                setSwipeVisualForTests(true);
            }
        }

        // clients that fight the layout: they change their own size, limits, class and state behind Klass's back
        private hostileStep(): string {
            const wm = this.workspaceMock;
            const live = this.liveWindows();
            const target = live.length > 0 ? this.pick(live) : null;
            const roll = this.int(100);
            if (target === null) { return "hostile nothing"; }
            if (!this.onCurrent(target)) { this.changedHidden.add(target); }
            if (roll < 12) {
                // min = max: the window turns into a fixed-size one (a game that locks its resolution)
                const frame = target.getRealFrameGeometry();
                const width = Math.max(60, Math.round(frame.width)), height = Math.max(60, Math.round(frame.height));
                target.minSize = new MockQmlSize(width, height);
                target.maxSize = new MockQmlSize(width, height);
                this.selfResized.add(target);
                return `${target} is fixed at ${width}x${height}`;
            } else if (roll < 20) {
                // limits that move: an app that raises its minimum or lowers its maximum later
                const min = this.pick([0, 100, 300, 600]);
                const max = this.pick([200, 500, 1000, 9999]);
                target.minSize = new MockQmlSize(min, min);
                target.maxSize = new MockQmlSize(Math.max(min, max), Math.max(min, max));
                this.selfResized.add(target);
                return `${target} limits ${min}..${max}`;
            } else if (roll < 30) {
                // an aspect ratio: the height is not up to Klass (scrcpy, wine, mpv)
                target.stubbornHeight = this.pick([null, 150, 300, 450, 700]);
                this.selfResized.add(target);
                return `${target} keeps height ${target.stubbornHeight}`;
            } else if (roll < 42) {
                // moves itself somewhere after Klass placed it
                const x = this.int(screen.width * 2) - 200, y = this.int(screen.height) - 100;
                this.selfResized.add(target);
                target.moveByApp(x, y);
                return `${target} moves itself to ${x},${y}`;
            } else if (roll < 54) {
                // flips full-screen or maximized state several times in a row
                const n = 2 + this.int(5);
                this.selfResized.add(target);
                for (let i = 0; i < n; i++) {
                    if (this.chance(0.6)) { target.fullScreen = !target.fullScreen; } else { target.setMaximize(this.chance(0.5), this.chance(0.5)); }
                }
                return `${target} flips state ${n} times`;
            } else if (roll < 62) {
                target.resourceClass = this.pick(["steam_app_1", "wine", "chromium", "app", "org.kde.dolphin", "explorer.exe"]);
                target.resourceName = target.resourceClass;
                target.x11 = this.chance(0.7);
                target.windowClassChanged.fire();
                target.captionChanged.fire();
                return `${target} class ${target.resourceClass}`;
            } else if (roll < 70) {
                // a window that becomes a transient of another one (or stops being one) after it was tiled
                const other = this.pick(live);
                if (other === target || target.transientFor === other) { return "no transient"; }
                if (this.chance(0.3) || other.transientFor === target) {
                    target.transientFor = null;
                    target.transient = false;
                } else {
                    target.transientFor = other;
                    target.transient = true;
                }
                target.captionChanged.fire();
                target.windowClassChanged.fire();
                return `${target} transient for ${target.transientFor}`;
            } else if (roll < 78) {
                // refuses every size change, or answers in two steps
                this.selfResized.add(target);
                if (this.chance(0.5)) { target.refusesSize = !target.refusesSize; } else { target.twoStep = !target.twoStep; }
                return `${target} refuses ${target.refusesSize} twostep ${target.twoStep}`;
            } else if (roll < 88) {
                if (target.transientFor !== null) { return "no drag for a dialog"; } // the overview only lists tiled windows, never a dialog
                // the overview is open and a window is dragged, then the dragged window or its desktop is gone
                this.world.overviewPoll(JSON.stringify({ open: true, p: 1, events: [{ t: "dragstart", w: String(target.internalId) }] }));
                this.overviewDragged = target;
                if (this.chance(0.5)) {
                    this.close(target);
                    return `${target} closes during an overview drag`;
                }
                return `${target} dragged in the overview`;
            } else {
                // the end of an overview drag: a drop on some desktop and column, or the end without one
                const dragged = this.overviewDragged;
                this.overviewDragged = null;
                const events: object[] = [];
                if (dragged !== null && this.chance(0.6)) {
                    events.push({ t: "drop", w: String(dragged.internalId), d: this.pick(wm.desktops).id, c: this.int(6), i: this.int(3) });
                } else if (this.chance(0.3)) {
                    events.push({ t: "dropf", w: String(target.internalId), d: this.pick(wm.desktops).id, x: this.int(800), y: this.int(500) });
                }
                events.push({ t: "dragend" });
                this.world.overviewPoll(JSON.stringify({ open: this.chance(0.5), p: 1, events: events }));
                return "overview drag ends";
            }
        }
        private overviewDragged: MockKwinClient | null = null;

        // the clients that keep their own height answer once after every step
        private answerStubborn() {
            for (const w of this.liveWindows()) {
                if (w.stubbornHeight !== null) { w.answerStubborn(); }
            }
        }

        private extraStep(): string {
            const wm = this.workspaceMock;
            const live = this.liveWindows();
            const some = () => live.length > 0 ? this.pick(live) : null;
            const roll = this.int(100);
            if (roll < 8) {
                // an app that opens many windows at once
                const n = 3 + this.int(8);
                for (let i = 0; i < n; i++) {
                    const client = new MockKwinClient(this.randomFrame());
                    this.addWindow(client, this.chance(0.6));
                }
                return `burst of ${n}`;
            } else if (roll < 24) {
                const parent = some();
                const kind = this.pick(["dialog", "modal dialog", "splash", "popup", "dock", "skip-taskbar", "pip", "fixed", "notification", "all-desktops", "transient", "slow", "twostep", "heightstep", "keepsvisible"]);
                const client = new MockKwinClient(this.randomFrame(), ["dialog", "modal dialog", "transient"].includes(kind) ? parent : null);
                let activate = true;
                switch (kind) {
                case "dialog": client.dialog = true; client.normalWindow = false; break;
                case "modal dialog": client.dialog = true; client.normalWindow = false; client.modal = true; break;
                case "splash": client.normalWindow = false; activate = this.chance(0.3); break;
                case "popup": client.popupWindow = true; client.normalWindow = false; activate = false; break;
                case "dock": client.dock = true; client.normalWindow = false; activate = false; break;
                case "skip-taskbar": client.skipTaskbar = true; break;
                case "pip": client.skipTaskbar = true; client.keepAbove = true; client.desktops = []; client.resizeWindowTo(320, 180); break;
                case "fixed": client.fixedSize = true; client.resizeWindowTo(300, 200); client.minSize = new MockQmlSize(300, 200); client.maxSize = new MockQmlSize(300, 200); break;
                case "notification": client.notification = true; client.normalWindow = false; activate = false; break;
                case "all-desktops": client.desktops = []; break;
                case "slow": client.slowClient = true; break;
                case "twostep": client.twoStep = true; break;
                case "heightstep": client.heightStep = 20; break;
                case "keepsvisible": client.keepsVisible = true; break;
                }
                this.addWindow(client, activate);
                return `open ${kind}` + (parent !== null && client.transient ? " for " + parent : "");
            } else if (roll < 30) {
                const target = some();
                if (target === null) { return "app resizes nothing"; }
                const width = 50 + this.int(900), height = 50 + this.int(700);
                if (!this.onCurrent(target)) { this.changedHidden.add(target); }
                this.selfResized.add(target);
                target.resizeWindowTo(width, height);
                return `${target} resizes itself to ${width}x${height}`;
            } else if (roll < 34) {
                const slow = live.filter(w => w.slowClient);
                slow.forEach(w => w.commitRequestedGeometry());
                return `${slow.length} slow clients commit`;
            } else if (roll < 40) {
                const target = some();
                if (target === null) { return "flag nothing"; }
                const flag = this.pick(["keepAbove", "keepBelow", "skipTaskbar", "demandsAttention", "noBorder"]);
                const value = !(target as any)[flag];
                (target as any)[flag] = value;
                return `${target} ${flag} ${value}`;
            } else if (roll < 48) {
                const target = some();
                if (target === null) { return "move nothing"; }
                const choice = this.int(4);
                if (choice === 0) {
                    target.desktops = [];
                    return `${target} on all desktops`;
                } else if (choice === 1 && wm.desktops.length > 1) {
                    const two = [this.pick(wm.desktops), this.pick(wm.desktops)];
                    target.desktops = [...new Set(two)];
                    return `${target} on ${target.desktops.length} desktops`;
                } else {
                    const desktop = this.pick(wm.desktops);
                    target.desktops = [desktop];
                    return `${target} sent to ${desktop.name}`;
                }
            } else if (roll < 56) {
                const choice = this.int(3);
                if (choice === 0 && wm.desktops.length < 7) {
                    const position = this.int(wm.desktops.length + 1);
                    wm.createDesktop(position, "New " + (this.extraCounter++));
                    return `desktop created at ${position}`;
                } else if (choice === 1 && wm.desktops.length > 1) {
                    const desktop = this.pick(wm.desktops);
                    wm.removeDesktop(desktop);
                    return `desktop ${desktop.name} removed`;
                } else {
                    const desktop = this.pick(wm.desktops);
                    desktop.name = "Renamed " + (this.extraCounter++);
                    wm.desktopsChanged.fire();
                    return `desktop renamed to ${desktop.name}`;
                }
            } else if (roll < 62) {
                const choice = this.int(3);
                if (choice === 0 && wm.activities.length < 3) {
                    wm.activities.push("activity-" + (this.extraCounter++));
                    wm.activitiesChanged.fire();
                    return "activity added";
                } else if (choice === 1 && wm.activities.length > 1) {
                    const gone = this.pick(wm.activities);
                    wm.activities.splice(wm.activities.indexOf(gone), 1);
                    const windowsFirst = this.chance(0.5);
                    const fixWindows = () => {
                        for (const w of [...wm.windows]) {
                            if (w.activities.includes(gone)) {
                                w.activities = w.activities.filter(a => a !== gone);
                                if (w.activities.length === 0) { w.activities = [wm.activities[0]]; }
                                w.activitiesChanged.fire();
                            }
                        }
                    };
                    if (windowsFirst) { fixWindows(); }
                    if (wm.currentActivity === gone) {
                        wm.currentActivity = wm.activities[0];
                        wm.currentActivityChanged.fire();
                    }
                    wm.activitiesChanged.fire();
                    if (!windowsFirst) { fixWindows(); }
                    return `activity ${gone} removed`;
                } else {
                    const next = this.pick(wm.activities);
                    wm.currentActivity = next;
                    wm.currentActivityChanged.fire();
                    return `activity switched to ${next}`;
                }
            } else if (roll < 66) {
                const target = some();
                if (target === null || wm.activities.length < 2) { return "activity nothing"; }
                const activities = this.chance(0.3) ? [] : [this.pick(wm.activities)];
                target.activities = activities;
                target.activitiesChanged.fire();
                return `${target} on activities ${activities}`;
            } else if (roll < 74) {
                wm.panelLeft = this.pick([0, 0, 24, 48, 100]);
                if (this.chance(0.7)) { wm.virtualScreenSizeChanged.fire(); }
                return `panel ${wm.panelLeft}`;
            } else if (roll < 80) {
                // rotation: width and height swap
                screen = new MockQmlRect(0, 0, screen.height, screen.width);
                wm.outputRects.set("DP-1", screen);
                if (this.twoOutputs && this.secondOutput) {
                    wm.outputRects.set("DP-2", new MockQmlRect(screen.width, 0, screen.width, screen.height));
                }
                wm.virtualScreenSizeChanged.fire();
                return `rotated to ${screen.width}x${screen.height}`;
            } else if (roll < 86) {
                const target = some();
                if (target === null || !this.twoOutputs || !this.secondOutput) { return "move to output nothing"; }
                const rect = wm.getOutputRect(this.pick(wm.screens));
                if (!this.onCurrent(target)) { this.changedHidden.add(target); }
                target.moveByApp(rect.x + this.int(100), rect.y + this.int(100));
                return `${target} moved to output at ${rect.x}`;
            } else if (roll < 92) {
                const target = some();
                if (target === null) { return "escape nothing"; }
                target.hidden = !target.hidden;
                return `${target} hidden ${target.hidden}`;
            } else {
                const target = some();
                if (target === null) { return "caption nothing"; }
                target.caption = target.caption + "'";
                target.captionChanged.fire();
                target.windowClassChanged.fire();
                return `${target} caption changed`;
            }
        }

        // KWin squeezes the windows of an unplugged output into the others
        private toggleSecondOutput() {
            const wm = this.workspaceMock;
            if (this.secondOutput) {
                const rect = wm.removeOutput("DP-2")!;
                for (const client of wm.windows) {
                    const frame = client.getFrameGeometryCopy();
                    if (frame.x >= rect.x - 1) {
                        client.frameGeometry = new MockQmlRect(Math.max(0, frame.x - rect.x), frame.y, frame.width, frame.height);
                    }
                }
            } else {
                wm.addOutput("DP-2", new MockQmlRect(screen.width, 0, screen.width, screen.height));
            }
            wm.outputRects.set("DP-1", screen);
            this.secondOutput = !this.secondOutput;
            wm.screensChanged.fire();
        }

        // for a failure: the columns of the current desktop
        public dump() {
            let text = "";
            this.world.do((cm, dm) => {
                text += `active ${this.workspaceMock.activeWindow}; current ${this.workspaceMock.desktops.indexOf(this.workspaceMock.currentDesktop) + 1}/${this.workspaceMock.desktops.length}; windows: ` + this.liveWindows().map(w =>
                    `${w.caption}@${w.desktops.map(d => this.workspaceMock.desktops.indexOf(d) + 1)}${cm.findTiledWindow(w) === null ? (cm.isFloating(w) ? " floating" : " untiled") : ""}${w.minimized ? " min" : ""}`).join(", ") + "\n";
                for (const [key, desktop] of dm.getKeyedDesktops()) {
                    if (desktop !== dm.getCurrentDesktop() && desktop.grid.getColumns().length === 0) { continue; }
                    text += `${desktop === dm.getCurrentDesktop() ? "CURRENT " : ""}${key} scroll ${desktop.getScrollX()} area ${desktop.tilingArea.x},${desktop.tilingArea.width}\n`;
                    for (const column of desktop.grid.getColumns()) {
                        text += `    [${column.getLeft()}, ${column.getRight()}] ${column.getWindows().map(w => (w.client.kwinClient as MockKwinClient).caption + `[real ${Math.round((w.client.kwinClient as MockKwinClient).getRealFrameGeometry().x)}]` + `(${Math.round((w.client.kwinClient as MockKwinClient).getActualFrameGeometry().x)},${Math.round((w.client.kwinClient as MockKwinClient).getActualFrameGeometry().width)} pref ${Math.round(w.client.preferredWidth)} y${Math.round((w.client.kwinClient as MockKwinClient).getActualFrameGeometry().y)} h${Math.round((w.client.kwinClient as MockKwinClient).getActualFrameGeometry().height)})` + (w.client.kwinClient === this.workspaceMock.activeWindow ? "*" : "") + (w.client.kwinClient.fullScreen ? "F" : "") + (w.client.getMaximizedMode() === MaximizedMode.Maximized ? "M" : "")).join(" ")}\n`;
                    }
                }
            });
            return text;
        }

        // known and left alone: a window that is as big as the screen after the screen shrank (it left full-screen mode with
        // its old windowed size) looks like full-screen geometry to Klass, which then leaves its frame to KWin
        private coversScreen(client: MockKwinClient) {
            const frame = client.getRealFrameGeometry();
            return frame.width >= screen.width && frame.height >= screen.height;
        }

        // a window that resized itself and keeps a width other than its column's
        private refuses(client: MockKwinClient, column: Column) {
            return this.selfResized.has(client) && Math.abs(client.getActualFrameGeometry().width - column.getWidth()) > 2;
        }

        public checkInvariants() {
            const wm = this.workspaceMock;
            const fail = (message: string): never => { throw new FuzzFailure(message); };
            const tiledIn = new Map<KwinClient, Window[]>();
            let desktopManager!: DesktopManager;
            let clientManager!: ClientManager;
            this.world.do((cm, dm) => { clientManager = cm; desktopManager = dm; });
            const currentDesktop = desktopManager.getCurrentDesktop();
            for (const c of [...this.changedHidden]) {
                if (this.closed.has(c) || this.onCurrent(c)) { this.changedHidden.delete(c); }
            }

            for (const [key, desktop] of desktopManager.getKeyedDesktops()) {
                for (const column of desktop.grid.getColumns()) {
                    if (column.isEmpty()) {
                        fail(`an empty column on ${key}`);
                    }
                    if (column.grid !== desktop.grid) {
                        fail("a column that belongs to another grid");
                    }
                    for (const window of column.getWindows()) {
                        const kwinClient = window.client.kwinClient;
                        if (window.column !== column) {
                            fail(`${kwinClient} is in a column that is not its own`);
                        }
                        if (this.closed.has(kwinClient as MockKwinClient)) {
                            fail(`the closed window ${kwinClient} is still in a column on ${key}`);
                        }
                        if (!kwinClient.desktops.includes(desktop.kwinDesktop)) {
                            fail(`${kwinClient} is in the grid of ${key} but lives on ${kwinClient.desktops.map(d => d.name)}`);
                        }
                        tiledIn.set(kwinClient, [...(tiledIn.get(kwinClient) ?? []), window]);
                    }
                }
            }
            for (const [key, desktop] of desktopManager.getKeyedDesktops()) {
                for (const column of desktop.grid.getColumns()) {
                    const clients = column.getWindows().map(window => window.client.kwinClient as MockKwinClient);
                    if (column.isTabbed() || clients.some(c => c.refusesSize || c.stubbornHeight !== null || c.fullScreen || c.maximizedHorizontally || c.maximizedVertically || c.minimized || c.slowClient || this.coversScreen(c) || this.changedHidden.has(c) || this.refuses(c, column))) {
                        continue;
                    }
                    const frames = clients.map(c => c.getActualFrameGeometry());
                    for (let i = 1; i < frames.length; i++) {
                        if (Math.abs(frames[i].x - frames[0].x) > 2 || Math.abs(frames[i].width - frames[0].width) > 2) {
                            fail(`the windows of one column on ${key} are not aligned: ${clients.map((c, j) => `${c} x=${frames[j].x} w=${frames[j].width}`)}`);
                        }
                        if (frames[i].y < frames[i - 1].y + frames[i - 1].height - 2) {
                            fail(`windows of one column on ${key} overlap: ${clients.map((c, j) => `${c} y=${frames[j].y} h=${frames[j].height}`)}`);
                        }
                    }
                }
            }
            for (const [key, desktop] of desktopManager.getKeyedDesktops()) {
                // the columns keep their order from left to right and do not overlap
                let previous: { right: number, name: string } | null = null;
                for (const column of desktop.grid.getColumns()) {
                    if (desktop.grid.isPinned(column)) {
                        // the pinned column is outside the strip, the others scroll under it
                        previous = null;
                        continue;
                    }
                    const clients = column.getWindows().map(window => window.client.kwinClient as MockKwinClient);
                    if (clients.some(c => c.fullScreen || c.maximizedHorizontally || c.maximizedVertically || c.minimized || c.slowClient || this.coversScreen(c) || this.changedHidden.has(c) || this.refuses(c, column))) {
                        previous = null;
                        continue;
                    }
                    // a parked column is moved sideways to stay below its own output: its place in the strip counts
                    const actual = clients[0].getActualFrameGeometry();
                    const frame = { x: (Workspace as MockWorkspace).placeInStrip(actual).x, width: actual.width };
                    if (previous !== null && frame.x < previous.right - 2) {
                        fail(`on ${key} ${clients[0]} (x=${frame.x}) overlaps the column on its left (${previous.name} ends at ${previous.right})`);
                    }
                    previous = { right: frame.x + frame.width, name: String(clients[0]) };
                }
            }
            for (const [kwinClient, windows] of tiledIn) {
                if (windows.length !== 1) {
                    fail(`${kwinClient} is in ${windows.length} columns`);
                }
                if (clientManager.findTiledWindow(kwinClient) !== windows[0]) {
                    fail(`${kwinClient} is in a column but its state is not tiled`);
                }
            }
            for (const client of wm.windows) {
                const tiled = clientManager.findTiledWindow(client);
                if (this.closed.has(client)) {
                    if (clientManager.hasClient(client)) {
                        fail(`the closed window ${client} is still known`);
                    }
                    continue;
                }
                if (tiled !== null && !tiledIn.has(tiled.client.kwinClient)) {
                    fail(`${client} is tiled but in no column`);
                }
                const frame = client.getActualFrameGeometry();
                for (const value of [frame.x, frame.y, frame.width, frame.height]) {
                    if (typeof value !== "number" || !isFinite(value)) {
                        fail(`${client} has a frame that is not finite: ${frame.x} ${frame.y} ${frame.width} ${frame.height}`);
                    }
                }
                if (tiled !== null && (frame.width < 0 || frame.height < 0)) {
                    fail(`${client} is tiled with a negative size ${frame.width}x${frame.height}`);
                }
            }

            // what Klass tells the effect is dropped with the window
            const liveIds = new Set(wm.windows.map(w => String(w.internalId)));
            const stale: [string, Iterable<string>][] = [
                ["decorations", windowDecorations.keys()], ["urgent", urgentWindows], ["floating", floatingWindows], ["visual", visualPositions.keys()],
                ["parked", parkedPositions.keys()], ["outputs", windowOutputs.keys()], ["opacities", windowOpacities.keys()],
            ];
            for (const [name, ids] of stale) {
                for (const id of ids) {
                    if (!liveIds.has(id)) {
                        fail(`the ${name} of a window that is gone is still kept (${id})`);
                    }
                }
            }

            const active = wm.activeWindow as MockKwinClient | null;
            if (active !== null) {
                if (this.closed.has(active)) {
                    fail(`the active window ${active} is closed`);
                }
                if (active.minimized) {
                    fail(`the active window ${active} is minimized`);
                }
                if (!this.onCurrent(active)) {
                    fail(`the active window ${active} is not on the current desktop`);
                }
                const tiled = clientManager.findTiledWindow(active);
                if (tiled !== null && currentDesktop !== undefined && tiled.column.grid === currentDesktop.grid
                    && this.viewDetached !== this.signature() && this.gestureOpen === null && !this.world.isScrollBusy() && !active.minimized && !active.fullScreen && !active.maximizedHorizontally && !overviewActive()) {
                    const column = tiled.column;
                    const range = currentDesktop.getCurrentVisibleRange();
                    // a column with a full-screen or maximized window reaches past its edges by the margins, which are
                    // not content
                    const slack = column.getOverflow().reduce((a, b) => a + b, 0);
                    // a pinned column sits beside the strip, always on screen
                    if (!currentDesktop.grid.isPinned(column) && column.getWidth() <= range.getWidth() && (column.getLeft() < range.getLeft() - slack || column.getRight() > range.getRight() + slack)) {
                        fail(`the focused column of ${active} as ${tiled.client.kwinClient} (${column.getWindows().map(w => w.client.kwinClient)}) [${column.getLeft()}, ${column.getRight()}] is outside the view [${range.getLeft()}, ${range.getRight()}] (Klass thinks the focus is on ${currentDesktop.grid.getLastFocusedColumn()?.getWindows().map(w => w.client.kwinClient)})`);
                    }
                }
            }

            if (this.config.dynamicDesktops) {
                const desktops = wm.desktops;
                const last = desktops[desktops.length - 1];
                // what keeps a desktop alive: a window, a dialog, a name given by the user (windows on all desktops do not count)
                const occupied = (desktop: KwinDesktop) => clientManager.isDesktopOccupied(desktop) || this.world.dynamicDesktops.isNamed(desktop) ||
                    wm.windows.some(w => (w.normalWindow || w.dialog) && !w.desktopWindow && !w.dock && w.desktops.includes(desktop));
                if (occupied(last) && !this.world.dynamicDesktops.isNamed(last)) {
                    fail("the last desktop is not empty");
                }
                for (const desktop of desktops.slice(0, -1)) {
                    if (desktop !== wm.currentDesktop && !occupied(desktop)) {
                        fail(`the empty desktop ${desktop.name} (number ${desktops.indexOf(desktop) + 1} of ${desktops.length}, current ${desktops.indexOf(wm.currentDesktop) + 1}) is in the middle`);
                    }
                }
            }
        }
    }

    function runSeed(seed: number, steps: number) {
        const original = Math.random;
        const originalScreen = screen;
        const originalNow = Date.now;
        Math.random = mulberry32(seed);
        MockWorkspace.pressClock = 0; // so that a single seed replays like it ran in the series
        // a clock of its own: Klass's rate limits and "the screen is settling" windows depend on the time between events
        let clock = 1.7e12;
        Date.now = () => clock;
        let run: FuzzRun | null = null;
        let step = -1;
        let last = "setup";
        try {
            const dynamic = seed % 2 === 1;
            const ffm = seed % 3 === 0;
            if (process.env.FUZZ_LEAKS !== undefined) { console.log(`SEED ${seed}`); }
            run = new FuzzRun(seed, dynamic, ffm);
            for (step = 0; step < steps; step++) {
                last = "?";
                const r = Math.random();
                // a person is not quicker than the 200 ms in which Klass treats a focus change as KWin's pick of a
                // closing window
                clock += r < 0.7 ? 300 : r < 0.95 ? 700 : 5000;
                if (process.env.FUZZ_LEAKS !== undefined) { console.log(`STEP ${step}`); }
                const desktopBefore = run.workspaceMock.currentDesktop;
                last = run.step();
                // niri: closing windows never moves the view to another workspace, and the active one is never removed
                if (/^close/.test(last) && !/shortcut/.test(last) && run.workspaceMock.currentDesktop !== desktopBefore) {
                    throw new FuzzFailure(`closing windows switched the desktop from ${desktopBefore.name} to ${run.workspaceMock.currentDesktop.name}`);
                }
                run.log.push(last);
                if (process.env.FUZZ_TRACE !== undefined) { console.log(`${step}: ${last}\n${run.dump()}`); }
                run.checkInvariants();
            }
        } catch (error: any) {
            const recent = run === null ? [] : run.log.slice(process.env.FUZZ_ALL !== undefined ? 0 : -8);
            if (process.env.FUZZ_DUMP !== undefined && run !== null) {
                console.log(run.dump());
                run.world.do((cm, dm) => { for (const desktop of dm.getAllDesktops()) { desktop.forceArrange(); } });
                console.log("after a forced arrange:\n" + run.dump());
            }
            throw new Error(`fuzz: seed ${seed} step ${step} (${last}): ${error?.message ?? error}\n  last steps: ${recent.join(" | ")}\n${error instanceof FuzzFailure ? "" : error?.stack ?? ""}`);
        } finally {
            Math.random = original;
            Date.now = originalNow;
            // the windows are taken away while the screen of the run is still there (the mock needs it)
            try { run?.destroy(); } catch (e) { /* the failure above is the one to report */ }
            screen = originalScreen;
            if (process.env.FUZZ_LEAKS !== undefined && seed % 20 === 0) {
                console.log(`LEAKS seed ${seed}: decorations ${windowDecorations.size} urgent ${urgentWindows.size} floating ${floatingWindows.size} visual ${visualPositions.size} parked ${parkedPositions.size} outputs ${windowOutputs.size} opacities ${windowOpacities.size} tabInd ${tabIndicatorsByDesktop.size} heap ${Math.round((process as any).memoryUsage().heapUsed / 1e6)} MB`);
            }
        }
    }

    tests.register("Fuzz: random operations keep the layout consistent", 1, () => {
        const seeds = env("FUZZ_SEEDS", 30);
        const steps = env("FUZZ_STEPS", 300);
        const only = process.env.FUZZ_ONLY;
        if (only !== undefined && only !== "") {
            withoutKlassLog(() => runSeed(Number(only), steps));
            return;
        }
        for (let seed = env("FUZZ_FROM", 1); seed <= seeds; seed++) {
            withoutKlassLog(() => runSeed(seed, steps));
        }
        console.log(`fuzz: ${seeds} seeds x ${steps} steps passed`);
    });
}
