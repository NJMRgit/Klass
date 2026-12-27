// like niri, every output has a strip of columns of its own; a desktop of Kiri is a KWin desktop on one output
class DesktopManager {
    private readonly desktops: Map<string, Desktop>;
    private forcedOutputName: string | null = null;
    private lastFocusedOutputName: string | null = null;
    // KWin builds the list of screens at every read: it is read again when the outputs change
    private screenList: Output[] = [];
    private screenChangedAt = -Infinity;
    private kwinActivities: Set<string>;
    private kwinDesktops: Set<KwinDesktop>;

    constructor(
        private readonly pinManager: PinManager,
        private readonly profiles: LayoutProfiles,
        private readonly focusPasser: FocusPassing.Passer,
        private readonly desktopFilter: DesktopFilter,
        private readonly getFocusedOutputName: () => string | null = () => null,
    ) {
        this.pinManager = pinManager;
        this.desktops = new Map();
        this.kwinActivities = new Set(Workspace.activities);
        this.kwinDesktops = new Set(Workspace.desktops);
        this.screenList = Workspace.screens;
        this.rememberIdentities();
    }

    // like niri, an output that comes back is the same one when its make, model and serial are: a dock or a hub may give
    // the connector another name (DP-5 then DP-7)
    private readonly identities = new Map<string, string>();

    private rememberIdentities() {
        for (const screen of this.screenList) {
            const ids = LayoutProfiles.outputIds(screen, screen.name);
            if (ids.length > 1) {
                this.identities.set(screen.name, ids[1]);
            }
        }
    }

    // the output that is the one called `name` before, under another name: only a new name, and only a single one
    private renamedOutput(name: string, screens: Output[], newNames: Set<string>) {
        const identity = this.identities.get(name);
        if (identity === undefined) {
            return null;
        }
        const found = screens.filter(screen => newNames.has(screen.name) && LayoutProfiles.outputIds(screen, screen.name)[1] === identity);
        return found.length === 1 ? found[0].name : null;
    }


    private hasScreen(name: string) {
        if (this.screenList.some(screen => screen.name === name)) {
            return true;
        }
        this.screenList = Workspace.screens;
        return this.screenList.some(screen => screen.name === name);
    }

    public getOutputCount() {
        return this.screenList.length;
    }

    private existingOutputName(name: string | undefined) {
        if (name !== undefined && this.hasScreen(name)) {
            return name;
        }
        return this.activeOutputName();
    }

    private activeOutputName() {
        const wanted = this.forcedOutputName ?? this.getFocusedOutputName();
        if (wanted !== null && this.hasScreen(wanted)) {
            return wanted;
        }
        const active = Workspace.activeScreen;
        const screens = this.screenList;
        if (active !== undefined && active !== null && (screens.length === 0 || this.hasScreen(active.name))) {
            return active.name;
        }
        return screens.length > 0 ? screens[0].name : "";
    }

    public getActiveOutputName() {
        return this.activeOutputName();
    }

    public setForcedOutput(outputName: string | null) {
        this.forcedOutputName = outputName;
    }

    public getForcedOutputName() {
        return this.forcedOutputName;
    }

    // the output that had the focus last, as the focus changes; a new window that KWin has activated already is not it
    public rememberFocusedOutput(outputName: string | null) {
        this.lastFocusedOutputName = outputName;
    }

    // where a new window goes: niri opens it on the focused monitor, not on the one under the pointer (KWin's pick).
    // null when the focused output is not known or the window is where it should be.
    public outputForNewWindow(kwinClient: KwinClient) {
        if (this.screenList.length < 2) {
            return null;
        }
        let name: string | null = this.forcedOutputName;
        if (name === null) {
            name = (Workspace.activeWindow !== null && Workspace.activeWindow !== kwinClient ? this.getFocusedOutputName() : null) ?? this.lastFocusedOutputName;
        }
        if (name === null || !this.hasScreen(name) || kwinClient.output?.name === name) {
            return null;
        }
        return name;
    }

    private resolveScreen(outputName: string): Output {
        const found = this.screenList.find(screen => screen.name === outputName);
        if (found !== undefined) {
            return found;
        }
        this.screenList = Workspace.screens;
        return this.screenList.find(screen => screen.name === outputName) ?? Workspace.activeScreen ?? this.screenList[0];
    }


    public getDesktop(activity: string, kwinDesktop: KwinDesktop, outputName?: string) {
        if (!this.desktopFilter.shouldWorkOnDesktop(kwinDesktop)) {
            return undefined;
        }
        // KWin may still name a desktop it has just removed (the current desktop, or a window's) before it says so
        if (!Workspace.desktops.includes(kwinDesktop)) {
            return undefined;
        }
        const name = this.existingOutputName(outputName);
        const desktopKey = DesktopManager.getDesktopKey(activity, kwinDesktop, name);
        const desktop = this.desktops.get(desktopKey);
        if (desktop !== undefined) {
            return desktop;
        } else {
            return this.addDesktop(activity, kwinDesktop, name);
        }
    }

    public getOutputByName(name: string) {
        return this.resolveScreen(name);
    }

    // the focused output, as an output
    public getFocusedOutput() {
        return this.resolveScreen(this.activeOutputName());
    }

    // the KWin desktop shown on the focused output
    public getCurrentKwinDesktop() {
        return currentDesktopOn(this.getFocusedOutput());
    }

    public getCurrentDesktop() {
        return this.getDesktop(Workspace.currentActivity, this.getCurrentKwinDesktop());
    }

    public getDesktopInCurrentActivity(kwinDesktop: KwinDesktop, outputName?: string) {
        return this.getDesktop(Workspace.currentActivity, kwinDesktop, outputName);
    }

    public getDesktopForClient(kwinClient: KwinClient, outputName?: string) {
        if (kwinClient.desktops.length !== 1) {
            return undefined;
        }
        // KWin on 6.8 can start before kactivitymanagerd is up and then leaves every window's activities empty for the
        // session (workspace.currentActivity is ""): treat that like a window on all activities, which is the current one.
        // Requiring activities.length === 1 here left every window without a desktop and Kiri tiled nothing after login.
        const activity = kwinClient.activities.length === 1 ? kwinClient.activities[0] : kwinClient.activities.length === 0 ? Workspace.currentActivity : undefined;
        if (activity === undefined) {
            return undefined;
        }
        return this.getDesktop(activity, kwinClient.desktops[0], outputName ?? kwinClient.output?.name);
    }

    private addDesktop(activity: string, kwinDesktop: KwinDesktop, outputName: string) {
        const desktopKey = DesktopManager.getDesktopKey(activity, kwinDesktop, outputName);
        const desktop = new Desktop(
            kwinDesktop,
            this.pinManager,
            desktop => this.getProfile(desktop),
            outputName,
            () => this.resolveScreen(outputName),
            () => this.getOutputCount(),
            this.focusPasser,
        );
        desktop.onScreenChanged(this.screenChangedAt);
        this.desktops.set(desktopKey, desktop);
        return desktop;
    }

    // the outputs changed: the desktops made from now on (a returning output's) are settling too
    public onScreenChanged() {
        this.screenChangedAt = Date.now();
        for (const desktop of this.desktops.values()) {
            desktop.onScreenChanged(this.screenChangedAt);
        }
    }

    public getProfile(desktop: Desktop): LayoutProfile {
        if (this.profiles.isEmpty()) {
            return this.profiles.getBase();
        }
        const screen = this.screenList.find(item => item.name === desktop.outputName);
        return this.profiles.resolve(desktop.kwinDesktop.name, LayoutProfiles.outputIds(screen, desktop.outputName));
    }

    private static getDesktopKey(activity: string, kwinDesktop: KwinDesktop, outputName: string) {
        return activity + "|" + kwinDesktop.id + "|" + outputName;
    }

    public updateActivities() {
        const newActivities = new Set(Workspace.activities);
        for (const activity of this.kwinActivities) {
            if (!newActivities.has(activity)) {
                this.removeActivity(activity);
            }
        }
        this.kwinActivities = newActivities;
    }

    public updateDesktops() {
        const newDesktops = new Set(Workspace.desktops);
        for (const desktop of this.kwinDesktops) {
            if (!newDesktops.has(desktop)) {
                this.removeKwinDesktop(desktop);
            }
        }
        // KWin has already deleted a removed desktop when it says so, and its id can no longer be read: whatever still
        // points at a desktop that is gone goes too, or the next layout pass asks KWin about a dead object
        for (const [key, desktop] of Array.from(this.desktops)) {
            if (!newDesktops.has(desktop.kwinDesktop)) {
                desktop.destroy();
                this.desktops.delete(key);
            }
        }
        this.kwinDesktops = newDesktops;
    }


    // niri's focus-monitor-*: the output next to the active one in a direction. Like niri, only an output that overlaps
    // the active one in the other axis counts (side by side outputs are not above or below each other); the nearest wins
    public getOutputInDirection(fromName: string, dx: number, dy: number) {
        const areaOf = (screen: Output) => Workspace.clientArea(ClientAreaOption.ScreenArea, screen, currentDesktopOn(screen));
        const from = Workspace.screens.find(screen => screen.name === fromName);
        if (from === undefined) {
            return null;
        }
        const fromArea = areaOf(from);
        const origin = { x: fromArea.x + fromArea.width / 2, y: fromArea.y + fromArea.height / 2 };
        let best: Output | null = null;
        let bestAlong = Infinity;
        for (const screen of Workspace.screens) {
            if (screen === from) {
                continue;
            }
            const area = areaOf(screen);
            const along = (area.x + area.width / 2 - origin.x) * dx + (area.y + area.height / 2 - origin.y) * dy;
            const overlaps = dx !== 0
                ? area.y < fromArea.y + fromArea.height && area.y + area.height > fromArea.y
                : area.x < fromArea.x + fromArea.width && area.x + area.width > fromArea.x;
            if (along > 0 && overlaps && along < bestAlong) {
                bestAlong = along;
                best = screen;
            }
        }
        return best;
    }

    public getAdjacentOutput(fromName: string, step: 1 | -1) {
        const screens = Workspace.screens;
        const index = screens.findIndex(screen => screen.name === fromName);
        if (index < 0 || screens.length < 2) {
            return null;
        }
        return screens[(index + step + screens.length) % screens.length];
    }

    private moveAllColumns(from: Desktop, to: Desktop, home: string | undefined) {
        for (const column of from.grid.getColumns()) {
            if (home !== undefined && column.homeOutput === undefined) {
                column.homeOutput = home;
            }
            column.moveToGrid(to.grid, to.grid.getLastColumn(), FocusPassing.Type.None);
        }
    }

    // like niri, the strips of an output that is gone are added to another output and go back when it reappears
    public onScreensChanged() {
        const screens = Workspace.screens;
        this.screenList = screens;
        const names = new Set(screens.map(screen => screen.name));
        if (names.size === 0) {
            return;
        }
        const newNames = new Set(screens.map(screen => screen.name).filter(name => !this.identities.has(name)));
        const active = Workspace.activeWindow;
        const survivor = screens.some(screen => screen.name === Workspace.activeScreen?.name) ? Workspace.activeScreen.name : screens[0].name;
        for (const [key, desktop] of Array.from(this.desktops)) {
            if (names.has(desktop.outputName)) {
                continue;
            }
            const [activity] = key.split("|");
            const renamed = this.renamedOutput(desktop.outputName, screens, newNames);
            const target = this.getDesktop(activity, desktop.kwinDesktop, renamed ?? survivor);
            if (target !== undefined && target !== desktop) {
                this.moveAllColumns(desktop, target, renamed === null ? desktop.outputName : undefined);
            }
            if (desktop.grid.getColumns().length === 0) {
                desktop.destroy();
                this.desktops.delete(key);
            }
        }
        for (const [key, desktop] of Array.from(this.desktops)) {
            const [activity] = key.split("|");
            for (const column of desktop.grid.getColumns()) {
                const home = column.homeOutput === undefined || names.has(column.homeOutput) ? column.homeOutput : this.renamedOutput(column.homeOutput, screens, newNames) ?? undefined;
                if (home === undefined || home === desktop.outputName || !names.has(home)) {
                    continue;
                }
                const target = this.getDesktop(activity, desktop.kwinDesktop, home);
                if (target !== undefined) {
                    column.homeOutput = undefined;
                    column.moveToGrid(target.grid, target.grid.getLastColumn(), FocusPassing.Type.None);
                }
            }
        }
        this.rememberIdentities();
        if (active !== null && Workspace.activeWindow !== active && !active.minimized) {
            activateWindow(active, "screens-changed");
        }
        if (active !== null) {
            this.keepInView(active);
            this.followActiveOutput(active);
        }
        this.forcedOutputName = null;
    }

    // KWin's active output only follows the pointer, so it goes to the output of the focused window
    private followActiveOutput(kwinClient: KwinClient) {
        for (const desktop of this.desktops.values()) {
            if (desktop.grid.getColumns().some(column => column.getWindows().some(w => w.client.kwinClient === kwinClient))) {
                const output = Workspace.screens.find(screen => screen.name === desktop.outputName);
                if (output !== undefined && output !== Workspace.activeScreen) {
                    const area = Workspace.clientArea(ClientAreaOption.ScreenArea, output, currentDesktopOn(output));
                    warpPointerTo(Math.round(area.x + area.width / 2), Math.round(area.y + area.height / 2));
                }
                return;
            }
        }
    }

    private keepInView(kwinClient: KwinClient) {
        for (const desktop of this.desktops.values()) {
            for (const column of desktop.grid.getColumns()) {
                const window = column.getWindows().find(w => w.client.kwinClient === kwinClient);
                if (window !== undefined) {
                    column.onWindowFocused(window);
                    return;
                }
            }
        }
    }

    public gatherOnOutput(outputName: string) {
        for (const [key, desktop] of Array.from(this.desktops)) {
            if (desktop.outputName === outputName) {
                continue;
            }
            const [activity] = key.split("|");
            // with a desktop per screen, what another output shows now stays visible on this one
            const source = Workspace.screens.find(screen => screen.name === desktop.outputName);
            const shownElsewhere = source !== undefined && activity === Workspace.currentActivity
                && desktop.kwinDesktop === currentDesktopOn(source);
            const targetDesktop = shownElsewhere ? currentDesktopOn(Workspace.screens.find(screen => screen.name === outputName)) : desktop.kwinDesktop;
            const target = this.getDesktop(activity, targetDesktop, outputName);
            if (target !== undefined && target !== desktop) {
                for (const column of desktop.grid.getColumns()) {
                    column.homeOutput = undefined;
                    column.moveToGrid(target.grid, target.grid.getLastColumn(), FocusPassing.Type.None);
                }
            }
        }
        this.forcedOutputName = outputName;
    }


    private removeActivity(activity: string) {
        for (const kwinDesktop of this.kwinDesktops) {
            this.destroyDesktop(activity, kwinDesktop);
        }
    }

    private removeKwinDesktop(kwinDesktop: KwinDesktop) {
        for (const activity of this.kwinActivities) {
            this.destroyDesktop(activity, kwinDesktop);
        }
    }

    private destroyDesktop(activity: string, kwinDesktop: KwinDesktop) {
        const prefix = activity + "|" + kwinDesktop.id + "|";
        for (const [key, desktop] of Array.from(this.desktops)) {
            if (key.startsWith(prefix)) {
                desktop.destroy();
                this.desktops.delete(key);
            }
        }
    }

    public destroy() {
        for (const desktop of this.desktops.values()) {
            desktop.destroy();
        }
    }

    public *getKeyedDesktops(): Generator<[string, Desktop]> {
        for (const entry of this.desktops) {
            yield entry;
        }
    }

    public getDesktopByKey(key: string) {
        return this.desktops.get(key);
    }

    public *getAllDesktops() {
        for (const desktop of this.desktops.values()) {
            yield desktop;
        }
    }

    public *getOutputDesktops(activity: string, kwinDesktop: KwinDesktop) {
        const prefix = activity + "|" + kwinDesktop.id + "|";
        for (const [key, desktop] of this.desktops) {
            if (key.startsWith(prefix)) {
                yield desktop;
            }
        }
    }

    public getDesktopsForClient(kwinClient: KwinClient) {
        const desktops = this.getDesktops(kwinClient.activities, kwinClient.desktops); // workaround for QTBUG-109880
        return desktops;
    }

    public *getDesktops(activities: string[], kwinDesktops: KwinDesktop[]) {
        const matchedActivities = activities.length > 0 ? activities : this.kwinActivities.keys();
        const matchedDesktops = kwinDesktops.length > 0 ? kwinDesktops : this.kwinDesktops.keys();
        for (const matchedActivity of matchedActivities) {
            for (const matchedDesktop of matchedDesktops) {
                for (const desktop of this.getOutputDesktops(matchedActivity, matchedDesktop)) {
                    yield desktop;
                }
            }
        }
    }
}
