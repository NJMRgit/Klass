// owner: with alwaysCenterSingleColumn, floating the neighbour of a maximized window left a gap at the screen edge
for (const klassMax of [true, false]) {
    for (const floatRight of [true, false]) {
        tests.register(`Maximized lone column stays on the edges after its neighbour floats (klass ${klassMax}, right ${floatRight})`, 5, () => {
            const config = getDefaultConfig();
            config.alwaysCenterSingleColumn = true;
            config.tileMaximized = true;
            const { qtMock, workspaceMock } = init(config);
            const [a, b] = workspaceMock.createClientsWithWidths(300, 300);
            workspaceMock.activeWindow = a;
            if (klassMax) {
                qtMock.fireShortcut("column-width-maximize");
            } else {
                a.setMaximize(true, true);
            }
            const before = a.getActualFrameGeometry();
            workspaceMock.activeWindow = floatRight ? b : a;
            qtMock.fireShortcut("window-toggle-floating");
            if (floatRight) {
                const after = a.getActualFrameGeometry();
                Assert.equal(after.x, before.x);
                Assert.equal(after.width, before.width);
            } else {
                Assert.equal(b.getActualFrameGeometry().x, tilingArea.x + Math.floor((tilingArea.width - 300) / 2));
            }
        });
    }
}
