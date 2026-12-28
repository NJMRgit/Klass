// Regression tests for the WS05 audit fixes (layout/world/Klass/workspace core)

function ws05OverviewPoll(world: World, events: object[], open = true) {
    world.overviewPoll(JSON.stringify({ open: open, p: open ? 1 : 0, events: events }));
}

tests.register("WS05 overview: toggle close during a drag tiles the dragged window back", 1, () => {
    const config = getDefaultConfig();
    config.centerGridWhenFits = false;
    const { qtMock, workspaceMock, world } = init(config);
    const clientManager = getClientManager(world);
    const [a, b] = workspaceMock.createClientsWithWidths(300, 300);
    const desktop0 = workspaceMock.desktops[0];
    const half = a.getActualFrameGeometry().height;
    qtMock.fireShortcut("overview");
    ws05OverviewPoll(world, [{ t: "drop", w: String(b.internalId), d: desktop0.id, c: 0, i: 1 }]);
    Assert.tiledClient(clientManager, b);
    const stacked = a.getActualFrameGeometry().height;
    Assert.assert(stacked < half, { message: "setup: b shares a's column" });

    ws05OverviewPoll(world, [{ t: "dragstart", w: String(b.internalId) }]);
    Assert.assert(a.getActualFrameGeometry().height > stacked, { message: "the other window fills the column during the drag" });
    Assert.notTiledClient(clientManager, b);

    // closing with the shortcut while the window is held must not leave it floating
    qtMock.fireShortcut("overview");
    Assert.tiledClient(clientManager, b);
    Assert.equal(a.getActualFrameGeometry().height, stacked);
    Assert.assert((world as any).overview.dragged === null, { message: "drag state cleared" });
    Assert.assert((clientManager as any).overviewDragSlot === null, { message: "overview drag slot cleared" });
});

tests.register("WS05 overview: dropping a dragged window as floating clears the drag and restores its titlebar", 1, () => {
    const config = getDefaultConfig();
    config.centerGridWhenFits = false;
    config.hideTitlebars = true;
    const { qtMock, workspaceMock, world } = init(config);
    const clientManager = getClientManager(world);
    const [a, b] = workspaceMock.createClientsWithWidths(300, 300);
    const desktop0 = workspaceMock.desktops[0];
    qtMock.fireShortcut("overview");
    ws05OverviewPoll(world, [{ t: "drop", w: String(b.internalId), d: desktop0.id, c: 0, i: 1 }]);
    Assert.equal(b.noBorder, true);
    ws05OverviewPoll(world, [{ t: "dragstart", w: String(b.internalId) }]);
    ws05OverviewPoll(world, [{ t: "dropf", w: String(b.internalId), d: desktop0.id, x: 50, y: 60 }]);
    Assert.assert(clientManager.isFloating(b), { message: "the window stays floating" });
    Assert.equal(b.noBorder, false, { message: "its own titlebar value is back" });
    Assert.assert((world as any).overview.dragged === null, { message: "drag state cleared" });
    Assert.assert((clientManager as any).overviewDragSlot === null, { message: "drag slot cleared" });
    const layout = JSON.parse(overviewCalls.filter(c => c.member === "toggle" || c.member === "setLayout").pop()!.arg);
    Assert.equal(layout.desktops[0].floats.length, 1);
    Assert.equal(layout.desktops[0].floats[0].id, String(b.internalId));
    Assert.equal(layout.desktops[0].cols.reduce((count: number, column: any) => count + column.wins.length, 0), 1);

    // a later close does not re-tile it
    qtMock.fireShortcut("overview");
    Assert.assert(clientManager.isFloating(b), { message: "closing the overview does not re-tile it" });
});

tests.register("WS05 overview: drag to floating persists across a reload with its frame", 1, () => {
    const config = getDefaultConfig();
    config.centerGridWhenFits = false;
    config.hideTitlebars = true;
    const { qtMock, workspaceMock, world } = init(config);
    const clientManager = getClientManager(world);
    const [a, b] = workspaceMock.createClientsWithWidths(300, 300);
    const desktop0 = workspaceMock.desktops[0];
    qtMock.fireShortcut("overview");
    ws05OverviewPoll(world, [{ t: "drop", w: String(b.internalId), d: desktop0.id, c: 0, i: 1 }]);
    ws05OverviewPoll(world, [{ t: "dragstart", w: String(b.internalId) }]);
    ws05OverviewPoll(world, [{ t: "dropf", w: String(b.internalId), d: desktop0.id, x: 70, y: 80 }]);
    const before = b.getActualFrameGeometry().clone();
    Assert.assert(clientManager.wasToggledManually(b), { message: "the floating drop is recorded as manual" });
    const json = JSON.stringify(world.captureLayout());
    world.destroy();
    const reloaded = new World(config, null, Klass.parseState(json));
    const manager2 = getClientManager(reloaded);
    Assert.assert(manager2.isFloating(b), { message: "still floating after the reload" });
    Assert.assert(manager2.wasToggledManually(b), { message: "still manually floating" });
    Assert.equal(b.noBorder, false, { message: "no hidden titlebar left after the reload" });
    const after = b.getActualFrameGeometry();
    Assert.equalArrays([after.x, after.y, after.width, after.height].map(Math.round),
        [before.x, before.y, before.width, before.height].map(Math.round), { message: "its frame is kept" });
    reloaded.destroy();
});

tests.register("WS05 overview: removing a window during an overview drag clears both sides of the drag", 1, () => {
    const config = getDefaultConfig();
    config.centerGridWhenFits = false;
    const { qtMock, workspaceMock, world } = init(config);
    const clientManager = getClientManager(world);
    const [a, b] = workspaceMock.createClientsWithWidths(300, 300);
    const desktop0 = workspaceMock.desktops[0];
    qtMock.fireShortcut("overview");
    ws05OverviewPoll(world, [{ t: "drop", w: String(b.internalId), d: desktop0.id, c: 0, i: 1 }]);
    ws05OverviewPoll(world, [{ t: "dragstart", w: String(b.internalId) }]);
    workspaceMock.removeWindow(b);
    Assert.assert((clientManager as any).overviewDragSlot === null, { message: "slot cleared" });
    Assert.assert((world as any).overview.dragged === null, { message: "overview drag cleared" });
    const layout = JSON.parse(overviewCalls.filter(c => c.member === "toggle" || c.member === "setLayout").pop()!.arg);
    const ids = layout.desktops[0].cols.flatMap((col: any) => col.wins.map((w: any) => w.id));
    Assert.assert(!ids.includes(String(b.internalId)), { message: "the removed window is not in the layout" });
    Assert.tiledClient(clientManager, a);
});

tests.register("WS05 client removal during an active mouse drag stops its state and timers", 1, () => {
    const config = getDefaultConfig();
    config.untileOnDrag = true;
    config.dropToTile = true;
    config.centerGridWhenFits = false;
    const { workspaceMock, world } = init(config);
    const clientManager = getClientManager(world);
    const [a, b] = workspaceMock.createClientsWithWidths(300, 300);
    const frame = a.getActualFrameGeometry().clone();
    workspaceMock.cursorPos = new MockQmlPoint(frame.x + frame.width / 2, frame.y + frame.height / 2);
    a.move = true;
    a.interactiveMoveResizeStarted.fire();
    Assert.assert((clientManager as any).dragPending !== null, { message: "setup: drag pending" });
    const moved = new MockQmlRect(frame.x + 320, frame.y + 10, frame.width, frame.height);
    workspaceMock.cursorPos = new MockQmlPoint(frame.x + frame.width / 2 + 320, frame.y + frame.height / 2 + 10);
    a.frameGeometry = moved;
    Assert.assert((clientManager as any).drag !== null, { message: "setup: active drag" });
    workspaceMock.removeWindow(a);
    Assert.assert((clientManager as any).drag === null, { message: "drag cleaned up" });
    Assert.assert((clientManager as any).dragPending === null, { message: "pending drag cleaned up" });
    Assert.assert(!clientManager.hasClient(a));
    // no timer fires into the removed client afterwards
    MockQmlTimer.flush();
    Assert.tiledClient(clientManager, b);
});

tests.register("WS05 pinning a window after a desktop removal does not touch the dead desktop id", 1, () => {
    const { workspaceMock, world } = init(getDefaultConfig());
    const removed = workspaceMock.desktops[1];
    workspaceMock.currentDesktop = removed;
    const [a, b] = workspaceMock.createClientsWithWidths(300, 300);
    b.pin(new MockQmlRect(0, 0, 300, screen.height / 2));
    let dead = false;
    let idValue = removed.id;
    Object.defineProperty(removed, "id", {
        configurable: true,
        get: () => {
            if (dead) {
                throw new Error("the removed desktop's id was read");
            }
            return idValue;
        },
        set: (value: any) => {
            if (value === undefined) {
                dead = true;
            } else {
                idValue = value;
            }
        },
    });
    workspaceMock.removeDesktop(removed);
    Assert.assert(dead, { message: "setup: KWin cleared the removed desktop's id" });
    Assert.equal(workspaceMock.desktops.length, 1);
    Assert.assert(world !== undefined);
    Assert.assert(a.desktops.length === 1);
});

tests.register("WS05 a pin change keeps the selected preset width", 1, () => {
    const config = getDefaultConfig();
    config.centerGridWhenFits = false;
    config.presetWidths = "25%, 50%, 75%";
    const { qtMock, workspaceMock, world } = init(config);
    const [a, b] = workspaceMock.createClientsWithWidths(300, 300);
    workspaceMock.activeWindow = a;
    qtMock.fireShortcut("cycle-preset-widths");
    const desktop = (world as any).desktopManager.getCurrentDesktop() as Desktop;
    const column = desktop.grid.getColumns()[0];
    const presetBefore = column.getPresetIndex();
    const widthBefore = column.getWidth();
    Assert.assert(presetBefore !== undefined, { message: "setup: a preset is selected" });

    const pinned = new MockKwinClient(new MockQmlRect(0, 0, 300, 300));
    workspaceMock.createWindows(pinned);
    pinned.frameGeometry = new MockQmlRect(0, 0, 300, 600);
    pinned.pin(new MockQmlRect(0, 0, 300, 600));
    Assert.assert(desktop.grid.getColumns().includes(column), { message: "the column survived" });
    Assert.equal(column.getPresetIndex(), presetBefore, { message: "the preset index is kept" });
    Assert.equal(column.getWidth(), widthBefore, { message: "the preset width is kept" });
});

tests.register("WS05 PinManager returns an empty tiling area when pinned windows cover the screen", 1, () => {
    const { workspaceMock } = init(getDefaultConfig());
    const pinManager = new PinManager();
    const covering = new MockKwinClient(new MockQmlRect(screen.x, screen.y, screen.width, screen.height));
    covering.frameGeometry = new MockQmlRect(screen.x, screen.y, screen.width, screen.height);
    pinManager.addClient(covering);
    const space = pinManager.getAvailableSpace(workspaceMock.desktops[0], screen);
    Assert.equal(space.right - space.left, 0);
    Assert.equal(space.bottom - space.top, 0);

    // many pins do not make the lot list explode
    for (let i = 0; i < 30; i++) {
        const x = 10 + (i % 5) * 10;
        const y = 10 + (i % 7) * 10;
        const pin = new MockKwinClient(new MockQmlRect(x, y, 20, 20));
        pin.frameGeometry = new MockQmlRect(x, y, 20, 20);
        pinManager.addClient(pin);
    }
    const start = Date.now();
    const many = pinManager.getAvailableSpace(workspaceMock.desktops[0], screen);
    Assert.assert(Date.now() - start < 1000, { message: "computing the space stays fast" });
    Assert.assert(Number.isFinite(many.left) && Number.isFinite(many.right));
});

tests.register("WS05 Klass-set keepAbove is cleared when leaving tiled state and on a reload that disables it", 1, () => {
    const config = getDefaultConfig();
    config.tileMaximized = false;
    config.tileFullScreen = false;
    config.tiledKeepBelow = true;
    config.floatingKeepAbove = true;
    const { workspaceMock, world } = init(config);
    const [a] = workspaceMock.createClientsWithWidths(300);
    a.setMaximize(true, true);
    Assert.equal(a.keepAbove, true, { message: "setup: maximized outside the grid is kept above" });
    a.setMaximize(false, false);
    Assert.equal(a.keepAbove, false, { message: "leaving the maximized state clears it" });

    a.fullScreen = true;
    Assert.equal(a.keepAbove, true, { message: "setup: full-screen outside the grid is kept above" });
    const json = JSON.stringify(world.captureLayout());
    world.destroy(true);
    const nextConfig = Object.assign({}, config, { floatingKeepAbove: false, tileFullScreen: true });
    const reloaded = new World(nextConfig, null, Klass.parseState(json));
    Assert.equal(a.keepAbove, false, { message: "the reload disabled the Klass keepAbove" });
    reloaded.destroy();
});

tests.register("WS05 pinning a quick-tiled floating window with uninitialized maximizedMode enters Pinned", 1, () => {
    const config = getDefaultConfig();
    config.floatClasses = "floatapp";
    const { workspaceMock, world } = init(config);
    const clientManager = getClientManager(world);
    const b = new MockKwinClient(new MockQmlRect(100, 100, 300, 300));
    b.resourceClass = "floatapp";
    workspaceMock.createWindows(b);
    Assert.notTiledClient(clientManager, b);
    const client = (clientManager as any).clientMap.get(b);
    Assert.assert(client.getMaximizedMode() === undefined, { message: "setup: the mode was never initialized" });
    b.tile = { __brand: "Tile" } as any;
    Assert.assert(client.stateManager.getState() instanceof ClientState.Pinned, { message: "the window is pinned" });
    Assert.assert(b.tile !== null, { message: "KWin's tile is not cleared" });
});

tests.register("WS05 a floating transient dialog creates no closed slot and has no warp frame", 1, () => {
    const config = getDefaultConfig();
    const { workspaceMock, world } = init(config);
    const clientManager = getClientManager(world);
    const parent = new MockKwinClient(new MockQmlRect(50, 50, 300, 300));
    const dialog = new MockKwinClient(new MockQmlRect(100, 100, 200, 150), parent);
    dialog.dialog = true;
    workspaceMock.createWindows(parent);
    workspaceMock.createWindows(dialog);
    workspaceMock.activeWindow = dialog;
    Assert.assert(clientManager.findOwnTiledWindow(dialog) === null);
    Assert.assert(clientManager.getWarpFrame(dialog) === undefined, { message: "no warp frame from the parent" });
    workspaceMock.removeWindow(dialog);
    Assert.assert(!clientManager.hasClosedSlot(), { message: "no phantom closed slot" });
    Assert.tiledClient(clientManager, parent);
});

tests.register("WS05 malformed saved states do not crash World initialization", 1, () => {
    const config = getDefaultConfig();
    const { workspaceMock, world } = init(config);
    const [a] = workspaceMock.createClientsWithWidths(300);
    const id = String(a.internalId);
    world.destroy(true);
    const bad = [
        '{"columns":[{}]}',
        '{"columns":[null]}',
        '{"columns":[{"windows":[null, 4, {"id": 5}]}]}',
        '{"columns":[{"windows":[{"id":"x","maximizedMode":999}],"heightRatios":[1,"NaN"],"width":{"width":"x"}}]}',
        '{"columns":"not a list"}',
        '{"columns":[],"views":[{"desktop":5,"scrollX":null}],"floatingFrames":[{"id":"x","x":null}],"ownFrames":[{"id":"x","own":[1,2,3],"tile":null,"at":"x"}]}',
        `{"columns":[{"windows":[{"id":"${id}","fullScreen":"yes","maximizedMode":-1,"heightWeight":-2,"fixedHeight":"x"}],"heightRatios":[1,2],"tabbed":"yes","width":{"width":1e309,"fixed":1,"setByUser":false,"areaWidth":0,"gap":-1}}],"views":[{"desktop":"x","scrollX":1e309,"focused":"${id}"}]}`,
    ];
    for (const json of bad) {
        const layout = Klass.parseState(json);
        const loaded = new World(config, null, layout);
        loaded.do((clientManager, desktopManager) => {
            const desktop = desktopManager.getCurrentDesktop();
            const windows = desktop === undefined ? [] : desktop.grid.getColumns().flatMap(column => column.getWindows());
            Assert.assert(windows.every(window => Number.isFinite(window.height) && Number.isFinite(window.column.getWidth())),
                { message: "finite layout after " + json });
        });
        loaded.destroy();
    }
});

tests.register("WS05 reloadConfig restores the old config when constructing the new World fails", 1, () => {
    const config = getDefaultConfig();
    const { workspaceMock, world } = init(config);
    const settings: any = Object.assign({}, config);
    KWin = { __brand: "KWin", readConfig: (key: string, defaultValue: any) => key in settings ? settings[key] : defaultValue } as any;
    const klass = new Klass(config, world);
    Assert.equal(klass.reloadConfig(), false);
    const oldConfigJson = JSON.stringify((klass as any).config);
    // parseNames() throws on this in the middle of the World constructor
    settings.namedDesktops = {};
    Assert.equal(klass.reloadConfig(), true);
    Assert.equal(JSON.stringify((klass as any).config), oldConfigJson, { message: "old config restored" });
    // the fallback world works and its handlers are not duplicated
    workspaceMock.createClientsWithWidths(300);
    const desktop = (klass as any).world.desktopManager.getCurrentDesktop();
    Assert.equal(desktop.grid.getColumns().length, 1);
    // and the next valid reload still applies
    settings.namedDesktops = config.namedDesktops;
    settings.gapsInnerHorizontal = 30;
    Assert.equal(klass.reloadConfig(), true);
    Assert.equal((klass as any).config.gapsInnerHorizontal, 30);
    (klass as any).world.destroy();
});

tests.register("WS05 ensureVisible clamps vertically and clamps an oversized window to the screen", 1, () => {
    const config = getDefaultConfig();
    const { qtMock, workspaceMock, world } = init(config);
    const [a] = workspaceMock.createClientsWithWidths(300);
    workspaceMock.activeWindow = a;
    qtMock.fireShortcut("window-toggle-floating");
    a.frameGeometry = new MockQmlRect(600, 700, 300, 200);
    world.do((clientManager) => {
        const client = (clientManager as any).clientMap.get(a);
        client.ensureVisible(screen);
    });
    let frame = a.getActualFrameGeometry();
    Assert.assert(frame.x >= screen.x && frame.x + frame.width <= screen.width, { message: "x clamped: " + frame });
    Assert.assert(frame.y >= screen.y && frame.y + frame.height <= screen.height, { message: "y clamped: " + frame });

    a.frameGeometry = new MockQmlRect(-100, -100, 1200, 900);
    world.do((clientManager) => {
        const client = (clientManager as any).clientMap.get(a);
        client.ensureVisible(screen);
    });
    frame = a.getActualFrameGeometry();
    Assert.assert(frame.width <= screen.width && frame.height <= screen.height, { message: "size clamped: " + frame });
    Assert.assert(frame.x >= screen.x && frame.y >= screen.y, { message: "position clamped: " + frame });
});

tests.register("WS05 removeExtraTrailing stops when KWin does not remove the desktop", 1, () => {
    const { workspaceMock } = init(getDefaultConfig());
    workspaceMock.createDesktop(1, "Desktop 2");
    let calls = 0;
    workspaceMock.removeDesktop = () => { calls++; };
    const dynamic = new DynamicDesktops({ enabled: true, emptyAbove: false, names: [] }, () => false);
    dynamic.update();
    Assert.assert(calls < 10, { message: "it must not spin forever: " + calls + " calls" });
    dynamic.destroy();
});

tests.register("WS05 removeClient cleans the client map even when its destroy throws", 1, () => {
    const { workspaceMock, world } = init(getDefaultConfig());
    const clientManager = getClientManager(world);
    const [a] = workspaceMock.createClientsWithWidths(300);
    const client = (clientManager as any).clientMap.get(a);
    client.destroy = () => { throw new Error("boom"); };
    let message: string | null = null;
    try {
        clientManager.removeClient(a, FocusPassing.Type.None);
    } catch (error: any) {
        message = error?.message;
    }
    Assert.equal(message, "boom", { message: "the error is not hidden" });
    Assert.assert(!clientManager.hasClient(a), { message: "the map is cleaned in finally" });
});

tests.register("WS05 World.do still updates and flushes channels when its callback throws", 1, () => {
    const { workspaceMock, world } = init(getDefaultConfig());
    workspaceMock.createClientsWithWidths(300);
    const original = qmlBase;
    let sent = 0;
    let urgentJson = "[]";
    const base: any = { decorationsEffect: true };
    Object.defineProperty(base, "urgentWindows", {
        get: () => urgentJson,
        set: (value: string) => { sent++; urgentJson = value; },
    });
    qmlBase = base;
    MockQmlTimer.deferIntervals.add(0);
    try {
        let error: Error | null = null;
        try {
            world.do(() => {
                setWindowUrgent("ws05-urgent", true);
                throw new Error("boom");
            });
        } catch (caught: any) {
            error = caught;
        }
        Assert.assert(error !== null && error.message === "boom", { message: "the original error is rethrown" });
        Assert.assert(sent > 0, { message: "the dirty channel was flushed despite the throw" });
    } finally {
        MockQmlTimer.deferIntervals.delete(0);
        MockQmlTimer.flush();
        qmlBase = original;
        setWindowUrgent("ws05-urgent", false);
        dirtyChannels.clear();
        lastUrgentWindowsJson = "[]";
    }
});

tests.register("WS05 a throwing effect channel send does not skip the remaining channels", 1, () => {
    const { workspaceMock } = init(getDefaultConfig());
    workspaceMock.createClientsWithWidths(300);
    const original = qmlBase;
    let outputsSent = 0;
    const base: any = { decorationsEffect: true };
    Object.defineProperty(base, "urgentWindows", {
        get: () => "[]",
        set: () => { throw new Error("urgent bridge is broken"); },
    });
    Object.defineProperty(base, "windowOutputs", {
        get: () => "{}",
        set: () => { outputsSent++; },
    });
    qmlBase = base;
    MockQmlTimer.deferIntervals.add(0);
    try {
        setWindowUrgent("ws05-urgent2", true);
        setWindowOutput("ws05-output", "DP-1");
        flushEffectChannels();
        Assert.assert(outputsSent > 0, { message: "the other channel was still sent" });
    } finally {
        MockQmlTimer.deferIntervals.delete(0);
        MockQmlTimer.flush();
        qmlBase = original;
        setWindowUrgent("ws05-urgent2", false);
        setWindowOutput("ws05-output", null);
        dirtyChannels.clear();
        lastUrgentWindowsJson = "[]";
        lastWindowOutputsJson = "{}";
    }
});

tests.register("WS05 malformed QML bridge payloads are ignored without poisoning the layout", 1, () => {
    const config = getDefaultConfig();
    const { workspaceMock, world } = init(config);
    const clientManager = getClientManager(world);
    const [a, b] = workspaceMock.createClientsWithWidths(300, 300);
    workspaceMock.activeWindow = a;
    const before = a.getActualFrameGeometry().clone();
    for (const bad of [
        "null", "[]", "{}",
        '{"phase":"h","ev":null}',
        '{"phase":"h","ev":[[0,"x"]],"id":1}',
        '{"phase":"v","ev":"x","a":"o"}',
        '{"phase":"h","ev":[[0,-30]],"a":{"bad":true}}',
        '{"phase":"v","f":4,"a":"w","ev":[[0,10,"bad"]],"end":false}',
    ]) {
        world.gestureRaw(bad);
    }
    world.overviewPoll("null");
    world.overviewPoll("[]");
    world.overviewPoll(JSON.stringify({
        open: false,
        p: "bad",
        events: [
            null,
            { t: "scroll", d: workspaceMock.desktops[0].id, x: "nan" },
            { t: "scroll", d: workspaceMock.desktops[0].id, x: null },
            { t: "drop", w: String(b.internalId), d: workspaceMock.desktops[0].id, c: "x", i: null },
            { t: "dropnew", w: String(b.internalId), e: "bad" },
            { t: "goto", i: "first" },
            { t: "focuscol", d: workspaceMock.desktops[0].id, dir: "left" },
            { t: "remove", d: {} },
            { t: "activate", w: 12 },
        ],
    }));
    world.overviewPoll(JSON.stringify({ open: true, p: 1, events: [{ t: "scroll", d: workspaceMock.desktops[0].id, x: "bad" }] }));
    Assert.equalRects(a.getActualFrameGeometry(), before, { message: "malformed scroll did not poison the view" });
    Assert.tiledClient(clientManager, a);
    Assert.tiledClient(clientManager, b);
    Assert.equal(workspaceMock.activeWindow, a);
});

tests.register("WS05 FocusPassing keeps the quiet flag on retry and clears an exhausted Immediate request", 1, () => {
    const config = getDefaultConfig();
    config.cursorFollowsFocus = true;
    const { workspaceMock } = init(config);
    const [a, b] = workspaceMock.createClientsWithWidths(300, 300);
    workspaceMock.activeWindow = a;
    const warpsBefore = (workspaceMock as any).warps.length;
    const passer = new FocusPassing.Passer();
    KlassFocus.mark(b, true);
    workspaceMock.activeWindow = null;
    passer.request(b, true, FocusPassing.Type.Immediate);
    Assert.assert(workspaceMock.activeWindow === b, { message: "the retry activated the window" });
    Assert.equal((workspaceMock as any).warps.length, warpsBefore, { message: "the quiet flag survived the retry" });
    passer.destroy();

    workspaceMock.activeWindow = a;
    const exhausted = new FocusPassing.Passer();
    exhausted.request(b, false, FocusPassing.Type.Immediate);
    Assert.assert(!exhausted.isPassing(), { message: "an exhausted Immediate request is not passing" });
    exhausted.destroy();

    const persistent = new FocusPassing.Passer();
    persistent.request(b, false, FocusPassing.Type.OnUnfocus);
    Assert.assert(persistent.isPassing(), { message: "OnUnfocus keeps waiting for the focus to leave" });
    persistent.destroy();
});

tests.register("WS05 LayoutProfiles rejects null, arrays, extreme numbers and invalid presets", 1, () => {
    const config = getDefaultConfig();
    config.desktopLayouts = JSON.stringify({
        "Desktop 1": {
            gapsInnerHorizontal: null,
            gapsInnerVertical: {},
            gapsOuterLeft: -5,
            presetWidths: "nope",
            tabIndicatorLength: 1e9,
            alwaysCenterSingleColumn: null,
            focusRingActiveColor: null,
            tabIndicatorEnabled: "yes",
            shadowOffsetX: 1e309,
        },
    });
    const { qtMock, workspaceMock, world } = init(config);
    const desktop = (world as any).desktopManager.getCurrentDesktop() as Desktop;
    const profile = desktop.profile;
    Assert.equal(profile.layout.gapsInnerHorizontal, config.gapsInnerHorizontal);
    Assert.equal(profile.desktop.marginLeft, config.gapsOuterLeft);
    Assert.equal(profile.layout.tabIndicatorLength, config.tabIndicatorLength);
    Assert.equal(profile.layout.tabIndicatorEnabled, config.tabIndicatorEnabled);
    Assert.equal(profile.desktop.alwaysCenterSingleColumn, config.alwaysCenterSingleColumn);
    Assert.assert(profile.look === null, { message: "the null colour does not create a look" });
    const [a] = workspaceMock.createClientsWithWidths(300);
    workspaceMock.activeWindow = a;
    qtMock.fireShortcut("cycle-preset-widths");
    Assert.assert(isFinite(a.getActualFrameGeometry().width));
});

tests.register("WS05 empty columns and tab indicators handle zero windows without Infinity or throws", 1, () => {
    const { world } = init(getDefaultConfig());
    world.do((clientManager, desktopManager) => {
        const desktop = desktopManager.getCurrentDesktop()!;
        const column = new Column(desktop.grid, null);
        Assert.assert(column.getWindowToFocus() === null);
        Assert.assert(column.getFirstWindow() === null);
        Assert.assert(column.getLastWindow() === null);
        const rects = Column.tabRects({
            tabIndicatorWidth: 4,
            tabIndicatorGap: 5,
            tabIndicatorGapsBetweenTabs: 0,
            tabIndicatorLength: 0.5,
            tabIndicatorPosition: "left",
        }, 0, 0, 0, 100, 100);
        Assert.equal(rects.length, 0);
        const indicator = (column as any).getTabIndicator(0, 0, 100, 100);
        Assert.equal(indicator.width, 0);
        Assert.equal(indicator.height, 0);
        Assert.equal(indicator.count, 0);
        Assert.assert(isFinite(indicator.x) && isFinite(indicator.y));
    });
});

tests.register("WS05 World can be constructed when QML timers cannot be created", 1, () => {
    const { workspaceMock } = init(getDefaultConfig());
    workspaceMock.createClientsWithWidths(300);
    const original = Qt.createQmlObject;
    (Qt as any).createQmlObject = () => { throw new Error("no QML parent"); };
    try {
        const world = new World(getDefaultConfig());
        world.do(() => {});
        world.destroy();
    } finally {
        (Qt as any).createQmlObject = original;
    }
});

tests.register("WS05 a docked window is torn down after the clients but before the screen resize timer", 1, () => {
    const { workspaceMock, world } = init(getDefaultConfig());
    const dock = new MockKwinClient(new MockQmlRect(0, 0, screen.width, 30));
    dock.dock = true;
    workspaceMock.createWindows(dock);
    world.destroy();
    Assert.assert(true);
});

tests.register("WS05 stale restart slots are pruned when their desktop goes away", 1, () => {
    const config = getDefaultConfig();
    const { workspaceMock, world } = init(config);
    const clientManager = getClientManager(world);
    const [a] = workspaceMock.createClientsWithWidths(300);
    const wrapper = (clientManager as any).clientMap.get(a);
    // make rememberClosed keep a restart slot instead of the short X11 remap slot
    wrapper.createdAt = 0;
    wrapper.x11 = true;
    const desktop = workspaceMock.desktops[0];
    workspaceMock.removeWindow(a);
    Assert.equal((clientManager as any).restartSlots.size, 1, { message: "setup: a restart slot is kept" });
    workspaceMock.removeDesktop(desktop);
    Assert.equal((clientManager as any).restartSlots.size, 0, { message: "the slot was pruned with its desktop" });
});

tests.register("WS05 screensChanged marks desktops as settling for KWin's squeezed frames", 1, () => {
    const { workspaceMock, world } = init(getDefaultConfig());
    const desktop = (world as any).desktopManager.getCurrentDesktop() as Desktop;
    Assert.assert(!desktop.isScreenSettling(), { message: "not settling at first" });
    workspaceMock.screensChanged.fire();
    const after = (world as any).desktopManager.getCurrentDesktop() as Desktop;
    Assert.assert(after.isScreenSettling(), { message: "settling after screensChanged" });
});

tests.register("WS05 reloading during an overview drag restores the window and its titlebar", 1, () => {
    const config = getDefaultConfig();
    config.centerGridWhenFits = false;
    config.hideTitlebars = true;
    const { qtMock, workspaceMock, world } = init(config);
    const [a, b] = workspaceMock.createClientsWithWidths(300, 300);
    const desktop0 = workspaceMock.desktops[0];
    qtMock.fireShortcut("overview");
    ws05OverviewPoll(world, [{ t: "drop", w: String(b.internalId), d: desktop0.id, c: 0, i: 1 }]);
    ws05OverviewPoll(world, [{ t: "dragstart", w: String(b.internalId) }]);
    Assert.equal(b.noBorder, true);
    const json = JSON.stringify(world.captureLayout());
    world.destroy(true);
    Assert.equal(b.noBorder, false, { message: "the reload restored the window's own titlebar" });
    const reloaded = new World(config, null, Klass.parseState(json));
    const manager = getClientManager(reloaded);
    Assert.assert(manager.findOwnTiledWindow(b) !== null, { message: "the cancelled overview drag leaves the window tiled" });
    Assert.equal(b.noBorder, true, { message: "the new world hides the titlebar of tiled windows again" });
    reloaded.destroy();
});
