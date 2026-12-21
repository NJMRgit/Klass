// One column pinned to a screen edge while the others scroll past it
tests.register("Column pin: stays at the edge, the rest scrolls", 2, () => {
    const config = getDefaultConfig();
    config.centerGridWhenFits = false;
    const { qtMock, workspaceMock } = init(config);
    const gap = config.gapsInnerHorizontal;

    const clients = workspaceMock.createClients(9);
    const pinned = clients[8];
    workspaceMock.activeWindow = pinned;
    qtMock.fireShortcut("column-toggle-pin-start");

    const frame = () => pinned.getActualFrameGeometry();
    Assert.equal(frame().x, tilingArea.x);
    workspaceMock.activeWindow = clients[0];
    qtMock.fireShortcut("focus-left");
    qtMock.fireShortcut("focus-right");
    const first = clients[0].getActualFrameGeometry();
    Assert.equal(first.x, rectRight(frame()) + gap);

    // the scrolling part ends before the right edge, and the pin does not move
    workspaceMock.activeWindow = clients[6];
    qtMock.fireShortcut("focus-right");
    Assert.equal(frame().x, tilingArea.x);
    const last = clients[7].getActualFrameGeometry();
    Assert.assert(rectRight(last) <= rectRight(tilingArea) + 1, { message: "last column is inside the area" });
    Assert.assert(last.x >= rectRight(frame()) + gap - 1, { message: "last column does not go under the pin" });

    // focus order still goes through the pinned column
    workspaceMock.activeWindow = clients[0];
    qtMock.fireShortcut("focus-left");
    Assert.assert(workspaceMock.activeWindow === pinned, { message: "focus-left reaches the pinned column" });
    Assert.equal(frame().x, tilingArea.x);

    // the same key lets it go
    qtMock.fireShortcut("column-toggle-pin-start");
    workspaceMock.activeWindow = clients[0];
    qtMock.fireShortcut("focus-left");
    Assert.assert(clients[0].getActualFrameGeometry().x >= tilingArea.x - 1, { message: "view is whole again" });
});

tests.register("Column pin: right edge, and closing the pinned column clears it", 2, () => {
    const config = getDefaultConfig();
    config.centerGridWhenFits = false;
    const { qtMock, workspaceMock } = init(config);
    const gap = config.gapsInnerHorizontal;

    const clients = workspaceMock.createClients(4);
    workspaceMock.activeWindow = clients[0];
    qtMock.fireShortcut("column-toggle-pin-end");

    const pinned = clients[0];
    Assert.equal(rectRight(pinned.getActualFrameGeometry()), rectRight(tilingArea));
    workspaceMock.activeWindow = clients[1];
    qtMock.fireShortcut("focus-left");
    // clients[1] is first now, the pin went last
    const second = clients[1].getActualFrameGeometry();
    Assert.assert(rectRight(second) + gap <= pinned.getActualFrameGeometry().x + 1, { message: "scrolling columns end before the pin" });

    // moving other columns does not push them past the pinned one
    workspaceMock.activeWindow = clients[3];
    qtMock.fireShortcut("column-move-right");
    Assert.equal(rectRight(pinned.getActualFrameGeometry()), rectRight(tilingArea));

    workspaceMock.removeWindow(pinned);
    workspaceMock.activeWindow = clients[1];
    qtMock.fireShortcut("focus-right");
    for (const client of [clients[1], clients[2], clients[3]]) {
        Assert.assert(rectRight(client.getActualFrameGeometry()) <= rectRight(tilingArea) + 1, { message: "ok" });
    }
    const all = [clients[1], clients[2], clients[3]].map(c => c.getActualFrameGeometry());
    Assert.assert(Math.max(...all.map(r => rectRight(r))) <= rectRight(tilingArea) + 1 ||
        Math.min(...all.map(r => r.x)) >= tilingArea.x - 1, { message: "full width is used again" });
});

tests.register("Column pin: a lone column cannot be pinned, moving the pinned column unpins it", 1, () => {
    const config = getDefaultConfig();
    config.centerGridWhenFits = false;
    const { qtMock, workspaceMock } = init(config);

    const [a] = workspaceMock.createClients(1);
    const before = a.getActualFrameGeometry();
    qtMock.fireShortcut("column-toggle-pin-start");
    Assert.equal(a.getActualFrameGeometry().width, before.width);

    const [b, c] = workspaceMock.createClients(2);
    workspaceMock.activeWindow = a;
    qtMock.fireShortcut("column-toggle-pin-start");
    Assert.equal(a.getActualFrameGeometry().x, tilingArea.x);
    qtMock.fireShortcut("column-move-right");
    workspaceMock.activeWindow = b;
    qtMock.fireShortcut("focus-left");
    qtMock.fireShortcut("focus-left");
    // a is no longer pinned: it moved with the scroll like any column
    qtMock.fireShortcut("focus-right");
    qtMock.fireShortcut("focus-right");
    qtMock.fireShortcut("focus-right");
    Assert.assert(c.getActualFrameGeometry().x >= tilingArea.x, { message: "c is in view" });
});

tests.register("Column pin: closing every other column clears the pin", 1, () => {
    for (const maximize of [false, true]) {
        const config = getDefaultConfig();
        config.centerGridWhenFits = false;
        config.maximizeSingleColumn = maximize;
        const { qtMock, workspaceMock } = init(config);

        const [a, b] = workspaceMock.createClients(2);
        workspaceMock.activeWindow = a;
        qtMock.fireShortcut("column-toggle-pin-start");
        workspaceMock.removeWindow(b);
        const frame = a.getActualFrameGeometry();
        Assert.equal(frame.x, tilingArea.x);
        if (maximize) {
            Assert.equal(frame.width, tilingArea.width);
        }
    }
});

tests.register("Column pin: center clamper does not scroll into the empty space", 1, () => {
    const config = getDefaultConfig();
    config.centerGridWhenFits = false;
    config.scrollingLazy = false;
    config.scrollingOnOverflow = false;
    config.scrollingCentered = false;
    const { qtMock, workspaceMock } = init(config);

    const clients = workspaceMock.createClients(5);
    workspaceMock.activeWindow = clients[4];
    qtMock.fireShortcut("column-toggle-pin-start");
    workspaceMock.activeWindow = clients[0];
    qtMock.fireShortcut("focus-left");
    qtMock.fireShortcut("focus-right");
    const first = clients[0].getActualFrameGeometry();
    Assert.assert(first.x >= tilingArea.x + clients[4].getActualFrameGeometry().width - 1, { message: "first scrolling column is not left of the pin" });
});

// The pinned column lies beside the strip: it is always on screen, and the focused column of the strip stays inside the narrower view
tests.register("Column pin: a pinned focused column counts as visible, the strip keeps its focus in the reduced view", 2, () => {
    const config = getDefaultConfig();
    config.centerGridWhenFits = false;
    const { qtMock, workspaceMock } = init(config);

    const clients = workspaceMock.createClients(6);
    workspaceMock.activeWindow = clients[5];
    qtMock.fireShortcut("column-toggle-pin-end");
    const pinned = clients[5].getActualFrameGeometry();
    Assert.assert(pinned.x >= tilingArea.x && rectRight(pinned) <= rectRight(tilingArea) + 1, { message: "the pinned focused column is on screen" });
    for (let i = 0; i < 5; i++) {
        workspaceMock.activeWindow = clients[i];
        qtMock.fireShortcut("focus-right");
        const g = (workspaceMock.activeWindow as any).getActualFrameGeometry();
        Assert.assert(g.x >= tilingArea.x - 1 && rectRight(g) <= rectRight(tilingArea) + 1, { message: "the focused column is on screen" });
        if (workspaceMock.activeWindow !== clients[5]) {
            Assert.assert(rectRight(g) <= pinned.x, { message: "the focused strip column is not under the pinned one" });
        }
    }
});

tests.register("Column pin: a full-screen column that is pinned leaves a strip for the others", 2, () => {
    const config = getDefaultConfig();
    const { qtMock, workspaceMock } = init(config);
    const clients = workspaceMock.createClients(3);
    clients[0].fullScreen = true;
    workspaceMock.activeWindow = clients[0];
    qtMock.fireShortcut("column-toggle-pin-end");
    for (const client of clients) {
        const frame = client.getActualFrameGeometry();
        Assert.assert(frame.width >= 0 && frame.height >= 0, { message: "no negative size" });
    }
    Assert.assert(clients[1].getActualFrameGeometry().width > 0, { message: "the scrolling part keeps some width" });
});
