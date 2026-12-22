tests.register("tiledKeepBelow", 10, () => {
    const config = getDefaultConfig();
    config.tiledKeepBelow = true;
    config.floatingKeepAbove = false;
    const { qtMock, workspaceMock, world } = init(config);

    const pinGeometry = new MockQmlRect(0, 0, 200, screen.height);

    const [client] = workspaceMock.createClients(1);
    world.do((clientManager, desktopManager) => {
        Assert.assert(clientManager.findTiledWindow(client) !== null);
    });
    Assert.assert(client.keepBelow);
    Assert.assert(!client.keepAbove);

    qtMock.fireShortcut("window-toggle-floating");
    world.do((clientManager, desktopManager) => {
        Assert.assert(clientManager.findTiledWindow(client) === null);
    });
    Assert.assert(!client.keepBelow);
    Assert.assert(!client.keepAbove);

    client.pin(pinGeometry);
    world.do((clientManager, desktopManager) => {
        Assert.assert(clientManager.findTiledWindow(client) === null);
    });
    Assert.assert(!client.keepBelow);
    Assert.assert(!client.keepAbove);

    client.unpin();
    world.do((clientManager, desktopManager) => {
        Assert.assert(clientManager.findTiledWindow(client) === null);
    });
    Assert.assert(!client.keepBelow);
    Assert.assert(!client.keepAbove);

    qtMock.fireShortcut("window-toggle-floating");
    world.do((clientManager, desktopManager) => {
        Assert.assert(clientManager.findTiledWindow(client) !== null);
    });
    Assert.assert(client.keepBelow);
    Assert.assert(!client.keepAbove);

    client.pin(pinGeometry);
    world.do((clientManager, desktopManager) => {
        Assert.assert(clientManager.findTiledWindow(client) === null);
    });
    Assert.assert(!client.keepBelow);
    Assert.assert(!client.keepAbove);

    qtMock.fireShortcut("window-toggle-floating");
    world.do((clientManager, desktopManager) => {
        Assert.assert(clientManager.findTiledWindow(client) !== null);
    });
    Assert.assert(client.keepBelow);
    Assert.assert(!client.keepAbove);
});

tests.register("floatingKeepAbove", 10, () => {
    const config = getDefaultConfig();
    config.tiledKeepBelow = false;
    config.floatingKeepAbove = true;
    const { qtMock, workspaceMock, world } = init(config);

    const pinGeometry = new MockQmlRect(0, 0, 200, screen.height);

    const [client] = workspaceMock.createClients(1);
    world.do((clientManager, desktopManager) => {
        Assert.assert(clientManager.findTiledWindow(client) !== null);
    });
    Assert.assert(!client.keepBelow);
    Assert.assert(!client.keepAbove);

    qtMock.fireShortcut("window-toggle-floating");
    world.do((clientManager, desktopManager) => {
        Assert.assert(clientManager.findTiledWindow(client) === null);
    });
    Assert.assert(!client.keepBelow);
    Assert.assert(client.keepAbove);

    client.pin(pinGeometry);
    world.do((clientManager, desktopManager) => {
        Assert.assert(clientManager.findTiledWindow(client) === null);
    });
    Assert.assert(!client.keepBelow);
    Assert.assert(client.keepAbove);

    client.unpin();
    world.do((clientManager, desktopManager) => {
        Assert.assert(clientManager.findTiledWindow(client) === null);
    });
    Assert.assert(!client.keepBelow);
    Assert.assert(client.keepAbove);

    qtMock.fireShortcut("window-toggle-floating");
    world.do((clientManager, desktopManager) => {
        Assert.assert(clientManager.findTiledWindow(client) !== null);
    });
    Assert.assert(!client.keepBelow);
    Assert.assert(!client.keepAbove);

    client.pin(pinGeometry);
    world.do((clientManager, desktopManager) => {
        Assert.assert(clientManager.findTiledWindow(client) === null);
    });
    Assert.assert(!client.keepBelow);
    Assert.assert(client.keepAbove);

    qtMock.fireShortcut("window-toggle-floating");
    world.do((clientManager, desktopManager) => {
        Assert.assert(clientManager.findTiledWindow(client) !== null);
    });
    Assert.assert(!client.keepBelow);
    Assert.assert(!client.keepAbove);
});

tests.register("No layering", 10, () => {
    const config = getDefaultConfig();
    config.tiledKeepBelow = false;
    config.floatingKeepAbove = false;
    // In this mode, Karousel shouldn't change keepBelow or keepAbove.
    // Except when tiling a window, keepAbove should still be cleared.

    const pinGeometry = new MockQmlRect(0, 0, 200, screen.height);

    const testCases = [
        { keepBelow: false, keepAbove: false },
        { keepBelow: false, keepAbove: true },
        { keepBelow: true,  keepAbove: false },
        // both true cannot happen: KWin makes them exclusive
    ];

    for (const testCase of testCases) {
        const assertOptions = { message: JSON.stringify(testCase) };

        const { qtMock, workspaceMock, world } = init(config);

        const [client] = workspaceMock.createClients(1);
        client.keepBelow = testCase.keepBelow;
        client.keepAbove = testCase.keepAbove;

        world.do((clientManager, desktopManager) => {
            Assert.assert(clientManager.findTiledWindow(client) !== null, assertOptions);
        });
        Assert.equal(client.keepBelow, testCase.keepBelow, assertOptions);
        Assert.equal(client.keepAbove, testCase.keepAbove, assertOptions);

        qtMock.fireShortcut("window-toggle-floating");
        world.do((clientManager, desktopManager) => {
            Assert.assert(clientManager.findTiledWindow(client) === null, assertOptions);
        });
        Assert.equal(client.keepBelow, testCase.keepBelow, assertOptions);
        Assert.equal(client.keepAbove, testCase.keepAbove, assertOptions);

        client.pin(pinGeometry);
        world.do((clientManager, desktopManager) => {
            Assert.assert(clientManager.findTiledWindow(client) === null, assertOptions);
        });
        Assert.equal(client.keepBelow, testCase.keepBelow, assertOptions);
        Assert.equal(client.keepAbove, testCase.keepAbove, assertOptions);

        client.unpin();
        world.do((clientManager, desktopManager) => {
            Assert.assert(clientManager.findTiledWindow(client) === null, assertOptions);
        });
        Assert.equal(client.keepBelow, testCase.keepBelow, assertOptions);
        Assert.equal(client.keepAbove, testCase.keepAbove, assertOptions);

        qtMock.fireShortcut("window-toggle-floating");
        world.do((clientManager, desktopManager) => {
            Assert.assert(clientManager.findTiledWindow(client) !== null, assertOptions);
        });
        Assert.equal(client.keepBelow, testCase.keepBelow, assertOptions);
        Assert.assert(!client.keepAbove, assertOptions);
        client.keepAbove = testCase.keepAbove;

        client.pin(pinGeometry);
        world.do((clientManager, desktopManager) => {
            Assert.assert(clientManager.findTiledWindow(client) === null, assertOptions);
        });
        Assert.equal(client.keepBelow, testCase.keepBelow, assertOptions);
        Assert.equal(client.keepAbove, testCase.keepAbove, assertOptions);

        qtMock.fireShortcut("window-toggle-floating");
        world.do((clientManager, desktopManager) => {
            Assert.assert(clientManager.findTiledWindow(client) !== null, assertOptions);
        });
        Assert.equal(client.keepBelow, testCase.keepBelow, assertOptions);
        Assert.assert(!client.keepAbove, assertOptions);
    }
});

tests.register("keepAbove that the user sets on a tiled window stays when the focus moves", 10, () => {
    const config = getDefaultConfig();
    config.tiledKeepBelow = true;
    config.floatingKeepAbove = true;
    const { workspaceMock, world } = init(config);

    const [first, second] = workspaceMock.createClients(2);
    Assert.assert(first.keepBelow && !first.keepAbove);

    first.keepAbove = true; // the user, from the title bar menu
    Assert.assert(first.keepAbove);
    for (let i = 0; i < 3; i++) {
        workspaceMock.activeWindow = second;
        Assert.assert(first.keepAbove, { message: "still above after the focus moved away" });
        Assert.assert(second.keepBelow && !second.keepAbove);
        workspaceMock.activeWindow = first;
        Assert.assert(first.keepAbove, { message: "still above after the focus came back" });
    }

    first.keepAbove = false; // the user turns it off: Klass's own layering again
    Assert.assert(first.keepBelow && !first.keepAbove);
    workspaceMock.activeWindow = second;
    Assert.assert(first.keepBelow && !first.keepAbove);
    world.destroy();
});
