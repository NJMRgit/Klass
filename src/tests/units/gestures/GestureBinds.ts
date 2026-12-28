tests.register("GestureBinds: the default is niri's three gestures", 1, () => {
    const result = GestureBinds.parse(GestureBinds.DEFAULT);
    Assert.equal(result.errors.length, 0);
    Assert.equal(result.binds.length, 3);
    Assert.equal(result.binds[0].continuous, "view-scroll");
    Assert.equal(result.binds[0].fingers, 3);
    Assert.equal(result.binds[1].continuous, "desktop-switch");
    Assert.equal(result.binds[2].continuous, "overview");
    Assert.equal(result.binds[2].fingers, 4);
    Assert.equal(result.binds[2].trigger, "Vertical");
});

tests.register("GestureBinds: discrete binds, steps, modifiers, comments", 1, () => {
    const result = GestureBinds.parse("# my gestures\n4+SwipeLeft=column-move-left\nMeta+4+SwipeRight=focus-right@200;3+SwipeUp=overview\n5+SwipeHorizontal=desktop-next@once\n3+SwipeDown=desktop-3");
    Assert.equal(result.errors.length, 0);
    Assert.equal(result.binds.length, 5);
    Assert.equal(result.binds[0].continuous, null);
    Assert.equal(result.binds[0].step, 0);
    Assert.equal(result.binds[1].step, 200);
    Assert.equal(result.binds[1].modifiers.join("+"), "Meta");
    Assert.equal(result.binds[2].action, "overview"); // a direction toggles, it does not follow the fingers
    Assert.equal(result.binds[2].continuous, null);
    Assert.equal(result.binds[3].trigger, "Horizontal");
    Assert.equal(result.binds[3].continuous, null);
});

tests.register("GestureBinds: bad lines are reported and skipped", 1, () => {
    const result = GestureBinds.parse([
        "2+SwipeLeft=focus-left",
        "3+SwipeSideways=focus-left",
        "3+SwipeLeft=no-such-action",
        "3+SwipeLeft=view-scroll",
        "4+SwipeHorizontal=overview",
        "3+SwipeHorizontal=view-scroll@100",
        "Hyper+3+SwipeLeft=focus-left",
        "3+SwipeLeft=focus-left@0",
        "3+PinchSideways=focus-left",
        "no equals sign",
        "3+SwipeUp=focus-up",
        "3+SwipeUp=focus-down",
        "Meta+3+SwipeVertical=desktop-switch",
    ].join("\n"));
    Assert.equal(result.binds.length, 2);
    Assert.equal(result.errors.length, 11);
    Assert.equal(result.binds[0].action, "focus-up");
});

tests.register("GestureBinds: gestures that follow the fingers take modifiers too", 1, () => {
    const result = GestureBinds.parse("3+SwipeHorizontal=view-scroll\n3+SwipeVertical=desktop-switch\nMeta+4+SwipeVertical=overview\nMouseBack+3+SwipeHorizontal=view-scroll\n4+Swipe=window-drag");
    Assert.equal(result.errors.length, 0);
    Assert.equal(result.binds.length, 5);
    Assert.equal(result.binds[2].continuous, "overview");
    Assert.equal(result.binds[2].modifiers.join(), "Meta");
});

tests.register("GestureBinds: the old switches drop their default line", 1, () => {
    const binds = (scroll: boolean, desktop: boolean, overview: boolean, text = GestureBinds.DEFAULT) =>
        GestureBinds.parse(GestureBinds.migrate(text, scroll, desktop, overview)).binds.map(bind => bind.continuous);
    Assert.equal(binds(true, true, true).length, 3);
    Assert.equal(binds(false, true, true).join(), "desktop-switch,overview");
    Assert.equal(binds(true, false, true).join(), "view-scroll,overview");
    Assert.equal(binds(true, true, false).join(), "view-scroll,desktop-switch");
    Assert.equal(binds(false, false, false).length, 0);
    // a user's own lines stay, also the discrete ones
    Assert.equal(GestureBinds.parse(GestureBinds.migrate("4+SwipeLeft=focus-left\n4+SwipeVertical=overview", true, true, false)).binds.length, 1);
    Assert.equal(GestureBinds.migrate("4+SwipeUp=overview", true, true, false), "4+SwipeUp=overview");
});

tests.register("GestureBinds: handlers for the script", 1, () => {
    const handlers = GestureBinds.handlers(GestureBinds.parse(GestureBinds.DEFAULT).binds);
    Assert.equal(handlers.length, 6);
    Assert.equal(handlers.filter(handler => handler.k === "s").map(handler => handler.d).join(), "l,r");
    Assert.equal(handlers.filter(handler => handler.k === "o").every(handler => handler.f === 4), true);
});

tests.register("GestureBinds: pinch triggers", 1, () => {
    const result = GestureBinds.parse("4+PinchIn=window-close\nMeta+3+PinchOut=overview\n5+PinchIn=focus-left@50\n4+PinchIn=focus-right\n3+PinchIn=view-scroll\n2+PinchIn=window-close");
    Assert.equal(result.binds.length, 3);
    Assert.equal(result.binds[0].trigger, "PinchIn");
    Assert.equal(result.binds[0].action, "window-close");
    Assert.equal(result.binds[1].modifiers.join(), "Meta");
    Assert.equal(result.binds[2].step, 50);
    Assert.equal(result.errors.length, 3);
    // a pinch is never a continuous gesture, so the script has no handler for it
    Assert.equal(GestureBinds.handlers(result.binds).length, 0);
});

tests.register("GestureBinds: tiling actions exist and are not bound by default", 1, () => {
    const text = "4+SwipeLeft=window-tile-left\n4+SwipeRight=window-tile-right\n4+SwipeUp=window-tile-up\n4+SwipeDown=window-tile-down";
    const result = GestureBinds.parse(text);
    Assert.equal(result.errors.length, 0);
    Assert.equal(result.binds.length, 4);
    Assert.equal(GestureBinds.DEFAULT, "3+SwipeHorizontal=view-scroll\n3+SwipeVertical=desktop-switch\n4+SwipeVertical=overview");
    for (const binding of getKeyBindings({} as any, {} as any)) {
        if (binding.name.startsWith("window-tile-")) {
            Assert.equal(binding.defaultKeys === undefined || binding.defaultKeys.length === 0, true);
        }
    }
});

tests.register("GestureBinds: window-drag takes a swipe in any direction", 1, () => {
    const result = GestureBinds.parse([
        "4+Swipe=window-drag",
        "Meta+3+Swipe=window-drag",
        "5+SwipeLeft=window-drag",
        "5+Swipe=focus-left",
        "4+Swipe=window-drag",
        "4+Swipe=window-drag@100",
        "4+PinchIn=window-drag",
    ].join("\n"));
    Assert.equal(result.binds.length, 2);
    Assert.equal(result.binds[0].continuous, "window-drag");
    Assert.equal(result.binds[0].trigger, "");
    Assert.equal(result.binds[1].modifiers.join(), "Meta");
    Assert.equal(result.errors.length, 5);
    // every direction needs a handler so that KWin hands the swipe to the script
    Assert.equal(GestureBinds.handlers(result.binds).filter(handler => handler.k === "w").length, 8);
    Assert.equal(GestureBinds.parse("4+Swipe=window-drag\n4+SwipeLeft=window-consume-or-expel-left").errors.length, 0);
});

tests.register("GestureBinds: mouse buttons as modifiers", 1, () => {
    const result = GestureBinds.parse([
        "MouseBack+3+SwipeLeft=focus-left",
        "MouseForward+4+Swipe=window-drag",
        "Meta+MouseBack+3+SwipeUp=focus-window-up-or-bottom",
        "MouseMiddle+MouseRight+5+SwipeDown=focus-down@100",
        "MouseSide+3+SwipeRight=focus-right",
        "MouseBack+3+SwipeHorizontal=view-scroll",
    ].join("\n"));
    Assert.equal(result.binds.length, 5);
    Assert.equal(result.errors.length, 1);
    Assert.equal(result.binds[0].modifiers.join("+"), "MouseBack");
    Assert.equal(result.binds[1].continuous, "window-drag");
    Assert.equal(result.binds[1].modifiers.join("+"), "MouseForward");
    Assert.equal(result.binds[2].modifiers.join("+"), "Meta+MouseBack");
    // sorted: keyboard modifiers first, then the buttons, whatever order they were written in
    Assert.equal(result.binds[3].modifiers.join("+"), "MouseRight+MouseMiddle");
});

tests.register("GestureBinds: a modifier makes another bind, tabs switch by gesture", 1, () => {
    const result = GestureBinds.parse("Meta+3+SwipeUp=focus-window-up-or-bottom\nMeta+3+SwipeDown=focus-window-down-or-top\n3+SwipeVertical=desktop-switch\n3+SwipeUp=focus-up\nMouseBack+3+SwipeUp=focus-down");
    Assert.equal(result.errors.length, 0);
    Assert.equal(result.binds.length, 5);
});

tests.register("GestureBinds: internal actions cannot be bound and finger counts are normalized", 1, () => {
    const result = GestureBinds.parse([
        "4+SwipeLeft=window-drag-toggle-floating",
        "4+SwipeRight=pointer-shortcut",
        "4+SwipeUp=gesture-hint-clear",
        "4+SwipeDown=view-scroll-pointer",
        "3+SwipeLeft=focus-left",
        "03+SwipeLeft=window-close",
        "Meta+03+SwipeRight=focus-right@1000000000000000000000000000000000000000000000000000000",
        "Meta+3+SwipeRight=focus-right@1000000000000000000000000000000000000000000000000000000",
    ].join("\n"));
    const actions = result.binds.map(bind => bind.action);
    Assert.equal(result.binds.length, 1);
    Assert.equalArrays(actions, ["focus-left"]);
    Assert.equal(result.binds[0].fingers, 3);
    // the four internal actions, the duplicate 03+SwipeLeft line and the two overflowing steps
    Assert.equal(result.errors.length, 7, { message: result.errors.join("\n") });
    Assert.assert(result.errors.some(line => line.includes("bound twice")), { message: result.errors.join("\n") });
    Assert.assert(result.errors.some(line => line.includes("step after @")), { message: result.errors.join("\n") });
    for (const internal of ["window-drag-toggle-floating", "pointer-shortcut", "gesture-hint-clear", "view-scroll-pointer"]) {
        Assert.equal(GestureBinds.validActions().has(internal), false, { message: internal });
    }
});
