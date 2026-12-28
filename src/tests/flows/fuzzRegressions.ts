// Bugs the random stress test (fuzz.ts) found, each as the smallest sequence that shows it
{
    function assertFocusedColumnInView(world: World, workspaceMock: MockWorkspace) {
        world.do((clientManager, desktopManager) => {
            const desktop = desktopManager.getCurrentDesktop()!;
            const window = clientManager.findTiledWindow(workspaceMock.activeWindow!)!;
            Assert.assert(Range.contains(desktop.getCurrentVisibleRange(), window.column), {
                message: `the focused column [${window.column.getLeft()}, ${window.column.getRight()}] is in the view [${desktop.getCurrentVisibleRange().getLeft()}, ${desktop.getCurrentVisibleRange().getRight()}]`,
            });
        });
    }

    tests.register("Swapping a maximized window into a narrower column keeps the view", 1, () => {
        const config = getDefaultConfig();
        const { qtMock, workspaceMock, world } = init(config);
        const [a, b, c] = workspaceMock.createClientsWithWidths(300, 300, 300);
        workspaceMock.activeWindow = c;
        qtMock.fireShortcut("window-consume-or-expel-left"); // b c in one column
        a.setMaximize(true, true);
        workspaceMock.activeWindow = b;
        workspaceMock.activeWindow = a;
        qtMock.fireShortcut("window-swap-right");
        Assert.assert(workspaceMock.activeWindow === a);
        assertFocusedColumnInView(world, workspaceMock);
    });

    tests.register("A script reload keeps a dragged-out window floating and focused", 1, () => {
        const config = getDefaultConfig();
        const { workspaceMock, world } = init(config);
        const [a, b, c] = workspaceMock.createClientsWithWidths(400, 400, 400);
        workspaceMock.activeWindow = a;
        workspaceMock.activeWindow = c;
        workspaceMock.moveWindow(c, new MockQmlPoint(300, 0), new MockQmlPoint(-300, 0)); // dragged out of the grid: floating, still focused
        workspaceMock.activeWindow = a; // the view is at the left end
        workspaceMock.activeWindow = c;
        world.do((clientManager) => Assert.assert(clientManager.isFloating(c), { message: "invalid test setup: the dragged window floats" }));
        const json = JSON.stringify(world.captureLayout());
        world.destroy();
        const reloaded = new World(config, null, Klass.parseState(json));
        reloaded.do((clientManager) => Assert.assert(clientManager.isFloating(c), { message: "the dragged window stays floating" }));
        Assert.assert(workspaceMock.activeWindow === c, { message: "the dragged window keeps the focus" });
        reloaded.destroy();
    });

    tests.register("A script reload keeps a column with a full-screen window in view", 1, () => {
        const config = getDefaultConfig();
        const { qtMock, workspaceMock, world } = init(config, { width: 503, height: 600 });
        const [a, b, c] = workspaceMock.createClientsWithWidths(471, 300, 200);
        b.fullScreen = true;
        workspaceMock.activeWindow = a;
        qtMock.fireShortcut("window-consume-into-column"); // b joins the column of a: the column overflows to the left
        Assert.assert(workspaceMock.activeWindow === a);
        const json = JSON.stringify(world.captureLayout());
        world.destroy();
        const reloaded = new World(config, null, Klass.parseState(json));
        assertFocusedColumnInView(reloaded, workspaceMock);
        reloaded.destroy();
    });

    tests.register("Trading height with the neighbour never gives a window a negative height", 1, () => {
        const config = getDefaultConfig();
        const { qtMock, workspaceMock } = init(config);
        const [a, b, c] = workspaceMock.createClientsWithWidths(300, 300, 300);
        workspaceMock.activeWindow = a;
        qtMock.fireShortcut("window-consume-into-column");
        qtMock.fireShortcut("window-consume-into-column"); // a b c in one column
        workspaceMock.activeWindow = c;
        for (let i = 0; i < 100; i++) {
            qtMock.fireShortcut("window-height-increase-up");
        }
        workspaceMock.activeWindow = a;
        for (let i = 0; i < 100; i++) {
            qtMock.fireShortcut("window-height-increase-down");
        }
        for (const client of [a, b, c]) {
            Assert.assert(client.getActualFrameGeometry().height >= 1, { message: `the height is ${client.getActualFrameGeometry().height}` });
        }
        const [first, second, third] = [a, b, c].map(client => client.getActualFrameGeometry());
        Assert.assert(second.y >= first.y + first.height && third.y >= second.y + second.height, { message: "the windows stay in order" });
    });

    tests.register("The warp check does not take back a floating window's focus", 5, () => {
        const config = getDefaultConfig();
        config.cursorFollowsFocus = true;
        const { qtMock, workspaceMock } = init(config);
        const [a, b] = workspaceMock.createClients(2);
        workspaceMock.currentDesktop = workspaceMock.desktops[1];
        const [floating] = workspaceMock.createClients(1);
        qtMock.fireShortcut("window-toggle-floating");
        workspaceMock.currentDesktop = workspaceMock.desktops[0];
        workspaceMock.activeWindow = b;
        qtMock.fireShortcut("focus-1"); // the cursor warps to the tiled window
        qtMock.fireShortcut("desktop-2");
        workspaceMock.activeWindow = floating; // KWin picks the window of the desktop the user went to
        Assert.assert(workspaceMock.activeWindow === floating, { message: "the focus stays on the new desktop" });
        Assert.assert(floating.desktops.includes(workspaceMock.currentDesktop));
    });

    tests.register("The warp check does not give the focus back to a window that was minimized", 5, () => {
        const config = getDefaultConfig();
        config.cursorFollowsFocus = true;
        const { qtMock, workspaceMock } = init(config);
        const [floating, a] = workspaceMock.createClients(2);
        workspaceMock.activeWindow = floating;
        qtMock.fireShortcut("window-toggle-floating");
        workspaceMock.activeWindow = null;
        qtMock.fireShortcut("focus-1"); // the cursor warps to the tiled window
        Assert.assert(workspaceMock.activeWindow === a, { message: "invalid test setup" });
        a.minimized = true;
        workspaceMock.activeWindow = floating; // KWin's pick after the minimize
        Assert.assert(workspaceMock.activeWindow === floating && a.minimized, { message: "the minimized window is not activated again" });
    });

    tests.register("Equalizing a fixed-width window as wide as the screen keeps finite frames", 1, () => {
        const { qtMock, workspaceMock, world } = init(getDefaultConfig());
        const [a] = workspaceMock.createClients(1);
        let width = 0;
        world.do((cm, dm) => { width = dm.getCurrentDesktop()!.tilingArea.width; });
        a.minSize = new MockQmlSize(width, 100);
        a.maxSize = new MockQmlSize(width, 9999);
        qtMock.fireShortcut("columns-width-equalize");
        Assert.equal(a.getActualFrameGeometry().width, width);
        Assert.assert(isFinite(a.getActualFrameGeometry().x));
    });

    tests.register("A window that changes desktops while held in the overview is tiled where it went", 1, () => {
        const { qtMock, workspaceMock, world } = init(getDefaultConfig());
        const [a, b] = workspaceMock.createClients(2);
        qtMock.fireShortcut("window-consume-or-expel-left");
        world.do((cm) => { cm.overviewDragStart(b); });
        b.desktops = [workspaceMock.desktops[1]];
        world.do((cm) => {
            cm.overviewDragEnd();
            Assert.assert(cm.findTiledWindow(b)!.column.grid.desktop.kwinDesktop === workspaceMock.desktops[1]);
        });
        world.do((cm) => { Assert.assert(cm.findTiledWindow(a) !== null); });
    });

    tests.register("A window put on all desktops while held in the overview is not tiled", 1, () => {
        const { qtMock, workspaceMock, world } = init(getDefaultConfig());
        const [, b] = workspaceMock.createClients(2);
        qtMock.fireShortcut("window-consume-or-expel-left");
        world.do((cm) => { cm.overviewDragStart(b); });
        b.desktops = [];
        world.do((cm) => {
            cm.overviewDragEnd();
            Assert.assert(cm.isFloating(b));
        });
    });

    tests.register("A window on all desktops dropped as floating in the overview stays floating", 1, () => {
        const { workspaceMock, world } = init(getDefaultConfig());
        const [, b] = workspaceMock.createClients(2);
        b.desktops = [];
        world.do((cm) => {
            cm.overviewDropFloating(b, workspaceMock.desktops[0], 40, 50);
            Assert.assert(cm.isFloating(b));
        });
        Assert.equal(b.getActualFrameGeometry().x, 40);
    });

    tests.register("Frame changes while the user moves a window are not taken as a refused size", 1, () => {
        const { qtMock, workspaceMock, world } = init(getDefaultConfig());
        const [a] = workspaceMock.createClientsWithWidths(400);
        let wrapper!: ClientWrapper;
        world.do((cm) => { wrapper = cm.findTiledWindow(a)!.client; });
        qtMock.fireShortcut("window-toggle-floating"); // no layout answering the moves here
        world.do((cm) => {
            const client = wrapper;
            const { x, y, height } = a.getActualFrameGeometry();
            a.slowClient = true;
            a.move = true;
            client.place(x, y, 200, height);
            a.moveByApp(x + 5, y);
            a.moveByApp(x + 10, y);
            a.move = false;
            a.requestedGeometries.length = 0;
            client.place(x, y, 200, height);
        });
        Assert.equal(a.requestedGeometries[0]?.width, 200);
    });

    tests.register("Closing an X11 dialog does not hold a slot for its parent", 1, () => {
        const { workspaceMock, world } = init(getDefaultConfig());
        const [a] = workspaceMock.createClients(1);
        a.pid = 100;
        a.resourceClass = "app";
        const dialog = new MockKwinClient(new MockQmlRect(100, 100, 200, 150), a);
        dialog.pid = 100;
        dialog.resourceClass = "app";
        workspaceMock.createWindows(dialog);
        MockQmlTimer.deferIntervals.add(300); // keep the wait for a window that comes back
        workspaceMock.removeWindow(dialog);
        world.do((cm) => { Assert.assert(!cm.hasClosedSlot()); });
        MockQmlTimer.deferIntervals.clear();
        MockQmlTimer.flush();
    });
}
