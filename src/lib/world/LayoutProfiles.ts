// niri's per-workspace and per-output `layout {}`: global layout, then the output's, then the desktop's; the later one
// wins field by field
// the settings are JSON objects of Klass's own config keys: desktopLayouts by desktop name, outputOverrides by output
// (connector or "Make Model Serial"); only the keys of niri's LayoutPart count
interface LayoutProfile {
    desktop: Desktop.Config;
    layout: LayoutConfig;
    presetWidths: { cycle: (column: Column, forwards: boolean) => void, getWidths: (minWidth: number, maxWidth: number, tilingAreaWidth: number) => number[] };
    presetHeights: { getOrdered: (tilingAreaHeight: number) => number[] };
    columnResizer: Actions.ColumnResizer;
    defaultColumnWidth: ((tilingAreaWidth: number) => number) | null;
    look: WindowDecorationRule | null;
    fullscreenBackdropColor: string | undefined;
    backgroundColor: string | undefined;
}

class LayoutProfiles {
    public static readonly KEYS = /^(gapsInnerHorizontal|gapsInnerVertical|gapsOuter(Top|Bottom|Left|Right)|presetWidths|presetHeights|defaultColumnWidth|scrolling(Lazy|Centered|Grouped|OnOverflow)|alwaysCenterSingleColumn|maximizeSingleColumn|tabbedColumnsByDefault|tabIndicator(?!Style|Bar|Title).*|focusRing.*|border.*|shadow.*|backgroundColor|fullscreenBackdropColor)$/;
    private static readonly LOOK_BANDS = ["focusRing", "border"] as const;

    private readonly base: LayoutProfile;
    private readonly desktops = new Map<string, Record<string, any>>();
    private readonly outputs: { id: string, layout: Record<string, any> }[] = [];
    private readonly cache = new Map<string, LayoutProfile>();

    constructor(private readonly config: Config, private readonly build: (config: Config) => LayoutProfile) {
        this.base = build(config);
        const desktopLayouts = LayoutProfiles.parseObject(config.desktopLayouts);
        for (const name of Object.keys(desktopLayouts)) {
            this.desktops.set(name.toLowerCase(), this.pick(desktopLayouts[name]));
        }
        const outputOverrides = LayoutProfiles.parseObject(config.outputOverrides);
        for (const id of Object.keys(outputOverrides)) {
            const entry = outputOverrides[id];
            if (entry !== null && typeof entry === "object") {
                this.outputs.push({ id: id.toLowerCase(), layout: this.pick(entry.layout) });
            }
        }
    }

    public static parseObject(text: string): Record<string, any> {
        if (text.trim() === "") {
            return {};
        }
        try {
            const parsed = JSON.parse(text);
            return parsed !== null && typeof parsed === "object" && !Array.isArray(parsed) ? parsed : {};
        } catch (error: any) {
            log("failed to parse a layout override:", error);
            return {};
        }
    }

    // a value of the wrong type (defaultColumnWidth: 0.5, a gap given as text) would break the layout code: it is ignored
    private pick(layout: any): Record<string, any> {
        const result: Record<string, any> = {};
        if (!LayoutProfiles.isPlainObject(layout)) {
            return result;
        }
        const base = this.config as any;
        for (const key of Object.keys(layout)) {
            if (!LayoutProfiles.KEYS.test(key)) {
                continue;
            }
            const value = LayoutProfiles.validValue(key, layout[key], base[key]);
            if (value !== LayoutProfiles.INVALID) {
                result[key] = value;
            }
        }
        return result;
    }

    private static readonly INVALID = Symbol("invalid layout override value");

    private static isPlainObject(value: unknown): value is Record<string, any> {
        return value !== null && typeof value === "object" && !Array.isArray(value);
    }

    // checks one override field against the type and range of the global setting; an invalid field keeps the global one
    private static validValue(key: string, value: unknown, base: unknown): any {
        if (base === undefined) {
            return LayoutProfiles.INVALID;
        }
        if (typeof base === "boolean") {
            return typeof value === "boolean" ? value : LayoutProfiles.INVALID;
        }
        if (typeof base === "number") {
            if (typeof value !== "number" || !Number.isFinite(value)) {
                return LayoutProfiles.INVALID;
            }
            const limit = 100000;
            if (/^(gapsInner|gapsOuter)/.test(key)) {
                return value >= 0 && value <= limit ? value : LayoutProfiles.INVALID;
            }
            if (key === "tabIndicatorLength") {
                return value >= 0 && value <= 2 ? value : LayoutProfiles.INVALID;
            }
            if (key === "tabIndicatorGap" || key === "shadowOffsetX" || key === "shadowOffsetY" || key === "shadowSpread") {
                return value >= -limit && value <= limit ? value : LayoutProfiles.INVALID;
            }
            if (/^(tabIndicator(width|gapsBetweenTabs|cornerRadius)|focusRingWidth|borderWidth|shadowSoftness)$/.test(key)) {
                return value >= 0 && value <= limit ? value : LayoutProfiles.INVALID;
            }
            return value >= -limit && value <= limit ? value : LayoutProfiles.INVALID;
        }
        if (typeof base === "string") {
            if (typeof value !== "string" || value.length > 4096) {
                return LayoutProfiles.INVALID;
            }
            if (key === "presetWidths" || key === "presetHeights") {
                const parts = value.split(",").map(part => part.trim());
                if (parts.length === 0 || parts.some(part => {
                    if (part === "") {
                        return true;
                    }
                    try {
                        PresetWidths.parseWidth(part, 0);
                        return false;
                    } catch (error: any) {
                        return true;
                    }
                })) {
                    return LayoutProfiles.INVALID;
                }
                return parts.join(", ");
            }
            if (key === "defaultColumnWidth") {
                const trimmed = value.trim();
                if (trimmed === "") {
                    return "";
                }
                try {
                    PresetWidths.parseWidth(trimmed, 0);
                    return trimmed;
                } catch (error: any) {
                    return LayoutProfiles.INVALID;
                }
            }
            return value;
        }
        if (Array.isArray(base)) {
            if (!Array.isArray(value) || value.length !== base.length) {
                return LayoutProfiles.INVALID;
            }
            for (let i = 0; i < value.length; i++) {
                if (typeof value[i] !== typeof base[i] || (typeof value[i] === "number" && !Number.isFinite(value[i]))) {
                    return LayoutProfiles.INVALID;
                }
            }
            return value.slice();
        }
        return LayoutProfiles.INVALID;
    }

    public isEmpty() {
        return this.desktops.size === 0 && this.outputs.length === 0;
    }

    public getBase() {
        return this.base;
    }

    public resolve(desktopName: string, outputIds: string[]): LayoutProfile {
        if (this.isEmpty()) {
            return this.base;
        }
        const ids = outputIds.map(id => id.toLowerCase());
        const key = desktopName.toLowerCase() + "|" + ids.join("|");
        const cached = this.cache.get(key);
        if (cached !== undefined) {
            return cached;
        }
        let merged: Record<string, any> = {};
        for (const output of this.outputs) {
            if (ids.includes(output.id)) {
                merged = Object.assign(merged, output.layout);
                break;
            }
        }
        merged = Object.assign(merged, this.desktops.get(desktopName.toLowerCase()) ?? {});
        let profile = this.base;
        if (Object.keys(merged).length > 0) {
            profile = this.build(Object.assign({}, this.config, merged));
            profile.look = LayoutProfiles.lookOf(merged);
            profile.fullscreenBackdropColor = merged["fullscreenBackdropColor"];
            profile.backgroundColor = merged["backgroundColor"];
        }
        this.cache.set(key, profile);
        return profile;
    }

    public hasLooks() {
        const sets = [...this.desktops.values(), ...this.outputs.map(output => output.layout)];
        return sets.some(set => Object.keys(set).some(key => /^(focusRing|border|shadow|tabIndicator(Active|Inactive|Urgent)|fullscreenBackdrop)/.test(key)));
    }

    private static lookOf(set: Record<string, any>): WindowDecorationRule | null {
        const rule: Record<string, any> = {};
        const take = (group: string, prefix: string, fields: string[]) => {
            const out: Record<string, any> = {};
            for (const field of fields) {
                const value = set[prefix + field.charAt(0).toUpperCase() + field.slice(1)];
                if (value !== undefined) {
                    out[field] = value;
                }
            }
            if (Object.keys(out).length > 0) {
                rule[group] = out;
            }
        };
        const bandFields = ["enabled", "width", "useAccent", "activeColor", "inactiveColor", "urgentColor", "activeGradient", "inactiveGradient", "urgentGradient"];
        for (const band of LayoutProfiles.LOOK_BANDS) {
            take(band, band, bandFields);
        }
        take("shadow", "shadow", ["enabled", "offsetX", "offsetY", "softness", "spread", "drawBehindWindow", "color", "inactiveColor"]);
        take("tabIndicator", "tabIndicator", ["activeColor", "inactiveColor", "urgentColor", "activeGradient", "inactiveGradient", "urgentGradient"]);
        if (set["fullscreenBackdropColor"] !== undefined) {
            rule["fullscreenBackdropColor"] = set["fullscreenBackdropColor"];
        }
        return Object.keys(rule).length === 0 ? null : rule as WindowDecorationRule;
    }

    public static outputIds(screen: Output | undefined, name: string): string[] {
        const ids = [name];
        const s = screen as any;
        if (s !== undefined && s !== null && (s.manufacturer || s.model || s.serialNumber)) {
            ids.push([s.manufacturer, s.model, s.serialNumber].map(part => part ? String(part) : "Unknown").join(" "));
        }
        return ids;
    }
}
