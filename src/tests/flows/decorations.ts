tests.register("Decorations: settings, tab indicator geometry, window overrides", 10, () => {
    // defaults are niri's
    const config = getDefaultConfig();
    Assert.equal(config.shadowEnabled, false);
    Assert.equal(config.shadowOffsetX, 0);
    Assert.equal(config.shadowOffsetY, 5);
    Assert.equal(config.shadowSoftness, 30);
    Assert.equal(config.shadowSpread, 5);
    Assert.equal(config.shadowColor, "#00000077");
    Assert.equal(config.focusRingUrgentColor, "#9b0000");
    Assert.equal(config.insertHintColor, "#7fc8ff80");
    Assert.equal(config.fullscreenBackdropColor, "#000000");
    Assert.equal(config.tabIndicatorGapsBetweenTabs, 0);
    Assert.equal(config.tabIndicatorPlaceWithinColumn, false);

    // niri's tab_rects: three tabs left of a column, default settings; the 0.5 length of a 800 px column is 400 px, of which
    // niri's px_per_tab keeps 398 (it counts a 1 px gap between tabs it then does not have)
    const rects = Column.tabRects(config, 3, 100, 50, 400, 800);
    Assert.equal(rects.length, 3);
    Assert.equal(rects[0].x, 100 - 5 - 4);
    Assert.equal(rects[0].width, 4);
    Assert.equal(rects[0].y, 50 + 201);
    Assert.equal(rects.map(r => r.height).join(","), "133,133,132");
    Assert.equal(rects[1].y, rects[0].y + rects[0].height);
    // tabs on the right, gaps between the tabs
    const spaced = Object.assign({}, config, { tabIndicatorPosition: "right", tabIndicatorGapsBetweenTabs: 6, tabIndicatorLength: 1 });
    const right = Column.tabRects(spaced, 2, 0, 0, 400, 800);
    Assert.equal(right[0].x, 405);
    Assert.equal(right[1].y - (right[0].y + right[0].height), 6);
    Assert.equal(right[0].y, 0);
    // top: the strip runs along the top edge; a negative gap puts it over the window
    const top = Column.tabRects(Object.assign({}, config, { tabIndicatorPosition: "top", tabIndicatorGap: -2, tabIndicatorLength: 2 }), 2, 0, 0, 400, 800);
    Assert.equal(top[0].y, 2 - 4);
    Assert.equal(top[0].x, -200); // length 2 is twice the side, centred
    Assert.equal(top[1].x + top[1].width, 599); // niri: 2 x 399.5 px of the 800 px (it counts a 1 px gap between tabs it then does not have)

    // a window that asks for attention is told to the effect, and the global look as JSON
    setRingConfig(config);
    const json = JSON.parse(lastDecorationsConfigJson);
    Assert.equal(json.shadowSoftness, 30);
    Assert.equal(json.focusRingActiveColor, "#7fc8ff");
    Assert.equal(json.tabIndicatorGapsBetweenTabs, 0);
    Assert.equal(json.niriConfig, undefined);
    Assert.equal(json.insertHintEnabled, true);
    // the effects read the held focus/edge-scroll key and focus-follows-mouse from here too
    setRingConfig(Object.assign({}, config, { focusFollowsMouse: true, focusFollowsMouseModifier: "Meta", insertHintEnabled: false }));
    const focusJson = JSON.parse(lastDecorationsConfigJson);
    Assert.equal(focusJson.focusFollowsMouse, true);
    Assert.equal(focusJson.focusFollowsMouseModifier, "Meta");
    Assert.equal(focusJson.insertHintEnabled, false);
    setRingConfig(config);

    const { workspaceMock } = init(getDefaultConfig());
    const [a] = workspaceMock.createClients(1);
    a.demandsAttention = true;
    Assert.equal(lastUrgentWindowsJson, JSON.stringify([String(a.internalId)]));
    a.demandsAttention = false;
    Assert.equal(lastUrgentWindowsJson, "[]");

    // per-window overrides are handed to the effect as they come, and are gone with the window
    setWindowDecorations("{x}", { shadow: { enabled: true, softness: 10 }, cornerRadius: 3 });
    Assert.equal(JSON.parse(lastWindowDecorationsJson)["{x}"].shadow.softness, 10);
    setWindowDecorations("{x}", null);
    Assert.equal(lastWindowDecorationsJson, "{}");
});

tests.register("Decorations: tab indicator placed within the column", 10, () => {
    for (const position of ["left", "right", "top", "bottom"]) {
        const config = getDefaultConfig();
        config.tabIndicatorPlaceWithinColumn = true;
        config.tabIndicatorPosition = position;
        const { qtMock, workspaceMock } = init(config);
        const [a, b] = workspaceMock.createClients(2);
        workspaceMock.activeWindow = b;
        qtMock.fireShortcut("window-move-left");
        qtMock.fireShortcut("column-toggle-tabbed");
        const frame = a.getActualFrameGeometry();
        // the tab indicator (width 4, gap 5) takes 9 px from the column
        const extra = 9;
        const full = tilingArea.width - 0; // one column of both windows, as wide as it was
        const before = b.getActualFrameGeometry();
        Assert.equalRects(frame, before);
        if (position === "left" || position === "right") {
            Assert.equal(tilingArea.height, frame.height);
            Assert.equal(frame.width + extra <= full, true);
        } else {
            Assert.equal(frame.height, tilingArea.height - extra);
        }
        // not tabbed again: the windows have the whole column
        qtMock.fireShortcut("column-toggle-tabbed");
        const stacked = a.getActualFrameGeometry();
        Assert.equal(stacked.width >= frame.width, true);
    }

    // within the column is off by default: the tabs are beside the windows, the windows keep the whole area
    const config = getDefaultConfig();
    const { qtMock, workspaceMock } = init(config);
    const [a, b] = workspaceMock.createClients(2);
    workspaceMock.activeWindow = b;
    qtMock.fireShortcut("window-move-left");
    qtMock.fireShortcut("column-toggle-tabbed");
    Assert.equal(a.getActualFrameGeometry().height, tilingArea.height);
    // hide-when-single-tab: no room taken from a single tab
    const single = getDefaultConfig();
    single.tabIndicatorPlaceWithinColumn = true;
    single.tabIndicatorHideWhenSingleTab = true;
    const mock = init(single);
    const [lone] = mock.workspaceMock.createClients(1);
    mock.qtMock.fireShortcut("column-toggle-tabbed");
    Assert.equal(lone.getActualFrameGeometry().height, tilingArea.height);
});

tests.register("Decorations: tab bar style", 10, () => {
    const defaults = getDefaultConfig();
    Assert.equal(defaults.tabIndicatorStyle, "indicator");
    Assert.equal(defaults.tabIndicatorBarHeight, 28);

    // the bar sits on top inside the column, whatever the indicator's own position, length and placement say
    const config = getDefaultConfig();
    config.tabIndicatorStyle = "tabs";
    config.tabIndicatorPosition = "left";
    config.tabIndicatorLength = 0.3;
    config.cornerRadius = 12;
    const { qtMock, workspaceMock } = init(config);
    const [a, b] = workspaceMock.createClients(2);
    workspaceMock.activeWindow = b;
    qtMock.fireShortcut("window-move-left");
    qtMock.fireShortcut("column-toggle-tabbed");
    const frame = a.getActualFrameGeometry();
    // the bar (28 px) and its gap (5 px) come off the top of the column, the windows keep the column's width
    Assert.equal(frame.y, tilingArea.y + 33);
    Assert.equal(frame.height, tilingArea.height - 33);
    Assert.equalRects(b.getActualFrameGeometry(), frame);
    // two tabs across the width of the column (less niri's 1 px, see above), in the space above the windows
    const tabs = Column.tabRects(resolveTabIndicator(config), 2, frame.x, frame.y, frame.width, frame.height);
    Assert.equal(Math.abs(tabs[0].x - frame.x) <= 1, true);
    Assert.equal(Math.abs(tabs[1].x + tabs[1].width - (frame.x + frame.width)) <= 1, true);
    Assert.equal(tabs[0].y, tilingArea.y);
    Assert.equal(tabs[0].height, 28);
    // the effect gets the style and the bar height with the other tab indicator settings
    setRingConfig(config);
    const json = JSON.parse(lastDecorationsConfigJson);
    Assert.equal(json.tabIndicatorStyle, "tabs");
    Assert.equal(json.tabIndicatorPosition, "top");
    Assert.equal(json.tabIndicatorWidth, 28);
    // the bar is rounded like the windows unless it has a radius of its own
    Assert.equal(json.tabIndicatorCornerRadius, 12);
    Assert.equal(resolveTabIndicator(Object.assign({}, config, { tabIndicatorCornerRadius: 3 })).tabIndicatorCornerRadius, 3);
    // the indicator style keeps its own settings
    Assert.equal(resolveTabIndicator(defaults), defaults);
    // a desktop or output layout can't switch the style: the effect paints with the global one
    Assert.equal(LayoutProfiles.KEYS.test("tabIndicatorStyle"), false);
    Assert.equal(LayoutProfiles.KEYS.test("tabIndicatorBarHeight"), false);
    Assert.equal(LayoutProfiles.KEYS.test("tabIndicatorGap"), true);

    // hide-when-single-tab: a single tab takes no room
    const single = getDefaultConfig();
    single.tabIndicatorStyle = "tabs";
    single.tabIndicatorHideWhenSingleTab = true;
    const mock = init(single);
    const [lone] = mock.workspaceMock.createClients(1);
    mock.qtMock.fireShortcut("column-toggle-tabbed");
    Assert.equal(lone.getActualFrameGeometry().height, tilingArea.height);
});

tests.register("Decorations: attached tab bar style", 10, () => {
    // the bar sits right on the windows: no gap to them and none between the tabs, whatever those settings say
    const config = getDefaultConfig();
    config.tabIndicatorStyle = "attached";
    config.tabIndicatorGap = 9;
    config.tabIndicatorGapsBetweenTabs = 6;
    config.cornerRadius = 12;
    const { qtMock, workspaceMock } = init(config);
    const [a, b, c] = workspaceMock.createClients(3);
    workspaceMock.activeWindow = b;
    qtMock.fireShortcut("window-move-left");
    workspaceMock.activeWindow = c;
    qtMock.fireShortcut("window-move-left");
    qtMock.fireShortcut("column-toggle-tabbed");
    const frame = a.getActualFrameGeometry();
    Assert.equal(frame.y, tilingArea.y + 28);
    Assert.equal(frame.height, tilingArea.height - 28);
    Assert.equalRects(c.getActualFrameGeometry(), frame);
    // the tabs touch each other and fill the strip between the column's top and the windows
    const resolved = resolveTabIndicator(config);
    const tabs = Column.tabRects(resolved, 3, frame.x, frame.y, frame.width, frame.height);
    Assert.equal(tabs[1].x, tabs[0].x + tabs[0].width);
    Assert.equal(tabs[2].x, tabs[1].x + tabs[1].width);
    Assert.equal(tabs[0].height, 28);
    Assert.equal(frame.y - (tabs[0].y + tabs[0].height) <= 1, true);
    // the effect draws the ring around bar and window from the style, the bar height and the radius
    setRingConfig(config);
    const json = JSON.parse(lastDecorationsConfigJson);
    Assert.equal(json.tabIndicatorStyle, "attached");
    Assert.equal(json.tabIndicatorWidth, 28);
    Assert.equal(json.tabIndicatorGap, 0);
    Assert.equal(json.tabIndicatorGapsBetweenTabs, 0);
    Assert.equal(json.tabIndicatorCornerRadius, 12);
    // the separate tiles keep their gaps
    const tiles = resolveTabIndicator(Object.assign({}, config, { tabIndicatorStyle: "tabs" }));
    Assert.equal(tiles.tabIndicatorGap, 9);
    Assert.equal(tiles.tabIndicatorGapsBetweenTabs, 6);
});

tests.register("Decorations: tab bar on the left", 10, () => {
    Assert.equal(getDefaultConfig().tabIndicatorBarPosition, "top");
    const tabbed = (config: Config) => {
        const { qtMock, workspaceMock } = init(config);
        const [a, b] = workspaceMock.createClients(2);
        workspaceMock.activeWindow = b;
        qtMock.fireShortcut("window-move-left");
        qtMock.fireShortcut("column-toggle-tabbed");
        return [a.getActualFrameGeometry(), b.getActualFrameGeometry()];
    };
    for (const style of ["tabs", "attached"]) {
        const config = getDefaultConfig();
        config.tabIndicatorStyle = style;
        config.tabIndicatorBarHeight = 30;
        const [onTop] = tabbed(config);
        config.tabIndicatorBarPosition = "left";
        const [frame, other] = tabbed(config);
        // the bar and its gap (none when attached) come off the column's left side, the windows keep its height
        const extra = style === "attached" ? 30 : 35;
        Assert.equal(frame.x, onTop.x + extra);
        Assert.equal(frame.width, onTop.width - extra);
        Assert.equal(frame.y, tilingArea.y);
        Assert.equal(frame.height, tilingArea.height);
        Assert.equalRects(other, frame);
        // the tabs share the column's height, left of the windows
        const tabs = Column.tabRects(resolveTabIndicator(config), 2, frame.x, frame.y, frame.width, frame.height);
        Assert.equal(tabs[0].width, 30);
        Assert.equal(tabs[0].x + tabs[0].width <= frame.x, true);
        Assert.equal(tabs[1].y > tabs[0].y, true);
        Assert.equal(Math.abs(tabs[1].y + tabs[1].height - (frame.y + frame.height)) <= 1, true);
        setRingConfig(config);
        Assert.equal(JSON.parse(lastDecorationsConfigJson).tabIndicatorPosition, "left");
    }
    // a global choice: desktop and output layouts can't move the bar
    Assert.equal(LayoutProfiles.KEYS.test("tabIndicatorBarPosition"), false);

    // the title colours go to the effect, which parses them like its other colours
    const titled = getDefaultConfig();
    titled.tabIndicatorStyle = "tabs";
    titled.tabIndicatorTitleActiveColor = "#112233";
    init(titled);
    setRingConfig(titled);
    Assert.equal(JSON.parse(lastDecorationsConfigJson).tabIndicatorTitleActiveColor, "#112233");
    Assert.equal(getDefaultConfig().tabIndicatorTitleInactiveColor, "");
    Assert.equal(LayoutProfiles.KEYS.test("tabIndicatorTitleActiveColor"), false);

    // the bar's colour set goes to the effect, which reads it from the colour scheme
    Assert.equal(getDefaultConfig().tabIndicatorBarColors, "window");
    titled.tabIndicatorStyle = "attached";
    titled.tabIndicatorBarColors = "header";
    init(titled);
    setRingConfig(titled);
    Assert.equal(JSON.parse(lastDecorationsConfigJson).tabIndicatorBarColors, "header");
    Assert.equal(LayoutProfiles.KEYS.test("tabIndicatorBarColors"), false);
});

tests.register("Decorations: niri config import", 5, () => {
    const result = NiriImport.parse(`
        layout {
            focus-ring {
                active-gradient from="#80c8ff" to="#bbddff" angle=45 relative-to="workspace-view" in="oklch longer hue"
                inactive-color "rgba(80, 80, 80, 0.5)"
                urgent-color "#ff0000"
            }
            border { on; urgent-gradient from="red" to="blue" }
            shadow { on; offset x=2 y=-3; softness 20; spread 7; draw-behind-window true; color "#0007"; inactive-color "#00000040" }
            insert-hint { color "#ff000080"; gradient from="#f00" to="#00f" angle=90 }
            tab-indicator {
                place-within-column
                gaps-between-tabs 3
                corner-radius 2
                active-color "#00ff00"
                urgent-gradient from="#ff0000" to="#0000ff"
            }
            fullscreen-backdrop-color "transparent"
            background-color "#112233"
        }
    `);
    const s = result.settings;
    Assert.equal(s["focusRingActiveColor"], undefined);
    Assert.equal(s["focusRingActiveGradient"], "from=#80c8ff to=#bbddff angle=45 relative-to=workspace-view in=oklch longer hue");
    Assert.equal(s["focusRingInactiveColor"], "#50505080");
    Assert.equal(s["focusRingUrgentColor"], "#ff0000");
    Assert.equal(s["borderEnabled"], true);
    Assert.equal(s["borderUrgentGradient"], "from=#ff0000 to=#0000ff");
    Assert.equal(s["shadowEnabled"], true);
    Assert.equal(s["shadowOffsetX"], 2);
    Assert.equal(s["shadowOffsetY"], -3);
    Assert.equal(s["shadowSoftness"], 20);
    Assert.equal(s["shadowSpread"], 7);
    Assert.equal(s["shadowDrawBehindWindow"], true);
    Assert.equal(s["shadowColor"], "#00000077");
    Assert.equal(s["shadowInactiveColor"], "#00000040");
    Assert.equal(s["insertHintColor"], "#ff000080");
    Assert.equal(s["insertHintGradient"], "from=#ff0000 to=#0000ff angle=90");
    Assert.equal(s["tabIndicatorPlaceWithinColumn"], true);
    Assert.equal(s["tabIndicatorGapsBetweenTabs"], 3);
    Assert.equal(s["tabIndicatorCornerRadius"], 2);
    Assert.equal(s["tabIndicatorActiveColor"], "#00ff00");
    Assert.equal(s["tabIndicatorUrgentGradient"], "from=#ff0000 to=#0000ff");
    Assert.equal(s["fullscreenBackdropColor"], "#00000000");
    Assert.equal(s["backgroundColor"], "#112233");
    Assert.equal(result.skipped.length, 0);
    Assert.equal(NiriImport.parseColor("#abc"), "#aabbcc");
    Assert.equal(NiriImport.parseColor("#aabbccff"), "#aabbcc");
    Assert.equal(NiriImport.parseColor("rgb(255, 0, 0)"), "#ff0000");
    Assert.equal(NiriImport.parseColor("hsl(0, 100%, 50%)"), "#ff0000");
});

tests.register("Decorations: Plasma accent color options", 10, () => {
    // off by default: the plain colours are sent as before
    const config = getDefaultConfig();
    Assert.equal(config.focusRingUseAccent, false);
    Assert.equal(config.borderUseAccent, false);
    Assert.equal(config.insertHintUseAccent, false);
    setRingConfig(config);
    let json = JSON.parse(lastDecorationsConfigJson);
    Assert.equal(json.focusRingUseAccent, false);
    Assert.equal(json.focusRingActiveColor, "#7fc8ff");
    Assert.equal(json.insertHintUseAccent, false);

    // on: the flag goes to the effect, which reads the accent itself; the saved colour and gradient stay as they are
    setRingConfig(Object.assign({}, config, { focusRingUseAccent: true, borderUseAccent: true, borderActiveGradient: "from=#000000 to=#ffffff", insertHintUseAccent: true }));
    json = JSON.parse(lastDecorationsConfigJson);
    Assert.equal(json.insertHintUseAccent, true);
    Assert.equal(json.insertHintColor, "#7fc8ff80");
    Assert.equal(json.focusRingUseAccent, true);
    Assert.equal(json.borderUseAccent, true);
    Assert.equal(json.focusRingActiveColor, "#7fc8ff");
    Assert.equal(json.borderActiveGradient, "from=#000000 to=#ffffff");

    // a window rule keeps its own colour; the accent flag of a rule is passed on as it is
    setWindowDecorations("{y}", { focusRing: { useAccent: true }, border: { activeColor: "#112233" } });
    const rule = JSON.parse(lastWindowDecorationsJson)["{y}"];
    Assert.equal(rule.focusRing.useAccent, true);
    Assert.equal(rule.border.activeColor, "#112233");
    setWindowDecorations("{y}", null);
});

tests.register("Overview: rounded desktops option", 1, () => {
    // square like niri by default; the radius goes to the overview effect with the rest of its look
    const config = getDefaultConfig();
    Assert.equal(getConfigDef().find(entry => entry.name === "overviewDesktopCornerRadius")!.default, 0);
    setRingConfig(Object.assign({}, config, { overviewDesktopCornerRadius: 24 }));
    Assert.equal(JSON.parse(lastDecorationsConfigJson).overviewDesktopCornerRadius, 24);
    setRingConfig(config);
});

tests.register("Overview: window icons and titles options", 1, () => {
    // both off by default; both go to the overview effect with the rest of its look
    const config = getDefaultConfig();
    const defaults = (name: string) => getConfigDef().find(entry => entry.name === name)!.default;
    Assert.equal(defaults("overviewWindowIcons"), false);
    Assert.equal(defaults("overviewWindowTitles"), "off");
    setRingConfig(Object.assign({}, config, { overviewWindowIcons: true, overviewWindowTitles: "always" }));
    const json = JSON.parse(lastDecorationsConfigJson);
    Assert.equal(json.overviewWindowIcons, true);
    Assert.equal(json.overviewWindowTitles, "always");
    setRingConfig(config);
});

tests.register("Overview: desktop minimap option", 1, () => {
    // off by default; it goes to the overview effect with the rest of its look
    const config = getDefaultConfig();
    Assert.equal(getConfigDef().find(entry => entry.name === "overviewMinimap")!.default, false);
    setRingConfig(Object.assign({}, config, { overviewMinimap: true }));
    Assert.equal(JSON.parse(lastDecorationsConfigJson).overviewMinimap, true);
    setRingConfig(config);
});
