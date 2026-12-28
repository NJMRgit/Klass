interface KeyBinding {
    name: string;
    description: string;
    defaultKeys?: string[];
    action: () => void;
}

interface NumKeyBinding {
    name: string;
    description: string;
    defaultModifiers?: string;
    count?: number;
    action: (i: number) => void;
}

interface Shortcut {
    name: string;
    description: string;
    defaultKeys: string[];
    action: () => void;
}

function catchWrap(f: () => void) {
    return () => {
        try {
            f();
        } catch (error: any) {
            log(error);
            log(error.stack);
        }
    };
}

// the actions after which niri calls maybe_warp_cursor_to_focus; the others never move the pointer
const WARPING_SHORTCUTS = new Set([
    "focus-left", "focus-right", "focus-up", "focus-down", "focus-next", "focus-previous", "focus-start", "focus-end",
    "focus-column-right-or-first", "focus-column-left-or-last", "focus-window-down-or-column-left",
    "focus-window-down-or-column-right", "focus-window-up-or-column-left", "focus-window-up-or-column-right",
    "focus-window-top", "focus-window-bottom", "focus-window-down-or-top", "focus-window-up-or-bottom",
    "focus-window-or-desktop-down", "focus-window-or-desktop-up", "focus-window-previous", "focus-floating", "focus-tiling",
    "window-switch-focus-floating-tiling", "window-move-left", "window-move-right", "window-consume-or-expel-left",
    "window-consume-or-expel-right", "window-expel-from-column", "window-move-up", "window-move-down",
    "window-move-down-or-to-desktop-down", "window-move-up-or-to-desktop-up", "window-swap-left", "window-swap-right",
    "column-display-normal", "column-display-tabbed", "column-toggle-tabbed", "column-move-left", "column-move-right",
    "column-move-start", "column-move-end", "column-move-to-next-desktop", "column-move-to-previous-desktop",
    "window-move-to-next-desktop", "window-move-to-previous-desktop", "desktop-previous-used", "desktop-next",
    "desktop-previous",
    "focus-window-previous-workspace", "focus-window-previous-output", "focus-window-previous-app",
    "focus-window-previous-workspace-app", "focus-window-previous-output-app",
    "window-focus-next-mark", "window-focus-previous-mark",
    "column-move-left-no-focus", "column-move-right-no-focus", "column-move-start-no-focus", "column-move-end-no-focus",
    "window-move-up-no-focus", "window-move-down-no-focus", "window-swap-left-no-focus", "window-swap-right-no-focus",
    "column-move-to-next-desktop-no-focus", "column-move-to-previous-desktop-no-focus",
    "window-move-to-next-desktop-no-focus", "window-move-to-previous-desktop-no-focus",
]);
const WARPING_PREFIXES = ["desktop-", "focus-", "focus-window-in-column-", "window-move-to-column-", "column-move-to-column-", "column-move-to-desktop-", "window-move-to-desktop-",
    "column-move-to-column-no-focus-", "column-move-to-desktop-no-focus-", "window-move-to-desktop-no-focus-"];
const WARPING_BOTH = new Set(["screen-switch"]);
for (const direction of ["left", "right", "up", "down", "next", "previous"]) {
    WARPING_BOTH.add(`focus-monitor-${direction}`);
    WARPING_BOTH.add(`column-move-to-monitor-${direction}`);
    WARPING_BOTH.add(`window-move-to-monitor-${direction}`);
}

function warpsCursor(name: string) {
    return WARPING_SHORTCUTS.has(name) || WARPING_BOTH.has(name) ||
        (/-\d+$/.test(name) && WARPING_PREFIXES.some(prefix => name.startsWith(prefix)));
}

function warpAfter(name: string, action: () => void) {
    if (!warpsCursor(name)) {
        return action;
    }
    return () => {
        requestCursorWarp(WARPING_BOTH.has(name));
        try {
            action();
        } finally {
            // actions that do not arrange anything still warp; flushCursorWarp keeps the request until the window is on
            // the desktop shown
            flushCursorWarp();
        }
    };
}

function getShortcuts(world: World, actions: Actions): Shortcut[] {
    const shortcuts: Shortcut[] = getKeyBindings(world, actions).map(keyBinding => ({
        name: keyBinding.name,
        description: tr(keyBinding.description),
        defaultKeys: keyBinding.defaultKeys ?? [],
        action: warpAfter(keyBinding.name, keyBinding.action),
    }));

    for (const numKeyBinding of getNumKeyBindings(world, actions)) {
        for (let i = 0; i < (numKeyBinding.count ?? 12); i++) {
            const numKey = String(i + 1);
            shortcuts.push({
                name: applyMacro(numKeyBinding.name, numKey),
                description: applyMacro(tr(numKeyBinding.description), numKey),
                defaultKeys: numKeyBinding.defaultModifiers !== undefined && i < 9 ? [`${numKeyBinding.defaultModifiers}+${numKey}`] : [],
                action: warpAfter(applyMacro(numKeyBinding.name, numKey), () => numKeyBinding.action(i)),
            });
        }
    }

    return shortcuts;
}

// actions the effects run themselves (pointer clicks, gestures, the held focus-follows-mouse key): not keyboard commands
const INTERNAL_SHORTCUTS = new Set([
    "gesture-hint-consume-left", "gesture-hint-consume-right", "gesture-hint-move-up", "gesture-hint-move-down", "gesture-hint-clear",
    "window-drag-toggle-floating", "focus-output-at-pointer", "focus-under-pointer", "pointer-shortcut", "view-scroll-pointer",
]);
const POINTER_SHORTCUT_ACTION = "pointer-shortcut";

// holding a key repeats its action like in niri, except close, overview and the toggles
const NO_REPEAT = new Set([
    "window-close", "overview", "window-toggle-floating", "window-toggle-fullscreen", "window-toggle-windowed-fullscreen", "window-move-to-floating",
    "window-move-to-tiling", "window-tile-left", "window-tile-right", "window-tile-up", "window-tile-down", "column-toggle-tabbed", "column-display-normal", "column-display-tabbed", "column-toggle-pin-start", "column-toggle-pin-end",
    "column-width-maximize", "column-width-expand", "window-maximize-to-edges", "window-switch-focus-floating-tiling",
    "desktop-previous-used", "screen-switch", "overview-open", "overview-close", "show-hotkey-overlay", "window-toggle-mark",
]);

const GAINED_DEFAULT_KEYS = new Set([
    "window-height-cycle-presets", "window-height-reset", "column-width-expand", "cycle-preset-widths-reverse",
]);

// the klass-mode switch (tools/install.sh): no Klass action takes it
const RESERVED_KEYS = ["Meta+Ctrl+Shift+K"];
function withoutReserved(keys: number[]) {
    const reserved = parseKeys(RESERVED_KEYS);
    return keys.filter(key => !reserved.includes(key));
}

namespace KGlobalAccel {
    export const path = "/kglobalaccel";
    export const iface = "org.kde.KGlobalAccel";
    export const componentIface = "org.kde.kglobalaccel.Component";
    export const component = "klass";
    export const componentFriendly = "Klass";

    export const setPresent = 2;
    export const noAutoloading = 4;
    export const isDefault = 8;

    export function call(member: string, types: string[], args: unknown[], resolve: (value: any) => void = () => {}) {
        kglobalaccel.call(path, iface, member, types, args, resolve);
    }
}

// every action has two key fields (primary and alternate), "key1_<name>" and "key2_<name>"; a key typed there wins over
// the Shortcuts page; "none" in them (and no key) leaves the action without a key, even if it has a default
function shortcutConfigName(slot: number, shortcutName: string) {
    return `key${slot}_${shortcutName.replace(/-/g, "_")}`;
}

function getShortcutConfigDef() {
    const empty: any = {};
    const entries: { name: string, type: string, default: string }[] = [];
    for (const shortcut of getShortcuts(empty, empty)) {
        for (const slot of [1, 2]) {
            entries.push({ name: shortcutConfigName(slot, shortcut.name), type: "String", default: "" });
        }
    }
    return entries;
}

function readShortcutKeys(readConfig: (name: string) => string): Record<string, string[]> {
    const empty: any = {};
    const result: Record<string, string[]> = {};
    for (const shortcut of getShortcuts(empty, empty)) {
        const keys = [1, 2]
            .map(slot => String(readConfig(shortcutConfigName(slot, shortcut.name)) ?? "").trim())
            .filter(key => key !== "" && key.toLowerCase() !== "none");
        if (keys.length > 0) {
            result[shortcut.name] = keys;
        } else if ([1, 2].some(slot => String(readConfig(shortcutConfigName(slot, shortcut.name)) ?? "").trim().toLowerCase() === "none")) {
            result[shortcut.name] = [];
        }
    }
    return result;
}

// registers Klass's shortcuts in their own group in Plasma's Shortcuts settings; Plasma shortcuts with the same keys are
// switched off in memory while Klass runs
const SHORTCUT_BATCH = 12;

class KeyBindings {
    private readonly actions = new Map<string, () => void>();
    private readonly activeKeys = new Set<number>();
    // foreign shortcuts switched off while Klass holds their keys, with the keys to give back when released
    private readonly borrowed = new Map<string, { actionId: string[], keys: number[] }>();
    private readonly klassKeys = new Map<string, number[]>();
    private readonly shortcutIds = new Map<string, string[]>();
    // actions kglobalacceld said have no keys: nothing to let go of when Klass stops
    private readonly keyless = new Set<string>();
    private world: World | null = null;
    private readonly priorityDelayer: Delayer;
    private destroyed = false;
    private initialising = true;
    private registerDelayer: Delayer | null = null;

    constructor(world: World, config: Actions.Config, shortcutKeys: Record<string, string[]> = {}) {
        const shortcuts = this.setActions(world, config);

        this.priorityDelayer = new Delayer(3000, () => this.takePriority());

        // ~200 shortcuts are ~600 D-Bus calls on KWin's main thread, so they go in small batches after the first layout
        let next = 0;
        let pending = shortcuts.length;
        const batchDelayer = new Delayer(1, () => registerBatch());
        this.registerDelayer = batchDelayer;
        const registerBatch = () => {
            if (this.destroyed) {
                return;
            }
            if (next === 0) {
                removeOldShortcuts();
            }
            const end = Math.min(next + SHORTCUT_BATCH, shortcuts.length);
            for (; next < end; next++) {
                this.registerShortcut(shortcuts[next], shortcutKeys, () => {
                    pending--;
                    if (pending === 0) {
                        this.initialising = false;
                        syncTwins(this.klassKeys, () => this.destroyed, () => {
                            if (this.destroyed) {
                                return;
                            }
                            this.takePriority();
                            this.priorityDelayer.run();
                        });
                    }
                });
            }
            if (next < shortcuts.length) {
                batchDelayer.run();
            }
        };
        batchDelayer.run();
    }

    private registerShortcut(shortcut: Shortcut, shortcutKeys: Record<string, string[]>, registered: () => void) {
        const actionId = [KGlobalAccel.component, shortcut.name, KGlobalAccel.componentFriendly, shortcut.description];
        this.shortcutIds.set(shortcut.name, actionId);
        const defaultKeys = withoutReserved(parseKeys(shortcut.defaultKeys));
        KGlobalAccel.call("doRegister", ["as"], [actionId]);
        KGlobalAccel.call("setShortcut", ["as", "ai", "u"], [actionId, defaultKeys, KGlobalAccel.isDefault]);
        // keys typed in Klass's settings replace the stored ones (NoAutoloading); otherwise stored keys are kept (autoloading)
        const userKeys = withoutReserved(parseKeys(shortcutKeys[shortcut.name] ?? []));
        const unbound = shortcutKeys[shortcut.name]?.length === 0;
        const flags = userKeys.length > 0 || unbound ? KGlobalAccel.setPresent | KGlobalAccel.noAutoloading : KGlobalAccel.setPresent;
        KGlobalAccel.call("setShortcut", ["as", "ai", "u"], [actionId, userKeys.length > 0 || unbound ? userKeys : defaultKeys, flags], (storedKeys: number[]|undefined) => {
            if (this.destroyed) {
                return;
            }
            let keys = plainKeys(storedKeys);
            if (withoutReserved(keys).length < keys.length) {
                keys = withoutReserved(keys);
                KGlobalAccel.call("setShortcut", ["as", "ai", "u"], [actionId, keys, KGlobalAccel.setPresent | KGlobalAccel.noAutoloading]);
            }
            if (!unbound && userKeys.length === 0 && defaultKeys.length > 0 && keys.length === 0 && GAINED_DEFAULT_KEYS.has(shortcut.name)) {
                // kglobalacceld stored "no key" for these actions earlier, so the default never took effect: set it once more
                KGlobalAccel.call("setShortcut", ["as", "ai", "u"], [actionId, defaultKeys, KGlobalAccel.setPresent | KGlobalAccel.noAutoloading], (newKeys: number[]|undefined) => {
                    if (plainKeys(newKeys).length > 0) {
                        this.keyless.delete(shortcut.name);
                    }
                });
            }
            if (storedKeys !== undefined && keys.length === 0) {
                this.keyless.add(shortcut.name);
            }
            this.setKlassKeys(shortcut.name, keys);
            registered();
        });
    }

    private setKlassKeys(name: string, keys: number[]) {
        if (keys.length > 0) {
            this.klassKeys.set(name, keys);
        } else {
            this.klassKeys.set(name, []);
        }
        this.activeKeys.clear();
        for (const actionKeys of this.klassKeys.values()) {
            for (const key of actionKeys) {
                this.activeKeys.add(key);
            }
        }
    }

    private refreshShortcutKeys(name: string) {
        const actionId = this.shortcutIds.get(name) ?? [KGlobalAccel.component, name, KGlobalAccel.componentFriendly, ""];
        KGlobalAccel.call("shortcut", ["as"], [actionId], (current: number[]|undefined) => {
            if (this.destroyed) {
                return;
            }
            const keys = plainKeys(current);
            const previous = this.klassKeys.get(name);
            if (previous !== undefined && sameKeys(previous, keys)) {
                return;
            }
            this.setKlassKeys(name, keys);
            this.takePriority();
        });
    }

    private restoreBorrowed(id: string) {
        const borrowed = this.borrowed.get(id);
        if (borrowed === undefined) {
            return;
        }
        this.borrowed.delete(id);
        if (borrowed.keys.length > 0) {
            KGlobalAccel.call("setShortcut", ["as", "ai", "u"], [borrowed.actionId, borrowed.keys, KGlobalAccel.setPresent | KGlobalAccel.noAutoloading]);
        }
    }

    // points the shortcuts at a new world, keeping the registrations
    public setActions(world: World, config: Actions.Config) {
        this.world = world;
        const shortcuts = getShortcuts(world, new Actions(config));
        this.actions.clear();
        for (const shortcut of shortcuts) {
            this.actions.set(shortcut.name, catchWrap(shortcut.action));
        }
        const run = (name: string, kind: string) => runShortcutEvent(name, kind, () => {
            try {
                this.actions.get(name)?.();
            } finally {
                if (name !== POINTER_SHORTCUT_ACTION) {
                    // mouse commands (the effects invoke pointer-shortcut just before them) do not hold the focus; only
                    // keyboard shortcuts do
                    const fromPointer = this.world?.consumePointerShortcut() ?? false;
                    if (!fromPointer && !INTERNAL_SHORTCUTS.has(name)) {
                        this.world?.noteKeyboardShortcut();
                    }
                }
            }
        });
        kglobalaccel.onPressed = (name: string) => run(name, "press");
        kglobalaccel.onRepeated = (name: string) => {
            if (!NO_REPEAT.has(name)) {
                run(name, "repeat");
            }
        };
        kglobalaccel.onReleased = (name: string) => {
            if (name.startsWith("desktop-")) {
                log("shortcut", name, "release");
            }
        };
        // keys set from outside (the Shortcuts settings): what Klass knew of that action's keys is no longer true
        kglobalaccel.onChanged = (component: string, name: string) => {
            if (component === KGlobalAccel.component) {
                this.keyless.delete(name);
                if (!this.initialising) {
                    this.refreshShortcutKeys(name);
                }
            }
        };
        return shortcuts;
    }

    private takePriority() {
        if (this.destroyed) {
            return;
        }
        // keys Klass no longer holds do not need to keep another action switched off
        for (const [id, borrowed] of Array.from(this.borrowed)) {
            if (!borrowed.keys.some(key => this.activeKeys.has(key))) {
                this.restoreBorrowed(id);
            }
        }
        for (const key of this.activeKeys) {
            KGlobalAccel.call("getGlobalShortcutsByKey", ["i"], [key], (infos: any[][]|undefined) => {
                if (this.destroyed) {
                    return;
                }
                for (const info of infos ?? []) {
                    const actionUnique = String(info[0]);
                    const componentUnique = String(info[2]);
                    if (componentUnique === KGlobalAccel.component) {
                        continue;
                    }
                    const id = componentUnique + "/" + actionUnique;
                    if (this.borrowed.has(id)) {
                        continue;
                    }
                    const actionId = [componentUnique, actionUnique, String(info[3] ?? ""), String(info[1] ?? "")];
                    const originalKeys = plainKeys(info[6]);
                    log("taking over", componentUnique, actionUnique);
                    this.borrowed.set(id, { actionId, keys: originalKeys.length > 0 ? originalKeys : [key] });
                    KGlobalAccel.call("setInactive", ["as"], [actionId]);
                }
            });
        }
    }

    public static resetToDefaultKeys(names: string[]) {
        const empty: any = {};
        for (const shortcut of getShortcuts(empty, empty)) {
            if (names.includes(shortcut.name)) {
                const actionId = [KGlobalAccel.component, shortcut.name, KGlobalAccel.componentFriendly, shortcut.description];
                KGlobalAccel.call("setShortcut", ["as", "ai", "u"], [actionId, parseKeys(shortcut.defaultKeys), KGlobalAccel.setPresent | KGlobalAccel.noAutoloading]);
            }
        }
    }

    public destroy() {
        this.destroyed = true;
        this.registerDelayer?.destroy();
        this.priorityDelayer.destroy();
        kglobalaccel.onPressed = null;
        kglobalaccel.onRepeated = null;
        kglobalaccel.onReleased = null;
        kglobalaccel.onChanged = null;
        // kglobalacceld runs inside KWin and every call holds KWin's main thread for a moment (~1 ms, more after many
        // starts): only the actions that hold keys, or whose keys are not known, let them go. Most of Klass's ~360
        // actions have none, and a switch to Plasma mode waits for this
        for (const name of this.actions.keys()) {
            if (!this.keyless.has(name)) {
                KGlobalAccel.call("setInactive", ["as"], [[KGlobalAccel.component, name, "", ""]]);
            }
        }
        for (const id of Array.from(this.borrowed.keys())) {
            this.restoreBorrowed(id);
        }
    }
}

function parseKeys(keySequences: string[]) {
    const keys: number[] = [];
    for (const keySequence of keySequences) {
        const key = parseKeySequence(keySequence);
        if (key === undefined) {
            log("invalid key:", keySequence);
            continue;
        }
        keys.push(key);
        const variant = shiftedSymbolVariant(key);
        if (variant !== undefined) {
            keys.push(variant);
        }
    }
    return keys;
}


// Plasma-mode twins: KWin's own action for what a Klass action does gets the same keys, so they work after `klass-mode plasma`
const KWIN_TWINS: Record<string, string> = {
    "grid-scroll-focused": "Window Move Center",
    "window-close": "Window Close",
    "window-toggle-fullscreen": "Window Fullscreen",
    "window-maximize-to-edges": "Window Maximize",
    "desktop-next": "Switch to Next Desktop",
    "desktop-previous": "Switch to Previous Desktop",
    "overview": "Overview",
};

function twinOf(klassName: string): string|undefined {
    const desktop = /^desktop-(\d+)$/.exec(klassName);
    return desktop !== null ? "Switch to Desktop " + desktop[1] : KWIN_TWINS[klassName];
}

// what Klass gave to KWin's actions, kept in ~/.config/klass-twins.conf: "action name~key.key|action name~key" (Qt key codes)
function readTwinRecord(): Map<string, number[]> {
    const record = new Map<string, number[]>();
    for (const entry of String(twinStore.given ?? "").split("|")) {
        const [name, keys] = entry.split("~");
        if (name && keys) {
            record.set(name, keys.split(".").map(Number).filter(key => key > 0));
        }
    }
    return record;
}

function writeTwinRecord(record: Map<string, number[]>) {
    const text = Array.from(record).filter(([, keys]) => keys.length > 0).map(([name, keys]) => name + "~" + keys.join(".")).join("|");
    if (text !== twinStore.given) {
        twinStore.given = text;
        twinStore.sync();
    }
}

function plainKeys(keys: any): number[] {
    const result: number[] = [];
    for (let i = 0; i < (keys?.length ?? 0); i++) {
        const key = Number(typeof keys[i] === "object" && keys[i] !== null ? keys[i].value : keys[i]);
        if (key > 0) {
            result.push(key);
        }
    }
    return result;
}

function sameKeys(a: number[], b: number[]) {
    return a.length === b.length && a.every(key => b.includes(key));
}

// gives the twins their keys; keys that another action uses are never taken
function syncTwins(klassKeys: Map<string, number[]>, isDestroyed: () => boolean, done: () => void) {
    kglobalshortcutsrc.sync();
    kglobalaccel.call("/component/kwin", KGlobalAccel.componentIface, "shortcutNames", [], [], (names: string[]|undefined) => {
        const existing = new Set(names ?? []);
        const pairs: [string, string][] = [];
        for (const [klassName] of klassKeys) {
            const twin = twinOf(klassName);
            if (twin !== undefined && existing.has(twin)) {
                pairs.push([klassName, twin]);
            }
        }
        const record = readTwinRecord();
        const next = (i: number) => {
            if (isDestroyed()) {
                return;
            }
            if (i >= pairs.length) {
                writeTwinRecord(record);
                done();
                return;
            }
            syncTwin(pairs[i][1], plainKeys(klassKeys.get(pairs[i][0])), record, () => next(i + 1));
        };
        next(0);
    });
}

// KWin's own default keys of an action, from ~/.config/kglobalshortcutsrc, read through a Settings object in main.qml
function kwinDefaultKeys(twin: string): number[]|undefined {
    const entry = kglobalshortcutsrc.value(twin, undefined);
    const fields: string[] = typeof entry === "string" ? [entry] : Array.from(entry ?? []);
    if (fields.length < 2) {
        return undefined;
    }
    const keys: number[] = [];
    for (const text of String(fields[1]).split("\t")) {
        const key = parseKeySequence(text.trim());
        if (key !== undefined) {
            keys.push(key);
        }
    }
    return keys;
}

function syncTwin(twin: string, wanted: number[], record: Map<string, number[]>, done: () => void) {
    const id = ["kwin", twin, "", ""];
    KGlobalAccel.call("shortcut", ["as"], [id], (current: number[]|undefined) => {
        if (current === undefined) {
            done();
            return;
        }
        const now = plainKeys(current);
        const given = record.get(twin) ?? [];
        const base = given.length > 0 && given.every(key => now.includes(key)) ? now.filter(key => !given.includes(key)) : now;
        if (!sameKeys(base, kwinDefaultKeys(twin) ?? [])) {
            record.delete(twin);
            done();
            return;
        }
        const candidates = wanted.filter((key, i) => !base.includes(key) && wanted.indexOf(key) === i).slice(0, Math.max(0, 4 - base.length));
        const free: number[] = [];
        const check = (i: number) => {
            if (i < candidates.length) {
                KGlobalAccel.call("getGlobalShortcutsByKey", ["i"], [candidates[i]], (infos: string[][]|undefined) => {
                    const taken = infos === undefined || Array.from(infos).some(info => String(info[2]) !== KGlobalAccel.component && !(String(info[2]) === "kwin" && String(info[0]) === twin));
                    if (!taken) {
                        free.push(candidates[i]);
                    }
                    check(i + 1);
                });
                return;
            }
            if (free.length > 0) {
                record.set(twin, free);
            } else {
                record.delete(twin);
            }
            const keys = base.concat(free);
            if (!sameKeys(keys, now)) {
                log("twin", twin, "gets", free.length, "key(s)");
                KGlobalAccel.call("setForeignShortcut", ["as", "ai"], [id, keys]);
            }
            done();
        };
        check(0);
    });
}

// actions that were taken out, so they don't linger on Plasma's Shortcuts page
const RETIRED_ACTIONS: string[] = [];

function removeOldShortcuts() {
    for (const name of RETIRED_ACTIONS) {
        KGlobalAccel.call("unregister", ["s", "s"], [KGlobalAccel.component, name]);
    }
    kglobalaccel.call("/component/kwin", KGlobalAccel.componentIface, "shortcutNames", [], [], (names: string[]|undefined) => {
        for (const name of names ?? []) {
            if (name.startsWith("klass-")) {
                KGlobalAccel.call("unregister", ["s", "s"], ["kwin", name]);
            }
        }
    });
}
