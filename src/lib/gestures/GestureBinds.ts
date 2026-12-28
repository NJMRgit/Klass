// the touchpad gesture binds (the `gestureBinds` setting), one per line like `pointerBinds`:
//   <modifiers>+<fingers>+<trigger>=<action>[@<step or "once">]
//   3+SwipeHorizontal=view-scroll        4+SwipeLeft=column-move-left        Meta+4+SwipeRight=focus-right@200
//   MouseBack+3+SwipeLeft=focus-left   (a held mouse button as a modifier)
// The compiled effects (effect-cpp/common/GestureBinds.h) read the same text and must agree with this parser.
namespace GestureBinds {
    export const DEFAULT = defaultGestureBinds;

    export const DEFAULT_THRESHOLD = 100;
    // keyboard modifiers, then mouse buttons held while the fingers swipe (the names pointerBinds uses)
    const MODIFIERS = ["Meta", "Ctrl", "Alt", "Shift", "MouseLeft", "MouseRight", "MouseMiddle", "MouseBack", "MouseForward"];
    const DIRECTIONS = ["Left", "Right", "Up", "Down"];
    const AXES = ["Horizontal", "Vertical"];
    const PINCHES = ["In", "Out"];

    // follow the fingers (the view, the desktops, the overview) instead of running once
    export type Continuous = "view-scroll" | "desktop-switch" | "overview" | "window-drag";

    export interface Bind {
        fingers: number;
        modifiers: string[];
        trigger: string;           // Left, Right, Up, Down, Horizontal, Vertical, "" (any direction) for swipes, PinchIn, PinchOut
        action: string;            // what runs: a continuous name or a Klass key action
        continuous: Continuous | null;
        step: number;              // discrete: repeat every this many units of travel (0: once per swipe)
    }

    export interface Result {
        binds: Bind[];
        errors: string[];
    }

    // the actions that only the effects trigger, not meant to be bound
    const INTERNAL_ACTIONS = new Set([
        "gesture-hint-consume-left", "gesture-hint-consume-right", "gesture-hint-move-up", "gesture-hint-move-down",
        "gesture-hint-clear", "window-drag-toggle-floating", "focus-output-at-pointer", "focus-under-pointer",
        "pointer-shortcut", "view-scroll-pointer",
    ]);

    function isInternalAction(name: string) {
        return name.startsWith("gesture-hint-") || INTERNAL_ACTIONS.has(name);
    }

    let actionNames: Set<string> | null = null;

    export function validActions(): Set<string> {
        if (actionNames === null) {
            const empty: any = {};
            actionNames = new Set<string>();
            for (const binding of getKeyBindings(empty, empty)) {
                if (!isInternalAction(binding.name)) {
                    actionNames.add(binding.name);
                }
            }
            for (const binding of getNumKeyBindings(empty, empty)) {
                for (let i = 1; i <= (binding.count ?? 12); i++) {
                    const name = binding.name.replace("{}", String(i));
                    if (!isInternalAction(name)) {
                        actionNames.add(name);
                    }
                }
            }
        }
        return actionNames;
    }

    function continuousName(action: string, axis: boolean): Continuous | null {
        if (action === "view-scroll" || action === "desktop-switch" || action === "window-drag") {
            return action;
        }
        // "overview" is also a key action (toggle): an axis trigger follows the fingers, a direction toggles
        if (action === "overview" && axis) {
            return "overview";
        }
        return null;
    }

    export function parse(text: string, isAction: (name: string) => boolean = name => validActions().has(name)): Result {
        const binds: Bind[] = [];
        const errors: string[] = [];
        const seen = new Set<string>();
        for (const raw of text.split(/[;\r\n]/)) {
            const line = raw.trim();
            if (line === "" || line.startsWith("#")) {
                continue;
            }
            const equals = line.indexOf("=");
            if (equals < 0) {
                errors.push(`${line}: no "=" (expected <fingers>+<trigger>=<action>)`);
                continue;
            }
            const keys = line.substring(0, equals).split("+").map(key => key.trim());
            let action = line.substring(equals + 1).trim();
            let stepText = "";
            const at = action.indexOf("@");
            if (at >= 0) {
                stepText = action.substring(at + 1).trim();
                action = action.substring(0, at).trim();
            }
            const trigger = keys.pop() ?? "";
            const fingersText = keys.pop() ?? "";
            const modifiers = keys;
            const pinch = trigger.startsWith("Pinch");
            if (!pinch && !trigger.startsWith("Swipe")) {
                errors.push(`${line}: unknown trigger "${trigger}" (SwipeLeft, SwipeRight, SwipeUp, SwipeDown, SwipeHorizontal, SwipeVertical, PinchIn, PinchOut)`);
                continue;
            }
            const name = pinch ? trigger : trigger.substring("Swipe".length);
            const axis = !pinch && AXES.includes(name);
            // a plain "Swipe" goes in any direction (no axis lock): the window-drag trigger
            const any = !pinch && name === "";
            if (pinch ? !PINCHES.includes(trigger.substring("Pinch".length)) : (!axis && !any && !DIRECTIONS.includes(name))) {
                errors.push(`${line}: unknown trigger "${trigger}"`);
                continue;
            }
            const fingers = Number(fingersText);
            if (!/^[0-9]+$/.test(fingersText) || !Number.isFinite(fingers) || fingers < 3 || fingers > 5) {
                errors.push(`${line}: the finger count (3 to 5) must come right before ${trigger}`);
                continue;
            }
            const badModifier = modifiers.find(modifier => !MODIFIERS.includes(modifier));
            if (badModifier !== undefined) {
                errors.push(`${line}: unknown modifier "${badModifier}" (Meta, Ctrl, Alt, Shift, MouseLeft, MouseRight, MouseMiddle, MouseBack, MouseForward)`);
                continue;
            }
            if (action === "overview-toggle") {
                action = "overview";
            }
            const continuous = continuousName(action, axis);
            let step = 0;
            if (stepText !== "") {
                if (continuous !== null) {
                    errors.push(`${line}: "${action}" follows the fingers, it takes no @step`);
                    continue;
                }
                if (stepText !== "once") {
                    const stepValue = Number(stepText);
                    if (!/^[0-9]+$/.test(stepText) || !Number.isFinite(stepValue) || stepValue < 1 || stepValue > 100000) {
                        errors.push(`${line}: the step after @ must be a number of units above 0 or "once"`);
                        continue;
                    }
                    step = stepValue;
                }
            }
            if (continuous === null && !isAction(action)) {
                errors.push(`${line}: unknown action "${action}"`);
                continue;
            }
            if (continuous === "window-drag" ? !any : (continuous !== null && !axis)) {
                errors.push(`${line}: "${action}" follows the fingers, use ${continuous === "window-drag" ? "Swipe (any direction)" : "SwipeHorizontal or SwipeVertical"}`);
                continue;
            }
            if (any && continuous === null) {
                errors.push(`${line}: a swipe in any direction can only drag the window (window-drag); the other actions need a direction`);
                continue;
            }
            if (continuous !== "window-drag" && ((continuous === "view-scroll" && name !== "Horizontal") || (continuous !== null && continuous !== "view-scroll" && name !== "Vertical"))) {
                errors.push(`${line}: "${action}" needs ${continuous === "view-scroll" ? "SwipeHorizontal" : "SwipeVertical"}`);
                continue;
            }
            const sortedModifiers = MODIFIERS.filter(modifier => modifiers.includes(modifier));
            const id = `${sortedModifiers.join("+")}+${fingers}+${name === "" ? "Any" : name}`;
            if (seen.has(id)) {
                errors.push(`${line}: ${fingers}+${trigger} is bound twice, this line is ignored`);
                continue;
            }
            seen.add(id);
            binds.push({ fingers: fingers, modifiers: sortedModifiers, trigger: name, action, continuous, step });
        }
        return { binds, errors };
    }

    // the old on/off switches keep working: one that is off drops the default line of its gesture
    export function migrate(text: string, scroll: boolean, desktopSwitch: boolean, overview: boolean): string {
        const off = new Set<string>();
        if (!scroll) {
            off.add("view-scroll");
        }
        if (!desktopSwitch) {
            off.add("desktop-switch");
        }
        if (!overview) {
            off.add("overview");
        }
        if (off.size === 0) {
            return text;
        }
        return text.split(/[;\r\n]/).filter(raw => {
            const equals = raw.indexOf("=");
            const action = equals < 0 ? "" : raw.substring(equals + 1).trim();
            const trigger = equals < 0 ? "" : raw.substring(0, equals).trim();
            return !(off.has(action) && /Swipe(Horizontal|Vertical)$/.test(trigger));
        }).join("\n");
    }

    export function effective(config: { gestureBinds: string, gestureScroll: boolean, gestureDesktopSwitch: boolean, gestureOverview: boolean }): Result {
        return parse(migrate(config.gestureBinds, config.gestureScroll, config.gestureDesktopSwitch, config.gestureOverview));
    }

    // what the QML handlers have to register with KWin so that it hands the swipes to the script: kind s (view scroll),
    // d (desktop switch), o (overview) at a finger count and a direction
    export function handlers(binds: Bind[]): { f: number, d: string, k: string }[] {
        const out: { f: number, d: string, k: string }[] = [];
        for (const bind of binds) {
            if (bind.continuous === null) {
                continue;
            }
            const directions = bind.continuous === "view-scroll" ? ["l", "r"] : bind.continuous === "window-drag" ? ["l", "r", "u", "d"] : ["u", "d"];
            const kind = bind.continuous === "view-scroll" ? "s" : bind.continuous === "desktop-switch" ? "d" : bind.continuous === "window-drag" ? "w" : "o";
            for (const direction of directions) {
                out.push({ f: bind.fingers, d: direction, k: kind });
            }
        }
        return out;
    }
}
