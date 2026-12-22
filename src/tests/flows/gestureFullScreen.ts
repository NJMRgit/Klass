// niri: a swipe moves a full-screen or maximized column with the fingers like any other column. klass_swipe paints every
// window at its place when the swipe locked plus the view's travel, and stops painting when the settle ends, so a window
// whose place in the strip changes in between jumps on screen.
for (const kind of ["full-screen", "maximized", "full-screen next to maximized"]) {
    for (const x11 of [false, true]) {
        for (const visual of [true, false]) {
            for (const panel of [0, 48]) {
                tests.register(`Gesture swipe: a ${kind} column moves with the view (${x11 ? "X11" : "Wayland"}, ${visual ? "effect paints" : "script settles"}, panel ${panel})`, 1, () => {
                    const config = getDefaultConfig();
                    config.gestureScroll = true;
                    const { workspaceMock, world } = init(config, { width: 1600, height: 900 });
                    workspaceMock.panelLeft = panel;
                    const clients = workspaceMock.createClientsWithWidths(800, 800, 800);
                    world.do(clientManager => {
                        for (const client of clients) {
                            (clientManager as any).clientMap.get(client).x11 = x11;
                        }
                    });
                    const special = clients[1];
                    if (kind === "full-screen next to maximized") {
                        workspaceMock.activeWindow = clients[0];
                        clients[0].setMaximize(true, true);
                    }
                    workspaceMock.activeWindow = special;
                    if (kind !== "maximized") {
                        special.fullScreen = true;
                    } else {
                        special.setMaximize(true, true);
                    }
                    const desktop = (world as any).desktopManager.getCurrentDesktop() as Desktop;
                    const timer = (world as any).gestureAnimationTimer;
                    // where klass_decorations paints the window: a parked full-screen X11 window at the place Klass gave it
                    const painted = (c: MockKwinClient) => parkedPositions.get(String(c.internalId)) ?? [c.frameGeometry.x, c.frameGeometry.y];
                    const strip = () => clients.map(c => Math.round(painted(c)[0] + desktop.getScrollX()));
                    const shapes = () => clients.map(c => [painted(c)[1], c.frameGeometry.width, c.frameGeometry.height].map(Math.round).join(","));
                    const realNow = Date.now;
                    setSwipeVisualForTests(visual);
                    try {
                        let t = 1000;
                        let id = 1;
                        // to the neighbour on the left and back, by the swipe alone
                        for (const [sign, lands] of [[-1, clients[0]], [1, special]] as [number, MockKwinClient][]) {
                            const before = strip();
                            const shapesBefore = shapes();
                            for (let i = 0; i < 12; i++) {
                                Date.now = () => t;
                                world.gestureRaw(JSON.stringify({ id: id, phase: "h", end: false, ev: [[t, sign * 15]] }));
                                Assert.equalArrays(strip(), before, { message: `swipe ${id}: a window left its place in the strip while the fingers moved` });
                                Assert.equalArrays(shapes(), shapesBefore, { message: `swipe ${id}: a window changed size while the fingers moved` });
                                t += 8;
                            }
                            Date.now = () => t;
                            world.gestureRaw(JSON.stringify({ id: id, phase: "h", end: true, ev: [[t, 0]] }));
                            for (let i = 0; i < 200 && (world as any).gestureAnimation !== null; i++) {
                                t += 16;
                                Date.now = () => t;
                                timer.triggered.fire();
                            }
                            Assert.equalArrays(strip(), before, { message: `swipe ${id}: a window left its place in the strip after the release` });
                            if (visual) {
                            // klass_swipe ends its settle at the view the release named; the script must leave the view there
                                const release = swipeCalls.filter(call => call.member === "release").pop();
                                Assert.equal(Math.round(desktop.getScrollX()), Math.round(JSON.parse(release!.arg).to), { message: `swipe ${id}: the view moved after the settle` });
                            }
                            Assert.equalArrays(shapes(), shapesBefore, { message: `swipe ${id}: a window changed size after the release` });
                            Assert.equal(Workspace.activeWindow, lands, { message: `swipe ${id} lands on the next column` });
                            id++;
                        }
                    } finally {
                        Date.now = realNow;
                        setSwipeVisualForTests(true);
                    }
                });
            }
        }
    }
}
