interface SavedColumnWidth {
    width: number;
    fixed: boolean;
    setByUser: boolean;
    areaWidth: number;
    gap: number;
    beforeMaximize?: number;
    presetIndex?: number;
    presetOrderIndex?: number;
}

interface TabRectsConfig {
    tabIndicatorWidth: number;
    tabIndicatorGap: number;
    tabIndicatorGapsBetweenTabs: number;
    tabIndicatorLength: number;
    tabIndicatorPosition: string;
}

class Column {
    public grid: Grid;
    public gridX: number;
    public widthBeforeMaximize: number|undefined;
    public widthBeforeTile: number|undefined; // the width before the window-tile-* actions, which window-tile-down goes back to
    public tiledFromFloating = false; // the window-tile-* actions tiled it from floating: window-tile-down floats it again
    private width: number; // TODO: increase column width to contain transients
    private presetIndex: number|undefined;
    // the index into the configured (ordered) preset list, while presetIndex is an index into the sorted resizer list
    private presetOrderIndex: number|undefined;
    private presetWidth: number|undefined;
    private readonly windows: LinkedList<Window>;
    private tabbed: boolean;
    private normalSizing = true;
    private focusTaker: Window|null;
    public homeOutput: string | undefined = undefined;
    private minHeightsSeen: number[] = [];
    // while the user resizes: the geometry the pointer asks for, before the client has committed it
    private userResizeTarget: { window: Window, width: number, leftEdge: boolean } | null = null;
    private beyondView = false;
    // the width was set by the user (shortcut, preset, equalize, pointer): maximizeSingleColumn leaves such a column alone
    private widthSetByUser = false;
    // the width is in logical pixels (set-column-width 400, pointer resize), not a share of the working area
    public fixedWidth = false;
    private static readonly minWidth = 40;
    private static readonly maxWidthBeyondView = 4;
    private static readonly minHeight = 40;

    constructor(grid: Grid, leftColumn: Column|null) {
        this.gridX = 0;
        this.width = 0;
        this.windows = new LinkedList();
        this.tabbed = grid.config.tabbedColumnsByDefault;
        this.focusTaker = null;
        this.grid = grid;
        this.grid.onColumnAdded(this, leftColumn);
    }

    public moveToGrid(targetGrid: Grid, leftColumn: Column|null, passFocus = this.isFocused() ? FocusPassing.Type.Immediate : FocusPassing.Type.None) {
        if (targetGrid === this.grid) {
            this.grid.moveColumn(this, leftColumn);
        } else {
            const fromArea = this.grid.desktop.tilingArea;
            this.grid.onColumnRemoved(this, passFocus);
            this.grid = targetGrid;
            targetGrid.onColumnAdded(this, leftColumn);
            this.refitToArea(fromArea.width, this.width, this.fixedWidth, fromArea.height);
            for (const window of this.windows.iterator()) {
                window.client.kwinClient.desktops = [targetGrid.desktop.kwinDesktop];
            }
            // KWin does not announce the activation of the active window again, so the new grid learns of the focus here
            const focused = this.getWindows().find(window => window.isFocused());
            if (focused !== undefined) {
                this.onWindowFocused(focused);
            }
        }
    }

    // like niri on another output: a share of the working area stays the same share, a fixed width keeps its pixels; heights stay shares
    public refitToArea(fromAreaWidth: number, fromWidth: number, fixed: boolean, fromAreaHeight: number) {
        const area = this.grid.desktop.tilingArea;
        const gap = this.grid.config.gapsInnerHorizontal;
        if (fromAreaWidth !== area.width && fromWidth > 0) {
            const width = fixed ? fromWidth : Math.round((fromWidth + gap) / (fromAreaWidth + gap) * (area.width + gap) - gap);
            this.setWidth(width, true, true);
            this.presetIndex = undefined;
            this.presetOrderIndex = undefined;
            this.presetWidth = undefined;
            this.fixedWidth = fixed;
        }
        if (fromAreaHeight !== area.height && this.windows.length() > 0) {
            this.convertHeightsToAuto();
            this.resizeWindows();
        }
    }

    public isToTheLeftOf(other: Column) {
        return this.gridX < other.gridX;
    }

    public isToTheRightOf(other: Column) {
        return this.gridX > other.gridX;
    }

    public moveWindowUp(window: Window) {
        this.windows.moveBack(window);
        this.grid.desktop.onLayoutChanged();
    }

    public moveWindowDown(window: Window) {
        this.windows.moveForward(window);
        this.grid.desktop.onLayoutChanged();
    }

    public getWindows() {
        return Array.from(this.windows.iterator());
    }

    public getWindowCount() {
        return this.windows.length();
    }

    public isEmpty() {
        return this.getWindowCount() === 0;
    }

    // Overloads keep existing callers (which only ask non-empty columns) compiling; an empty column returns null at runtime.
    public getFirstWindow(): Window;
    public getFirstWindow(): Window | null;
    public getFirstWindow(): Window | null {
        return this.windows.getFirst();
    }

    public getLastWindow(): Window;
    public getLastWindow(): Window | null;
    public getLastWindow(): Window | null {
        return this.windows.getLast();
    }

    public getAboveWindow(window: Window) {
        return this.windows.getPrev(window);
    }

    public getBelowWindow(window: Window) {
        return this.windows.getNext(window);
    }

    public getWidth() {
        if (this.fillsWidth()) {
            return this.grid.desktop.tilingArea.width;
        }
        // maximizeSingleColumn: the lone column is shown at full width; `width` (and the windows' preferred width) stay
        // the column's own, so it goes back to them when another column appears
        return this.isAutoFullWidth() ? this.getMaxWidth() : this.width;
    }

    // the width the column has apart from maximizeSingleColumn
    public getRegularWidth() {
        return this.fillsWidth() ? this.grid.desktop.tilingArea.width : this.width;
    }

    public isAutoFullWidth() {
        return this.grid.desktop.profile.desktop.maximizeSingleColumn &&
            !this.widthSetByUser &&
            this.grid.getFirstColumn() === this &&
            this.grid.getLastColumn() === this &&
            !this.fillsWidth();
    }

    private fillsWidth() {
        for (const window of this.windows.iterator()) {
            if (window.fillsWidth()) {
                return true;
            }
        }
        return false;
    }

    public isNormalSizing() {
        for (const window of this.windows.iterator()) {
            if (window.fillsWidth() || window.fillsHeight()) {
                return false;
            }
        }
        return true;
    }

    // a window changed its full-screen or maximized state; returns true when the column is back to its normal size
    public updateSizingMode(scrollX: number) {
        const normal = this.isNormalSizing();
        if (normal === this.normalSizing) {
            return false;
        }
        this.normalSizing = normal;
        if (!normal) {
            this.grid.onColumnSizingLeftNormal(this, scrollX);
        }
        return normal;
    }

    public getOverflow(): [number, number] {
        let overflowLeft = 0;
        let overflowRight = 0;
        for (const window of this.windows.iterator()) {
            const [left, right] = window.getOverflow();
            overflowLeft = Math.max(overflowLeft, left);
            overflowRight = Math.max(overflowRight, right);
        }
        return [overflowLeft, overflowRight];
    }

    public getMinWidth() {
        let maxMinWidth = Column.minWidth;
        for (const window of this.windows.iterator()) {
            const minWidth = window.client.getMinWidth();
            if (minWidth > maxMinWidth) {
                maxMinWidth = minWidth;
            }
        }
        return Math.min(maxMinWidth, this.grid.desktop.tilingArea.width); // min width mustn't exceed tilingArea width
    }

    public getMaxWidth(beyondView = false) {
        let minMaxWidth = this.grid.desktop.tilingArea.width * (beyondView ? Column.maxWidthBeyondView : 1);
        for (const window of this.windows.iterator()) {
            const maxWidth = window.client.getMaxWidth();
            if (maxWidth > 0 && maxWidth < minMaxWidth) {
                minMaxWidth = maxWidth;
            }
        }
        return Math.max(minMaxWidth, this.getMinWidth()); // max width mustn't be lower than min width
    }

    // the width was asked for by a width step and may exceed the screen
    public setWidth(width: number, setPreferred: boolean, keepPreset = false, beyondView = false) {
        const wasAutoFull = this.isAutoFullWidth();
        if (setPreferred && !keepPreset) {
            // every width the user asks for; keepPreset is only used by the client adopting its own frame width
            this.widthSetByUser = true;
            this.fixedWidth = false;
        }
        const viewMax = this.getMaxWidth();
        if (beyondView) {
            this.beyondView = width > viewMax;
        }
        width = clamp(width, this.getMinWidth(), this.beyondView ? this.getMaxWidth(true) : viewMax);
        if (width <= viewMax) {
            this.beyondView = false;
        }
        if (!keepPreset) {
            this.presetIndex = undefined;
            this.presetOrderIndex = undefined;
            this.presetWidth = undefined;
        }
        if (width === this.width) {
            if (wasAutoFull && !this.isAutoFullWidth()) {
                this.grid.onColumnWidthChanged(this);
            }
            return;
        }

        this.width = width;
        if (setPreferred) {
            for (const window of this.windows.iterator()) {
                window.client.preferredWidth = width;
            }
        }
        this.grid.onColumnWidthChanged(this);
    }

    public setPresetIndex(index: number, widths: number[]) {
        this.presetIndex = index >= 0 && index < widths.length ? index : undefined;
        this.presetOrderIndex = undefined;
        this.presetWidth = this.presetIndex === undefined ? undefined : widths[this.presetIndex];
    }

    // like setPresetIndex, but also remembers the index in the configured preset order (which can differ from the sorted one)
    public setPresetCycleIndex(index: number, widths: number[]) {
        this.setPresetIndex(index, widths);
        this.presetOrderIndex = this.presetIndex === undefined ? undefined : index;
    }

    public getPresetIndex() {
        return this.fillsWidth() ? undefined : this.presetIndex;
    }

    public getPresetOrderIndex() {
        return this.fillsWidth() ? undefined : this.presetOrderIndex;
    }

    // the width of the last preset; the client may have snapped to a smaller one
    public getNominalWidth() {
        return this.getPresetIndex() !== undefined ? this.presetWidth! : this.getWidth();
    }

    public adjustWidth(widthDelta: number, setPreferred: boolean) {
        this.setWidth(this.width + widthDelta, setPreferred);
    }

    // the width as it is saved over a reload of the settings (or a restart of the script)
    public captureWidth(): SavedColumnWidth {
        return {
            width: this.width,
            fixed: this.fixedWidth,
            setByUser: this.widthSetByUser,
            areaWidth: this.grid.desktop.tilingArea.width,
            gap: this.grid.config.gapsInnerHorizontal,
            beforeMaximize: this.widthBeforeMaximize,
            presetIndex: this.getPresetIndex(),
            presetOrderIndex: this.getPresetOrderIndex(),
        };
    }

    public restoreWidth(saved: SavedColumnWidth, keepPreset: boolean) {
        const area = this.grid.desktop.tilingArea.width;
        const gap = this.grid.config.gapsInnerHorizontal;
        const savedWidth = Number.isFinite(saved.width) && saved.width > 0 ? saved.width : this.width;
        const savedGap = Number.isFinite(saved.gap) ? saved.gap : gap;
        const savedArea = Number.isFinite(saved.areaWidth) ? saved.areaWidth : area;
        // a share of the area stays a share (the same formula as when a column goes to an output of another size)
        // (a width that only came from the window's own size, never asked for, is a pixel width too)
        const proportional = saved.setByUser && !saved.fixed && Number.isFinite(savedArea) && Number.isFinite(savedGap) && savedArea + savedGap !== 0;
        const resolve = (width: number) => {
            if (!Number.isFinite(width)) {
                return this.width;
            }
            const resolved = !proportional ? width : Math.round((width + savedGap) / (savedArea + savedGap) * (area + gap) - gap);
            return Number.isFinite(resolved) && resolved > 0 ? resolved : this.width;
        };
        // beyondView: a width step may have made the column wider than the screen, that must not be clamped back
        this.setWidth(resolve(savedWidth), true, true, true);
        this.fixedWidth = saved.fixed;
        this.widthSetByUser = saved.setByUser;
        this.widthBeforeMaximize = saved.beforeMaximize === undefined ? undefined : resolve(saved.beforeMaximize);
        if (keepPreset && saved.presetIndex !== undefined) {
            this.presetIndex = saved.presetIndex;
            this.presetOrderIndex = saved.presetOrderIndex;
            this.presetWidth = this.width;
        }
    }

    public convertHeightsToAutoForConfig() {
        this.convertHeightsToAuto();
        this.resizeWindows();
    }

    public updateWidth() {
        const oldWidth = this.width;
        let minErr = Infinity;
        let closestPreferredWidth = this.width;
        for (const window of this.windows.iterator()) {
            const err = Math.abs(window.client.preferredWidth - this.width);
            if (err < minErr) {
                minErr = err;
                closestPreferredWidth = window.client.preferredWidth;
            }
        }
        this.setWidth(closestPreferredWidth, false, true);
        // a preset whose width is still valid (the screen did not force another one) stays selected
        if (this.width !== oldWidth) {
            this.presetIndex = undefined;
            this.presetOrderIndex = undefined;
            this.presetWidth = undefined;
        }
    }

    // the tiling area changed (a pinned window appeared or went away): keep the column's width and preset, only clamp
    // to the new limits and lay the windows out again; a selected preset comes back to its nominal width when there is
    // room for it again
    public fitToArea() {
        const target = this.getPresetIndex() !== undefined && this.presetWidth !== undefined ? this.presetWidth : this.width;
        this.setWidth(target, false, true);
        this.resizeWindows();
    }

    // returns x position of left edge in grid space
    public getLeft() {
        return this.gridX;
    }

    // returns x position of right edge in grid space
    public getRight() {
        return this.gridX + this.getWidth();
    }

    public onUserResizeWidth(
        startWidth: number,
        currentDelta: number,
        resizingLeftSide: boolean,
        neighbor?: { column: Column, startWidth: number },
    ) {
        const oldColumnWidth = this.getWidth();
        this.setWidth(startWidth + currentDelta, true);
        this.fixedWidth = true;
        const actualDelta = this.getWidth() - startWidth;

        let leftEdgeDeltaStep = resizingLeftSide ? oldColumnWidth - this.getWidth() : 0;
        if (neighbor !== undefined) {
            const oldNeighborWidth = neighbor.column.getWidth();
            neighbor.column.setWidth(neighbor.startWidth - actualDelta, true);
            if (resizingLeftSide) {
                leftEdgeDeltaStep -= neighbor.column.getWidth() - oldNeighborWidth;
            }
        }
        this.grid.desktop.adjustScroll(-leftEdgeDeltaStep, true);
        this.grid.desktop.recenterWhileResizing(this, this.grid.getLastFocusedColumn() === this);
    }

    // the pointer asks for `requested`: the column's windows get the new sizes now; returns the geometry the layout allows
    public onUserResizeRequested(window: Window, requested: QmlRect, previous: QmlRect, leftEdge: boolean) {
        const width = clamp(requested.width, this.getMinWidth(), this.getMaxWidth());
        this.userResizeTarget = { window: window, width: width, leftEdge: leftEdge };
        if (requested.height !== previous.height && this.canAdjustHeight()) {
            // like niri: the dragged window gets the height under the pointer, the rest shares what is left
            const top = requested.y !== previous.y;
            if (!(top && this.isTopWindow(window))) {
                this.setFixedHeight(window, requested.height, null);
            }
        }
        this.grid.desktop.onLayoutChanged();
        if (this.tabbed || window.height <= 0) {
            return requested;
        }
        const clampedWidth = width; // never below the minimum either: a client that is told less keeps the smaller frame until release
        const x = leftEdge ? requested.x + requested.width - clampedWidth : requested.x;
        if (!this.canAdjustHeight()) {
            // the height of a lone window (or a tab) is the column's: only the width follows the pointer
            const height = window.height;
            const y = requested.y !== previous.y ? requested.y + requested.height - height : requested.y;
            return Qt.rect(x, y, clampedWidth, height);
        }
        const height = Math.min(requested.height, window.height);
        const y = requested.y !== previous.y ? requested.y + requested.height - height : requested.y;
        return Qt.rect(x, y, clampedWidth, height);
    }

    public clearUserResizeTarget() {
        this.userResizeTarget = null;
    }

    public isTopWindow(window: Window) {
        return this.windows.getPrev(window) === null;
    }

    public tradeWindowHeight(window: Window, heightDelta: number, top: boolean) {
        if (!this.canAdjustHeight()) {
            return;
        }
        const otherWindow = top ? this.windows.getPrev(window) : this.windows.getNext(window);
        if (otherWindow === null) {
            return;
        }

        heightDelta = Math.min(heightDelta, otherWindow.height - this.getMinWindowHeight(otherWindow));
        heightDelta = Math.max(heightDelta, this.getMinWindowHeight(window) - window.height);
        if (heightDelta === 0) {
            return;
        }
        window.height += heightDelta;
        otherWindow.height -= heightDelta;
        for (const other of this.windows.iterator()) {
            other.setAutoHeight(other.height);
        }

        this.grid.desktop.onLayoutChanged();
    }

    private convertHeightsToAuto() {
        const windows = Array.from(this.windows.iterator());
        const sorted = windows.map(window => window.height).sort((a, b) => a - b);
        const median = sorted[Math.floor(sorted.length / 2)];
        for (const window of windows) {
            window.setAutoHeight(median > 0 ? window.height / median : 1);
        }
    }

    private getMinWindowHeight(window: Window) {
        return Math.max(1, window.client.getMinHeight());
    }

    public setFixedHeight(window: Window, height: number, presetIndex: number|null) {
        window.client.forgetLearnedHeight();
        if (window.fixedHeight === null) {
            this.convertHeightsToAuto();
        }
        const totalHeight = this.grid.desktop.tilingArea.height - (this.windows.length()-1) * this.grid.config.gapsInnerVertical;
        let othersMin = 0;
        for (const other of this.windows.iterator()) {
            if (other !== window) {
                othersMin += this.getMinWindowHeight(other);
            }
        }
        const max = window.client.getMaxHeight();
        height = Math.min(height, Math.max(1, totalHeight - othersMin));
        if (max > 0) {
            height = Math.min(height, max);
        }
        height = Math.max(height, this.getMinWindowHeight(window), 1);
        window.fixedHeight = Math.round(height);
        window.presetHeightIndex = presetIndex;
        this.resizeWindows();
    }

    public resetWindowHeight(window: Window) {
        window.client.forgetLearnedHeight();
        if (this.tabbed) {
            for (const other of this.windows.iterator()) {
                other.setAutoHeight();
            }
        } else {
            window.setAutoHeight();
        }
        this.resizeWindows();
    }

    public getHeightRatios() {
        const heights = Array.from(this.windows.iterator()).map(window => window.height);
        const total = heights.reduce((a, b) => a + b, 0);
        return heights.map(height => total > 0 ? height / total : 1 / heights.length);
    }

    public setHeightRatios(ratios: number[]) {
        const nWindows = this.windows.length();
        if (ratios.length !== nWindows || nWindows < 2 || ratios.some(ratio => !Number.isFinite(ratio) || ratio <= 0)) {
            return;
        }
        let i = 0;
        for (const window of this.windows.iterator()) {
            window.setAutoHeight(ratios[i] * nWindows);
            i++;
        }
        this.resizeWindows();
    }

    public isTabbed() {
        return this.tabbed;
    }

    // height is split between the windows of a column: there is nothing to adjust in a column that shows one window
    // (or in a tabbed column, where the shown tab always fills the column)
    public canAdjustHeight() {
        return !this.tabbed && this.getWindowCount() > 1;
    }

    public setTabbed(tabbed: boolean) {
        if (tabbed === this.tabbed) {
            return;
        }
        this.tabbed = tabbed;
        this.grid.desktop.onLayoutChanged();
    }

    // like niri's update_tile_sizes: a window whose minimum height changed gets a new distribution
    public minHeightsChanged() {
        const seen = this.minHeightsSeen;
        let i = 0;
        for (const window of this.windows.iterator()) {
            if (seen[i++] !== this.getMinWindowHeight(window)) {
                return true;
            }
        }
        return false;
    }

    public refreshMinHeights() {
        if (this.minHeightsChanged()) {
            this.resizeWindows();
        }
    }

    // like niri's update_tile_sizes: fixed windows first, the rest shared by the weights of the auto windows
    public resizeWindows() {
        const windows = Array.from(this.windows.iterator());
        const nWindows = windows.length;
        if (nWindows === 0) {
            return;
        }
        const totalHeight = this.grid.desktop.tilingArea.height - (nWindows-1) * this.grid.config.gapsInnerVertical;
        const minHeights = windows.map(window => this.getMinWindowHeight(window));
        this.minHeightsSeen = minHeights;

        const heights: (number|null)[] = windows.map(() => null);
        let heightLeft = totalHeight;
        let weightLeft = 0;
        windows.forEach((window, i) => {
            // niri: a window with an exact height (minimum equals maximum) is a fixed one
            const clientMax = window.client.getMaxHeight();
            const exact = clientMax > 0 && minHeights[i] === clientMax;
            if (window.fixedHeight !== null || exact) {
                let fixed = Math.round(exact ? clientMax : window.fixedHeight!);
                if (clientMax > 0) {
                    fixed = Math.min(fixed, clientMax);
                }
                if (nWindows > 1) {
                    let othersMin = 0;
                    minHeights.forEach((min, j) => othersMin += j === i ? 0 : min);
                    fixed = Math.min(fixed, Math.max(1, totalHeight - othersMin));
                } else {
                    fixed = Math.min(fixed, Math.max(1, totalHeight));
                }
                heights[i] = Math.max(fixed, minHeights[i]);
                heightLeft -= heights[i]!;
            } else {
                weightLeft += window.heightWeight;
            }
        });

        let again = true;
        while (again) {
            again = false;
            let weight = weightLeft;
            let left = heightLeft;
            for (let i = 0; i < nWindows; i++) {
                if (heights[i] !== null) {
                    continue;
                }
                const auto = weight > 0 ? left * windows[i].heightWeight / weight : left;
                if (minHeights[i] > auto) {
                    heights[i] = minHeights[i];
                    heightLeft -= minHeights[i];
                    weightLeft -= windows[i].heightWeight;
                    again = true;
                    break;
                }
                const rounded = Math.max(1, Math.round(auto));
                left -= rounded;
                weight -= windows[i].heightWeight;
            }
        }
        for (let i = 0; i < nWindows; i++) {
            if (heights[i] !== null) {
                continue;
            }
            const auto = weightLeft > 0 ? heightLeft * windows[i].heightWeight / weightLeft : heightLeft;
            const rounded = Math.max(1, Math.round(auto));
            heights[i] = rounded;
            heightLeft -= rounded;
            weightLeft -= windows[i].heightWeight;
        }
        windows.forEach((window, i) => window.height = heights[i]!);

        this.grid.desktop.onLayoutChanged();
    }

    public getFocusTaker() {
        if (this.focusTaker === null || !this.windows.contains(this.focusTaker)) {
            return null;
        }
        return this.focusTaker;
    }

    public setFocusTaker(window: Window) {
        if (this.windows.contains(window)) {
            this.focusTaker = window;
        }
    }

    public getWindowToFocus(): Window;
    public getWindowToFocus(): Window | null;
    public getWindowToFocus(): Window | null {
        return this.getFocusTaker() ?? this.windows.getFirst();
    }

    public isFocused() {
        const lastFocusedWindow = this.grid.getLastFocusedWindow();
        if (lastFocusedWindow === null) {
            return false;
        }
        return lastFocusedWindow.column === this && lastFocusedWindow.isFocused();
    }

    public arrange(x: number, visibleRange: Range, forceOpaque: boolean) {
        if (this.grid.config.offScreenOpacity < 1.0 && !forceOpaque) {
            const opacity = Range.contains(visibleRange, this) || this.grid.isPinned(this) ? 1 : this.grid.config.offScreenOpacity;
            for (const window of this.windows.iterator()) {
                window.client.setBaseOpacity(opacity);
            }
        }

        const parked = this.isParked(visibleRange, forceOpaque);
        if (this.tabbed) {
            this.arrangeTabbed(x, parked);
            return;
        }
        let y = this.grid.desktop.tilingArea.y;
        const target = this.userResizeTarget;
        for (const window of this.windows.iterator()) {
            if (target !== null && window !== target.window) {
                // like niri, a tile narrower than the column starts at its left edge
                window.arrange(target.leftEdge ? x + this.getWidth() - target.width : x, y, target.width, window.height, parked);
            } else {
                window.arrange(x, y, this.getWidth(), window.height, parked);
            }
            y += window.height + this.grid.config.gapsInnerVertical;
        }
    }

    private isParked(visibleRange: Range, forceOpaque: boolean) {
        return !forceOpaque && this.grid.desktop.getParkOffset() !== null && !this.grid.isPinned(this) &&
            (this.getRight() <= visibleRange.getLeft() || this.getLeft() >= visibleRange.getRight());
    }

    private arrangeTabbed(x: number, parked: boolean) {
        const area = this.grid.desktop.tilingArea;
        const width = this.getWidth();
        const extra = this.tabIndicatorExtra();
        const position = this.grid.config.tabIndicatorPosition;
        const toLeft = position === "left" ? extra : 0;
        const toTop = position === "top" ? extra : 0;
        const toWidth = position === "left" || position === "right" ? extra : 0;
        const toHeight = position === "top" || position === "bottom" ? extra : 0;
        for (const window of this.windows.iterator()) {
            window.arrange(x + toLeft, area.y + toTop, width - toWidth, area.height - toHeight, parked);
        }
        this.arrangeZ();
        this.grid.desktop.addTabIndicator(this.getTabIndicator(x + toLeft, area.y + toTop, width - toWidth, area.height - toHeight));
    }

    private tabIndicatorExtra() {
        const config = this.grid.config;
        if (!config.tabIndicatorEnabled || !config.tabIndicatorPlaceWithinColumn || (config.tabIndicatorHideWhenSingleTab && this.windows.length() === 1)) {
            return 0;
        }
        return Math.max(0, Math.round(config.tabIndicatorWidth) + Math.round(config.tabIndicatorGap));
    }

    // niri's tab_rects for a column area with the indicator fully open, in screen coordinates
    public static tabRects(config: TabRectsConfig, count: number, x: number, y: number, width: number, height: number, progress = 1): { x: number, y: number, width: number, height: number }[] {
        if (count <= 0) {
            return [];
        }
        const round = (value: number) => Math.sign(value) * Math.round(Math.abs(value));
        const max1 = (value: number) => Math.max(1, round(value));
        const tabWidth = max1(config.tabIndicatorWidth);
        const gap = (config.tabIndicatorGap < 0 ? -1 : 1) * max1(Math.abs(config.tabIndicatorGap));
        const gapsBetweenShortest = max1(config.tabIndicatorGapsBetweenTabs);
        const position = config.tabIndicatorPosition;
        const side = position === "left" || position === "right" ? height : width;
        const minLength = round(side * clamp(config.tabIndicatorLength, 0, 2));
        const shortestLength = count * (1 + gapsBetweenShortest) - gapsBetweenShortest;
        const requested = Math.max(minLength, shortestLength);
        let perTab = (requested + gapsBetweenShortest) / count - gapsBetweenShortest;
        perTab *= progress;
        const gapsBetween = round(config.tabIndicatorGapsBetweenTabs * progress);
        const length = count * (perTab + gapsBetween) - gapsBetween;
        perTab = Math.max(1, Math.floor(perTab));
        const flooredLength = count * (perTab + gapsBetween) - gapsBetween;
        let onesLeft = Math.max(0, round(length - flooredLength));
        const a = -gap - tabWidth;
        const b = round((side - length) / 2);
        let lx: number;
        let ly: number;
        switch (position) {
        case "right":
            lx = width + gap;
            ly = b;
            break;
        case "top":
            lx = b;
            ly = a;
            break;
        case "bottom":
            lx = b;
            ly = height + gap;
            break;
        default:
            lx = a;
            ly = b;
            break;
        }
        lx += x;
        ly += y;
        const vertical = position === "left" || position === "right";
        const rects = [];
        for (let i = 0; i < count; i++) {
            let size = perTab;
            if (onesLeft > 0) {
                onesLeft--;
                size++;
            }
            rects.push({ x: lx, y: ly, width: vertical ? tabWidth : size, height: vertical ? size : tabWidth });
            if (vertical) {
                ly += size + gapsBetween;
            } else {
                lx += size + gapsBetween;
            }
        }
        return rects;
    }

    private getTabIndicator(x: number, y: number, width: number, height: number): TabIndicator {
        const config = this.grid.config;
        const position = config.tabIndicatorPosition;
        const vertical = position === "left" || position === "right";
        const count = this.windows.length();
        const tabs = Column.tabRects(config, count, x, y, width, height);
        if (tabs.length === 0) {
            return { x: x, y: y, width: 0, height: 0, vertical: vertical, count: 0, active: 0, windows: [], tabs: [] };
        }
        const left = Math.min(...tabs.map(tab => tab.x));
        const top = Math.min(...tabs.map(tab => tab.y));
        const right = Math.max(...tabs.map(tab => tab.x + tab.width));
        const bottom = Math.max(...tabs.map(tab => tab.y + tab.height));
        const active = this.getWindowToFocus();
        let activeIndex = 0;
        let i = 0;
        for (const window of this.windows.iterator()) {
            if (window === active) {
                activeIndex = i;
            }
            i++;
        }
        return {
            x: left,
            y: top,
            width: right - left,
            height: bottom - top,
            vertical: vertical,
            count: count,
            active: activeIndex,
            windows: Array.from(this.windows.iterator()).map(window => String(window.client.kwinClient.internalId)),
            tabs: tabs,
        };
    }

    // The windows from the lowest to the highest, in niri's render order (Column::tiles_in_render_order, front to back): the
    // active tile, then the tiles above it in column order, then the ones below it. Only the active tile's shadow falls on the others
    public zOrder() {
        const windows = Array.from(this.windows.iterator());
        const active = this.getFocusTaker() ?? windows[0];
        if (active === undefined) {
            return [];
        }
        const index = windows.indexOf(active);
        const frontToBack = [active, ...windows.slice(0, index), ...windows.slice(index + 1)];
        return frontToBack.reverse();
    }

    public arrangeZ() {
        for (const window of this.zOrder()) {
            window.raise();
        }
    }

    public toggleTabbed() {
        this.tabbed = !this.tabbed;
        this.grid.desktop.onLayoutChanged();
    }

    public onWindowAdded(window: Window, bottom: boolean, after?: Window|null) {
        const widthBefore = this.getWidth();
        if (after !== undefined && after !== null) {
            this.windows.insertAfter(window, after);
        } else if (after === null || !bottom) {
            this.windows.insertStart(window);
        } else {
            this.windows.insertEnd(window);
        }
        window.setAutoHeight();
        if (!this.tabbed && this.windows.length() > 1) {
            // niri's add_tile_at: a column that gets another window leaves its maximized or full-screen mode
            for (const w of this.windows.iterator()) {
                w.leaveMaximizedAndFullScreen();
            }
        }

        if (this.width === 0) {
            this.setWidth(window.client.preferredWidth, false);
        } else {
            this.setWidth(this.width, false); // re-apply width constraints of the new window
        }

        this.resizeWindows();
        this.normalSizing = this.isNormalSizing();
        if (widthBefore > 0 && this.getWidth() !== widthBefore) {
            this.grid.onColumnWidthChanged(this);
        }

        if (window.isFocused()) {
            this.onWindowFocused(window);
        }

        this.grid.desktop.onLayoutChanged();
    }

    public onWindowRemoved(window: Window, passFocus: FocusPassing.Type) {
        const lastWindow = this.windows.length() === 1;
        const windowToFocus = this.getBelowWindow(window) ?? this.getAboveWindow(window);
        const widthBefore = this.getWidth();
        const overflowBefore = this.getOverflow();

        this.windows.remove(window);
        if (!lastWindow) {
            const normal = this.isNormalSizing();
            if (normal && !this.normalSizing) {
                this.grid.clearViewRestore(this);
            }
            this.normalSizing = normal;
        }

        if (window === this.focusTaker) {
            this.focusTaker = windowToFocus;
        }

        if (lastWindow) {
            console.assert(this.isEmpty());
            this.destroy(passFocus);
        } else {
            if (this.windows.length() === 1) {
                const remaining = this.getFirstWindow();
                if (remaining !== null && remaining.fixedHeight === null) {
                    remaining.heightWeight = 1;
                }
            }
            this.resizeWindows();
            const overflow = this.getOverflow();
            if (this.getWidth() !== widthBefore || overflow[0] !== overflowBefore[0] || overflow[1] !== overflowBefore[1]) {
                this.grid.onColumnWidthChanged(this);
            }
            if (windowToFocus !== null) {
                switch (passFocus) {
                case FocusPassing.Type.Immediate:
                    windowToFocus.focus();
                    this.grid.focusPasser.request(windowToFocus.client.kwinClient, false, FocusPassing.Type.Immediate);
                    break;
                case FocusPassing.Type.OnUnfocus:
                    this.grid.focusPasser.request(windowToFocus.client.kwinClient, false, FocusPassing.Type.OnUnfocus);
                    break;
                }
            }
        }

        this.grid.desktop.onLayoutChanged();
    }

    public onWindowFocused(window: Window) {
        this.grid.onColumnFocused(this, window);
        this.focusTaker = window;
        if (this.tabbed) {
            this.grid.desktop.forceArrange();
        }
    }

    public restoreToTiled(focusedWindow: Window) {
        const lastFocusedWindow = this.getFocusTaker();
        if (lastFocusedWindow !== null && lastFocusedWindow !== focusedWindow) {
            lastFocusedWindow.restoreToTiled();
        }
    }

    private destroy(passFocus: FocusPassing.Type) {
        this.grid.onColumnRemoved(this, passFocus);
    }
}
