{
    const meta = 0x10000000;
    const shift = 0x02000000;
    const key = (text: string) => parseKeySequence(text)!;
    // kglobalaccel's KGlobalShortcutInfo as the bridge hands it over
    const info = (component: string, componentFriendly: string, action: string, friendly: string, keys: number[]) =>
        [action, friendly, component, componentFriendly, "default", "Default Context", keys, []];

    tests.register("Hotkey overlay: key names", 1, () => {
        Assert.equalArrays(HotkeyOverlay.keyParts(meta | shift | 0x48), ["Meta", "Shift", "H"]);
        Assert.equalArrays(HotkeyOverlay.keyParts(key("Meta+Ctrl+Left")), ["Meta", "Ctrl", "Left"]);
        Assert.equalArrays(HotkeyOverlay.keyParts(key("Alt+F4")), ["Alt", "F4"]);
        Assert.equalArrays(HotkeyOverlay.keyParts(key("Print")), ["Print"]);
        Assert.equalArrays(HotkeyOverlay.keyParts(key("Meta+Space")), ["Meta", "Space"]);
        Assert.equalArrays(HotkeyOverlay.keyParts(key("Meta+/")), ["Meta", "/"]);
        Assert.equalArrays(HotkeyOverlay.keyParts(0x01000072), ["Volume Up"]);
        Assert.equalArrays(HotkeyOverlay.keyParts(0x010000b2), ["Brightness Up"]);
    });

    tests.register("Hotkey overlay: a key Klass registers in two spellings shows once", 1, () => {
        // Meta+Shift+/ and the Meta+? KWin sends for it on a US layout (shiftedSymbolVariant)
        const keys = parseKeys(["Meta+Shift+/"]);
        Assert.equal(keys.length, 2);
        Assert.equal(JSON.stringify(HotkeyOverlay.displayKeys(keys)), JSON.stringify([["Meta", "Shift", "/"]]));
        Assert.equal(JSON.stringify(HotkeyOverlay.displayKeys([key("Meta+Q"), key("Alt+F4"), key("Meta+Q")])),
            JSON.stringify([["Meta", "Q"], ["Alt", "F4"]]));
    });

    tests.register("Hotkey overlay: every default action is one of Klass's, in niri's order", 1, () => {
        const empty: any = {};
        const names = new Set(getShortcuts(empty, empty).map(shortcut => shortcut.name));
        const rows = HotkeyOverlay.buildModel([], [], false, "");
        Assert.assert(rows.length >= 15, { message: "about niri's list: " + rows.length });
        for (const row of rows) {
            Assert.assert(names.has(row.id), { message: "unknown action " + row.id });
            Assert.equal(row.keys.length, 0);
        }
        Assert.equal(rows[0].id, "show-hotkey-overlay");
        Assert.equal(rows[0].title, "Show Important Hotkeys");
        Assert.equal(rows[1].title, "Close Focused Window");
    });

    tests.register("Hotkey overlay: rows", 1, () => {
        const klass = [
            info("klass", "Klass", "focus-left", "Focus: column left", [key("Meta+H"), key("Meta+Left")]),
            info("klass", "Klass", "window-close", "Window: close", [key("Meta+Q")]),
            info("klass", "Klass", "column-toggle-tabbed", "Column: toggle tabbed", [key("Meta+W")]),
            info("klass", "Klass", "show-hotkey-overlay", "Klass: Show hotkey overlay", parseKeys(["Meta+Shift+/"])),
        ];
        const others = [
            [info("kwin", "KWin", "Window Close", "Close Window", [key("Alt+F4")])],
            [
                info("org.kde.konsole.desktop", "Konsole", "_launch", "Launch Konsole", [key("Ctrl+Alt+T")]),
                info("org.kde.konsole.desktop", "Konsole", "NewTab", "Open a New Tab", [key("Meta+T")]),
            ],
            [info("org.kde.dolphin.desktop", "Dolphin", "_launch", "Launch Dolphin", [key("Meta+E")])],
            [info("org.kde.kate.desktop", "Kate", "_launch", "Launch Kate", [])],
            [info("klass-mode.desktop", "Switch Klass / Plasma", "_launch", "Switch Klass / Plasma", [key("Meta+Ctrl+Shift+K")])],
        ];
        const rows = HotkeyOverlay.buildModel(klass, others, false, "");
        const byId = (id: string) => rows.find(row => row.id === id)!;
        // one key per action: the first
        Assert.equalArrays(byId("focus-left").keys, ["Meta", "H"]);
        Assert.equalArrays(byId("show-hotkey-overlay").keys, ["Meta", "Shift", "/"]);
        Assert.equal(byId("focus-left").klass, true);
        // programs started with a Meta key, after niri's list, as "Spawn <name>"; not the capture modes, not the mode switch
        Assert.equal(rows[rows.length - 1].title, "Spawn Dolphin");
        Assert.equal(rows[rows.length - 1].component, "org.kde.dolphin.desktop");
        Assert.equal(rows[rows.length - 1].klass, false);
        Assert.equal(rows.some(row => row.title === "Spawn Konsole" || row.title.includes("Plasma") || row.title === "Spawn Kate"), false);
        // actions that are not in niri's list are not there until they get a title
        Assert.equal(rows.some(row => row.id === "column-toggle-tabbed"), false);

        // hotkey-overlay-title: a title adds and renames, null hides, true adds with the own title
        const custom = HotkeyOverlay.buildModel(klass, others, false, JSON.stringify({
            "column-toggle-tabbed": "Tabs", "window-close": "Close it", "focus-left": null,
            "org.kde.konsole.desktop": "Terminal", "org.kde.dolphin.desktop": null, "klass-mode.desktop": true,
        }));
        Assert.equal(custom.some(row => row.id === "focus-left"), false);
        Assert.equal(custom.find(row => row.id === "window-close")!.title, "Close it");
        Assert.equal(custom.find(row => row.id === "column-toggle-tabbed")!.title, "Tabs");
        const titles = custom.map(row => row.title);
        Assert.assert(titles.indexOf("Tabs") > titles.indexOf("Open the Overview"), { message: "after the defaults" });
        Assert.equal(titles.includes("Terminal"), true);
        Assert.equal(titles.includes("Spawn Dolphin"), false);
        Assert.equal(titles.includes("Spawn Switch Klass / Plasma"), true);
        // broken JSON is ignored
        Assert.equal(HotkeyOverlay.buildModel(klass, others, false, "{nope").length, rows.length);

        // hide-not-bound
        const bound = HotkeyOverlay.buildModel(klass, others, true, "");
        Assert.equal(bound.length, 3 + 1);
        Assert.assert(bound.every(row => row.keys.length > 0));
    });

    tests.register("Hotkey overlay: D-Bus replies as QML hands them over", 1, () => {
        const listLike = (...items: any[]) => {
            const result: any = { length: items.length };
            items.forEach((item, i) => { result[i] = item; });
            return result;
        };
        const reply = listLike(listLike({ value: "_launch" }, { value: "Konsole" }, listLike({ value: 201326676 })), listLike());
        Assert.equal(JSON.stringify(HotkeyOverlay.plainValue(reply)), JSON.stringify([["_launch", "Konsole", [201326676]], []]));
        Assert.equal(HotkeyOverlay.plainValue({ value: { value: "/component/klass" } }), "/component/klass");
        Assert.equal(HotkeyOverlay.plainValue("x"), "x");
    });

    tests.register("Hotkey overlay: filter", 1, () => {
        const row = (id: string, title: string, keys: string[]) => ({ id: id, title: title, keys: keys, klass: true, component: "klass" });
        const rows = [
            row("focus-left", "Focus Column to the Left", ["Meta", "H"]),
            row("focus-right", "Focus Column to the Right", []),
            row("konsole", "Spawn Konsole", ["Ctrl", "Alt", "T"]),
        ];
        const titles = (query: string) => HotkeyOverlay.filter(rows, query).map(r => r.title);
        Assert.equal(HotkeyOverlay.filter(rows, "  ").length, 3);
        Assert.equalArrays(titles("left"), ["Focus Column to the Left"]);
        Assert.equalArrays(titles("FOCUS right"), ["Focus Column to the Right"]);
        Assert.equalArrays(titles("meta+h"), ["Focus Column to the Left"]);
        Assert.equalArrays(titles("ctrl t"), ["Spawn Konsole"]);
        Assert.equalArrays(titles("nothing like it"), []);
    });

    tests.register("Hotkey overlay: a search looks through every Klass action with a key", 1, () => {
        const klass = [
            info("klass", "Klass", "window-consume-or-expel-left", "Move: consume or expel window left", [key("Meta+,")]),
            info("klass", "Klass", "window-consume-into-column", "Move: consume window into column", [key("Meta+Alt+,")]),
            info("klass", "Klass", "column-toggle-tabbed", "Column: toggle tabbed", []),
            info("klass", "Klass", "view-scroll-pointer", "Klass internal: pointer drag of the view (don't bind)", [key("Meta+F9")]),
        ];
        const shown = HotkeyOverlay.buildModel(klass, [], true, "");
        Assert.equal(shown.length, 1);
        const all = HotkeyOverlay.buildAll(klass, shown);
        Assert.equalArrays(all.map(row => row.id), ["window-consume-or-expel-left", "window-consume-into-column"]);
        Assert.equalArrays(HotkeyOverlay.filter(shown, "cons").map(row => row.id), ["window-consume-or-expel-left"]);
        Assert.equal(HotkeyOverlay.filter(all, "cons").length, 2);
        Assert.equal(all[1].title, "Consume Window into Column");
        Assert.equal(HotkeyOverlay.overlayTitle("Width: next preset"), "Next Preset");
        Assert.equal(HotkeyOverlay.overlayTitle("Move column to named desktop 3 (niri's x)"), "Move Column to Named Desktop 3");
        Assert.equal(HotkeyOverlay.filter(all, "meta alt").length, 1);
    });

    tests.register("Hotkey overlay: columns", 1, () => {
        const rows = Array.from({ length: 7 }, (_, i) => ({ id: "a" + i, title: "a" + i, keys: [], klass: true, component: "klass" }));
        Assert.equalArrays(HotkeyOverlay.columns(rows, 2).map(column => column.length), [4, 3]);
        Assert.equal(HotkeyOverlay.columns(rows, 1).length, 1);
        Assert.equal(HotkeyOverlay.columns([], 3).length, 0);
    });

    tests.register("Hotkey overlay: shown at startup the first time, then as the setting says", 1, () => {
        Assert.equal(HotkeyOverlay.showNow(true, false), true); // the very first start
        Assert.equal(HotkeyOverlay.showNow(true, true), false);
        Assert.equal(HotkeyOverlay.showNow(false, true), true); // niri's default: every start
    });

    tests.register("Hotkey overlay: niri import", 1, () => {
        const skip = NiriImport.parse("hotkey-overlay { skip-at-startup; hide-not-bound; }\nbinds { Mod+Shift+Slash { show-hotkey-overlay; } }");
        Assert.equal(skip.settings["hotkeyOverlaySkipAtStartup"], true);
        Assert.equal(skip.settings["hotkeyOverlayHideNotBound"], true);
        Assert.equalArrays(skip.shortcutKeys["show-hotkey-overlay"], ["Meta+Shift+/"]);
        Assert.assert(!skip.skipped.some(line => line.includes("hotkey")), { message: skip.skipped.join("\n") });
        // niri shows it at every start unless skip-at-startup is there
        const shown = NiriImport.parse("hotkey-overlay { }");
        Assert.equal(shown.settings["hotkeyOverlaySkipAtStartup"], false);
        Assert.equal(shown.settings["hotkeyOverlayHideNotBound"], false);
        Assert.equal(NiriImport.parse("layout { gaps 4; }").settings["hotkeyOverlaySkipAtStartup"], undefined);
    });

    tests.register("Hotkey overlay: niri's hotkey-overlay-title", 1, () => {
        const result = NiriImport.parse(`binds {
            Mod+Q hotkey-overlay-title="Bye" { close-window; }
            Mod+H hotkey-overlay-title=null { focus-column-left; }
            Mod+Left { focus-column-left; }
            Mod+T hotkey-overlay-title=null { toggle-column-tabbed-display; }
            Alt+T hotkey-overlay-title="Tabs" { toggle-column-tabbed-display; }
        }`);
        Assert.equal(result.settings["hotkeyOverlayEntries"], JSON.stringify({ "window-close": "Bye", "focus-left": null, "column-toggle-tabbed": "Tabs" }));
        Assert.equal(NiriImport.parse("binds { Mod+Q { close-window; } }").settings["hotkeyOverlayEntries"], undefined);
    });

    tests.register("Hotkey overlay: collect finishes after a timeout and never calls done twice", 1, () => {
        init(getDefaultConfig());
        const originalCall = kglobalaccel.call;
        const pending: ((value: any) => void)[] = [];
        kglobalaccel.call = ((path: any, iface: any, member: any, types: any, args: any, resolve: any) => {
            pending.push(resolve); // never answers until the test resolves it
        }) as any;
        MockQmlTimer.deferred = true;
        let doneCount = 0;
        let rowsResult: any[] | null = null;
        try {
            HotkeyOverlay.collect(false, "", (rows) => {
                doneCount++;
                rowsResult = rows;
            });
            Assert.equal(doneCount, 0);
            MockQmlTimer.flush(); // the collect timeout fires
            Assert.equal(doneCount, 1);
            Assert.assert(Array.isArray(rowsResult), { message: "done gets a row list" });
            // late replies after the timeout are ignored
            for (const resolve of pending) {
                resolve(["/component/klass"]);
                resolve(undefined);
            }
            Assert.equal(doneCount, 1);
        } finally {
            kglobalaccel.call = originalCall;
            MockQmlTimer.deferred = false;
        }
    });

    tests.register("Hotkey overlay: collect survives allComponents and component failures", 1, () => {
        init(getDefaultConfig());
        const originalCall = kglobalaccel.call;
        let doneCount = 0;
        try {
            kglobalaccel.failing.add("allComponents");
            HotkeyOverlay.collect(false, "", () => { doneCount++; });
            Assert.equal(doneCount, 1);
            Assert.equal(kglobalaccel.failing.size, 1);
            kglobalaccel.failing.clear();

            // one component answers undefined: it is left out and the rest still finish
            let finished = 0;
            kglobalaccel.call = ((path: any, iface: any, member: any, types: any, args: any, resolve: any) => {
                if (member === "allComponents") {
                    resolve(["/component/klass", "/component/broken"]);
                    resolve(["/component/klass", "/component/broken"]); // double reply
                } else if (path === "/component/broken") {
                    resolve(undefined);
                } else if (path === "/component/klass") {
                    resolve([
                        info("klass", "Klass", "focus-left", "Focus: column left", [key("Meta+H")]),
                    ]);
                } else {
                    resolve([]);
                }
            }) as any;
            HotkeyOverlay.collect(false, "", () => { finished++; });
            Assert.equal(finished, 1);
            // a throwing D-Bus call is treated like a missing reply
            let thrownFinished = 0;
            kglobalaccel.call = (() => { throw new Error("no bus"); }) as any;
            HotkeyOverlay.collect(false, "", () => { thrownFinished++; });
            Assert.equal(thrownFinished, 1);
        } finally {
            kglobalaccel.failing.clear();
            kglobalaccel.call = originalCall;
        }
    });

}
