// Klass's own windows (rings, tab indicators, the hotkey overlay) are drawn by the script and never tiled
const ownCaptions = ["klass-ring", "klass-hotkeys"];

// a closed tiled X11 window that is mapped again right away (SDL full-screen) keeps its place, full-screen state and focus
const remapHoldMs = 300;
// only windows that are, were or just became full-screen are expected to come back
const remapRecentMs = 2000;
// a tiled window whose app is restarted right away (for example to reload its theme) gets its place back
const restartHoldMs = 10000;

interface ClosedSlot {
    pid: number;
    resourceClass: string;
    time: number;
    placement: ClientState.Tiled.Placement;
    preferredWidth: number;
    fullScreen: boolean;
    windowedFullScreen: boolean;
    maximizedMode: MaximizedMode;
    viewRestoreOffset: number|null;
    focused: boolean;
    grid: Grid;
    scrollX: number;
    focusCounter: number;
}

class ClientManager {
    private readonly config: ClientManager.Config;
    private readonly clientMap: Map<KwinClient, ClientWrapper>;
    private lastFocusedClient: KwinClient|null;
    // the window that had the focus before the current one, and when the current one got it
    private focusedBefore: KwinClient|null = null;
    private lastActivationTime = 0;
    private lastActivationByKlass = false;
    // the shell window (KRunner, a panel popup) that had the focus last
    private lastShellFocused: KwinClient|null = null;
    private shellReturnUntil = 0;
    private floatingFocusOrder: KwinClient[] = [];
    private focusStamps = new Map<KwinClient, number>(); // for focus-window-previous
    private marks: KwinClient[] = []; // bookmarked windows, in the order they were marked
    private lastPickStamp = 0; // the stamp the last activated window had before that activation
    private focusCounter = 0;
    private readonly floatingFrames = new Map<KwinClient, { x: number, y: number, width: number, height: number }>();
    private drag: ClientManager.Drag | null = null;
    private dragPending: { client: ClientWrapper, start: () => void } | null = null;
    private overviewDragSlot: { client: ClientWrapper, grid: Grid, placement: ClientState.Tiled.Placement } | null = null;
    private readonly windowRuleEnforcer: WindowRuleEnforcer;
    private closedSlot: ClosedSlot|null = null;
    private readonly restartSlots = new Map<string, ClosedSlot>();
    private rememberedColumns: Record<string, SavedColumnWidth> = Object.create(null);
    private readonly remapTimer: Delayer;
    private startupTimer: Delayer|null = null;
    private static readonly kwinPickMs = 150;

    constructor(
        config: Config,
        private readonly world: World,
        private readonly desktopManager: DesktopManager,
        private readonly pinManager: PinManager,
    ) {
        this.world = world;
        this.config = config;
        this.desktopManager = desktopManager;
        this.pinManager = pinManager;
        this.clientMap = new Map();
        this.lastFocusedClient = null;

        let parsedWindowRules: WindowRule[] = [];
        try {
            const parsed = JSON.parse(config.windowRules);
            if (!Array.isArray(parsed)) {
                throw new Error("the rules are not a list");
            }
            parsedWindowRules = parsed;
        } catch (error: any) {
            notificationInvalidWindowRules.sendEvent();
            log("failed to parse windowRules:", error);
        }
        this.remapTimer = new Delayer(remapHoldMs, () => this.world.do(() => this.expireClosedSlot()));
        this.windowRuleEnforcer = new WindowRuleEnforcer(
            [...getSimpleWindowRules(config.floatClasses, config.tileClasses, config.columnWidthRules), ...parsedWindowRules],
            config.tileFullScreen, config.defaultColumnWidth, config.gapsInnerHorizontal,
            {
                isFloating: kwinClient => this.isFloating(kwinClient),
                isFocused: kwinClient => Workspace.activeWindow === kwinClient,
                isActive: kwinClient => this.isActiveWindow(kwinClient),
                isActiveInColumn: kwinClient => this.isActiveInColumn(kwinClient),
                isUrgent: kwinClient => kwinClient.demandsAttention === true,
            },
            config.gapsInnerVertical);
    }

    // niri's at-startup matcher stops matching 60 s after the start
    public armStartupTimer() {
        const startupLeft = WindowRuleEnforcer.startupRemainingMs();
        if (this.startupTimer === null && this.windowRuleEnforcer.hasStartupRules() && startupLeft > 0) {
            this.startupTimer = new Delayer(startupLeft + 50, () => this.world.do(() => this.refreshRules()));
            this.startupTimer.run();
        }
    }

    // niri's is-active-in-column
    private isActiveInColumn(kwinClient: KwinClient) {
        if (this.isFloating(kwinClient)) {
            return true;
        }
        const window = this.findOwnTiledWindow(kwinClient);
        return window === null || window.column.getWindowToFocus() === window;
    }

    // niri's is-active
    private isActiveWindow(kwinClient: KwinClient) {
        if (Workspace.activeWindow === kwinClient) {
            return true;
        }
        const desktop = this.findTiledWindow(kwinClient)?.column.grid.desktop ?? this.desktopManager.getDesktopForClient(kwinClient);
        const column = desktop?.grid.getLastFocusedColumn() ?? null;
        const focused = column === null ? null : column.getWindowToFocus();
        return focused !== null && focused.client.kwinClient === kwinClient;
    }

    public addClient(kwinClient: KwinClient, existing = false, outputName?: string) {
        if (ownCaptions.some(caption => kwinClient.caption.startsWith(caption))) {
            return;
        }
        console.assert(!this.hasClient(kwinClient));

        const open = this.windowRuleEnforcer.resolve(kwinClient, true);
        let wantedDesktop: KwinDesktop|undefined;
        let openOutput: Output|undefined;
        if (!existing && outputName === undefined && kwinClient.normalWindow && kwinClient.transientFor === null) {
            // KWin opens it on the output under the pointer; niri opens it on the focused monitor
            const focused = this.desktopManager.outputForNewWindow(kwinClient);
            const output = focused === null ? undefined : Workspace.screens.find(screen => screen.name === focused);
            if (output !== undefined) {
                openOutput = output;
                outputName = focused!;
                if (kwinClient.desktops.length === 1) {
                    kwinClient.desktops = [currentDesktopOn(output)];
                }
            }
        }
        if (!existing && !Clients.isPlasmaUi(kwinClient) && open.workspace !== undefined) {
            wantedDesktop = this.world.dynamicDesktops.findByName(open.workspace);
            if (wantedDesktop !== undefined && !(kwinClient.desktops.length === 1 && kwinClient.desktops[0] === wantedDesktop)) {
                kwinClient.desktops = [wantedDesktop];
            }
        }
        const quickSlot = this.takeClosedSlot(kwinClient);
        // an explicit width or maximized rule wins over the place the app had before (like rememberColumnWidth)
        const restartSlot = quickSlot === null && !existing && kwinClient.normalWindow && kwinClient.transientFor === null
            && open.width === undefined && open.maximized === undefined
            ? this.takeRestartSlot(kwinClient) : null;
        const slot = quickSlot ?? restartSlot;
        const rememberedKey = !existing && quickSlot === null && this.config.rememberColumnWidth && open.width === undefined && open.maximized === undefined ?
            ClientManager.rememberedColumnKey(kwinClient) : null;
        const rememberedColumn = rememberedKey === null ? undefined : this.rememberedColumns[rememberedKey];
        let constructState: (client: ClientWrapper) => ClientState.State;
        let desktop: Desktop | undefined;
        let widthBeforeMaximize: number | undefined;
        let tiling = false;
        if (kwinClient.dock) {
            constructState = () => new ClientState.Docked(this.world, kwinClient);
        } else if (Clients.isPlasmaUi(kwinClient)) {
            constructState = () => new ClientState.Shell();
        } else if (existing && this.restoredFloating.has(String(kwinClient.internalId))) {
            constructState = (client: ClientWrapper) => new ClientState.Floating(this.world, client, this.config, false);
        } else if (
            kwinClient.minimized &&
            Clients.canTileEver(kwinClient) &&
            this.windowRuleEnforcer.shouldTile(kwinClient, open) &&
            this.desktopManager.getDesktopForClient(kwinClient, outputName) !== undefined
        ) {
            // an app that starts minimized (tray apps), or a window minimized before Klass started or reloaded, stays
            // minimized and is tiled when it comes back
            constructState = (client: ClientWrapper) => new ClientState.TiledMinimized(this.world, client);
        } else if (
            Clients.canTileEver(kwinClient) &&
            this.windowRuleEnforcer.shouldTile(kwinClient, open) &&
            (desktop = this.desktopManager.getDesktopForClient(kwinClient, outputName)) !== undefined
        ) {
            Clients.makeTileable(kwinClient);
            console.assert(Clients.canTileNow(kwinClient));
            tiling = true;
            constructState = (client: ClientWrapper) => {
                if (slot !== null) {
                    client.preferredWidth = slot.preferredWidth;
                } else if (!existing) {
                    const width = this.windowRuleEnforcer.getColumnWidth(kwinClient, desktop!.tilingArea.width, open, desktop!.profile);
                    if (open.maximized === true) {
                        // niri's open-maximized
                        widthBeforeMaximize = width ?? client.preferredWidth;
                        client.preferredWidth = desktop!.tilingArea.width;
                    } else if (width !== null) {
                        client.preferredWidth = width;
                        // niri: a window that opens full-screen gets the default width for when it leaves full-screen
                        if (kwinClient.fullScreen) {
                            client.holdDefaultWidthOnLeave();
                        }
                    }
                }
                const state = new ClientState.Tiled(this.world, client, desktop!.grid, slot !== null && slot.grid === desktop!.grid ? slot.placement : undefined);
                if (widthBeforeMaximize !== undefined) {
                    state.window.column.widthBeforeMaximize = widthBeforeMaximize;
                }
                if (rememberedColumn !== undefined) {
                    state.window.column.restoreWidth(rememberedColumn, true);
                    if (kwinClient.fullScreen) {
                        client.holdDefaultWidthOnLeave();
                    }
                }
                if (!existing && open.columnDisplay !== undefined && state.window.column.getWindowCount() === 1) {
                    state.window.column.setTabbed(open.columnDisplay === "tabbed");
                }
                if (!existing) {
                    const height = this.windowRuleEnforcer.getWindowHeight(kwinClient, desktop!.tilingArea.height, open, desktop!.profile);
                    if (height !== null) {
                        state.window.column.setFixedHeight(state.window, height, null);
                    }
                }
                return state;
            };
        } else {
            log("window not tiled:", JSON.stringify({
                caption: kwinClient.caption,
                resourceClass: kwinClient.resourceClass,
                pid: kwinClient.pid,
                fullScreen: kwinClient.fullScreen,
                reason: this.windowRuleEnforcer.whyNotTiled(kwinClient, open) || (desktop === undefined ? "no tiled desktop for it" : "unknown"),
            }));
            constructState = (client: ClientWrapper) => new ClientState.Floating(this.world, client, this.config, false, true);
        }

        if (slot !== null && !tiling) {
            // a dialog or popup of the closed app is not the window that comes back: the slot stays for it
            this.closedSlot = slot;
        }
        const stateOfRules = constructState;
        constructState = (client: ClientWrapper) => {
            client.ruleLimits = ClientManager.limitsOf(open); // before the layout reads them
            return stateOfRules(client);
        };
        const client = new ClientWrapper(
            kwinClient,
            constructState,
            this.findTransientFor(kwinClient),
            this.windowRuleEnforcer.initClientSignalManager(this.world, kwinClient),
        );
        this.clientMap.set(kwinClient, client);
        if (existing) {
            const id = String(kwinClient.internalId);
            if (this.restoredManual.has(id)) {
                this.toggledManually.add(kwinClient);
            }
            const frame = this.restoredFrames.get(id);
            if (frame !== undefined) {
                this.floatingFrames.set(kwinClient, frame);
                // a full-screen window is kept by KWin in its full-screen frame
                if (this.restoredFloating.has(id) && !kwinClient.fullScreen) {
                    client.place(frame.x, frame.y, frame.width, frame.height);
                }
            }
        }
        if (slot !== null && tiling) {
            client.x11 = true;
        } else {
            queryX11Window(kwinClient, x11 => { client.x11 = x11; });
        }

        this.applyContinuousRules(client, this.windowRuleEnforcer.resolve(kwinClient));
        if (!existing && !(client.stateManager.getState() instanceof ClientState.Shell)) {
            this.applyOpenRules(client, open, wantedDesktop, openOutput);
            if (!Clients.isShellUi(kwinClient)) {
                KlassFocus.mark(kwinClient);
                if (Workspace.activeWindow === kwinClient) {
                    // KWin activates a new window before the script knows it, so the pointer goes to it now
                    KlassFocus.take(kwinClient);
                    requestCursorWarp();
                }
            }
        }
        if (slot !== null && tiling) {
            this.fillClosedSlot(slot, kwinClient, client, quickSlot !== null);
        }
        if (!existing && Workspace.activeWindow === kwinClient) {
            // KWin activated it before the script heard of it
            this.desktopManager.setForcedOutput(null);
            const tiled = this.findOwnTiledWindow(kwinClient);
            if (tiled !== null) {
                this.desktopManager.rememberFocusedOutput(tiled.column.grid.desktop.outputName);
            }
        }
    }

    // niri's open-fullscreen, open-maximized-to-edges, open-focused and default-floating-position
    private applyOpenRules(client: ClientWrapper, open: ResolvedRules, wantedDesktop: KwinDesktop|undefined, openOutput?: Output) {
        const kwinClient = client.kwinClient;
        const state = client.stateManager.getState();
        if (Clients.isKlassSettings(kwinClient)) {
            this.placeSettingsWindow(client);
            return;
        }
        if (state instanceof ClientState.Floating && !Clients.keepsOwnPlace(kwinClient)) {
            // a floating window opens on the focused output too (niri), centered there unless a rule says where
            const area = Workspace.clientArea(ClientAreaOption.PlacementArea, openOutput ?? kwinClient.output, openOutput !== undefined ? currentDesktopOn(openOutput) : Clients.getKwinDesktopApprox(kwinClient));
            let size = this.windowRuleEnforcer.getFloatingSize(kwinClient, area, open);
            if (size?.width === undefined && size?.height === undefined) {
                // no size from the rule: leave the window's own size and KWin's placement alone. At open the
                // size hints of a dialog that sizes itself (polkit) are still stale, and clamping to them cut off its bottom
                size = null;
            }
            const limits = client.ruleLimits;
            const limited = limits.minWidth > 0 || limits.minHeight > 0 || limits.maxWidth > 0 || limits.maxHeight > 0;
            const placedByRule = size !== null || open.floatingPosition !== undefined;
            if (placedByRule || (!kwinClient.skipTaskbar && (limited || openOutput !== undefined))) {
                const frame = kwinClient.frameGeometry;
                const fit = (value: number, minimum: number, maximum: number) => {
                    value = Math.max(1, Math.round(value));
                    return Math.max(maximum > 0 ? Math.min(value, Math.floor(maximum)) : value, Math.ceil(minimum));
                };
                const width = fit(size?.width ?? frame.width.round(), client.getMinWidth(), client.getMaxWidth());
                const height = fit(size?.height ?? frame.height.round(), client.getMinHeight(), client.getMaxHeight());
                let place: { x: number, y: number };
                if (open.floatingPosition !== undefined) {
                    place = ClientManager.floatingPositionIn(area, open.floatingPosition, width, height);
                } else if (size !== null || openOutput !== undefined) {
                    place = ClientManager.centerInArea(area, width, height);
                } else {
                    place = { x: frame.x.round(), y: frame.y.round() };
                }
                client.place(place.x, place.y, width, height);
            }
        }
        if (state instanceof ClientState.Tiled) {
            if (open.fullscreen === true) {
                client.setFullScreen(true);
            } else if (open.fullscreen === false && kwinClient.fullScreen) {
                client.setFullScreen(false);
            } else if (open.maximizedToEdges === true) {
                client.setMaximize(true, true);
            }
        }
        this.applyOpenFocus(kwinClient, open, wantedDesktop);
    }

    // the settings window opens centered on the screen the pointer is on, above the other windows, and has the focus,
    // whatever the window rules and the floating settings say
    private placeSettingsWindow(client: ClientWrapper) {
        const kwinClient = client.kwinClient;
        const output = Workspace.activeScreen;
        const area = Workspace.clientArea(ClientAreaOption.PlacementArea, output, currentDesktopOn(output));
        const frame = kwinClient.frameGeometry;
        const width = Math.min(frame.width.round(), area.width);
        const height = Math.min(frame.height.round(), area.height);
        const place = ClientManager.centerInArea(area, width, height);
        client.place(place.x, place.y, width, height);
        client.setKeepAbove(true);
        KlassFocus.mark(kwinClient);
        activateWindow(kwinClient, "settings window");
    }

    // niri's open-focused; a window that opens on another desktop does not take the focus either
    private applyOpenFocus(kwinClient: KwinClient, open: ResolvedRules, wantedDesktop: KwinDesktop|undefined) {
        if (kwinClient.dock) {
            return;
        }
        const elsewhere = wantedDesktop !== undefined && wantedDesktop !== currentDesktopOn(kwinClient.output);
        if (open.focused === true) {
            if (Workspace.activeWindow !== kwinClient) {
                KlassFocus.mark(kwinClient);
                activateWindow(kwinClient, "open-focused");
            }
        } else if (open.focused === false || elsewhere) {
            const previous = kwinClient === this.lastFocusedClient ? this.focusedBefore : this.lastFocusedClient;
            if (previous !== null && previous !== kwinClient && this.clientMap.has(previous) && !previous.minimized &&
                isOnShownDesktop(previous) && Workspace.activeWindow === kwinClient) {
                KlassFocus.mark(previous);
                activateWindow(previous, "open-focused false");
            }
        }
    }

    // niri's default-floating-position
    public static floatingPositionIn(area: QmlRect, position: FloatingPositionRule, width: number, height: number) {
        const relativeTo = position.relativeTo ?? "top-left";
        let x = position.x;
        let y = position.y;
        if (relativeTo === "top-right" || relativeTo === "bottom-right" || relativeTo === "right") {
            x = area.width - width - x;
        }
        if (relativeTo === "bottom-left" || relativeTo === "bottom-right" || relativeTo === "bottom") {
            y = area.height - height - y;
        }
        if (relativeTo === "top" || relativeTo === "bottom") {
            x += area.width / 2 - width / 2;
        }
        if (relativeTo === "left" || relativeTo === "right") {
            y += area.height / 2 - height / 2;
        }
        return { x: Math.round(area.x + x), y: Math.round(area.y + y) };
    }

    private static limitsOf(rules: ResolvedRules) {
        return {
            minWidth: rules.minWidth ?? 0,
            minHeight: rules.minHeight ?? 0,
            maxWidth: rules.maxWidth ?? 0,
            maxHeight: rules.maxHeight ?? 0,
        };
    }

    public hasDynamicRules() {
        return this.windowRuleEnforcer.hasDynamicRules();
    }

    // niri's recompute_window_rules
    public refreshRules(kwinClient?: KwinClient) {
        if (kwinClient !== undefined) {
            const client = this.clientMap.get(kwinClient);
            if (client !== undefined) {
                this.applyContinuousRules(client, this.windowRuleEnforcer.resolve(kwinClient));
            }
            return;
        }
        for (const [key, client] of this.clientMap) {
            this.applyContinuousRules(client, this.windowRuleEnforcer.resolve(key));
        }
    }

    private static sameValue(a: unknown, b: unknown): boolean {
        if (a === b) {
            return true;
        }
        if (a === null || b === null || typeof a !== "object" || typeof b !== "object") {
            return false;
        }
        if (Array.isArray(a) || Array.isArray(b)) {
            if (!Array.isArray(a) || !Array.isArray(b) || a.length !== b.length) {
                return false;
            }
            for (let i = 0; i < a.length; i++) {
                if (!ClientManager.sameValue(a[i], b[i])) {
                    return false;
                }
            }
            return true;
        }
        const ao = a as Record<string, unknown>;
        const bo = b as Record<string, unknown>;
        const akeys = Object.keys(ao);
        const bkeys = Object.keys(bo);
        if (akeys.length !== bkeys.length) {
            return false;
        }
        for (const key of akeys) {
            if (!Object.prototype.hasOwnProperty.call(bo, key) || !ClientManager.sameValue(ao[key], bo[key])) {
                return false;
            }
        }
        return true;
    }

    private applyContinuousRules(client: ClientWrapper, rules: ResolvedRules) {
        if (client.stateManager.getState() instanceof ClientState.Shell) {
            return;
        }
        const limits = ClientManager.limitsOf(rules);
        const opacity = rules.opacity ?? null;
        const style = ClientManager.mergeLooks(this.layoutLookOf(client.kwinClient), rules.style);
        if (client.ruleKeySet
            && limits.minWidth === client.ruleKeyLimits.minWidth && limits.minHeight === client.ruleKeyLimits.minHeight
            && limits.maxWidth === client.ruleKeyLimits.maxWidth && limits.maxHeight === client.ruleKeyLimits.maxHeight
            && opacity === client.ruleKeyOpacity && ClientManager.sameValue(style, client.ruleKeyStyle)) {
            return;
        }
        client.ruleKeySet = true;
        client.ruleKeyLimits = limits;
        client.ruleKeyOpacity = opacity;
        client.ruleKeyStyle = style;
        const limitsChanged = limits.minWidth !== client.ruleLimits.minWidth || limits.minHeight !== client.ruleLimits.minHeight
            || limits.maxWidth !== client.ruleLimits.maxWidth || limits.maxHeight !== client.ruleLimits.maxHeight;
        client.ruleLimits = limits;
        client.setRuleOpacity(opacity);
        setWindowDecorations(String(client.kwinClient.internalId), style);
        if (limitsChanged) {
            const window = this.findOwnTiledWindow(client.kwinClient);
            if (window !== null) {
                window.column.setWidth(window.column.getRegularWidth(), false, true);
                window.column.resizeWindows();
            }
        }
    }

    private layoutLookOf(kwinClient: KwinClient): WindowDecorationRule | null {
        const desktop = this.findTiledWindow(kwinClient)?.column.grid.desktop ?? this.desktopManager.getDesktopForClient(kwinClient);
        return desktop === undefined ? null : desktop.profile.look;
    }

    private static mergeLooks(layout: WindowDecorationRule | null, rule: WindowDecorationRule | null | undefined): WindowDecorationRule | null {
        if (layout === null) {
            return rule ?? null;
        }
        if (rule === null || rule === undefined) {
            return layout;
        }
        const keys = Object.keys(rule);
        if (keys.length === 0) {
            return layout;
        }
        const merged: Record<string, any> = Object.assign({}, layout);
        const source = rule as any;
        for (const key of keys) {
            const value = source[key];
            const base = merged[key];
            merged[key] = typeof value === "object" && value !== null && typeof base === "object" ? Object.assign({}, base, value) : value;
        }
        return merged as WindowDecorationRule;
    }

    public toggleRuleOpacity(kwinClient: KwinClient) {
        this.clientMap.get(kwinClient)?.toggleRuleOpacity();
    }

    // niri's center_preferring_top_left_in_area
    public static centerInArea(area: QmlRect, width: number, height: number) {
        return {
            x: Math.round(area.x + Math.max((area.width - width) / 2, 0)),
            y: Math.round(area.y + Math.max((area.height - height) / 2, 0)),
        };
    }

    public centerFloatingClient(kwinClient: KwinClient) {
        const client = this.clientMap.get(kwinClient);
        if (client === undefined || !this.isFloating(kwinClient)) {
            return;
        }
        const area = Workspace.clientArea(ClientAreaOption.PlacementArea, kwinClient.output, Clients.getKwinDesktopApprox(kwinClient));
        const frame = kwinClient.frameGeometry;
        const width = frame.width.round();
        const height = frame.height.round();
        const { x, y } = ClientManager.centerInArea(area, width, height);
        client.place(x, y, width, height);
    }

    private fillClosedSlot(slot: ClosedSlot, kwinClient: KwinClient, client: ClientWrapper, releaseHold = true) {
        if (releaseHold) {
            this.remapTimer.stop();
            this.world.releaseArrangeHold();
        }
        const window = this.findOwnTiledWindow(kwinClient);
        if (window === null) {
            return;
        }
        if (slot.fullScreen) {
            client.windowedFullScreen = slot.windowedFullScreen;
            client.setFullScreen(true);
        } else if (slot.maximizedMode !== MaximizedMode.Unmaximized) {
            client.setMaximize(
                slot.maximizedMode === MaximizedMode.Horizontally || slot.maximizedMode === MaximizedMode.Maximized,
                slot.maximizedMode === MaximizedMode.Vertically || slot.maximizedMode === MaximizedMode.Maximized,
            );
        }
        if (slot.viewRestoreOffset !== null) {
            window.column.grid.setViewRestoreOffset(window.column, slot.viewRestoreOffset);
        }
        if (slot.focused) {
            window.focus();
            window.column.grid.desktop.setScroll(slot.scrollX, true);
        }
    }

    private takeClosedSlot(kwinClient: KwinClient) {
        const slot = this.closedSlot;
        if (slot === null) {
            return null;
        }
        if (Date.now() - slot.time > remapHoldMs) {
            this.expireClosedSlot();
            return null;
        }
        if (slot.pid !== kwinClient.pid || slot.resourceClass !== kwinClient.resourceClass) {
            return null;
        }
        this.closedSlot = null;
        return slot;
    }

    private takeRestartSlot(kwinClient: KwinClient) {
        const resourceClass = kwinClient.resourceClass;
        if (resourceClass === "") {
            return null;
        }
        const now = Date.now();
        for (const [key, entry] of this.restartSlots) {
            if (now - entry.time > restartHoldMs) {
                this.restartSlots.delete(key);
            }
        }
        const slot = this.restartSlots.get(resourceClass);
        if (slot === undefined) {
            return null;
        }
        this.restartSlots.delete(resourceClass);
        // a second window of an app that is still open is a new window, not the old one coming back
        for (const other of this.clientMap.keys()) {
            if (other.resourceClass === resourceClass) {
                return null;
            }
        }
        return slot;
    }

    public hasClosedSlot() {
        return this.closedSlot !== null;
    }

    // drop remembered close slots that can no longer be used (expired, or their desktop was removed) so they do not keep
    // Grid/Column/Window objects alive
    public pruneClosedSlots() {
        const now = Date.now();
        for (const [key, slot] of this.restartSlots) {
            if (now - slot.time > restartHoldMs || !Workspace.desktops.includes(slot.grid.desktop.kwinDesktop)) {
                this.restartSlots.delete(key);
            }
        }
        if (this.closedSlot !== null && !Workspace.desktops.includes(this.closedSlot.grid.desktop.kwinDesktop)) {
            this.closedSlot = null;
            this.remapTimer.stop();
            this.world.releaseArrangeHold();
        }
    }

    public expireClosedSlot() {
        this.pruneClosedSlots();
        const slot = this.closedSlot;
        this.closedSlot = null;
        this.remapTimer.stop();
        this.world.releaseArrangeHold();
        if (slot === null) {
            return;
        }
        const grid = slot.grid;
        if (slot.focused && this.focusCounter === slot.focusCounter) {
            // the column that got the focus on the way may never have had a focused window of its own
            const target = grid.getLastFocusedWindow() ?? grid.getLastFocusedColumn()?.getWindowToFocus() ?? null;
            if (target !== null) {
                target.focus();
            }
        }
        grid.desktop.autoAdjustScroll();
    }

    private rememberClosed(kwinClient: KwinClient, client: ClientWrapper, kwinPicked: boolean) {
        // the window's own tile: for a dialog, findTiledWindow hands back the parent, which stays
        const state = client.stateManager.getState();
        const window = state instanceof ClientState.Tiled ? state.window : null;
        const now = Date.now();
        if (window === null || kwinClient.pid <= 0 || kwinClient.resourceClass === "") {
            return false;
        }
        const column = window.column;
        const grid = column.grid;
        const desktop = grid.desktop;
        const scrollBefore = grid.getScrollBeforeFocusLeft(column);
        const focused = kwinClient === this.lastFocusedClient || kwinPicked || scrollBefore !== null;
        const leftColumn = grid.getLeftColumn(column);
        const slot: ClosedSlot = {
            pid: kwinClient.pid,
            resourceClass: kwinClient.resourceClass,
            time: now,
            placement: {
                column: column.getWindowCount() > 1 ? column : null,
                after: column.getAboveWindow(window),
                leftColumn: leftColumn,
                atStart: leftColumn === null,
            },
            preferredWidth: client.preferredWidth,
            fullScreen: kwinClient.fullScreen,
            windowedFullScreen: client.windowedFullScreen,
            maximizedMode: client.getMaximizedMode() ?? MaximizedMode.Unmaximized,
            viewRestoreOffset: grid.getViewRestoreOffset(column),
            focused: focused,
            grid: grid,
            scrollX: scrollBefore ?? desktop.getScrollX(),
            focusCounter: this.focusCounter,
        };
        const remap = client.x11 &&
            (kwinClient.fullScreen || client.fullScreenSeen || (client.getMaximizedMode() ?? MaximizedMode.Unmaximized) !== MaximizedMode.Unmaximized ||
                client.maximizedSeen || now - client.createdAt < remapRecentMs);
        if (remap) {
            if (this.closedSlot !== null) {
                this.expireClosedSlot();
            }
            this.closedSlot = slot;
            return true;
        }
        // Keep the place for an app that is restarted without keeping its old column reserved: the app may open again
        // well after the X11 remap window, and other windows keep working in the meantime.
        for (const [key, entry] of this.restartSlots) {
            if (now - entry.time > restartHoldMs) {
                this.restartSlots.delete(key);
            }
        }
        this.restartSlots.set(kwinClient.resourceClass, slot);
        return false;
    }

    public removeClient(kwinClient: KwinClient, passFocus: FocusPassing.Type, mayReturn = false) {
        if (!this.hasClient(kwinClient)) {
            return;
        }
        const client = this.clientMap.get(kwinClient);
        if (client === undefined) {
            return;
        }
        if (this.gestureDragState !== null && this.gestureDragState.client === client) {
            this.gestureDragAbandon(this.gestureDragState);
        }
        if (this.drag !== null && this.drag.client === client) {
            this.drag.stop();
        }
        if (this.dragPending !== null && this.dragPending.client === client) {
            this.dragPending = null;
        }
        if (this.overviewDragSlot !== null && this.overviewDragSlot.client === client) {
            this.overviewDragSlot = null; // a window that closed while it was held must not be put back
        }
        this.world.onClientRemovedFromManager(kwinClient);
        // KWin may have dropped the focus already; a neighbour must get it
        const focusLost = Workspace.activeWindow === null || Workspace.activeWindow === kwinClient;
        // KWin's own pick right before the close is reported does not count, only a click does
        const kwinPicked = this.focusedBefore === kwinClient && !this.lastActivationByKlass && Date.now() - this.lastActivationTime < ClientManager.kwinPickMs;
        if (kwinClient !== this.lastFocusedClient && !focusLost && !kwinPicked) {
            passFocus = FocusPassing.Type.None;
        }
        if (kwinPicked) {
            const window = this.findOwnTiledWindow(kwinClient);
            if (window !== null) {
                window.column.onWindowFocused(window);
            }
        }
        // like niri, the topmost floating window that is left gets the focus, else the tiling layer's active window
        const floatingFocusLost = this.isUserFloating(kwinClient) && (kwinClient === this.lastFocusedClient || kwinPicked);
        const closedStamp = this.focusStamps.get(kwinClient) ?? Infinity;
        const floatingDesktop = floatingFocusLost ? this.desktopManager.getDesktopForClient(kwinClient) : undefined;
        const shellClosed = this.lastShellFocused === kwinClient;
        if (shellClosed) {
            this.lastShellFocused = null;
        }
        if (!client.scriptStopping && !client.reloading) {
            this.rememberColumnWidth(kwinClient);
        }
        const held = mayReturn && this.rememberClosed(kwinClient, client, kwinPicked);
        Grid.closingWindow = true;
        let destroyFailure: unknown = null;
        try {
            client.destroy(held ? FocusPassing.Type.None : passFocus);
        } catch (error: any) {
            destroyFailure = error;
            log("failed to destroy a client:", error, error?.stack);
        } finally {
            Grid.closingWindow = false;
            // the window is gone from KWin whatever went wrong: no stale entry
            this.clientMap.delete(kwinClient);
            this.toggledManually.delete(kwinClient);
            this.focusStamps.delete(kwinClient);
            this.marks = this.marks.filter(marked => marked !== kwinClient);
            this.floatingFrames.delete(kwinClient);
            this.floatingPresetIndex.width.delete(kwinClient);
            this.floatingPresetIndex.height.delete(kwinClient);
            this.floatingFocusOrder = this.floatingFocusOrder.filter(c => c !== kwinClient);
            setVisualPosition(String(kwinClient.internalId), null);
        }
        if (shellClosed) {
            this.returnFocusFromShell();
        }
        if (floatingFocusLost) {
            this.focusAfterFloatingClose(kwinClient, floatingDesktop, kwinPicked, closedStamp);
        }
        if (held) {
            const slot = this.closedSlot;
            if (slot !== null) {
                slot.grid.desktop.setScroll(slot.scrollX, true);
                this.world.holdArrange();
                this.remapTimer.run();
            }
        }
        if (destroyFailure !== null) {
            throw destroyFailure;
        }
    }

    // KRunner or a panel popup is gone: the focus goes back to the app window that had it, never a warp
    private returnFocusFromShell() {
        const active = Workspace.activeWindow;
        const now = Date.now();
        if (active === null) {
            this.shellReturnUntil = now + ClientManager.kwinPickMs;
        } else if (!Clients.isShellUi(active) && active === this.lastFocusedClient && !this.lastActivationByKlass &&
            now - this.lastActivationTime < ClientManager.kwinPickMs && !this.isNewClient(active)) {
            this.shellReturnUntil = now + ClientManager.kwinPickMs;
        } else {
            return;
        }
        this.activateShellReturn(active);
    }

    private isNewClient(kwinClient: KwinClient) {
        const client = this.clientMap.get(kwinClient);
        return client === undefined || Date.now() - client.createdAt < 1000;
    }

    private activateShellReturn(active: KwinClient|null) {
        if (overviewActive()) {
            return;
        }
        // like niri, the focus goes back to the layout's active window; not while KWin shows the desktop (the
        // activation would end Peek at Desktop), KWin is asked once
        queryShowingDesktop(showing => {
            if (showing || overviewActive()) {
                return;
            }
            const previous = this.lastFocusedClient;
            const target = previous !== null && this.clientMap.has(previous) && !previous.minimized &&
                isOnShownDesktop(previous) ? previous : null;
            if (target !== null && target !== active) {
                activateWindow(target, "shell-return");
            }
        });
    }

    private focusAfterFloatingClose(kwinClient: KwinClient, desktop: Desktop|undefined, kwinPicked: boolean, closedStamp: number) {
        const parent = kwinClient.transientFor;
        if (parent !== null && this.clientMap.has(parent) && !parent.minimized && isOnShownDesktop(parent)) {
            KlassFocus.mark(parent);
            activateWindow(parent, "client-manager");
            requestCursorWarp();
            return;
        }
        const stack = Workspace.stackingOrder;
        let topmost: KwinClient|null = null;
        let topIndex = -1;
        for (const other of this.clientMap.keys()) {
            const index = stack.indexOf(other);
            if (index > topIndex && this.isFloatingOnCurrentDesktop(other)) {
                topmost = other;
                topIndex = index;
            }
        }
        if (topmost !== null) {
            KlassFocus.mark(topmost);
            activateWindow(topmost, "client-manager");
        } else {
            let window = desktop === undefined ? null : desktop.grid.getLastFocusedWindow();
            if (kwinPicked && desktop !== undefined) {
                // KWin's pick already moved the grid's focus: the window focused before the floating one goes back
                let bestStamp = -1;
                for (const [other, restamped] of this.focusStamps) {
                    // KWin's pick got a new stamp when it was activated: its old one counts
                    const stamp = other === this.lastFocusedClient ? this.lastPickStamp : restamped;
                    const candidate = this.findOwnTiledWindow(other);
                    if (candidate !== null && candidate.column.grid === desktop.grid && stamp < closedStamp && stamp > bestStamp) {
                        window = candidate;
                        bestStamp = stamp;
                    }
                }
            }
            if (window === null) {
                return;
            }
            window.client.focus();
        }
        requestCursorWarp();
    }

    private findTransientFor(kwinClient: KwinClient) {
        if (!kwinClient.transient || kwinClient.transientFor === null) {
            return null;
        }

        const transientFor = this.clientMap.get(kwinClient.transientFor);
        if (transientFor === undefined) {
            return null;
        }

        return transientFor;
    }

    // a floating window that is hidden or minimized hands the focus on like a closed one
    public floatingMinimized(kwinClient: KwinClient) {
        if (!this.clientMap.has(kwinClient) || !this.isUserFloating(kwinClient)) {
            return;
        }
        const kwinPicked = this.focusedBefore === kwinClient && !this.lastActivationByKlass && Date.now() - this.lastActivationTime < ClientManager.kwinPickMs;
        if (kwinClient !== this.lastFocusedClient && !kwinPicked) {
            return;
        }
        const closedStamp = this.focusStamps.get(kwinClient) ?? Infinity;
        const desktop = this.desktopManager.getDesktopForClient(kwinClient);
        this.focusAfterFloatingClose(kwinClient, desktop, kwinPicked, closedStamp);
    }

    public minimizeClient(kwinClient: KwinClient) {
        const client = this.clientMap.get(kwinClient);
        if (client === undefined) {
            return;
        }
        if (client.stateManager.getState() instanceof ClientState.Tiled) {
            const passFocus = kwinClient === this.lastFocusedClient ? FocusPassing.Type.Immediate : FocusPassing.Type.None;
            const window = this.findOwnTiledWindow(kwinClient);
            const savedWidth = window === null ? null : window.column.captureWidth();
            const slot = window === null ? null : {
                grid: window.column.grid,
                placement: {
                    column: window.column.getWindowCount() > 1 ? window.column : null,
                    after: window.column.getAboveWindow(window),
                    leftColumn: window.column.grid.getLeftColumn(window.column),
                    atStart: window.column.grid.getLeftColumn(window.column) === null,
                },
            };
            // a maximized window in the grid is maximized again when it comes back
            const mode = client.getMaximizedMode() ?? MaximizedMode.Unmaximized;
            const maximized = this.config.tileMaximized && mode !== MaximizedMode.Unmaximized ? mode : null;
            client.stateManager.setState(
                () => new ClientState.TiledMinimized(this.world, client, slot, maximized, savedWidth),
                passFocus,
            );
        }
    }

    // niri's interactive move: the window leaves the grid after 256 px of pointer travel and is tiled again on release
    public static readonly dragStartDistance = 256;
    public static readonly dragOpacity = 0.75;

    // `floating` is niri's move_.is_floating: the window stays opaque, shows no insert hint and drops as floating
    public floatForDrag(client: ClientWrapper, floating = false) {
        this.floatDragged(client, floating);
    }

    // a tiled window that has not yet travelled 256 px: `start` takes it out of the grid right away
    public setDragPending(client: ClientWrapper, start: (() => void) | null) {
        this.dragPending = start === null ? null : { client: client, start: start };
    }

    // niri's move grab: the other mouse button toggles floating during a drag
    public toggleDragFloating() {
        const pending = this.dragPending;
        if (pending !== null) {
            if (this.config.untileOnDrag) {
                pending.start();
            }
            return;
        }
        const drag = this.drag;
        if (drag === null || !this.config.dropToTile || !this.config.untileOnDrag) {
            return;
        }
        if (drag.floating && !Clients.canTileEver(drag.client.kwinClient)) {
            return;
        }
        drag.floating = !drag.floating;
        drag.apply();
    }

    public floatingDragStarted(client: ClientWrapper) {
        if (this.drag !== null || !this.config.dropToTile) {
            return;
        }
        this.startDrag(client, true);
    }

    public floatDragged(client: ClientWrapper, floating = false) {
        const kwinClient = client.kwinClient;
        setVisualPosition(String(kwinClient.internalId), null);
        setInsertHint(null, String(kwinClient.internalId));
        if (!(client.stateManager.getState() instanceof ClientState.Floating)) {
            // dragging a tiled window out floats it as the user asked: persist it like toggleFloatingClient
            this.toggledManually.add(kwinClient);
            // niri never shows a title bar while dragging
            client.keepTitlebarHidden = true;
            try {
                client.stateManager.setState(() => new ClientState.Floating(this.world, client, this.config, false), FocusPassing.Type.None);
            } finally {
                client.keepTitlebarHidden = false;
            }
            this.captureFloatingFrame(kwinClient);
        }
        this.startDrag(client, floating);
    }

    private startDrag(client: ClientWrapper, floating: boolean) {
        this.lastInsert = null;
        const kwinClient = client.kwinClient;
        const opacityBefore = kwinClient.opacity;
        const fadedByEffect = canParkWindows();
        const id = String(kwinClient.internalId);
        const manager = new SignalManager();
        let edgeScroll: DndEdgeScroll | null = null;
        let stopped = false;
        const drag: ClientManager.Drag = { client: client, floating: floating, apply: () => {}, stop: () => {} };
        const update = () => this.world.do(() => this.updateInsertHint(kwinClient));
        const stopEdgeScroll = () => {
            edgeScroll?.stop();
            edgeScroll = null;
        };
        drag.stop = () => {
            if (stopped) {
                return;
            }
            stopped = true;
            stopEdgeScroll();
            manager.destroy();
            if (this.drag === drag) {
                this.drag = null;
            }
            if (!fadedByEffect) {
                kwinClient.opacity = opacityBefore;
            }
            setInsertHint(null);
        };
        drag.apply = () => {
            if (drag.floating) {
                stopEdgeScroll();
                setInsertHint(null);
                if (!fadedByEffect) {
                    kwinClient.opacity = opacityBefore;
                }
                this.restoreFloatingSize(client);
                return;
            }
            if (!fadedByEffect) {
                kwinClient.opacity = ClientManager.dragOpacity;
            }
            if (edgeScroll === null && this.config.dropToTile) {
                // niri's dnd-edge-view-scroll
                edgeScroll = new DndEdgeScroll(
                    this.config,
                    () => Workspace.cursorPos,
                    () => this.desktopManager.getDesktopForClient(kwinClient),
                    update,
                );
                edgeScroll.start();
            }
            setInsertHint(null, id);
            if (this.config.dropToTile) {
                update();
            }
        };
        this.drag = drag;
        if (!floating) {
            drag.apply();
        }
        manager.connect(kwinClient.frameGeometryChanged, () => {
            // this runs for every pointer move (up to one a millisecond) and a move changes no layout, so only the hint
            // is worked out again, without the world update that lays out every desktop
            if (this.config.dropToTile && !drag.floating) {
                this.updateInsertHint(kwinClient);
            }
        });
        manager.connect(kwinClient.interactiveMoveResizeFinished, () => {
            drag.stop();
            if (this.config.dropToTile && !drag.floating) {
                this.world.do(() => this.dropTile(kwinClient));
            }
            if (!(client.stateManager.getState() instanceof ClientState.Tiled)) {
                client.restoreTitlebar();
                this.captureFloatingFrame(kwinClient);
            }
        });
    }

    private restoreFloatingSize(client: ClientWrapper) {
        const kwinClient = client.kwinClient;
        const saved = this.floatingFrames.get(kwinClient);
        if (saved === undefined) {
            return;
        }
        const frame = kwinClient.frameGeometry;
        const cursor = Workspace.cursorPos;
        const ratioX = frame.width > 0 ? (cursor.x - frame.x) / frame.width : 0.5;
        const ratioY = frame.height > 0 ? (cursor.y - frame.y) / frame.height : 0.5;
        client.place(Math.round(cursor.x - ratioX * saved.width), Math.round(cursor.y - ratioY * saved.height), saved.width, saved.height);
    }

    // niri's insert_position: the closest gap between columns or between the windows of the column under the pointer
    // `previous` is the target shown a moment ago: it keeps the win until another gap is closer by `insertHysteresis`, so
    // a pointer resting where two gaps are almost equally far (the middle of a column) does not flip the hint with every
    // pixel it moves or every size a client settles on (a terminal that snaps to its character cells)
    public static readonly insertHysteresis = 24;
    private lastInsert: { column: number, tile: number | null } | null = null;

    private insertTarget(desktop: Desktop, columns: Column[], cursor: { x: number, y: number }, previous: { column: number, tile: number | null } | null = null): InsertTarget | null {
        if (columns.length === 0) {
            return { column: 0, tile: null, rect: null };
        }
        const grid = desktop.grid;
        const gap = grid.config.gapsInnerHorizontal;
        const gapV = grid.config.gapsInnerVertical;
        const area = desktop.tilingArea;
        const offsetX = area.x - desktop.getScrollX();
        const xs = columns.map(column => column.getLeft() + offsetX - gap / 2);
        xs.push(columns[columns.length - 1].getRight() + offsetX + gap / 2);
        const hysteresis = ClientManager.insertHysteresis;
        const columnGapDistance = (i: number) => Math.abs(xs[i] - cursor.x) - (previous !== null && previous.tile === null && previous.column === i ? hysteresis : 0);
        const tileGapDistance = (column: number, tile: number, distance: number) => distance - (previous !== null && previous.tile === tile && previous.column === column ? hysteresis : 0);
        let closest = 0;
        for (let i = 1; i < xs.length; i++) {
            if (columnGapDistance(i) < columnGapDistance(closest)) {
                closest = i;
            }
        }
        let columnIndex = -1;
        for (let i = 0; i < columns.length; i++) {
            if (cursor.x >= xs[i]) {
                columnIndex = i;
            }
        }
        let tileGap: { windowIndex: number, distance: number, y: number } | null = null;
        if (columnIndex >= 0 && cursor.x < xs[columns.length]) {
            const windows = columns[columnIndex].getWindows();
            if (columns[columnIndex].isTabbed()) {
                const active = columns[columnIndex].getWindowToFocus();
                if (active !== null) {
                    const index = windows.indexOf(active);
                    const top = active.client.kwinClient.frameGeometry.y - gapV / 2;
                    const bottom = top + active.height + gapV;
                    const topDistance = tileGapDistance(columnIndex, index, Math.abs(top - cursor.y));
                    const bottomDistance = tileGapDistance(columnIndex, index + 1, Math.abs(bottom - cursor.y));
                    tileGap = topDistance <= bottomDistance ?
                        { windowIndex: index, distance: topDistance, y: top + gapV / 2 } :
                        { windowIndex: index + 1, distance: bottomDistance, y: bottom - gapV / 2 };
                }
            } else {
                let y = area.y - gapV / 2;
                for (let j = 0; j <= windows.length; j++) {
                    const distance = tileGapDistance(columnIndex, j, Math.abs(y - cursor.y));
                    if (tileGap === null || distance < tileGap.distance) {
                        tileGap = { windowIndex: j, distance: distance, y: y + gapV / 2 };
                    }
                    if (j < windows.length) {
                        y += windows[j].height + gapV;
                    }
                }
            }
        }
        const columnDistance = columnGapDistance(closest);
        if (tileGap !== null && columnDistance > tileGap.distance) {
            // like niri's insert_hint_area: 150 px tall at the top or bottom of a column, 300 px between windows
            const column = columns[columnIndex];
            const count = column.getWindows().length;
            const x = column.getLeft() + offsetX;
            const w = column.getWidth();
            let h = 150, y = tileGap.y;
            if (tileGap.windowIndex === 0) {
            } else if (tileGap.windowIndex === count) {
                y = tileGap.y - 150 - gapV;
                if (column.isTabbed()) {
                    y = tileGap.y + gapV / 2 - 150;
                }
            } else {
                h = 300;
                y = tileGap.y - gapV / 2 - 150;
            }
            return { column: columnIndex, tile: tileGap.windowIndex, rect: { x: x, y: y, width: w, height: h } };
        }
        const gapsOuter = gapV;
        let hx = xs[closest] + gap / 2 - 150 - gap / 2;
        if (closest === 0) {
            hx = xs[0] + gap / 2 - 300 - gap;
        } else if (closest === columns.length) {
            hx = xs[closest] + gap / 2;
        }
        return { column: closest, tile: null, rect: { x: hx, y: area.y + gapsOuter, width: 300, height: area.height - gapsOuter * 2 } };
    }

    private updateInsertHint(kwinClient: KwinClient) {
        const client = this.clientMap.get(kwinClient);
        if (client === undefined || !(client.stateManager.getState() instanceof ClientState.Floating)) {
            setInsertHint(null, String(kwinClient.internalId));
            return;
        }
        const desktop = this.desktopManager.getDesktopForClient(kwinClient);
        if (desktop === undefined) {
            setInsertHint(null, String(kwinClient.internalId));
            return;
        }
        const target = this.insertTarget(desktop, desktop.grid.getColumns(), Workspace.cursorPos, this.lastInsert);
        this.lastInsert = target === null ? null : { column: target.column, tile: target.tile };
        setInsertHint(target === null ? null : target.rect, String(kwinClient.internalId));
    }

    private dropTile(kwinClient: KwinClient) {
        const client = this.clientMap.get(kwinClient);
        if (client === undefined || !(client.stateManager.getState() instanceof ClientState.Floating) || !Clients.canTileEver(kwinClient)) {
            return;
        }
        const desktop = this.desktopManager.getDesktopForClient(kwinClient);
        if (desktop === undefined) {
            return;
        }
        const grid = desktop.grid;
        const columns = grid.getColumns();
        const target = this.insertTarget(desktop, columns, Workspace.cursorPos, this.lastInsert);
        this.tileClient(client, grid);
        const window = this.findOwnTiledWindow(kwinClient);
        if (window === null || target === null || columns.length === 0) {
            return;
        }
        if (target.tile !== null) {
            const column = columns[target.column];
            const above = column.getWindows()[target.tile - 1] ?? null;
            window.moveToColumn(column, true, FocusPassing.Type.None, above);
        } else {
            grid.moveColumn(window.column, target.column === 0 ? null : columns[target.column - 1]);
        }
        window.focus();
    }

    // ---- the window-drag touchpad gesture (klass_swipe sends the finger travel in pixels, the effect paints the window under the
    // fingers). A tiled window keeps its place in the grid while it is carried: a virtual pointer, starting at the window's
    // centre and moving with the fingers, picks the same drop target as the mouse drag does (insertTarget: a gap between
    // columns, or above or below a window of a column), the same insert hint shows it and the same edge scroll applies.
    // Letting go drops the window there; a cancel, or a drop near where it started, leaves it in its place.
    private static readonly GESTURE_DROP_LEAD = 0.34;
    private static readonly GESTURE_EDGE_MARGIN = 40; // the window's centre this far beyond the top or bottom edge...
    private static readonly GESTURE_EDGE_DWELL = 300; // ...for this long sends it to the neighbouring desktop
    private static readonly GESTURE_DROP_MIN = 60; // a drop closer than this to where the drag began puts the window back
    private gestureDragState: ClientManager.GestureDrag | null = null;
    private gestureDragIgnored = -1;

    // The point that picks the drop target. The window's centre, pushed ahead in the direction it was carried by up to a
    // third of its width (eased in over the first half width of travel, so nothing jumps): the target gap flips once the
    // window's front has covered a third of the next column, so one moderate swipe moves it one column.
    private gestureDragCursor(drag: ClientManager.GestureDrag): { x: number, y: number } {
        const width = drag.startFrame.width;
        const travel = drag.x - drag.startX;
        const lead = width > 0 ? Math.max(-1, Math.min(1, travel / (width / 2))) * width * ClientManager.GESTURE_DROP_LEAD : 0;
        return { x: drag.x + lead, y: drag.y };
    }

    public gestureDragUpdate(id: number, dx: number, dy: number) {
        if (id === this.gestureDragIgnored) {
            return;
        }
        let drag = this.gestureDragState;
        if (drag !== null && drag.id === id && !this.gestureDragCarries(drag)) {
            // the carried window is gone (closed) or no longer in its place in the grid: the rest of this swipe does nothing
            this.gestureDragAbandon(drag);
            return;
        }
        if (drag !== null && drag.id !== id) {
            log(`gesture drag: a new swipe (${id}) began while ${drag.id} was running, the old one is ended (it stays where it is)`);
            this.gestureDragFinish(true);
            drag = null;
        }
        if (drag === null) {
            drag = this.gestureDragStart(id);
            if (drag === null) {
                this.gestureDragIgnored = id;
                return;
            }
        }
        drag.x += dx;
        drag.y += dy;
        // the effect paints the window under the fingers (a floating one too: it is put where it was dropped on the release,
        // so nothing jumps between the effect's picture and a move of the real window)
        if (drag.window !== null) {
            this.updateGestureHint(drag);
        }
        this.gestureDragEdge(drag, Date.now());
    }

    private gestureDragCarries(drag: ClientManager.GestureDrag) {
        const kwinClient = drag.client.kwinClient;
        return this.clientMap.get(kwinClient) === drag.client && (drag.window === null || this.findOwnTiledWindow(kwinClient) === drag.window);
    }

    // the carried window closed or was tiled or floated by something else: the drag ends, and the fingers' remaining
    // updates (until the swipe ends) are ignored
    private gestureDragAbandon(drag: ClientManager.GestureDrag) {
        if (this.gestureDragState !== drag) {
            return;
        }
        this.gestureDragState = null;
        this.gestureDragIgnored = drag.id;
        drag.edgeScroll?.stop();
        drag.edgeTimer?.stop();
        drag.edgeTimer?.destroy();
        setInsertHint(null);
    }

    // Dragged past the top or bottom edge of the screen and held there, the window goes to the neighbouring desktop and the
    // view follows it; the fingers carry it on there. It must come back inside before the next desktop.
    private gestureDragEdge(drag: ClientManager.GestureDrag, now: number) {
        const kwinClient = drag.client.kwinClient;
        const kwinDesktop = drag.window !== null ? drag.window.column.grid.desktop.kwinDesktop : Clients.getKwinDesktopApprox(kwinClient);
        const area = Workspace.clientArea(ClientAreaOption.FullScreenArea, kwinClient.output, kwinDesktop);
        const step = drag.y < area.y - ClientManager.GESTURE_EDGE_MARGIN ? -1 : (drag.y > area.y + area.height + ClientManager.GESTURE_EDGE_MARGIN ? 1 : 0);
        if (step === 0) {
            drag.edgeSince = null;
            drag.edgeArmed = true;
            return;
        }
        if (!drag.edgeArmed) {
            return;
        }
        if (drag.edgeSince === null || drag.edgeStep !== step) {
            drag.edgeSince = now;
            drag.edgeStep = step;
            drag.edgeTimer?.run();
            return;
        }
        if (now - drag.edgeSince < ClientManager.GESTURE_EDGE_DWELL) {
            return;
        }
        const index = Workspace.desktops.indexOf(kwinDesktop);
        const target = Workspace.desktops[index + step];
        drag.edgeSince = null;
        if (index < 0 || target === undefined) {
            return;
        }
        drag.edgeArmed = false;
        drag.moved = true;
        const output = kwinClient.output;
        if (drag.origin === null) {
            // where the window came from, for a cancel
            const window = drag.window;
            const column = window?.column ?? null;
            const columns = column?.grid.getColumns() ?? [];
            const index = column === null ? -1 : columns.indexOf(column);
            const windows = column?.getWindows() ?? [];
            drag.origin = {
                kwinDesktop: kwinDesktop,
                column: column,
                grid: column?.grid ?? null,
                leftColumn: index > 0 ? columns[index - 1] : null,
                above: window === null ? null : (windows[windows.indexOf(window) - 1] ?? null),
                alone: windows.length === 1,
            };
        }
        if (!this.gestureDragMove(drag, target)) {
            return;
        }
        gotoDesktop(target, "gesture-drag", output);
        if (drag.window !== null) {
            drag.window.focus();
            this.updateGestureHint(drag);
        } else {
            // the switch may have made KWin pick another window or another desktop for this one: it is put where the fingers took it
            if (kwinClient.desktops.length !== 1 || kwinClient.desktops[0] !== target) {
                log("gesture drag: the floating window was not on the next desktop after the switch, moved again");
                kwinClient.desktops = [target];
            }
            activateWindow(kwinClient, "gesture-drag");
        }
    }

    // the carried window goes to the desktop target (the view is switched by whoever calls this); false when it is there already
    private gestureDragMove(drag: ClientManager.GestureDrag, target: KwinDesktop) {
        const kwinClient = drag.client.kwinClient;
        if (drag.window === null) {
            if (kwinClient.desktops.length === 1 && kwinClient.desktops[0] === target) {
                return false;
            }
            kwinClient.desktops = [target];
            return true;
        }
        const window = drag.window;
        const newDesktop = this.desktopManager.getDesktopInCurrentActivity(target, window.column.grid.desktop.outputName);
        if (newDesktop === undefined || newDesktop.grid === window.column.grid) {
            return false;
        }
        const newGrid = newDesktop.grid;
        if (window.column.getWindowCount() === 1) {
            window.column.moveToGrid(newGrid, newGrid.getLastFocusedColumn() ?? newGrid.getLastColumn());
        } else {
            const newColumn = new Column(newGrid, newGrid.getLastFocusedColumn() ?? newGrid.getLastColumn());
            window.moveToColumn(newColumn, true, FocusPassing.Type.None);
            kwinClient.desktops = [target];
        }
        return true;
    }

    // The view went to another desktop while the fingers still carry a window (a desktop shortcut, the pager): the window
    // goes along and stays under the fingers, like a window held with the mouse; letting go drops it on that desktop.
    public gestureDragFollowDesktop(current: KwinDesktop | undefined, output: Output | undefined) {
        const drag = this.gestureDragState;
        if (drag === null || current === undefined) {
            return;
        }
        const kwinClient = drag.client.kwinClient;
        if (!this.gestureDragCarries(drag)) {
            this.gestureDragAbandon(drag);
            return;
        }
        if (output !== undefined && output !== kwinClient.output) {
            return;
        }
        if (!this.gestureDragMove(drag, current)) {
            return;
        }
        log("gesture drag: the view switched desktops, the carried window goes along");
        drag.moved = true;
        drag.edgeSince = null;
        if (drag.window !== null) {
            drag.window.focus();
            this.updateGestureHint(drag);
        } else {
            activateWindow(kwinClient, "gesture-drag");
        }
    }

    private gestureDragStart(id: number): ClientManager.GestureDrag | null {
        const active = Workspace.activeWindow;
        if (active === null || active.desktopWindow) {
            return null;
        }
        const client = this.clientMap.get(active);
        if (client === undefined) {
            return null;
        }
        const frame = active.frameGeometry;
        const state = client.stateManager.getState();
        let tiledWindow: Window | null = null;
        let desktop: Desktop | undefined;
        if (state instanceof ClientState.Tiled) {
            tiledWindow = this.findOwnTiledWindow(active);
            if (tiledWindow === null) {
                return null;
            }
            desktop = tiledWindow.column.grid.desktop;
            if (desktop === undefined) {
                return null;
            }
        } else if (!(state instanceof ClientState.Floating) || active.fullScreen) {
            return null;
        }
        const drag: ClientManager.GestureDrag = {
            id: id,
            client: client,
            window: tiledWindow,
            startFrame: Qt.rect(frame.x, frame.y, frame.width, frame.height),
            startX: frame.x + frame.width / 2,
            startY: frame.y + frame.height / 2,
            x: frame.x + frame.width / 2,
            y: frame.y + frame.height / 2,
            edgeScroll: null,
            edgeTimer: null,
            edgeSince: null,
            edgeStep: 0,
            edgeArmed: true,
            moved: false,
            origin: null,
        };
        let ticking = false; // the test mock fires a timer at once when it is restarted
        drag.edgeTimer = new Delayer(ClientManager.GESTURE_EDGE_DWELL / 2, () => {
            if (ticking || this.gestureDragState !== drag) {
                return;
            }
            ticking = true;
            try {
                this.world.do(() => this.gestureDragEdge(drag, Date.now()));
                if (drag.edgeSince !== null) {
                    drag.edgeTimer?.run();
                }
            } finally {
                ticking = false;
            }
        });
        if (tiledWindow !== null) {
            drag.edgeScroll = new DndEdgeScroll(
                this.config,
                () => ({ x: drag.x, y: drag.y }),
                () => this.desktopManager.getDesktopForClient(active),
                () => this.world.do(() => this.updateGestureHint(drag)),
            );
            drag.edgeScroll.start();
        }
        this.gestureDragState = drag;
        swipeCall("drag", { id: id, ok: true, w: String(active.internalId) });
        return drag;
    }

    private updateGestureHint(drag: ClientManager.GestureDrag) {
        const window = drag.window;
        if (window === null) {
            return;
        }
        const kwinClient = window.client.kwinClient;
        const desktop: Desktop | undefined = window.column.grid.desktop;
        if (desktop === undefined) {
            setInsertHint(null, String(kwinClient.internalId));
            return;
        }
        const target = this.insertTarget(desktop, desktop.grid.getColumns(), this.gestureDragCursor(drag));
        setInsertHint(target === null ? null : target.rect, String(kwinClient.internalId));
    }

    // the fingers let go. A touchpad cancel (a finger lifted early, the finger count changed) is a release as well: the window
    // stays where the fingers carried it, on the desktop it was carried to.
    public gestureDragFinish(cancelled: boolean) {
        log(`gesture drag: end (cancelled=${cancelled})`);
        const drag = this.gestureDragState;
        this.gestureDragState = null;
        if (drag === null) {
            return;
        }
        drag.edgeScroll?.stop();
        drag.edgeTimer?.stop();
        drag.edgeTimer?.destroy();
        setInsertHint(null);
        if (!this.gestureDragCarries(drag)) {
            return;
        }
        const window = drag.window;
        if (window === null) {
            // a floating window is put where the fingers carried it, the picture of the effect settles into that
            {
                const frame = drag.startFrame;
                const kwinClient = drag.client.kwinClient;
                const area = Workspace.clientArea(ClientAreaOption.FullScreenArea, kwinClient.output, Clients.getKwinDesktopApprox(kwinClient));
                const cx = Math.max(area.x, Math.min(drag.x, area.x + area.width));
                const cy = Math.max(area.y, Math.min(drag.y, area.y + area.height));
                kwinClient.frameGeometry = Qt.rect(Math.round(frame.x + cx - drag.startX), Math.round(frame.y + cy - drag.startY), frame.width, frame.height);
            }
            return;
        }
        if (!drag.moved && Math.hypot(drag.x - drag.startX, drag.y - drag.startY) < ClientManager.GESTURE_DROP_MIN) {
            return;
        }
        const desktop: Desktop | undefined = window.column.grid.desktop; // where the window is now: a shortcut may have sent it to another grid
        if (desktop === undefined || this.findOwnTiledWindow(window.client.kwinClient) !== window) {
            return;
        }
        const columns = desktop.grid.getColumns();
        const target = this.insertTarget(desktop, columns, this.gestureDragCursor(drag));
        if (target === null || columns.length === 0) {
            return;
        }
        this.placeWindow(window, desktop, columns, target);
    }

    public gestureDragEnded() {
        this.gestureDragIgnored = -1;
    }

    // the window goes where the insert target says: into the column above or below a window of it, or into a column of its own at the gap
    private placeWindow(window: Window, desktop: Desktop, columns: Column[], target: InsertTarget) {
        const grid = desktop.grid;
        const column = window.column;
        if (target.tile !== null) {
            const targetColumn = columns[target.column];
            const windows = targetColumn.getWindows();
            if (targetColumn === column) {
                const index = windows.indexOf(window);
                const wanted = target.tile > index ? target.tile - 1 : target.tile;
                for (let i = index; i > wanted; i--) {
                    column.moveWindowUp(window);
                }
                for (let i = index; i < wanted; i++) {
                    column.moveWindowDown(window);
                }
            } else {
                const above = windows[target.tile - 1] ?? null;
                window.moveToColumn(targetColumn, true, FocusPassing.Type.None, above);
            }
        } else {
            const after = target.column === 0 ? null : columns[target.column - 1];
            if (column.getWindowCount() > 1) {
                const newColumn = new Column(grid, column);
                newColumn.setWidth(column.getRegularWidth(), false);
                window.moveToColumn(newColumn, true, FocusPassing.Type.None);
                if (after !== column) {
                    grid.moveColumn(newColumn, after);
                }
            } else if (after !== column && columns[target.column] !== column) {
                grid.moveColumn(column, after);
            }
        }
        window.focus();
        desktop.autoAdjustScroll();
    }

    // The insert hint of a directional placement (consume or expel left and right, move up and down) while its gesture is
    // under way: the slot the window would go to, worked out with the same insert target
    public gestureHintPreview(kind: string) {
        const active = Workspace.activeWindow;
        const window = active === null ? null : this.findOwnTiledWindow(active);
        if (kind === "clear" || active === null || window === null) {
            setInsertHint(null);
            return;
        }
        const column = window.column;
        const grid = column.grid;
        const desktop = grid.desktop;
        const columns = grid.getColumns();
        const area = desktop.tilingArea;
        const offsetX = area.x - desktop.getScrollX();
        const gap = grid.config.gapsInnerHorizontal;
        const gapV = grid.config.gapsInnerVertical;
        let cursor: { x: number, y: number } | null = null;
        if (kind === "consume-left" || kind === "consume-right") {
            const left = kind === "consume-left";
            if (column.getWindowCount() === 1) {
                const neighbour = left ? grid.getLeftColumn(column) : grid.getRightColumn(column);
                if (neighbour !== null) {
                    cursor = { x: neighbour.getLeft() + offsetX + neighbour.getWidth() / 2, y: area.y + area.height - 4 };
                }
            } else {
                cursor = { x: left ? column.getLeft() + offsetX - gap / 2 : column.getRight() + offsetX + gap / 2, y: area.y + area.height / 2 };
            }
        } else {
            const windows = column.getWindows();
            const index = windows.indexOf(window);
            const up = kind === "move-up";
            const other = windows[index + (up ? -1 : 1)];
            if (other !== undefined) {
                const frame = other.client.kwinClient.frameGeometry;
                cursor = { x: column.getLeft() + offsetX + column.getWidth() / 2, y: up ? frame.y - gapV / 2 : frame.y + frame.height + gapV / 2 };
            }
        }
        const target = cursor === null ? null : this.insertTarget(desktop, columns, cursor);
        setInsertHint(target === null ? null : target.rect, String(active.internalId));
    }

    public tileClient(client: ClientWrapper, grid: Grid, placement?: ClientState.Tiled.Placement) {
        if (client.stateManager.getState() instanceof ClientState.Tiled) {
            return;
        }
        client.stateManager.setState(() => new ClientState.Tiled(this.world, client, grid, placement), FocusPassing.Type.None);
    }

    public floatClient(client: ClientWrapper, recoverTiling = false, tileAfterFullScreen = false) {
        if (client.stateManager.getState() instanceof ClientState.Floating) {
            return;
        }
        client.unpark();
        client.stateManager.setState(() => new ClientState.Floating(this.world, client, this.config, !recoverTiling, tileAfterFullScreen, recoverTiling), FocusPassing.Type.None);
    }

    public tileKwinClient(kwinClient: KwinClient, grid: Grid) {
        const client = this.clientMap.get(kwinClient);
        if (client === undefined) {
            return;
        }
        this.tileClient(client, grid);
    }

    public floatKwinClient(kwinClient: KwinClient) {
        const client = this.clientMap.get(kwinClient);
        if (client === undefined) {
            return;
        }
        this.floatClient(client);
    }

    public pinClient(kwinClient: KwinClient) {
        const client = this.clientMap.get(kwinClient);
        if (client === undefined) {
            return;
        }
        if ((client.getMaximizedMode() ?? MaximizedMode.Unmaximized) !== MaximizedMode.Unmaximized) {
            // the client is not really kwin-tiled, just maximized
            kwinClient.tile = null;
            return;
        }
        client.stateManager.setState(() => new ClientState.Pinned(this.world, this.pinManager, this.desktopManager, client, this.config), FocusPassing.Type.None);
        this.pinManager.addClient(kwinClient);
        for (const desktop of this.desktopManager.getDesktopsForClient(kwinClient)) {
            desktop.onPinsChanged();
        }
    }

    public unpinClient(kwinClient: KwinClient) {
        const client = this.clientMap.get(kwinClient);
        if (client === undefined) {
            return;
        }
        console.assert(client.stateManager.getState() instanceof ClientState.Pinned);
        client.stateManager.setState(() => new ClientState.Floating(this.world, client, this.config, false), FocusPassing.Type.None);
        this.pinManager.removeClient(kwinClient);
        for (const desktop of this.desktopManager.getDesktopsForClient(kwinClient)) {
            desktop.onPinsChanged();
        }
    }

    public tileClientIfPossible(kwinClient: KwinClient) {
        const client = this.clientMap.get(kwinClient);
        if (client === undefined || !(client.stateManager.getState() instanceof ClientState.Floating)) {
            return;
        }
        if (!Clients.canTileEver(kwinClient) || !this.windowRuleEnforcer.shouldTile(kwinClient)) {
            return;
        }
        Clients.makeTileable(kwinClient);
        const desktop = this.desktopManager.getDesktopForClient(kwinClient);
        if (desktop === undefined) {
            return;
        }
        client.stateManager.setState(() => new ClientState.Tiled(this.world, client, desktop.grid), FocusPassing.Type.None);
    }

    private readonly toggledManually = new Set<KwinClient>();
    private restoredFloating = new Set<string>();
    private restoredManual = new Set<string>();
    private restoredFrames = new Map<string, { x: number, y: number, width: number, height: number }>();

    public setRememberedColumns(columns: Record<string, SavedColumnWidth>) {
        const copy: Record<string, SavedColumnWidth> = Object.create(null);
        for (const [key, saved] of Object.entries(columns)) {
            copy[key] = Object.assign({}, saved);
        }
        this.rememberedColumns = copy;
    }

    public captureRememberedColumns(): Record<string, SavedColumnWidth> {
        const columns: Record<string, SavedColumnWidth> = Object.create(null);
        for (const [key, saved] of Object.entries(this.rememberedColumns)) {
            columns[key] = Object.assign({}, saved);
        }
        return columns;
    }

    private static rememberedColumnKey(kwinClient: KwinClient) {
        const key = kwinClient.resourceClass !== "" ? kwinClient.resourceClass : kwinClient.resourceName;
        return key === "" ? null : key;
    }

    private rememberColumnWidth(kwinClient: KwinClient) {
        if (!this.config.rememberColumnWidth) {
            return;
        }
        const key = ClientManager.rememberedColumnKey(kwinClient);
        if (key === null) {
            return;
        }
        const client = this.clientMap.get(kwinClient);
        if (client === undefined) {
            return;
        }
        const state = client.stateManager.getState();
        const saved = state instanceof ClientState.Tiled ?
            state.window.column.captureWidth() :
            state instanceof ClientState.TiledMinimized ? state.savedWidth : null;
        if (saved === null) {
            return;
        }
        this.rememberedColumns[key] = saved;
    }

    private captureFloatingFrame(kwinClient: KwinClient) {
        const frame = kwinClient.frameGeometry;
        this.floatingFrames.set(kwinClient, {
            x: frame.x.round(),
            y: frame.y.round(),
            width: frame.width.round(),
            height: frame.height.round(),
        });

    }

    public prepareRestore(floating: string[], manual: string[], frames: { id: string, x: number, y: number, width: number, height: number }[]) {
        this.restoredFloating = new Set(floating);
        this.restoredManual = new Set(manual);
        this.restoredFrames = new Map(frames.filter(f => f !== null && typeof f === "object" && typeof f.id === "string" &&
            Number.isFinite(f.x) && Number.isFinite(f.y) && Number.isFinite(f.width) && Number.isFinite(f.height))
            .map(f => [f.id, { x: f.x, y: f.y, width: f.width, height: f.height }]));
    }

    public captureFloating() {
        const floating: string[] = [];
        const manual: string[] = [];
        const floatingFrames: { id: string, x: number, y: number, width: number, height: number }[] = [];
        this.toggledManually.forEach(kwinClient => {
            const id = String(kwinClient.internalId);
            manual.push(id);
            if (this.isFloating(kwinClient)) {
                floating.push(id);
            }
        });
        this.floatingFrames.forEach((frame, kwinClient) => {
            floatingFrames.push({ id: String(kwinClient.internalId), x: frame.x, y: frame.y, width: frame.width, height: frame.height });
        });
        return { floating, manual, floatingFrames };
    }

    // a fixed-size window that only got tiled because it was full-screen floats again when it leaves full-screen mode;
    // one the user tiled, or a window rule tiles, stays
    public tiledOnlyWhileFullScreen(kwinClient: KwinClient) {
        return Clients.isFixedSize(kwinClient) && !this.toggledManually.has(kwinClient) && !this.windowRuleEnforcer.shouldTile(kwinClient);
    }

    public wasToggledManually(kwinClient: KwinClient) {
        return this.toggledManually.has(kwinClient);
    }

    public toggleFloatingClient(kwinClient: KwinClient) {
        const client = this.clientMap.get(kwinClient);
        if (client === undefined || Clients.isPlasmaUi(kwinClient)) {
            return;
        }
        this.toggledManually.add(kwinClient);

        const clientState = client.stateManager.getState();
        if ((clientState instanceof ClientState.Floating || clientState instanceof ClientState.Pinned) && Clients.canTileEver(kwinClient)) {
            Clients.makeTileable(kwinClient);
            const desktop = this.desktopManager.getDesktopForClient(kwinClient);
            if (desktop === undefined) {
                return;
            }
            const frame = kwinClient.frameGeometry;
            this.floatingFrames.set(kwinClient, { x: frame.x.round(), y: frame.y.round(), width: frame.width.round(), height: frame.height.round() });
            if (clientState instanceof ClientState.Floating && frame.width.round() > 0) {
                // niri's floating remove_tile: the column is as wide as the floating window is now
                client.preferredWidth = frame.width.round();
            }
            client.stateManager.setState(() => new ClientState.Tiled(this.world, client, desktop.grid), FocusPassing.Type.None);
        } else if (clientState instanceof ClientState.Tiled) {
            const saved = this.floatingFrames.get(kwinClient);
            client.stateManager.setState(() => new ClientState.Floating(this.world, client, this.config, saved === undefined), FocusPassing.Type.None);
            if (saved !== undefined) {
                const area = Workspace.clientArea(ClientAreaOption.PlacementArea, kwinClient.output, Clients.getKwinDesktopApprox(kwinClient));
                const { x, y } = ClientManager.clampFloatingPosition(area, saved.x, saved.y, saved.width, saved.height);
                client.place(x, y, saved.width, saved.height);
            }
            this.captureFloatingFrame(kwinClient);
        }
    }

    public hasClient(kwinClient: KwinClient) {
        return this.clientMap.has(kwinClient);
    }

    // where a tiled window ends up (niri warps to it), null while Klass has not placed it yet
    public getWarpFrame(kwinClient: KwinClient) {
        const window = this.findOwnTiledWindow(kwinClient);
        return window === null ? undefined : window.client.getPlacement();
    }

    private warpedToTiled: { client: KwinClient, time: number }|null = null;
    private lastWarpReturn = 0;
    private static readonly warpReturnGapMs = 1000;

    // `kwinClient` is a dialog or other transient of `parent`, directly or through other transients
    private static isTransientOf(kwinClient: KwinClient, parent: KwinClient) {
        let current = kwinClient.transientFor;
        for (let depth = 0; current !== null && depth < 32; depth++) {
            if (current === parent) {
                return true;
            }
            current = current.transientFor;
        }
        return false;
    }

    public onClientFocused(kwinClient: KwinClient) {
        // a new window that KWin activated before the script heard of it is placed by addClient, which needs the
        // forced output (the click on the empty output) still there; it clears it
        if (!Clients.isShellUi(kwinClient) && this.clientMap.has(kwinClient)) {
            this.desktopManager.setForcedOutput(null);
            const tiled = this.findTiledWindow(kwinClient);
            if (tiled !== null) {
                this.desktopManager.rememberFocusedOutput(tiled.column.grid.desktop.outputName);
            } else if (this.isFloating(kwinClient) && kwinClient.output) {
                this.desktopManager.rememberFocusedOutput(kwinClient.output.name);
            }
        }
        if (Clients.isShellUi(kwinClient)) {
            // KRunner, panels and their popups are no focus change for the layout: no scroll, no warp
            this.lastShellFocused = this.clientMap.has(kwinClient) ? kwinClient : null;
            return;
        }
        if (this.shellReturnUntil > 0) {
            const armed = Date.now() <= this.shellReturnUntil;
            this.shellReturnUntil = 0;
            if (armed && !KlassFocus.peek(kwinClient) && !this.isNewClient(kwinClient)) {
                const before = Workspace.activeWindow;
                this.activateShellReturn(kwinClient);
                if (Workspace.activeWindow !== before) {
                    return;
                }
            }
        }
        // a floating window that gets the focus right after a warp to a tiled window under it gives it back
        const warped = this.warpedToTiled;
        this.warpedToTiled = null;
        const now = Date.now();
        if (warped !== null && warped.client !== kwinClient && now - warped.time < 800 &&
            // not after a switch to another desktop or a minimize, where KWin's pick is the user's
            isOnShownDesktop(warped.client) && !warped.client.minimized &&

            this.isFloating(kwinClient) && !KlassFocus.peek(kwinClient) && this.clientMap.has(warped.client) &&
            // a dialog of the window (X11 modal ones take every activation of their parent) is KWin's choice, and one
            // return per second at most: KWin may hand the focus back at once, and that must never become a loop
            !ClientManager.isTransientOf(kwinClient, warped.client) && now - this.lastWarpReturn >= ClientManager.warpReturnGapMs) {
            this.lastWarpReturn = now;
            KlassFocus.mark(warped.client);
            activateWindow(warped.client, "client-manager");
            return;
        }
        if (kwinClient !== this.lastFocusedClient) {
            this.focusedBefore = this.lastFocusedClient;
        }
        this.lastActivationTime = Date.now();
        this.lastActivationByKlass = KlassFocus.peek(kwinClient);
        this.lastFocusedClient = kwinClient;
        this.lastPickStamp = this.focusStamps.get(kwinClient) ?? 0;
        this.focusStamps.set(kwinClient, ++this.focusCounter);
        // like niri, only focus changes made by Klass move the cursor
        const focusedByKlass = KlassFocus.take(kwinClient);
        const warp = this.config.cursorFollowsFocus && focusedByKlass;
        if (this.isFloating(kwinClient)) {
            this.floatingFocusOrder = this.floatingFocusOrder.filter(c => c !== kwinClient);
            this.floatingFocusOrder.push(kwinClient);
        }
        const window = this.findTiledWindow(kwinClient);
        if (window !== null) {
            const holdView = KlassFocus.takeHoldView(kwinClient);
            const held = this.closedSlot !== null || holdView ? window.column.grid.desktop.getScrollX() : null;
            window.onFocused();
            if (held !== null) {
                window.column.grid.desktop.setScroll(held, true);
            }
        }
        if (warp && (window !== null || this.isFloating(kwinClient))) {
            if (window !== null) {
                this.warpedToTiled = { client: kwinClient, time: Date.now() };
            }
            requestCursorWarp();
        }
    }

    // niri's focus-window-previous (`scope`, `appOnly` filters)
    public findPreviousFocused(scope: "all"|"output"|"workspace" = "all", appOnly = false): KwinClient|null {
        const active = Workspace.activeWindow;
        const activeApp = appOnly && active !== null ? active.resourceClass : null;
        let best: KwinClient|null = null;
        let bestStamp = -1;
        const focused = this.desktopManager.getFocusedOutput();
        for (const [kwinClient, stamp] of this.focusStamps) {
            if (kwinClient === active || kwinClient.minimized || stamp <= bestStamp || !this.clientMap.has(kwinClient)) {
                continue;
            }
            // a parked tiled window may be reported on a neighbouring output: its strip says where it is
            if (scope !== "all" && (this.findTiledWindow(kwinClient)?.column.grid.desktop.outputName ?? kwinClient.output?.name) !== focused.name) {
                continue;
            }
            if (scope === "workspace" && kwinClient.desktops.length > 0 && !kwinClient.desktops.includes(currentDesktopOn(focused))) {
                continue;
            }
            if (activeApp !== null && kwinClient.resourceClass !== activeApp) {
                continue;
            }
            best = kwinClient;
            bestStamp = stamp;
        }
        return best;
    }

    // a tiled window on all activities lives in the grid of the current activity; when the activity changes it follows
    public onActivityChanged() {
        for (const [kwinClient, client] of this.clientMap) {
            if (kwinClient.activities.length !== 0 || !(client.stateManager.getState() instanceof ClientState.Tiled)) {
                continue;
            }
            const window = this.findOwnTiledWindow(kwinClient);
            if (window === null) {
                continue;
            }
            const desktop = this.desktopManager.getDesktopForClient(kwinClient, window.column.grid.desktop.outputName);
            if (desktop !== undefined) {
                ClientState.Tiled.moveWindowToGrid(window, desktop.grid);
            }
        }
    }


    // add the window to the marks, or take it off when it is there already
    public toggleMark(kwinClient: KwinClient) {
        if (!this.clientMap.has(kwinClient)) {
            return;
        }
        if (this.marks.includes(kwinClient)) {
            this.marks = this.marks.filter(marked => marked !== kwinClient);
        } else {
            this.marks.push(kwinClient);
        }
    }

    public isMarked(kwinClient: KwinClient) {
        return this.marks.includes(kwinClient);
    }

    // the mark after (or before) the active window, wrapping around; from an unmarked window the first (last) one
    public findMark(forward: boolean): KwinClient|null {
        const marks = this.marks.filter(marked => this.clientMap.has(marked));
        if (marks.length === 0) {
            return null;
        }
        const at = Workspace.activeWindow === null ? -1 : marks.indexOf(Workspace.activeWindow);
        if (at === -1) {
            return forward ? marks[0] : marks[marks.length - 1];
        }
        return marks[(at + (forward ? 1 : marks.length - 1)) % marks.length];
    }

    public isDesktopOccupied(kwinDesktop: KwinDesktop) {
        for (const kwinClient of this.clientMap.keys()) {
            if (kwinClient.normalWindow && kwinClient.desktops.includes(kwinDesktop)) {
                return true;
            }
        }
        return false;
    }

    public isFloating(kwinClient: KwinClient) {
        const client = this.clientMap.get(kwinClient);
        return client !== undefined && client.stateManager.getState() instanceof ClientState.Floating;
    }

    // a floating window the user's keys may move, resize and focus; not the desktop, panels or popups
    public isUserFloating(kwinClient: KwinClient) {
        return this.isFloating(kwinClient) && !Clients.placesItself(kwinClient);
    }

    // the floating window that was focused last on the current desktop and screen (niri's active window)
    public findLastFocusedFloating(): KwinClient|null {
        const candidates = [
            ...this.floatingFocusOrder.slice().reverse(),
            ...Array.from(this.clientMap.keys()).filter(c => !this.floatingFocusOrder.includes(c)).reverse(),
        ];
        for (const kwinClient of candidates) {
            if (this.isFloatingOnCurrentDesktop(kwinClient)) {
                return kwinClient;
            }
        }
        return null;
    }

    private isFloatingOnCurrentDesktop(kwinClient: KwinClient) {
        return this.isUserFloating(kwinClient) &&
            !kwinClient.minimized &&
            kwinClient.desktops.includes(currentDesktopOn(kwinClient.output)) &&
            (kwinClient.activities.length === 0 || kwinClient.activities.includes(Workspace.currentActivity)) &&
            kwinClient.output === this.desktopManager.getFocusedOutput();
    }

    // niri's focus-left/right/up/down in the floating layer: the nearest window in that direction
    public focusFloatingDirectional(active: KwinClient, dx: number, dy: number) {
        let others = 0;
        const center = (c: KwinClient) => {
            const frame = c.frameGeometry;
            return { x: frame.x + frame.width/2, y: frame.y + frame.height/2 };
        };
        const from = center(active);
        let best: KwinClient|null = null;
        let bestDistance = Infinity;
        for (const kwinClient of this.clientMap.keys()) {
            if (kwinClient === active || !this.isFloatingOnCurrentDesktop(kwinClient)) {
                continue;
            }
            others++;
            const to = center(kwinClient);
            const distance = dx * (to.x - from.x) + dy * (to.y - from.y);
            if (distance > 0 && distance < bestDistance) {
                best = kwinClient;
                bestDistance = distance;
            }
        }
        if (best !== null) {
            KlassFocus.mark(best);
            activateWindow(best, "client-manager");
        }
        return best !== null;
    }

    public getTopFloatingOnOutput(output: Output) {
        for (const kwinClient of this.floatingFocusOrder.slice().reverse()) {
            if (this.isFloatingOnCurrentDesktop(kwinClient) && kwinClient.output.name === output.name && !kwinClient.minimized) {
                return kwinClient;
            }
        }
        return null;
    }

    public moveFloatingToOutput(kwinClient: KwinClient, target: Output) {
        const client = this.clientMap.get(kwinClient);
        if (client === undefined || !this.isFloating(kwinClient)) {
            return;
        }
        const kwinDesktop = Clients.getKwinDesktopApprox(kwinClient);
        // it follows the target output to the desktop that output shows
        const targetDesktop = kwinClient.desktops.length === 1 ? currentDesktopOn(target) : kwinDesktop;
        const from = Workspace.clientArea(ClientAreaOption.PlacementArea, kwinClient.output, kwinDesktop);
        const to = Workspace.clientArea(ClientAreaOption.PlacementArea, target, targetDesktop);
        const frame = kwinClient.frameGeometry;
        const width = Math.min(frame.width.round(), Math.round(to.width));
        const height = Math.min(frame.height.round(), Math.round(to.height));
        const x = to.x + (frame.x - from.x) / Math.max(1, from.width) * to.width;
        const y = to.y + (frame.y - from.y) / Math.max(1, from.height) * to.height;
        const pos = ClientManager.clampFloatingPosition(to, Math.round(x), Math.round(y), width, height);
        if (kwinClient.desktops.length === 1 && kwinClient.desktops[0] !== targetDesktop) {
            kwinClient.desktops = [targetDesktop];
        }
        client.place(pos.x, pos.y, width, height);
        activateWindow(kwinClient, "move-to-monitor");
    }

    public focusFloatingExtreme(active: KwinClient, edge: "left"|"right"|"top"|"bottom") {
        let best: KwinClient|null = null;
        let bestValue = Infinity;
        for (const kwinClient of this.clientMap.keys()) {
            if (!this.isFloatingOnCurrentDesktop(kwinClient)) {
                continue;
            }
            const frame = kwinClient.frameGeometry;
            const value = edge === "left" ? frame.x : edge === "right" ? -frame.x : edge === "top" ? frame.y : -frame.y;
            if (value < bestValue) {
                best = kwinClient;
                bestValue = value;
            }
        }
        if (best !== null && best !== active) {
            KlassFocus.mark(best);
            activateWindow(best, "client-manager");
        }
    }

    // niri's recompute_logical_pos: at least a quarter of the window (10 to 75 px) stays in the work area
    private static clampFloatingPosition(area: QmlRect, x: number, y: number, width: number, height: number) {
        const minOnScreenX = Math.min(Math.max(width / 4, 10), 75);
        const minOnScreenY = Math.min(Math.max(height / 4, 10), 75);
        return {
            x: Math.min(Math.max(x, area.x - (width - minOnScreenX)), rectRight(area) - minOnScreenX),
            y: Math.min(Math.max(y, area.y - (height - minOnScreenY)), rectBottom(area) - minOnScreenY),
        };
    }

    public moveFloatingClient(kwinClient: KwinClient, dx: number, dy: number) {
        const client = this.clientMap.get(kwinClient);
        if (client === undefined || !this.isUserFloating(kwinClient)) {
            return false;
        }
        const area = Workspace.clientArea(ClientAreaOption.PlacementArea, kwinClient.output, Clients.getKwinDesktopApprox(kwinClient));
        const frame = kwinClient.frameGeometry;
        const width = frame.width.round();
        const height = frame.height.round();
        const pos = ClientManager.clampFloatingPosition(area, frame.x.round() + dx, frame.y.round() + dy, width, height);
        client.place(pos.x, pos.y, width, height);
        return true;
    }

    // niri resizes a floating window relative to the work area; the top-left corner stays
    private resizeFloatingClient(kwinClient: KwinClient, horizontal: boolean, size: number) {
        const client = this.clientMap.get(kwinClient);
        if (client === undefined) {
            return;
        }
        const area = Workspace.clientArea(ClientAreaOption.PlacementArea, kwinClient.output, Clients.getKwinDesktopApprox(kwinClient));
        const frame = kwinClient.frameGeometry;
        // the window rules' limits count too, like at open
        const min = horizontal ? client.getMinWidth() : client.getMinHeight();
        const max = horizontal ? client.getMaxWidth() : client.getMaxHeight();
        size = Math.max(1, Math.round(size));
        if (max > 0) {
            size = Math.min(size, max);
        }
        size = Math.max(size, min);
        const width = horizontal ? size : frame.width.round();
        const height = horizontal ? frame.height.round() : size;
        const { x, y } = ClientManager.clampFloatingPosition(area, frame.x.round(), frame.y.round(), width, height);
        client.place(x, y, width, height);
    }

    private floatingAreaSize(kwinClient: KwinClient, horizontal: boolean) {
        const area = Workspace.clientArea(ClientAreaOption.PlacementArea, kwinClient.output, Clients.getKwinDesktopApprox(kwinClient));
        return horizontal ? area.width : area.height;
    }

    private readonly floatingPresetIndex = { width: new Map<KwinClient, number>(), height: new Map<KwinClient, number>() };

    public adjustFloatingSize(kwinClient: KwinClient, horizontal: boolean, percent: number) {
        const available = this.floatingAreaSize(kwinClient, horizontal);
        const frame = kwinClient.frameGeometry;
        const current = horizontal ? frame.width : frame.height;
        (horizontal ? this.floatingPresetIndex.width : this.floatingPresetIndex.height).delete(kwinClient);
        this.resizeFloatingClient(kwinClient, horizontal, current + available * percent / 100);
    }

    public setFloatingSize(kwinClient: KwinClient, horizontal: boolean, change: SizeChange) {
        const frame = kwinClient.frameGeometry;
        const current = horizontal ? frame.width : frame.height;
        (horizontal ? this.floatingPresetIndex.width : this.floatingPresetIndex.height).delete(kwinClient);
        this.resizeFloatingClient(kwinClient, horizontal, change.resolve(current, this.floatingAreaSize(kwinClient, horizontal), 0));
    }

    // niri's toggle_window_width: next preset, else the first preset larger than the window (`presets` are in pixels)
    public cycleFloatingSizePreset(kwinClient: KwinClient, horizontal: boolean, forwards: boolean, presets: number[]) {
        const len = presets.length;
        if (len === 0) {
            return;
        }
        const indices = horizontal ? this.floatingPresetIndex.width : this.floatingPresetIndex.height;
        const frame = kwinClient.frameGeometry;
        const current = horizontal ? frame.width : frame.height;
        let index = indices.get(kwinClient);
        if (index !== undefined && index < len) {
            index = (index + (forwards ? 1 : len - 1)) % len;
        } else if (forwards) {
            index = presets.findIndex(preset => current + 1 < preset);
            if (index < 0) {
                index = 0;
            }
        } else {
            index = len - 1;
            for (let i = len - 1; i >= 0; i--) {
                if (presets[i] + 1 < current) {
                    index = i;
                    break;
                }
            }
        }
        this.resizeFloatingClient(kwinClient, horizontal, presets[index]);
        indices.set(kwinClient, index);
    }

    public findClientById(id: string): KwinClient | undefined {
        for (const kwinClient of this.clientMap.keys()) {
            if (String(kwinClient.internalId) === id) {
                return kwinClient;
            }
        }
        return undefined;
    }

    public getFloatingOnDesktop(kwinDesktop: KwinDesktop, output?: Output) {
        const result: KwinClient[] = [];
        for (const kwinClient of this.clientMap.keys()) {
            if (!this.isFloating(kwinClient) || kwinClient.minimized || !(kwinClient.normalWindow || kwinClient.dialog)) {
                continue;
            }
            if (output !== undefined && kwinClient.output.name !== output.name) {
                continue;
            }
            const there = kwinClient.desktops.length === 0 ? kwinDesktop === currentDesktopOn(kwinClient.output) : kwinClient.desktops.includes(kwinDesktop);
            if (there) {
                result.push(kwinClient);
            }
        }
        return result;
    }

    // a window picked up in the overview leaves its column, so the others fill the column as in niri's interactive move;
    // a window alone in its column stays (nothing else to resize)
    public overviewDragStart(kwinClient: KwinClient) {
        this.overviewDragEnd();
        const client = this.clientMap.get(kwinClient);
        // a dialog of a tiled window is not draggable itself (findTiledWindow would hand back its parent)
        const window = client !== undefined && kwinClient.transientFor === null ? this.findTiledWindow(kwinClient) : null;
        if (client === undefined || window === null || window.column.getWindowCount() < 2) {
            return false;
        }
        const column = window.column;
        this.overviewDragSlot = {
            client: client,
            grid: column.grid,
            placement: {
                column: column,
                after: column.getAboveWindow(window),
                leftColumn: column.grid.getLeftColumn(column),
            },
        };
        // niri never shows a title bar on the held tile: the window keeps its tiled look while it is held
        client.keepTitlebarHidden = true;
        try {
            client.stateManager.setState(() => new ClientState.Floating(this.world, client, this.config, false), FocusPassing.Type.None);
        } finally {
            client.keepTitlebarHidden = false;
        }
        return true;
    }

    private finishOverviewDrag(tile: boolean) {
        const slot = this.overviewDragSlot;
        if (slot === null) {
            return;
        }
        this.overviewDragSlot = null;
        const state = slot.client.stateManager.getState();
        if (!tile) {
            if (!(state instanceof ClientState.Tiled)) {
                slot.client.restoreTitlebar();
            }
            return;
        }
        if (!(state instanceof ClientState.Floating)) {
            if (!(state instanceof ClientState.Tiled)) {
                slot.client.restoreTitlebar();
            }
            return;
        }
        // the window may have changed desktops while it was held, or its desktop may be gone
        const kwinClient = slot.client.kwinClient;
        const desktop = this.desktopManager.getDesktopForClient(kwinClient, slot.grid.desktop.outputName);
        if (desktop === undefined) {
            // on several desktops or activities now: like any tiled window, it is tiled again once that settles
            slot.client.stateManager.setState(() => new ClientState.Floating(this.world, slot.client, this.config, false, false, true), FocusPassing.Type.None);
            slot.client.restoreTitlebar();
            return;
        }
        if (desktop.grid === slot.grid) {
            this.tileClient(slot.client, slot.grid, slot.placement);
        } else {
            this.tileClient(slot.client, desktop.grid);
        }
    }

    // the overview drag ended (cancelled or dropped): the window goes back to its place in the column
    public overviewDragEnd() {
        this.finishOverviewDrag(true);
    }

    // the overview drag ended on a floating drop: drop the slot without tiling the window back
    public overviewDragDiscard() {
        this.finishOverviewDrag(false);
    }

    // a tiled window dropped in the overview: `columnIndex` and `tile` count the target's columns without the dragged window
    public overviewDrop(kwinClient: KwinClient, kwinDesktop: KwinDesktop, columnIndex: number, tile: number, outputName?: string) {
        const window = kwinClient.transientFor === null ? this.findTiledWindow(kwinClient) : null;
        const desktop = this.desktopManager.getDesktopInCurrentActivity(kwinDesktop, outputName);
        if (window === null || desktop === undefined) {
            return;
        }
        if (!Number.isInteger(columnIndex) || !Number.isInteger(tile)) {
            log("overview drop: invalid column or tile index", columnIndex, tile);
            return;
        }
        const grid = desktop.grid;
        const oldColumn = window.column;
        if (oldColumn.grid.desktop.outputName !== desktop.outputName) {
            oldColumn.homeOutput = undefined; // put there by the user now: a returning output does not pull it back
        }
        const others = grid.getColumns().filter(column => !(column === oldColumn && column.getWindowCount() === 1));
        const wasFocused = window.isFocused();
        const pass = wasFocused ? FocusPassing.Type.Immediate : FocusPassing.Type.None;
        if (tile >= 0 && others.length > 0) {
            const column = others[Math.max(0, Math.min(columnIndex, others.length - 1))];
            const windows = column.getWindows().filter(w => w !== window);
            const index = Math.max(0, Math.min(tile, windows.length));
            if (column === oldColumn) {
                const current = column.getWindows().indexOf(window);
                for (let i = current; i > index; i--) {
                    column.moveWindowUp(window);
                }
                for (let i = current; i < index; i++) {
                    column.moveWindowDown(window);
                }
            } else {
                window.moveToColumn(column, true, pass, index === 0 ? null : windows[index - 1]);
            }
        } else {
            const left = columnIndex <= 0 || others.length === 0 ? null : others[Math.min(columnIndex, others.length) - 1];
            if (oldColumn.getWindowCount() === 1) {
                // the column itself moves; an empty new column would take the focus when the old one is removed
                oldColumn.moveToGrid(grid, left);
            } else {
                window.moveToColumn(new Column(grid, left), true, FocusPassing.Type.None);
            }
        }
        if (kwinClient.desktops.length !== 1 || kwinClient.desktops[0] !== kwinDesktop) {
            kwinClient.desktops = [kwinDesktop];
        }
        window.focus();
    }

    // niri's InsertPosition::Floating: it stays floating on the desktop under the pointer and takes the focus
    public overviewDropFloating(kwinClient: KwinClient, kwinDesktop: KwinDesktop, x: number, y: number, output?: Output) {
        const client = this.clientMap.get(kwinClient);
        if (client === undefined || !this.isFloating(kwinClient) || !Number.isFinite(x) || !Number.isFinite(y)) {
            return;
        }
        this.finishOverviewDrag(false);
        const area = Workspace.clientArea(ClientAreaOption.PlacementArea, output ?? kwinClient.output, kwinDesktop);
        const g = kwinClient.frameGeometry;
        const nx = Math.max(area.x, Math.min(x, area.x + area.width - g.width));
        const ny = Math.max(area.y, Math.min(y, area.y + area.height - g.height));
        if (kwinClient.desktops.length !== 1 || kwinClient.desktops[0] !== kwinDesktop) {
            // dropped as floating: one that only floated because it was on all desktops is not tiled again
            client.stateManager.setState(() => new ClientState.Floating(this.world, client, this.config, false), FocusPassing.Type.None);
            kwinClient.desktops = [kwinDesktop];
        }
        client.place(Math.round(nx), Math.round(ny), g.width, g.height);
        client.restoreTitlebar();
        // a window left floating in the overview stays floating and keeps this place over a reload
        this.toggledManually.add(kwinClient);
        this.floatingFrames.set(kwinClient, {
            x: Math.round(nx),
            y: Math.round(ny),
            width: g.width.round(),
            height: g.height.round(),
        });
        activateWindow(kwinClient, "client-manager");
    }

    // the tiled window of this client itself; a floating transient dialog has none (only focus semantics follow the
    // parent through transientFor, see findTiledWindow below)
    public findOwnTiledWindow(kwinClient: KwinClient) {
        const client = this.clientMap.get(kwinClient);
        if (client === undefined) {
            return null;
        }
        const clientState = client.stateManager.getState();
        return clientState instanceof ClientState.Tiled ? clientState.window : null;
    }

    // the tiled window this client belongs to, following transientFor for focus semantics (a dialog's column is its
    // parent's); state/removal/placement decisions must use findOwnTiledWindow instead
    public findTiledWindow(kwinClient: KwinClient) {
        const client = this.clientMap.get(kwinClient);
        if (client === undefined) {
            return null;
        }

        return this.findTiledWindowOfClient(client);
    }

    private findTiledWindowOfClient(client: ClientWrapper): Window|null {
        const clientState = client.stateManager.getState();
        if (clientState instanceof ClientState.Tiled) {
            return clientState.window;
        } else if (client.transientFor !== null) {
            return this.findTiledWindowOfClient(client.transientFor);
        } else {
            return null;
        }
    }

    private removeAllClients(forReload: boolean) {
        for (const kwinClient of Array.from(this.clientMap.keys())) {
            const client = this.clientMap.get(kwinClient);
            if (client !== undefined) {
                client.scriptStopping = true;
                client.reloading = forReload;
            }
            try {
                this.removeClient(kwinClient, FocusPassing.Type.None);
            } catch (error: any) {
                log("failed to remove a client while tearing down:", error, error?.stack);
                // make sure a client whose destruction threw is not left in the map
                this.clientMap.delete(kwinClient);
                this.toggledManually.delete(kwinClient);
                this.focusStamps.delete(kwinClient);
                this.floatingFrames.delete(kwinClient);
            }
        }
    }

    public reapplyOpacities() {
        for (const client of this.clientMap.values()) {
            client.reapplyOpacity();
        }
    }

    public destroy(forReload = false) {
        if (this.gestureDragState !== null) {
            this.gestureDragAbandon(this.gestureDragState);
        }
        if (this.drag !== null) {
            this.drag.stop();
        }
        this.dragPending = null;
        this.overviewDragSlot = null;
        this.closedSlot = null;
        this.remapTimer.destroy();
        this.startupTimer?.destroy();
        this.restartSlots.clear();
        this.removeAllClients(forReload);
    }
}

namespace ClientManager {
    export interface GestureOrigin {
        kwinDesktop: KwinDesktop;
        column: Column | null;              // the column it was in (tiled windows)
        grid: Grid | null;                  // its grid (the column goes along with a window that was alone in it)
        leftColumn: Column | null;          // the column left of that one
        above: Window | null;               // the window above it in that column
        alone: boolean;                     // it was the only window of its column
    }

    export interface GestureDrag {
        id: number;
        client: ClientWrapper;
        window: Window | null;              // the tiled window being carried (null: a floating one)
        startFrame: { x: number, y: number, width: number, height: number };
        startX: number;                     // the virtual pointer where the gesture began
        startY: number;
        x: number;
        y: number;
        edgeScroll: DndEdgeScroll | null;
        edgeTimer: Delayer | null;          // wakes the vertical edge check while the fingers rest
        edgeSince: number | null;           // when the window's centre got beyond the top or bottom edge
        edgeStep: number;
        edgeArmed: boolean;
        moved: boolean;                     // the window changed desktop during the drag
        origin: GestureOrigin | null;       // its place before the first desktop change
    }

    export interface Drag {
        client: ClientWrapper;
        floating: boolean;
        apply: () => void;
        stop: () => void;
    }

    export interface Config {
        tileMaximized: boolean;
        untileOnDrag: boolean;
        floatingKeepAbove: boolean;
        cursorFollowsFocus: boolean;
        defaultColumnWidth: string;
        gapsInnerHorizontal: number;
        dropToTile: boolean;
        dndEdgeViewScrollTriggerWidth: number;
        dndEdgeViewScrollDelay: number;
        dndEdgeViewScrollMaxSpeed: number;
        rememberColumnWidth: boolean;
    }
}

interface InsertTarget {
    column: number;
    tile: number | null;
    rect: { x: number, y: number, width: number, height: number } | null;
}
