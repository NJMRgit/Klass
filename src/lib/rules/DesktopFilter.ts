class DesktopFilter {
    private readonly desktopRegex: RegExp | null; // null means all desktops

    constructor(desktopsConfig: string) {
        this.desktopRegex = DesktopFilter.parseDesktopConfig(desktopsConfig);
    }

    public shouldWorkOnDesktop(kwinDesktop: KwinDesktop): boolean {
        if (this.desktopRegex === null) {
            return true; // Work on all desktops
        }
        if (!RustRegex.isSafeText(kwinDesktop.name)) {
            return false;
        }
        try {
            return this.desktopRegex.test(kwinDesktop.name);
        } catch (error: any) {
            log("tiledDesktops regex failed:", error);
            return true;
        }
    }

    private static parseDesktopConfig(config: string): RegExp | null {
        const trimmed = config.trim();

        if (trimmed.length === 0) {
            return null; // Empty config means work on all desktops
        }

        try {
            return RustRegex.compileJs(`^${trimmed}$`);
        } catch (e) {
            notificationInvalidTiledDesktops.sendEvent();
            const shown = trimmed.length > 120 ? trimmed.substring(0, 120) + "..." : trimmed;
            log(`Invalid regex pattern in tiledDesktops config: ${shown}. Working on all desktops.`);
            return null; // Invalid regex means work on all desktops as fallback
        }
    }
}
