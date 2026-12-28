// what a rule or an exclude line matches (niri's match / exclude lines); all conditions of one line must hold; `class`
// and `caption` are Klass's own regexes, `appId` and `title` are Rust regexes (see RustRegex)
interface WindowMatch {
    class?: string | undefined;
    caption?: string | undefined;
    appId?: string;
    title?: string;
    isFloating?: boolean;
    isActive?: boolean;
    isFocused?: boolean;
    isActiveInColumn?: boolean;
    isUrgent?: boolean;
    isWindowCastTarget?: boolean;
    atStartup?: boolean;
}

// niri's default-floating-position: x and y are measured from the corner or edge `relativeTo` names
interface FloatingPositionRule {
    x: number;
    y: number;
    relativeTo?: "top-left" | "top-right" | "bottom-left" | "bottom-right" | "top" | "bottom" | "left" | "right";
}

// the look fields are those of WindowDecorationRule (Klass.ts); a missing field means the global setting
interface WindowRule extends WindowMatch, WindowDecorationRule {
    tile?: boolean;
    width?: string;
    height?: string;
    fullscreen?: boolean;
    maximized?: boolean;
    maximizedToEdges?: boolean;
    focused?: boolean;
    workspace?: string;
    columnDisplay?: "normal" | "tabbed";
    floatingPosition?: FloatingPositionRule;
    minWidth?: number;
    minHeight?: number;
    maxWidth?: number;
    maxHeight?: number;
    opacity?: number;
    exclude?: WindowMatch[];
}

// Window rules from the simple fields of the settings dialog: one entry per line.
function splitRuleList(text: string) {
    return text.split("\n").map(item => item.trim()).filter(item => item !== "");
}

function getSimpleWindowRules(floatClasses: string, tileClasses: string, columnWidthRules: string): WindowRule[] {
    const rules: WindowRule[] = [];
    for (const entry of splitRuleList(columnWidthRules)) {
        const separator = entry.lastIndexOf("=");
        if (separator <= 0 || separator === entry.length - 1) {
            log("invalid column width rule:", entry);
            continue;
        }
        rules.push({
            class: entry.slice(0, separator).trim(),
            caption: undefined,
            width: entry.slice(separator + 1).trim(),
        });
    }
    for (const windowClass of splitRuleList(floatClasses)) {
        rules.push({ class: windowClass, caption: undefined, tile: false });
    }
    for (const windowClass of splitRuleList(tileClasses)) {
        rules.push({ class: windowClass, caption: undefined, tile: true });
    }
    return rules;
}


// Schema validation of window rules: JSON from kwinrc or from niri's importer is untrusted input. A malformed field
// (null where an object belongs, a number where a regex string belongs, ...) used to throw in resolve() and stop all
// window handling, or turn an invalid matcher into one that matches every window. Invalid rules are dropped as a whole.
namespace WindowRuleValidator {
    function isPlainObject(value: unknown): value is Record<string, any> {
        return value !== null && typeof value === "object" && !Array.isArray(value);
    }

    const stringMatcherFields = ["class", "caption", "appId", "title"] as const;
    const booleanMatcherFields = [
        "isFloating", "isActive", "isFocused", "isActiveInColumn", "isUrgent", "isWindowCastTarget", "atStartup",
    ] as const;
    const stringRuleFields = ["width", "height", "workspace", "fullscreenBackdropColor"] as const;
    const booleanRuleFields = [
        "tile", "fullscreen", "maximized", "maximizedToEdges", "focused", "floating",
        "drawBorderWithBackground", "babaIsFloat", "tiledState",
    ] as const;
    const numberRuleFields = [
        "minWidth", "minHeight", "maxWidth", "maxHeight", "opacity", "cornerRadius",
    ] as const;
    const positions = ["top-left", "top-right", "bottom-left", "bottom-right", "top", "bottom", "left", "right"];
    const styleFieldTypes: Record<string, Record<string, string>> = {
        focusRing: {
            enabled: "boolean", width: "number", useAccent: "boolean",
            activeColor: "string", inactiveColor: "string", urgentColor: "string",
            activeGradient: "string", inactiveGradient: "string", urgentGradient: "string",
        },
        border: {
            enabled: "boolean", width: "number", useAccent: "boolean",
            activeColor: "string", inactiveColor: "string", urgentColor: "string",
            activeGradient: "string", inactiveGradient: "string", urgentGradient: "string",
        },
        shadow: {
            enabled: "boolean", offsetX: "number", offsetY: "number", softness: "number", spread: "number",
            drawBehindWindow: "boolean", color: "string", inactiveColor: "string",
        },
        tabIndicator: {
            activeColor: "string", inactiveColor: "string", urgentColor: "string",
            activeGradient: "string", inactiveGradient: "string", urgentGradient: "string",
        },
    };

    function hasOwn(object: Record<string, any>, key: string) {
        return Object.prototype.hasOwnProperty.call(object, key);
    }

    function validValue(type: string, value: unknown) {
        if (type === "string") {
            return typeof value === "string";
        }
        if (type === "boolean") {
            return typeof value === "boolean";
        }
        return typeof value === "number" && Number.isFinite(value);
    }

    function normalizeMatch(raw: unknown): WindowMatch | null {
        if (!isPlainObject(raw)) {
            return null;
        }
        const match: any = {};
        for (const key of stringMatcherFields) {
            if (!hasOwn(raw, key) || raw[key] === undefined) {
                continue;
            }
            if (typeof raw[key] !== "string") {
                return null;
            }
            match[key] = raw[key];
        }
        for (const key of booleanMatcherFields) {
            if (!hasOwn(raw, key) || raw[key] === undefined) {
                continue;
            }
            if (typeof raw[key] !== "boolean") {
                return null;
            }
            match[key] = raw[key];
        }
        return reorder(raw, match);
    }

    // keep the key order of the input: niri2klass.py output is compared as JSON text
    function reorder<T extends Record<string, any>>(source: Record<string, any>, ordered: T): T {
        const result: Record<string, any> = {};
        for (const key of Object.keys(source)) {
            if (Object.prototype.hasOwnProperty.call(ordered, key) && ordered[key] !== undefined) {
                result[key] = ordered[key];
            }
        }
        for (const key of Object.keys(ordered)) {
            if (!Object.prototype.hasOwnProperty.call(result, key) && ordered[key] !== undefined) {
                result[key] = ordered[key];
            }
        }
        return result as T;
    }

    function normalizeStyle(name: string, raw: unknown): Record<string, any> | null {
        if (!isPlainObject(raw)) {
            return null;
        }
        const types = styleFieldTypes[name];
        const style: Record<string, any> = {};
        for (const key of Object.keys(raw)) {
            if (!hasOwn(types, key) || raw[key] === undefined) {
                continue;
            }
            if (!validValue(types[key], raw[key])) {
                return null;
            }
            style[key] = raw[key];
        }
        return style;
    }

    export function normalize(raw: unknown): WindowRule | null {
        if (!isPlainObject(raw)) {
            return null;
        }
        const rule: any = normalizeMatch(raw);
        if (rule === null) {
            return null;
        }
        for (const key of stringRuleFields) {
            if (!hasOwn(raw, key) || raw[key] === undefined) {
                continue;
            }
            if (typeof raw[key] !== "string") {
                return null;
            }
            rule[key] = raw[key];
        }
        for (const key of booleanRuleFields) {
            if (!hasOwn(raw, key) || raw[key] === undefined) {
                continue;
            }
            if (typeof raw[key] !== "boolean") {
                return null;
            }
            rule[key] = raw[key];
        }
        for (const key of numberRuleFields) {
            if (!hasOwn(raw, key) || raw[key] === undefined) {
                continue;
            }
            if (typeof raw[key] !== "number" || !Number.isFinite(raw[key])) {
                return null;
            }
            rule[key] = raw[key];
        }
        if (hasOwn(raw, "columnDisplay") && raw.columnDisplay !== undefined) {
            if (raw.columnDisplay !== "normal" && raw.columnDisplay !== "tabbed") {
                return null;
            }
            rule.columnDisplay = raw.columnDisplay;
        }
        if (hasOwn(raw, "floatingPosition") && raw.floatingPosition !== undefined) {
            if (!isPlainObject(raw.floatingPosition)) {
                return null;
            }
            const position = raw.floatingPosition;
            if (typeof position.x !== "number" || !Number.isFinite(position.x) ||
                typeof position.y !== "number" || !Number.isFinite(position.y)) {
                return null;
            }
            if (position.relativeTo !== undefined &&
                (typeof position.relativeTo !== "string" || !positions.includes(position.relativeTo))) {
                return null;
            }
            rule.floatingPosition = { x: position.x, y: position.y };
            if (position.relativeTo !== undefined) {
                rule.floatingPosition.relativeTo = position.relativeTo;
            }
        }
        for (const key of Object.keys(styleFieldTypes)) {
            if (!hasOwn(raw, key) || raw[key] === undefined) {
                continue;
            }
            const style = normalizeStyle(key, raw[key]);
            if (style === null) {
                return null;
            }
            rule[key] = style;
        }
        if (hasOwn(raw, "exclude") && raw.exclude !== undefined) {
            if (!Array.isArray(raw.exclude)) {
                return null;
            }
            const excludes: WindowMatch[] = [];
            for (const item of raw.exclude) {
                const exclude = normalizeMatch(item);
                if (exclude === null) {
                    return null;
                }
                excludes.push(exclude);
            }
            rule.exclude = excludes;
        }
        return reorder(raw, rule) as WindowRule;
    }
}
