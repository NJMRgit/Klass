// The hotkey overlay (like niri's "Important Hotkeys"): the rows it lists, read live from kglobalaccel so keys changed
// in Plasma's Shortcuts settings show at once. HotkeyOverlay.qml draws them; the list, the filter and the key names
// are made here so they can be tested.

interface HotkeyRow {
    // Klass's action name, or "component/action" for other components
    id: string;
    title: string;
    // the first key of the action as names, e.g. ["Meta", "Shift", "H"]; empty when not bound
    keys: string[];
    // Klass's own action (Enter opens Klass's settings on it); false for other components
    klass: boolean;
    // kglobalaccel's component: System Settings' Shortcuts page opens on it for actions not Klass's
    component: string;
}

// kglobalaccel's KGlobalShortcutInfo as the D-Bus bridge hands it over: (uniqueName, friendlyName, componentUnique,
// componentFriendly, contextUnique, contextFriendly, keys, defaultKeys)
type ShortcutInfo = any[];

namespace HotkeyOverlay {
    // niri's default list (src/ui/hotkey_overlay.rs) in its order and words, for Klass's actions; niri's Quit and
    // Screenshot have no Klass action
    const DEFAULTS: [string, string][] = [
        ["show-hotkey-overlay", trNoop("Show Important Hotkeys")],
        ["window-close", trNoop("Close Focused Window")],
        ["focus-left", trNoop("Focus Column to the Left")],
        ["focus-right", trNoop("Focus Column to the Right")],
        ["column-move-left", trNoop("Move Column Left")],
        ["column-move-right", trNoop("Move Column Right")],
        ["desktop-next", trNoop("Switch Desktop Down")],
        ["desktop-previous", trNoop("Switch Desktop Up")],
        ["column-move-to-next-desktop", trNoop("Move Column to Desktop Down")],
        ["column-move-to-previous-desktop", trNoop("Move Column to Desktop Up")],
        ["cycle-preset-widths", trNoop("Switch Preset Column Widths")],
        ["column-width-maximize", trNoop("Maximize Column")],
        ["window-consume-or-expel-left", trNoop("Consume or Expel Window Left")],
        ["window-consume-or-expel-right", trNoop("Consume or Expel Window Right")],
        ["window-toggle-floating", trNoop("Move Window Between Floating and Tiling")],
        ["window-switch-focus-floating-tiling", trNoop("Switch Focus Between Floating and Tiling")],
        ["overview", trNoop("Open the Overview")],
    ];

    const MODIFIERS: [number, string][] = [
        [0x10000000, "Meta"],
        [0x04000000, "Ctrl"],
        [0x08000000, "Alt"],
        [0x02000000, "Shift"],
        [0x20000000, "Num"],
    ];
    const MODIFIER_MASK = 0xfe000000;

    // Qt::Key names as Plasma's settings show them, for the keys that are not a character
    const KEY_NAMES: Record<number, string> = {
        0x01000000: "Esc", 0x01000001: "Tab", 0x01000002: "Tab", 0x01000003: "Backspace", 0x01000004: "Enter",
        0x01000005: "Enter", 0x01000006: "Ins", 0x01000007: "Del", 0x01000008: "Pause", 0x01000009: "Print",
        0x0100000a: "SysReq", 0x01000010: "Home", 0x01000011: "End", 0x01000012: "Left", 0x01000013: "Up",
        0x01000014: "Right", 0x01000015: "Down", 0x01000016: "PgUp", 0x01000017: "PgDown", 0x01000020: "Shift",
        0x01000021: "Ctrl", 0x01000022: "Meta", 0x01000023: "Alt", 0x01000024: "CapsLock", 0x01000025: "NumLock",
        0x01000026: "ScrollLock", 0x01000055: "Menu", 0x01000058: "Help", 0x01000061: "Back", 0x01000062: "Forward",
        0x01000063: "Stop", 0x01000064: "Refresh", 0x01000070: "Volume Down", 0x01000071: "Volume Mute",
        0x01000072: "Volume Up", 0x01000080: "Media Play", 0x01000081: "Media Stop", 0x01000082: "Media Previous",
        0x01000083: "Media Next", 0x01000085: "Media Pause", 0x01000086: "Play/Pause", 0x01000090: "Home Page",
        0x01000091: "Favorites", 0x01000092: "Search", 0x010000a0: "Mail", 0x010000a1: "Media", 0x010000a2: "Launch (0)",
        0x010000a3: "Launch (1)", 0x010000b2: "Brightness Up", 0x010000b3: "Brightness Down",
        0x010000b4: "Keyboard Light On/Off", 0x010000b5: "Keyboard Brightness Up", 0x010000b6: "Keyboard Brightness Down",
        0x010000b7: "Power Off", 0x010000b9: "Eject", 0x010000bb: "WWW", 0x010000cb: "Calculator", 0x010000ce: "Close",
        0x010000cf: "Copy", 0x010000d0: "Cut", 0x010000d1: "Display", 0x010000d5: "Explorer", 0x010000e2: "Paste",
        0x010000e3: "Phone", 0x010000e4: "Calendar", 0x010000ea: "Save", 0x010000f0: "Terminal", 0x010000f1: "Tools",
        0x010000f6: "Zoom In", 0x010000f7: "Zoom Out", 0x010000f9: "Messenger", 0x010000fe: "Battery",
        0x010000ff: "Bluetooth", 0x01000100: "WLAN", 0x01000108: "Hibernate", 0x0100010c: "Suspend",
        0x01000110: "Touchpad Toggle", 0x01000111: "Touchpad On", 0x01000112: "Touchpad Off", 0x01000113: "Microphone Mute",
        0x01000121: "Open", 0x01000122: "Find", 0x01000123: "Undo", 0x01000124: "Redo", 0x01020004: "Sleep",
        0x20: "Space",
    };

    // one key code as the names of its parts: 0x12000048 -> ["Meta", "Shift", "H"]
    export function keyParts(code: number): string[] {
        const parts = MODIFIERS.filter(([mask]) => (code & mask) !== 0).map(([, name]) => name);
        const key = code & ~MODIFIER_MASK;
        if (key >= 0x01000030 && key <= 0x01000052) {
            parts.push("F" + (key - 0x01000030 + 1));
        } else if (KEY_NAMES[key] !== undefined) {
            parts.push(KEY_NAMES[key]);
        } else if (key > 0x20 && key < 0x110000 && key < 0x01000000) {
            parts.push(String.fromCodePoint(key).toUpperCase());
        } else {
            parts.push("0x" + key.toString(16));
        }
        return parts;
    }

    // a key bound in both spellings (Klass registers "Meta+?" next to "Meta+Shift+/", see shiftedSymbolVariant) is
    // one key to the user: the spelling of the keycap is kept
    export function displayKeys(codes: number[]): string[][] {
        const variants = new Set(codes.map(code => shiftedSymbolVariant(code)).filter(code => code !== undefined));
        const unique = codes.filter((code, i) => codes.indexOf(code) === i && !variants.has(code));
        return unique.map(keyParts);
    }

    // The setting hotkeyOverlayEntries, like niri's hotkey-overlay-title: a JSON object, the id of an action (Klass's
    // name, or the .desktop file of a program) -> a title (shown with it, added when it is not in the list), true
    // (shown with its own title) or null (hidden).
    export function parseEntries(text: string): Map<string, string|boolean|null> {
        const result = new Map<string, string|boolean|null>();
        try {
            const parsed = JSON.parse(text);
            if (parsed !== null && typeof parsed === "object" && !Array.isArray(parsed)) {
                for (const id of Object.keys(parsed)) {
                    const value = parsed[id];
                    if (value === null || typeof value === "boolean" || typeof value === "string") {
                        result.set(id, value);
                    }
                }
            }
        } catch (error) {
        }
        return result;
    }

    function infoKeys(info: ShortcutInfo) {
        return plainKeys(info[6]);
    }

    // klass-mode's .desktop file: its shortcut switches between Klass and Plasma, not a program to show
    const MODE_DESKTOP_FILE = "klass-mode.desktop";

    // `klass`: the infos of Klass's component; `others`: the infos of every other component, one list per component.
    // Keys of other components that Klass also has are left out: Klass switched those actions off while it runs.
    // Like niri: its default actions, then the ones with a title of their own, then the programs started with a Meta
    // key; the first key of an action is the one shown.
    export function buildModel(klass: ShortcutInfo[], others: ShortcutInfo[][], hideNotBound: boolean, entries: string): HotkeyRow[] {
        const custom = parseEntries(entries);
        const klassInfos = new Map<string, ShortcutInfo>();
        const klassKeys = new Set<number>();
        for (const info of klass) {
            klassInfos.set(String(info[0]), info);
            infoKeys(info).forEach(key => klassKeys.add(key));
        }
        const rows: HotkeyRow[] = [];
        const add = (row: HotkeyRow, bound: boolean) => {
            if ((bound || !hideNotBound) && !rows.some(other => other.id === row.id)) {
                rows.push(row);
            }
        };
        const titleOf = (id: string, title: string) => {
            const own = custom.get(id);
            return typeof own === "string" && own !== "" ? own : title;
        };
        const klassRow = (id: string, title: string): [HotkeyRow, boolean] => {
            const info = klassInfos.get(id);
            const keys = info === undefined ? [] : displayKeys(infoKeys(info));
            return [{ id: id, title: titleOf(id, title), keys: keys.length > 0 ? keys[0] : [], klass: true, component: KGlobalAccel.component }, keys.length > 0];
        };
        for (const [id, title] of DEFAULTS) {
            if (custom.get(id) !== null) {
                add(...klassRow(id, tr(title)));
            }
        }
        for (const [id, value] of custom) {
            const info = klassInfos.get(id);
            if (value !== null && value !== false && info !== undefined) {
                const description = String(info[1]);
                const colon = description.indexOf(": ");
                const own = colon < 0 ? description : description.substring(colon + 2);
                add(...klassRow(id, trLanguage() === "en" ? own.substring(0, 1).toUpperCase() + own.substring(1) : own));
            }
        }
        // programs: kglobalaccel's "_launch" of an application with a key that has Meta in it
        const programs: HotkeyRow[] = [];
        for (const infos of others) {
            for (const info of infos) {
                const component = String(info[2]);
                const id = component + "/" + String(info[0]);
                if (component === KGlobalAccel.component || !component.endsWith(".desktop") || String(info[0]) !== "_launch") {
                    continue;
                }
                const keys = displayKeys(infoKeys(info).filter(key => !klassKeys.has(key)));
                const wanted = custom.get(component);
                if (wanted === null || keys.length === 0 || (component === MODE_DESKTOP_FILE && wanted === undefined)
                    || (wanted === undefined && !keys.some(key => key.includes("Meta")))) {
                    continue;
                }
                const name = String(info[3]) || component;
                programs.push({ id: id, title: typeof wanted === "string" && wanted !== "" ? wanted : trc("The title of a program's key in the hotkey overlay, like niri's \"Spawn\"; %1 is the name of the program", "Spawn %1", name), keys: keys[0], klass: false, component: component });
            }
        }
        programs.sort((a, b) => a.title.localeCompare(b.title));
        programs.forEach(row => add(row, true));
        return rows;
    }

    // the actions that only the effects trigger, not meant to be bound (their description starts with "Klass internal")
    function isInternal(id: string, description: string) {
        return id.startsWith("gesture-hint-") || id === "window-drag-toggle-floating" || id === "view-scroll-pointer" || id === "focus-output-at-pointer" || description.startsWith("Klass internal");
    }

    // "Move: consume window into column (niri's x)" -> "Consume Window into Column": the style of niri's list; the
    // English style only (other languages have their own rules for capitals)
    const SMALL_WORDS = new Set(["a", "an", "and", "as", "for", "from", "in", "into", "of", "on", "or", "the", "to", "with"]);
    export function overlayTitle(description: string): string {
        const colon = description.indexOf(": ");
        const text = (colon < 0 ? description : description.substring(colon + 2)).replace(/\s*\([^)]*\)/g, "");
        if (trLanguage() !== "en") {
            return text.substring(0, 1).toUpperCase() + text.substring(1);
        }
        return text.split(" ").filter(word => word !== "")
            .map((word, i) => i > 0 && SMALL_WORDS.has(word) ? word : word.substring(0, 1).toUpperCase() + word.substring(1))
            .join(" ");
    }

    // What a search looks through: the rows shown plus every other action of Klass that has a key (with the keys it has
    // now), titled in the same style. Titles that would be the same get their group behind them. Internal actions
    // (not meant to be bound) are left out.
    export function buildAll(klass: ShortcutInfo[], shown: HotkeyRow[]): HotkeyRow[] {
        const all = shown.filter(row => row.keys.length > 0);
        const groups = new Map<string, string>();
        for (const info of klass) {
            const id = String(info[0]);
            const description = String(info[1]);
            if (isInternal(id, description) || all.some(row => row.id === id)) {
                continue;
            }
            const keys = displayKeys(infoKeys(info));
            if (keys.length > 0) {
                all.push({ id: id, title: overlayTitle(description), keys: keys[0], klass: true, component: KGlobalAccel.component });
                const colon = description.indexOf(": ");
                groups.set(id, colon < 0 ? "" : description.substring(0, colon));
            }
        }
        for (const row of all) {
            const group = groups.get(row.id);
            if (group && all.some(other => other !== row && other.title === row.title)) {
                row.title += " (" + group + ")";
            }
        }
        return all;
    }

    export function keyText(keys: string[]) {
        return keys.join(" + ");
    }

    // like KRunner: every word typed must be found in the title or the keys ("close", "meta h", "Shift+/")
    export function filter(rows: HotkeyRow[], query: string): HotkeyRow[] {
        const words = query.toLowerCase().split(/\s+/).filter(word => word !== "");
        return rows.filter(row => {
            const text = (row.title + " " + row.keys.join("+") + " " + row.keys.join(" ")).toLowerCase();
            return words.every(word => text.includes(word));
        });
    }

    // the rows spread over `count` columns, the first ones filled first
    export function columns(rows: HotkeyRow[], count: number): HotkeyRow[][] {
        const size = Math.max(1, Math.ceil(rows.length / Math.max(1, count)));
        const result: HotkeyRow[][] = [];
        for (let i = 0; i < rows.length; i += size) {
            result.push(rows.slice(i, i + size));
        }
        return result;
    }

    // D-Bus replies come as list-like objects (not JS arrays) of {value} wrappers, depending on the type: plain values
    export function plainValue(value: any): any {
        if (value === null || typeof value !== "object") {
            return value;
        }
        if (typeof value.length === "number") {
            return Array.from(value as ArrayLike<any>, plainValue);
        }
        if ("value" in value) {
            return plainValue(value.value);
        }
        return value;
    }

    // reads Klass's and every other component's shortcuts from kglobalaccel; `done` gets the model and the rows a search looks through (never fails: a
    // component that does not answer or fails is left out, and a timeout finishes with what has been read)
    export function collect(hideNotBound: boolean, entries: string, done: (rows: HotkeyRow[], all: HotkeyRow[]) => void) {
        const klassPath = "/component/" + KGlobalAccel.component;
        const replies = new Map<string, ShortcutInfo[]>();
        let componentPaths: string[] = [klassPath];
        let pending = 0;
        let componentsStarted = false;
        let finished = false;
        let timer: Delayer | null = null;

        const finish = () => {
            if (finished) {
                return;
            }
            finished = true;
            if (timer !== null) {
                timer.destroy();
                timer = null;
            }
            const klassInfos = replies.get(klassPath) ?? [];
            const others = componentPaths.filter(other => other !== klassPath).map(other => replies.get(other) ?? []);
            let shown: HotkeyRow[] = [];
            let all: HotkeyRow[] = [];
            try {
                shown = buildModel(klassInfos, others, hideNotBound, entries);
                all = buildAll(klassInfos, shown);
            } catch (error: any) {
                log("hotkey overlay: could not build the model:", error);
            }
            done(shown, all);
        };

        const call = (path: string, member: string, iface: string, onValue: (value: any) => void) => {
            let settled = false;
            const settle = (value: any) => {
                if (settled) {
                    return;
                }
                settled = true;
                onValue(value);
            };
            try {
                kglobalaccel.call(path, iface, member, [], [], settle);
            } catch (error: any) {
                log("hotkey overlay: D-Bus call failed:", member, error);
                settle(undefined);
            }
        };

        const startComponents = (paths: any) => {
            if (componentsStarted || finished) {
                return;
            }
            componentsStarted = true;
            const list = plainValue(paths);
            componentPaths = Array.isArray(list) ? list.map(String) : [];
            if (!componentPaths.includes(klassPath)) {
                componentPaths.push(klassPath);
            }
            pending = componentPaths.length;
            for (const path of componentPaths) {
                call(path, "allShortcutInfos", KGlobalAccel.componentIface, (infos: any) => {
                    if (finished) {
                        return;
                    }
                    const plain = plainValue(infos);
                    replies.set(path, Array.isArray(plain) ? plain.filter(Array.isArray) : []);
                    pending--;
                    if (pending === 0) {
                        finish();
                    }
                });
            }
        };

        call(KGlobalAccel.path, "allComponents", "org.kde.KGlobalAccel", (paths: any) => {
            startComponents(paths);
        });
        // arm the timeout after starting the calls, so synchronous replies (and the tests' immediate timers) are not
        // cut off before they arrive
        if (!finished && timer === null) {
            timer = new Delayer(5000, () => finish());
            timer.run();
        }
    }

    // Shown at the start of the script: the very first time, and every start unless hotkeyOverlaySkipAtStartup
    // (niri's skip-at-startup) is on.
    export function showNow(skipSetting: boolean, shownBefore: boolean) {
        return !shownBefore || !skipSetting;
    }
}
