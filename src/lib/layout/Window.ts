class Window {
    public column: Column;
    public readonly client: ClientWrapper;
    public height: number;
    // niri's window heights: auto windows share the free space by weight, a resized one has a fixed height
    public heightWeight = 1;
    public fixedHeight: number|null = null;
    public presetHeightIndex: number|null = null;
    public readonly focusedState: Window.State;
    // a window that fills the screen while it shares a column lives in a column of its own until it is back to normal:
    // where it came from, so that it returns there (and where in the column it was)
    private returnColumn: Column | null = null;
    private returnAbove: Window | null = null;
    private returnBelow: Window | null = null;
    // an internal move to or from that temporary column must not forget where the window came from
    private movingForExpansion = false;
    private skipArrange: boolean;
    // the user set keepAbove on this tiled window (an exemption from Dim Inactive, say): it stays until the user clears it
    private userKeepAbove = false;
    private writingLayering = false;

    constructor(client: ClientWrapper, column: Column, after?: Window|null) {
        this.client = client;
        this.height = client.kwinClient.frameGeometry.height.round();

        let maximizedMode = this.client.getMaximizedMode();
        if (maximizedMode === undefined) {
            maximizedMode = MaximizedMode.Unmaximized; // defaulting to unmaximized, as this is set in Tiled.prepareClientForTiling
        }
        this.focusedState = {
            fullScreen: this.client.kwinClient.fullScreen,
            maximizedMode: maximizedMode,
        };

        this.column = column;
        this.skipArrange = this.isMaximizedOutsideGrid();
        this.updateLayering();
        column.onWindowAdded(this, true, after);
        // sharing a column ends a window's full-screen or maximized mode, and nothing is listening to that yet
        this.skipArrange = this.isMaximizedOutsideGrid();
    }

    public moveToColumn(targetColumn: Column, bottom: boolean, passFocus: FocusPassing.Type, after?: Window|null) {
        if (targetColumn === this.column) {
            return;
        }
        if (!this.movingForExpansion) {
            this.clearReturnColumn();
        }
        this.column.onWindowRemoved(this, passFocus);
        this.column = targetColumn;
        targetColumn.onWindowAdded(this, bottom, after);
    }

    private clearReturnColumn() {
        this.returnColumn = null;
        this.returnAbove = null;
        this.returnBelow = null;
    }

    private moveToColumnKeepingReturn(targetColumn: Column, after?: Window|null) {
        this.movingForExpansion = true;
        try {
            this.moveToColumn(targetColumn, true, FocusPassing.Type.None, after);
        } finally {
            this.movingForExpansion = false;
        }
    }

    // a window back to its normal tile size: if it only had a column of its own while it filled the screen, it goes back
    // to the column it shared, at the place it had there
    private returnToColumnIfExpanded() {
        const origin = this.returnColumn;
        if (origin === null) {
            return;
        }
        if (origin.grid !== this.column.grid || !origin.grid.hasColumn(origin) || this.column.getWindowCount() !== 1
            || origin.getWindows().includes(this)) {
            this.clearReturnColumn();
            return;
        }
        let after: Window | null | undefined;
        if (this.returnAbove !== null && origin.getWindows().includes(this.returnAbove)) {
            after = this.returnAbove;
        } else if (this.returnBelow !== null && origin.getWindows().includes(this.returnBelow)) {
            after = origin.getAboveWindow(this.returnBelow);
        }
        this.clearReturnColumn();
        this.moveToColumnKeepingReturn(origin, after);
    }

    public setAutoHeight(weight = 1) {
        this.heightWeight = weight;
        this.fixedHeight = null;
        this.presetHeightIndex = null;
    }

    public arrange(x: number, y: number, width: number, height: number, parked = false) {
        const id = String(this.client.kwinClient.internalId);
        if (this.skipArrange) {
            setWindowOutput(id, null);
            return;
        }
        setWindowOutput(id, Workspace.screens.length > 1 ? this.column.grid.desktop.outputName : null);

        if (this.isFocused() && this.shouldReMaximize()) {
            // do this here rather than in `onFocused` to ensure it happens after placement
            // (otherwise placement may not happen at all)
            this.reMaximize();
            return;
        }

        const fillsWidth = this.fillsWidth();
        const fillsHeight = this.fillsHeight();
        if (!fillsWidth && !fillsHeight) {
            this.client.hadSlot = true;
        } else {
            [x, y, width, height] = this.fillSlot(x, y, width, height);
        }
        // a window that cannot be as big as its slot keeps the slot's top-left corner, like niri's tile
        const maxWidth = this.client.getMaxWidth();
        const maxHeight = this.client.getMaxHeight();
        if (!fillsWidth && maxWidth > 0) {
            width = Math.min(width, maxWidth);
        }
        if (!fillsHeight && maxHeight > 0) {
            height = Math.min(height, maxHeight);
        }
        if (parked) {
            const [shiftX, shiftY] = this.column.grid.desktop.getParkShift(x, width);
            x += shiftX;
            y += shiftY;
        }
        this.client.place(x, y, width, height, this.column.grid.isUserResizing());
    }

    private isColumnInView(x: number, width: number) {
        const tilingArea = this.column.grid.desktop.tilingArea;
        return x < rectRight(tilingArea) && x + width > tilingArea.x;
    }

    private shouldReMaximize() {
        const config = this.column.grid.config;
        return config.reMaximize && (
            (!config.tileMaximized && this.focusedState.maximizedMode !== MaximizedMode.Unmaximized) ||
            (!config.tileFullScreen && this.focusedState.fullScreen)
        );
    }

    private reMaximize() {
        const config = this.column.grid.config;
        if (!config.tileMaximized && this.focusedState.maximizedMode !== MaximizedMode.Unmaximized) {
            this.client.setMaximize(
                this.focusedState.maximizedMode === MaximizedMode.Horizontally || this.focusedState.maximizedMode === MaximizedMode.Maximized,
                this.focusedState.maximizedMode === MaximizedMode.Vertically || this.focusedState.maximizedMode === MaximizedMode.Maximized,
            );
        }
        if (!config.tileFullScreen && this.focusedState.fullScreen) {
            this.client.setFullScreen(true);
        }
    }

    public focus(warp = true) {
        this.client.focus(warp);
        const kwinClient = this.client.kwinClient;
        if (!this.isFocused()) {
            // in some situations focus assignment just doesn't work, let's do it later; a quiet focus stays quiet
            this.column.grid.focusPasser.request(kwinClient, !warp, FocusPassing.Type.Immediate);
        }
    }

    public isFocused() {
        return this.client.isFocused();
    }

    public onFocused() {
        this.updateLayering();
        if (this.shouldReMaximize()) {
            // We need to maximize/fullscreen this window, but we can't do it here.
            // We need to do it in `arrange` to ensure it happens after placement.
            this.column.grid.desktop.forceArrange();
        }
        this.column.onWindowFocused(this);
        this.column.grid.arrangeZ();
    }

    public raise() {
        this.client.raise();
    }

    public restoreToTiled() {
        if (this.isFocused()) {
            return;
        }
        const config = this.column.grid.config;
        const wasOutsideGrid = this.isMaximizedOutsideGrid();
        if (!config.tileFullScreen) {
            if (!this.client.windowedFullScreen) {
                this.client.setFullScreen(false);
            }
        }
        if (!config.tileMaximized) {
            this.client.setMaximize(false, false);
        }
        this.updateLayering();
        if (wasOutsideGrid) {
            this.column.grid.desktop.onLayoutChanged();
        }
    }

    // the window shares its column now: it is neither maximized nor full screen (a windowed full screen stays), and it is
    // not maximized again when it gets the focus back
    public leaveMaximizedAndFullScreen() {
        this.leavingMode = true; // the changes below must not make the window leave the column it is joining
        try {
            this.leaveModes();
        } finally {
            this.leavingMode = false;
        }
        this.clearReturnColumn(); // it shares a column now: that is where it stays
    }

    private leavingMode = false;

    private leaveModes() {
        const client = this.client;
        this.focusedState.maximizedMode = MaximizedMode.Unmaximized;
        this.focusedState.fullScreen = false;
        // full screen first: the layout reacts to the end of the maximized mode, and a window that still looks full-screen
        // then is taken for one that must leave the shared column again
        if (client.kwinClient.fullScreen && !client.windowedFullScreen) {
            client.setFullScreen(false);
            client.leavingFullScreen = client.kwinClient.fullScreen;
        }
        if ((client.getMaximizedMode() ?? MaximizedMode.Unmaximized) !== MaximizedMode.Unmaximized) {
            client.setMaximize(false, false);
        }
    }

    public onMaximizedChanged(maximizedMode: MaximizedMode) {
        if (this.isFocused()) {
            this.focusedState.maximizedMode = maximizedMode;
        }
        this.onMaximizedOrFullScreenChanged();
    }

    public toggleWindowedFullScreen() {
        const client = this.client;
        const kwinClient = client.kwinClient;
        if (!kwinClient.fullScreenable) {
            return;
        }
        if (client.windowedFullScreen && kwinClient.fullScreen) {
            client.windowedFullScreen = false;
            kwinClient.fullScreen = false;
        } else {
            client.windowedFullScreen = true;
            if (kwinClient.fullScreen) {
                this.onFullScreenChanged(true);
            } else {
                kwinClient.fullScreen = true;
            }
        }
    }

    public makeFullScreenReal() {
        if (this.client.windowedFullScreen) {
            this.client.windowedFullScreen = false;
            this.onFullScreenChanged(this.client.kwinClient.fullScreen);
        }
    }

    public onFullScreenChanged(fullScreen: boolean) {
        if (this.isFocused()) {
            this.focusedState.fullScreen = fullScreen;
        }
        this.onMaximizedOrFullScreenChanged();
    }

    private onMaximizedOrFullScreenChanged() {
        const scrollBefore = this.column.grid.desktop.getScrollX();
        this.skipArrange = this.isMaximizedOutsideGrid();
        this.updateLayering();
        const fills = this.fillsWidth() || this.fillsHeight();
        if (!this.leavingMode && fills && this.returnColumn === null && this.column.getWindowCount() > 1 && !this.column.isTabbed()) {
            const origin = this.column;
            const above = origin.getAboveWindow(this);
            const below = origin.getBelowWindow(this);
            const newColumn = new Column(origin.grid, origin);
            this.moveToColumnKeepingReturn(newColumn);
            this.returnColumn = origin;
            this.returnAbove = above;
            this.returnBelow = below;
        } else if (!this.leavingMode && !fills) {
            this.returnToColumnIfExpanded();
        }
        const backToNormal = this.column.updateSizingMode(scrollBefore);
        this.column.grid.onColumnWidthChanged(this.column);
        this.column.grid.desktop.onLayoutChanged();
        if (backToNormal) {
            this.column.grid.onColumnSizingBecameNormal(this.column);
        }
    }

    public onKeepAboveChanged() {
        if (this.writingLayering) {
            return;
        }
        this.userKeepAbove = this.client.kwinClient.keepAbove;
        this.client.ownKeepAbove = this.userKeepAbove;
        this.updateLayering();
    }

    private updateLayering() {
        const config = this.column.grid.config;
        const kwinClient = this.client.kwinClient;
        const outsideGrid = this.isMaximizedOutsideGrid();
        this.writingLayering = true;
        try {
            // KWin makes keepBelow and keepAbove exclusive, so with the user's keepAbove neither is written
            if (config.tiledKeepBelow && !this.userKeepAbove) {
                this.client.setKeepBelow(!outsideGrid && !(this.isFullScreenInGrid() && this.isFocused()));
            }
            if (config.maximizedKeepAbove && (outsideGrid || !this.userKeepAbove)) {
                this.client.setKeepAbove(outsideGrid);
            }
        } finally {
            this.writingLayering = false;
        }
    }

    private getMaximizedMode() {
        return this.client.getMaximizedMode() ?? MaximizedMode.Unmaximized;
    }

    private isFullScreenInGrid() {
        return this.column.grid.config.tileFullScreen && this.isFullScreen() && !this.client.windowedFullScreen;
    }

    private isFullScreen() {
        return this.client.kwinClient.fullScreen && !this.client.leavingFullScreen;
    }

    private getMaximizedModeInGrid() {
        return this.column.grid.config.tileMaximized ? this.getMaximizedMode() : MaximizedMode.Unmaximized;
    }

    private isMaximizedOutsideGrid() {
        const config = this.column.grid.config;
        return (!config.tileFullScreen && this.isFullScreen() && !this.client.windowedFullScreen) ||
            (!config.tileMaximized && this.getMaximizedMode() !== MaximizedMode.Unmaximized);
    }

    public fillsWidth() {
        const maximizedMode = this.getMaximizedModeInGrid();
        return this.isFullScreenInGrid() || maximizedMode === MaximizedMode.Horizontally || maximizedMode === MaximizedMode.Maximized;
    }

    public fillsHeight() {
        const maximizedMode = this.getMaximizedModeInGrid();
        return this.isFullScreenInGrid() || maximizedMode === MaximizedMode.Vertically || maximizedMode === MaximizedMode.Maximized;
    }

    // a maximized or full-screen window fills its area, like niri's full-screen tile, not the slot: all of it while it is
    // focused and its column is in view, otherwise it reaches past the slot by the column's overflow
    private fillSlot(x: number, y: number, width: number, height: number): number[] {
        const fillArea = this.getFillArea();
        if (this.fillsWidth()) {
            if (this.isFocused() && this.isColumnInView(x, width) && !this.column.grid.desktop.isGestureScrolling() && !this.column.grid.isUserResizing()) {
                x = fillArea.x;
                width = fillArea.width;
            } else {
                const [overflowLeft, overflowRight] = this.getOverflow();
                x -= overflowLeft;
                width += overflowLeft + overflowRight;
            }
        }
        if (this.fillsHeight()) {
            y = fillArea.y;
            height = fillArea.height;
        }
        return [x, y, width, height];
    }

    // where the window is for the slot x, y, width, height (the overview draws it there and hands it over to the normal
    // view there): where `arrange` puts it, and a maximized or full-screen window outside the grid where KWin keeps it
    // (the whole screen, not the slot, which leaves room for the panels)
    public getFilledRect(x: number, y: number, width: number, height: number): number[] {
        if (this.isMaximizedOutsideGrid()) {
            const frame = this.client.kwinClient.frameGeometry;
            return [frame.x, frame.y, frame.width, frame.height];
        }
        return this.fillSlot(x, y, width, height);
    }

    private getFillArea() {
        const desktop = this.column.grid.desktop;
        return this.isFullScreenInGrid() ? desktop.fullScreenArea : desktop.clientArea;
    }

    public getOverflow(): [number, number] {
        if (!this.fillsWidth()) {
            return [0, 0];
        }
        const fillArea = this.getFillArea();
        const tilingArea = this.column.grid.desktop.tilingArea;
        return [
            Math.max(0, tilingArea.x - fillArea.x),
            Math.max(0, rectRight(fillArea) - rectRight(tilingArea)),
        ];
    }

    public onFrameGeometryChanged() {
        this.adoptFrameWidth();
        this.column.grid.desktop.onLayoutChanged();
    }

    private adoptFrameWidth() {
        if (this.client.isHoldingDefaultWidth()) {
            return;
        }
        const newGeometry = this.client.kwinClient.frameGeometry;
        // while outputs come and go KWin squeezes windows into the screen that is left; those widths must not replace
        // the column's
        // a lone column at full width because of maximizeSingleColumn: that frame is Klass's own, not the column's width
        if (!Clients.isFrameFullScreenSize(this.client.kwinClient) && !this.column.grid.desktop.isScreenSettling() && !this.column.isAutoFullWidth()) {
            this.column.setWidth(newGeometry.width.round(), true, true);
        }
    }

    // a window left full-screen: a column that had its slot keeps its width, one that arrived full-screen takes the size
    // KWin restores
    public onLeftFullScreenFrame() {
        if (!this.client.hadSlot) {
            this.adoptFrameWidth();
        }
    }

    public destroy(passFocus: FocusPassing.Type) {
        setWindowOutput(String(this.client.kwinClient.internalId), null);
        this.column.onWindowRemoved(this, passFocus);
    }
}

namespace Window {
    export interface State {
        fullScreen: boolean;
        maximizedMode: MaximizedMode;
    }
}
