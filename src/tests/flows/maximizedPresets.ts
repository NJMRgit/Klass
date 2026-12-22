// switching the preset width or height of a maximized column leaves the maximized state; a full-width column stays there
// going forwards (presets do not loop back to the smallest) and goes to the last preset backwards; resetting the height
// keeps it
{
    function setup(how: "klass" | "kwin") {
        const config = getDefaultConfig();
        config.tileMaximized = true;
        config.presetWidths = "30%, 50%, 70%";
        config.presetHeights = "30%, 50%, 70%";
        const env = init(config);
        const [a, b] = env.workspaceMock.createClientsWithWidths(300, 300);
        env.workspaceMock.activeWindow = a;
        if (how === "klass") {
            env.qtMock.fireShortcut("column-width-maximize");
            Assert.equal(a.getActualFrameGeometry().width, tilingArea.width);
        } else {
            a.setMaximize(true, true);
            Assert.assert(a.maximizedHorizontally);
        }
        return { ...env, a, b, config };
    }

    const width = (pct: number) => Math.floor((tilingArea.width + getDefaultConfig().gapsInnerHorizontal) * pct / 100 - getDefaultConfig().gapsInnerHorizontal);

    for (const how of ["klass", "kwin"] as const) {
        tests.register(`Preset width on a maximized column does not loop to the first preset (${how})`, 5, () => {
            const { qtMock, a } = setup(how);
            qtMock.fireShortcut("cycle-preset-widths");
            Assert.assert(!a.maximizedHorizontally && !a.maximizedVertically);
            Assert.equal(a.getActualFrameGeometry().width, tilingArea.width, { message: "stays full width, no loop to the smallest preset" });
        });

        tests.register(`Preset width backwards on a maximized column goes to the last preset (${how})`, 5, () => {
            const { qtMock, a } = setup(how);
            qtMock.fireShortcut("cycle-preset-widths-reverse");
            Assert.assert(!a.maximizedHorizontally && !a.maximizedVertically);
            Assert.equal(a.getActualFrameGeometry().width, width(70), { message: "last preset" });
        });

        tests.register(`Preset height on a single-window maximized column leaves it alone (${how})`, 5, () => {
            const { qtMock, a } = setup(how);
            const maximized = a.maximizedHorizontally || a.maximizedVertically;
            const before = a.getActualFrameGeometry().height;
            qtMock.fireShortcut("window-height-cycle-presets");
            Assert.equal(a.getActualFrameGeometry().height, before, { message: "the height stays as it was" });
            Assert.equal(a.maximizedHorizontally || false, maximized, { message: "stays maximized" });
            Assert.equal(a.maximizedVertically || false, maximized, { message: "stays maximized" });
        });

        tests.register(`Preset height backwards on a single-window maximized column leaves it alone (${how})`, 5, () => {
            const { qtMock, a } = setup(how);
            const maximized = a.maximizedHorizontally || a.maximizedVertically;
            const before = a.getActualFrameGeometry().height;
            qtMock.fireShortcut("window-height-cycle-presets-reverse");
            Assert.equal(a.getActualFrameGeometry().height, before, { message: "the height stays as it was" });
            Assert.equal(a.maximizedHorizontally || false, maximized, { message: "stays maximized" });
            Assert.equal(a.maximizedVertically || false, maximized, { message: "stays maximized" });
        });
    }

    tests.register("Reset window height keeps a KWin-maximized window maximized", 5, () => {
        const { qtMock, a } = setup("kwin");
        qtMock.fireShortcut("window-height-reset");
        Assert.assert(a.maximizedHorizontally && a.maximizedVertically);
    });
}
