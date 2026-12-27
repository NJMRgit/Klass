// issue 66: a client that does not take the height it is given (scrcpy keeps its aspect ratio, winewayland ignores
// configures) answered every layout with its own height, and every answer made the layout ask again, for ever
tests.register("A client that keeps its own height does not make the layout ask again and again", 3, () => {
    timeControl(addTime => {
        const config = getDefaultConfig();
        const { workspaceMock } = init(config);
        const [other, stubborn] = workspaceMock.createClientsWithWidths(300, 300);
        stubborn.stubbornHeight = 300;
        workspaceMock.activeWindow = stubborn;

        let answers = 0;
        for (let round = 0; round < 12; round++) {
            addTime(80); // the client needs a moment to answer
            if (stubborn.answerStubborn()) {
                answers++;
            }
        }
        const asked = stubborn.assignedGeometries.length;
        Assert.assert(answers <= 5, { message: "the client had to answer " + answers + " times" });

        // it has settled: no more answers, no more requests, whatever happens next
        for (let round = 0; round < 12; round++) {
            addTime(80);
            Assert.assert(!stubborn.answerStubborn(), { message: "the client is still being asked (round " + round + ")" });
        }
        Assert.equal(stubborn.assignedGeometries.length, asked);

        const frame = stubborn.getActualFrameGeometry();
        Assert.equal(Math.round(frame.height), 300);
        Assert.equal(Math.round(frame.y), tilingArea.y, { message: "the window is at the top of its slot, not where the client's answer left it" });
        Assert.equal(Math.round(other.getActualFrameGeometry().height), tilingArea.height, { message: "the neighbour is not affected" });
    });
});

tests.register("A client that cannot be smaller than its height: the others share the rest", 3, () => {
    timeControl(addTime => {
        const config = getDefaultConfig();
        const { qtMock, workspaceMock } = init(config);
        const [first, second] = workspaceMock.createClientsWithWidths(300, 300);
        second.stubbornHeight = 450;
        workspaceMock.activeWindow = second;
        qtMock.fireShortcut("window-move-left"); // both in one column: each is asked for about half of the screen
        for (let round = 0; round < 12; round++) {
            addTime(80);
            second.answerStubborn();
        }
        addTime(80);
        Assert.assert(!second.answerStubborn(), { message: "settled" });
        Assert.equal(Math.round(second.getActualFrameGeometry().height), 450);
        Assert.equal(Math.round(first.getActualFrameGeometry().height), tilingArea.height - gapV - 450);
        Assert.equal(Math.round(second.getActualFrameGeometry().y), Math.round(first.getActualFrameGeometry().y + first.getActualFrameGeometry().height + gapV));
    });
});

// mpv: its own keys resize the window, and every size it is given is cut down to the aspect ratio of the video
tests.register("A client that keeps its aspect ratio can make itself bigger again", 1, () => {
    timeControl(addTime => {
        const config = getDefaultConfig();
        const { workspaceMock } = init(config);
        const [player] = workspaceMock.createClientsWithWidths(320, 200);
        workspaceMock.activeWindow = player;
        const commit = (width: number, height: number) => {
            const frame = player.getActualFrameGeometry();
            player.setFrameByKwin(new MockQmlRect(frame.x, frame.y, width, height));
        };
        const settle = () => {
            let answers = 0;
            for (let round = 0; round < 12; round++) {
                addTime(80);
                const frame = player.getActualFrameGeometry();
                const width = Math.min(Math.round(frame.width), Math.round(frame.height * 16 / 9));
                const height = Math.round(width * 9 / 16);
                if (width !== Math.round(frame.width) || height !== Math.round(frame.height)) {
                    commit(width, height);
                    answers++;
                }
            }
            Assert.assert(answers <= 5, { message: "the client had to answer " + answers + " times" });
        };
        settle();
        for (const width of [480, 640, 240, 400]) {
            commit(width, Math.round(width * 9 / 16));
            settle();
            const frame = player.getActualFrameGeometry();
            Assert.equal(Math.round(frame.width), width, { message: "its own width" });
            Assert.equal(Math.round(frame.height), Math.round(width * 9 / 16), { message: "its own height" });
        }
    });
});

tests.register("A client that snaps to steps is not taken for one that keeps its height", 3, () => {
    timeControl(addTime => {
        const config = getDefaultConfig();
        const { qtMock, workspaceMock } = init(config);
        const [first, terminal] = workspaceMock.createClientsWithWidths(300, 300);
        terminal.heightStep = 37;
        workspaceMock.activeWindow = terminal;
        qtMock.fireShortcut("window-move-left"); // both in one column: each gets about half of the screen
        for (const key of ["cycle-preset-widths", "focus-up", "focus-down", "cycle-preset-widths", "focus-up", "focus-down"]) {
            addTime(80);
            qtMock.fireShortcut(key);
        }
        addTime(80);
        workspaceMock.removeWindow(first);
        addTime(80);
        // the terminal has the whole column now, to the step
        const height = Math.round(terminal.getActualFrameGeometry().height);
        Assert.assert(height >= tilingArea.height - 37 - 1, { message: "the terminal grew with its slot: " + height + " of " + tilingArea.height });
    });
});

// a client that cannot be smaller than its height and was maximized (Zen): the column it joins leaves the maximized mode,
// the client keeps a height of its own, and the other window takes what is left instead of being covered
tests.register("A maximized client that cannot be smaller than its height: consuming a window into its column", 3, () => {
    timeControl(addTime => {
        const config = getDefaultConfig();
        const { qtMock, workspaceMock } = init(config);
        const [stubborn, other] = workspaceMock.createClientsWithWidths(300, 300);
        stubborn.stubbornHeight = 450;
        workspaceMock.activeWindow = stubborn;
        stubborn.setMaximize(true, true);
        addTime(80);
        qtMock.fireShortcut("window-consume-into-column");
        for (let round = 0; round < 12; round++) {
            addTime(80);
            stubborn.answerStubborn();
        }
        addTime(80);
        Assert.assert(!stubborn.maximizedHorizontally && !stubborn.maximizedVertically, { message: "left the maximized mode" });
        const frame = stubborn.getActualFrameGeometry();
        const otherFrame = other.getActualFrameGeometry();
        Assert.equal(Math.round(frame.height), 450);
        Assert.equal(Math.round(frame.x), Math.round(otherFrame.x), { message: "one column" });
        Assert.assert(rectBottom(frame) <= otherFrame.y, { message: "the windows do not overlap: " + rectBottom(frame) + " vs " + otherFrame.y });
    });
});
