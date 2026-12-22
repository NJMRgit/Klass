tests.register("Focus keys do not leave the floating layer (niri); the switch key does", 6, () => {
    for (const key of ["focus-left", "focus-right", "focus-up", "focus-down", "focus-next", "focus-previous"]) {
        const { qtMock, workspaceMock } = init(getDefaultConfig());
        const [a, b, game] = workspaceMock.createClients(3);
        workspaceMock.activeWindow = game;
        qtMock.fireShortcut("window-toggle-floating");
        workspaceMock.activeWindow = b;
        workspaceMock.activeWindow = game;
        qtMock.fireShortcut(key);
        Assert.equal(workspaceMock.activeWindow, game, { message: key });
        qtMock.fireShortcut("window-switch-focus-floating-tiling");
        Assert.equal(workspaceMock.activeWindow, b, { message: key });
    }
});

tests.register("Full-screen window that cannot be resized is tiled once it is full-screen", 1, () => {
    const { qtMock, workspaceMock } = init(getDefaultConfig());
    const [a] = workspaceMock.createClients(1);
    const game = new MockKwinClient(new MockQmlRect(100, 100, 400, 300));
    game.fixedSize = true;
    workspaceMock.createWindows(game);
    // not tileable while it is a fixed-size window: like any floating window, only the switch key leads out of it
    qtMock.fireShortcut("focus-left");
    Assert.equal(workspaceMock.activeWindow, game);
    qtMock.fireShortcut("window-switch-focus-floating-tiling");
    Assert.equal(workspaceMock.activeWindow, a);

    workspaceMock.activeWindow = game;
    game.fullScreen = true;
    workspaceMock.activeWindow = a;
    qtMock.fireShortcut("focus-right");
    Assert.equal(workspaceMock.activeWindow, game);
    qtMock.fireShortcut("focus-left");
    Assert.equal(workspaceMock.activeWindow, a);
});

tests.register("Fixed-size game is tiled again every time it goes full-screen", 2, () => {
    const { qtMock, workspaceMock } = init(getDefaultConfig());
    const [a] = workspaceMock.createClients(1);
    const game = new MockKwinClient(new MockQmlRect(100, 100, 400, 300));
    game.fixedSize = true;
    workspaceMock.createWindows(game);
    for (let i = 0; i < 2; i++) {
        workspaceMock.activeWindow = game;
        game.fullScreen = true;
        workspaceMock.activeWindow = a;
        qtMock.fireShortcut("focus-right");
        Assert.equal(workspaceMock.activeWindow, game, { message: "tiled while full-screen, round " + i });
        game.fullScreen = false;
        workspaceMock.activeWindow = a;
        qtMock.fireShortcut("focus-right");
        Assert.equal(workspaceMock.activeWindow, a, { message: "floating again outside full-screen, round " + i });
    }
});

tests.register("Window with full-screen geometry but no full-screen flag is tiled", 1, () => {
    const { qtMock, workspaceMock } = init(getDefaultConfig());
    const [a] = workspaceMock.createClients(1);
    const game = new MockKwinClient(screen.clone());
    workspaceMock.createWindows(game);
    workspaceMock.activeWindow = a;
    qtMock.fireShortcut("focus-right");
    Assert.equal(workspaceMock.activeWindow, game);
});

tests.register("A window on two desktops for a moment is tiled again afterwards", 2, () => {
    const { workspaceMock, world } = init(getDefaultConfig());
    const [client] = workspaceMock.createClients(1);
    const desktop = client.desktops[0];
    const other = workspaceMock.desktops.find(d => d !== desktop)!;
    MockQmlTimer.deferred = true;
    try {
        client.desktops = [desktop, other]; // the Pager drags the window to another desktop
        world.do(clientManager => Assert.notTiledClient(clientManager, client));
        client.desktops = [other];
        world.do(clientManager => Assert.notTiledClient(clientManager, client)); // debounced
        MockQmlTimer.flush();
        world.do(clientManager => Assert.tiledClient(clientManager, client));
    } finally {
        MockQmlTimer.deferred = false;
    }
});

// Wine windows without a resizable frame (FL Studio in Bottles) and fixed-size games: they open floating like in niri,
// but the toggle tiles them at their own size, and they stay tiled
tests.register("Fixed-size window opens floating and the toggle tiles it", 1, () => {
    const { qtMock, workspaceMock } = init(getDefaultConfig());
    const [a] = workspaceMock.createClients(1);
    const fixed = new MockKwinClient(new MockQmlRect(100, 100, 400, 300));
    fixed.fixedSize = true;
    fixed.minSize = new MockQmlSize(400, 300);
    fixed.maxSize = new MockQmlSize(400, 300);
    workspaceMock.createWindows(fixed);
    workspaceMock.activeWindow = fixed;
    qtMock.fireShortcut("focus-left");
    Assert.equal(workspaceMock.activeWindow, fixed, { message: "floating at first" });

    qtMock.fireShortcut("window-toggle-floating");
    workspaceMock.activeWindow = fixed;
    qtMock.fireShortcut("focus-left");
    Assert.equal(workspaceMock.activeWindow, a, { message: "tiled after the toggle: focus-left reaches A" });
    const f = fixed.getActualFrameGeometry();
    Assert.equal(f.width, 400, { message: "keeps its own width" });
    Assert.equal(f.x, rectRight(a.getActualFrameGeometry()) + gapH, { message: "placed in the strip next to A" });

    // full-screen and back: it stays tiled because the user tiled it
    workspaceMock.activeWindow = fixed;
    fixed.fullScreen = true;
    fixed.fullScreen = false;
    workspaceMock.activeWindow = fixed;
    qtMock.fireShortcut("focus-left");
    Assert.equal(workspaceMock.activeWindow, a, { message: "still tiled after full-screen" });
});

tests.register("A window that opened on all desktops is tiled once it is on one desktop, and floats again on all", 6, () => {
    const { qtMock, workspaceMock, world } = init(getDefaultConfig());
    const [a] = workspaceMock.createClients(1);
    const desktop = workspaceMock.desktops[0];
    const sticky = new MockKwinClient(new MockQmlRect(100, 100, 400, 300));
    sticky.desktops = [];
    workspaceMock.createWindows(sticky);
    MockQmlTimer.deferred = true;
    try {
        world.do(clientManager => Assert.notTiledClient(clientManager, sticky));
        sticky.desktops = [desktop];
        MockQmlTimer.flush();
        world.do(clientManager => Assert.tiledClient(clientManager, sticky));
        sticky.desktops = [];
        MockQmlTimer.flush();
        world.do(clientManager => Assert.notTiledClient(clientManager, sticky));
        // still on all desktops: nothing pulls it onto one
        sticky.activitiesChanged.fire();
        MockQmlTimer.flush();
        Assert.equal(sticky.desktops.length, 0);
        world.do(clientManager => Assert.notTiledClient(clientManager, sticky));
        sticky.desktops = [desktop];
        MockQmlTimer.flush();
        world.do(clientManager => Assert.tiledClient(clientManager, sticky));
        sticky.desktops = [];
        MockQmlTimer.flush();
        world.do(clientManager => Assert.notTiledClient(clientManager, sticky));
        sticky.desktops = [desktop];
        MockQmlTimer.flush();
        world.do(clientManager => Assert.tiledClient(clientManager, sticky));
    } finally {
        MockQmlTimer.deferred = false;
    }
});

tests.register("A window floated by hand and then put on all desktops stays floating on one desktop", 2, () => {
    const { qtMock, workspaceMock, world } = init(getDefaultConfig());
    const [a, b] = workspaceMock.createClients(2);
    const desktop = workspaceMock.desktops[0];
    workspaceMock.activeWindow = b;
    qtMock.fireShortcut("window-toggle-floating");
    MockQmlTimer.deferred = true;
    try {
        world.do(clientManager => Assert.notTiledClient(clientManager, b));
        b.desktops = [];
        MockQmlTimer.flush();
        b.desktops = [desktop];
        MockQmlTimer.flush();
        world.do(clientManager => Assert.notTiledClient(clientManager, b));
    } finally {
        MockQmlTimer.deferred = false;
    }
});

tests.register("A window put on one desktop while minimized is tiled when it comes back", 3, () => {
    const { workspaceMock, world } = init(getDefaultConfig());
    workspaceMock.createClients(1);
    const sticky = new MockKwinClient(new MockQmlRect(100, 100, 400, 300));
    sticky.desktops = [];
    workspaceMock.createWindows(sticky);
    MockQmlTimer.deferred = true;
    try {
        sticky.minimized = true;
        sticky.desktops = [workspaceMock.desktops[0]];
        MockQmlTimer.flush();
        Assert.equal(sticky.minimized, true);
        world.do(clientManager => Assert.notTiledClient(clientManager, sticky));
        sticky.minimized = false;
        MockQmlTimer.flush();
        world.do(clientManager => Assert.tiledClient(clientManager, sticky));
    } finally {
        MockQmlTimer.deferred = false;
    }
});
