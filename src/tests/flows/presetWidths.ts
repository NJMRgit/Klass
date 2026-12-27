tests.register("Preset Widths default", 5, () => {
    const config = getDefaultConfig();
    const { qtMock, workspaceMock, world } = init(config);

    const maxWidth = tilingArea.width;
    const halfWidth = maxWidth/2 - config.gapsInnerHorizontal/2;

    function getRect(columnWidth: number) {
        return new MockQmlRect(
            tilingArea.x + (tilingArea.width - columnWidth) / 2,
            tilingArea.y,
            columnWidth,
            tilingArea.height,
        );
    }

    const [kwinClient] = workspaceMock.createClientsWithWidths(300);
    Assert.equalRects(kwinClient.getActualFrameGeometry(), getRect(300));

    runOneOf(
        () => qtMock.fireShortcut("cycle-preset-widths"),
        () => qtMock.fireShortcut("column-width-fit-increase"),
    );
    Assert.equalRects(kwinClient.getActualFrameGeometry(), getRect(halfWidth));

    runOneOf(
        () => qtMock.fireShortcut("cycle-preset-widths"),
        () => qtMock.fireShortcut("column-width-fit-increase"),
    );
    Assert.equalRects(kwinClient.getActualFrameGeometry(), getRect(maxWidth));

    // at the last preset next does nothing: the presets do not loop back to the first
    qtMock.fireShortcut("cycle-preset-widths");
    Assert.equalRects(kwinClient.getActualFrameGeometry(), getRect(maxWidth), { message: "no loop at the widest preset" });

    qtMock.fireShortcut("cycle-preset-widths-reverse");
    Assert.equalRects(kwinClient.getActualFrameGeometry(), getRect(halfWidth));

    // at the first preset previous does nothing
    qtMock.fireShortcut("cycle-preset-widths-reverse");
    Assert.equalRects(kwinClient.getActualFrameGeometry(), getRect(halfWidth), { message: "no loop at the narrowest preset" });

    runOneOf(
        () => qtMock.fireShortcut("cycle-preset-widths"),
        () => qtMock.fireShortcut("column-width-fit-increase"),
    );
    Assert.equalRects(kwinClient.getActualFrameGeometry(), getRect(maxWidth));
});

tests.register("Preset Widths custom", 5, () => {
    const config = getDefaultConfig();
    config.presetWidths = "500px, 250px, 100px, 50%";
    const { qtMock, workspaceMock, world } = init(config);

    const maxWidth = tilingArea.width;
    const halfWidth = maxWidth/2 - config.gapsInnerHorizontal/2;

    function getRect(columnWidth: number) {
        return new MockQmlRect(
            tilingArea.x + (tilingArea.width - columnWidth) / 2,
            tilingArea.y,
            columnWidth,
            tilingArea.height,
        );
    }

    const [kwinClient] = workspaceMock.createClientsWithWidths(200);
    Assert.equalRects(kwinClient.getActualFrameGeometry(), getRect(200));

    // fit increase / decrease go by size
    qtMock.fireShortcut("column-width-fit-increase");
    Assert.equalRects(kwinClient.getActualFrameGeometry(), getRect(250));
    qtMock.fireShortcut("column-width-fit-increase");
    Assert.equalRects(kwinClient.getActualFrameGeometry(), getRect(halfWidth));
    qtMock.fireShortcut("column-width-fit-increase");
    Assert.equalRects(kwinClient.getActualFrameGeometry(), getRect(500));
    qtMock.fireShortcut("column-width-fit-decrease");
    Assert.equalRects(kwinClient.getActualFrameGeometry(), getRect(halfWidth));
    qtMock.fireShortcut("column-width-fit-decrease");
    Assert.equalRects(kwinClient.getActualFrameGeometry(), getRect(250));
    qtMock.fireShortcut("column-width-fit-decrease");
    Assert.equalRects(kwinClient.getActualFrameGeometry(), getRect(100));

    // cycling goes in the configured order, like niri's switch-preset-column-width; from a preset it goes by index
    qtMock.fireShortcut("cycle-preset-widths");
    Assert.equalRects(kwinClient.getActualFrameGeometry(), getRect(halfWidth));
    // 50% is the last preset: next stays there instead of looping back to 500px
    qtMock.fireShortcut("cycle-preset-widths");
    Assert.equalRects(kwinClient.getActualFrameGeometry(), getRect(halfWidth));
    qtMock.fireShortcut("cycle-preset-widths-reverse");
    Assert.equalRects(kwinClient.getActualFrameGeometry(), getRect(100));
    qtMock.fireShortcut("cycle-preset-widths-reverse");
    Assert.equalRects(kwinClient.getActualFrameGeometry(), getRect(250));
    qtMock.fireShortcut("cycle-preset-widths-reverse");
    Assert.equalRects(kwinClient.getActualFrameGeometry(), getRect(500));
    // 500px is the first preset: previous stays there
    qtMock.fireShortcut("cycle-preset-widths-reverse");
    Assert.equalRects(kwinClient.getActualFrameGeometry(), getRect(500));
});

tests.register("Preset Widths custom: cycling from a width that is no preset (niri)", 1, () => {
    const config = getDefaultConfig();
    config.presetWidths = "500px, 250px, 100px, 50%";
    const { qtMock, workspaceMock } = init(config);
    const halfWidth = tilingArea.width/2 - config.gapsInnerHorizontal/2;
    const rect = (w: number) => new MockQmlRect(tilingArea.x + (tilingArea.width - w) / 2, tilingArea.y, w, tilingArea.height);

    // forwards: the first configured preset wider than the window
    const [kwinClient] = workspaceMock.createClientsWithWidths(200);
    qtMock.fireShortcut("cycle-preset-widths");
    Assert.equalRects(kwinClient.getActualFrameGeometry(), rect(500));
    qtMock.fireShortcut("cycle-preset-widths");
    Assert.equalRects(kwinClient.getActualFrameGeometry(), rect(250));
    qtMock.fireShortcut("cycle-preset-widths");
    Assert.equalRects(kwinClient.getActualFrameGeometry(), rect(100));
    qtMock.fireShortcut("cycle-preset-widths");
    Assert.equalRects(kwinClient.getActualFrameGeometry(), rect(halfWidth));
    // the last preset: no loop back to 500px
    qtMock.fireShortcut("cycle-preset-widths");
    Assert.equalRects(kwinClient.getActualFrameGeometry(), rect(halfWidth));
    qtMock.fireShortcut("cycle-preset-widths-reverse");
    Assert.equalRects(kwinClient.getActualFrameGeometry(), rect(100));
});

tests.register("Preset Widths custom percentages", 5, () => {
    const config = getDefaultConfig();
    config.presetWidths = "25%, 50%, 75%, 100%";
    const { qtMock, workspaceMock, world } = init(config);

    const width100 = tilingArea.width;
    const width75 = width100*0.75 - config.gapsInnerHorizontal*0.25;
    const width50 = width100*0.50 - config.gapsInnerHorizontal*0.50;
    const width25 = width100*0.25 - config.gapsInnerHorizontal*0.75;

    function getRect(columnWidth: number) {
        return new MockQmlRect(
            tilingArea.x + (tilingArea.width - columnWidth) / 2,
            tilingArea.y,
            columnWidth,
            tilingArea.height,
        );
    }

    const [kwinClient] = workspaceMock.createClientsWithWidths(200);
    Assert.equalRects(kwinClient.getActualFrameGeometry(), getRect(200));

    runOneOf(
        () => qtMock.fireShortcut("cycle-preset-widths"),
        () => qtMock.fireShortcut("column-width-fit-increase"),
    );
    Assert.equalRects(kwinClient.getActualFrameGeometry(), getRect(width50));

    runOneOf(
        () => qtMock.fireShortcut("cycle-preset-widths"),
        () => qtMock.fireShortcut("column-width-fit-increase"),
    );
    Assert.equalRects(kwinClient.getActualFrameGeometry(), getRect(width75));

    runOneOf(
        () => qtMock.fireShortcut("cycle-preset-widths"),
        () => qtMock.fireShortcut("column-width-fit-increase"),
    );
    Assert.equalRects(kwinClient.getActualFrameGeometry(), getRect(width100));

    // 100% is the last preset: next stays there, it does not loop back to 25%
    qtMock.fireShortcut("cycle-preset-widths");
    Assert.equalRects(kwinClient.getActualFrameGeometry(), getRect(width100));

    runOneOf(
        () => qtMock.fireShortcut("cycle-preset-widths-reverse"),
        () => qtMock.fireShortcut("column-width-fit-decrease"),
    );
    Assert.equalRects(kwinClient.getActualFrameGeometry(), getRect(width75));

    runOneOf(
        () => qtMock.fireShortcut("cycle-preset-widths-reverse"),
        () => qtMock.fireShortcut("column-width-fit-decrease"),
    );
    Assert.equalRects(kwinClient.getActualFrameGeometry(), getRect(width50));

    runOneOf(
        () => qtMock.fireShortcut("cycle-preset-widths-reverse"),
        () => qtMock.fireShortcut("column-width-fit-decrease"),
    );
    Assert.equalRects(kwinClient.getActualFrameGeometry(), getRect(width25));

    // 25% is the first preset: previous stays there
    qtMock.fireShortcut("cycle-preset-widths-reverse");
    Assert.equalRects(kwinClient.getActualFrameGeometry(), getRect(width25));
});

tests.register("Preset Widths fill screen uniform", 1, () => {
    for (let nColumns = 1; nColumns < 10; nColumns++) {
        const config = getDefaultConfig();
        config.presetWidths = String(1 / nColumns);
        const { qtMock, workspaceMock, world } = init(config);

        let firstClient, lastClient;
        for (let i = 0; i < nColumns; i++) {
            const [kwinClient] = workspaceMock.createClientsWithWidths(50);
            if (i === 0) {
                firstClient = kwinClient;
            }
            if (i === nColumns-1) {
                lastClient = kwinClient;
            }
            qtMock.fireShortcut("cycle-preset-widths");
        }

        const left = tilingArea.x;
        const right = rectRight(tilingArea);
        const maxLeftoverPx = nColumns - 1;
        const eps = Math.ceil(maxLeftoverPx / 2);
        Assert.between(firstClient!.getActualFrameGeometry().x, left, left+eps, { message: `nColumns: ${nColumns}` });
        Assert.between(rectRight(lastClient!.getActualFrameGeometry()), right-eps, right, { message: `nColumns: ${nColumns}` });
    }
});

tests.register("Preset Widths fill screen non-uniform", 1, () => {
    const config = getDefaultConfig();
    config.presetWidths = String("25%, 50%");
    const { qtMock, workspaceMock, world } = init(config);

    const [clientThin1] = workspaceMock.createClientsWithWidths(100);
    qtMock.fireShortcut("cycle-preset-widths");

    const [clientThin2] = workspaceMock.createClientsWithWidths(100);
    qtMock.fireShortcut("cycle-preset-widths");

    const [clientWide] = workspaceMock.createClientsWithWidths(300);
    qtMock.fireShortcut("cycle-preset-widths");

    const maxWidth = tilingArea.width;
    const halfWidth = maxWidth/2 - config.gapsInnerHorizontal/2;
    const quarterWidth = halfWidth/2 - config.gapsInnerHorizontal/2;
    const height = tilingArea.height;
    const left1 = tilingArea.x;
    const left2 = left1 + config.gapsInnerHorizontal + quarterWidth;
    const left3 = left2 + config.gapsInnerHorizontal + quarterWidth;

    Assert.rect(clientThin1.getActualFrameGeometry(), left1, tilingArea.y, quarterWidth, height);
    Assert.rect(clientThin2.getActualFrameGeometry(), left2, tilingArea.y, quarterWidth, height);
    Assert.rect(clientWide.getActualFrameGeometry(), left3, tilingArea.y, halfWidth, height);
    Assert.equal(rectRight(clientWide.getActualFrameGeometry()), rectRight(tilingArea));
});

// the client ends up a bit narrower than asked (fractional scale, cell grid), after the window was placed
function snapClientWidth(kwinClient: MockKwinClient, snap: (width: number) => number) {
    const frame = kwinClient.getFrameGeometryCopy();
    kwinClient.frameGeometry = new MockQmlRect(frame.x, frame.y, snap(frame.width), frame.height);
}

tests.register("Preset Widths cycle when the client rounds the width down", 1, () => {
    const config = getDefaultConfig();
    config.presetWidths = "25%, 50%, 75%, 100%";
    const { qtMock, workspaceMock } = init(config);

    const cycle = () => qtMock.fireShortcut("cycle-preset-widths");
    const [kwinClient] = workspaceMock.createClientsWithWidths(100);
    const widthOf = (ratio: number) => Math.floor((tilingArea.width + gapH) * ratio - gapH);
    const width = () => Math.round(kwinClient.getActualFrameGeometry().width);

    for (const ratio of [0.25, 0.5, 0.75, 1]) {
        cycle();
        Assert.equal(width(), widthOf(ratio));
        snapClientWidth(kwinClient, w => w - 1);
    }
    // at the last preset next does nothing (the client keeps its rounded width)
    cycle();
    Assert.equal(width(), widthOf(1) - 1, { message: "stays at the last preset" });

    qtMock.fireShortcut("cycle-preset-widths-reverse");
    Assert.equal(width(), widthOf(0.75));
    snapClientWidth(kwinClient, w => w - 1);
    qtMock.fireShortcut("cycle-preset-widths-reverse");
    Assert.equal(width(), widthOf(0.5));
});

tests.register("Preset Widths clamped to the same width advance without sticking or looping", 1, () => {
    const config = getDefaultConfig();
    config.presetWidths = "20%, 25%, 33.333%, 50%, 100%";
    const { qtMock, workspaceMock } = init(config);
    const [kwinClient] = workspaceMock.createClientsWithWidths(300);
    kwinClient.minSize = new MockQmlSize(300, 0);
    const width = () => Math.round(kwinClient.getActualFrameGeometry().width);
    const width50 = Math.floor((tilingArea.width + gapH) * 0.5 - gapH);
    const width100 = tilingArea.width;

    // the narrow presets all clamp to the 300px minimum
    qtMock.fireShortcut("cycle-preset-widths");
    Assert.equal(width(), width50, { message: "the first preset wider than the minimum" });
    qtMock.fireShortcut("cycle-preset-widths");
    Assert.equal(width(), width100);
    qtMock.fireShortcut("cycle-preset-widths");
    Assert.equal(width(), width100, { message: "no loop back to the clamped presets" });

    qtMock.fireShortcut("cycle-preset-widths-reverse");
    Assert.equal(width(), width50);
    qtMock.fireShortcut("cycle-preset-widths-reverse");
    Assert.equal(width(), 300, { message: "the last clamped preset below 50%" });
    // the old cycle looked the clamped width up in the ordered list (always the first index), so previous jumped to 100%
    qtMock.fireShortcut("cycle-preset-widths-reverse");
    Assert.equal(width(), 300, { message: "no loop to the widest preset" });
    // and the next press must leave the clamped width instead of getting stuck on it
    qtMock.fireShortcut("cycle-preset-widths");
    Assert.equal(width(), width50);
});

tests.register("Preset Widths cycle forgets the index after another resize", 1, () => {
    const config = getDefaultConfig();
    config.presetWidths = "25%, 50%, 75%, 100%";
    const { qtMock, workspaceMock } = init(config);

    const [kwinClient] = workspaceMock.createClientsWithWidths(100);
    const widthOf = (ratio: number) => Math.floor((tilingArea.width + gapH) * ratio - gapH);
    qtMock.fireShortcut("cycle-preset-widths"); // 25%
    qtMock.fireShortcut("cycle-preset-widths"); // 50%
    qtMock.fireShortcut("column-width-fit-increase"); // 75%
    qtMock.fireShortcut("cycle-preset-widths");
    Assert.equal(Math.round(kwinClient.getActualFrameGeometry().width), widthOf(1));
});

tests.register("Increasing the width of a client that snaps to a cell grid", 1, () => {
    for (const centered of [false, true]) {
        const config = getDefaultConfig();
        config.presetWidths = "25%, 50%, 75%, 100%";
        config.scrollingCentered = centered;
        const { qtMock, workspaceMock } = init(config);

        const [kwinClient] = workspaceMock.createClientsWithWidths(100);
        const width = () => Math.round(kwinClient.getActualFrameGeometry().width);
        const seen: number[] = [];
        for (let i = 0; i < 4; i++) {
            qtMock.fireShortcut("column-width-fit-increase");
            seen.push(width());
            snapClientWidth(kwinClient, w => Math.floor(w / 10) * 10);
        }
        Assert.assert(seen[0] > 100 && seen[1] > seen[0] && seen[2] > seen[1] && seen[3] > seen[2],
            { message: `widths must keep growing, got ${seen.join(", ")} (centered: ${centered})` });
        for (let i = 0; i < 4; i++) {
            qtMock.fireShortcut("column-width-fit-decrease");
            seen.push(width());
            snapClientWidth(kwinClient, w => Math.floor(w / 10) * 10);
        }
        Assert.assert(seen[4] < seen[3] && seen[5] < seen[4] && seen[6] < seen[5],
            { message: `widths must keep shrinking, got ${seen.join(", ")} (centered: ${centered})` });
    }
});
