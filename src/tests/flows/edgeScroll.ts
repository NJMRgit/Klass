// the optional edge scroll: the pointer pushed against an outer left or right screen edge focuses the next column
{
    function setupEdge(outputs = false, inner = false, modifier = "off") {
        const config = getDefaultConfig();
        config.edgeScroll = true;
        const result = init(config);
        if (outputs) {
            result.workspaceMock.setOutputs(["DP-1", screen], ["DP-2", new MockQmlRect(800, 0, 800, 600)]);
        }
        const clients = result.workspaceMock.createClientsWithWidths(700, 700, 700);
        const edge = new EdgeScroll(dx => result.world.edgeScrollStep(dx), () => false, 250, 450, inner, modifier);
        return { ...result, clients, edge };
    }

    function moveTo(workspaceMock: MockWorkspace, x: number, y = 300) {
        workspaceMock.cursorPos = new MockQmlPoint(x, y);
        workspaceMock.cursorPosChanged.fire();
    }

    function withButtons<T>(buttons: () => number, f: () => T, modifiers: () => number = () => -1) {
        const original = qmlBase;
        qmlBase = { queryPointerButtons: (callback: (buttons: number, modifiers?: number) => void) => callback(buttons(), modifiers()) } as any;
        try {
            return f();
        } finally {
            qmlBase = original;
        }
    }

    function deferTimers<T>(f: () => T) {
        MockQmlTimer.deferred = true;
        try {
            return f();
        } finally {
            MockQmlTimer.deferred = false; // the edge's own timer is dropped by its destroy()
        }
    }

    tests.register("Edge scroll: rests at the right edge, steps after the delay, repeats, leaving stops it", 1, () => {
        const { workspaceMock, clients, edge } = setupEdge();
        const [a, b, c] = clients;
        withButtons(() => 0, () => deferTimers(() => {
            workspaceMock.activeWindow = a;
            moveTo(workspaceMock, 400);
            MockQmlTimer.flush();
            Assert.equal(workspaceMock.activeWindow, a, { message: "not at an edge" });
            moveTo(workspaceMock, 799);
            Assert.equal(workspaceMock.activeWindow, a, { message: "nothing before the delay" });
            MockQmlTimer.flush();
            Assert.equal(workspaceMock.activeWindow, b, { message: "first step after the delay" });
            MockQmlTimer.flush();
            Assert.equal(workspaceMock.activeWindow, c, { message: "repeats while the pointer stays" });
            MockQmlTimer.flush();
            Assert.equal(workspaceMock.activeWindow, c, { message: "no column further right" });
            workspaceMock.activeWindow = a;
            moveTo(workspaceMock, 600);
            MockQmlTimer.flush();
            Assert.equal(workspaceMock.activeWindow, a, { message: "leaving the edge stops it" });
            moveTo(workspaceMock, 799);
            moveTo(workspaceMock, 790);
            MockQmlTimer.flush();
            Assert.equal(workspaceMock.activeWindow, a, { message: "a second at the edge starts over, and leaving resets the timer" });
        }));
        edge.destroy();
    });

    tests.register("Edge scroll: the left edge goes left, only within 2 px", 1, () => {
        const { workspaceMock, clients, edge } = setupEdge();
        const [a, b] = clients;
        withButtons(() => 0, () => deferTimers(() => {
            workspaceMock.activeWindow = b;
            moveTo(workspaceMock, 3);
            MockQmlTimer.flush();
            Assert.equal(workspaceMock.activeWindow, b, { message: "3 px from the edge is not the edge" });
            moveTo(workspaceMock, 1);
            MockQmlTimer.flush();
            Assert.equal(workspaceMock.activeWindow, a);
        }));
        edge.destroy();
    });

    tests.register("Edge scroll: no step while a button is held or the focus is full screen", 1, () => {
        const { workspaceMock, clients, edge } = setupEdge();
        const [a, b] = clients;
        let held = 1;
        withButtons(() => held, () => deferTimers(() => {
            workspaceMock.activeWindow = a;
            moveTo(workspaceMock, 799);
            MockQmlTimer.flush();
            Assert.equal(workspaceMock.activeWindow, a, { message: "a drag" });
            held = 0;
            MockQmlTimer.flush();
            Assert.equal(workspaceMock.activeWindow, b, { message: "after the release the next repeat steps" });
            workspaceMock.activeWindow = a;
            a.fullScreen = true;
            MockQmlTimer.flush();
            Assert.equal(workspaceMock.activeWindow, a, { message: "a full-screen window has the focus" });
        }));
        edge.destroy();
    });

    tests.register("Edge scroll: the edge between two monitors does not trigger, the outer ones do", 1, () => {
        const { workspaceMock, clients, edge } = setupEdge(true);
        const [a, b] = clients;
        withButtons(() => 0, () => deferTimers(() => {
            workspaceMock.activeWindow = a;
            moveTo(workspaceMock, 799);
            MockQmlTimer.flush();
            Assert.equal(workspaceMock.activeWindow, a, { message: "right edge of the first monitor is shared" });
            moveTo(workspaceMock, 800);
            MockQmlTimer.flush();
            Assert.equal(workspaceMock.activeWindow, a, { message: "left edge of the second monitor is shared" });
            moveTo(workspaceMock, 1);
            MockQmlTimer.flush();
            Assert.equal(workspaceMock.activeWindow, a, { message: "the left outer edge, but no column there" });
            workspaceMock.activeWindow = b;
            MockQmlTimer.flush();
            Assert.equal(workspaceMock.activeWindow, a, { message: "the outer left edge steps left" });
        }));
        edge.destroy();
    });

    tests.register("Edge scroll: with the inner-edge option the shared edge steps after the delay on the pointer's screen", 1, () => {
        const { workspaceMock, clients, edge } = setupEdge(true, true);
        const [a, b] = clients;
        withButtons(() => 0, () => deferTimers(() => {
            workspaceMock.activeWindow = a;
            moveTo(workspaceMock, 799);
            Assert.equal(workspaceMock.activeWindow, a, { message: "nothing before the delay" });
            MockQmlTimer.flush();
            Assert.equal(workspaceMock.activeWindow, b, { message: "resting at the inner edge steps" });
            workspaceMock.activeWindow = a;
            moveTo(workspaceMock, 800);
            MockQmlTimer.flush();
            Assert.equal(workspaceMock.activeWindow, a, { message: "the focus is on the other screen: no step" });
        }));
        edge.destroy();
    });

    tests.register("Edge scroll: with the inner-edge option, crossing to the other screen before the delay cancels the step", 1, () => {
        const { workspaceMock, clients, edge } = setupEdge(true, true);
        const [a] = clients;
        withButtons(() => 0, () => deferTimers(() => {
            workspaceMock.activeWindow = a;
            moveTo(workspaceMock, 799);
            moveTo(workspaceMock, 900);
            MockQmlTimer.flush();
            Assert.equal(workspaceMock.activeWindow, a, { message: "crossed over" });
        }));
        edge.destroy();
    });

    tests.register("Edge scroll: no step while the overview is open", 1, () => {
        const { workspaceMock, clients, edge } = setupEdge();
        const [a] = clients;
        withButtons(() => 0, () => deferTimers(() => {
            workspaceMock.activeWindow = a;
            moveTo(workspaceMock, 799);
            setOverviewPolling(true);
            try {
                MockQmlTimer.flush();
                Assert.equal(workspaceMock.activeWindow, a);
            } finally {
                setOverviewPolling(false);
            }
        }));
        edge.destroy();
    });

    tests.register("Edge scroll: respects the only-while-holding key", 1, () => {
        const { workspaceMock, clients, edge } = setupEdge(false, false, "Meta");
        const [a, b] = clients;
        const META = 0x10000000;
        let modifiers = 0;
        withButtons(() => 0, () => deferTimers(() => {
            workspaceMock.activeWindow = a;
            moveTo(workspaceMock, 799);
            MockQmlTimer.flush();
            Assert.equal(workspaceMock.activeWindow, a, { message: "no step while the key is up" });
            modifiers = META;
            MockQmlTimer.flush();
            Assert.equal(workspaceMock.activeWindow, b, { message: "steps while the key is held" });
        }), () => modifiers);
        edge.destroy();
    });
}
