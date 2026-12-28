tests.register("NiriImport: booleans in both #true/#false and true/false dialects", 1, () => {
    const result = NiriImport.parse(`
        layout { gaps -5; always-center-single-column #false }
        window-rule {
            match app-id="app" is-floating=#true is-active=#false at-startup=#true
            open-floating #false
            draw-border-with-background #true
            shadow { on; draw-behind-window #false; }
        }
        binds {
            Mod+Shift+H { move-column-left focus=false; }
            Mod+Alt+H { move-column-right focus=#false; }
        }
    `);
    const s = result.settings;
    Assert.equal(s["gapsInnerHorizontal"], 0);
    Assert.equal(s["gapsInnerVertical"], 0);
    Assert.equal(s["alwaysCenterSingleColumn"], false);
    const rule = JSON.parse(s["windowRules"])[0];
    Assert.equal(rule.isFloating, true);
    Assert.equal(rule.isActive, false);
    Assert.equal(rule.atStartup, true);
    Assert.equal(rule.tile, true); // open-floating false
    Assert.equal(rule.drawBorderWithBackground, true);
    Assert.equal(rule.shadow.drawBehindWindow, false);
    Assert.equalArrays(result.shortcutKeys["column-move-left-no-focus"], ["Meta+Shift+H"]);
    Assert.equalArrays(result.shortcutKeys["column-move-right-no-focus"], ["Meta+Alt+H"]);
});

tests.register("NiriImport: imported numeric settings pass the config sanitizer", 1, () => {
    const result = NiriImport.parse(`
        layout { gaps 3; focus-ring { width -5; } border { width 99999999999; } }
        overview { zoom 5; }
    `);
    Assert.equal(result.settings["focusRingWidth"], 0);
    Assert.equal(result.settings["borderWidth"], 10000);
    Assert.equal(result.settings["overviewZoom"], 1);
    const config = getDefaultConfig();
    config.niriConfigEnabled = true;
    config.niriConfig = "layout { gaps -7; }";
    NiriImport.apply(config);
    Assert.equal(config.gapsInnerHorizontal, 0);
    Assert.equal(config.gapsOuterTop, 0);
});

tests.register("NiriImport: numbered and indexed actions outside the 12 slots are skipped", 1, () => {
    const result = NiriImport.parse(`
        binds {
            Mod+1 { focus-workspace 12; }
            Mod+2 { focus-workspace 13; }
            Mod+3 { move-workspace-to-index 12; }
            Mod+4 { move-workspace-to-index 99; }
            Mod+5 { move-column-to-workspace 13; }
            Mod+6 { focus-column 13; }
            Mod+7 { focus-workspace 0; }
        }
    `);
    Assert.equalArrays(result.shortcutKeys["desktop-12"], ["Meta+1"]);
    Assert.equal(result.shortcutKeys["desktop-13"], undefined);
    Assert.equalArrays(result.shortcutKeys["move-desktop-to-index-12"], ["Meta+3"]);
    Assert.equal(result.shortcutKeys["move-desktop-to-index-99"], undefined);
    Assert.equal(result.shortcutKeys["column-move-to-desktop-13"], undefined);
    Assert.equal(result.shortcutKeys["focus-13"], undefined);
    Assert.equal(result.shortcutKeys["desktop-0"], undefined);
    const skipped = result.skipped.filter(line => line.includes("numbered slots") || line.includes("outside Klass"));
    Assert.equal(skipped.length, 5, { message: result.skipped.join("\n") });
    // every generated key refers to an action Klass actually registers
    const valid = GestureBinds.validActions();
    for (const name of Object.keys(result.shortcutKeys)) {
        Assert.assert(valid.has(name), { message: "invalid action in shortcutKeys: " + name });
    }

    // size slots: the 12th works, the 13th is skipped with a reason
    const keys = ["1", "2", "3", "4", "5", "6", "7", "8", "9", "F1", "F2", "F3", "F4"];
    const lines = keys.map((key, i) => `Mod+${key} { set-column-width "${(i + 1) * 10}px"; }`).join("\n");
    const sizes = NiriImport.parse(`binds { ${lines} }`);
    Assert.equal(sizes.settings["columnWidthSet"].split(", ").length, 12);
    Assert.equalArrays(sizes.shortcutKeys["column-width-set-12"], ["Meta+F3"]);
    Assert.equal(sizes.shortcutKeys["column-width-set-13"], undefined);
    Assert.assert(sizes.skipped.some(line => line.includes("more than 12 different sizes")), { message: sizes.skipped.join("\n") });
});

tests.register("NiriImport: RGB colours parse negatives and percentages, key plus and F-key limits", 1, () => {
    Assert.equal(NiriImport.parseColor("rgb(100%,50%,0%)"), "#ff8000");
    Assert.equal(NiriImport.parseColor("rgb(-50 100% 0%)"), "#00ff00");
    Assert.equal(NiriImport.parseColor("rgb(255, 50%, 10%)"), "#ff801a");
    Assert.equal(NiriImport.parseColor("rgba(-10 0 0 / 50%)"), "#00000080");
    Assert.equal(NiriImport.parseColor("rgb(1,2)"), undefined);
    Assert.equal(NiriImport.parseColor("rgb(1,2,3,4,5)"), undefined);
    Assert.equal(NiriImport.parseColor("rgb(Infinity 0 0)"), undefined);
    Assert.equal(NiriImport.parseColor("hsl(120, 200%, 50%)"), "#00ff00");

    Assert.equal(NiriImport.convertKey("plus"), "+");
    Assert.equal(NiriImport.convertKey("Mod+plus"), "Meta++");
    Assert.equal(NiriImport.convertKey("Mod+F1"), "Meta+F1");
    Assert.equal(NiriImport.convertKey("Mod+F35"), "Meta+F35");
    Assert.equal(NiriImport.convertKey("Mod+F36"), undefined);
    Assert.equal(NiriImport.convertKey("Mod+F99"), undefined);
    Assert.equal(parseKeySequence("+"), "+".charCodeAt(0));
    Assert.equal(parseKeySequence("Meta++"), parseKeySequence(NiriImport.convertKey("Mod+plus")!));

    const result = NiriImport.parse(`binds { Mod+F99 { focus-column-left; } Mod+plus { focus-column-left; } }`);
    Assert.equalArrays(result.shortcutKeys["focus-left"], ["Meta++"]);
    Assert.assert(result.skipped.some(line => line.includes("F1 to F35")), { message: result.skipped.join("\n") });
});

tests.register("NiriImport: __proto__ workspace and output names do not get lost", 1, () => {
    const result = NiriImport.parse(`
        workspace "__proto__" { layout { gaps 4; } }
        output "__proto__" { background-color "#112233"; hot-corners { off; } }
    `);
    const layouts = JSON.parse(result.settings["desktopLayouts"]);
    Assert.equal(Object.prototype.hasOwnProperty.call(layouts, "__proto__"), true);
    Assert.equal(Object.getOwnPropertyDescriptor(layouts, "__proto__")!.value.gapsInnerHorizontal, 4);
    const outputs = JSON.parse(result.settings["outputOverrides"]);
    Assert.equal(Object.prototype.hasOwnProperty.call(outputs, "__proto__"), true);
    const override = Object.getOwnPropertyDescriptor(outputs, "__proto__")!.value;
    Assert.equal(override.backdropColor, undefined);
    Assert.equal(override.hotCorners.enabled, false);
    Assert.equal(override.layout.backgroundColor, "#112233");
});
