// niri's workspaces on KWin's virtual desktops: one empty desktop at the bottom (and at the top with empty-workspace-
// above-first), empty ones in between removed, named ones kept; nothing is added or removed while a desktop switch
// animates, because KWin's effects stop their animation then
class DynamicDesktops {
    private static readonly CLEANUP_DELAY = 500;
    private lastSwitch = -Infinity;
    private reserved: { id: string, until: number } | null = null;

    private suspended = false;
    private named: Set<string>;
    private namedSynced = false;
    private cleanupArmed = false;
    private touched = false;
    private rows = -1;
    // closed windows KWin may still list in Workspace.windows while windowRemoved runs
    private readonly gone = new Set<KwinClient>();
    private readonly cleanupDelayer: Delayer;

    constructor(
        private readonly config: DynamicDesktops.Config,
        private readonly isOccupied: (kwinDesktop: KwinDesktop) => boolean,
        savedNamed: string[] = [],
        private readonly onReplaced: (oldDesktop: KwinDesktop, newDesktop: KwinDesktop) => void = () => {},
    ) {
        this.named = new Set(savedNamed);
        this.cleanupDelayer = new Delayer(DynamicDesktops.CLEANUP_DELAY, () => {
            this.cleanupArmed = false;
            this.cleanup();
        });
    }

    public destroy() {
        this.cleanupDelayer.destroy();
    }

    public static parseNames(text: string): string[] {
        text = text.trim();
        if (text === "") {
            return [];
        }
        let names: unknown[];
        try {
            const parsed = JSON.parse(text);
            names = Array.isArray(parsed) ? parsed : [parsed];
        } catch (error: any) {
            names = text.split(",");
        }
        const result: string[] = [];
        for (const name of names) {
            if (typeof name === "string" && name.trim() !== "" && !result.includes(name.trim())) {
                result.push(name.trim());
            }
        }
        return result;
    }


    public isNamed(kwinDesktop: KwinDesktop) {
        return this.named.has(kwinDesktop.id);
    }

    private hasWindows(kwinDesktop: KwinDesktop) {
        if (this.isOccupied(kwinDesktop)) {
            return true;
        }
        return Workspace.windows.some(kwinClient => !this.gone.has(kwinClient) &&
            (kwinClient.normalWindow || kwinClient.dialog) && !kwinClient.desktopWindow && !kwinClient.dock &&
            kwinClient.desktops.length > 0 && kwinClient.desktops.includes(kwinDesktop));
    }

    // niri's has_windows_or_name, negated; windows Klass does not manage count too
    private isEmpty(kwinDesktop: KwinDesktop) {
        return !this.named.has(kwinDesktop.id) && !this.hasWindows(kwinDesktop);
    }

    // a desktop with no windows, whatever its name (the overview offers to remove these unless they are persistent)
    public hasNoWindows(kwinDesktop: KwinDesktop) {
        return !this.hasWindows(kwinDesktop);
    }

    // desktops that are meant to persist: named ones always do
    public isPersistent(kwinDesktop: KwinDesktop) {
        return this.isNamed(kwinDesktop);
    }

    // removes an existing desktop; the last one stays, KWin refuses to remove it too. Persistent desktops stay. A desktop
    // with windows is evacuated by KWin to the neighbouring one, like KWin's own Remove Desktop action.
    public removeDesktop(kwinDesktop: KwinDesktop) {
        const desktops = Workspace.desktops;
        if (desktops.length <= 1 || !desktops.includes(kwinDesktop) || this.isPersistent(kwinDesktop)) {
            return false;
        }
        this.named.delete(kwinDesktop.id);
        if (this.reserved !== null && this.reserved.id === kwinDesktop.id) {
            this.reserved = null;
        }
        this.touched = true;
        Workspace.removeDesktop(kwinDesktop);
        this.renumber();
        return true;
    }

    public onWindowRemoved(kwinClient: KwinClient) {
        this.gone.add(kwinClient);
        for (const old of [...this.gone]) {
            if (!Workspace.windows.includes(old)) {
                this.gone.delete(old);
            }
        }
    }

    public findByName(name: string): KwinDesktop|undefined {
        const desktops = Workspace.desktops;
        return desktops.find(desktop => this.named.has(desktop.id) && desktop.name === name) ?? desktops.find(desktop => desktop.name === name);
    }

    public captureNamed() {
        const ids = new Set(Workspace.desktops.map(desktop => desktop.id));
        return [...this.named].filter(id => ids.has(id));
    }

    private static freeName() {
        const names = new Set(Workspace.desktops.map(desktop => desktop.name));
        let n = Workspace.desktops.length + 1;
        while (names.has("Desktop " + n)) {
            n++;
        }
        return "Desktop " + n;
    }


    // an unnamed desktop is called after its place, Desktop 1, Desktop 2 ..., like niri's workspace index: KWin keeps
    // the name a desktop got when it was made, so removing or adding one above leaves "Desktop 2" under "Desktop 4";
    // names someone chose (set-workspace-name, or any name that is not "Desktop N") stay
    private renumber() {
        const desktops = Workspace.desktops;
        const taken = new Set(desktops.filter(desktop => !this.isAutoNamed(desktop)).map(desktop => desktop.name));
        desktops.forEach((desktop, i) => {
            const name = "Desktop " + (i + 1);
            if (this.isAutoNamed(desktop) && desktop.name !== name && !taken.has(name)) {
                desktop.name = name;
            }
        });
    }

    private isAutoNamed(kwinDesktop: KwinDesktop) {
        return !this.named.has(kwinDesktop.id) && /^Desktop \d+$/.test(kwinDesktop.name);
    }

    public update() {
        if (this.suspended) {
            return;
        }
        this.suspended = true;
        try {
            this.syncNamed();
            if (this.config.enabled) {
                if (this.switchRunning()) {
                    this.armCleanup();
                } else {
                    this.ensureEmptyDesktops();
                    this.removeExtraTrailing();
                    this.armCleanup();
                }
            }
            this.publishRows();
        } finally {
            this.suspended = false;
        }
    }

    private syncNamed() {
        if (this.namedSynced || Workspace.desktops.length === 0) {
            return;
        }
        this.namedSynced = true;
        const ids = new Set(Workspace.desktops.map(desktop => desktop.id));
        this.named = new Set([...this.named].filter(id => ids.has(id)));
        let position = 0;
        for (const name of this.config.names) {
            let desktop = Workspace.desktops.find(candidate => candidate.name === name);
            if (desktop === undefined) {
                Workspace.createDesktop(Math.min(position, Workspace.desktops.length), name);
                desktop = Workspace.desktops.find(candidate => candidate.name === name);
                this.touched = true;
            }
            if (desktop !== undefined) {
                this.named.add(desktop.id);
                position = Math.max(position, Workspace.desktops.indexOf(desktop) + 1);
            }
        }
    }

    // niri's monitor.rs: a window on the last desktop makes a new empty one below it, at once
    private ensureEmptyDesktops() {
        let desktops = Workspace.desktops;
        if (desktops.length === 0) {
            return;
        }
        if (!this.isEmpty(desktops[desktops.length - 1])) {
            log("dynamic desktops: new empty desktop at the bottom");
            Workspace.createDesktop(desktops.length, DynamicDesktops.freeName());
            this.touched = true;
            desktops = Workspace.desktops;
        }
        if (this.config.emptyAbove && !this.isEmpty(desktops[0])) {
            log("dynamic desktops: new empty desktop at the top");
            Workspace.createDesktop(0, DynamicDesktops.freeName());
            this.touched = true;
        }
    }

    // Not niri (it keeps both until the next switch), the owner's choice: when the desktop above the empty bottom one
    // becomes empty while it is shown (its last window closed or moved away), the bottom one is extra and goes at once,
    // so there is only ever one empty desktop at the end
    private extraTrailing(): KwinDesktop|null {
        const desktops = Workspace.desktops;
        if (desktops.length < 2 || (this.config.emptyAbove && desktops.length === 2)) {
            return null;
        }
        const last = desktops[desktops.length - 1];
        const above = desktops[desktops.length - 2];
        if (this.isEmpty(last) && this.isEmpty(above) && isDesktopShownAnywhere(above) && !isDesktopShownAnywhere(last) && !this.isReserved(last)) {
            return last;
        }
        return null;
    }

    private removeExtraTrailing() {
        for (let guard = 0; guard < 1000; guard++) {
            const desktop = this.extraTrailing();
            if (desktop === null) {
                return;
            }
            log("dynamic desktops: removing the extra empty desktop at the bottom", desktop.name);
            Workspace.removeDesktop(desktop);
            this.touched = true;
            if (Workspace.desktops.includes(desktop)) {
                // KWin refused or deferred the removal: do not spin forever asking again
                log("dynamic desktops: the desktop was not removed, stopping");
                return;
            }
        }
        log("dynamic desktops: too many extra trailing desktops, stopping");
    }

    private isReserved(kwinDesktop: KwinDesktop) {
        return this.reserved !== null && this.reserved.id === kwinDesktop.id && Date.now() < this.reserved.until;
    }

    public releaseReserved() {
        this.reserved = null;
    }

    private removable() {
        const desktops = Workspace.desktops;
        const result: KwinDesktop[] = [];
        for (let i = desktops.length - 2; i >= (this.config.emptyAbove ? 1 : 0); i--) {
            if (!isDesktopShownAnywhere(desktops[i]) && this.isEmpty(desktops[i]) && !this.isReserved(desktops[i])) {
                result.push(desktops[i]);
            }
        }
        return result;
    }

    private switchRunning() {
        return Date.now() - this.lastSwitch < DynamicDesktops.CLEANUP_DELAY - 50;
    }

    private needsEmptyDesktops() {
        const desktops = Workspace.desktops;
        return desktops.length > 0 && (!this.isEmpty(desktops[desktops.length - 1]) || (this.config.emptyAbove && !this.isEmpty(desktops[0])));
    }

    private armCleanup() {
        if (this.cleanupArmed || !this.config.enabled) {
            return;
        }
        if (this.removable().length > 0 || this.extraTrailing() !== null || this.allEmptyAboveFirst() || (this.switchRunning() && this.needsEmptyDesktops())) {
            this.cleanupArmed = true;
            this.cleanupDelayer.run();
        }
    }

    public onDesktopChanged() {
        this.lastSwitch = Date.now();
        if (this.cleanupArmed) {
            this.cleanupDelayer.run();
        }
    }

    private allEmptyAboveFirst() {
        const desktops = Workspace.desktops;
        return this.config.emptyAbove && desktops.length === 2 && this.isEmpty(desktops[0]) && this.isEmpty(desktops[1]);
    }

    // niri's clean_up_workspaces; the ids of the desktops that stay are untouched
    private cleanup() {
        if (!this.config.enabled) {
            return;
        }
        const wasSuspended = this.suspended;
        this.suspended = true;
        try {
            this.ensureEmptyDesktops();
            this.removeExtraTrailing();
            for (const desktop of this.removable()) {
                log("dynamic desktops: removing the empty desktop", desktop.name);
                Workspace.removeDesktop(desktop);
            }
            if (this.allEmptyAboveFirst()) {
                const [first, second] = Workspace.desktops;
                for (const output of Workspace.screens) {
                    if (currentDesktopOn(output) === second) {
                        gotoDesktop(first, "dynamic-desktops", output);
                    }
                }
                Workspace.removeDesktop(second);
            }
            this.publishRows();
        } finally {
            this.suspended = wasSuspended;
        }
    }

    private publishRows() {
        this.renumber();
        const count = Workspace.desktops.length;
        if ((this.config.enabled || this.touched) && count !== this.rows) {
            this.rows = count;
            setDesktopRows(count);
        }
    }

    // niri: a number past the last workspace goes to the last one, the empty one at the bottom
    public clampIndex(index: number) {
        return this.config.enabled ? Math.min(index, Workspace.desktops.length - 1) : index;
    }


    public setName(name: string) {
        name = name.trim();
        const current = Workspace.currentDesktop;
        if (name === "" || (this.findByName(name) !== undefined && this.findByName(name) !== current)) {
            return;
        }
        current.name = name;
        this.named.add(current.id);
    }

    public unsetName() {
        const current = Workspace.currentDesktop;
        if (!this.named.delete(current.id)) {
            return;
        }
        current.name = DynamicDesktops.freeName();
        this.renumber();
    }


    // niri's move-workspace-up/down: KWin 6.8 moves the desktop itself; older KWin cannot reorder desktops, so there the
    // neighbour is replaced by a new desktop with its name on the other side
    public moveCurrent(desktopManager: DesktopManager, step: 1 | -1) {
        const desktops = Workspace.desktops;
        const index = desktops.indexOf(Workspace.currentDesktop);
        const neighborIndex = index + step;
        if (index < 0 || neighborIndex < 0 || neighborIndex >= desktops.length) {
            return false;
        }
        if (typeof Workspace.moveDesktop === "function") {
            Workspace.moveDesktop(Workspace.currentDesktop, neighborIndex);
            this.renumber();
            return true;
        }
        const neighbor = desktops[neighborIndex];
        const before = new Set(desktops);
        const wasSuspended = this.suspended;
        this.suspended = true;
        try {
            Workspace.createDesktop(step > 0 ? index : index + 1, neighbor.name);
            const replacement = Workspace.desktops.find(desktop => !before.has(desktop));
            if (replacement === undefined) {
                return false;
            }
            for (const from of Array.from(desktopManager.getOutputDesktops(Workspace.currentActivity, neighbor))) {
                const to = desktopManager.getDesktopInCurrentActivity(replacement, from.outputName);
                if (to !== undefined) {
                    const scrollX = from.getScrollX();
                    from.grid.evacuate(to.grid);
                    to.setScroll(scrollX, true);
                }
            }
            for (const kwinClient of Workspace.windows) {
                if (kwinClient.desktops.includes(neighbor)) {
                    kwinClient.desktops = kwinClient.desktops.map(desktop => desktop === neighbor ? replacement : desktop);
                }
            }
            if (this.named.delete(neighbor.id)) {
                this.named.add(replacement.id);
            }
            this.onReplaced(neighbor, replacement);
            Workspace.removeDesktop(neighbor);
            this.renumber();
            return true;
        } finally {
            this.suspended = wasSuspended;
        }
    }

    public moveCurrentToIndex(desktopManager: DesktopManager, index: number) {
        const target = Math.max(0, Math.min(index, Workspace.desktops.length - 1));
        for (let guard = 0; guard < 1000; guard++) {
            const now = Workspace.desktops.indexOf(Workspace.currentDesktop);
            if (now < 0 || now === target || !this.moveCurrent(desktopManager, now < target ? 1 : -1)) {
                return;
            }
        }
    }

    // niri's add_or_reuse_empty_workspace_at
    public emptyDesktopNextToCurrent(below: boolean) {
        let desktops = Workspace.desktops;
        const index = below ? desktops.indexOf(Workspace.currentDesktop) + 1 : desktops.indexOf(Workspace.currentDesktop);
        if (index < 0) {
            return null;
        }
        if (this.config.emptyAbove && index === 0 && this.isEmpty(desktops[0])) {
            return 0;
        }
        if (desktops.length - 1 <= index && this.isEmpty(desktops[desktops.length - 1])) {
            return desktops.length - 1;
        }
        const wasSuspended = this.suspended;
        this.suspended = true;
        try {
            Workspace.createDesktop(Math.min(index, desktops.length), DynamicDesktops.freeName());
            this.touched = true;
            this.renumber();
        } finally {
            this.suspended = wasSuspended;
        }
        desktops = Workspace.desktops;
        const made = desktops[Math.min(index, desktops.length - 1)];
        this.reserved = { id: made.id, until: Date.now() + 3000 };
        return Math.min(index, desktops.length - 1);
    }

    // a window dropped past the first/last desktop in the overview: a real desktop at that end, reserved so that the
    // dynamic cleanup cannot remove it before the window is moved onto it
    public createDesktopAtEdge(above: boolean): KwinDesktop | null {
        const index = above ? 0 : Workspace.desktops.length;
        const wasSuspended = this.suspended;
        this.suspended = true;
        let made: KwinDesktop | undefined;
        try {
            Workspace.createDesktop(index, DynamicDesktops.freeName());
            this.touched = true;
            made = Workspace.desktops[index];
            this.renumber();
        } finally {
            this.suspended = wasSuspended;
        }
        if (made === undefined) {
            return null;
        }
        this.reserved = { id: made.id, until: Date.now() + 3000 };
        return made;
    }
}

namespace DynamicDesktops {
    export interface Config {
        enabled: boolean;
        emptyAbove: boolean;
        names: string[];
    }
}
