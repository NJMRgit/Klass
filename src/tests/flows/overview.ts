function overviewLastLayout(): any {
    const call = overviewCalls.filter(c => c.member === "toggle" || c.member === "setLayout").pop();
    Assert.assert(call !== undefined, { message: "the layout was sent" });
    return JSON.parse(call!.arg);
}

function overviewPoll(world: World, events: object[], open = true) {
    world.overviewPoll(JSON.stringify({ open: open, p: open ? 1 : 0, events: events }));
}

tests.register("Overview: the layout is where the windows are", 1, () => {
    const config = getDefaultConfig();
    const { qtMock, workspaceMock, world } = init(config);
    overviewCalls.length = 0;

    const [a, b, c] = workspaceMock.createClientsWithWidths(200, 300, 250);
    workspaceMock.activeWindow = b;
    qtMock.fireShortcut("overview");
    Assert.equal(overviewCalls[overviewCalls.length - 1].member, "toggle");
    const layout = overviewLastLayout();
    Assert.equal(layout.desktops.length, workspaceMock.desktops.length);
    Assert.equal(layout.current, 0);
    Assert.equal(layout.active, String(b.internalId));
    Assert.equal(layout.screen.w, screen.width);
    const d0 = layout.desktops[0];
    Assert.equal(d0.id, workspaceMock.desktops[0].id);
    Assert.equal(d0.cols.length, 3);
    for (const [i, client] of [a, b, c].entries()) {
        const win = d0.cols[i].wins[0];
        const frame = client.getActualFrameGeometry();
        Assert.equal(win.id, String(client.internalId));
        Assert.equal(win.x, Math.round(frame.x));
        Assert.equal(win.y, Math.round(frame.y));
        Assert.equal(win.w, Math.round(frame.width));
        Assert.equal(win.h, Math.round(frame.height));
        Assert.equal(d0.cols[i].w, Math.round(frame.width));
    }
    Assert.equal(d0.gapH, gapH);
    Assert.equal(d0.gapV, gapV);

    // toggling again closes it
    qtMock.fireShortcut("overview");
    Assert.equal(overviewCalls[overviewCalls.length - 1].member, "toggle");
});

tests.register("Overview: stacked windows and the other desktop", 1, () => {
    const config = getDefaultConfig();
    const { qtMock, workspaceMock, world } = init(config);
    overviewCalls.length = 0;

    const [a, b, c] = workspaceMock.createClientsWithWidths(200, 200, 200);
    workspaceMock.activeWindow = b;
    qtMock.fireShortcut("window-move-left"); // b joins a's column? (it moves b left of a)
    qtMock.fireShortcut("overview");
    const layout = overviewLastLayout();
    const total = layout.desktops[0].cols.reduce((n: number, col: any) => n + col.wins.length, 0);
    Assert.equal(total, 3);
    for (const client of [a, b, c]) {
        const frame = client.getActualFrameGeometry();
        const found = layout.desktops[0].cols.flatMap((col: any) => col.wins).find((w: any) => w.id === String(client.internalId));
        Assert.assert(found !== undefined, { message: "window in the layout" });
        Assert.equal(found.x, Math.round(frame.x));
        Assert.equal(found.y, Math.round(frame.y));
    }
    Assert.equal(layout.desktops[1].cols.length, 0);
});

tests.register("Overview: removing a focused empty desktop hands over below, else above", 2, () => {
    const config = getDefaultConfig();
    config.dynamicDesktops = false;
    const { qtMock, workspaceMock, world } = init(config);
    workspaceMock.createDesktop(2, "Desktop 3");
    const [d0, d1, d2] = workspaceMock.desktops;
    workspaceMock.currentDesktop = d1;
    qtMock.fireShortcut("overview");

    // d1 is removed: d2, below it, takes its place and focus
    overviewPoll(world, [{ t: "remove", d: d1.id }]);
    Assert.assert(!workspaceMock.desktops.includes(d1), { message: "d1 was removed" });
    Assert.equal(workspaceMock.currentDesktop, d2);

    // d2 is now the last desktop: the one above takes its place
    overviewPoll(world, [{ t: "remove", d: d2.id }]);
    Assert.assert(!workspaceMock.desktops.includes(d2), { message: "d2 was removed" });
    Assert.equal(workspaceMock.currentDesktop, d0);
});

tests.register("Overview: empty desktops are marked and can be removed", 4, () => {
    const config = getDefaultConfig();
    const { qtMock, workspaceMock, world } = init(config);
    overviewCalls.length = 0;

    const [a] = workspaceMock.createClientsWithWidths(300);
    const [desktop0, desktop1] = workspaceMock.desktops;
    const desktop1Id = desktop1.id;
    qtMock.fireShortcut("overview");
    let layout = overviewLastLayout();
    Assert.equal(layout.desktops[0].empty, false, { message: "a desktop with a window is not empty" });
    Assert.equal(layout.desktops[1].empty, true, { message: "the empty desktop is marked" });
    Assert.equal(layout.desktops[1].persistent, false, { message: "an unnamed desktop is not persistent" });

    // a non-empty desktop is not removed
    overviewPoll(world, [{ t: "remove", d: desktop0.id }]);
    Assert.equal(workspaceMock.desktops.length, 2);

    // the empty one goes away while the overview stays open, and the new layout follows
    overviewPoll(world, [{ t: "remove", d: desktop1Id }]);
    Assert.equal(workspaceMock.desktops.length, 1);
    Assert.assert(!workspaceMock.desktops.includes(desktop1) && workspaceMock.desktops.includes(desktop0));
    layout = overviewLastLayout();
    Assert.equal(layout.desktops.length, 1);
    Assert.equal(layout.desktops[0].id, desktop0.id);
    Assert.equal(a.desktops[0], desktop0);
});

tests.register("Overview: named desktops are persistent and cannot be removed", 4, () => {
    const config = getDefaultConfig();
    config.dynamicDesktops = true;
    config.namedDesktops = JSON.stringify(["web"]);
    const { qtMock, workspaceMock, world } = init(config);
    const named = workspaceMock.desktops.find(desktop => desktop.name === "web");
    Assert.assert(named !== undefined, { message: "the named desktop exists" });
    qtMock.fireShortcut("overview");
    const layout = overviewLastLayout();
    Assert.equal(layout.desktops.find((desktop: any) => desktop.id === named!.id).persistent, true, { message: "a named desktop is persistent" });
    overviewPoll(world, [{ t: "remove", d: named!.id }]);
    Assert.assert(workspaceMock.desktops.includes(named!), { message: "the overview does not remove a named desktop" });
    workspaceMock.currentDesktop = named!;
    qtMock.fireShortcut("desktop-remove");
    Assert.assert(workspaceMock.desktops.includes(named!), { message: "the shortcut does not remove a named desktop" });
});

tests.register("Overview: drop a window onto another desktop", 1, () => {
    const config = getDefaultConfig();
    const { qtMock, workspaceMock, world } = init(config);
    overviewCalls.length = 0;

    const [a, b, c] = workspaceMock.createClientsWithWidths(200, 200, 200);
    const desktop1 = workspaceMock.desktops[1];
    workspaceMock.activeWindow = a;
    qtMock.fireShortcut("overview");

    // dropped into an empty desktop: a new column
    overviewPoll(world, [{ t: "drop", w: String(b.internalId), d: desktop1.id, c: 0, i: -1 }]);
    Assert.equalArrays(b.desktops, [desktop1]);
    Assert.equalArrays(a.desktops, [workspaceMock.desktops[0]]);
    Assert.equal(workspaceMock.activeWindow, b);

    // and another one next to it, on its left
    overviewPoll(world, [{ t: "drop", w: String(c.internalId), d: desktop1.id, c: 0, i: -1 }]);
    Assert.equalArrays(c.desktops, [desktop1]);
    const layout = overviewLastLayout();
    Assert.equal(layout.desktops[1].cols[0].wins[0].id, String(c.internalId));
    Assert.equal(layout.desktops[1].cols[1].wins[0].id, String(b.internalId));
    Assert.equal(layout.desktops[1].cols.length, 2);
    Assert.equal(layout.desktops[0].cols.length, 1);
});

tests.register("Overview: drop into a column, out of a column, and reorder", 1, () => {
    const config = getDefaultConfig();
    config.centerGridWhenFits = false;
    const { qtMock, workspaceMock, world } = init(config);
    overviewCalls.length = 0;

    const [a, b, c] = workspaceMock.createClientsWithWidths(200, 200, 200);
    const desktop0 = workspaceMock.desktops[0];
    qtMock.fireShortcut("overview");

    // c goes into the column of a (columns without c: [a], [b]), at the top
    overviewPoll(world, [{ t: "drop", w: String(c.internalId), d: desktop0.id, c: 0, i: 0 }]);
    Assert.assert(Math.abs(c.getActualFrameGeometry().x - a.getActualFrameGeometry().x) < 1, { message: "c is in a's column" });
    Assert.assert(c.getActualFrameGeometry().y < a.getActualFrameGeometry().y, { message: "c is above a" });

    // c goes to the bottom of the same column (index 1 of the windows without c: [a])
    overviewPoll(world, [{ t: "drop", w: String(c.internalId), d: desktop0.id, c: 0, i: 1 }]);
    Assert.assert(Math.abs(c.getActualFrameGeometry().x - a.getActualFrameGeometry().x) < 1, { message: "c is still in a's column" });
    Assert.assert(c.getActualFrameGeometry().y > a.getActualFrameGeometry().y, { message: "c is below a" });

    // c leaves the column: a new column after b (columns without c: [a], [b], so index 2 is the end)
    overviewPoll(world, [{ t: "drop", w: String(c.internalId), d: desktop0.id, c: 2, i: -1 }]);
    Assert.assert(c.getActualFrameGeometry().x > b.getActualFrameGeometry().x, { message: "c is the last column" });
    Assert.assert(a.getActualFrameGeometry().x < b.getActualFrameGeometry().x, { message: "a is first" });

    // b to the very front
    overviewPoll(world, [{ t: "drop", w: String(b.internalId), d: desktop0.id, c: 0, i: -1 }]);
    Assert.assert(b.getActualFrameGeometry().x < a.getActualFrameGeometry().x, { message: "b is first" });
});

tests.register("Overview: a lone focused window can be dropped at the end, front or on another desktop", 1, () => {
    const config = getDefaultConfig();
    config.centerGridWhenFits = false;
    const { qtMock, workspaceMock, world } = init(config);
    overviewCalls.length = 0;

    const [a, b, c] = workspaceMock.createClientsWithWidths(200, 200, 200);
    const desktop0 = workspaceMock.desktops[0];
    const desktop1 = workspaceMock.desktops[1];
    const clientManager = getClientManager(world);
    function check(order: any[], message: string) {
        const layout = overviewLastLayout();
        Assert.equal(layout.desktops[0].cols.length, order.length, { message: message + ": no empty column" });
        Assert.equalArrays(layout.desktops[0].cols.map((col: any) => col.wins.length), order.map(() => 1), { message: message });
        Assert.equalArrays(layout.desktops[0].cols.map((col: any) => col.wins[0].id), order.map(client => String(client.internalId)), { message: message });
        for (const client of order) {
            Assert.tiledClient(clientManager, client);
        }
    }
    workspaceMock.activeWindow = c;
    qtMock.fireShortcut("overview");

    // c is focused and the last column: dropped past the end it stays the last column (this used to lose the window)
    overviewPoll(world, [{ t: "drop", w: String(c.internalId), d: desktop0.id, c: 2, i: -1 }]);
    check([a, b, c], "c dropped past the end");

    // the focused first column goes to the middle and to the end
    workspaceMock.activeWindow = a;
    overviewPoll(world, [{ t: "drop", w: String(a.internalId), d: desktop0.id, c: 1, i: -1 }]);
    check([b, a, c], "a dropped between b and c");
    overviewPoll(world, [{ t: "drop", w: String(a.internalId), d: desktop0.id, c: 2, i: -1 }]);
    check([b, c, a], "a dropped past the end");

    // the focused last column goes to the front
    overviewPoll(world, [{ t: "drop", w: String(a.internalId), d: desktop0.id, c: 0, i: -1 }]);
    check([a, b, c], "a dropped at the front");

    // the focused window goes to another desktop and leaves no empty column behind
    overviewPoll(world, [{ t: "drop", w: String(a.internalId), d: desktop1.id, c: 0, i: -1 }]);
    Assert.equalArrays(a.desktops, [desktop1]);
    const layout = overviewLastLayout();
    Assert.equal(layout.desktops[0].cols.length, 2);
    Assert.equal(layout.desktops[1].cols.length, 1);
    Assert.tiledClient(clientManager, a);
});

tests.register("Overview: overlay windows stay out of the overview layout", 1, () => {
    const config = getDefaultConfig();
    const { qtMock, workspaceMock, world } = init(config);
    overviewCalls.length = 0;

    const [a] = workspaceMock.createClientsWithWidths(300);
    // a full-screen keep-above borderless dialog like GPU Screen Recorder's UI
    const b = new MockKwinClient(new MockQmlRect(screen.x, screen.y, screen.width, screen.height));
    b.normalWindow = false;
    b.dialog = true;
    b.fullScreen = true;
    b.keepAbove = true;
    b.resourceClass = "gsr-ui";
    b.caption = "gsr ui";
    workspaceMock.createWindows(b);
    workspaceMock.activeWindow = a;
    qtMock.fireShortcut("overview");
    const layout = overviewLastLayout();
    Assert.equal(layout.desktops[0].cols.length, 1);
    Assert.equal(layout.desktops[0].cols[0].wins[0].id, String(a.internalId));
    Assert.equal(layout.desktops[0].floats.length, 0, { message: "the overlay is not an overview tile" });
});

tests.register("Overview: a dropped floating window stays floating under the pointer", 1, () => {
    const config = getDefaultConfig();
    const { qtMock, workspaceMock, world } = init(config);
    overviewCalls.length = 0;

    const [a, b] = workspaceMock.createClientsWithWidths(300, 300);
    const desktop0 = workspaceMock.desktops[0];
    const desktop1 = workspaceMock.desktops[1];
    const clientManager = getClientManager(world);
    workspaceMock.activeWindow = b;
    qtMock.fireShortcut("window-move-to-floating");
    Assert.assert(!clientManager.findTiledWindow(b), { message: "b floats" });
    qtMock.fireShortcut("overview");
    const before = overviewLastLayout();
    Assert.equal(before.desktops[0].floats.length, 1);
    Assert.equal(before.desktops[0].floats[0].id, String(b.internalId));

    // dropped inside the same desktop: moved, still floating, focused
    const frame = b.getActualFrameGeometry();
    overviewPoll(world, [{ t: "dropf", w: String(b.internalId), d: desktop0.id, x: 40, y: 50 }]);
    Assert.assert(!clientManager.findTiledWindow(b), { message: "still floating" });
    const moved = b.getActualFrameGeometry();
    Assert.equal(moved.x, 40);
    Assert.equal(moved.y, 50);
    Assert.assert(Math.abs(moved.width - frame.width) < 1 && Math.abs(moved.height - frame.height) < 1, { message: "same size" });
    Assert.equal(workspaceMock.activeWindow, b);
    Assert.equal(overviewLastLayout().desktops[0].floats[0].x, 40);

    // dropped below the screen: kept on the screen
    overviewPoll(world, [{ t: "dropf", w: String(b.internalId), d: desktop0.id, x: 99999, y: 99999 }]);
    const clamped = b.getActualFrameGeometry();
    Assert.assert(clamped.x + clamped.width <= screen.width + 1 && clamped.y + clamped.height <= screen.height + 1, { message: "inside the screen " + clamped.x + "," + clamped.y + " " + clamped.width + "x" + clamped.height });

    // dropped on another desktop's row: it moves there and floats on
    overviewPoll(world, [{ t: "dropf", w: String(b.internalId), d: desktop1.id, x: 100, y: 120 }]);
    Assert.equalArrays(b.desktops, [desktop1]);
    Assert.assert(!clientManager.findTiledWindow(b), { message: "floats on desktop 1" });
    const layout = overviewLastLayout();
    Assert.equal(layout.desktops[1].floats.length, 1);
    Assert.equal(layout.desktops[0].floats.length, 0);
    Assert.equal(layout.desktops[0].cols.length, 1);
    Assert.equalArrays(a.desktops, [desktop0]);

    // a tiled window is not moved by a floating drop
    const x = a.getActualFrameGeometry().x;
    overviewPoll(world, [{ t: "dropf", w: String(a.internalId), d: desktop0.id, x: 10, y: 10 }]);
    Assert.equal(a.getActualFrameGeometry().x, x);
});

tests.register("Overview: a floating window hidden from the window switcher is left out (picture-in-picture)", 1, () => {
    const config = getDefaultConfig();
    const { qtMock, workspaceMock } = init(config);
    overviewCalls.length = 0;

    const [a, pip] = workspaceMock.createClientsWithWidths(300, 300);
    workspaceMock.activeWindow = pip;
    qtMock.fireShortcut("window-move-to-floating");
    pip.desktops = [];
    (pip as any).skipSwitcher = true;
    qtMock.fireShortcut("overview");
    const layout = overviewLastLayout();
    for (const desktop of layout.desktops) {
        Assert.equal(desktop.floats.length, 0);
    }
    Assert.equal(layout.desktops[0].cols.length, 1);
    Assert.equal(layout.desktops[0].cols[0].wins[0].id, String(a.internalId));
});

tests.register("Overview: the drop index counts the column without the dragged window", 1, () => {
    const config = getDefaultConfig();
    config.centerGridWhenFits = false;
    const { qtMock, workspaceMock, world } = init(config);
    overviewCalls.length = 0;

    const [a, b, c, d] = workspaceMock.createClientsWithWidths(200, 200, 200, 200);
    const desktop0 = workspaceMock.desktops[0];
    // one column with a, b, c from top to bottom (d stays alone to its right)
    const names = new Map<string, string>([[String(a.internalId), "a"], [String(b.internalId), "b"], [String(c.internalId), "c"], [String(d.internalId), "d"]]);
    qtMock.fireShortcut("overview");
    function order(): string {
        const col = overviewLastLayout().desktops[0].cols.find((cl: any) => cl.wins.length > 1);
        return col.wins.map((w: any) => names.get(w.id)).join("");
    }
    function drop(client: any, column: number, tile: number) {
        overviewPoll(world, [{ t: "drop", w: String(client.internalId), d: desktop0.id, c: column, i: tile }]);
    }
    drop(b, 0, 1); // below a
    drop(c, 0, 2); // below b
    const start = order();
    Assert.equal(start, "abc");
    // the top window dropped below the window that is now first (index 1 of the two that are left): top goes to the middle
    const [top, middle, bottom] = start.split("");
    const byName = (name: string) => [a, b, c, d].find(client => names.get(String(client.internalId)) === name)!;
    drop(byName(top), 0, 1);
    Assert.equal(order(), middle + top + bottom);
    // the same window to the very bottom (index 2 of the two others) and back to the very top (index 0)
    drop(byName(top), 0, 2);
    Assert.equal(order(), middle + bottom + top);
    drop(byName(top), 0, 0);
    Assert.equal(order(), top + middle + bottom);
    // the bottom window to the middle (index 1)
    drop(byName(bottom), 0, 1);
    Assert.equal(order(), top + bottom + middle);
    // a window of another column into the column, between the first two (index 1 of the three there)
    drop(d, 0, 1);
    const col = overviewLastLayout().desktops[0].cols[0].wins.map((w: any) => w.id);
    Assert.equal(col.length, 4);
    Assert.equal(col[1], String(d.internalId));
    Assert.equal(overviewLastLayout().desktops[0].cols.length, 1);
});

tests.register("Overview: click activates, goto and scroll", 1, () => {
    const config = getDefaultConfig();
    const { qtMock, workspaceMock, world } = init(config);
    overviewCalls.length = 0;

    const [a, b, c] = workspaceMock.createClientsWithWidths(300, 300, 300);
    const desktop1 = workspaceMock.desktops[1];
    workspaceMock.activeWindow = a;
    qtMock.fireShortcut("overview");

    overviewPoll(world, [{ t: "activate", w: String(c.internalId), d: workspaceMock.desktops[0].id }]);
    Assert.equal(workspaceMock.activeWindow, c);

    overviewPoll(world, [{ t: "goto", i: 1 }]);
    Assert.equal(workspaceMock.currentDesktop, desktop1);
    overviewPoll(world, [{ t: "goto", i: 0 }]);
    Assert.equal(workspaceMock.currentDesktop, workspaceMock.desktops[0]);

    const x0 = a.getActualFrameGeometry().x;
    overviewPoll(world, [{ t: "scroll", d: workspaceMock.desktops[0].id, x: 100 }]);
    Assert.assert(a.getActualFrameGeometry().x !== x0, { message: "the view scrolled" });
    // the answer to a poll carries the new layout while it is open
    Assert.equal(overviewCalls[overviewCalls.length - 1].member, "setLayout");
});

tests.register("Overview: a burst of scroll events relays out once (issue 127)", 1, () => {
    const config = getDefaultConfig();
    const { qtMock, workspaceMock, world } = init(config);
    const [a, b, c] = workspaceMock.createClientsWithWidths(300, 300, 300);
    workspaceMock.activeWindow = a;
    qtMock.fireShortcut("overview");
    const d0 = workspaceMock.desktops[0].id;
    const d1 = workspaceMock.desktops[1].id;

    let moves = 0;
    a.frameGeometryChanged.connect(() => moves++);
    const x0 = a.getActualFrameGeometry().x;
    overviewPoll(world, [{ t: "scroll", d: d0, x: 10 }]);
    const movesPerScroll = moves;
    Assert.assert(movesPerScroll > 0, { message: "one scroll moves the window" });
    moves = 0;
    const scrolls = [10, 20, 30, 40, 50, 60].map(x => ({ t: "scroll", d: d0, x: x }));
    overviewPoll(world, scrolls);
    Assert.equal(moves, movesPerScroll);
    const xFinal = a.getActualFrameGeometry().x;

    // the same offset set by a lone event lands on the same geometry
    overviewPoll(world, [{ t: "scroll", d: d0, x: 0 }]);
    Assert.equal(a.getActualFrameGeometry().x, x0);
    overviewPoll(world, [{ t: "scroll", d: d0, x: 60 }]);
    Assert.equal(a.getActualFrameGeometry().x, xFinal);

    // scrolls apart from each other (another event or desktop between them) all still apply
    moves = 0;
    overviewPoll(world, [{ t: "scroll", d: d0, x: 0 }, { t: "scroll", d: d1, x: 5 }, { t: "scroll", d: d0, x: 60 }]);
    Assert.equal(moves, 2 * movesPerScroll);
});

tests.register("Overview: 4-finger swipe follows the fingers and settles", 1, () => {
    const config = getDefaultConfig();
    const { qtMock, workspaceMock, world } = init(config);
    overviewCalls.length = 0;
    workspaceMock.createClients(2);

    function progressOf(call: { member: string, arg: string }) {
        return JSON.parse(call.arg).p;
    }

    // 3 fingers are not the overview
    world.gestureRaw(JSON.stringify({ id: 1, f: 3, phase: "v", end: false, ev: [[0, -30]] }));
    Assert.equal(overviewCalls.length, 0);

    // up: dy is negative; 120 units is 0.4 of the 300
    world.gestureRaw(JSON.stringify({ id: 2, f: 4, phase: "v", end: false, ev: [[0, -40], [20, -40], [40, -40]] }));
    const calls = overviewCalls.filter(c => c.member === "gesture");
    Assert.assert(JSON.parse(calls[0].arg).layout !== undefined, { message: "the first call carries the layout" });
    Assert.assert(Math.abs(progressOf(calls[calls.length - 1]) - 0.4) < 1e-9, { message: "120 of 300 units is 0.4" });

    // let go slowly at that point: rounds to the nearest end, here the closed one
    world.gestureRaw(JSON.stringify({ id: 2, f: 4, phase: "v", end: true, ev: [[400, 0]] }));
    const settle = JSON.parse(overviewCalls[overviewCalls.length - 1].arg);
    Assert.equal(settle.settle, false);

    // a fast swipe up is thrown open
    overviewCalls.length = 0;
    world.gestureRaw(JSON.stringify({ id: 3, f: 4, phase: "v", end: false, ev: [[0, -20], [10, -30], [20, -40], [30, -40]] }));
    world.gestureRaw(JSON.stringify({ id: 3, f: 4, phase: "v", end: true, ev: [[31, 0]] }));
    const open = JSON.parse(overviewCalls[overviewCalls.length - 1].arg);
    Assert.equal(open.settle, true);
    Assert.assert(open.v > 0, { message: "with the velocity of the swipe" });
});

tests.register("Overview: Meta+O keeps working after cancelled swipes and early polls", 1, () => {
    const config = getDefaultConfig();
    const { qtMock, workspaceMock, world } = init(config);
    workspaceMock.createClientsWithWidths(300, 300);
    overviewCalls.length = 0;
    const swipe = (end: boolean) => world.gestureRaw(JSON.stringify({ phase: "v", f: 4, end: end, ev: end ? [] : [[0, -40]] }));
    for (let i = 0; i < 50; i++) {
        if (i % 3 === 0) {
            swipe(false); // started, never ended
            Assert.assert(overviewCalls[overviewCalls.length - 1].member === "gesture", { message: "the swipe reached the effect" });
        }
        const before = overviewCalls.filter(c => c.member === "toggle").length;
        qtMock.fireShortcut("overview");
        Assert.equal(overviewCalls.filter(c => c.member === "toggle").length, before + 1);
        if (i % 2 === 0) {
            overviewPoll(world, [], i % 4 === 0); // polls that arrive at any state
        }
        if (i % 5 === 0) {
            overviewPoll(world, [{ t: "activate", w: "nope", d: workspaceMock.desktops[0].id }]);
        }
    }
    swipe(true);
    qtMock.fireShortcut("overview");
    Assert.equal(overviewCalls[overviewCalls.length - 1].member, "toggle");
});

tests.register("Overview: no cursor warps and no focus follows mouse while it is up", 1, () => {
    const config = getDefaultConfig();
    config.cursorFollowsFocus = true;
    const { qtMock, workspaceMock, world } = init(config);
    const [a, b, c] = workspaceMock.createClientsWithWidths(300, 300, 300);
    workspaceMock.stackingOrder.push(a, b, c);
    const ffm = new FocusFollowsMouse(() => false, 100);
    const originalQmlBase = qmlBase;
    const base: any = { overviewEffect: true, overviewPolling: false, overviewCall: "", queryPointerButtons: (callback: (buttons: number) => void) => callback(0), warpPointer: (x: number, y: number) => workspaceMock.warpPointerTo(x, y) };
    qmlBase = base;
    try {
        const hover = (client: MockKwinClient) => {
            const frame = client.getActualFrameGeometry();
            workspaceMock.cursorPos = new MockQmlPoint(Math.floor(frame.x + frame.width / 2), Math.floor(frame.y + frame.height / 2));
            workspaceMock.cursorPosChanged.fire();
        };
        workspaceMock.activeWindow = a;
        hover(a);
        qtMock.fireShortcut("overview");
        Assert.assert(base.overviewPolling, { message: "the overview is up" });

        // a drop makes Klass focus the window: the pointer stays where it is
        const before = new MockQmlPoint(workspaceMock.cursorPos.x, workspaceMock.cursorPos.y);
        qtMock.fireShortcut("focus-right");
        Assert.equal(workspaceMock.activeWindow, b);
        Assert.equal(workspaceMock.cursorPos.x, before.x);
        Assert.equal(workspaceMock.cursorPos.y, before.y);
        // and hovering a window below the overview does not give it the focus
        hover(c);
        Assert.assert(workspaceMock.activeWindow === b, { message: "no focus follows mouse in the overview" });

        // the overview is closed: both work again
        base.overviewPolling = false;
        hover(a);
        Assert.assert(workspaceMock.activeWindow === a, { message: "focus follows the mouse again" });
        qtMock.fireShortcut("focus-right");
        Assert.assert(rectContainsPoint(b.getActualFrameGeometry(), workspaceMock.cursorPos), { message: "the cursor follows the focus again" });
    } finally {
        qmlBase = originalQmlBase;
        ffm.destroy();
    }
});

// niri: hovering never changes the focus in the overview and closing it (key, Escape, swipe, hot corner) keeps the
// focused window; only a click ("activate" event) switches to the window, its desktop and its column.
tests.register("Overview: closing keeps the focus, a click activates the window on its desktop", 1, () => {
    const config = getDefaultConfig();
    config.centerGridWhenFits = false;
    const { qtMock, workspaceMock, world } = init(config);
    overviewCalls.length = 0;

    const [a, b, c] = workspaceMock.createClientsWithWidths(600, 600, 600);
    const desktop1 = workspaceMock.desktops[1];
    workspaceMock.activeWindow = b;
    qtMock.fireShortcut("overview");
    overviewPoll(world, []);
    qtMock.fireShortcut("overview"); // closed with no click: nothing moves the focus
    overviewPoll(world, [], false);
    Assert.equal(workspaceMock.activeWindow, b);
    Assert.equal(workspaceMock.currentDesktop, workspaceMock.desktops[0]);

    // a window on another desktop is clicked: its desktop is shown and it is focused
    workspaceMock.activeWindow = c;
    qtMock.fireShortcut("window-move-to-desktop-2");
    workspaceMock.currentDesktop = workspaceMock.desktops[0];
    workspaceMock.activeWindow = a;
    qtMock.fireShortcut("overview");
    overviewPoll(world, [{ t: "activate", w: String(c.internalId), d: desktop1.id }]);
    Assert.equal(workspaceMock.activeWindow, c);
    Assert.equal(workspaceMock.currentDesktop, desktop1);
});

tests.register("Overview: does not open in Plasma's edit mode", 1, () => {
    const { qtMock, workspaceMock, world } = init(getDefaultConfig());
    workspaceMock.createClients(2);
    overviewCalls.length = 0;
    try {
        setPlasmaEditModeForTests(true);
        qtMock.fireShortcut("overview");
        qtMock.fireShortcut("overview-open");
        const swipe = { phase: "v", end: false, f: 4, ev: [[0, -100], [10, -100], [20, -100]] };
        world.gestureRaw(JSON.stringify(swipe));
        world.gestureRaw(JSON.stringify({ ...swipe, end: true }));
        Assert.equal(overviewCalls.filter(c => c.member === "toggle" || c.member === "gesture").length, 0);
        setPlasmaEditModeForTests(false);
        qtMock.fireShortcut("overview");
        Assert.equal(overviewCalls[overviewCalls.length - 1].member, "toggle");
        // an open overview can still be closed
        setPlasmaEditModeForTests(true);
        qtMock.fireShortcut("overview");
        Assert.equal(overviewCalls.filter(c => c.member === "toggle").length, 2);
    } finally {
        setPlasmaEditModeForTests(false);
    }
});

tests.register("Overview: dragging a window out of a column re-lays out the other one, cancel and drop restore", 1, () => {
    const config = getDefaultConfig();
    config.centerGridWhenFits = false;
    const { qtMock, workspaceMock, world } = init(config);
    overviewCalls.length = 0;

    const [a, b, c] = workspaceMock.createClientsWithWidths(200, 200, 200);
    const desktop0 = workspaceMock.desktops[0];
    qtMock.fireShortcut("overview");
    overviewPoll(world, [{ t: "drop", w: String(b.internalId), d: desktop0.id, c: 0, i: 1 }]);
    const half = a.getActualFrameGeometry().height;
    const bY = b.getActualFrameGeometry().y;
    Assert.assert(b.getActualFrameGeometry().y > a.getActualFrameGeometry().y, { message: "stacked" });

    // held: the other window fills the column, the layout still shows both
    overviewPoll(world, [{ t: "dragstart", w: String(b.internalId) }]);
    Assert.assert(a.getActualFrameGeometry().height > half, { message: "the other window grew" });
    const col = overviewLastLayout().desktops[0].cols[0];
    Assert.equal(col.wins.length, 2);
    Assert.equal(col.wins[1].id, String(b.internalId));
    Assert.equal(overviewLastLayout().desktops[0].floats.length, 0);

    // cancelled: back as before
    overviewPoll(world, [{ t: "dragend", w: String(b.internalId) }]);
    Assert.equal(a.getActualFrameGeometry().height, half);
    Assert.equal(b.getActualFrameGeometry().y, bY);
    Assert.equal(overviewLastLayout().desktops[0].cols[0].wins.length, 2);

    // dropped in place: restored, and a layout is sent even though nothing changed
    overviewPoll(world, [{ t: "dragstart", w: String(b.internalId) }]);
    overviewCalls.length = 0;
    overviewPoll(world, [{ t: "drop", w: String(b.internalId), d: desktop0.id, c: 0, i: 1 }]);
    Assert.equal(a.getActualFrameGeometry().height, half);
    Assert.equal(overviewCalls[overviewCalls.length - 1].member, "setLayout");
    overviewCalls.length = 0;
    overviewPoll(world, [{ t: "drop", w: String(b.internalId), d: desktop0.id, c: 0, i: 1 }]);
    Assert.equal(overviewCalls[overviewCalls.length - 1].member, "setLayout");
});

tests.register("Overview: a tabbed column draws only the shown tab", 1, () => {
    const config = getDefaultConfig();
    const { qtMock, workspaceMock, world } = init(config);
    overviewCalls.length = 0;

    const [a, b] = workspaceMock.createClientsWithWidths(300, 300);
    qtMock.fireShortcut("window-consume-or-expel-left"); // [a b]
    qtMock.fireShortcut("column-toggle-tabbed");
    workspaceMock.activeWindow = b;
    qtMock.fireShortcut("overview");
    let wins = overviewLastLayout().desktops[0].cols[0].wins;
    Assert.equal(wins.length, 2);
    Assert.equal(wins.filter((w: any) => w.top).map((w: any) => w.id).join(","), String(b.internalId));

    workspaceMock.activeWindow = a;
    overviewPoll(world, []);
    wins = overviewLastLayout().desktops[0].cols[0].wins;
    Assert.equal(wins.filter((w: any) => w.top).map((w: any) => w.id).join(","), String(a.internalId));
});

tests.register("Overview: a window dragged out of a column and dropped back gets its share of the height", 1, () => {
    const config = getDefaultConfig();
    config.centerGridWhenFits = false;
    const { qtMock, workspaceMock, world } = init(config);
    overviewCalls.length = 0;

    const [a, b] = workspaceMock.createClientsWithWidths(300, 300);
    const desktop0 = workspaceMock.desktops[0];
    qtMock.fireShortcut("overview");
    overviewPoll(world, [{ t: "drop", w: String(b.internalId), d: desktop0.id, c: 0, i: 1 }]);
    const half = a.getActualFrameGeometry().height;
    Assert.equal(b.getActualFrameGeometry().height, half, { message: "first drop: even" });

    // no read jitter: the stale ask only shows when the size read equals the asked one
    const random = Math.random;
    const realNow = Date.now;
    let now = realNow();
    Math.random = () => 0.9;
    Date.now = () => now;
    MockQmlTimer.deferIntervals.add(500);
    try {
        // a is slow: the drop asks half and then full again before it commits the half
        a.slowClient = true;
        overviewPoll(world, [{ t: "dragstart", w: String(b.internalId) }]);
        a.commitRequestedGeometry(); // full
        overviewPoll(world, [{ t: "drop", w: String(b.internalId), d: desktop0.id, c: 1, i: -1 }]);
        // the wait for a partial commit is over and the client still has its old size, twice
        now += 600;
        MockQmlTimer.flush();
        a.frameGeometryChanged.fire(a.getRealFrameGeometry());
        a.commitRequestedGeometry();

        a.slowClient = false;
        overviewPoll(world, [{ t: "drop", w: String(b.internalId), d: desktop0.id, c: 0, i: 0 }]);
        Assert.equal(b.getActualFrameGeometry().height, half, { message: "second drop: even" });
        Assert.equal(a.getActualFrameGeometry().height, half);
    } finally {
        Math.random = random;
        Date.now = realNow;
        MockQmlTimer.deferIntervals.clear();
        MockQmlTimer.flush();
    }
});

tests.register("Overview: a window dragged out to the left and dropped back gets its share of the height", 1, () => {
    const config = getDefaultConfig();
    config.centerGridWhenFits = false;
    const { qtMock, workspaceMock, world } = init(config);
    overviewCalls.length = 0;

    const [a, b] = workspaceMock.createClientsWithWidths(300, 300);
    const desktop0 = workspaceMock.desktops[0];
    qtMock.fireShortcut("overview");
    overviewPoll(world, [{ t: "drop", w: String(b.internalId), d: desktop0.id, c: 0, i: 1 }]);
    const half = a.getActualFrameGeometry().height;

    const random = Math.random;
    Math.random = () => 0.9;
    try {
        // a is slow: the drag asks it full, the drop half and then full again
        a.slowClient = true;
        overviewPoll(world, [{ t: "dragstart", w: String(b.internalId) }]);
        a.commitRequestedGeometry(); // full
        const x = a.getRealFrameGeometry().x;
        overviewPoll(world, [{ t: "drop", w: String(b.internalId), d: desktop0.id, c: 0, i: -1 }]);
        Assert.assert(a.getRealFrameGeometry().x > x, { message: "a moved right at its full height" });
        // the moves of a's column (the scroll) are not answers to the superseded ask for half
        a.frameGeometryChanged.fire(a.getRealFrameGeometry());
        a.frameGeometryChanged.fire(a.getRealFrameGeometry());
        a.commitRequestedGeometry();

        a.slowClient = false;
        overviewPoll(world, [{ t: "drop", w: String(b.internalId), d: desktop0.id, c: 0, i: 0 }]);
        Assert.equal(b.getActualFrameGeometry().height, half, { message: "second drop: even" });
        Assert.equal(a.getActualFrameGeometry().height, half);
    } finally {
        Math.random = random;
    }
});

// The overview closes onto the layout's rect of a window and the normal view takes over at the window's frame: a full-screen
// or maximized window must be in the layout exactly where it is, or it jumps on the last frame (by the width of a panel
// for a full-screen window outside the grid, which the slot leaves room for)
for (const kind of ["full-screen", "maximized"]) {
    for (const inGrid of [true, false]) {
        for (const panel of [0, 48]) {
            tests.register(`Overview: a ${kind} window is in the layout where it is (${inGrid ? "in" : "outside"} the grid, panel ${panel})`, 1, () => {
                const config = getDefaultConfig();
                config.tileFullScreen = inGrid;
                config.tileMaximized = inGrid;
                const { qtMock, workspaceMock, world } = init(config, { width: 1600, height: 900 });
                workspaceMock.panelLeft = panel;
                overviewCalls.length = 0;

                const clients = workspaceMock.createClientsWithWidths(500, 700, 600);
                const special = clients[1];
                workspaceMock.activeWindow = special;
                if (kind === "full-screen") {
                    special.fullScreen = true;
                } else {
                    special.setMaximize(true, true);
                }
                const expected = kind === "full-screen" ? screen : new MockQmlRect(panel, 0, screen.width - panel, screen.height);
                // also with the view scrolled off the column, where the focused window still fills its area
                for (const offset of [0, 37]) {
                    if (offset !== 0) {
                        world.do((clientManager, desktopManager) => {
                            const desktop = desktopManager.getCurrentDesktop()!;
                            desktop.adjustScroll(offset, true);
                            desktop.forceArrange();
                        });
                    }
                    Assert.equalRects(special.getActualFrameGeometry(), expected, { message: `the window fills its area (offset ${offset})` });
                    qtMock.fireShortcut("overview");
                    const layout = overviewLastLayout();
                    const win = layout.desktops[0].cols.flatMap((col: any) => col.wins).find((w: any) => w.id === String(special.internalId));
                    Assert.assert(win !== undefined, { message: "the window is in the layout" });
                    const frame = special.getActualFrameGeometry();
                    Assert.equalArrays([win.x, win.y, win.w, win.h], [frame.x, frame.y, frame.width, frame.height].map(Math.round),
                        { message: `the layout's rect is the frame (offset ${offset})` });
                    qtMock.fireShortcut("overview");
                    overviewPoll(world, [], false);
                }
            });
        }
    }
}

tests.register("Overview: a layout change while it is open is sent at once, not with the next poll", 1, () => {
    const config = getDefaultConfig();
    const { qtMock, workspaceMock } = init(config);
    const [a, b] = workspaceMock.createClientsWithWidths(200, 300);
    workspaceMock.activeWindow = a;
    qtMock.fireShortcut("overview");
    overviewCalls.length = 0;
    qtMock.fireShortcut("column-move-right");
    const last = overviewCalls[overviewCalls.length - 1];
    Assert.assert(last !== undefined && last.member === "setLayout", { message: "the new layout was sent" });
    const cols = JSON.parse(last.arg).desktops[0].cols;
    Assert.equal(cols[0].wins[0].id, String(b.internalId));
    Assert.equal(cols[1].wins[0].id, String(a.internalId));
});

tests.register("Overview: a shortcut during an overview swipe ends that swipe", 1, () => {
    const config = getDefaultConfig();
    const { qtMock, workspaceMock, world } = init(config);
    workspaceMock.createClientsWithWidths(300, 300);
    overviewCalls.length = 0;
    const swipe = (end: boolean, ev: number[][], id = 7) => world.gestureRaw(JSON.stringify({ id: id, phase: "v", end: end, ev: ev, a: "o" }));

    swipe(false, [[1000, -30], [1010, -30]]);
    Assert.equal(overviewCalls.filter(c => c.member === "gesture").length > 0, true, { message: "the swipe drives the overview" });
    qtMock.fireShortcut("overview");
    Assert.equal(world["overview"].isOpen(), true);

    overviewCalls.length = 0;
    swipe(false, [[1020, 40], [1030, 40]]);
    swipe(true, [[1040, 40]]);
    Assert.equal(overviewCalls.filter(c => c.member === "gesture").length, 0, { message: "the rest of the swipe does nothing" });
    Assert.equal(world["overview"].isOpen(), true);

    // the next swipe works again and starts from the open overview
    swipe(false, [[2000, 30]], 8);
    const first = overviewCalls.find(c => c.member === "gesture");
    Assert.assert(first !== undefined);
});

tests.register("Overview: a swipe that lands on a settling overview starts from where it is (no jump)", 1, () => {
    const config = getDefaultConfig();
    const { qtMock, workspaceMock, world } = init(config);
    workspaceMock.createClientsWithWidths(300, 300);
    const swipe = (end: boolean, ev: number[][], id: number) => world.gestureRaw(JSON.stringify({ id: id, phase: "v", end: end, ev: ev, a: "o" }));

    // an open swipe let go: the overview settles towards open, the effect is at 0.4 when the next swipe lands
    swipe(false, [[1000, -30], [1010, -30], [1020, -30]], 1);
    swipe(true, [[1030, 0]], 1);
    world.overviewPoll(JSON.stringify({ open: true, run: true, p: 0.4, events: [] }));
    overviewCalls.length = 0;
    swipe(false, [[2000, 3]], 2);
    const value = JSON.parse(overviewCalls.filter(c => c.member === "gesture").map(c => c.arg).filter(a => a.includes("\"p\""))[0]).p;
    Assert.assert(Math.abs(value - 0.4) < 0.1, { message: "the swipe continues from the settling progress 0.4, not from fully open: " + value });
});

tests.register("Overview: a window with opacity 0 is left out of the layout (issue 126)", 1, () => {
    const config = getDefaultConfig();
    const { qtMock, workspaceMock } = init(config);
    overviewCalls.length = 0;

    const [a, ghost, c] = workspaceMock.createClientsWithWidths(200, 300, 250);
    ghost.opacity = 0;
    workspaceMock.activeWindow = a;
    qtMock.fireShortcut("overview");
    const ids = overviewLastLayout().desktops[0].cols.flatMap((col: any) => col.wins.map((w: any) => w.id));
    Assert.equal(ids.length, 2);
    Assert.assert(ids.includes(String(a.internalId)) && ids.includes(String(c.internalId)), { message: "the others stay" });
    Assert.assert(!ids.includes(String(ghost.internalId)), { message: "the invisible window is not in the layout" });

    // partly transparent windows stay
    ghost.opacity = 0.3;
    qtMock.fireShortcut("overview");
    qtMock.fireShortcut("overview");
    const again = overviewLastLayout().desktops[0].cols.flatMap((col: any) => col.wins.map((w: any) => w.id));
    Assert.assert(again.includes(String(ghost.internalId)), { message: "opacity above 0 is drawn" });
});

tests.register("Overview: a window that appears or a desktop switch asks the effect to build tiles on idle", 1, () => {
    const config = getDefaultConfig();
    const { workspaceMock } = init(config);
    const originalQmlBase = qmlBase;
    const base: any = { overviewEffect: true, overviewPolling: false, overviewCall: "", overviewWarmPoke: 0, queryX11Window: (id: string, callback: (x11: boolean) => void) => callback(false) };
    qmlBase = base;
    try {
        workspaceMock.createClients(1);
        const afterFirst = base.overviewWarmPoke;
        Assert.assert(afterFirst > 0, { message: "a new window pokes the warm-up" });
        workspaceMock.createClients(1);
        Assert.assert(base.overviewWarmPoke > afterFirst, { message: "and the next one does too" });
        // no effect, nothing to warm
        base.overviewEffect = false;
        const before = base.overviewWarmPoke;
        workspaceMock.createClients(1);
        Assert.equal(base.overviewWarmPoke, before);
    } finally {
        qmlBase = originalQmlBase;
    }
});

tests.register("Overview: dropping a window past the first/last desktop creates a new one there", 4, () => {
    const config = getDefaultConfig();
    config.dynamicDesktops = false;
    config.centerGridWhenFits = false;
    const { qtMock, workspaceMock, world } = init(config);
    overviewCalls.length = 0;

    const [a, b, c] = workspaceMock.createClientsWithWidths(200, 200, 200);
    const [d0, d1] = workspaceMock.desktops;
    const clientManager = getClientManager(world);
    // b joins a's column, so dragging b out leaves a alone and no empty column behind
    qtMock.fireShortcut("overview");
    overviewPoll(world, [{ t: "drop", w: String(b.internalId), d: d0.id, c: 0, i: 1 }]);
    const column = overviewLastLayout().desktops[0].cols[0];
    Assert.equal(column.wins.length, 2);

    // dragged above the first desktop: a new desktop at the top, the window tiled there
    overviewPoll(world, [{ t: "dragstart", w: String(b.internalId) }, { t: "dropnew", w: String(b.internalId), e: -1 }]);
    Assert.equal(workspaceMock.desktops.length, 3);
    const top = workspaceMock.desktops[0];
    Assert.assert(top !== d0 && top !== d1, { message: "a new desktop was created at the top" });
    Assert.equalArrays(b.desktops, [top]);
    Assert.tiledClient(clientManager, b);
    Assert.equal(workspaceMock.activeWindow, b);
    Assert.equal(overviewLastLayout().desktops[0].id, top.id);
    Assert.equal(overviewLastLayout().desktops[0].cols.length, 1);
    Assert.equal(overviewLastLayout().desktops[0].cols[0].wins[0].id, String(b.internalId));
    // the source column closed up around a, next to c
    Assert.equal(overviewLastLayout().desktops[1].cols.length, 2);
    Assert.equal(overviewLastLayout().desktops[1].cols[0].wins.length, 1);
    Assert.equal(overviewLastLayout().desktops[1].cols[0].wins[0].id, String(a.internalId));

    // c dropped below the last desktop: a new desktop at the end
    overviewPoll(world, [{ t: "dragstart", w: String(c.internalId) }, { t: "dropnew", w: String(c.internalId), e: 1 }]);
    Assert.equal(workspaceMock.desktops.length, 4);
    const bottom = workspaceMock.desktops[3];
    Assert.assert(bottom !== d0 && bottom !== d1 && bottom !== top, { message: "a new desktop was created at the bottom" });
    Assert.equalArrays(c.desktops, [bottom]);
    Assert.tiledClient(clientManager, c);
    const layout = overviewLastLayout();
    Assert.equal(layout.desktops[3].id, bottom.id);
    Assert.equal(layout.desktops[3].cols[0].wins[0].id, String(c.internalId));
    // unnamed desktops are renumbered after the insertion
    Assert.equalArrays(workspaceMock.desktops.map(desktop => desktop.name), ["Desktop 1", "Desktop 2", "Desktop 3", "Desktop 4"]);
});

tests.register("Overview: dropping a floating window past an end creates a desktop and keeps it floating", 2, () => {
    const config = getDefaultConfig();
    config.dynamicDesktops = false;
    const { qtMock, workspaceMock, world } = init(config);

    const [a, b] = workspaceMock.createClientsWithWidths(300, 300);
    const clientManager = getClientManager(world);
    workspaceMock.activeWindow = b;
    qtMock.fireShortcut("window-move-to-floating");
    Assert.assert(!clientManager.findTiledWindow(b), { message: "b floats" });
    qtMock.fireShortcut("overview");

    overviewPoll(world, [{ t: "dropfnew", w: String(b.internalId), e: -1, x: 40, y: 50 }]);
    Assert.equal(workspaceMock.desktops.length, 3);
    const top = workspaceMock.desktops[0];
    Assert.equalArrays(b.desktops, [top]);
    Assert.equalArrays(a.desktops, [workspaceMock.desktops[1]]);
    Assert.assert(!clientManager.findTiledWindow(b), { message: "still floating on the new desktop" });
    Assert.equal(b.getActualFrameGeometry().x, 40);
    Assert.equal(b.getActualFrameGeometry().y, 50);
    Assert.equal(workspaceMock.activeWindow, b);
    const layout = overviewLastLayout();
    Assert.equal(layout.desktops[0].id, top.id);
    Assert.equal(layout.desktops[0].floats.length, 1);
    Assert.equal(layout.desktops[0].floats[0].id, String(b.internalId));
    Assert.equal(layout.desktops[0].cols.length, 0);
});

tests.register("Overview: cancelling a drag past an end creates no desktop", 2, () => {
    const config = getDefaultConfig();
    config.dynamicDesktops = false;
    const { qtMock, workspaceMock, world } = init(config);

    const [a, b] = workspaceMock.createClientsWithWidths(300, 300);
    const before = workspaceMock.desktops.slice();
    qtMock.fireShortcut("overview");

    // the provisional desktop lives only in the QML until the drop; a cancelled drag only ends the drag
    overviewPoll(world, [{ t: "dragstart", w: String(b.internalId) }, { t: "dragend", w: String(b.internalId) }]);
    Assert.equal(workspaceMock.desktops.length, before.length);
    Assert.equalArrays(workspaceMock.desktops, before);
    Assert.equalArrays(b.desktops, [before[0]]);
    Assert.equalArrays(a.desktops, [before[0]]);

    // dropping back on an existing desktop does not create one either
    overviewPoll(world, [{ t: "dragstart", w: String(b.internalId) }, { t: "drop", w: String(b.internalId), d: before[1].id, c: 0, i: -1 }]);
    Assert.equal(workspaceMock.desktops.length, before.length);
    Assert.equalArrays(b.desktops, [before[1]]);
});

tests.register("Overview: a new desktop dropped past the end keeps dynamic desktop invariants", 3, () => {
    const config = getDefaultConfig();
    config.dynamicDesktops = true;
    const { qtMock, workspaceMock, world } = init(config);
    const [a, b] = workspaceMock.createClients(2);
    const clientManager = getClientManager(world);
    workspaceMock.activeWindow = b;
    qtMock.fireShortcut("overview");

    // above the first desktop
    overviewPoll(world, [{ t: "dropnew", w: String(b.internalId), e: -1 }]);
    const top = workspaceMock.desktops[0];
    Assert.equalArrays(b.desktops, [top]);
    Assert.assert(!clientManager.isDesktopOccupied(workspaceMock.desktops[workspaceMock.desktops.length - 1]),
        { message: "the empty trailing desktop is still there" });

    // below the last desktop: the new one takes the window and a fresh empty one appears at the bottom
    overviewPoll(world, [{ t: "dragstart", w: String(a.internalId) }, { t: "dropnew", w: String(a.internalId), e: 1 }]);
    const desktops = workspaceMock.desktops;
    const last = desktops[desktops.length - 1];
    const beforeLast = desktops[desktops.length - 2];
    Assert.assert(!clientManager.isDesktopOccupied(last), { message: "still one empty desktop at the bottom" });
    Assert.equalArrays(a.desktops, [beforeLast]);
    Assert.tiledClient(clientManager, a);
    Assert.equalArrays(b.desktops, [top]);
    Assert.equal(new Set(desktops.map(desktop => desktop.name)).size, desktops.length,
        { message: "renumbered desktops have unique names" });
    Assert.equal(desktops[desktops.length - 1].name, "Desktop " + desktops.length);
});

tests.register("Overview: new-desktop drops reject the wrong window kind", 2, () => {
    const config = getDefaultConfig();
    config.dynamicDesktops = false;
    const { qtMock, workspaceMock, world } = init(config);

    const [a, b] = workspaceMock.createClientsWithWidths(300, 300);
    workspaceMock.activeWindow = b;
    qtMock.fireShortcut("window-move-to-floating");
    qtMock.fireShortcut("overview");
    const count = workspaceMock.desktops.length;

    // a floating window cannot be dropped with the tiled event, nor a tiled one with the floating event
    overviewPoll(world, [{ t: "dropnew", w: String(b.internalId), e: -1 }]);
    Assert.equal(workspaceMock.desktops.length, count);
    overviewPoll(world, [{ t: "dropfnew", w: String(a.internalId), e: -1, x: 10, y: 10 }]);
    Assert.equal(workspaceMock.desktops.length, count);
    Assert.equalArrays(a.desktops, [workspaceMock.desktops[0]]);
});

tests.register("Overview: a window that closes while it is held is not put back", 1, () => {
    const config = getDefaultConfig();
    const { qtMock, workspaceMock, world } = init(config);
    const [a, b, c] = workspaceMock.createClientsWithWidths(200, 200, 200);
    const desktop0 = workspaceMock.desktops[0];
    qtMock.fireShortcut("overview");
    overviewPoll(world, [{ t: "drop", w: String(b.internalId), d: desktop0.id, c: 0, i: 1 }]);
    overviewPoll(world, [{ t: "dragstart", w: String(b.internalId) }]);
    workspaceMock.removeWindow(b);
    // the end of the drag and the next one must not bring the closed window back
    overviewPoll(world, [{ t: "dragend" }]);
    overviewPoll(world, [{ t: "dragstart", w: String(a.internalId) }, { t: "dragend" }]);
    world.do(clientManager => {
        Assert.assert(!clientManager.hasClient(b), { message: "the closed window is gone" });
        Assert.assert(clientManager.findTiledWindow(b) === null, { message: "and in no column" });
    });
    world.do((cm, dm) => {
        const clients = dm.getCurrentDesktop()!.grid.getColumns().flatMap(column => column.getWindows().map(w => w.client.kwinClient));
        Assert.assert(!clients.includes(b), { message: "the closed window is not in a column" });
        Assert.equal(clients.length, 2);
    });
});
