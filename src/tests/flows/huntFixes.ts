// regressions found by the fuzzer (see fuzz.ts)

tests.register("Hunt: a tail move takes the columns from the focused one to the end, once each", 1, () => {
    const { qtMock, workspaceMock, world } = init(getDefaultConfig());
    const clients = workspaceMock.createClientsWithWidths(300, 300, 300, 300);
    workspaceMock.activeWindow = clients[1];
    // every column that moves makes KWin and Klass touch the windows again; the walk must not follow the list it changes
    const original = Column.prototype.moveToGrid;
    let calls = 0;
    Column.prototype.moveToGrid = function (this: Column, ...args: [Grid, Column | null]) {
        calls++;
        Assert.assert(calls <= 3, { message: "the tail has 3 columns, each moves once" });
        return original.apply(this, args);
    };
    try {
        qtMock.fireShortcut("tail-move-to-next-desktop");
    } finally {
        Column.prototype.moveToGrid = original;
    }
    Assert.equal(calls, 3);
    Assert.assert(clients[0].desktops[0] === workspaceMock.desktops[0], { message: "the first column stays" });
    for (const client of clients.slice(1)) {
        Assert.assert(client.desktops[0] === workspaceMock.desktops[1], { message: "the tail is on the next desktop" });
    }
    world.do((cm, dm) => {
        Assert.equal(dm.getCurrentDesktop()!.grid.getColumns().length, 1);
    });
});

tests.register("Hunt: moving a window while its dialog has the focus moves the view with it", 3, () => {
    const { qtMock, workspaceMock, world } = init(getDefaultConfig());
    const clients = workspaceMock.createClientsWithWidths(300, 300, 300, 300, 300, 300);
    const dialog = new MockKwinClient(new MockQmlRect(100, 100, 200, 150), clients[0]);
    workspaceMock.createWindows(dialog);
    workspaceMock.activeWindow = clients[0];
    workspaceMock.activeWindow = dialog;
    qtMock.fireShortcut("window-move-to-column-5");
    world.do((cm, dm) => {
        const desktop = dm.getCurrentDesktop()!;
        const tiled = cm.findTiledWindow(clients[0])!;
        const range = desktop.getCurrentVisibleRange();
        Assert.assert(tiled.column.getLeft() >= range.getLeft() && tiled.column.getRight() <= range.getRight(), {
            message: `the column [${tiled.column.getLeft()}, ${tiled.column.getRight()}] of the window is in the view [${range.getLeft()}, ${range.getRight()}]`,
        });
    });
});

tests.register("Hunt: a full-screen and maximized window moved into a column stays there", 5, () => {
    const config = getDefaultConfig();
    config.tileFullScreen = true;
    config.tileMaximized = true;
    const { qtMock, workspaceMock, world } = init(config);
    const [target, other, mover] = workspaceMock.createClientsWithWidths(300, 300, 300);
    workspaceMock.activeWindow = mover;
    mover.setMaximize(true, false);
    mover.fullScreen = true;
    workspaceMock.activeWindow = mover;
    qtMock.fireShortcut("window-move-to-column-1");
    world.do((cm, dm) => {
        const a = cm.findTiledWindow(target)!;
        const b = cm.findTiledWindow(mover)!;
        Assert.assert(a.column === b.column, { message: "the window joined the column of its target" });
        Assert.assert(cm.findTiledWindow(other)!.column !== a.column, { message: "the other column is left alone" });
    });
    Assert.assert(!mover.fullScreen && !mover.maximizedVertically, { message: "it left full-screen and maximized mode" });
});

tests.register("Hunt: a closed window leaves nothing behind in the effect's rule state", 3, () => {
    const config = getDefaultConfig();
    config.windowRules = JSON.stringify([
        { isFocused: false, opacity: 0.9 },
        { isActiveInColumn: false, isFloating: false, opacity: 0.8, cornerRadius: 4, shadow: { enabled: true } },
        { isUrgent: true, focusRing: { activeColor: "#ff0000" } },
    ]);
    const { workspaceMock } = init(config);
    resetModuleStateForTests();
    const clients = workspaceMock.createClientsWithWidths(300, 300, 300);
    for (const client of clients) {
        client.closeWindow = () => {};
    }
    workspaceMock.activeWindow = clients[1];
    for (const client of [clients[1], clients[0], clients[2]]) {
        workspaceMock.removeWindow(client);
        const id = String(client.internalId);
        Assert.assert(!windowDecorations.has(id) && !windowOpacities.has(id) && !floatingWindows.has(id) && !urgentWindows.has(id), {
            message: "no rule state of the closed window is kept",
        });
    }
});

tests.register("Hunt: a window that leaves full-screen after the screen changed gets its tile back", 8, () => {
    for (const tileFullScreen of [false, true]) {
        const config = getDefaultConfig();
        config.tileFullScreen = tileFullScreen;
        const { workspaceMock, world } = init(config);
        const [left, middle, right] = workspaceMock.createClientsWithWidths(300, 300, 300);
        workspaceMock.activeWindow = middle;
        middle.fullScreen = true;
        const oldScreen = screen;
        screen = new MockQmlRect(0, 0, oldScreen.height, oldScreen.width); // rotated
        workspaceMock.virtualScreenSizeChanged.fire();
        middle.fullScreen = false;
        world.do((cm, dm) => {
            const desktop = dm.getCurrentDesktop()!;
            desktop.forceArrange();
        });
        const frame = middle.getActualFrameGeometry();
        Assert.assert(frame.height <= screen.height && frame.width <= 300 + 2, { message: `tileFullScreen ${tileFullScreen}: the window is a tile again, not ${frame.width}x${frame.height}` });
        Assert.assert(rectRight(left.getActualFrameGeometry()) <= frame.x + 2 && rectRight(frame) <= right.getActualFrameGeometry().x + 2, { message: `tileFullScreen ${tileFullScreen}: the neighbours do not overlap it` });
        screen = oldScreen;
    }
});

tests.register("Hunt: a held slot of a closed window ends with the focus and the view in agreement", 3, () => {
    const { workspaceMock, world } = init(getDefaultConfig());
    const clients = workspaceMock.createClientsWithWidths(300, 300, 300, 300, 300, 300);
    // a column to the right of the one that closes that has never had the focus
    clients.push(workspaceMock.createWindowInBackground(new MockQmlRect(10, 10, 300, 200)));
    workspaceMock.stackingOrder.push(...clients);
    workspaceMock.activeWindow = clients[5];
    // KWin hands the focus to another window, and right after that the window that had it closes
    workspaceMock.activeWindow = clients[0];
    workspaceMock.removeWindow(clients[5]);
    world.do((cm, dm) => {
        const active = workspaceMock.activeWindow as MockKwinClient | null;
        const desktop = dm.getCurrentDesktop()!;
        const focused = desktop.grid.getLastFocusedColumn()!;
        Assert.assert(active !== null && cm.findTiledWindow(active)!.column === focused, {
            message: "the column Klass thinks is focused is the one of KWin's active window",
        });
        const range = desktop.getCurrentVisibleRange();
        Assert.assert(focused.getLeft() >= range.getLeft() && focused.getRight() <= range.getRight(), { message: "and it is in view" });
    });
});

tests.register("Hunt: window-move-to-column past the last column moves to the last column", 3, () => {
    const { qtMock, workspaceMock, world } = init(getDefaultConfig());
    const [first, second, third] = workspaceMock.createClientsWithWidths(300, 300, 300);
    workspaceMock.activeWindow = first;
    qtMock.fireShortcut("window-move-to-column-9");
    world.do((cm, dm) => {
        Assert.assert(cm.findTiledWindow(first)!.column === cm.findTiledWindow(third)!.column, { message: "the window joined the last column" });
        Assert.assert(cm.findTiledWindow(second)!.column !== cm.findTiledWindow(third)!.column, { message: "the middle column is left alone" });
    });
});

tests.register("Hunt: a dialog id dropped in the overview does not move its parent", 1, () => {
    const { workspaceMock, world } = init(getDefaultConfig());
    const clients = workspaceMock.createClientsWithWidths(300, 300, 300);
    const dialog = new MockKwinClient(new MockQmlRect(100, 100, 200, 150), clients[0]);
    workspaceMock.createWindows(dialog);
    world.do((cm, dm) => {
        const before = cm.findTiledWindow(clients[0])!.column;
        Assert.assert(!cm.overviewDragStart(dialog), { message: "a dialog cannot be picked up" });
        cm.overviewDrop(dialog, workspaceMock.desktops[0], 2, 0);
        Assert.assert(cm.findTiledWindow(clients[0])!.column === before, { message: "the parent stayed in its column" });
        Assert.equal(dm.getCurrentDesktop()!.grid.getColumns().indexOf(before), 0);
    });
});
