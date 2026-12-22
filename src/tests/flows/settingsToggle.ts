function createSettingsWindow() {
    const client = new MockKwinClient(new MockQmlRect(5, 5, 400, 300));
    client.resourceClass = "kcm_klass";
    client.caption = "kcmshell6";
    return client;
}

tests.register("Settings shortcut starts the settings window when none is open", 1, () => {
    const { qtMock, workspaceMock } = init(getDefaultConfig());
    workspaceMock.createClients(1);
    const before = getSettingsOpenedForTests();
    qtMock.fireShortcut("settings-toggle");
    Assert.equal(getSettingsOpenedForTests(), before + 1);
});

tests.register("Settings shortcut closes the settings window", 1, () => {
    const { qtMock, workspaceMock } = init(getDefaultConfig());
    workspaceMock.createClients(1);
    const settings = createSettingsWindow();
    let closed = 0;
    settings.closeWindow = () => { closed++; };
    workspaceMock.createWindows(settings);
    const before = getSettingsOpenedForTests();
    qtMock.fireShortcut("settings-toggle");
    Assert.equal(closed, 1);
    Assert.equal(getSettingsOpenedForTests(), before);
});

tests.register("The settings window floats centered above the strip with the focus", 1, () => {
    const { workspaceMock, world } = init(getDefaultConfig());
    const [other] = workspaceMock.createClients(1);
    const settings = createSettingsWindow();
    workspaceMock.createWindows(settings);
    world.do((clientManager) => {
        Assert.notTiledClient(clientManager, settings);
    });
    Assert.equal(settings.keepAbove, true);
    Assert.equal(workspaceMock.activeWindow, settings);
    const frame = settings.getActualFrameGeometry();
    const center = (rect: MockQmlRect) => [Math.round(rect.x + rect.width / 2), Math.round(rect.y + rect.height / 2)];
    const area = workspaceMock.clientArea(ClientAreaOption.PlacementArea, workspaceMock.activeScreen, workspaceMock.currentDesktop);
    Assert.equalArrays(center(frame), center(area as MockQmlRect));
    Assert.assert(other.keepAbove === false);
});

tests.register("Settings shortcut pressed again while the settings window starts does not start another", 1, () => {
    const { qtMock, workspaceMock } = init(getDefaultConfig());
    workspaceMock.createClients(1);
    const before = getSettingsOpenedForTests();
    qtMock.fireShortcut("settings-toggle");
    qtMock.fireShortcut("settings-toggle");
    qtMock.fireShortcut("settings-toggle");
    Assert.equal(getSettingsOpenedForTests(), before + 1);
});

tests.register("Settings shortcut starts the settings window again after it was closed", 1, () => {
    const { qtMock, workspaceMock } = init(getDefaultConfig());
    workspaceMock.createClients(1);
    const before = getSettingsOpenedForTests();
    qtMock.fireShortcut("settings-toggle");
    const settings = createSettingsWindow();
    workspaceMock.createWindows(settings);
    workspaceMock.removeWindow(settings);
    qtMock.fireShortcut("settings-toggle");
    Assert.equal(getSettingsOpenedForTests(), before + 2);
});

tests.register("Settings shortcut starts the settings window again when the first start never showed a window", 1, () => {
    const { qtMock, workspaceMock } = init(getDefaultConfig());
    workspaceMock.createClients(1);
    const before = getSettingsOpenedForTests();
    const realNow = Date.now;
    try {
        const start = realNow();
        Date.now = () => start;
        qtMock.fireShortcut("settings-toggle");
        Date.now = () => start + 11000;
        qtMock.fireShortcut("settings-toggle");
    } finally {
        Date.now = realNow;
    }
    Assert.equal(getSettingsOpenedForTests(), before + 2);
});
