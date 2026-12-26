tests.register("Focus follows mouse ignores the pointer while a button is held", 1, () => {
    const config = getDefaultConfig();
    const { workspaceMock } = init(config);
    const [client1, client2, client3] = workspaceMock.createClients(3);
    workspaceMock.stackingOrder.push(client1, client2, client3);
    const ffm = new FocusFollowsMouse(() => false, 100);

    let held = 0;
    const originalQmlBase = qmlBase;
    qmlBase = { queryPointerButtons: (callback: (buttons: number) => void) => callback(held) } as any;
    try {
        function hover(client: MockKwinClient) {
            const frame = client.getActualFrameGeometry();
            workspaceMock.cursorPos = new MockQmlPoint(Math.floor(frame.x + frame.width / 2), Math.floor(frame.y + frame.height / 2));
            workspaceMock.cursorPosChanged.fire();
        }

        workspaceMock.activeWindow = client1;
        hover(client2);
        Assert.assert(workspaceMock.activeWindow === client2, { message: "hovering a window focuses it" });

        held = 1; // a drag (or a drag and drop) is going on
        hover(client3);
        Assert.assert(workspaceMock.activeWindow === client2, { message: "no focus change while a button is held" });
        hover(client1);
        Assert.assert(workspaceMock.activeWindow === client2, { message: "no focus change while a button is held" });

        held = 0; // dropped over client1, then the pointer moves on
        hover(client3);
        Assert.assert(workspaceMock.activeWindow === client3, { message: "focus follows the pointer again after the release" });
    } finally {
        qmlBase = originalQmlBase;
        ffm.destroy();
    }
});

function ffmTestHover(workspaceMock: MockWorkspace, x: number, y: number) {
    workspaceMock.cursorPos = new MockQmlPoint(x, y);
    workspaceMock.cursorPosChanged.fire();
}

tests.register("Focus follows mouse: a window that slid under a still pointer is not entered", 1, () => {
    // niri recomputes the window under the previous pointer position with the current layout; remembering the last
    // hovered window instead made the first nudge after a scroll focus the window that moved under the pointer
    const { workspaceMock } = init(getDefaultConfig());
    const [client1, client2, client3] = workspaceMock.createClientsWithWidths(600, 600, 600);
    workspaceMock.stackingOrder.push(client1, client2, client3);
    const ffm = new FocusFollowsMouse(() => false, 100);
    try {
        workspaceMock.activeWindow = client1;
        const f1 = client1.getActualFrameGeometry();
        const x = f1.x + 50;
        const y = f1.y + 50;
        ffmTestHover(workspaceMock, x, y);
        Assert.assert(workspaceMock.activeWindow === client1);
        // the view scrolls (the focus is moved by something else, the pointer does not move)
        workspaceMock.activeWindow = client3;
        const under = [client1, client2, client3].filter(c => rectContainsPoint(c.getActualFrameGeometry(), new MockQmlPoint(x + 1, y)));
        Assert.assert(under.length === 1 && under[0] !== client3, { message: "invalid test setup: another window slid under the pointer" });
        ffmTestHover(workspaceMock, x + 1, y);
        Assert.assert(workspaceMock.activeWindow === client3, { message: "a nudge inside a window that slid under the pointer keeps the focus" });
        // leaving it and coming back is an entry
        ffmTestHover(workspaceMock, x + 1, y - 3000);
        ffmTestHover(workspaceMock, x + 2, y);
        Assert.assert(workspaceMock.activeWindow === under[0], { message: "entering it from outside focuses it" });
    } finally {
        ffm.destroy();
    }
});

tests.register("Focus follows mouse: a cursor warp does not focus the window above", 1, () => {
    // niri's warp-mouse-to-focus moves the pointer without running focus-follows-mouse
    const config = getDefaultConfig();
    config.cursorFollowsFocus = true;
    const { qtMock, workspaceMock } = init(config);
    const [client1, client2] = workspaceMock.createClients(2);
    const edge = client1.getActualFrameGeometry().x + client1.getActualFrameGeometry().width + 1;
    const overlay = new MockKwinClient(new MockQmlRect(edge, -10000, 30000, 30000)); // above the second window only
    workspaceMock.stackingOrder.push(client1, client2, overlay);
    const warp = moveCursorToFocus.call;
    moveCursorToFocus = { __brand: "QmlObject", call: () => { warp(); workspaceMock.cursorPosChanged.fire(); } } as any;
    const ffm = new FocusFollowsMouse(() => false, 100);
    try {
        qtMock.fireShortcut("focus-1");
        qtMock.fireShortcut("focus-2");
        Assert.assert(rectContainsPoint(client2.frameGeometry, workspaceMock.cursorPos), { message: "invalid test setup: the cursor was warped" });
        Assert.assert(workspaceMock.activeWindow === client2, { message: "the warp echo must not hand the focus to the window above" });
    } finally {
        ffm.destroy();
    }
});

tests.register("Focus follows mouse: the pointer leaving cancels the focus", 1, () => {
    const { workspaceMock } = init(getDefaultConfig());
    const [client1, client2, client3] = workspaceMock.createClients(3);
    workspaceMock.stackingOrder.push(client1, client2, client3);
    const ffm = new FocusFollowsMouse(() => false, 100);
    const originalQmlBase = qmlBase;
    const pending: ((buttons: number) => void)[] = [];
    qmlBase = { queryPointerButtons: (callback: (buttons: number) => void) => pending.push(callback) } as any;
    try {
        workspaceMock.activeWindow = client1;
        const f2 = client2.frameGeometry.clone();
        ffmTestHover(workspaceMock, f2.x + 5, f2.y + 5);
        // the pointer leaves the window (into the gap above everything) before the answer arrives
        ffmTestHover(workspaceMock, f2.x + 5, f2.y - 3000);
        pending.forEach(callback => callback(0));
        Assert.assert(workspaceMock.activeWindow === client1, { message: "a stale answer must not focus a window the pointer has left" });
    } finally {
        qmlBase = originalQmlBase;
        ffm.destroy();
    }
});

tests.register("Focus follows mouse: a late answer does not take away a newer focus", 1, () => {
    const { workspaceMock } = init(getDefaultConfig());
    const [client1, client2, client3] = workspaceMock.createClients(3);
    workspaceMock.stackingOrder.push(client1, client2, client3);
    const ffm = new FocusFollowsMouse(() => false, 100);
    const originalQmlBase = qmlBase;
    const pending: ((buttons: number) => void)[] = [];
    qmlBase = { queryPointerButtons: (callback: (buttons: number) => void) => pending.push(callback) } as any;
    try {
        workspaceMock.activeWindow = client1;
        const f2 = client2.frameGeometry.clone();
        ffmTestHover(workspaceMock, f2.x + 5, f2.y + 5);
        workspaceMock.activeWindow = client3; // a new window opens and takes the focus (or a key moves it)
        pending.forEach(callback => callback(0));
        Assert.assert(workspaceMock.activeWindow === client3, { message: "niri decides at the pointer event; a late answer must not undo later focus" });
    } finally {
        qmlBase = originalQmlBase;
        ffm.destroy();
    }
});

tests.register("Focus follows mouse: a still pointer never changes the focus", 1, () => {
    const { qtMock, workspaceMock } = init(getDefaultConfig());
    const clients = workspaceMock.createClients(4);
    workspaceMock.stackingOrder.push(...clients);
    const ffm = new FocusFollowsMouse(() => false, 100);
    try {
        const f = clients[3].getActualFrameGeometry();
        ffmTestHover(workspaceMock, f.x + 5, f.y + 5);
        for (const key of ["focus-1", "focus-2", "focus-3", "focus-4", "column-move-left", "focus-left"]) {
            qtMock.fireShortcut(key);
            const expected = workspaceMock.activeWindow;
            workspaceMock.cursorPosChanged.fire(); // a notification without movement
            Assert.assert(workspaceMock.activeWindow === expected, { message: "no change after " + key });
        }
    } finally {
        ffm.destroy();
    }
});

tests.register("Focus follows mouse: max-scroll-amount stops a big scroll", 1, () => {
    const { workspaceMock } = init(getDefaultConfig());
    const [client1, client2] = workspaceMock.createClientsWithWidths(500, 500);
    workspaceMock.stackingOrder.push(client1, client2);
    const ffm = new FocusFollowsMouse(() => false, 0);
    try {
        workspaceMock.activeWindow = client1;
        client2.frameGeometry = new MockQmlRect(700, 0, 300, 300); // 200 px of it is off screen
        const f = client2.getActualFrameGeometry();
        ffmTestHover(workspaceMock, f.x + 5, f.y + 5);
        Assert.assert(workspaceMock.activeWindow === client1, { message: "0% only allows windows that are fully visible" });
    } finally {
        ffm.destroy();
    }
});

tests.register("Focus follows mouse stops when Klass is destroyed (the script is unloaded)", 1, () => {
    const config = getDefaultConfig();
    config.focusFollowsMouse = true;
    const { workspaceMock, world } = init(config);
    const [client1, client2] = workspaceMock.createClientsWithWidths(600, 600);
    workspaceMock.stackingOrder.push(client1, client2);
    const originalQmlBase = qmlBase;
    qmlBase = { queryPointerButtons: (callback: (buttons: number) => void) => callback(0) } as any;
    try {
        const klass = new Klass(config, world);
        workspaceMock.activeWindow = client1;
        const f2 = client2.frameGeometry.clone();
        ffmTestHover(workspaceMock, f2.x + 50, f2.y + 50);
        Assert.assert(workspaceMock.activeWindow === client2, { message: "hover focuses while Klass runs" });

        klass.destroy();
        workspaceMock.activeWindow = client1;
        const f1 = client1.getActualFrameGeometry();
        ffmTestHover(workspaceMock, f1.x + 50, f1.y + 50);
        ffmTestHover(workspaceMock, f2.x + 50, f2.y + 50);
        Assert.assert(workspaceMock.activeWindow === client1, { message: "hover does not focus after Klass is gone" });
    } finally {
        qmlBase = originalQmlBase;
    }
});

function ffmTestSetup() {
    const { workspaceMock } = init(getDefaultConfig());
    const [client1, client2, client3] = workspaceMock.createClients(3);
    workspaceMock.stackingOrder.push(client1, client2, client3);
    return { workspaceMock, client1, client2, client3, ffm: new FocusFollowsMouse(() => false, 100) };
}

function ffmTestCenter(client: MockKwinClient) {
    const f = client.getActualFrameGeometry();
    return { x: Math.floor(f.x + f.width / 2), y: Math.floor(f.y + f.height / 2) };
}

tests.register("Focus follows mouse: a window hidden by KWin is not focused", 1, () => {
    const { workspaceMock, client1, client2, ffm } = ffmTestSetup();
    try {
        workspaceMock.activeWindow = client1;
        client2.hidden = true;
        const p = ffmTestCenter(client2);
        ffmTestHover(workspaceMock, p.x, p.y);
        Assert.assert(workspaceMock.activeWindow === client1);
        client2.hidden = false;
        ffmTestHover(workspaceMock, p.x, p.y - 3000);
        ffmTestHover(workspaceMock, p.x + 1, p.y);
        Assert.assert(workspaceMock.activeWindow === client2);
    } finally {
        ffm.destroy();
    }
});

tests.register("Focus follows mouse: a Plasma dialog with the focus keeps it", 1, () => {
    const { workspaceMock, client1, client2, ffm } = ffmTestSetup();
    try {
        const dialog = new MockKwinClient(new MockQmlRect(5000, 0, 400, 400));
        dialog.resourceClass = "org.kde.plasmashell";
        dialog.noBorder = true;
        workspaceMock.createWindows(dialog);
        workspaceMock.stackingOrder.push(dialog);
        workspaceMock.activeWindow = dialog;
        const p = ffmTestCenter(client2);
        ffmTestHover(workspaceMock, p.x, p.y);
        Assert.assert(workspaceMock.activeWindow === dialog, { message: "hovering a window does not take the focus from the dialog" });
        // the panel itself gives the focus up, like a niri on-demand layer
        const panel = new MockKwinClient(new MockQmlRect(5000, 600, 400, 50));
        panel.resourceClass = "org.kde.plasmashell";
        (panel as any).dock = true;
        workspaceMock.createWindows(panel);
        workspaceMock.removeWindow(dialog);
        workspaceMock.activeWindow = panel;
        ffmTestHover(workspaceMock, p.x, p.y - 3000);
        ffmTestHover(workspaceMock, p.x + 1, p.y);
        Assert.assert(workspaceMock.activeWindow === client2);
    } finally {
        ffm.destroy();
    }
});

tests.register("Focus follows mouse: a surface on top that takes no hover focus blocks the window below", 1, () => {
    const { workspaceMock, client1, client2, ffm } = ffmTestSetup();
    try {
        workspaceMock.activeWindow = client1;
        const f = client2.getActualFrameGeometry();
        const panel = new MockKwinClient(new MockQmlRect(f.x, f.y, f.width, f.height));
        (panel as any).dock = true;
        (panel as any).normalWindow = false;
        workspaceMock.stackingOrder.push(panel);
        const p = ffmTestCenter(client2);
        ffmTestHover(workspaceMock, p.x, p.y);
        Assert.assert(workspaceMock.activeWindow === client1);
    } finally {
        ffm.destroy();
    }
});

tests.register("Focus follows mouse: nothing happens in Plasma's edit mode", 1, () => {
    const { workspaceMock, client1, client2, ffm } = ffmTestSetup();
    try {
        workspaceMock.activeWindow = client1;
        setPlasmaEditModeForTests(true);
        const p = ffmTestCenter(client2);
        ffmTestHover(workspaceMock, p.x, p.y);
        Assert.assert(workspaceMock.activeWindow === client1);
        setPlasmaEditModeForTests(false);
        ffmTestHover(workspaceMock, p.x, p.y - 3000);
        ffmTestHover(workspaceMock, p.x + 1, p.y);
        Assert.assert(workspaceMock.activeWindow === client2);
    } finally {
        setPlasmaEditModeForTests(false);
        ffm.destroy();
    }
});

tests.register("Focus follows mouse: nothing happens while KWin shows the desktop (Peek at Desktop)", 1, () => {
    // activating a window ends the peek; the pointer starts outside every window when it comes from an edge or the panel
    const { workspaceMock, client1, client2, ffm } = ffmTestSetup();
    try {
        workspaceMock.activeWindow = client1;
        setShowingDesktopForTests(true);
        const p = ffmTestCenter(client2);
        ffmTestHover(workspaceMock, p.x, p.y - 3000);
        ffmTestHover(workspaceMock, p.x, p.y);
        ffmTestHover(workspaceMock, p.x + 1, p.y);
        Assert.assert(workspaceMock.activeWindow === client1, { message: "no activation while the desktop is shown" });
        setShowingDesktopForTests(false);
        ffmTestHover(workspaceMock, p.x, p.y - 3000);
        ffmTestHover(workspaceMock, p.x, p.y);
        Assert.assert(workspaceMock.activeWindow === client2, { message: "focus follows the pointer again afterwards" });
    } finally {
        setShowingDesktopForTests(false);
        ffm.destroy();
    }
});

tests.register("Focus follows mouse: the desktop shown after the pointer event (stale flag) still blocks the activation", 1, () => {
    const { workspaceMock, client1, client2, ffm } = ffmTestSetup();
    const originalQmlBase = qmlBase;
    const pending: ((showing: boolean) => void)[] = [];
    qmlBase = { queryPointerButtons: (callback: (buttons: number) => void) => callback(0), showingDesktop: false,
        queryShowingDesktop: (callback: (showing: boolean) => void) => pending.push(callback) } as any;
    try {
        workspaceMock.activeWindow = client1;
        const p = ffmTestCenter(client2);
        ffmTestHover(workspaceMock, p.x, p.y - 3000);
        ffmTestHover(workspaceMock, p.x, p.y);
        Assert.assert(pending.length === 1 && workspaceMock.activeWindow === client1);
        pending[0](true);
        Assert.assert(workspaceMock.activeWindow === client1, { message: "KWin's answer says the desktop is shown" });
    } finally {
        qmlBase = originalQmlBase;
        ffm.destroy();
    }
});

tests.register("Focus follows mouse skips a window of another activity under the pointer", 1, () => {
    // KWin switches the activity when such a window is activated; only Plasma's activity switcher may do that
    const { workspaceMock } = init(getDefaultConfig());
    const [client1, client2, client3] = workspaceMock.createClientsWithWidths(600, 600, 600);
    // the other-activity window sits exactly over client2, higher in the stacking order
    const other = new MockKwinClient(new MockQmlRect(0, 0, 10, 10));
    other.activities = ["another-activity"];
    workspaceMock.stackingOrder.push(client1, client2, client3, other);
    const ffm = new FocusFollowsMouse(() => false, 100);
    const originalQmlBase = qmlBase;
    qmlBase = { queryPointerButtons: (callback: (buttons: number) => void) => callback(0) } as any;
    try {
        workspaceMock.activeWindow = client1;
        const f2 = client2.frameGeometry.clone();
        other.frameGeometry = f2.clone();
        const x = Math.floor(f2.x + f2.width / 2);
        const y = Math.floor(f2.y + f2.height / 2);
        const point = new MockQmlPoint(x, y);
        const expected = [client3, client2, client1].find(c => rectContainsPoint(c.frameGeometry, point));
        Assert.assert(expected !== undefined && rectContainsPoint(other.frameGeometry, point), { message: "invalid test setup" });
        Assert.assert(FocusFollowsMouse.topWindowAt({ x, y }) === (expected as any), { message: "the other activity's window is looked through" });
        ffmTestHover(workspaceMock, x, y);
        Assert.assert(workspaceMock.activeWindow === (expected as any), { message: "the window below the other activity's one gets the focus" });
        Assert.assert(workspaceMock.activeWindow !== other);
    } finally {
        qmlBase = originalQmlBase;
        ffm.destroy();
    }
});

tests.register("Focus follows mouse only while the chosen modifier is held", 1, () => {
    const config = getDefaultConfig();
    const { workspaceMock } = init(config);
    const [client1, client2, client3] = workspaceMock.createClients(3);
    workspaceMock.stackingOrder.push(client1, client2, client3);
    const META = 0x10000000;
    const SHIFT = 0x02000000;

    let modifiers = 0;
    const originalQmlBase = qmlBase;
    qmlBase = { queryPointerButtons: (callback: (buttons: number, modifiers?: number) => void) => callback(0, modifiers) } as any;
    try {
        function hover(client: MockKwinClient) {
            const frame = client.getActualFrameGeometry();
            workspaceMock.cursorPos = new MockQmlPoint(Math.floor(frame.x + frame.width / 2), Math.floor(frame.y + frame.height / 2));
            workspaceMock.cursorPosChanged.fire();
        }

        const ffm = new FocusFollowsMouse(() => false, 100, "Meta");
        workspaceMock.activeWindow = client1;
        hover(client2);
        Assert.assert(workspaceMock.activeWindow === client1, { message: "no focus change without the key" });
        modifiers = SHIFT;
        hover(client3);
        Assert.assert(workspaceMock.activeWindow === client1, { message: "no focus change with another key" });
        modifiers = META | SHIFT;
        hover(client2);
        Assert.assert(workspaceMock.activeWindow === client2, { message: "focus change with the key held" });
        modifiers = 0;
        ffm.destroy();

        // the effect is missing: the keys are unknown and the option acts as if it were off
        modifiers = -1;
        const ffm2 = new FocusFollowsMouse(() => false, 100, "Meta");
        hover(client3);
        Assert.assert(workspaceMock.activeWindow === client3, { message: "without the effect the option is off" });
        ffm2.destroy();
    } finally {
        qmlBase = originalQmlBase;
    }
});

tests.register("Focus follows mouse: pressing the held key focuses the window under the pointer at once", 2, () => {
    const config = getDefaultConfig();
    config.focusFollowsMouse = true;
    config.focusFollowsMouseModifier = "Meta";
    const { qtMock, workspaceMock, world } = init(config);
    const [client1, client2] = workspaceMock.createClientsWithWidths(700, 700);
    workspaceMock.stackingOrder.push(client1, client2);
    const META = 0x10000000;
    let modifiers = 0;
    const originalQmlBase = qmlBase;
    qmlBase = { queryPointerButtons: (callback: (buttons: number, modifiers?: number) => void) => callback(0, modifiers) } as any;
    const klass = new Klass(config, world);
    try {
        workspaceMock.activeWindow = client1;
        const f2 = client2.getActualFrameGeometry();
        // the pointer rests on client2, where it arrived while Meta was not held
        ffmTestHover(workspaceMock, Math.floor(f2.x + f2.width / 2), Math.floor(f2.y + f2.height / 2));
        Assert.assert(workspaceMock.activeWindow === client1, { message: "no focus without the key" });
        // the held key goes down: the action the decorations effect invokes on key-down focuses at once, no pointer move
        modifiers = META;
        qtMock.fireShortcut("focus-under-pointer");
        Assert.assert(workspaceMock.activeWindow === client2, { message: "the key press focuses the window under the pointer" });
    } finally {
        qmlBase = originalQmlBase;
        klass.destroy();
    }
});

tests.register("Focus follows mouse: a Klass keyboard shortcut keeps the focus for 450 ms", 4, () => {
    const config = getDefaultConfig();
    config.focusFollowsMouse = true;
    const { qtMock, workspaceMock, world } = init(config);
    const [client1, client2, client3] = workspaceMock.createClientsWithWidths(200, 200, 200);
    workspaceMock.stackingOrder.push(client1, client2, client3);
    const originalQmlBase = qmlBase;
    qmlBase = { queryPointerButtons: (callback: (buttons: number) => void) => callback(0) } as any;
    workspaceMock.cursorPos = new MockQmlPoint(3000, -3000);
    workspaceMock.activeWindow = client3;
    const klass = new Klass(config, world);
    try {
        timeControl(addTime => {
            qtMock.fireShortcut("focus-1");
            Assert.assert(workspaceMock.activeWindow === client1, { message: "invalid test setup: focus-1 focuses client1" });
            addTime(300);
            const p = ffmTestCenter(client3);
            ffmTestHover(workspaceMock, p.x, p.y);
            Assert.assert(workspaceMock.activeWindow === client1, { message: "the pointer does not take the focus during the hold" });

            // every Klass command restarts the hold
            qtMock.fireShortcut("focus-1");
            addTime(300);
            ffmTestHover(workspaceMock, p.x + 1, p.y);
            Assert.assert(workspaceMock.activeWindow === client1, { message: "the last command restarts the hold" });
            addTime(151);
            ffmTestHover(workspaceMock, p.x + 2, p.y);
            Assert.assert(workspaceMock.activeWindow === client3, { message: "focus-follows-mouse works again after the hold" });
        });
    } finally {
        qmlBase = originalQmlBase;
        klass.destroy();
    }
});

tests.register("Focus follows mouse: the shortcut focus hold is adjustable", 2, () => {
    const config = getDefaultConfig();
    config.focusFollowsMouse = true;
    config.focusFollowsMouseShortcutDelay = 1000;
    const { qtMock, workspaceMock, world } = init(config);
    const [client1, client2, client3] = workspaceMock.createClientsWithWidths(200, 200, 200);
    workspaceMock.stackingOrder.push(client1, client2, client3);
    const originalQmlBase = qmlBase;
    qmlBase = { queryPointerButtons: (callback: (buttons: number) => void) => callback(0) } as any;
    workspaceMock.cursorPos = new MockQmlPoint(3000, -3000);
    workspaceMock.activeWindow = client3;
    const klass = new Klass(config, world);
    try {
        timeControl(addTime => {
            qtMock.fireShortcut("focus-1");
            addTime(600);
            const p = ffmTestCenter(client3);
            ffmTestHover(workspaceMock, p.x, p.y);
            Assert.assert(workspaceMock.activeWindow === client1, { message: "held for the configured 1000 ms" });
            addTime(401);
            ffmTestHover(workspaceMock, p.x + 1, p.y);
            Assert.assert(workspaceMock.activeWindow === client3, { message: "follows again after the configured hold" });
        });
    } finally {
        qmlBase = originalQmlBase;
        klass.destroy();
    }
});

tests.register("Focus follows mouse: mouse commands do not hold the focus, only keyboard shortcuts do", 4, () => {
    const config = getDefaultConfig();
    config.focusFollowsMouse = true;
    const { qtMock, workspaceMock, world } = init(config);
    const [client1, client2, client3] = workspaceMock.createClientsWithWidths(200, 200, 200);
    workspaceMock.stackingOrder.push(client1, client2, client3);
    const originalQmlBase = qmlBase;
    qmlBase = { queryPointerButtons: (callback: (buttons: number) => void) => callback(0) } as any;
    workspaceMock.cursorPos = new MockQmlPoint(3000, -3000);
    workspaceMock.activeWindow = client3;
    const klass = new Klass(config, world);
    try {
        // the effects mark pointer binds/gestures by running pointer-shortcut just before the action
        qtMock.fireShortcut("pointer-shortcut");
        qtMock.fireShortcut("focus-1");
        Assert.assert(workspaceMock.activeWindow === client1);
        const p = ffmTestCenter(client3);
        ffmTestHover(workspaceMock, p.x, p.y);
        Assert.assert(workspaceMock.activeWindow === client3, { message: "a pointer bind does not hold the focus" });

        // the marker is consumed by that command and does not leak onto the next keyboard shortcut
        ffmTestHover(workspaceMock, 3000, -3000);
        qtMock.fireShortcut("pointer-shortcut");
        qtMock.fireShortcut("focus-under-pointer");
        qtMock.fireShortcut("focus-1");
        Assert.assert(workspaceMock.activeWindow === client1);
        ffmTestHover(workspaceMock, p.x + 1, p.y);
        Assert.assert(workspaceMock.activeWindow === client1, { message: "the next keyboard shortcut still holds the focus" });
    } finally {
        qmlBase = originalQmlBase;
        klass.destroy();
    }
});

tests.register("Focus follows mouse: a parked full-screen window is hit where it is painted, not at its real corner", 1, () => {
    // a full-screen X11 window out of view keeps its real geometry at the screen's corner (0, 0) while the effect paints
    // it at its column: empty desktop under the pointer must not focus it
    const { workspaceMock } = init(getDefaultConfig());
    const [client1, client2] = workspaceMock.createClients(2);
    const id = String(client2.internalId);
    client2.frameGeometry = new MockQmlRect(0, 0, 1920, 1080);
    parkedPositions.set(id, [4000, 0]);
    workspaceMock.stackingOrder.push(client2);
    const ffm = new FocusFollowsMouse(() => false, 100);
    try {
        workspaceMock.activeWindow = client1;
        ffmTestHover(workspaceMock, 900, 900);
        ffmTestHover(workspaceMock, 100, 20);
        ffmTestHover(workspaceMock, 5, 5);
        Assert.assert(workspaceMock.activeWindow === client1, { message: "the empty desktop at the real corner is not the parked window" });
        ffmTestHover(workspaceMock, 4100, 500);
        Assert.assert(workspaceMock.activeWindow === client2, { message: "the pointer on its painted place focuses it" });
    } finally {
        parkedPositions.delete(id);
        ffm.destroy();
    }
});

tests.register("Focus follows mouse: a mostly visible window is focused without scrolling the view", 1, () => {
    const config = getDefaultConfig();
    config.focusFollowsMouse = true;
    config.followMinVisiblePercent = 40;
    const { workspaceMock, world } = init(config);
    const [client1, client2] = workspaceMock.createClientsWithWidths(500, 500);
    workspaceMock.stackingOrder.push(client1, client2);
    const originalQmlBase = qmlBase;
    qmlBase = { queryPointerButtons: (callback: (buttons: number) => void) => callback(0) } as any;
    try {
        const klass = new Klass(config, world);
        workspaceMock.activeWindow = client1;
        const before = client2.frameGeometry.clone();
        ffmTestHover(workspaceMock, before.x + 50, before.y + 50);
        Assert.assert(workspaceMock.activeWindow === client2, { message: "the window is focused" });
        const after = client2.getActualFrameGeometry();
        Assert.assert(Math.abs(after.x - before.x) < 1, { message: "the view did not move" });
        klass.destroy();
    } finally {
        qmlBase = originalQmlBase;
    }
});

tests.register("Focus follows mouse scrolls a half visible window into view when the threshold is off", 1, () => {
    const config = getDefaultConfig();
    config.focusFollowsMouse = true;
    const { workspaceMock, world } = init(config);
    const [client1, client2] = workspaceMock.createClientsWithWidths(500, 500);
    workspaceMock.stackingOrder.push(client1, client2);
    const originalQmlBase = qmlBase;
    qmlBase = { queryPointerButtons: (callback: (buttons: number) => void) => callback(0) } as any;
    try {
        const klass = new Klass(config, world);
        workspaceMock.activeWindow = client1;
        const before = client2.frameGeometry.clone();
        ffmTestHover(workspaceMock, before.x + 50, before.y + 50);
        Assert.assert(workspaceMock.activeWindow === client2, { message: "the window is focused" });
        Assert.assert(client2.getActualFrameGeometry().x < before.x, { message: "the view scrolled" });
        klass.destroy();
    } finally {
        qmlBase = originalQmlBase;
    }
});
