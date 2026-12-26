tests.register("Destroy", 5, () => {
    const config = getDefaultConfig();
    const { qtMock, workspaceMock, world } = init(config);

    const [client0, client1, client2] = workspaceMock.createClientsWithWidths(600, 600, 600);
    world.do((clientManager, desktopManager) => {
        Assert.assert(clientManager.hasClient(client0));
        Assert.assert(clientManager.hasClient(client1));
        Assert.assert(clientManager.hasClient(client2));
    });
    workspaceMock.activeWindow = client1;
    Assert.notFullyVisible(client0.getActualFrameGeometry());
    Assert.fullyVisible(client1.getActualFrameGeometry());
    Assert.notFullyVisible(client2.getActualFrameGeometry());

    // every window is back where it was before it was tiled, on the screen
    world.destroy();
    for (const client of [client0, client1, client2]) {
        const frame = client.getActualFrameGeometry();
        Assert.assert(frame.x >= 0 && rectRight(frame) <= screen.width, { message: `${frame} is not on the screen` });
    }
});

tests.register("A destroyed focus passer does not touch the focus", 5, () => {
    const config = getDefaultConfig();
    const { qtMock, workspaceMock, world } = init(config);

    const [a, b] = workspaceMock.createClients(2);
    workspaceMock.activeWindow = a;
    MockQmlTimer.deferred = true;
    try {
        const passer = new FocusPassing.Passer();
        passer.request(b); // KWin may still drop the focus: the passer looks again on a timer
        passer.destroy();
        workspaceMock.activeWindow = null;
        MockQmlTimer.flush();
        Assert.equal(workspaceMock.activeWindow, null, { message: "a destroyed passer must not activate anything" });
    } finally {
        MockQmlTimer.deferred = false;
    }
});

tests.register("The script stopping gives back the window's own layering and keeps full screen and maximize", 10, () => {
    const config = getDefaultConfig();
    const { workspaceMock, world } = init(config);
    const below = new MockKwinClient(new MockQmlRect(0, 0, 300, 300));
    below.keepBelow = true;
    const above = new MockKwinClient(new MockQmlRect(0, 0, 300, 300));
    above.keepAbove = true;
    const plain = new MockKwinClient(new MockQmlRect(0, 0, 300, 300));
    const full = new MockKwinClient(new MockQmlRect(0, 0, 300, 300));
    workspaceMock.createWindows(below, above, plain, full);
    Assert.equal(below.keepBelow, true);
    Assert.equal(above.keepAbove, false); // tiled windows are not above
    Assert.equal(plain.keepBelow, true); // Klass's own layering
    full.fullScreen = true;
    world.destroy();
    Assert.equal(below.keepBelow, true);
    Assert.equal(below.keepAbove, false);
    Assert.equal(above.keepAbove, true);
    Assert.equal(above.keepBelow, false);
    Assert.equal(plain.keepBelow, false);
    Assert.equal(full.fullScreen, true);
});

tests.register("The script stopping puts windows back where they were before they were tiled", 10, () => {
    const config = getDefaultConfig();
    const { workspaceMock, world } = init(config);
    const a = new MockKwinClient(new MockQmlRect(100, 120, 400, 300));
    const b = new MockKwinClient(new MockQmlRect(140, 150, 500, 350));
    workspaceMock.createWindows(a, b);
    Assert.assert(a.getActualFrameGeometry().x !== 100 || a.getActualFrameGeometry().height !== 300);
    world.destroy();
    Assert.equalRects(a.getActualFrameGeometry(), new MockQmlRect(100, 120, 400, 300));
    Assert.equalRects(b.getActualFrameGeometry(), new MockQmlRect(140, 150, 500, 350));
});

tests.register("The script stopping maximizes a window that was maximized when it was tiled", 5, () => {
    const config = getDefaultConfig();
    const { workspaceMock, world } = init(config);
    const maximized = new MockKwinClient(new MockQmlRect(100, 120, 400, 300));
    maximized.setMaximize(true, true);
    const normal = new MockKwinClient(new MockQmlRect(140, 150, 500, 350));
    workspaceMock.createWindows(maximized, normal);
    Assert.equal(maximized.maximizedVertically, false); // tiled windows are not maximized
    world.destroy();
    Assert.equal(maximized.maximizedVertically, true);
    Assert.equal(maximized.maximizedHorizontally, true);
    Assert.equal(normal.maximizedVertically, false);
});

tests.register("Ten fast round trips keep the place a window had before it was tiled", 10, () => {
    const config = getDefaultConfig();
    const { workspaceMock, world: first } = init(config);
    const a = new MockKwinClient(new MockQmlRect(100, 120, 400, 300));
    const b = new MockKwinClient(new MockQmlRect(140, 150, 500, 350));
    workspaceMock.createWindows(a, b);
    let world: World = first;
    for (let i = 0; i < 10; i++) {
        const tiles = [a, b].map(client => client.getActualFrameGeometry().clone());
        const json = JSON.stringify(world.captureLayout());
        world.destroy();
        // the clients have not applied the move back yet when the script starts again
        [a, b].forEach((client, index) => { client.frameGeometry = tiles[index]; });
        world = new World(config, null, Klass.parseState(json));
    }
    world.destroy();
    Assert.equalRects(a.getActualFrameGeometry(), new MockQmlRect(100, 120, 400, 300));
    Assert.equalRects(b.getActualFrameGeometry(), new MockQmlRect(140, 150, 500, 350));
});

tests.register("The script stopping puts a full-screen window on its screen", 5, () => {
    const config = getDefaultConfig();
    const { workspaceMock, world } = init(config);
    const [a, b] = workspaceMock.createClients(2);
    workspaceMock.activeWindow = a;
    b.fullScreen = true;
    workspaceMock.activeWindow = a; // b waits away from the screen
    world.destroy();
    Assert.equal(b.fullScreen, true);
    Assert.equalRects(b.getActualFrameGeometry(), Workspace.clientArea(ClientAreaOption.FullScreenArea, b.output, Workspace.currentDesktop));
});

tests.register("A window that was quick-tiled before Klass started joins the layout", 5, () => {
    const config = getDefaultConfig();
    const { workspaceMock, world } = init(config);
    const quick = new MockKwinClient(new MockQmlRect(960, 0, 960, 1036));
    quick.pin(new MockQmlRect(960, 0, 960, 1036));
    const other = new MockKwinClient(new MockQmlRect(100, 100, 400, 300));
    workspaceMock.createWindows(quick, other);
    Assert.equal(quick.tile, null);
    world.do((clientManager) => {
        Assert.assert(clientManager.findTiledWindow(quick) !== null, { message: "the quick-tiled window is in the layout" });
    });
});

tests.register("A window whose teardown throws is still forgotten", 2, () => {
    const config = getDefaultConfig();
    const { workspaceMock, world } = init(config);
    const [client0, client1] = workspaceMock.createClientsWithWidths(300, 300);

    const proto = ClientWrapper.prototype as any;
    const original = proto.destroy;
    proto.destroy = function (...args: any[]) {
        proto.destroy = original;
        throw new Error("window already gone");
    };
    try {
        workspaceMock.removeWindow(client1);
    } catch (error) {
        // the signal handler throws, KWin only logs it
    } finally {
        proto.destroy = original;
    }
    world.do((clientManager) => {
        Assert.assert(!clientManager.hasClient(client1), { message: "no stale entry for a closed window" });
        Assert.assert(clientManager.hasClient(client0));
    });
});
