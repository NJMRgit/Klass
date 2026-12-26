// The optional Advanced setting rememberColumnWidth: an app's column reopens at the width it was closed with.
{
    function openApp(workspaceMock: MockWorkspace, resourceClass: string, width = 300) {
        const client = new MockKwinClient(new MockQmlRect(10, 10, width, 200));
        client.x11 = false;
        client.resourceClass = resourceClass;
        client.resourceName = resourceClass;
        workspaceMock.createWindows(client);
        return client;
    }

    tests.register("Remember column width: an app closed with Meta+F opens expanded again", 5, () => {
        const config = getDefaultConfig();
        config.rememberColumnWidth = true;
        const { qtMock, workspaceMock } = init(config);
        const [left, browser, right] = workspaceMock.createClientsWithWidths(300, 300, 300);
        browser.x11 = false;
        browser.resourceClass = "remembered-browser";
        browser.resourceName = "remembered-browser";
        workspaceMock.activeWindow = browser;
        qtMock.fireShortcut("column-width-maximize");
        Assert.equal(browser.getActualFrameGeometry().width, tilingArea.width);

        workspaceMock.removeWindow(browser);
        const reopened = openApp(workspaceMock, "remembered-browser");
        Assert.equal(reopened.getActualFrameGeometry().width, tilingArea.width);
        Assert.equal(left.getActualFrameGeometry().width, 300);
        Assert.equal(right.getActualFrameGeometry().width, 300);

        qtMock.fireShortcut("column-width-maximize");
        Assert.equal(reopened.getActualFrameGeometry().width, 300, { message: "Meta+F goes back to the width before it" });
    });

    tests.register("Remember column width: a custom column width reopens", 4, () => {
        const config = getDefaultConfig();
        config.rememberColumnWidth = true;
        const { qtMock, workspaceMock } = init(config);
        const browser = openApp(workspaceMock, "remembered-width");
        workspaceMock.activeWindow = browser;
        qtMock.fireShortcut("column-width-increase");
        const width = browser.getActualFrameGeometry().width;
        Assert.assert(width !== 300, { message: "the shortcut changed the width" });

        workspaceMock.removeWindow(browser);
        const reopened = openApp(workspaceMock, "remembered-width");
        Assert.equal(reopened.getActualFrameGeometry().width, width);
        workspaceMock.activeWindow = reopened;
        qtMock.fireShortcut("column-width-decrease");
        Assert.equal(reopened.getActualFrameGeometry().width, 300);
    });

    tests.register("Remember column width: an explicit window rule wins", 3, () => {
        const config = getDefaultConfig();
        config.rememberColumnWidth = true;
        config.windowRules = JSON.stringify([{ class: "remembered-rule", width: "420px" }]);
        const { qtMock, workspaceMock } = init(config);
        const browser = openApp(workspaceMock, "remembered-rule");
        workspaceMock.activeWindow = browser;
        qtMock.fireShortcut("column-width-maximize");
        Assert.equal(browser.getActualFrameGeometry().width, tilingArea.width);

        workspaceMock.removeWindow(browser);
        const reopened = openApp(workspaceMock, "remembered-rule");
        Assert.equal(reopened.getActualFrameGeometry().width, 420);
        Assert.assert(reopened.getActualFrameGeometry().width !== tilingArea.width);
    });

    tests.register("Remember column width: off by default", 2, () => {
        timeControl(addTime => {
            const config = getDefaultConfig();
            const { qtMock, workspaceMock } = init(config);
            const browser = openApp(workspaceMock, "not-remembered");
            workspaceMock.activeWindow = browser;
            qtMock.fireShortcut("column-width-maximize");
            workspaceMock.removeWindow(browser);
            // let Klass's short app-restart slot expire so this tests rememberColumnWidth, not the restart slot
            addTime(11000);
            const reopened = openApp(workspaceMock, "not-remembered");
            Assert.equal(reopened.getActualFrameGeometry().width, 300);
        });
    });

    tests.register("Remember column width: survives a state reload", 2, () => {
        const config = getDefaultConfig();
        config.rememberColumnWidth = true;
        const { qtMock, workspaceMock, world } = init(config);
        const browser = openApp(workspaceMock, "remembered-reload");
        workspaceMock.activeWindow = browser;
        qtMock.fireShortcut("column-width-maximize");
        workspaceMock.removeWindow(browser);
        const json = JSON.stringify(world.captureLayout());
        world.destroy();
        new World(config, null, Klass.parseState(json));

        const reopened = openApp(workspaceMock, "remembered-reload");
        Assert.equal(reopened.getActualFrameGeometry().width, tilingArea.width);
        Assert.assert((Klass.parseState(json)?.rememberedColumns ?? {})["remembered-reload"] !== undefined, { message: "saved in the layout state" });
    });

    tests.register("Remember column width: a floating dialog does not overwrite its parent's width", 4, () => {
        const config = getDefaultConfig();
        config.rememberColumnWidth = true;
        const { qtMock, workspaceMock } = init(config);
        const parent = openApp(workspaceMock, "remembered-parent");
        workspaceMock.activeWindow = parent;
        qtMock.fireShortcut("column-width-maximize");
        Assert.equal(parent.getActualFrameGeometry().width, tilingArea.width);

        const dialog = new MockKwinClient(new MockQmlRect(50, 50, 200, 150), parent);
        dialog.x11 = false;
        dialog.resourceClass = "remembered-dialog";
        dialog.resourceName = "remembered-dialog";
        workspaceMock.createWindows(dialog);
        workspaceMock.removeWindow(dialog);

        const reopened = openApp(workspaceMock, "remembered-dialog");
        Assert.equal(reopened.getActualFrameGeometry().width, 300);
        Assert.equal(parent.getActualFrameGeometry().width, tilingArea.width);
    });

    tests.register("Remember column width: an app class named like an Object property", 4, () => {
        const config = getDefaultConfig();
        config.rememberColumnWidth = true;
        const { qtMock, workspaceMock } = init(config);
        const browser = openApp(workspaceMock, "constructor");
        Assert.equal(browser.getActualFrameGeometry().width, 300);
        workspaceMock.activeWindow = browser;
        qtMock.fireShortcut("column-width-maximize");
        workspaceMock.removeWindow(browser);
        const reopened = openApp(workspaceMock, "constructor");
        Assert.equal(reopened.getActualFrameGeometry().width, tilingArea.width);
        Assert.assert(Number.isFinite(reopened.getActualFrameGeometry().width));
    });

    tests.register("Remember column width: leaving full-screen keeps the restored width", 4, () => {
        const config = getDefaultConfig();
        config.rememberColumnWidth = true;
        const { qtMock, workspaceMock } = init(config);
        const browser = openApp(workspaceMock, "remembered-fullscreen");
        workspaceMock.activeWindow = browser;
        qtMock.fireShortcut("column-width-maximize");
        workspaceMock.removeWindow(browser);

        const full = new MockKwinClient(new MockQmlRect(10, 10, 300, 200));
        full.x11 = false;
        full.resourceClass = "remembered-fullscreen";
        full.resourceName = "remembered-fullscreen";
        full.fullScreen = true;
        workspaceMock.createWindows(full);
        workspaceMock.activeWindow = full;
        full.fullScreen = false;
        Assert.equal(full.getActualFrameGeometry().width, tilingArea.width);
        Assert.assert(Number.isFinite(full.getActualFrameGeometry().width));
    });

    tests.register("Remember column width: closing while minimized keeps the width", 3, () => {
        const config = getDefaultConfig();
        config.rememberColumnWidth = true;
        const { qtMock, workspaceMock } = init(config);
        const browser = openApp(workspaceMock, "remembered-minimized");
        workspaceMock.activeWindow = browser;
        qtMock.fireShortcut("column-width-maximize");
        browser.minimized = true;
        workspaceMock.removeWindow(browser);

        const reopened = openApp(workspaceMock, "remembered-minimized");
        Assert.equal(reopened.getActualFrameGeometry().width, tilingArea.width);
        Assert.assert(Number.isFinite(reopened.getActualFrameGeometry().width));
    });

    tests.register("Remember column width: malformed saved state is rejected", 5, () => {
        const config = getDefaultConfig();
        config.rememberColumnWidth = true;
        const { workspaceMock, world } = init(config);
        const json = JSON.stringify({
            columns: [],
            rememberedColumns: {
                "remembered-bad-gap": { width: 800, fixed: false, setByUser: true, areaWidth: 800, gap: -800 },
                "remembered-bad-options": { width: 400, fixed: false, setByUser: false, areaWidth: 800, gap: 16, beforeMaximize: -1, presetIndex: 1.5 },
                "remembered-good": { width: 400, fixed: false, setByUser: true, areaWidth: 800, gap: 16 },
            },
        });
        const parsed = Klass.parseState(json);
        Assert.equal(parsed?.rememberedColumns?.["remembered-bad-gap"], undefined);
        Assert.equal(parsed?.rememberedColumns?.["remembered-bad-options"]?.beforeMaximize, undefined);
        Assert.equal(parsed?.rememberedColumns?.["remembered-bad-options"]?.presetIndex, undefined);
        world.destroy();
        new World(config, null, parsed);
        const bad = openApp(workspaceMock, "remembered-bad-gap");
        Assert.assert(Number.isFinite(bad.getActualFrameGeometry().width));
        Assert.equal(bad.getActualFrameGeometry().width, 300);
    });

    tests.register("Remember column width: falls back to the resource name", 2, () => {
        const config = getDefaultConfig();
        config.rememberColumnWidth = true;
        const { qtMock, workspaceMock } = init(config);
        const browser = new MockKwinClient(new MockQmlRect(10, 10, 300, 200));
        browser.x11 = false;
        browser.resourceClass = "";
        browser.resourceName = "remembered-resource-name";
        workspaceMock.createWindows(browser);
        workspaceMock.activeWindow = browser;
        qtMock.fireShortcut("column-width-maximize");
        Assert.equal(browser.getActualFrameGeometry().width, tilingArea.width);
        workspaceMock.removeWindow(browser);

        const reopened = new MockKwinClient(new MockQmlRect(10, 10, 300, 200));
        reopened.x11 = false;
        reopened.resourceClass = "";
        reopened.resourceName = "remembered-resource-name";
        workspaceMock.createWindows(reopened);
        Assert.equal(reopened.getActualFrameGeometry().width, tilingArea.width);
    });

    tests.register("Remember column width: off ignores saved columns", 2, () => {
        const config = getDefaultConfig();
        const { workspaceMock, world } = init(config);
        const json = JSON.stringify({
            columns: [],
            rememberedColumns: {
                "remembered-off": { width: tilingArea.width, fixed: false, setByUser: true, areaWidth: tilingArea.width, gap: gapH },
            },
        });
        world.destroy();
        new World(config, null, Klass.parseState(json));

        const reopened = openApp(workspaceMock, "remembered-off");
        Assert.equal(reopened.getActualFrameGeometry().width, 300);
        Assert.assert(Number.isFinite(reopened.getActualFrameGeometry().width));
    });
}
