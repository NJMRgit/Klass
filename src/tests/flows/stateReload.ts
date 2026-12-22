// The script is unloaded and loaded again when Klass mode is left and entered (klass-mode): the windows stay, and the
// layout state that is not in them comes back from the saved JSON.
{
    function reload(config: Config, world: World) {
        const json = JSON.stringify(world.captureLayout());
        world.destroy();
        return new World(config, null, Klass.parseState(json));
    }

    tests.register("State reload keeps a floated window floating", 5, () => {
        const config = getDefaultConfig();
        const { qtMock, workspaceMock, world } = init(config);
        const [a, b, c] = workspaceMock.createClientsWithWidths(300, 300, 300);
        workspaceMock.activeWindow = b;
        qtMock.fireShortcut("window-toggle-floating");
        b.fullScreen = true;
        const frame = b.getActualFrameGeometry();
        const others = [a.getActualFrameGeometry().x, c.getActualFrameGeometry().x];
        reload(config, world);
        Assert.assert(b.fullScreen, { message: "still full-screen" });
        Assert.equalRects(b.getActualFrameGeometry(), frame);
        // it is floating: the others fill the strip without it
        Assert.equalArrays([a.getActualFrameGeometry().x, c.getActualFrameGeometry().x], others);
        Assert.equalRects(b.getActualFrameGeometry(), frame);
    });

    tests.register("State capture without a stamp repeats exactly, so the periodic save can tell nothing changed", 3, () => {
        const config = getDefaultConfig();
        const { workspaceMock, world } = init(config);
        const clients = workspaceMock.createClientsWithWidths(300, 300);
        // the windows are tiled somewhere other than where they were: they have an own frame
        const first = JSON.stringify(world.captureLayout(0));
        Assert.assert(world.captureLayout(0).ownFrames!.length > 0 && clients.length === 2, { message: "own frames to save" });
        Assert.equal(JSON.stringify(world.captureLayout(0)), first);
        Assert.assert(world.captureLayout().ownFrames!.every(frame => frame.at > 0), { message: "the save at exit is stamped" });
    });

    tests.register("State reload keeps a column wider than the screen", 5, () => {
        const config = getDefaultConfig();
        const { qtMock, workspaceMock, world } = init(config, { width: 800, height: 600 });
        const [a, b] = workspaceMock.createClientsWithWidths(300, 300);
        workspaceMock.activeWindow = a;
        for (let i = 0; i < 12; i++) {
            qtMock.fireShortcut("column-width-increase");
        }
        const widths = [a, b].map(client => client.getActualFrameGeometry().width);
        Assert.assert(widths[0] > 800, { message: "wider than the screen: " + widths[0] });
        reload(config, world);
        Assert.equalArrays([a, b].map(client => client.getActualFrameGeometry().width), widths);
    });

    // KWin answers a frame set later than the new world sets its own: a reload must not send the windows to their own
    // (pre-tiling) frames in between, or a column takes that stale width
    tests.register("State reload does not move the windows in between", 5, () => {
        const config = getDefaultConfig();
        const { workspaceMock, world } = init(config);
        const clients = workspaceMock.createClientsWithWidths(300, 400, 500);
        let moved = 0;
        for (const client of clients) {
            client.frameGeometryChanged.connect(() => { moved++; });
        }
        const widths = clients.map(client => client.getActualFrameGeometry().width);
        const json = JSON.stringify(world.captureLayout());
        world.destroy(true);
        Assert.equal(moved, 0, { message: "no frame changed while the world was taken down" });
        new World(config, null, Klass.parseState(json));
        Assert.equalArrays(clients.map(client => client.getActualFrameGeometry().width), widths);
    });

    tests.register("State reload keeps a resized height", 5, () => {
        const config = getDefaultConfig();
        config.presetHeights = "25%, 50%, 75%";
        const { qtMock, workspaceMock, world } = init(config);
        const [a, b] = workspaceMock.createClientsWithWidths(300, 300);
        workspaceMock.activeWindow = b;
        qtMock.fireShortcut("window-consume-or-expel-left"); // a b in one column
        qtMock.fireShortcut("window-height-cycle-presets");
        const heights = [a.getActualFrameGeometry().height, b.getActualFrameGeometry().height];
        Assert.assert(heights[0] !== heights[1], { message: "different heights" });
        reload(config, world);
        Assert.equal(a.getActualFrameGeometry().height, heights[0]);
        Assert.equal(b.getActualFrameGeometry().height, heights[1]);
    });

    tests.register("State reload keeps the scroll and the focused window", 5, () => {
        const config = getDefaultConfig();
        const { qtMock, workspaceMock, world } = init(config);
        const clients = workspaceMock.createClientsWithWidths(300, 300, 300, 300, 300, 300, 300, 300);
        workspaceMock.activeWindow = clients[0];
        workspaceMock.activeWindow = clients[5];
        const xs = clients.map(client => client.getActualFrameGeometry().x);
        reload(config, world);
        Assert.assert(Workspace.activeWindow === clients[5]);
        Assert.equalArrays(clients.map(client => client.getActualFrameGeometry().x), xs, { message: "the view is where it was" });
    });

    // niri's update_config: nothing that has no say over the layout resizes a column; proportional widths are resolved
    // again against a new area or gaps, pixel widths stay; a changed preset list drops the preset index
    function mixedColumns(config: Config) {
        const { qtMock, workspaceMock, world } = init(config, { width: 1920, height: 1080 });
        const [a, b, c, d] = workspaceMock.createClientsWithWidths(300, 300, 300, 300);
        const focus = (w: MockKwinClient) => { workspaceMock.activeWindow = w; };
        focus(a);
        qtMock.fireShortcut("cycle-preset-widths");
        focus(b);
        qtMock.fireShortcut("cycle-preset-widths");
        qtMock.fireShortcut("cycle-preset-widths");
        focus(c);
        workspaceMock.resizeWindow(c, true, false, false, new MockQmlSize(37, 0), new MockQmlSize(37, 0));
        focus(d);
        qtMock.fireShortcut("column-width-maximize");
        return { qtMock, workspaceMock, world, clients: [a, b, c, d] };
    }
    const widthsOf = (clients: MockKwinClient[]) => clients.map(c => Math.round(c.getActualFrameGeometry().width));

    tests.register("State reload with an unrelated setting changed resizes no column", 3, () => {
        const config = getDefaultConfig();
        const { world, clients } = mixedColumns(config);
        const before = widthsOf(clients);
        Assert.assert(new Set(before).size >= 3, { message: "the columns have different widths" });
        const next = Object.assign({}, config, { manualScrollStep: 300, cursorFollowsFocus: true, cornerRadius: 6 });
        reload(next, world);
        Assert.equalArrays(widthsOf(clients), before);
    });

    tests.register("State reload with other preset widths keeps the widths and goes on from them", 3, () => {
        const config = getDefaultConfig();
        const { qtMock, workspaceMock, world, clients } = mixedColumns(config);
        const before = widthsOf(clients);
        const next = Object.assign({}, config, { presetWidths: "25%, 75%" });
        reload(next, world);
        Assert.equalArrays(widthsOf(clients), before);
        workspaceMock.activeWindow = clients[0];
        qtMock.fireShortcut("cycle-preset-widths");
        Assert.equal(Math.round(clients[0].getActualFrameGeometry().width), Math.floor(0.75 * (1920 - 32 + 8) - 8), { message: "the next preset wider than the width the column has" });
    });

    tests.register("State reload with other gaps resolves proportional widths again and keeps pixel widths", 3, () => {
        const config = getDefaultConfig();
        const { world, clients } = mixedColumns(config);
        const before = widthsOf(clients);
        const next = Object.assign({}, config, { gapsOuterLeft: 100, gapsOuterRight: 100, gapsInnerHorizontal: 40 });
        reload(next, world);
        const after = widthsOf(clients);
        Assert.equal(after[2], before[2], { message: "the pixel width stays" });
        const area = 1920 - 200;
        Assert.equal(after[3], area, { message: "the full-width column fills the new area" });
        Assert.equal(after[0], Math.round((before[0] + 8) / (1920 - 32 + 8) * (area + 40) - 40), { message: "a share of the area stays a share" });
    });
}
