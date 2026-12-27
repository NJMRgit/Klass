// niri has one focused monitor: the focus keys, new windows and the overview use it, a click on an output (or the pointer
// entering it with focus-follows-mouse) changes it, the pointer that only moves there does not (issue: KWin's active output
// follows the pointer)
{
    const right = () => new MockQmlRect(800, 0, 800, 600);

    function setup() {
        const result = init(getDefaultConfig());
        result.workspaceMock.setOutputs(["DP-1", screen], ["DP-2", right()]);
        result.workspaceMock.clickBeforeOpening = false;
        return result;
    }

    function pointerTo(workspaceMock: MockWorkspace, x: number, y: number) {
        workspaceMock.cursorPos = new MockQmlPoint(x, y);
        workspaceMock.activeScreen = workspaceMock.outputAt(x, y);
        workspaceMock.cursorPosChanged.fire();
    }

    function onOutput(client: MockKwinClient, name: string) {
        return client.output.name === name;
    }

    tests.register("Monitor focus: the pointer on an empty output does not move the keys or the new windows", 4, () => {
        const { qtMock, workspaceMock } = setup();
        const [a, b] = workspaceMock.createClientsWithWidths(300, 300);
        workspaceMock.activeWindow = a;
        pointerTo(workspaceMock, 1200, 300);
        Assert.equal(workspaceMock.activeScreen.name, "DP-2", { message: "KWin's active output follows the pointer" });
        qtMock.fireShortcut("focus-right");
        Assert.equal(workspaceMock.activeWindow, b, { message: "focus-right acts on the output of the focused window" });
        const [c] = workspaceMock.createClientsWithFrames(new MockQmlRect(900, 100, 300, 300)); // KWin opens it under the pointer
        Assert.equal(onOutput(c, "DP-1"), true, { message: "the new window opens on the focused output, not the pointer's" });
        Assert.equal(workspaceMock.activeWindow, c);
    });

    tests.register("Monitor focus: a click on an empty output focuses it", 6, () => {
        const { qtMock, workspaceMock } = setup();
        const [a] = workspaceMock.createClientsWithWidths(300, 300);
        workspaceMock.activeWindow = a;
        pointerTo(workspaceMock, 1200, 300);
        workspaceMock.clickAtPointer();
        qtMock.fireShortcut("focus-left");
        Assert.equal(workspaceMock.activeWindow, a, { message: "no window on the focused output: the keys do nothing" });
        const [c] = workspaceMock.createClientsWithFrames(new MockQmlRect(900, 100, 300, 300));
        Assert.equal(onOutput(c, "DP-2"), true, { message: "the new window opens on the clicked output" });
        Assert.equal(workspaceMock.activeWindow, c);
        qtMock.fireShortcut("focus-monitor-left");
        Assert.equal(workspaceMock.activeWindow, a, { message: "the first output's last focused window" });
    });

    tests.register("Monitor focus: a click on a window of the focused output gives the output back", 4, () => {
        const { qtMock, workspaceMock } = setup();
        const [a, b] = workspaceMock.createClientsWithWidths(300, 300);
        workspaceMock.activeWindow = b;
        pointerTo(workspaceMock, 1200, 300);
        workspaceMock.clickAtPointer();
        // the pointer is back on the active window and clicks it: it has the focus already, so KWin says nothing
        const frame = b.getActualFrameGeometry();
        workspaceMock.stackingOrder.push(a, b);
        pointerTo(workspaceMock, frame.x + frame.width / 2, frame.y + frame.height / 2);
        workspaceMock.clickAtPointer();
        qtMock.fireShortcut("focus-left");
        Assert.equal(workspaceMock.activeWindow, a, { message: "the keys act on the output of the clicked window again" });
    });

    tests.register("Monitor focus: focus-follows-mouse focuses the output the pointer enters", 5, () => {
        const { qtMock, workspaceMock, world } = setup();
        const ffm = new FocusFollowsMouse(() => false, 100, "off", from => world.focusOutputAtPointer(from));
        const [a, b] = workspaceMock.createClientsWithWidths(300, 300);
        workspaceMock.stackingOrder.push(a, b);
        workspaceMock.activeWindow = a;
        pointerTo(workspaceMock, 300, 300); // on the first output, on no window
        pointerTo(workspaceMock, 1200, 300);
        qtMock.fireShortcut("focus-left");
        Assert.equal(workspaceMock.activeWindow, a, { message: "the empty output has the focus: focus-left does nothing" });
        const [c] = workspaceMock.createClientsWithFrames(new MockQmlRect(900, 100, 300, 300));
        Assert.equal(onOutput(c, "DP-2"), true, { message: "the new window opens on the output the pointer entered" });
        pointerTo(workspaceMock, 1200, 500);
        Assert.equal(workspaceMock.activeWindow, c, { message: "moving inside the output changes nothing" });
        ffm.destroy();
    });

    tests.register("Monitor focus: a click beside the windows of another output gives that output's own focused window the focus", 4, () => {
        const { qtMock, workspaceMock } = setup();
        const [a] = workspaceMock.createClientsWithWidths(300);
        workspaceMock.clickBeforeOpening = true; // the windows of the second output are opened after a click there
        const [c, d] = workspaceMock.createClientsWithFrames(new MockQmlRect(900, 100, 200, 300), new MockQmlRect(900, 100, 200, 300));
        workspaceMock.activeWindow = c;
        workspaceMock.activeWindow = a;
        const warps = workspaceMock.warps.length;
        pointerTo(workspaceMock, 1500, 550); // on the second output, on none of its windows
        Assert.equal(workspaceMock.activeWindow, a, { message: "the pointer alone changes nothing" });
        workspaceMock.clickAtPointer();
        Assert.equal(workspaceMock.windows.indexOf(workspaceMock.activeWindow as MockKwinClient), workspaceMock.windows.indexOf(c), { message: "the window that was focused there last" });
        Assert.equal(workspaceMock.warps.length, warps, { message: "the pointer stays where the user put it" });
        qtMock.fireShortcut("focus-right");
        Assert.equal(workspaceMock.activeWindow, d, { message: "the keys act on that output now" });
    });

    tests.register("Monitor focus: a window KWin activated before the script heard of it opens on the focused output too", 3, () => {
        const { qtMock, workspaceMock } = setup();
        const [a] = workspaceMock.createClientsWithWidths(300);
        qtMock.fireShortcut("column-move-to-monitor-right"); // a goes to the second output with the focus, no focus event follows
        pointerTo(workspaceMock, 300, 300);
        const c = workspaceMock.createWindowActivatedFirst(new MockQmlRect(100, 100, 300, 300));
        Assert.equal(onOutput(a, "DP-2"), true);
        Assert.equal(onOutput(c, "DP-2"), true, { message: "the focused output is the second one, whatever the pointer says" });
    });

    tests.register("Monitor focus: a reload with two outputs keeps the windows where they are and as wide", 3, () => {
        const { qtMock, workspaceMock, world } = init(getDefaultConfig());
        workspaceMock.setOutputs(["DP-1", screen], ["DP-2", right()]);
        const [a, b] = workspaceMock.createClientsWithWidths(300, 300);
        const [c, d] = workspaceMock.createClientsWithFrames(new MockQmlRect(900, 100, 200, 300), new MockQmlRect(900, 100, 200, 300));
        workspaceMock.activeWindow = b;
        qtMock.fireShortcut("column-width-increase");
        qtMock.fireShortcut("column-width-increase");
        const frames = [a, b, c, d].map(client => client.getActualFrameGeometry());
        const json = JSON.stringify(world.captureLayout());
        world.destroy();
        new World(getDefaultConfig(), null, Kiri.parseState(json));
        [a, b, c, d].forEach((client, index) => Assert.equalRects(client.getActualFrameGeometry(), frames[index], { message: "window " + index }));
    });

    tests.register("Monitor focus: a window KWin activated first opens on the output that was clicked", 3, () => {
        const { workspaceMock } = setup();
        const [a] = workspaceMock.createClientsWithWidths(300);
        pointerTo(workspaceMock, 1200, 300);
        workspaceMock.clickAtPointer();
        const c = workspaceMock.createWindowActivatedFirst(new MockQmlRect(900, 100, 300, 300));
        Assert.equal(onOutput(c, "DP-2"), true, { message: "on the clicked output" });
        Assert.equal(onOutput(a, "DP-1"), true);
    });

    tests.register("Monitor focus: a floating window opens on the focused output too", 4, () => {
        const config = getDefaultConfig();
        config.floatClasses = "app";
        const { workspaceMock, world } = init(config);
        workspaceMock.setOutputs(["DP-1", screen], ["DP-2", right()]);
        workspaceMock.clickBeforeOpening = false;
        const [a] = workspaceMock.createClientsWithWidths(300);
        pointerTo(workspaceMock, 1200, 300);
        const [c] = workspaceMock.createClientsWithFrames(new MockQmlRect(900, 100, 300, 300)); // KWin: under the pointer
        world.do(clientManager => Assert.equal(clientManager.isFloating(c), true, { message: "it floats" }));
        Assert.equal(onOutput(a, "DP-1"), true);
        Assert.equal(onOutput(c, "DP-1"), true, { message: "on the focused output, not the pointer's" });
    });

    tests.register("Monitor focus: focus-monitor to an empty output holds the new windows there", 4, () => {
        const { qtMock, workspaceMock } = setup();
        const [a] = workspaceMock.createClientsWithWidths(300);
        qtMock.fireShortcut("focus-monitor-right");
        pointerTo(workspaceMock, 300, 300); // KWin's active output moves, the focused monitor of niri does not
        const [c] = workspaceMock.createClientsWithFrames(new MockQmlRect(100, 100, 300, 300));
        Assert.equal(onOutput(c, "DP-2"), true, { message: "the focused monitor is the empty one" });
        Assert.equal(onOutput(a, "DP-1"), true);
    });

    // issue 182: it opens a window on every monitor itself, for what that monitor shows now
    tests.register("Monitor focus: Spectacle's region selection stays on the monitors it opened on", 2, () => {
        const { workspaceMock } = setup();
        const [a] = workspaceMock.createClientsWithWidths(300);
        workspaceMock.activeWindow = a;
        const selections = [screen, right()].map(rect => {
            const selection = new MockKwinClient(new MockQmlRect(rect.x, rect.y, rect.width, rect.height));
            selection.resourceClass = "org.kde.spectacle";
            return selection;
        });
        const desktops = selections.map(selection => [...selection.desktops]);
        workspaceMock.createWindows(...selections);
        Assert.equal(selections[0].output.name, "DP-1");
        Assert.equal(selections[1].output.name, "DP-2", { message: "not moved to the focused monitor" });
        selections.forEach((selection, i) => Assert.equal(selection.desktops.length === desktops[i].length && selection.desktops.every((d, j) => d === desktops[i][j]), true, { message: "its desktop is left alone" }));
    });
}
