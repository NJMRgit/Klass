tests.register("A restored minimized window returns to its old column", 2, () => {
    const { workspaceMock } = init(getDefaultConfig());
    const [a, b, c] = workspaceMock.createClients(3);
    function order() {
        return [a, b, c].map(client => client.getActualFrameGeometry().x).every((x, i, xs) => i === 0 || xs[i - 1] < x);
    }
    Assert.assert(order());

    for (const client of [b, a, c]) {
        client.minimized = true;
        client.minimized = false;
        Assert.assert(order(), { message: "the window should be back between its neighbours" });
    }
});

tests.register("A window that is minimized when Klass sees it stays minimized and is tiled when it returns", 2, () => {
    const { workspaceMock, world } = init(getDefaultConfig());
    const [a] = workspaceMock.createClients(1);
    const tray = new MockKwinClient(new MockQmlRect(0, 0, 300, 200));
    tray.minimized = true;
    workspaceMock.createWindows(tray);
    Assert.assert(tray.minimized, { message: "an app that starts minimized is not popped up" });
    world.do(clientManager => Assert.notTiledClient(clientManager, tray));
    tray.minimized = false;
    world.do(clientManager => Assert.tiledClient(clientManager, tray));
    Assert.assert(a.getActualFrameGeometry().width > 0);
});
