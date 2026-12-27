// issue 1: every output has a strip of columns of its own, like niri's monitors
{
    const right = () => new MockQmlRect(800, 0, 800, 600);

    function setup(config = getDefaultConfig()) {
        const result = init(config);
        result.workspaceMock.setOutputs(["DP-1", screen], ["DP-2", right()]);
        return result;
    }

    // a window that opens on the second output
    function openOnRight(workspaceMock: MockWorkspace, width = 300) {
        const [client] = workspaceMock.createClientsWithFrames(new MockQmlRect(900, 100, width, 300));
        return client;
    }

    // where a client is in its strip: a parked one is moved sideways to stay below its own output (Desktop.getParkShift)
    function stripX(client: MockKwinClient) {
        return (Workspace as MockWorkspace).placeInStrip(client.getActualFrameGeometry()).x;
    }

    function inside(client: MockKwinClient, rect: MockQmlRect, message: string) {
        const frame = client.getActualFrameGeometry();
        Assert.assert(frame.x >= rect.x && rectRight(frame) <= rectRight(rect), { message: message + ": " + JSON.stringify([frame.x, frame.width]) + " is not in " + JSON.stringify([rect.x, rect.width]) });
    }

    tests.register("Multi-monitor: each output has its own strip of columns", 5, () => {
        const { workspaceMock, world } = setup();
        const [a, b] = workspaceMock.createClientsWithWidths(300, 300);
        const c = openOnRight(workspaceMock);
        const d = openOnRight(workspaceMock);
        for (const client of [a, b]) {
            inside(client, screen, "a window of the first output");
        }
        for (const client of [c, d]) {
            inside(client, right(), "a window of the second output");
        }
        // both strips start at the left edge of their output, like the one of a single output
        Assert.equal(Math.round(a.getActualFrameGeometry().y), tilingArea.y);
        Assert.equal(Math.round(c.getActualFrameGeometry().y), tilingArea.y);
        world.do(clientManager => {
            Assert.equal(clientManager.findTiledWindow(a)!.column.grid === clientManager.findTiledWindow(b)!.column.grid, true);
            Assert.equal(clientManager.findTiledWindow(a)!.column.grid === clientManager.findTiledWindow(c)!.column.grid, false);
            Assert.equal(clientManager.findTiledWindow(c)!.column.grid === clientManager.findTiledWindow(d)!.column.grid, true);
        });
    });

    // issue 183: after an update the new script runs with the old effects until the next login, and those paint a column that
    // was parked sideways a whole screen away from its place
    tests.register("Multi-monitor: with effects that don't know it a parked column is not moved sideways", 3, () => {
        const original = qmlBase;
        const bridge: any = { decorationsEffect: true, parkSideways: false, tabIndicators: [] };
        qmlBase = new Proxy(bridge, { get: (target, property) => property in target ? target[property] : () => {} });
        try {
            const { qtMock, workspaceMock, world } = setup();
            const clients = workspaceMock.createClientsWithWidths(500, 500, 500, 500);
            const parked = () => clients.filter(client => client.getActualFrameGeometry().y >= 600);
            qtMock.fireShortcut("focus-start");
            Assert.assert(parked().length > 0, { message: "columns out of view are parked" });
            for (const client of parked()) {
                Assert.assert(client.getActualFrameGeometry().y < 1200, { message: "in the first row, which means not moved" });
            }
            bridge.parkSideways = true; // logged in again: the new effects
            world.rearrange();
            Assert.assert(parked().some(client => client.getActualFrameGeometry().y >= 1200), { message: "moved below its own output" });
        } finally {
            qmlBase = original;
        }
    });

    tests.register("Multi-monitor: the keys act on the strip of the focused window", 5, () => {
        const { qtMock, workspaceMock } = setup();
        const [a, b] = workspaceMock.createClientsWithWidths(300, 300);
        const c = openOnRight(workspaceMock);
        const d = openOnRight(workspaceMock);
        workspaceMock.activeWindow = d;
        qtMock.fireShortcut("focus-left");
        Assert.equal(workspaceMock.activeWindow, c, { message: "focus-left stays on the second output" });
        qtMock.fireShortcut("focus-left");
        Assert.equal(workspaceMock.activeWindow, c, { message: "the strip ends there" });
        qtMock.fireShortcut("column-move-right");
        inside(c, right(), "the column moved inside its output");
        inside(d, right(), "the other column too");
        workspaceMock.activeWindow = a;
        qtMock.fireShortcut("focus-right");
        Assert.equal(workspaceMock.activeWindow, b);
        qtMock.fireShortcut("focus-right");
        Assert.equal(workspaceMock.activeWindow, b, { message: "focus-right does not jump to the other output" });
    });

    tests.register("Multi-monitor: focus-monitor-left and -right", 5, () => {
        const { qtMock, workspaceMock } = setup();
        const [a, b] = workspaceMock.createClientsWithWidths(300, 300);
        const c = openOnRight(workspaceMock);
        const d = openOnRight(workspaceMock);
        workspaceMock.activeWindow = a;
        qtMock.fireShortcut("focus-monitor-right");
        Assert.equal(workspaceMock.activeWindow, d, { message: "the window that was active on the second output" });
        qtMock.fireShortcut("focus-monitor-right");
        Assert.equal(workspaceMock.activeWindow, d, { message: "no output further right" });
        qtMock.fireShortcut("focus-monitor-up");
        Assert.equal(workspaceMock.activeWindow, d);
        qtMock.fireShortcut("focus-monitor-left");
        Assert.equal(workspaceMock.activeWindow, a, { message: "the one that was active on the first" });
        qtMock.fireShortcut("focus-monitor-next");
        Assert.equal(workspaceMock.activeWindow, d);
        qtMock.fireShortcut("focus-monitor-previous");
        Assert.equal(workspaceMock.activeWindow, a);
        workspaceMock.activeWindow = c;
        qtMock.fireShortcut("focus-monitor-left");
        Assert.equal(workspaceMock.activeWindow, a, { message: "it is not changed by the window that was focused on the other one" });
        Assert.assert(b !== null);
    });

    tests.register("Multi-monitor: the script stopping leaves a window moved to another output on that output", 5, () => {
        const { qtMock, workspaceMock, world } = setup();
        const [a, b] = workspaceMock.createClientsWithWidths(300, 300);
        const c = openOnRight(workspaceMock);
        workspaceMock.activeWindow = a;
        qtMock.fireShortcut("column-move-to-monitor-right");
        inside(a, right(), "the column is on the second output");
        world.destroy();
        inside(a, right(), "Plasma mode keeps it on the second output");
        inside(b, screen, "the other window stays on the first");
        inside(c, right(), "and the one of the second output");
    });

    tests.register("Multi-monitor: column-move-to-monitor and window-move-to-monitor", 5, () => {
        const { qtMock, workspaceMock, world } = setup();
        const [a, b] = workspaceMock.createClientsWithWidths(300, 300);
        const c = openOnRight(workspaceMock);
        workspaceMock.activeWindow = a;
        qtMock.fireShortcut("column-move-to-monitor-right");
        inside(a, right(), "the column is on the second output");
        inside(b, screen, "the other column stays");
        Assert.equal(workspaceMock.activeWindow, a, { message: "the moved column keeps the focus" });
        const aFrame = a.getActualFrameGeometry();
        const cFrame = c.getActualFrameGeometry();
        Assert.assert(aFrame.x > cFrame.x, { message: "it is put to the right of the active column of the target" });
        qtMock.fireShortcut("focus-left");
        Assert.equal(workspaceMock.activeWindow, c, { message: "the keys work on the second output now" });
        qtMock.fireShortcut("column-move-to-monitor-left");
        inside(c, screen, "and back");
        qtMock.fireShortcut("column-move-to-monitor-left");
        inside(c, screen, "no output to the left of the first");

        // a window of a column with two windows leaves it
        workspaceMock.activeWindow = b;
        qtMock.fireShortcut("window-move-left"); // into the column of c? (the first column of the strip)
        world.do((clientManager) => {
            const window = clientManager.findTiledWindow(b)!;
            Assert.assert(window.column.getWindowCount() >= 1);
        });
        qtMock.fireShortcut("window-move-to-monitor-right");
        inside(b, right(), "the window is on the second output");
    });

    for (const follows of [false, true]) {
        tests.register("Multi-monitor: focus-monitor to an empty output and back" + (follows ? " (cursor follows focus)" : ""), 5, () => {
            const config = getDefaultConfig();
            config.cursorFollowsFocus = follows;
            const { qtMock, workspaceMock } = setup(config);
            const [a, b] = workspaceMock.createClientsWithWidths(300, 300);
            workspaceMock.activeWindow = b;
            qtMock.fireShortcut("focus-monitor-right");
            Assert.equal(workspaceMock.activeScreen.name, "DP-2", { message: "the empty output is the active one" });
            qtMock.fireShortcut("focus-monitor-left");
            Assert.equal(workspaceMock.activeScreen.name, "DP-1", { message: "back on the first output with the first press" });
            Assert.equal(workspaceMock.activeWindow, b);
            const [c] = workspaceMock.createClientsWithFrames(new MockQmlRect(100, 100, 300, 300));
            inside(c, screen, "a new window opens on the first output");
            Assert.assert(a !== null);
        });
    }

    tests.register("Multi-monitor: move-to-monitor counts from the window's own monitor (#89)", 5, () => {
        const { qtMock, workspaceMock } = setup();
        const [a, b] = workspaceMock.createClientsWithWidths(300, 300);
        workspaceMock.activeWindow = a;
        // focusing the empty second output makes it the active one, but the window stays where it is
        qtMock.fireShortcut("focus-monitor-right");
        Assert.equal(workspaceMock.activeWindow, a);
        qtMock.fireShortcut("column-move-to-monitor-right");
        inside(a, right(), "the column moved right although the active output is the right one");
        inside(b, screen, "the other column stays");

        qtMock.fireShortcut("focus-monitor-left");
        qtMock.fireShortcut("window-move-to-monitor-right");
        inside(b, right(), "window-move-to-monitor too");
    });

    tests.register("Multi-monitor: columns that are out of the view are not on the other output", 5, () => {
        const { qtMock, workspaceMock } = setup();
        const clients = workspaceMock.createClientsWithWidths(500, 500, 500, 500);
        const c = openOnRight(workspaceMock);
        workspaceMock.activeWindow = clients[0];
        qtMock.fireShortcut("focus-start");
        const bottom = 600;
        for (const client of clients) {
            const frame = client.getActualFrameGeometry();
            const visible = stripX(client) < 800 && stripX(client) + frame.width > 0;
            if (!visible) {
                Assert.assert(frame.y >= bottom, { message: "a column out of the view is below all the outputs, not on the second one: " + JSON.stringify([frame.x, frame.y]) });
            } else {
                Assert.assert(frame.y < bottom, { message: "a visible column stays in place" });
            }
        }
        // scrolling to the end brings them back and parks the first ones
        qtMock.fireShortcut("focus-end");
        const last = clients[3].getActualFrameGeometry();
        Assert.assert(last.y < bottom && last.x < 800 && rectRight(last) <= 800, { message: "the focused column is in view: " + JSON.stringify([last.x, last.y]) });
        Assert.assert(clients[0].getActualFrameGeometry().y >= bottom, { message: "the first one is parked now" });
        inside(c, right(), "the second output is not touched");
    });

    tests.register("Multi-monitor: columns out of view stay parked during and after a swipe, and kiri_swipe is told the offset", 5, () => {
        const config = getDefaultConfig();
        config.gestureScroll = true;
        config.gestureSettleDuration = 0;
        const { workspaceMock, world } = setup(config);
        const clients = workspaceMock.createClientsWithWidths(500, 500, 500, 500);
        workspaceMock.activeWindow = clients[0];
        const parked = (client: MockKwinClient) => client.getActualFrameGeometry().y >= 600;
        const outOfView = (client: MockKwinClient) => stripX(client) >= rectRight(tilingArea) || stripX(client) + client.getActualFrameGeometry().width <= tilingArea.x;
        const check = (message: string) => {
            for (const client of clients) {
                Assert.equal(parked(client), outOfView(client), { message: message });
            }
        };
        const desktop = (world as any).desktopManager.getCurrentDesktop() as Desktop;
        Assert.assert(parked(clients[3]), { message: "the last column is parked before the swipe" });
        Assert.equal(desktop.getRawVisual().park, desktop.getParkOffset(), { message: "the payload carries the park offset" });
        Assert.assert((desktop.getRawVisual().park ?? 0) > 0, { message: "which is set with two outputs" });

        world.gestureRaw(JSON.stringify({ id: 1, phase: "h", end: false, ev: [[1000, 20], [1010, 20]] }));
        check("during the swipe, exactly the columns out of the view are parked");
        world.gestureRaw(JSON.stringify({ id: 1, phase: "h", end: true, ev: [] }));
        check("after the release too");
    });

    // a full-screen or maximized column starts above the tiling area; parked by the tiling area's offset, its top stayed
    // on the screens, so kiri_swipe and kiri_motion did not see it as parked and the swipe slid in an empty place
    for (const kind of ["full-screen", "maximized"]) {
        tests.register(`Multi-monitor: a parked ${kind} column is below all the outputs and the swipe's lift brings it back`, 5, () => {
            const { qtMock, workspaceMock, world } = setup();
            const clients = workspaceMock.createClientsWithWidths(500, 500, 500, 500);
            const special = clients[0];
            workspaceMock.activeWindow = special;
            if (kind === "full-screen") {
                special.fullScreen = true;
            } else {
                special.setMaximize(true, true);
            }
            const inView = special.getActualFrameGeometry().y;
            qtMock.fireShortcut("focus-end");
            const desktop = (world as any).desktopManager.getCurrentDesktop() as Desktop;
            const frame = special.getActualFrameGeometry();
            Assert.assert(frame.y >= 600, { message: "the parked column is below all the outputs: " + frame.y });
            // the swipe's lift is the park offset plus the rows the sideways move put it down by
            Assert.equal((Workspace as MockWorkspace).placeInStrip(frame).y - (desktop.getRawVisual().park ?? 0), inView, { message: "the lift puts it back where it was in view" });
        });
    }

    // A parked column that kept its x sat below the neighbouring output when its place in the strip was over it. KWin and
    // Plasma's task manager take a window that is on no screen for one of the nearest output, so the column was listed in
    // the neighbour's task manager ("show only tasks from the current screen") and missing from its own.
    for (const side of ["left", "right"]) {
        tests.register(`Multi-monitor: the parked columns of the ${side} output are below it, and their place in the strip can be told from the frame`, 5, () => {
            const { qtMock, workspaceMock } = setup();
            const widths = [500, 300, 700, 500, 400, 600, 500, 300, 500];
            const own = side === "left" ? screen : right();
            const clients = side === "left" ? workspaceMock.createClientsWithWidths(...widths) : widths.map(width => openOnRight(workspaceMock, width));
            const neighbour = side === "left" ? openOnRight(workspaceMock) : workspaceMock.createClientsWithWidths(300)[0];
            const check = (message: string) => {
                let parkedCount = 0;
                let previousRight: number | null = null;
                for (const client of clients) {
                    const frame = client.getActualFrameGeometry();
                    const place = (Workspace as MockWorkspace).placeInStrip(frame);
                    if (previousRight !== null) {
                        Assert.equal(place.x, previousRight + 8, { message: message + ": the columns follow each other in the strip, also the parked ones" });
                    }
                    previousRight = place.x + frame.width;
                    if (frame.y < 600) {
                        Assert.equal(place.x, frame.x, { message: message + ": a column in view is where its frame is" });
                        continue;
                    }
                    parkedCount++;
                    const centre = frame.x + frame.width / 2;
                    Assert.assert(centre >= own.x && centre < rectRight(own), { message: message + ": the centre of a parked column is below its own output: " + JSON.stringify([frame.x, frame.width]) });
                    Assert.equal(client.output.name, side === "left" ? "DP-1" : "DP-2", { message: message + ": KWin puts a parked column on its own output" });
                    // (out of the tiling area, which is the output without the outer gaps)
                    Assert.assert(place.x >= rectRight(own) - 32 || place.x + frame.width <= own.x + 32, { message: message + ": its place in the strip is out of view: " + JSON.stringify([place.x, frame.width]) });
                    Assert.assert(place.y >= 600 && place.y < 1200, { message: message + ": without the rows it is in the first row below the outputs: " + place.y });
                }
                return parkedCount;
            };
            workspaceMock.activeWindow = clients[0];
            qtMock.fireShortcut("focus-start");
            Assert.assert(check("at the start") >= 5, { message: "most columns are parked to the right of the view" });
            qtMock.fireShortcut("focus-end");
            Assert.assert(check("at the end") >= 5, { message: "most columns are parked to the left of the view" });
            workspaceMock.activeWindow = clients[4];
            Assert.assert(check("in the middle") >= 4, { message: "columns are parked on both sides of the view" });
            inside(neighbour, side === "left" ? right() : screen, "the other output is not touched");
        });
    }

    tests.register("Multi-monitor: a scroll by keys parks the columns out of view right away", 5, () => {
        const { qtMock, workspaceMock } = setup();
        const clients = workspaceMock.createClientsWithWidths(500, 500, 500, 500);
        workspaceMock.activeWindow = clients[0];
        const parked = (client: MockKwinClient) => client.getActualFrameGeometry().y >= 600;
        const outOfView = (client: MockKwinClient) => stripX(client) >= rectRight(tilingArea) || stripX(client) + client.getActualFrameGeometry().width <= tilingArea.x;
        for (const shortcut of ["focus-start", "focus-end", "focus-start", "focus-end"]) {
            qtMock.fireShortcut(shortcut);
            Assert.assert(clients.some(outOfView), { message: "the scroll leaves some column out of the view" });
            for (const client of clients) {
                Assert.equal(parked(client), outOfView(client), { message: "after " + shortcut + ", exactly the columns out of the view are parked" });
            }
        }
    });

    tests.register("Multi-monitor: one output only parks nothing", 3, () => {
        const { qtMock, workspaceMock, world } = init(getDefaultConfig());
        const clients = workspaceMock.createClientsWithWidths(500, 500, 500);
        workspaceMock.activeWindow = clients[0];
        qtMock.fireShortcut("focus-start");
        for (const client of clients) {
            Assert.assert(client.getActualFrameGeometry().y < screen.height);
        }
        const desktop = (world as any).desktopManager.getCurrentDesktop() as Desktop;
        Assert.equal(desktop.getRawVisual().park, null, { message: "kiri_swipe is told there is no parking" });
    });

    tests.register("Multi-monitor: an unplugged output hands its columns over and gets them back", 5, () => {
        const { workspaceMock } = setup();
        const [a] = workspaceMock.createClientsWithWidths(200);
        const c = openOnRight(workspaceMock, 200);
        const d = openOnRight(workspaceMock, 200);
        workspaceMock.activeWindow = d;

        // the output goes away: KWin moves the windows that were on it
        workspaceMock.removeOutput("DP-2");
        for (const client of [c, d]) {
            const frame = client.getFrameGeometryCopy();
            client.frameGeometry = new MockQmlRect(frame.x - 800, frame.y, frame.width, frame.height);
        }
        workspaceMock.screensChanged.fire();
        for (const client of [a, c, d]) {
            inside(client, screen, "all windows are on the first output");
        }
        Assert.equal(workspaceMock.activeWindow, d, { message: "the focus is kept" });

        // and it comes back
        workspaceMock.addOutput("DP-2", right());
        workspaceMock.screensChanged.fire();
        inside(a, screen, "the first window stays");
        inside(c, right(), "the window of the second output goes back");
        inside(d, right(), "the other one too");
        Assert.equal(workspaceMock.activeWindow, d, { message: "the focus is kept" });
    });

    tests.register("Multi-monitor: the active output follows the focused window when an output comes back", 5, () => {
        const { workspaceMock } = setup();
        workspaceMock.createClientsWithWidths(200);
        openOnRight(workspaceMock, 200);
        const d = openOnRight(workspaceMock, 200);
        workspaceMock.activeWindow = d;
        workspaceMock.removeOutput("DP-2");
        workspaceMock.screensChanged.fire();
        workspaceMock.addOutput("DP-2", right());
        workspaceMock.screensChanged.fire();
        Assert.equal(d.output.name, "DP-2");
        Assert.equal(workspaceMock.activeScreen.name, "DP-2", { message: "the output of the focused window is the active one" });
    });

    // an output of another size: a share of the working area stays the same share, a fixed width keeps its pixels
    for (const fixed of [false, true]) {
        for (const viaWindow of [false, true]) {
            tests.register("Multi-monitor: a moved " + (viaWindow ? "window" : "column") + " is refit to the other output" + (fixed ? " (fixed width)" : ""), 5, () => {
                const config = getDefaultConfig();
                config.columnWidthSet = "50%, 300";
                const { qtMock, workspaceMock } = init(config);
                const small = new MockQmlRect(800, 0, 400, 300);
                workspaceMock.setOutputs(["DP-1", screen], ["DP-2", small]);
                const [a, b] = workspaceMock.createClientsWithWidths(300, 300);
                workspaceMock.activeWindow = a;
                qtMock.fireShortcut(fixed ? "column-width-set-2" : "column-width-set-1");
                if (viaWindow) {
                    workspaceMock.activeWindow = b;
                    qtMock.fireShortcut("window-move-left"); // a and b share a column
                    workspaceMock.activeWindow = a;
                }
                const before = a.getActualFrameGeometry().width;
                qtMock.fireShortcut(viaWindow ? "window-move-to-monitor-right" : "column-move-to-monitor-right");
                const frame = a.getActualFrameGeometry();
                inside(a, small, "on the small output");
                const expected = fixed ? 300 : Math.round((before + 16) / (screen.width + 16) * (small.width + 16) - 16);
                Assert.assert(Math.abs(frame.width - Math.min(expected, small.width)) <= 8, { message: "width " + frame.width + " expected about " + expected });
                Assert.assert(frame.height <= small.height && frame.height > small.height - 100, { message: "the height fits the output: " + frame.height });
                qtMock.fireShortcut(viaWindow ? "window-move-to-monitor-left" : "column-move-to-monitor-left");
                Assert.assert(a.getActualFrameGeometry().height > 400, { message: "and back to the tall one" });
            });
        }
    }

    tests.register("Multi-monitor: every output can come and go while windows open and close", 3, () => {
        const { workspaceMock } = setup();
        const clients = [...workspaceMock.createClientsWithWidths(300, 300), openOnRight(workspaceMock)];
        for (let i = 0; i < 4; i++) {
            workspaceMock.removeOutput("DP-1");
            for (const client of clients) {
                const frame = client.getFrameGeometryCopy();
                client.frameGeometry = new MockQmlRect(frame.x + 800, frame.y, frame.width, frame.height);
            }
            workspaceMock.screensChanged.fire();
            const extra = openOnRight(workspaceMock);
            clients.push(extra);
            workspaceMock.addOutput("DP-1", screen);
            workspaceMock.screensChanged.fire();
            workspaceMock.removeWindow(clients.shift()!);
        }
        for (const client of clients) {
            const frame = client.getActualFrameGeometry();
            // (a parked one may be some rows down: Desktop.getParkShift)
            const row = (Workspace as MockWorkspace).placeInStrip(frame).y;
            Assert.assert(row >= 0 && row < 700 && frame.x > -800 && frame.x < 1600, { message: "every window is where an output is: " + JSON.stringify([frame.x, frame.y]) });
        }
    });

    tests.register("Multi-monitor: no output at all (KWin's placeholder) does not break anything", 3, () => {
        const { workspaceMock } = setup();
        const clients = workspaceMock.createClientsWithWidths(300, 300);
        const c = openOnRight(workspaceMock);
        workspaceMock.removeOutput("DP-1");
        workspaceMock.removeOutput("DP-2");
        workspaceMock.screensChanged.fire();
        workspaceMock.virtualScreenSizeChanged.fire();
        workspaceMock.addOutput("DP-1", screen);
        workspaceMock.addOutput("DP-2", right());
        workspaceMock.activeScreen = workspaceMock.screens[0];
        workspaceMock.screensChanged.fire();
        for (const client of clients) {
            inside(client, screen, "back on its output");
        }
        inside(c, right(), "back on its output");
    });

    tests.register("Multi-monitor: a reload of the script keeps the strips, also the parked columns", 5, () => {
        const config = getDefaultConfig();
        const { workspaceMock, world } = setup(config);
        const clients = workspaceMock.createClientsWithWidths(500, 500, 500, 500);
        const c = openOnRight(workspaceMock);
        const before = [...clients, c].map(client => client.getActualFrameGeometry().clone());
        const json = JSON.stringify(world.captureLayout());
        world.destroy();
        new World(config, null, Kiri.parseState(json));
        [...clients, c].forEach((client, i) => {
            Assert.equalRects(client.getActualFrameGeometry(), before[i], { message: "window " + i });
        });
    });

    tests.register("Multi-monitor: a floating window on the second output moves back with the monitor keys", 5, () => {
        const { qtMock, workspaceMock } = setup();
        const [a] = workspaceMock.createClientsWithWidths(300);
        workspaceMock.activeWindow = a;
        qtMock.fireShortcut("window-toggle-floating");
        qtMock.fireShortcut("window-move-to-monitor-right");
        inside(a, right(), "on the second output");
        Assert.equal(workspaceMock.activeWindow, a);
        qtMock.fireShortcut("window-move-to-monitor-left");
        inside(a, screen, "and back");
    });

    // niri: closing the last window of the focused monitor leaves that monitor focused, with no window
    for (const perScreen of [false, true]) {
        tests.register("Multi-monitor: closing the last window of the focused output keeps that output focused" + (perScreen ? " (per-screen)" : ""), 5, () => {
            const { qtMock, workspaceMock } = setup();
            workspaceMock.setPerScreenDesktops(perScreen);
            const [a] = workspaceMock.createClientsWithWidths(300);
            const b = openOnRight(workspaceMock);
            workspaceMock.activeWindow = b;
            workspaceMock.activeScreen = workspaceMock.screens[1];
            workspaceMock.removeWindow(b);
            workspaceMock.activeWindow = null; // KWin focuses nothing on the empty output
            Assert.equal(workspaceMock.activeScreen.name, "DP-2");
            Assert.equal(workspaceMock.activeWindow, null, { message: "the empty output has no window to focus" });
            qtMock.fireShortcut("focus-monitor-left");
            Assert.equal(workspaceMock.activeWindow, a, { message: "the keys still start from the second output" });
        });
    }
    // the decorations effect clips each tiled window to the output of its strip; the script tells it which that is
    tests.register("Multi-monitor: each tiled window's output name is sent to the effect, and cleared when it goes", 5, () => {
        const { workspaceMock } = setup();
        const [a, b] = workspaceMock.createClientsWithWidths(300, 300);
        const c = openOnRight(workspaceMock);
        const outputOf = (client: MockKwinClient) => windowOutputs.get(String(client.internalId));
        Assert.equal(outputOf(a), "DP-1");
        Assert.equal(outputOf(b), "DP-1");
        Assert.equal(outputOf(c), "DP-2");
        workspaceMock.removeWindow(c);
        Assert.equal(outputOf(c), undefined, { message: "a closed window is forgotten" });
        Assert.equal(outputOf(a), "DP-1");
    });

    tests.register("Multi-monitor: a window moved to the other output is sent with the new name", 5, () => {
        const { qtMock, workspaceMock } = setup();
        const [a] = workspaceMock.createClientsWithWidths(300);
        workspaceMock.activeWindow = a;
        qtMock.fireShortcut("window-move-to-monitor-right");
        Assert.equal(windowOutputs.get(String(a.internalId)), "DP-2");
    });

    tests.register("Multi-monitor: a floating window is not clipped to an output", 5, () => {
        const { qtMock, workspaceMock } = setup();
        const [a] = workspaceMock.createClientsWithWidths(300);
        workspaceMock.activeWindow = a;
        Assert.equal(windowOutputs.get(String(a.internalId)), "DP-1");
        qtMock.fireShortcut("window-toggle-floating");
        Assert.equal(windowOutputs.get(String(a.internalId)), undefined);
    });

    tests.register("A single output sends no window outputs", 5, () => {
        const { workspaceMock } = init(getDefaultConfig());
        const [a] = workspaceMock.createClientsWithWidths(300);
        Assert.equal(windowOutputs.get(String(a.internalId)), undefined);
    });

    tests.register("Going back to one output clears the window outputs", 5, () => {
        const { workspaceMock } = setup();
        const [a] = workspaceMock.createClientsWithWidths(300);
        Assert.equal(windowOutputs.get(String(a.internalId)), "DP-1");
        workspaceMock.setOutputs(["DP-1", screen]);
        Assert.equal(windowOutputs.get(String(a.internalId)), undefined);
    });

    // niri: an output is above or below another only when they overlap in the other axis
    function directionCase(name: string, second: MockQmlRect, expected: { up: boolean, down: boolean, left: boolean, right: boolean }) {
        tests.register("Multi-monitor: focus-monitor in directions with " + name, 5, () => {
            const { qtMock, workspaceMock } = init(getDefaultConfig());
            workspaceMock.setOutputs(["DP-1", screen], ["DP-2", second]);
            const [a] = workspaceMock.createClientsWithWidths(300);
            const [b] = workspaceMock.createClientsWithFrames(new MockQmlRect(second.x + 50, second.y + 50, 300, 300));
            for (const direction of ["up", "down", "left", "right"] as const) {
                workspaceMock.activeWindow = a;
                qtMock.fireShortcut("focus-monitor-" + direction);
                Assert.equal(workspaceMock.activeWindow === b, expected[direction], { message: direction + " from the first output" });
            }
        });
    }
    directionCase("side by side outputs", new MockQmlRect(800, 0, 800, 600), { up: false, down: false, left: false, right: true });
    directionCase("a lower output of a slightly different height", new MockQmlRect(800, 40, 800, 640), { up: false, down: false, left: false, right: true });
    directionCase("stacked outputs", new MockQmlRect(0, 600, 800, 600), { up: false, down: true, left: false, right: false });
    directionCase("an output above", new MockQmlRect(0, -600, 800, 600), { up: true, down: false, left: false, right: false });
    directionCase("an offset output that still shares some width", new MockQmlRect(500, 600, 800, 600), { up: false, down: true, left: false, right: false });
    directionCase("a diagonal output", new MockQmlRect(800, 600, 800, 600), { up: false, down: false, left: false, right: false });

    // KWin gives the window the output it moved to only after the move was committed, and the focus passes to the
    // neighbour of the column on its way (the mock does not show these; the nested KWin did)
    for (const name of ["column-move-to-monitor-right", "window-move-to-monitor-right"]) {
        tests.register("Multi-monitor: the cursor follows a window sent to the other output (" + name + ")", 5, () => {
            const config = getDefaultConfig();
            config.cursorFollowsFocus = true;
            const { qtMock, workspaceMock } = setup(config);
            const [a, b] = workspaceMock.createClientsWithWidths(300, 300);
            workspaceMock.activeWindow = b;
            workspaceMock.cursorPos = new MockQmlPoint(b.getActualFrameGeometry().x + 20, 200);
            const warps: MockQmlPoint[] = [];
            workspaceMock.cursorPosChanged.connect(() => warps.push(new MockQmlPoint(Workspace.cursorPos.x, Workspace.cursorPos.y)));
            qtMock.fireShortcut(name);
            inside(b, right(), "the window is on the second output");
            Assert.equal(workspaceMock.activeWindow, b);
            for (const warp of warps) {
                Assert.assert(!rectContainsPoint(a.getActualFrameGeometry(), warp), { message: "the cursor was sent to the window that stayed: " + JSON.stringify([warp.x, warp.y]) });
            }
            Assert.assert(rectContainsPoint(b.getActualFrameGeometry(), Workspace.cursorPos), { message: "the cursor is in the moved window" });
        });
    }
    // niri: a touchpad swipe acts on the output under the pointer, with that output's width, not on the focused one
    tests.register("Multi-monitor: a touchpad swipe scrolls the output under the pointer", 5, () => {
        const config = getDefaultConfig();
        config.gestureScroll = true;
        config.gestureSettleDuration = 0;
        const { workspaceMock, world } = init(config);
        workspaceMock.setOutputs(["DP-1", screen], ["DP-2", new MockQmlRect(800, 0, 400, 600)]);
        const [a, b] = workspaceMock.createClientsWithWidths(500, 500);
        const [c, d] = workspaceMock.createClientsWithFrames(new MockQmlRect(850, 100, 300, 300), new MockQmlRect(850, 100, 300, 300));
        workspaceMock.activeWindow = a;
        const desktops = (world as any).desktopManager;
        const left = desktops.getDesktopInCurrentActivity(workspaceMock.currentDesktop, "DP-1") as Desktop;
        const right = desktops.getDesktopInCurrentActivity(workspaceMock.currentDesktop, "DP-2") as Desktop;
        Assert.assert(left !== right, { message: "two outputs, two strips" });
        const swipe = (id: number, events: number[][], end: boolean) => world.gestureRaw(JSON.stringify({ id: id, phase: "h", end: end, ev: events }));
        // the focus is on the first output, the pointer on the second
        workspaceMock.cursorPos = new MockQmlPoint(1000, 300);
        swipe(1, [[0, 30], [10, 30]], false);
        Assert.assert(right.isGestureScrolling(), { message: "the swipe scrolls the output under the pointer" });
        Assert.assert(!left.isGestureScrolling(), { message: "and not the focused one" });
        Assert.equal(right.getRawVisual().scale, right.getWorkingWidth() / 1200, { message: "with that output's width" });
        Assert.assert(right.getWorkingWidth() !== left.getWorkingWidth(), { message: "which is not the other one's" });
        // the pointer moves to the first output while the fingers are down: the swipe stays where it began
        workspaceMock.cursorPos = new MockQmlPoint(300, 300);
        swipe(1, [[20, 30]], false);
        Assert.assert(right.isGestureScrolling() && !left.isGestureScrolling(), { message: "the swipe stays on the output it began on" });
        swipe(1, [[30, 0]], true);
        Assert.assert(!right.isGestureScrolling() && !world.isScrollBusy(), { message: "and ends there" });
        // the next swipe, on the first output
        swipe(2, [[1000, 30], [1010, 30]], false);
        Assert.assert(left.isGestureScrolling() && !right.isGestureScrolling(), { message: "a swipe with the pointer on the first output" });
        swipe(2, [[1020, 0]], true);
    });
}

// tab indicators of the fallback windows and the hover test: the desktops that are shown, one per output
{
    const rightOutput = () => new MockQmlRect(800, 0, 800, 600);

    function withQmlBase(run: (bridge: any) => void) {
        const original = qmlBase;
        const bridge: any = { tabIndicators: [], tabGroups: "[]", queryPointerButtons: (callback: (buttons: number) => void) => callback(0), queryX11Window: (id: string, callback: (x11: boolean) => void) => callback(false) };
        qmlBase = new Proxy(bridge, { get: (target, property) => property in target ? target[property] : () => {} });
        try {
            run(bridge);
        } finally {
            qmlBase = original;
            tabIndicatorsByDesktop.clear();
            lastTabIndicatorsJson = "[]";
            lastTabGroupsJson = "[]";
        }
    }

    function tabbedPair(qtMock: MockQt, workspaceMock: MockWorkspace, first: MockKwinClient) {
        workspaceMock.activeWindow = first;
        qtMock.fireShortcut("window-consume-or-expel-right");
    }

    function setupTabs() {
        const config = getDefaultConfig();
        config.tabbedColumnsByDefault = true;
        const result = init(config);
        const { qtMock, workspaceMock } = result;
        workspaceMock.setOutputs(["DP-1", screen], ["DP-2", rightOutput()]);
        const [a, b] = workspaceMock.createClientsWithWidths(300, 300);
        const [c] = workspaceMock.createClientsWithFrames(new MockQmlRect(900, 100, 300, 300));
        const [d] = workspaceMock.createClientsWithFrames(new MockQmlRect(900, 100, 300, 300));
        tabbedPair(qtMock, workspaceMock, a);
        tabbedPair(qtMock, workspaceMock, c);
        return { ...result, clients: [a, b, c, d] };
    }

    tests.register("Multi-monitor: the tab indicators of every output are shown, not only of the last arranged", 5, () => {
        withQmlBase(bridge => {
            setupTabs();
            const onLeft = bridge.tabIndicators.filter((indicator: any) => indicator.x < 800);
            const onRight = bridge.tabIndicators.filter((indicator: any) => indicator.x >= 800);
            Assert.assert(onLeft.length > 0 && onRight.length > 0, { message: "an indicator on each output: " + JSON.stringify(bridge.tabIndicators) });
            for (const indicator of bridge.tabIndicators) {
                Assert.assert(isOverTabIndicator(indicator.x + 1, indicator.y + 1), { message: "the pointer over a shown indicator" });
            }
        });
    });

    tests.register("Tab indicators of a desktop that is not shown do not count for the pointer", 5, () => {
        withQmlBase(bridge => {
            const { qtMock, workspaceMock } = setupTabs();
            const shown = bridge.tabIndicators.filter((indicator: any) => indicator.x < 800)[0];
            const x = shown.x + 1, y = shown.y + 1;
            Assert.assert(isOverTabIndicator(x, y), { message: "over the indicator of the shown desktop" });
            // the column goes to the next desktop and that one is shown: the first desktop's indicator is hidden
            qtMock.fireShortcut("column-move-to-next-desktop");
            const hidden = [...tabIndicatorsByDesktop.keys()].filter(desktop => !desktop.isShown());
            Assert.assert(hidden.length > 0 || workspaceMock.currentDesktop !== workspaceMock.desktops[0], { message: "a desktop is hidden now" });
            for (const desktop of hidden) {
                for (const indicator of tabIndicatorsByDesktop.get(desktop)!) {
                    const covered = bridge.tabIndicators.some((shownIndicator: any) => shownIndicator.x === indicator.x && shownIndicator.y === indicator.y);
                    Assert.assert(!covered, { message: "a hidden desktop's indicator is not in the shown list" });
                }
            }
        });
    });
}

{
    const right = () => new MockQmlRect(800, 0, 800, 600);
    function setup(config = getDefaultConfig()) {
        const result = init(config);
        result.workspaceMock.setOutputs(["DP-1", screen], ["DP-2", right()]);
        return result;
    }

    tests.register("Multi-monitor: focus-monitor takes a monitor with only a floating window", 3, () => {
        const { qtMock, workspaceMock } = setup();
        const [a] = workspaceMock.createClientsWithWidths(300);
        const [f] = workspaceMock.createClientsWithFrames(new MockQmlRect(900, 100, 200, 300));
        workspaceMock.activeWindow = f;
        qtMock.fireShortcut("window-toggle-floating");
        workspaceMock.activeWindow = a;
        qtMock.fireShortcut("focus-monitor-right");
        Assert.equal(f.output.name, "DP-2", { message: "setup" });
        Assert.equal(workspaceMock.activeWindow, f);
    });
}

{
    const right = () => new MockQmlRect(800, 0, 800, 600);
    const stripX = (c: MockKwinClient) => (Workspace as MockWorkspace).placeInStrip(c.getActualFrameGeometry()).x;
    function setup(config = getDefaultConfig()) {
        const result = init(config);
        result.workspaceMock.setOutputs(["DP-1", screen], ["DP-2", right()]);
        return result;
    }
    function unplug(workspaceMock: MockWorkspace, clients: MockKwinClient[]) {
        workspaceMock.removeOutput("DP-2");
        for (const client of clients) {
            const frame = client.getFrameGeometryCopy();
            client.frameGeometry = new MockQmlRect(frame.x - 800, frame.y, frame.width, frame.height);
        }
        workspaceMock.screensChanged.fire();
    }
    function replug(workspaceMock: MockWorkspace) {
        workspaceMock.addOutput("DP-2", right());
        workspaceMock.screensChanged.fire();
    }

    tests.register("Multi-monitor: columns go back to their monitor after a reload while it was unplugged", 2, () => {
        const config = getDefaultConfig();
        const { workspaceMock, world } = setup(config);
        const [a] = workspaceMock.createClientsWithWidths(200);
        const [c] = workspaceMock.createClientsWithFrames(new MockQmlRect(900, 100, 200, 300));
        unplug(workspaceMock, [c]);
        const json = JSON.stringify(world.captureLayout());
        world.destroy();
        new World(config, null, Kiri.parseState(json));
        replug(workspaceMock);
        Assert.assert(stripX(c) >= 800, { message: "back: " + stripX(c) });
        Assert.assert(stripX(a) < 800, { message: "stays" });
    });
}

{
    const right = () => new MockQmlRect(800, 0, 800, 600);
    const stripX = (c: MockKwinClient) => (Workspace as MockWorkspace).placeInStrip(c.getActualFrameGeometry()).x;
    function setup(config = getDefaultConfig()) {
        const result = init(config);
        result.workspaceMock.setOutputs(["DP-1", screen], ["DP-2", right()]);
        return result;
    }
    function unplug(workspaceMock: MockWorkspace, clients: MockKwinClient[]) {
        workspaceMock.removeOutput("DP-2");
        for (const client of clients) {
            const frame = client.getFrameGeometryCopy();
            client.frameGeometry = new MockQmlRect(frame.x - 800, frame.y, frame.width, frame.height);
        }
        workspaceMock.screensChanged.fire();
    }
    function replug(workspaceMock: MockWorkspace) {
        workspaceMock.addOutput("DP-2", right());
        workspaceMock.screensChanged.fire();
    }

    tests.register("Multi-monitor: a window expelled while its monitor is unplugged goes back with its column", 2, () => {
        const { qtMock, workspaceMock } = setup();
        workspaceMock.createClientsWithWidths(200);
        const [c, d] = workspaceMock.createClientsWithFrames(new MockQmlRect(900, 100, 200, 300), new MockQmlRect(900, 100, 200, 300));
        workspaceMock.activeWindow = d;
        qtMock.fireShortcut("window-consume-or-expel-left");
        unplug(workspaceMock, [c]);
        workspaceMock.activeWindow = d;
        qtMock.fireShortcut("window-consume-or-expel-right");
        replug(workspaceMock);
        Assert.assert(stripX(c) >= 800, { message: "c back: " + stripX(c) });
        Assert.assert(stripX(d) >= 800, { message: "d back: " + stripX(d) });
    });
}

{
    const right = () => new MockQmlRect(800, 0, 800, 600);
    function setup(config = getDefaultConfig()) {
        const result = init(config);
        result.workspaceMock.setOutputs(["DP-1", screen], ["DP-2", right()]);
        return result;
    }
    function unplug(workspaceMock: MockWorkspace, clients: MockKwinClient[]) {
        workspaceMock.removeOutput("DP-2");
        for (const client of clients) {
            const frame = client.getFrameGeometryCopy();
            client.frameGeometry = new MockQmlRect(frame.x - 800, frame.y, frame.width, frame.height);
        }
        workspaceMock.screensChanged.fire();
    }
    tests.register("Multi-monitor: a window's new minimum height counts on the unfocused monitor too", 2, () => {
        const { qtMock, workspaceMock, world } = init(getDefaultConfig());
        workspaceMock.setOutputs(["DP-1", screen], ["DP-2", new MockQmlRect(800, 0, 800, 600)]);
        const [a] = workspaceMock.createClientsWithWidths(200);
        const [c] = workspaceMock.createClientsWithFrames(new MockQmlRect(900, 100, 300, 300));
        const [d] = workspaceMock.createClientsWithFrames(new MockQmlRect(900, 100, 300, 300));
        workspaceMock.activeWindow = d;
        qtMock.fireShortcut("window-consume-or-expel-left");
        Assert.equal(c.getActualFrameGeometry().x, d.getActualFrameGeometry().x, { message: "one column" });
        workspaceMock.activeWindow = a;
        c.minSize = new MockQmlSize(100, 400);
        (world as any).minSizeTimer.triggered.fire(); // KWin tells nobody about it
        Assert.assert(c.getActualFrameGeometry().height >= 400, { message: "tall enough: " + c.getActualFrameGeometry().height });
    });
    for (const mode of ["maximized", "full-screen"]) {
        tests.register("Multi-monitor: a " + mode + " window outside the grid moves to the other monitor with its column", 1, () => {
            const config = getDefaultConfig();
            config.tileMaximized = false;
            config.tileFullScreen = false;
            const { qtMock, workspaceMock } = init(config);
            workspaceMock.setOutputs(["DP-1", screen], ["DP-2", new MockQmlRect(800, 0, 800, 600)]);
            const [, b] = workspaceMock.createClientsWithWidths(200, 200);
            workspaceMock.activeWindow = b;
            if (mode === "maximized") {
                b.setMaximize(true, true);
            } else {
                b.fullScreen = true;
            }
            Assert.equal(b.output.name, "DP-1");
            qtMock.fireShortcut("column-move-to-monitor-right");
            Assert.equal(b.output.name, "DP-2");
        });
    }
    tests.register("Multi-monitor: a replugged monitor's restored windows do not set column widths", 2, () => {
        const { workspaceMock } = setup();
        workspaceMock.createClientsWithWidths(200);
        const [c] = workspaceMock.createClientsWithFrames(new MockQmlRect(900, 100, 300, 300));
        unplug(workspaceMock, [c]);
        // KWin announces the new screen size before the new list of outputs
        workspaceMock.addOutput("DP-2", right());
        workspaceMock.virtualScreenSizeChanged.fire();
        workspaceMock.screensChanged.fire();
        const placed = c.getFrameGeometryCopy();
        c.frameGeometry = new MockQmlRect(placed.x, placed.y, 500, placed.height);
        Assert.equal(c.getActualFrameGeometry().width, 300);
    });
}
