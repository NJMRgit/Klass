tests.register("Hotkey overlay shortcut toggles the overlay", 1, () => {
    const { qtMock } = init(getDefaultConfig());
    const registered = (kglobalaccel as MockKGlobalAccel).registered;
    Assert.equalArrays(registered.get("show-hotkey-overlay")!, parseKeys(["Meta+Shift+/"]));
    const before = getHotkeyOverlayToggledForTests();
    qtMock.fireShortcut("show-hotkey-overlay");
    Assert.equal(getHotkeyOverlayToggledForTests(), before + 1);
});

tests.register("Hotkey overlay reads the keys from kglobalaccel, as they are now", 1, () => {
    const { qtMock } = init(getDefaultConfig());
    const accel = kglobalaccel as MockKGlobalAccel;
    accel.otherActions.set("org.kde.konsole.desktop/_launch", [parseKeySequence("Ctrl+Alt+T")!]);
    accel.componentNames.set("org.kde.konsole.desktop", "Konsole");
    let model: HotkeyRow[] | null = null;
    const klass = new Klass(getDefaultConfig());
    // a key changed in Plasma's Shortcuts settings
    accel.registered.set("window-close", [parseKeySequence("Meta+X")!]);
    klass.hotkeyOverlayModel(result => { model = result; });
    klass.destroy();
    Assert.assert(model !== null);
    const rows = model!;
    Assert.equal(JSON.stringify(rows.find(row => row.id === "window-close")!.keys), JSON.stringify(["Meta", "X"]));
    Assert.equal(JSON.stringify(rows.find(row => row.id === "focus-left")!.keys), JSON.stringify(["Meta", "H"]));
    qtMock.fireShortcut("show-hotkey-overlay");
});

tests.register("Hotkey overlay is not tiled", 1, () => {
    const { workspaceMock, world } = init(getDefaultConfig());
    workspaceMock.createClients(1);
    const overlay = new MockKwinClient(new MockQmlRect(100, 100, 600, 400));
    overlay.caption = "klass-hotkeys";
    workspaceMock.createWindows(overlay);
    world.do((clientManager) => {
        Assert.notTiledClient(clientManager, overlay);
    });
});
