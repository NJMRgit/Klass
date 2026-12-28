class World {
    private readonly desktopManager: DesktopManager;
    private readonly clientManager: ClientManager;
    private readonly pinManager: PinManager;
    private readonly workspaceSignalManager: SignalManager;
    private readonly focusPasser: FocusPassing.Passer;
    private readonly keyBindings: KeyBindings;
    private readonly actions: Actions;
    private keyBindingsReleased = false;
    private settingsStartedAt = 0;
    private static readonly settingsStartTimeout = 10000;
    private readonly screenResizedDelayer: Delayer;
    private readonly gestureEndDelayer: Delayer;
    private readonly gestureAnimationTimer: QmlTimer | null;
    private readonly minSizeTimer: QmlTimer | null;
    private destroyed = false;
    private ownsKeyBindings = false;
    private gestureDesktop: Desktop|null = null;
    private gestureRawId: number|undefined = undefined;
    private gestureVisualId: number|undefined = undefined;
    // niri: a focus action (a key, a new window) during a swipe replaces the swipe's view movement; the rest of the swipe
    // does nothing. The window that had the focus when the swipe began, and the swipe that was cut by a change of it.
    private gestureActiveAtStart: KwinClient|null = null;
    private gestureCutId: number|undefined = undefined;
    private gestureAnimation: { from: number, to: number, start: number, spring: NiriAnimation|null, visual?: boolean } | null = null;
    private readonly gestureSettleDuration: number;
    private readonly gestureDesktopSwitch: boolean;
    private readonly closeRelayoutDelayer: Delayer;
    private readonly closeRelayoutDelay: number;
    private arrangeHeld = false;
    public readonly dynamicDesktops: DynamicDesktops;
    // set by Klass: the key-down action focuses through it when the held key is pressed (see focusUnderPointer)
    public focusFollowsMouse: FocusFollowsMouse | null = null;
    public readonly desktopAutoBackAndForth: boolean;
    public readonly desktopBindNames: string[];
    // the desktop each output showed at the last change, and the one before it (niri's back-and-forth, per monitor)
    private readonly shownDesktops = new Map<string, KwinDesktop>();
    private readonly previousDesktops = new Map<string, KwinDesktop>();
    // set once two outputs show different desktops: the per-screen setting is on (a script cannot read the setting)
    private perScreenSeen = false;
    private overview!: Overview;
    private outputBackgrounds: Record<string, string> = {};
    private readonly shortcutKeys: Record<string, string[]>;
    private readonly layoutProfiles: LayoutProfiles;
    private readonly presetStrings: { widths: string, heights: string };

    private readonly viewAnimationConfig: { animHorizontalViewMovement: string, animationsOff: boolean, animationsSlowdown: number };

    constructor(config: Config, keyBindings: KeyBindings | null = null, layout: World.Layout | null = null) {
        setCursorWarpConfig(config);
        this.presetStrings = { widths: config.presetWidths, heights: config.presetHeights };
        this.viewAnimationConfig = config;
        this.shortcutKeys = config.shortcutKeys;
        const focusPasser = new FocusPassing.Passer();
        this.focusPasser = focusPasser;
        this.workspaceSignalManager = initWorkspaceSignalHandlers(this, focusPasser);

        try {
            this.layoutProfiles = new LayoutProfiles(config, layoutConfig => World.buildProfile(layoutConfig));

            // niri's floating layer takes the presets relative to the work area
            let floatingPresetWidths = { getOrdered: (size: number): number[] => [] };
            let floatingPresetHeights = { getOrdered: (size: number): number[] => [] };
            try {
                floatingPresetWidths = new PresetWidths(config.presetWidths, 0);
                floatingPresetHeights = new PresetWidths(config.presetHeights, 0);
            } catch (error: any) {
                log("failed to parse the floating presets:", error);
            }

            const actionsConfig = {
                floatingPresetWidths: floatingPresetWidths,
                floatingPresetHeights: floatingPresetHeights,
                manualScrollStep: config.manualScrollStep,
                columnWidthStep: config.columnWidthStep,
                windowHeightStep: config.windowHeightStep,
                verticalResizeStep: config.verticalResizeStep,
                clampDesktopIndex: (index: number) => this.dynamicDesktops.clampIndex(index),
                emptyDesktopNextToCurrent: (below: boolean) => this.dynamicDesktops.emptyDesktopNextToCurrent(below),
                releaseNewDesktop: () => this.dynamicDesktops.releaseReserved(),
                columnWidthChanges: SizeChange.parseList(config.columnWidthSet),
                windowHeightChanges: SizeChange.parseList(config.windowHeightSet),
            };
            this.actions = new Actions(actionsConfig);
            if (keyBindings === null) {
                this.ownsKeyBindings = true;
                this.keyBindings = new KeyBindings(this, actionsConfig, config.shortcutKeys);
            } else {
                this.keyBindings = keyBindings;
                keyBindings.setActions(this, actionsConfig);
            }

            this.screenResizedDelayer = new Delayer(1000, () => {
                // this delay ensures that docks are taken into account by `Workspace.clientArea`
                for (const desktop of this.desktopManager.getAllDesktops()) {
                    desktop.onLayoutChanged();
                }
                this.update();
            });

            this.gestureSettleDuration = config.gestureSettleDuration;
            this.gestureDesktopSwitch = config.gestureDesktopSwitch;
            this.gestureEndDelayer = new Delayer(40, () => this.gestureRelease());
            this.gestureAnimationTimer = initQmlTimer();
            if (this.gestureAnimationTimer !== null) {
                this.gestureAnimationTimer.interval = 16;
                this.gestureAnimationTimer.repeat = true;
                this.gestureAnimationTimer.triggered.connect(() => this.gestureAnimationStep());
            } else {
                log("failed to create the gesture animation timer");
            }

            // KWin has no signal for a change of a client's minimum size: look twice a second
            this.minSizeTimer = initQmlTimer();
            let minSizeTicks = 0;
            if (this.minSizeTimer !== null) {
                this.minSizeTimer.interval = 500;
                this.minSizeTimer.repeat = true;
                this.minSizeTimer.triggered.connect(() => {
                    let changed = false;
                    const checkHidden = (minSizeTicks++ & 3) === 0;
                    // a panel can change the space it reserves without moving (Plasma's "Windows go below" panels do it when
                    // edit mode ends), and KWin tells scripts nothing then: compare the work area too
                    for (const desktop of this.desktopManager.getAllDesktops()) {
                        // shown desktops are checked every tick; hidden ones every 2 s (they are refreshed when shown)
                        if ((checkHidden || desktop.isShown()) && desktop.grid.minHeightsChanged()) {
                            desktop.onLayoutChanged();
                            changed = true;
                        }
                        if (desktop.isAreaStale()) {
                            const output = desktop.outputName;
                            for (const sameOutput of this.desktopManager.getAllDesktops()) {
                                if (sameOutput.outputName === output) {
                                    sameOutput.onLayoutChanged();
                                }
                            }
                            changed = true;
                        }
                    }
                    if (changed) {
                        this.update();
                    }
                });
                this.minSizeTimer.start();
            } else {
                log("failed to create the minimum-size timer");
            }

            this.closeRelayoutDelay = config.closeRelayoutDelay;
            this.closeRelayoutDelayer = new Delayer(config.closeRelayoutDelay, () => {
                this.arrangeHeld = false;
                this.update();
            });

            this.pinManager = new PinManager();

            this.desktopManager = new DesktopManager(
                this.pinManager,
                this.layoutProfiles,
                focusPasser,
                new DesktopFilter(config.tiledDesktops),
                () => this.getFocusedTileOutput(),
            );
            this.clientManager = new ClientManager(config, this, this.desktopManager, this.pinManager);
            this.clientManager.setRememberedColumns(layout?.rememberedColumns ?? {});
            warpFrame.provider = kwinClient => this.clientManager.getWarpFrame(kwinClient);
            this.dynamicDesktops = new DynamicDesktops(
                {
                    enabled: config.dynamicDesktops,
                    emptyAbove: config.emptyDesktopAboveFirst,
                    names: DynamicDesktops.parseNames(config.namedDesktops),
                },
                desktop => this.clientManager.isDesktopOccupied(desktop),
                layout?.namedDesktops ?? [],
                (oldDesktop, newDesktop) => {
                    for (const [name, desktop] of this.previousDesktops) {
                        if (desktop === oldDesktop) {
                            this.previousDesktops.set(name, newDesktop);
                        }
                    }
                },
            );
            this.desktopAutoBackAndForth = config.desktopAutoBackAndForth;
            this.desktopBindNames = DynamicDesktops.parseNames(config.desktopBindNames);
            if (layout?.previousDesktop !== undefined) {
                const previous = Workspace.desktops.find(desktop => desktop.id === layout.previousDesktop);
                if (previous !== undefined) {
                    for (const output of Workspace.screens) {
                        this.previousDesktops.set(output.name, previous);
                    }
                }
            }
            this.overview = new Overview(this, this.clientManager, this.desktopManager);
            try {
                if (layout !== null) {
                    this.clientManager.prepareRestore(layout.floating, layout.manual, layout.floatingFrames);
                }
                ClientState.Tiled.savedOwnFrames = new Map((layout?.ownFrames ?? []).filter(saved => saved !== null && typeof saved === "object" && typeof saved.id === "string" && Number.isFinite(saved.at)).map(saved => [saved.id, saved]));
                this.addExistingClients(layout);
            } catch (error: any) {
                log("failed to restore the saved clients, starting clean:", error, error?.stack);
            } finally {
                ClientState.Tiled.savedOwnFrames = new Map();
            }
            if (layout !== null) {
                try {
                    this.restoreLayout(layout, config);
                } catch (error: any) {
                    log("failed to restore the saved layout, starting clean:", error, error?.stack);
                }
            }
            // the focused window keeps the focus (KWin does not say it again)
            const active = Workspace.activeWindow;
            if (active !== null && this.clientManager.hasClient(active)) {
                this.clientManager.onClientFocused(active);
            }
            if (layout !== null) {
                try {
                    this.restoreViews(layout);
                } catch (error: any) {
                    log("failed to restore the saved views, starting clean:", error, error?.stack);
                }
            }
            this.rememberShownDesktops();
            this.update();
            this.clientManager.armStartupTimer();
        } catch (error: any) {
            // the signal handlers and timers of a half-built world must not outlive it (the caller may build another)
            this.abortConstruction();
            throw error;
        }
    }

    private static buildProfile(config: Config): LayoutProfile {
        let presetWidths = {
            cycle: (column: Column, forwards: boolean) => {},
            getWidths: (minWidth: number, maxWidth: number, tilingAreaWidth: number): number[] => [],
        };
        try {
            presetWidths = new PresetWidths(config.presetWidths, config.gapsInnerHorizontal);
        } catch (error: any) {
            notificationInvalidPresetWidths.sendEvent();
            log("failed to parse presetWidths:", error);
        }

        let presetHeights = {
            getOrdered: (tilingAreaHeight: number): number[] => [],
        };
        try {
            presetHeights = new PresetWidths(config.presetHeights, config.gapsInnerVertical);
        } catch (error: any) {
            log("failed to parse presetHeights:", error);
        }

        let defaultColumnWidth: ((tilingAreaWidth: number) => number) | null = null;
        if (config.defaultColumnWidth.trim() !== "") {
            try {
                defaultColumnWidth = PresetWidths.parseWidth(config.defaultColumnWidth, config.gapsInnerHorizontal);
            } catch (error: any) {
                log("invalid defaultColumnWidth:", config.defaultColumnWidth, error);
            }
        }

        const tabs = resolveTabIndicator(config);
        const layout: LayoutConfig = {
            gapsInnerHorizontal: config.gapsInnerHorizontal,
            gapsInnerVertical: config.gapsInnerVertical,
            offScreenOpacity: config.offScreenOpacity / 100.0,
            tabbedColumnsByDefault: config.tabbedColumnsByDefault,
            tabIndicatorEnabled: config.tabIndicatorEnabled,
            tabIndicatorWidth: tabs.tabIndicatorWidth,
            tabIndicatorGap: tabs.tabIndicatorGap,
            tabIndicatorLength: tabs.tabIndicatorLength,
            tabIndicatorPosition: tabs.tabIndicatorPosition,
            tabIndicatorHideWhenSingleTab: config.tabIndicatorHideWhenSingleTab,
            tabIndicatorPlaceWithinColumn: tabs.tabIndicatorPlaceWithinColumn,
            tabIndicatorGapsBetweenTabs: tabs.tabIndicatorGapsBetweenTabs,
            resizeNeighborColumn: config.resizeNeighborColumn,
            reMaximize: config.reMaximize,
            tileMaximized: config.tileMaximized,
            tileFullScreen: config.tileFullScreen,
            hideTitlebars: config.hideTitlebars,
            skipSwitcher: config.skipSwitcher,
            tiledKeepBelow: config.tiledKeepBelow,
            maximizedKeepAbove: config.floatingKeepAbove,
            untileOnDrag: config.untileOnDrag,
        };
        return {
            desktop: {
                marginTop: config.gapsOuterTop,
                marginBottom: config.gapsOuterBottom,
                marginLeft: config.gapsOuterLeft,
                marginRight: config.gapsOuterRight,
                scroller: World.createScroller(config),
                clamper: (config.scrollingLazy || config.scrollingOnOverflow) ? new EdgeClamper(config.centerGridWhenFits) : new CenterClamper(),
                alwaysCenterSingleColumn: config.alwaysCenterSingleColumn,
                maximizeSingleColumn: config.maximizeSingleColumn,
                gestureScroll: config.gestureScroll,
                gestureScrollInvert: config.gestureScrollInvert,
                gestureScrollStep: config.gestureScrollStep,
            },
            layout: layout,
            presetWidths: presetWidths,
            presetHeights: presetHeights,
            columnResizer: config.scrollingCentered ? new RawResizer(presetWidths) : new ContextualResizer(presetWidths),
            defaultColumnWidth: defaultColumnWidth,
            look: null,
            fullscreenBackdropColor: undefined,
            backgroundColor: undefined,
        };
    }

    private static createScroller(config: Config) {
        if (config.scrollingOnOverflow) {
            return new OnOverflowScroller();
        } else if (config.scrollingLazy) {
            return new LazyScroller();
        } else if (config.scrollingCentered) {
            return new CenteredScroller();
        } else if (config.scrollingGrouped) {
            return new GroupedScroller();
        } else {
            log("No scrolling mode selected, using default");
            return new LazyScroller();
        }
    }

    private addExistingClients(layout: World.Layout | null) {
        let kwinClients = Workspace.windows;
        const columns = layout !== null && Array.isArray(layout.columns) ? layout.columns : [];
        if (layout !== null) {
            const order = new Map<string, number>();
            for (const column of columns) {
                if (column === null || typeof column !== "object" || !Array.isArray(column.windows)) {
                    continue;
                }
                for (const window of column.windows) {
                    if (window !== null && typeof window === "object" && typeof window.id === "string") {
                        order.set(window.id, order.size);
                    }
                }
            }
            kwinClients = kwinClients.slice().sort((a, b) => (order.get(String(a.internalId)) ?? Infinity) - (order.get(String(b.internalId)) ?? Infinity));
        }
        const outputs = new Map<string, string>();
        if (layout !== null) {
            for (const column of columns) {
                if (column === null || typeof column !== "object" || !Array.isArray(column.windows)) {
                    continue;
                }
                for (const window of column.windows) {
                    if (window !== null && typeof window === "object" && typeof window.id === "string" && typeof column.output === "string") {
                        outputs.set(window.id, column.output);
                    }
                }
            }
        }
        for (const kwinClient of kwinClients) {
            try {
                this.clientManager.addClient(kwinClient, true, outputs.get(String(kwinClient.internalId)));
            } catch (error: any) {
                log("failed to add a client while restoring:", error, error?.stack);
            }
        }
    }

    // the state that is not in the windows themselves, to rebuild the world after a reload
    public captureLayout(at = Date.now()): World.Layout {
        const columns: World.Layout["columns"] = [];
        const views: World.Layout["views"] = [];
        for (const [key, desktop] of this.desktopManager.getKeyedDesktops()) {
            for (const column of desktop.grid.getColumns()) {
                columns.push({
                    windows: column.getWindows().map(window => ({
                        id: String(window.client.kwinClient.internalId),
                        fullScreen: window.client.kwinClient.fullScreen,
                        windowedFullScreen: window.client.windowedFullScreen,
                        maximizedMode: window.client.getMaximizedMode() ?? MaximizedMode.Unmaximized,
                        fixedHeight: window.fixedHeight,
                        presetHeightIndex: window.presetHeightIndex,
                        heightWeight: window.heightWeight,
                    })),
                    heightRatios: column.getHeightRatios(),
                    tabbed: column.isTabbed(),
                    output: desktop.outputName,
                    width: column.captureWidth(),
                });
            }
            const focused = desktop.grid.getLastFocusedWindow();
            views.push({
                desktop: key,
                scrollX: desktop.getScrollX(),
                focused: focused === null ? null : String(focused.client.kwinClient.internalId),
            });
        }
        const floating = this.clientManager.captureFloating();
        // where tiled windows were before Klass tiled them, and where the tile is now: the next run tells a window that
        // has not yet moved back (a fast switch) from one the user moved
        const ownFrames: World.Layout["ownFrames"] = [];
        for (const [, desktop] of this.desktopManager.getKeyedDesktops()) {
            for (const column of desktop.grid.getColumns()) {
                for (const window of column.getWindows()) {
                    const id = String(window.client.kwinClient.internalId);
                    const own = ClientState.Tiled.ownFrames.get(id);
                    if (own !== undefined) {
                        const tile = roundQtRect(window.client.kwinClient.frameGeometry);
                        ownFrames.push({ id, own: [own.x, own.y, own.width, own.height], tile: [tile.x, tile.y, tile.width, tile.height], at });
                    }
                }
            }
        }
        const previousDesktop = this.getPreviousDesktop(this.getFocusedOutput());
        return {
            presetWidths: this.presetStrings.widths, presetHeights: this.presetStrings.heights,
            columns, views, floating: floating.floating, manual: floating.manual, floatingFrames: floating.floatingFrames, ownFrames,
            namedDesktops: this.dynamicDesktops.captureNamed(),
            previousDesktop: previousDesktop !== null && Workspace.desktops.includes(previousDesktop) ? previousDesktop.id : undefined,
            rememberedColumns: this.clientManager.captureRememberedColumns(),
        };
    }

    private restoreLayout(layout: World.Layout, config: Config) {
        const byId = new Map<string, KwinClient>();
        for (const kwinClient of Workspace.windows) {
            byId.set(String(kwinClient.internalId), kwinClient);
        }
        const lastColumns = new Map<Grid, Column | null>();
        const savedColumns = Array.isArray(layout.columns) ? layout.columns : [];
        for (const savedColumn of savedColumns) {
            if (savedColumn === null || typeof savedColumn !== "object" || !Array.isArray(savedColumn.windows)) {
                continue;
            }
            const windows: Window[] = [];
            const savedWindows: typeof savedColumn.windows = [];
            for (const saved of savedColumn.windows) {
                if (saved === null || typeof saved !== "object" || typeof saved.id !== "string") {
                    continue;
                }
                const kwinClient = byId.get(saved.id);
                const window = kwinClient === undefined ? null : this.clientManager.findOwnTiledWindow(kwinClient);
                if (window === null || window.client.kwinClient !== kwinClient) {
                    continue;
                }
                windows.push(window);
                savedWindows.push(saved);
                if (saved.fullScreen === true) {
                    window.client.windowedFullScreen = saved.windowedFullScreen === true;
                    window.client.setFullScreen(true);
                    if (window.client.windowedFullScreen) {
                        window.onFullScreenChanged(true);
                    }
                } else if (Number.isInteger(saved.maximizedMode) && saved.maximizedMode >= MaximizedMode.Unmaximized && saved.maximizedMode <= MaximizedMode.Maximized && saved.maximizedMode !== MaximizedMode.Unmaximized) {
                    window.client.setMaximize(
                        saved.maximizedMode === MaximizedMode.Horizontally || saved.maximizedMode === MaximizedMode.Maximized,
                        saved.maximizedMode === MaximizedMode.Vertically || saved.maximizedMode === MaximizedMode.Maximized,
                    );
                }
            }
            if (windows.length === 0) {
                continue;
            }

            const column = windows[0].column;
            for (const window of windows) {
                if (window.column !== column && window.column.grid === column.grid) {
                    window.moveToColumn(column, true, FocusPassing.Type.None);
                }
            }
            const grid = column.grid;
            grid.moveColumn(column, lastColumns.get(grid) ?? null);
            lastColumns.set(grid, column);

            const ratios = Array.isArray(savedColumn.heightRatios) && savedColumn.heightRatios.every(ratio => typeof ratio === "number" && Number.isFinite(ratio) && ratio > 0) ? savedColumn.heightRatios : [];
            if (column.getWindowCount() === ratios.length) {
                column.setHeightRatios(ratios);
            }
            if (column.getWindowCount() === savedWindows.length) {
                savedWindows.forEach((saved, i) => {
                    if (saved.fixedHeight !== undefined) {
                        windows[i].heightWeight = typeof saved.heightWeight === "number" && Number.isFinite(saved.heightWeight) && saved.heightWeight > 0 ? saved.heightWeight : 1;
                        windows[i].fixedHeight = typeof saved.fixedHeight === "number" && Number.isFinite(saved.fixedHeight) && saved.fixedHeight > 0 ? saved.fixedHeight : null;
                        windows[i].presetHeightIndex = Number.isInteger(saved.presetHeightIndex) ? saved.presetHeightIndex ?? null : null;
                    }
                });
                column.resizeWindows();
            }
            if (typeof savedColumn.tabbed === "boolean") {
                column.setTabbed(savedColumn.tabbed);
            }
            // niri's Column::update_config: proportional widths are resolved again against the new area and gaps, fixed
            // ones stay; the preset index goes when the preset widths changed, preset heights become automatic
            if (savedColumn.width !== undefined && savedColumn.width !== null && typeof savedColumn.width === "object" && Number.isFinite(savedColumn.width.width)) {
                column.restoreWidth(savedColumn.width, layout.presetWidths === undefined || layout.presetWidths === config.presetWidths);
            }
            if (layout.presetHeights !== undefined && layout.presetHeights !== config.presetHeights) {
                column.convertHeightsToAutoForConfig();
            }
        }
        ClientState.Tiled.savedOwnFrames = new Map();
    }

    private restoreViews(layout: World.Layout) {
        const byId = new Map<string, KwinClient>();
        for (const kwinClient of Workspace.windows) {
            byId.set(String(kwinClient.internalId), kwinClient);
        }
        const views = Array.isArray(layout.views) ? layout.views : [];
        for (const view of views) {
            if (view === null || typeof view !== "object" || typeof view.desktop !== "string" || typeof view.scrollX !== "number" || !Number.isFinite(view.scrollX)) {
                continue;
            }
            const desktop = this.desktopManager.getDesktopByKey(view.desktop);
            if (desktop === undefined) {
                continue;
            }
            const kwinClient = typeof view.focused === "string" ? byId.get(view.focused) : undefined;
            const window = kwinClient === undefined ? null : this.clientManager.findOwnTiledWindow(kwinClient);
            const active = Workspace.activeWindow === null ? null : this.clientManager.findOwnTiledWindow(Workspace.activeWindow);
            if (window !== null && window.column.grid === desktop.grid && (active === null || active.column.grid !== desktop.grid)) {
                window.column.onWindowFocused(window);
            }
            desktop.setScroll(view.scrollX, true);
            // the focused window may be a tiled one that was not in the saved layout: keep it in view
            const focusedColumn = desktop.grid.getLastFocusedColumn();
            if (focusedColumn !== null && focusedColumn.getWidth() <= desktop.tilingArea.width && !Range.contains(desktop.getCurrentVisibleRange(), focusedColumn)) {
                desktop.fitColumnInView(focusedColumn);
            }
        }
    }

    private getFocusedTileOutput() {
        const active = Workspace.activeWindow;
        if (active === null || this.clientManager === undefined) {
            return null;
        }
        const window = this.clientManager.findOwnTiledWindow(active);
        if (window !== null) {
            return window.column.grid.desktop.outputName;
        }
        // a floating window is on the output it is on
        return this.clientManager.isFloating(active) && active.output ? active.output.name : null;
    }

    public onWindowRemoved(kwinClient: KwinClient) {
        this.overview.onWindowRemoved(kwinClient);
        this.dynamicDesktops.onWindowRemoved(kwinClient);
    }

    public onClientRemovedFromManager(kwinClient: KwinClient) {
        this.overview.onWindowRemoved(kwinClient);
    }

    // do() calls that are running: KWin signals fired inside one run do() again on a half-done state, and the effects are
    // told once the outermost one is done
    private nesting = 0;

    private update() {
        const focusedOutput = this.getFocusedTileOutput();
        if (focusedOutput !== null) {
            // a column moved to another output with the focus keeps the activation: no focus event says where it is now
            this.desktopManager.rememberFocusedOutput(focusedOutput);
        }
        this.dynamicDesktops.update();
        if (this.clientManager.hasDynamicRules() || this.layoutProfiles.hasLooks()) {
            // is-focused, is-active, is-floating ... may have changed; a window may be on another desktop or output with
            // another look
            this.clientManager.refreshRules();
        }
        this.updateOutputBackgrounds();
        if (this.arrangeHeld) {
            this.flushChannels();
            return;
        }
        const currentDesktop = this.desktopManager.getCurrentDesktop();
        let layoutChanged = false;
        if (currentDesktop !== undefined) {
            layoutChanged = currentDesktop.arrange() || layoutChanged;
        }
        // like niri, every desktop stays laid out
        for (const desktop of this.desktopManager.getAllDesktops()) {
            // a desktop KWin removed but has not said so yet is dead: it goes when KWin's desktop list changes
            if (desktop !== currentDesktop && Workspace.desktops.includes(desktop.kwinDesktop)) {
                layoutChanged = desktop.arrange() || layoutChanged;
            }
        }
        flushCursorWarp();
        this.flushChannels();
        if (layoutChanged) {
            this.overview.markLayoutDirty();
        }
        // the overview shows the change on the frame it happens, not after its next poll
        if (overviewActive()) {
            try {
                this.overview.sendLayout();
            } catch (error: any) {
                // a desktop KWin is removing: the next poll sends the layout
                log("failed to send the overview layout:", error, error?.stack);
            }
        }
    }

    private flushChannels() {
        if (this.nesting === 0) {
            flushEffectChannels();
        }
    }

    // niri's layout.background-color of every output, with the layout {} of the desktop on it merged over
    private updateOutputBackgrounds() {
        if (this.layoutProfiles.isEmpty()) {
            return;
        }
        const colors: Record<string, string> = {};
        for (const output of Workspace.screens) {
            const desktop = this.desktopManager.getDesktopInCurrentActivity(currentDesktopOn(output), output.name);
            const color = desktop?.profile.backgroundColor;
            if (color !== undefined) {
                colors[output.name] = color;
            }
        }
        let changed = false;
        for (const name of Object.keys(colors)) {
            if (this.outputBackgrounds[name] !== colors[name]) {
                changed = true;
                break;
            }
        }
        if (!changed) {
            for (const name of Object.keys(this.outputBackgrounds)) {
                if (!(name in colors)) {
                    changed = true;
                    break;
                }
            }
        }
        if (!changed) {
            return;
        }
        this.outputBackgrounds = colors;
        setOutputBackgrounds(colors);
    }

    // niri's double resize-click on an edge: the column width toggles (left, right) or the window height resets (top,
    // bottom)
    public doResizeEdgeDoubleClick(window: Window, horizontal: boolean, vertical: boolean) {
        this.do((clientManager, desktopManager) => {
            window.client.focus();
            const column = window.column;
            const grid = column.grid;
            if (horizontal) {
                this.actions.columnWidthMaximize(clientManager, desktopManager, window, column, grid);
            }
            if (vertical) {
                this.actions.windowHeightReset(clientManager, desktopManager, window, column, grid);
            }
        });
    }

    private runAndUpdate(f: () => void) {
        this.nesting++;
        let failure: unknown = null;
        try {
            f();
        } catch (error) {
            failure = error;
        } finally {
            this.nesting--;
        }
        try {
            this.overview?.markLayoutDirty();
            this.update();
        } catch (error: any) {
            log("failed to update the world:", error, error?.stack);
            if (failure === null) {
                failure = error;
            }
        } finally {
            try {
                this.flushChannels();
            } catch (error: any) {
                log("failed to flush the effect channels:", error, error?.stack);
                if (failure === null) {
                    failure = error;
                }
            }
        }
        if (failure !== null) {
            throw failure;
        }
    }

    public do(f: (clientManager: ClientManager, desktopManager: DesktopManager) => void) {
        this.runAndUpdate(() => f(this.clientManager, this.desktopManager));
    }

    public doIfTiled(
        kwinClient: KwinClient,
        f: (clientManager: ClientManager, desktopManager: DesktopManager, window: Window, column: Column, grid: Grid) => void,
    ) {
        const window = this.clientManager.findTiledWindow(kwinClient);
        if (window === null) {
            return;
        }
        const column = window.column;
        const grid = column.grid;
        this.runAndUpdate(() => f(this.clientManager, this.desktopManager, window, column, grid));
    }

    public doIfTiledFocused(
        f: (clientManager: ClientManager, desktopManager: DesktopManager, window: Window, column: Column, grid: Grid) => void,
    ) {
        if (Workspace.activeWindow === null || Workspace.activeWindow.desktopWindow) {
            // niri always has a focused window: the actions work on the one that had it last
            const window = this.getCurrentGridWindowToFocus();
            if (window === null) {
                return;
            }
            window.focus();
        }
        const active = Workspace.activeWindow;
        if (active !== null) {
            this.doIfTiled(active, f);
        }
    }

    private getCurrentGridWindowToFocus() {
        let window: Window|null = null;
        this.do((clientManager, desktopManager) => {
            window = desktopManager.getCurrentDesktop()?.grid.getLastFocusedWindow() ?? null;
        });
        return window as Window|null;
    }

    // niri's two layers: with a floating window focused the focus keys act on the floating layer only
    public doFocusLayered(
        f: (clientManager: ClientManager, desktopManager: DesktopManager, window: Window, column: Column, grid: Grid) => void,
        floating: (clientManager: ClientManager, active: KwinClient) => void,
    ) {
        const active = Workspace.activeWindow;
        if (active !== null && this.clientManager.isUserFloating(active) && !active.fullScreen) {
            this.do(clientManager => floating(clientManager, active));
            return;
        }
        this.doIfTiledFocusedOrEnterGrid(f);
    }

    // the edge-scroll option: focus the column beside the tiled active window; false when there is none that way
    public edgeScrollStep(dx: number) {
        const active = Workspace.activeWindow;
        if (active === null || this.clientManager.findTiledWindow(active) === null) {
            return false;
        }
        const before = Workspace.activeWindow;
        this.doIfTiled(active, dx < 0 ? this.actions.focusLeft : this.actions.focusRight);
        return Workspace.activeWindow !== before;
    }

    public doFocusInDirection(
        f: (clientManager: ClientManager, desktopManager: DesktopManager, window: Window, column: Column, grid: Grid) => void,
        dx: number,
        dy: number,
    ) {
        this.doFocusLayered(f, (cm, active) => cm.focusFloatingDirectional(active, dx, dy));
    }

    // like `doIfTiledFocused`, but the focus moves into the grid when no tiled window has it
    // (`desktopStep`: on an empty desktop switch that many desktops instead)
    public doIfTiledFocusedOrEnterGrid(
        f: (clientManager: ClientManager, desktopManager: DesktopManager, window: Window, column: Column, grid: Grid) => void,
        desktopStep?: number,
    ) {
        const active = Workspace.activeWindow;
        if (active === null || this.clientManager.findTiledWindow(active) === null) {
            this.do((clientManager, desktopManager) => {
                const desktop = desktopManager.getCurrentDesktop();
                const window = desktop === undefined ? null : desktop.grid.getLastFocusedWindow();
                if (window !== null) {
                    window.focus();
                } else if (desktopStep !== undefined) {
                    // an empty desktop: nothing to enter, so switch desktop, as niri's focus-window-or-workspace does
                    Actions.switchDesktop(desktopStep, desktopManager);
                }
            });
            return;
        }
        this.doIfTiled(active, f);
    }

    // runs `f` for a tiled focused window, `floating` for a floating one
    public doIfTiledFocusedOrFloating(
        f: (clientManager: ClientManager, desktopManager: DesktopManager, window: Window, column: Column, grid: Grid) => void,
        floating: (clientManager: ClientManager, active: KwinClient, desktopManager: DesktopManager) => void,
    ) {
        const active = Workspace.activeWindow;
        if (active !== null && this.clientManager.isUserFloating(active)) {
            this.do((clientManager, desktopManager) => floating(clientManager, active, desktopManager));
            return;
        }
        this.doIfTiledFocused(f);
    }

    // runs `f` for a tiled focused window; a floating one moves by (dx, dy)
    public doIfTiledFocusedOrMoveFloating(
        f: (clientManager: ClientManager, desktopManager: DesktopManager, window: Window, column: Column, grid: Grid) => void,
        dx: number,
        dy: number,
    ) {
        const active = Workspace.activeWindow;
        if (active !== null && this.clientManager.moveFloatingClient(active, dx, dy)) {
            return;
        }
        this.doIfTiledFocused(f);
    }

    public holdArrangeForClose() {
        if (this.closeRelayoutDelay === 0) {
            return;
        }
        this.arrangeHeld = true;
        this.closeRelayoutDelayer.run();
    }

    public holdArrange() {
        this.arrangeHeld = true;
    }

    public releaseArrangeHold() {
        this.arrangeHeld = false;
    }

    public isScrollBusy() {
        if (this.gestureAnimation !== null) {
            return true;
        }
        const desktop = this.getGestureDesktop();
        return desktop !== undefined && desktop.isGestureScrolling();
    }

    private getGestureDesktop() {
        return this.gestureDesktop !== null ? this.gestureDesktop : this.getDesktopUnderPointer();
    }

    // niri's touchpad gestures act on the output under the pointer, whichever output has the focus, and work with that
    // output's width
    private getOutputUnderPointer() {
        return World.outputAt(Workspace.cursorPos);
    }

    private static outputAt(cursor: { x: number, y: number }) {
        return Workspace.screens.find(screen => {
            const geometry = Workspace.clientArea(ClientAreaOption.ScreenArea, screen, currentDesktopOn(screen));
            return cursor.x >= geometry.x && cursor.x < geometry.x + geometry.width && cursor.y >= geometry.y && cursor.y < geometry.y + geometry.height;
        });
    }

    private getDesktopUnderPointer() {
        const output = this.getOutputUnderPointer();
        if (output === undefined) {
            return this.desktopManager.getCurrentDesktop();
        }
        return this.desktopManager.getDesktopInCurrentActivity(currentDesktopOn(output), output.name) ?? this.desktopManager.getCurrentDesktop();
    }

    private endGestureOnOtherDesktop() {
        if (this.gestureDesktop !== null && this.gestureAnimation !== null && this.gestureDesktop !== this.getDesktopUnderPointer()) {
            const desktop = this.gestureDesktop;
            const animation = this.gestureAnimation;
            this.stopGestureAnimation();
            this.do(() => desktop.setScroll(animation.to, animation.spring !== null));
            this.gestureAnimationDone();
        }
    }

    public gestureScroll(amount: number) {
        this.gestureEndDelayer.stop();
        this.endGestureOnOtherDesktop();
        this.stopGestureAnimation();
        this.do((clientManager, desktopManager) => {
            const currentDesktop = this.getGestureDesktop();
            if (currentDesktop !== undefined) {
                this.gestureDesktop = currentDesktop;
                currentDesktop.gestureScroll(amount, Date.now());
            }
        });
    }

    // raw swipe from klass_swipe: the uncapped finger travel of a 3-finger horizontal swipe
    public gestureRaw(json: string) {
        let raw: unknown;
        try {
            raw = JSON.parse(json);
        } catch (error: any) {
            return;
        }
        if (raw === null || typeof raw !== "object" || Array.isArray(raw)) {
            log("gestureRaw: malformed payload");
            return;
        }
        const payload = raw as Record<string, any>;
        if (typeof payload.phase !== "string") {
            log("gestureRaw: malformed phase", payload);
            return;
        }
        if (payload.end !== undefined && typeof payload.end !== "boolean") {
            log("gestureRaw: malformed end", payload.end);
            return;
        }
        const phase = payload.phase;
        const end = payload.end === true;
        const id = typeof payload.id === "number" && Number.isFinite(payload.id) ? payload.id : undefined;
        const f = typeof payload.f === "number" && Number.isFinite(payload.f) ? payload.f : undefined;
        const d0 = typeof payload.d0 === "number" && Number.isFinite(payload.d0) ? payload.d0 : undefined;
        const ptr = payload.ptr === true;
        const cancelled = payload.c === true;
        if (!Array.isArray(payload.ev)) {
            log("gestureRaw: malformed event list", payload);
            return;
        }
        const ev: number[][] = [];
        for (const event of payload.ev) {
            if (Array.isArray(event) && event.length >= 2 && event.every((value: unknown) => typeof value === "number" && Number.isFinite(value))) {
                ev.push(event);
            } else {
                log("gestureRaw: ignoring malformed swipe event", event);
            }
        }
        // a: what the gesture's bind does (s view scroll, o overview, "" none of the polled ones); old effects send none
        const action = payload.a !== undefined ? payload.a : (f === 4 ? "o" : "s");
        if (typeof action !== "string") {
            log("gestureRaw: malformed action", action);
            return;
        }
        if (action === "") {
            return;
        }
        if (action === "w") {
            if (this.overview.isOpen()) {
                return; // the overview carries its own tiles
            }
            // the window drag: [ms, dx, dy] in pixels, the end carries c (the touchpad cancelled it)
            this.do((clientManager) => {
                for (const event of ev) {
                    if (event.length >= 3 && (event[1] !== 0 || event[2] !== 0)) {
                        clientManager.gestureDragUpdate(id ?? 0, event[1], event[2]);
                    }
                }
                if (end) {
                    clientManager.gestureDragFinish(cancelled);
                    clientManager.gestureDragEnded();
                }
            });
            return;
        }
        if (action === "o") {
            if (overviewEffectLoaded()) {
                if (phase === "v") {
                    this.overview.gestureUpdate(ev, id);
                }
                if (end) {
                    this.overview.gestureEnd();
                }
            }
            return;
        }
        if (phase === "h" && ev.length > 0 && id !== undefined && id === this.gestureCutId) {
            // the focus moved during this swipe (below): it has no say over the view any more
        } else if (phase === "h" && ev.length > 0) {
            this.gestureEndDelayer.stop();
            this.endGestureOnOtherDesktop();
            if (id !== this.gestureRawId) {
                // a swipe never continues the position or velocity of the one before it
                this.gestureRawId = id;
                this.cutGestureSettle();
                this.gestureCutId = undefined;
                this.gestureActiveAtStart = Workspace.activeWindow;
            } else if (this.focusMovedDuringGesture()) {
                this.cutGestureByFocus(id);
                return;
            }
            this.stopGestureAnimation();
            this.do((clientManager, desktopManager) => {
                const currentDesktop = this.getGestureDesktop();
                if (currentDesktop !== undefined) {
                    this.gestureDesktop = currentDesktop;
                    for (const event of ev) {
                        currentDesktop.gestureRawUpdate(event[1], event[0], d0 === undefined ? 0 : d0, ptr);
                    }
                    if (this.gestureVisualId !== id && currentDesktop.isRawGesture()) {
                        this.gestureVisualId = id;
                        swipeCall("begin", Object.assign({ id: id }, currentDesktop.getRawVisual()));
                    }
                }
            });
        }
        if (end) {
            this.gestureEndDelayer.stop();
            this.gestureRelease();
        }
    }

    // the focus is on another tiled window of the desktop the swipe scrolls than when the swipe began: a key action or a
    // window that opened and took the focus (the view has been scrolled to it already). Not another desktop (that swipe ends
    // where it began) and not a window outside the strip.
    private focusMovedDuringGesture() {
        const desktop = this.gestureDesktop;
        const active = Workspace.activeWindow;
        if (desktop === null || active === null || active === this.gestureActiveAtStart || !desktop.isRawGesture()) {
            return false;
        }
        const window = this.clientManager.findTiledWindow(active);
        return window !== null && window.column.grid.desktop === desktop;
    }

    private cutGestureByFocus(id: number|undefined) {
        const desktop = this.gestureDesktop;
        this.gestureCutId = id;
        this.gestureDesktop = null;
        if (desktop !== null) {
            desktop.gestureAbortRaw();
        }
        if (this.gestureVisualId === id && swipeVisualActive()) {
            swipeCall("cancel", { id: id });
        }
    }

    // the effect that delivers raw swipes went away (unloaded, a mode switch, KWin restarted it) while fingers were on
    // the touchpad: its end never comes, so the view would stay where the fingers left it, between two columns
    public gestureRawLost() {
        this.gestureEndDelayer.stop();
        this.gestureRelease();
        this.overview.gestureEnd();
        // a window carried by a drag swipe stays where the fingers left it
        this.do((clientManager) => {
            clientManager.gestureDragFinish(true);
            clientManager.gestureDragEnded();
        });
    }

    // a new swipe starts on the view where it is now, as niri's does
    private cutGestureSettle() {
        const desktop = this.gestureDesktop;
        if (desktop === null || !desktop.isGestureScrolling()) {
            return;
        }
        const x = desktop.getScrollX();
        this.stopGestureAnimation();
        this.gestureAnimationDone();
        this.do(() => desktop.setScroll(x, true));
    }

    public startPointerViewScroll() {
        if (typeof qmlBase !== "undefined") {
            (qmlBase as any).startSwipePoll();
        }
    }

    public gestureHintPreview(kind: string) {
        this.do((clientManager) => clientManager.gestureHintPreview(kind));
    }

    // focus-follows-mouse assigned to a held key: the key went down, focus the window under the pointer now
    public focusUnderPointer() {
        this.focusFollowsMouse?.focusNow();
    }

    // a Klass keyboard shortcut ran: focus-follows-mouse keeps its hands off for a moment (see FocusFollowsMouse.holdFocus)
    public noteKeyboardShortcut() {
        this.focusFollowsMouse?.holdFocus();
    }

    // the effects run pointer binds and mouse gestures through Klass's shortcuts too; a marker action just before them
    // tells the shortcut handler not to count that one as a keyboard command
    private pointerShortcuts = 0;
    private pointerShortcutAt = 0;
    public notePointerShortcut() {
        const now = Date.now();
        if (now - this.pointerShortcutAt > 250) {
            this.pointerShortcuts = 0;
        }
        this.pointerShortcutAt = now;
        this.pointerShortcuts++;
    }
    public consumePointerShortcut() {
        if (this.pointerShortcuts > 0 && Date.now() - this.pointerShortcutAt <= 250) {
            this.pointerShortcuts--;
            return true;
        }
        this.pointerShortcuts = 0;
        return false;
    }

    // niri's click on an output with no window under the pointer (a panel and the desktop are no window) focuses that
    // output, and so does focus-follows-mouse when the pointer enters it. Moving the pointer there alone does not: the
    // keys and the new windows stay on the focused output, not on KWin's active one (which follows the pointer).
    // `from`: where the pointer was, for focus-follows-mouse (it acts only when the output changes).
    public focusOutputAtPointer(from: { x: number, y: number } | null = null) {
        if (overviewActive() || plasmaEditMode()) {
            return;
        }
        const pos = Workspace.cursorPos;
        const output = World.outputAt(pos);
        if (output === undefined || (from !== null && World.outputAt(from) === output)) {
            return;
        }
        const top = FocusFollowsMouse.topWindowAt(pos);
        this.do((clientManager, desktopManager) => {
            if (top !== null && !top.dock && !top.desktopWindow && (top.normalWindow || top.dialog)) {
                // a click on a window: it takes the focus (or has it already, and the focused output is its own)
                if (from === null && top === Workspace.activeWindow) {
                    desktopManager.setForcedOutput(null);
                }
                return;
            }
            if (desktopManager.getFocusedOutput().name === output.name) {
                return;
            }
            // the output's own focused window gets the focus (niri: the focused monitor's active window), the pointer stays
            const window = desktopManager.getDesktopInCurrentActivity(currentDesktopOn(output), output.name)?.grid.getLastFocusedWindow() ?? null;
            const target = window !== null ? window.client.kwinClient : clientManager.getTopFloatingOnOutput(output);
            if (target !== null) {
                activateWindow(target, "focus-output-at-pointer");
            } else {
                desktopManager.setForcedOutput(output.name);
            }
        });
    }

    public toggleDragFloating() {
        this.do((clientManager, desktopManager) => clientManager.toggleDragFloating());
    }

    public toggleOverview() {
        // an open overview can still be closed
        if (plasmaEditMode() && !this.overview.isOpen()) {
            return;
        }
        if (!this.overview.toggle()) {
            kglobalaccel.call("/component/kwin", "org.kde.kglobalaccel.Component", "invokeShortcut", ["s"], ["Overview"], () => {});
        }
    }

    // the settings-toggle shortcut: closes Klass's settings window when there is one, otherwise starts it. While a
    // started one has not shown its window yet, more presses do nothing, so a quick double press opens only one.
    public toggleSettings() {
        const open = Workspace.windows.filter(window => Clients.isKlassSettings(window));
        if (open.length === 0) {
            if (this.settingsStartedAt !== 0 && Date.now() - this.settingsStartedAt < World.settingsStartTimeout) {
                return;
            }
            this.settingsStartedAt = Date.now();
            openSettingsWindow();
            return;
        }
        this.settingsStartedAt = 0;
        for (const window of open) {
            window.closeWindow();
        }
    }

    // a settings window showed up: the next press of the settings shortcut may start one again once it is gone
    public onSettingsWindowAdded() {
        this.settingsStartedAt = 0;
    }

    public toggleHotkeyOverlay() {
        toggleHotkeyOverlay();
    }

    public openOverview() {
        if (!this.overview.isOpen()) {
            this.toggleOverview();
        }
    }

    public closeOverview() {
        if (this.overview.isOpen()) {
            this.toggleOverview();
        }
    }

    public reapplyOpacities() {
        this.clientManager.reapplyOpacities();
    }

    public overviewWarmSoon() {
        this.overview.warmSoon();
    }

    public overviewWarm() {
        this.overview.warm();
    }

    public overviewPoll(json: string) {
        this.overview.poll(json);
    }

    public gestureScrollFinish(delayed: boolean) {
        if (delayed) {
            this.gestureEndDelayer.run();
        } else {
            this.gestureEndDelayer.stop();
            this.gestureRelease();
        }
    }

    private gestureRelease() {
        const desktop = this.getGestureDesktop();
        if (desktop === undefined || !desktop.isGestureScrolling()) {
            this.gestureDesktop = null;
            return;
        }
        let accidental = false;
        this.do(() => { accidental = desktop.gestureScrollAbortIfAccidental(); });
        if (accidental) {
            this.gestureDesktop = null;
            return;
        }
        const raw = desktop.isRawGesture() ? desktop.getRawRelease() : null;
        const from = desktop.getScrollX();
        const to = raw !== null ? raw.to : desktop.getGestureSettleTarget(Date.now());
        const visual = raw !== null && swipeVisualActive();
        if ((raw === null && from === to) || this.gestureSettleDuration === 0) {
            this.do((clientManager, desktopManager) => {
                desktop.setScroll(to, raw !== null);
            });
            if (visual) {
                swipeCall("cancel", { id: this.gestureRawId });
            }
            this.gestureAnimationDone();
            return;
        }
        if (visual && raw !== null) {
            swipeCall("release", { id: this.gestureRawId, from: from, to: to, v: raw.velocity });
            this.do(() => desktop.setScroll(to, true));
            // niri moves the focus when the fingers are lifted
            this.gestureFocusTarget(desktop);
        }
        this.gestureAnimation = { from: from, to: to, start: Date.now(), spring: raw !== null ? niriViewAnimation(this.viewAnimationConfig, from, to, raw.velocity) : null, visual: visual };
        this.gestureAnimationTimer?.start();
    }

    private gestureAnimationStep() {
        const animation = this.gestureAnimation;
        const desktop = this.getGestureDesktop();
        if (animation === null || desktop === undefined) {
            this.stopGestureAnimation();
            return;
        }
        const spring = animation.spring;
        const t = spring !== null ? (Date.now() - animation.start) / 1000 / spring.duration : (Date.now() - animation.start) / this.gestureSettleDuration;
        const x = spring !== null ? spring.value((Date.now() - animation.start) / 1000) : animation.from + (animation.to - animation.from) * easeOutCubic(t);
        if (animation.visual !== true) {
            this.do(() => desktop.setScroll(x, spring !== null));
        }
        if (t >= 1 || (spring !== null && spring.duration === 0)) {
            this.stopGestureAnimation();
            this.gestureAnimationDone();
        }
    }

    private stopGestureAnimation() {
        this.gestureAnimation = null;
        this.gestureAnimationTimer?.stop();
    }

    private gestureFocusTarget(desktop: Desktop) {
        this.do((clientManager, desktopManager) => {
            const focusedWindow = Workspace.activeWindow === null ? null : clientManager.findTiledWindow(Workspace.activeWindow);
            desktop.gestureScrollFinish(focusedWindow, Workspace.activeWindow !== null && focusedWindow === null, desktop === this.getDesktopUnderPointer());
        });
    }

    private gestureAnimationDone() {
        this.do((clientManager, desktopManager) => {
            const focusedWindow = Workspace.activeWindow === null ? null : clientManager.findTiledWindow(Workspace.activeWindow);
            const currentDesktop = this.getGestureDesktop();
            this.gestureDesktop = null;
            if (currentDesktop !== undefined) {
                // the focus does not follow a swipe on a desktop that is not the current one
                currentDesktop.gestureScrollFinish(focusedWindow, Workspace.activeWindow !== null && focusedWindow === null, currentDesktop === this.getDesktopUnderPointer());
            }
        });
    }

    // the fingers moved down: without natural scrolling that goes to the desktop below, like niri (up goes above)
    public gestureSwipeDesktop(down: boolean, natural: boolean) {
        this.gestureSwitchDesktop(down ? 1 : -1, natural);
    }

    // natural: the touchpad has natural scrolling on, which flips the swipe like it flips the view scroll (niri)
    public gestureSwitchDesktop(offset: number, natural = false) {
        if (!this.gestureDesktopSwitch) {
            return;
        }
        if (natural) {
            offset = -offset;
        }
        // the output under the pointer, like the effect's own swipe and niri's: not the one with the focus
        const output = this.getOutputUnderPointer() ?? this.getFocusedOutput();
        const index = Workspace.desktops.indexOf(currentDesktopOn(output)) + offset;
        if (index >= 0 && index < Workspace.desktops.length) {
            gotoDesktop(Workspace.desktops[index], "swipe", output);
        }
    }

    public releaseKeyBindings() {
        this.keyBindingsReleased = true;
        return this.keyBindings;
    }

    // the constructor threw: tear down what exists, each part on its own (the ones after the failure are not there)
    private abortConstruction() {
        ClientState.Tiled.savedOwnFrames = new Map();
        const steps: (() => void)[] = [
            () => this.workspaceSignalManager.destroy(),
            () => this.gestureEndDelayer.destroy(),
            () => this.gestureAnimationTimer?.destroy(),
            () => this.minSizeTimer?.destroy(),
            () => this.screenResizedDelayer.destroy(),
            () => this.closeRelayoutDelayer.destroy(),
            () => this.focusPasser.destroy(),
            () => this.overview.close(),
            () => this.dynamicDesktops.destroy(),
            () => this.ownsKeyBindings && this.keyBindings.destroy(),
            () => this.clientManager.destroy(true),
            () => this.desktopManager.destroy(),
        ];
        for (const step of steps) {
            try {
                step();
            } catch (error: any) {
                // that part was not built yet
            }
        }
    }

    public destroy(forReload = false) {
        if (this.destroyed) {
            return;
        }
        this.destroyed = true;
        const step = (what: string, f: () => void) => {
            try {
                f();
            } catch (error: any) {
                log(`failed to clean up ${what}:`, error, error?.stack);
            }
        };
        step("the overview", () => this.overview.close());
        step("the dynamic desktops", () => this.dynamicDesktops.destroy());
        step("the gesture end timer", () => this.gestureEndDelayer.destroy());
        step("the gesture animation timer", () => this.gestureAnimationTimer?.destroy());
        step("the minimum-size timer", () => this.minSizeTimer?.destroy());
        step("the close relayout timer", () => this.closeRelayoutDelayer.destroy());
        step("the workspace signals", () => this.workspaceSignalManager.destroy());
        if (!this.keyBindingsReleased) {
            step("the key bindings", () => this.keyBindings.destroy());
        }
        // clients first: a docked window's teardown may ask for a screen resize, so the delayer must still exist
        step("the clients", () => this.clientManager.destroy(forReload));
        step("the desktops", () => this.desktopManager.destroy());
        step("the focus passer", () => this.focusPasser.destroy());
        step("the screen resize timer", () => this.screenResizedDelayer.destroy());
    }

    public onDesktopChanged() {
        this.rememberShownDesktops();
        this.dynamicDesktops.onDesktopChanged();
    }

    public isPerScreenDesktops() {
        if (!this.perScreenSeen && Workspace.screens.length > 1) {
            const first = currentDesktopOn(Workspace.screens[0]);
            this.perScreenSeen = Workspace.screens.some(output => currentDesktopOn(output) !== first);
        }
        return this.perScreenSeen;
    }

    private rememberShownDesktops() {
        this.isPerScreenDesktops();
        for (const output of Workspace.screens) {
            const now = currentDesktopOn(output);
            const before = this.shownDesktops.get(output.name);
            if (before !== undefined && before !== now) {
                this.previousDesktops.set(output.name, before);
            }
            this.shownDesktops.set(output.name, now);
        }
    }

    public getPreviousDesktop(output: Output) {
        return this.previousDesktops.get(output.name) ?? null;
    }

    public getFocusedOutput() {
        return this.desktopManager.getFocusedOutput();
    }

    // the desktop shown on the focused output
    public getFocusedKwinDesktop() {
        return this.desktopManager.getCurrentKwinDesktop();
    }

    public isDestroying() {
        return this.destroyed;
    }

    public onScreenResized(outputChanged = false) {
        if (this.destroyed) {
            return;
        }
        if (outputChanged) {
            for (const desktop of this.desktopManager.getAllDesktops()) {
                desktop.onScreenChanged();
            }
        }
        this.screenResizedDelayer.run();
    }
}

namespace World {
    export interface Layout {
        columns: {
            output?: string;
            windows: {
                id: string;
                fullScreen: boolean;
                windowedFullScreen?: boolean;
                maximizedMode: MaximizedMode;
                fixedHeight?: number | null;
                presetHeightIndex?: number | null;
                heightWeight?: number;
            }[];
            heightRatios: number[];
            tabbed: boolean;
            width?: { width: number, fixed: boolean, setByUser: boolean, areaWidth: number, gap: number, beforeMaximize?: number, presetIndex?: number, presetOrderIndex?: number };
        }[];
        presetWidths?: string;
        presetHeights?: string;
        floating: string[];
        manual: string[];
        floatingFrames: { id: string, x: number, y: number, width: number, height: number }[];
        views: { desktop: string, scrollX: number, focused: string | null }[];
        namedDesktops?: string[];
        previousDesktop?: string;
        ownFrames?: { id: string, own: number[], tile: number[], at: number }[];
        rememberedColumns?: Record<string, SavedColumnWidth>;
    }
}
