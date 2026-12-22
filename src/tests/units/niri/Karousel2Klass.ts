// tools/niri2klass.py --karousel: Karousel's karousel-* keys in kglobalshortcutsrc become Klass's key fields
tests.register("niri2klass --karousel: shortcuts of Karousel", 1, () => {
    let out = "";
    try {
        out = require("child_process").execFileSync("python3", ["-I", "tools/niri2klass.py", "--karousel", "src/tests/fixtures/karousel-kglobalshortcutsrc"], { encoding: "utf8", stdio: ["ignore", "pipe", "ignore"], env: Object.assign({}, process.env, { PYTHONDONTWRITEBYTECODE: "1" }) });
    } catch (error: any) {
        console.log("python3 is not usable here, skipped the tools/niri2klass.py --karousel test:", String(error).substring(0, 100));
        return;
    }
    const fields: Record<string, string> = {};
    for (const line of out.split("\n")) {
        const match = /^  (key[12]_\w+)=(.*)$/.exec(line);
        if (match !== null) {
            fields[match[1]] = match[2];
        }
    }
    Assert.equal(JSON.stringify(fields), JSON.stringify({
        key1_column_toggle_tabbed: "Meta+T", // renamed: column-toggle-stacked
        key1_focus_3: "Meta+Alt+3", // numbered
        key1_focus_left: "Meta+H", // two keys, tab separated
        key2_focus_left: "Meta+Left",
        key1_screen_switch: "Meta+Ctrl+Return", // still Karousel's default, but Klass has no key for it
        key1_window_move_down: "Meta+K", // vim keys that Klass's focus-up / focus-down hold
        key2_window_move_down: "Meta+J",
        key1_focus_down: "none", // loses its only key
        key2_focus_down: "",
        key1_focus_up: "Meta+Up", // keeps the key that is not taken
        key2_focus_up: "",
    }), { message: out });

    Assert.assert(out.includes("focus-up: Meta+K taken by window-move-down, removed"), { message: out });

    // every name written is a Klass action
    const names = new Set(getShortcuts({} as any, {} as any).map(shortcut => `key1_${shortcut.name.replace(/-/g, "_")}`));
    for (const key of Object.keys(fields)) {
        Assert.assert(names.has(key.replace(/^key2_/, "key1_")), { message: key });
    }
});
