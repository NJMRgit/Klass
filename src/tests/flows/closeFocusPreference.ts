// Close focus options: focus the last active neighbour instead of always the right one, and prefer a full-width
// neighbour next to a narrower closed column.
{
    function maximize(workspaceMock: MockWorkspace, qtMock: MockQt, client: MockKwinClient) {
        workspaceMock.activeWindow = client;
        qtMock.fireShortcut("column-width-maximize");
    }

    function focus(workspaceMock: MockWorkspace, client: MockKwinClient) {
        workspaceMock.activeWindow = client;
    }

    tests.register("Close focus: closeFocusLastActive focuses the last active neighbour", 10, () => {
        for (const side of ["left", "right"]) {
            const config = getDefaultConfig();
            config.closeFocusLastActive = true;
            const { workspaceMock } = init(config);

            const [a, b, c] = workspaceMock.createClientsWithWidths(300, 300, 300);
            focus(workspaceMock, side === "left" ? a : c);
            focus(workspaceMock, b);
            workspaceMock.removeWindow(b);
            Assert.equal(workspaceMock.activeWindow, side === "left" ? a : c, { message: side });
        }
    });

    tests.register("Close focus: last active only looks at the neighbours", 10, () => {
        const config = getDefaultConfig();
        config.closeFocusLastActive = true;
        const { workspaceMock } = init(config);

        const [a, b, c, d] = workspaceMock.createClientsWithWidths(300, 300, 300, 300);
        focus(workspaceMock, b);
        focus(workspaceMock, d);
        focus(workspaceMock, a);
        focus(workspaceMock, c);
        workspaceMock.removeWindow(c);
        Assert.equal(workspaceMock.activeWindow, d, { message: "a is not a neighbour; d was focused after b" });
    });

    tests.register("Close focus: closeFocusFullWidth prefers a full-width left neighbour", 10, () => {
        const config = getDefaultConfig();
        config.closeFocusFullWidth = true;
        const { qtMock, workspaceMock } = init(config);

        const [a, b, c] = workspaceMock.createClientsWithWidths(300, 300, 300);
        maximize(workspaceMock, qtMock, a);
        Assert.assert(Math.abs(a.getActualFrameGeometry().width - tilingArea.width) < 1, { message: "the left column is full width" });
        focus(workspaceMock, b);
        workspaceMock.removeWindow(b);
        Assert.equal(workspaceMock.activeWindow, a, { message: "the full-width left neighbour wins over the normal right one" });

        focus(workspaceMock, c);
        workspaceMock.removeWindow(c);
        Assert.equal(workspaceMock.activeWindow, a);
    });

    tests.register("Close focus: a full-width right neighbour wins over the last active left", 10, () => {
        const config = getDefaultConfig();
        config.closeFocusLastActive = true;
        config.closeFocusFullWidth = true;
        const { qtMock, workspaceMock } = init(config);

        const [a, b, c] = workspaceMock.createClientsWithWidths(300, 300, 300);
        maximize(workspaceMock, qtMock, c);
        focus(workspaceMock, a);
        focus(workspaceMock, b);
        Assert.assert(Math.abs(c.getActualFrameGeometry().width - tilingArea.width) < 1, { message: "the right column is full width" });
        workspaceMock.removeWindow(b);
        Assert.equal(workspaceMock.activeWindow, c, { message: "the full-width right neighbour wins over the last active left" });

        focus(workspaceMock, a);
        workspaceMock.removeWindow(a);
        Assert.equal(workspaceMock.activeWindow, c);
    });

    tests.register("Close focus: full-width preference only looks at the neighbours", 10, () => {
        const config = getDefaultConfig();
        config.closeFocusLastActive = true;
        config.closeFocusFullWidth = true;
        const { qtMock, workspaceMock } = init(config);

        const [a, b, c, d] = workspaceMock.createClientsWithWidths(300, 300, 300, 300);
        maximize(workspaceMock, qtMock, a);
        focus(workspaceMock, c);
        workspaceMock.removeWindow(c);
        Assert.equal(workspaceMock.activeWindow, d, { message: "a full-width column farther left does not skip the neighbours" });

        workspaceMock.removeWindow(d);
        Assert.equal(workspaceMock.activeWindow, b);
    });

    tests.register("Close focus: closeFocusFullWidth does not apply when the closed column is full width", 10, () => {
        const config = getDefaultConfig();
        config.closeFocusLastActive = true;
        config.closeFocusFullWidth = true;
        const { qtMock, workspaceMock } = init(config);

        const [a, b, c] = workspaceMock.createClientsWithWidths(300, 300, 300);
        maximize(workspaceMock, qtMock, c);
        focus(workspaceMock, a);
        focus(workspaceMock, b);
        maximize(workspaceMock, qtMock, b);
        Assert.assert(Math.abs(b.getActualFrameGeometry().width - tilingArea.width) < 1, { message: "the closed column is full width" });
        workspaceMock.removeWindow(b);
        Assert.equal(workspaceMock.activeWindow, a, { message: "the last active neighbour decides when the closed column was full width" });
    });

    tests.register("Close focus: closeFocusFullWidth off keeps the right neighbour", 10, () => {
        const config = getDefaultConfig();
        const { qtMock, workspaceMock } = init(config);

        const [a, b, c] = workspaceMock.createClientsWithWidths(300, 300, 300);
        maximize(workspaceMock, qtMock, a);
        focus(workspaceMock, b);
        workspaceMock.removeWindow(b);
        Assert.equal(workspaceMock.activeWindow, c, { message: "without the option the right neighbour still gets the focus" });
    });

    tests.register("Close focus: a new window returns to its origin over full-width preference", 10, () => {
        const config = getDefaultConfig();
        config.closeFocusFullWidth = true;
        const { qtMock, workspaceMock } = init(config);

        const [a, c] = workspaceMock.createClientsWithWidths(300, 300);
        maximize(workspaceMock, qtMock, c);
        focus(workspaceMock, a);
        const [b] = workspaceMock.createClientsWithWidths(300);
        Assert.equal(workspaceMock.activeWindow, b);
        workspaceMock.removeWindow(b);
        Assert.equal(workspaceMock.activeWindow, a, { message: "the origin wins over the full-width right neighbour" });
    });

    tests.register("Close focus: closeFocusLastActive returns to the origin after KWin's pick", 10, () => {
        const config = getDefaultConfig();
        config.closeFocusLastActive = true;
        const { workspaceMock } = init(config);

        const [a, b, d] = workspaceMock.createClientsWithWidths(300, 300, 300);
        focus(workspaceMock, b);
        const [c] = workspaceMock.createClientsWithWidths(300); // opened to the right of b: a b c d
        Assert.equal(workspaceMock.activeWindow, c);
        focus(workspaceMock, d); // KWin's pick right before the close is reported
        workspaceMock.windows.splice(workspaceMock.windows.indexOf(c), 1);
        workspaceMock.windowRemoved.fire(c);
        Assert.equal(workspaceMock.activeWindow, b, { message: "the left neighbour is where the window was opened from" });
    });

    tests.register("Close focus: return to origin when KWin picks the origin", 10, () => {
        const config = getDefaultConfig();
        config.closeFocusFullWidth = true;
        const { qtMock, workspaceMock } = init(config);

        const [a, b, d] = workspaceMock.createClientsWithWidths(300, 300, 300);
        maximize(workspaceMock, qtMock, d);
        focus(workspaceMock, b);
        const [c] = workspaceMock.createClientsWithWidths(300); // opened to the right of b: a b c d
        Assert.equal(workspaceMock.activeWindow, c);
        focus(workspaceMock, b); // KWin's pick of the origin right before the close is reported
        workspaceMock.windows.splice(workspaceMock.windows.indexOf(c), 1);
        workspaceMock.windowRemoved.fire(c);
        Assert.equal(workspaceMock.activeWindow, b, { message: "the origin wins over the full-width right neighbour" });
    });

    tests.register("Close focus: the default keeps the right neighbour after KWin's pick", 10, () => {
        const config = getDefaultConfig();
        const { workspaceMock } = init(config);

        const [a, b, d] = workspaceMock.createClientsWithWidths(300, 300, 300);
        focus(workspaceMock, b);
        const [c] = workspaceMock.createClientsWithWidths(300); // opened to the right of b: a b c d
        Assert.equal(workspaceMock.activeWindow, c);
        focus(workspaceMock, d); // KWin's pick right before the close is reported
        workspaceMock.windows.splice(workspaceMock.windows.indexOf(c), 1);
        workspaceMock.windowRemoved.fire(c);
        Assert.equal(workspaceMock.activeWindow, d, { message: "without the options the right neighbour still gets the focus" });
    });

    tests.register("Close focus: a closed full-screen column is not narrow", 10, () => {
        for (const tileFullScreen of [true, false]) {
            for (const kwinPick of [false, true]) {
                const config = getDefaultConfig();
                config.closeFocusFullWidth = true;
                config.tileFullScreen = tileFullScreen;
                const { qtMock, workspaceMock } = init(config);

                const [a, b, c] = workspaceMock.createClientsWithWidths(300, 300, 300);
                maximize(workspaceMock, qtMock, a);
                focus(workspaceMock, b);
                b.fullScreen = true;
                Assert.assert(b.fullScreen);
                if (kwinPick) {
                    focus(workspaceMock, c); // KWin's pick right before the close is reported
                }
                workspaceMock.removeWindow(b);
                Assert.equal(workspaceMock.activeWindow, c, { message: `tileFullScreen=${tileFullScreen} kwinPick=${kwinPick}` });
            }
        }
    });

    tests.register("Close focus: a closed maximized column is not narrow", 10, () => {
        for (const tileMaximized of [true, false]) {
            for (const kwinPick of [false, true]) {
                for (const [horizontally, vertically] of [[true, true], [true, false]]) {
                    const config = getDefaultConfig();
                    config.closeFocusFullWidth = true;
                    config.tileMaximized = tileMaximized;
                    const { qtMock, workspaceMock } = init(config);

                    const [a, b, c] = workspaceMock.createClientsWithWidths(300, 300, 300);
                    maximize(workspaceMock, qtMock, a);
                    focus(workspaceMock, b);
                    b.setMaximize(vertically, horizontally);
                    Assert.assert(b.maximizedHorizontally === horizontally && b.maximizedVertically === vertically);
                    if (kwinPick) {
                        focus(workspaceMock, c); // KWin's pick right before the close is reported
                    }
                    workspaceMock.removeWindow(b);
                    Assert.equal(workspaceMock.activeWindow, c, { message: `tileMaximized=${tileMaximized} kwinPick=${kwinPick} ${horizontally}/${vertically}` });
                }
            }
        }
    });

    tests.register("Close focus: a column one pixel narrower is still narrow", 10, () => {
        const config = getDefaultConfig();
        config.closeFocusFullWidth = true;
        config.columnWidthSet = "100%, -1";
        const { qtMock, workspaceMock } = init(config);

        const [a, b, c] = workspaceMock.createClientsWithWidths(300, 300, 300);
        maximize(workspaceMock, qtMock, a);
        focus(workspaceMock, b);
        qtMock.fireShortcut("column-width-set-1");
        qtMock.fireShortcut("column-width-set-2");
        Assert.assert(Math.abs(b.getActualFrameGeometry().width - (tilingArea.width - 1)) <= 1, { message: "the closed column is one pixel narrower" });
        workspaceMock.removeWindow(b);
        Assert.equal(workspaceMock.activeWindow, a, { message: "the full-width left neighbour is focused" });
    });

    tests.register("Close focus: windowed full-screen stays a narrow column", 10, () => {
        for (const kwinPick of [false, true]) {
            const config = getDefaultConfig();
            config.closeFocusFullWidth = true;
            const { qtMock, workspaceMock } = init(config);

            const [a, b, c] = workspaceMock.createClientsWithWidths(300, 300, 300);
            maximize(workspaceMock, qtMock, a);
            focus(workspaceMock, b);
            qtMock.fireShortcut("window-toggle-windowed-fullscreen");
            Assert.assert(b.fullScreen);
            if (kwinPick) {
                focus(workspaceMock, c); // KWin's pick right before the close is reported
            }
            workspaceMock.removeWindow(b);
            Assert.equal(workspaceMock.activeWindow, a, { message: `kwinPick=${kwinPick}: the full-width left neighbour wins` });
        }
    });

    tests.register("Close focus: a window restored to normal width is narrow again", 10, () => {
        for (const kind of ["fullScreen", "maximized"]) {
            const config = getDefaultConfig();
            config.closeFocusFullWidth = true;
            config.tileFullScreen = false;
            config.tileMaximized = false;
            config.reMaximize = false;
            const { qtMock, workspaceMock } = init(config);

            const [a, b, c] = workspaceMock.createClientsWithWidths(300, 300, 300);
            maximize(workspaceMock, qtMock, a);
            focus(workspaceMock, b);
            if (kind === "fullScreen") {
                b.fullScreen = true;
            } else {
                b.setMaximize(true, true);
            }
            focus(workspaceMock, c); // leaving restores B to normal width
            focus(workspaceMock, b); // focused again without re-maximizing
            Assert.assert(!b.fullScreen && !b.maximizedHorizontally && !b.maximizedVertically, { message: `${kind}: B is normal again` });
            focus(workspaceMock, c); // KWin's pick right before the close is reported
            workspaceMock.removeWindow(b);
            Assert.equal(workspaceMock.activeWindow, a, { message: `${kind}: the full-width left neighbour is focused` });
        }
    });

    tests.register("Close focus: a wider-than-screen closed column is not narrow", 10, () => {
        const config = getDefaultConfig();
        config.closeFocusFullWidth = true;
        config.columnWidthSet = "100%, +300";
        const { qtMock, workspaceMock } = init(config);

        const [a, b, c] = workspaceMock.createClientsWithWidths(300, 300, 300);
        maximize(workspaceMock, qtMock, a);
        focus(workspaceMock, b);
        qtMock.fireShortcut("column-width-set-1");
        qtMock.fireShortcut("column-width-set-2");
        Assert.assert(b.getActualFrameGeometry().width > tilingArea.width, { message: "the closed column is wider than the screen" });
        workspaceMock.removeWindow(b);
        Assert.equal(workspaceMock.activeWindow, c, { message: "the normal right neighbour is focused" });
    });

    tests.register("Close focus: closeFocusFullWidth tie follows the last active neighbour", 5, () => {
        for (const last of ["left", "right"]) {
            const config = getDefaultConfig();
            config.closeFocusFullWidth = true;
            const { qtMock, workspaceMock } = init(config);

            const [a, b, c] = workspaceMock.createClientsWithWidths(300, 300, 300);
            maximize(workspaceMock, qtMock, a);
            maximize(workspaceMock, qtMock, c);
            focus(workspaceMock, last === "left" ? a : c);
            focus(workspaceMock, b);
            workspaceMock.removeWindow(b);
            Assert.equal(workspaceMock.activeWindow, last === "left" ? a : c, { message: last });
        }
    });

    tests.register("Close focus: both full-width neighbours follow the last active one", 5, () => {
        for (const last of ["left", "right"]) {
            const config = getDefaultConfig();
            config.closeFocusFullWidth = true;
            config.closeFocusLastActive = true;
            const { qtMock, workspaceMock } = init(config);

            const [a, b, c] = workspaceMock.createClientsWithWidths(300, 300, 300);
            maximize(workspaceMock, qtMock, a);
            maximize(workspaceMock, qtMock, c);
            focus(workspaceMock, last === "left" ? a : c);
            focus(workspaceMock, b);
            workspaceMock.removeWindow(b);
            Assert.equal(workspaceMock.activeWindow, last === "left" ? a : c, { message: last });
        }
    });

    tests.register("Close focus: the options do not change minimize focus", 5, () => {
        const config = getDefaultConfig();
        config.closeFocusLastActive = true;
        config.closeFocusFullWidth = true;
        const { qtMock, workspaceMock } = init(config);

        const [a, b, c] = workspaceMock.createClientsWithWidths(300, 300, 300);
        maximize(workspaceMock, qtMock, a);
        focus(workspaceMock, b);
        b.minimized = true;
        Assert.equal(workspaceMock.activeWindow, c, { message: "minimizing keeps the right neighbour focus" });
    });

    tests.register("Close focus: the options do not change closing the only column", 10, () => {
        const config = getDefaultConfig();
        config.closeFocusLastActive = true;
        config.closeFocusFullWidth = true;
        const { workspaceMock } = init(config);

        const [a] = workspaceMock.createClientsWithWidths(300);
        focus(workspaceMock, a);
        workspaceMock.removeWindow(a);
        Assert.equal(workspaceMock.activeWindow, null, { message: "no column is left to focus" });
    });

    tests.register("Close focus: the options do not change closing a window in a column", 10, () => {
        for (const tabbed of [false, true]) {
            const config = getDefaultConfig();
            config.closeFocusLastActive = true;
            config.closeFocusFullWidth = true;
            const { qtMock, workspaceMock } = init(config);

            const [a, b, c] = workspaceMock.createClientsWithWidths(300, 300, 300);
            focus(workspaceMock, b);
            qtMock.fireShortcut("window-consume-or-expel-left"); // a b | c
            focus(workspaceMock, c);
            qtMock.fireShortcut("window-consume-or-expel-left"); // a b c in one column
            if (tabbed) {
                qtMock.fireShortcut("column-toggle-tabbed");
            }
            focus(workspaceMock, b);
            workspaceMock.removeWindow(b);
            Assert.equal(workspaceMock.activeWindow, c, { message: `tabbed=${tabbed}: the window below takes the place` });
            workspaceMock.removeWindow(c);
            Assert.equal(workspaceMock.activeWindow, a, { message: `tabbed=${tabbed}: the bottom window goes up` });
        }
    });

    tests.register("Close focus: the options do not change moving a window", 5, () => {
        const config = getDefaultConfig();
        config.closeFocusLastActive = true;
        config.closeFocusFullWidth = true;
        const { qtMock, workspaceMock } = init(config);

        const [a, b, c] = workspaceMock.createClientsWithWidths(300, 300, 300);
        maximize(workspaceMock, qtMock, a);
        focus(workspaceMock, b);
        qtMock.fireShortcut("window-move-right");
        Assert.equal(workspaceMock.activeWindow, b, { message: "moving a window keeps its focus" });
    });
}
