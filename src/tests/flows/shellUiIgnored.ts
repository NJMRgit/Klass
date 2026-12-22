// Plasma's own windows (panel settings, edit mode toolbars) are never windows for Klass's keys, grid or overview
tests.register("Plasma's own windows ignore Klass's window keys", 1, () => {
    const keys = [
        "window-toggle-floating", "window-move-left", "window-move-right", "window-move-up", "window-move-down",
        "window-move-to-next-desktop", "window-move-to-floating", "window-move-to-tiling", "grid-scroll-focused",
        "column-center-visible", "cycle-preset-widths", "column-width-increase", "window-height-increase",
        "window-height-cycle-presets", "window-toggle-fullscreen", "window-maximize-to-edges", "window-move-to-monitor-next", "window-move-to-desktop-2", "column-width-maximize",
    ];
    for (const resourceClass of ["org.kde.plasmashell", "plasmashell"]) {
        for (const props of [{ noBorder: true }, { dialog: true, normalWindow: false, noBorder: true }]) {
            const { qtMock, workspaceMock, world } = init(getDefaultConfig());
            workspaceMock.createClients(2);
            const frame = new MockQmlRect(400, 300, 350, 250);
            const panel = new MockKwinClient(frame);
            panel.resourceClass = resourceClass;
            Object.assign(panel, props);
            workspaceMock.createWindows(panel);
            workspaceMock.activeWindow = panel;
            for (const key of keys) {
                try {
                    qtMock.fireShortcut(key);
                } catch (e) {
                    // an unknown shortcut name in this build is not a failure of the test
                }
                Assert.equalRects(panel.getActualFrameGeometry(), frame, { message: key + " " + resourceClass });
                world.do((clientManager) => {
                    Assert.notTiledClient(clientManager, panel, { message: key });
                    Assert.assert(!clientManager.isFloating(panel), { message: "not floating after " + key });
                });
            }
            Assert.assert(workspaceMock.activeWindow === panel, { message: "keeps the focus" });
        }
    }
});

tests.register("Plasma's own windows are not in the overview, a normal dialog still toggles", 1, () => {
    const { qtMock, workspaceMock, world } = init(getDefaultConfig());
    overviewCalls.length = 0;
    workspaceMock.createClients(2);
    const panel = new MockKwinClient(new MockQmlRect(400, 300, 350, 250));
    panel.resourceClass = "org.kde.plasmashell";
    panel.noBorder = true;
    const dialog = new MockKwinClient(new MockQmlRect(100, 100, 300, 200));
    dialog.resourceClass = "otherapp";
    workspaceMock.createWindows(panel, dialog);
    qtMock.fireShortcut("overview");
    Assert.assert(!JSON.stringify(overviewLastLayout()).includes('"' + String(panel.internalId) + '"'), { message: "panel not in the overview" });
    workspaceMock.activeWindow = dialog;
    world.do((clientManager) => {
        Assert.assert(clientManager.findTiledWindow(dialog) !== null, { message: "the dialog is tiled" });
    });
    qtMock.fireShortcut("window-toggle-floating");
    world.do((clientManager) => {
        Assert.assert(clientManager.isFloating(dialog), { message: "the dialog toggled to floating" });
    });
});

tests.register("An app's utility window still toggles and moves like before", 1, () => {
    const { qtMock, workspaceMock, world } = init(getDefaultConfig());
    workspaceMock.createClients(1);
    const palette = new MockKwinClient(new MockQmlRect(100, 100, 200, 300));
    palette.resourceClass = "krita";
    Object.assign(palette, { normalWindow: false, dialog: false });
    workspaceMock.createWindows(palette);
    workspaceMock.activeWindow = palette;
    world.do((clientManager) => {
        Assert.assert(clientManager.isFloating(palette), { message: "floating from the start" });
    });
    qtMock.fireShortcut("window-toggle-floating");
    world.do((clientManager) => {
        Assert.assert(clientManager.findTiledWindow(palette) !== null, { message: "toggled to tiled" });
    });
    qtMock.fireShortcut("window-toggle-floating");
    world.do((clientManager) => {
        Assert.assert(clientManager.isFloating(palette), { message: "toggled back to floating" });
    });
});

tests.register("A Plasma settings window with a title bar floats like any window", 1, () => {
    for (const hideTitlebars of [false, true]) {
    // with hidden title bars the tiled window has noBorder set by Klass, which must not make it Plasma's shell
        const { qtMock, workspaceMock, world } = init({ ...getDefaultConfig(), hideTitlebars: hideTitlebars });
        workspaceMock.createClients(1);
        for (const resourceClass of ["org.kde.plasmashell", "plasmashell"]) {
            const settings = new MockKwinClient(new MockQmlRect(200, 100, 600, 500));
            settings.resourceClass = resourceClass;
            workspaceMock.createWindows(settings);
            workspaceMock.activeWindow = settings;
            world.do((clientManager) => {
                Assert.assert(clientManager.isFloating(settings), { message: "floating from the start " + resourceClass });
            });
            qtMock.fireShortcut("window-toggle-floating");
            world.do((clientManager) => {
                Assert.assert(clientManager.findTiledWindow(settings) !== null, { message: "toggled to tiled " + resourceClass });
            });
            qtMock.fireShortcut("window-toggle-floating");
            world.do((clientManager) => {
                Assert.assert(clientManager.isFloating(settings), { message: "toggled back to floating " + resourceClass + " hideTitlebars " + hideTitlebars });
            });
        }
    }
});
