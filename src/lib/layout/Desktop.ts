class Desktop {
    private tabIndicators: TabIndicator[] = [];
    public readonly grid: Grid;
    private scrollX: number;
    private gestureScrollXInitial: number | null;
    private readonly gestureVelocity = new VelocityTracker(100, 120);
    private static readonly GESTURE_PROJECTION_MS = 333;
    // KWin starts a horizontal handler on the first units of every swipe; less than 0.05 progress is not a swipe
    private static readonly GESTURE_MIN_PROGRESS = 0.05;
    private gestureMaxAmount = 0;
    private gestureRight = true;
    private gestureRaw = false;
    private gestureRawPointer = false;
    private gestureRawPos = 0;
    private gestureTargetColumn: Column|null = null;
    private gestureRawHistory: { delta: number, time: number }[] = [];
    private static readonly RAW_HISTORY_MS = 150;
    private static readonly RAW_DECELERATION = 0.997;
    private static readonly RAW_WORKING_AREA_MOVEMENT = 1200;
    private dirty: boolean;
    private dirtyScroll: boolean;
    private dirtyPins: boolean;
    private marginTop = NaN;
    private marginBottom = NaN;
    private marginLeft = NaN;
    private marginRight = NaN;
    private pinInset = "0,0";
    private lastOutputCount = -1;
    private lastPublishedShown: boolean | null = null;
    private parkTop: number | null = null;
    private parkUnit = 0;
    private parkRow = 0;
    public clientArea: QmlRect;
    public fullScreenArea: QmlRect;
    public tilingArea: QmlRect;

    constructor(
        public readonly kwinDesktop: KwinDesktop,
        private readonly pinManager: PinManager,
        private readonly getProfile: (desktop: Desktop) => LayoutProfile,
        public readonly outputName: string,
        private readonly getScreen: () => Output,
        private readonly getOutputCount: () => number,
        focusPasser: FocusPassing.Passer,
    ) {
        this.scrollX = 0;
        this.gestureScrollXInitial = null;
        this.dirty = true;
        this.dirtyScroll = true;
        this.dirtyPins = true;
        this.grid = new Grid(this, focusPasser);
        this.clientArea = Desktop.getClientArea(this.getScreen(), kwinDesktop);
        this.fullScreenArea = Desktop.getFullScreenArea(this.getScreen(), kwinDesktop);
        const config = this.config;
        this.marginTop = config.marginTop;
        this.marginBottom = config.marginBottom;
        this.marginLeft = config.marginLeft;
        this.marginRight = config.marginRight;
        this.tilingArea = Desktop.getTilingArea(this.clientArea, kwinDesktop, pinManager, config, [0, 0]);
    }

    public get profile(): LayoutProfile {
        return this.getProfile(this);
    }

    private get config(): Desktop.Config {
        return this.getProfile(this).desktop;
    }

    private screenChangedAt = -Infinity;

    public onScreenChanged() {
        this.screenChangedAt = Date.now();
    }

    public isScreenSettling() {
        return Date.now() - this.screenChangedAt < 3000;
    }

    public isAreaStale() {
        return this.kwinDesktop === currentDesktopOn(this.getScreen()) && !rectEquals(Desktop.getClientArea(this.getScreen(), this.kwinDesktop), this.clientArea);
    }

    private updateArea() {
        const newClientArea = Desktop.getClientArea(this.getScreen(), this.kwinDesktop);
        const config = this.config;
        this.grid.onPinnedWidthChanged();
        const inset = this.grid.getPinInset();
        const insetKey = inset.join();
        const marginsUnchanged = config.marginTop === this.marginTop && config.marginBottom === this.marginBottom
            && config.marginLeft === this.marginLeft && config.marginRight === this.marginRight;
        if (rectEquals(newClientArea, this.clientArea) && !this.dirtyPins && insetKey === this.pinInset && marginsUnchanged) {
            return;
        }
        const oldClientArea = this.clientArea;
        const oldFullScreenArea = this.fullScreenArea;
        const oldTilingArea = this.tilingArea;
        this.marginTop = config.marginTop;
        this.marginBottom = config.marginBottom;
        this.marginLeft = config.marginLeft;
        this.marginRight = config.marginRight;
        this.pinInset = insetKey;
        this.clientArea = newClientArea;
        this.fullScreenArea = Desktop.getFullScreenArea(this.getScreen(), this.kwinDesktop);
        this.tilingArea = Desktop.getTilingArea(newClientArea, this.kwinDesktop, this.pinManager, config, inset);
        this.dirty = true;
        this.dirtyScroll = true;
        this.dirtyPins = false;
        const screenChanged = !rectEquals(newClientArea, oldClientArea) || !rectEquals(this.fullScreenArea, oldFullScreenArea) || !marginsUnchanged;
        if (screenChanged) {
            this.grid.onScreenSizeChanged();
        } else if (!rectEquals(this.tilingArea, oldTilingArea)) {
            this.grid.onTilingAreaChanged();
        }
        this.autoAdjustScroll();
    }

    private static getClientArea(screen: Output, kwinDesktop: KwinDesktop) {
        return Workspace.clientArea(ClientAreaOption.PlacementArea, screen, kwinDesktop);
    }

    private static getFullScreenArea(screen: Output, kwinDesktop: KwinDesktop) {
        return Workspace.clientArea(ClientAreaOption.FullScreenArea, screen, kwinDesktop);
    }

    private static getTilingArea(clientArea: QmlRect, kwinDesktop: KwinDesktop, pinManager: PinManager, config: Desktop.Config, inset: [number, number]) {
        const availableSpace = pinManager.getAvailableSpace(kwinDesktop, clientArea);
        const top = availableSpace.top + config.marginTop;
        const bottom = availableSpace.bottom - config.marginBottom;
        let left = availableSpace.left + config.marginLeft;
        let right = availableSpace.right - config.marginRight;
        // a pinned column as wide as the screen (or a screen that shrank under it) must not leave the others without a strip
        const taken = Math.min(inset[0] + inset[1], Math.max(0, Math.floor((right - left) * 2 / 3)));
        const share = inset[0] + inset[1] > 0 ? taken / (inset[0] + inset[1]) : 0;
        left += Math.floor(inset[0] * share);
        right -= Math.floor(inset[1] * share);
        return Qt.rect(
            left,
            top,
            // a wide pinned column must not leave the rest a negative width
            Math.max(right - left, 1),
            Math.max(0, bottom - top),
        );
    }

    public scrollIntoView(range: Range) {
        const left = range.getLeft();
        const right = range.getRight();
        const initialVisibleRange = this.getCurrentVisibleRange();

        // niri's compute_new_view_offset: a column that is not narrower than the view is always left-aligned
        if (this.tilingArea.width <= range.getWidth()) {
            this.setScroll(left, true);
            return;
        }

        let targetScrollX: number;
        if (left < initialVisibleRange.getLeft()) {
            targetScrollX = left;
        } else if (right > initialVisibleRange.getRight()) {
            targetScrollX = right - this.tilingArea.width;
        } else if (this.keepsViewOffset()) {
            // niri's compute_new_view_offset: a column that is fully in view leaves the view as it is, wherever the user put it
            // (center-visible-columns leaves it beyond the ends of the strip, which the clamp would undo)
            this.dirtyScroll = false;
            return;
        } else {
            targetScrollX = initialVisibleRange.getLeft();
        }

        this.setScroll(targetScrollX, false);
    }

    public isCenteringFocusedColumn() {
        return this.config.scroller instanceof CenteredScroller ||
            (this.config.alwaysCenterSingleColumn && this.grid.getFirstColumn() === this.grid.getLastColumn());
    }

    // niri leaves the view offset alone unless the focused column is centered
    public keepsViewOffset() {
        const clamper = this.config.clamper;
        return !this.isCenteringFocusedColumn() && clamper instanceof EdgeClamper && !clamper.centerWhenFits;
    }

    // niri's compute_new_view_offset
    public fitColumnInView(column: Column) {
        const view = this.getCurrentVisibleRange();
        if (this.tilingArea.width <= column.getWidth()) {
            this.setScroll(column.getLeft(), true);
        } else if (column.getLeft() < view.getLeft() || column.getRight() > view.getRight()) {
            const toLeft = Math.abs(view.getLeft() - column.getLeft());
            const toRight = Math.abs(view.getRight() - column.getRight());
            this.setScroll(toLeft <= toRight ? column.getLeft() : column.getRight() - this.tilingArea.width, true);
        }
    }

    public scrollCenterRange(range: Range) {
        const scrollAmount = Range.minus(range, this.getCurrentVisibleRange());
        this.adjustScroll(scrollAmount, true);
    }

    // niri's compute_new_view_offset_centered: a column that is not narrower than the view is left-aligned instead
    public scrollCenterColumn(column: Column) {
        if (this.tilingArea.width <= column.getWidth()) {
            this.fitColumnInView(column);
        } else {
            this.scrollCenterRange(column);
        }
    }

    public scrollCenterVisible(focusedColumn: Column) {
        const columnRange = new Desktop.ColumnRange(focusedColumn);
        const visibleRange = this.getCurrentVisibleRange();
        columnRange.addNeighbors(visibleRange, this.grid.config.gapsInnerHorizontal);
        this.scrollCenterRange(columnRange);
    }

    public centersFocusedColumn() {
        return this.config.scroller instanceof CenteredScroller || this.config.scroller instanceof GroupedScroller;
    }

    public autoAdjustScroll(force = false) {
        const focusedColumn = this.grid.getLastFocusedColumn();
        if (focusedColumn === null || focusedColumn.grid !== this.grid) {
            return;
        }

        this.scrollToColumn(focusedColumn, force);
        this.recenterLoneColumn();
    }

    // niri: a lone column stays centered whatever happened to the view before
    public recenterLoneColumn() {
        if (this.config.alwaysCenterSingleColumn && this.grid.getFirstColumn() !== null && this.grid.getFirstColumn() === this.grid.getLastColumn()) {
            this.setScroll(this.scrollX, false);
            return;
        }
        const clamper = this.config.clamper;
        if ((clamper instanceof CenterClamper || (clamper instanceof EdgeClamper && clamper.centerWhenFits)) &&
            this.grid.getFirstColumn() !== null && this.grid.getWidth() <= this.tilingArea.width) {
            this.setScroll(Math.round((this.grid.getWidth() - this.tilingArea.width) / 2), false);
        }
    }

    // while the user resizes a column the view keeps it centered only when niri would; the focused column is brought
    // into view on release
    // niri doubles the pointer's travel then, so the edge being dragged stays under the pointer
    public centersWhileResizing(column: Column, focused: boolean) {
        return this.centersGrid() || (focused && this.isCenteringFocusedColumn());
    }

    private centersGrid() {
        const clamper = this.config.clamper;
        return (clamper instanceof CenterClamper || (clamper instanceof EdgeClamper && clamper.centerWhenFits)) && this.grid.getWidth() <= this.tilingArea.width;
    }

    public recenterWhileResizing(column: Column, focused: boolean) {
        if (this.centersGrid()) {
            this.setScroll(Math.round((this.grid.getWidth() - this.tilingArea.width) / 2), true);
        } else if (focused && this.isCenteringFocusedColumn()) {
            if (column.getWidth() < this.tilingArea.width) {
                this.setScroll(Math.round(column.getLeft() - (this.tilingArea.width - column.getWidth()) / 2), true);
            } else {
                this.scrollToColumn(column, true);
            }
        }
    }

    public scrollToColumn(column: Column, force: boolean, previous: Column|null = null) {
        if (this.grid.isPinned(column)) {
            // nothing to scroll to, but the view must still fit the narrower area
            this.setScroll(this.scrollX, false);
            return;
        }
        if (force || this.dirtyScroll || this.config.scroller.alwaysScroll === true || !Range.contains(this.getCurrentVisibleRange(), column)) {
            this.config.scroller.scrollToColumn(this, column, previous);
        }
    }

    private getVisibleRange(scrollX: number) {
        return Range.create(scrollX, this.tilingArea.width);
    }

    public getWorkingWidth() {
        return this.tilingArea.width + this.config.marginLeft + this.config.marginRight;
    }

    public getWorkingLeft() {
        return this.tilingArea.x - this.config.marginLeft;
    }

    public getCurrentVisibleRange() {
        return this.getVisibleRange(this.scrollX);
    }

    private clampScrollX(x: number) {
        if (this.config.alwaysCenterSingleColumn) {
            const column = this.grid.getFirstColumn();
            if (column !== null && column === this.grid.getLastColumn()) {
                return Math.round(column.getLeft() - (this.tilingArea.width - column.getWidth()) / 2);
            }
        }
        return this.config.clamper.clampScrollX(this, x);
    }

    public setScroll(x: number, force: boolean) {
        const oldScrollX = this.scrollX;
        const lone = this.config.alwaysCenterSingleColumn && this.grid.getFirstColumn() !== null && this.grid.getFirstColumn() === this.grid.getLastColumn();
        // always-center-single-column also wins over programmatic forced scrolls (restores, tile left/right, maximize-column
        // and the like); only a gesture in progress may pull the lone column away, and its settle puts it back
        this.scrollX = force && !(lone && !this.isGestureScrolling()) ? x : this.clampScrollX(x);
        if (this.scrollX !== oldScrollX) {
            this.onLayoutChanged();
        }
        this.dirtyScroll = false;
    }

    public adjustScroll(dx: number, force: boolean) {
        this.setScroll(this.scrollX + dx, force);
    }

    public gestureScroll(amount: number, now: number) {
        if (!this.config.gestureScroll) {
            return;
        }
        if (this.gestureScrollXInitial === null) {
            this.gestureScrollXInitial = this.scrollX;
            this.gestureVelocity.reset();
            this.gestureMaxAmount = 0;
        }
        this.gestureMaxAmount = Math.max(this.gestureMaxAmount, Math.abs(amount));

        if (this.config.gestureScrollInvert) {
            amount = -amount;
        }
        this.setScroll(this.gestureScrollXInitial + this.config.gestureScrollStep * amount, true);
        this.gestureVelocity.add(now, this.scrollX);
    }

    // niri's view_offset_gesture_update for a touchpad: working_width / 1200 per unit of finger travel, no cap
    public gestureRawUpdate(delta: number, time: number, startOffset = 0, pointer = false) {
        if (!this.config.gestureScroll) {
            return;
        }
        if (this.gestureScrollXInitial === null) {
            this.gestureScrollXInitial = this.scrollX + startOffset;
            this.gestureRaw = true;
            this.gestureRawPointer = pointer;
            this.gestureTargetColumn = null;
            this.gestureRawPos = 0;
            this.gestureRawHistory = [];
        }
        this.gestureRawPos += delta;
        this.gestureRawHistory.push({ delta: delta, time: time });
        while (this.gestureRawHistory.length > 1 && time > this.gestureRawHistory[0].time + Desktop.RAW_HISTORY_MS) {
            this.gestureRawHistory.shift();
        }
        this.setScroll(this.gestureScrollXInitial + this.getRawScale() * this.gestureRawPos, true);
    }

    public getRawVisual() {
        const ids: string[] = [];
        for (const column of this.grid.getColumns()) {
            for (const window of column.getWindows()) {
                ids.push(String(window.client.kwinClient.internalId));
            }
        }
        // park: how far below its place a parked window is, which klass_swipe takes off to paint it in view
        return { scale: this.getRawScale(), ids: ids, park: this.getParkOffset(), x0: this.gestureScrollXInitial };
    }

    private getRawScale() {
        if (this.gestureRawPointer) {
            return 1;
        }
        return (this.config.gestureScrollInvert ? -1 : 1) * this.getWorkingWidth() / Desktop.RAW_WORKING_AREA_MOVEMENT;
    }

    // niri's view_offset_gesture_end: project the release velocity, pick the closest snapping point
    public getRawRelease(): { from: number, to: number, velocity: number } {
        const history = this.gestureRawHistory;
        let velocity = 0;
        if (history.length > 1 && history[history.length - 1].time > history[0].time) {
            const total = history.reduce((sum, e) => sum + e.delta, 0);
            velocity = total / ((history[history.length - 1].time - history[0].time) / 1000);
        }
        const scale = this.getRawScale();
        const viewVelocity = velocity * scale;
        const projected = -viewVelocity / (1000 * Math.log(Desktop.RAW_DECELERATION));
        this.gestureRight = projected >= 0;

        const marginLeft = this.config.marginLeft;
        const columns = this.grid.getScrollingColumns();
        const result = NiriSnap.choose({
            columns: columns.map(c => ({ x: c.getLeft(), width: c.getWidth() })),
            viewWidth: this.getWorkingWidth(),
            gaps: marginLeft,
            center: this.isCenteringFocusedColumn() ? "always" : this.config.scroller instanceof OnOverflowScroller ? "on-overflow" : "never",
            currentView: this.scrollX - marginLeft,
            targetView: this.scrollX - marginLeft + projected,
        });
        if (result === null) {
            return { from: this.scrollX, to: this.scrollX, velocity: 0 };
        }
        this.gestureTargetColumn = columns[result.column];
        let to = result.view + marginLeft;
        if (this.centersGridWhenFits()) {
            to = this.clampScrollX(to);
        }
        return { from: this.scrollX, to: to, velocity: to !== result.view + marginLeft || result.retargeted ? 0 : viewVelocity };
    }

    private centersGridWhenFits() {
        const clamper = this.config.clamper;
        return clamper instanceof EdgeClamper && clamper.centerWhenFits && this.grid.getWidth() <= this.tilingArea.width;
    }

    public isRawGesture() {
        return this.gestureRaw && this.gestureScrollXInitial !== null;
    }

    public isGestureScrolling() {
        return this.gestureScrollXInitial !== null;
    }

    public getGestureSettleTarget(now: number) {
        if (this.gestureRaw) {
            return this.getRawRelease().to;
        }
        const candidates: number[] = [this.clampScrollX(-Infinity), this.clampScrollX(Infinity)];
        for (const column of this.grid.getColumns()) {
            candidates.push(this.clampScrollX(column.getLeft()));
            candidates.push(this.clampScrollX(column.getRight() - this.tilingArea.width));
        }
        const velocity = this.gestureVelocity.getVelocity(now);
        const moved = this.gestureScrollXInitial === null ? 0 : this.scrollX - this.gestureScrollXInitial;
        this.gestureRight = velocity !== 0 ? velocity > 0 : moved >= 0;
        return pickSnapTarget(candidates, this.scrollX, velocity, Desktop.GESTURE_PROJECTION_MS);
    }

    // the swipe loses the view to something else (see World.cutGestureByFocus): it stays where that put it
    public gestureAbortRaw() {
        this.gestureScrollXInitial = null;
        this.gestureRaw = false;
        this.gestureTargetColumn = null;
    }

    public gestureScrollAbortIfAccidental() {
        if (this.gestureRaw || this.gestureScrollXInitial === null || this.gestureMaxAmount >= Desktop.GESTURE_MIN_PROGRESS) {
            return false;
        }
        this.setScroll(this.gestureScrollXInitial, false);
        this.gestureScrollXInitial = null;
        return true;
    }

    public getScrollX() {
        return this.scrollX;
    }

    // niri: after a swipe the furthest column in its direction that is fully on screen gets the focus
    public gestureScrollFinish(focusedWindow: Window|null, focusedUntiled = false, mayFocus = true) {
        if (this.gestureScrollXInitial === null) {
            return;
        }
        this.gestureScrollXInitial = null;
        this.gestureRaw = false;

        const visibleRange = this.getCurrentVisibleRange();
        const targetColumn = this.gestureTargetColumn;
        this.gestureTargetColumn = null;
        const focusTargetColumn = targetColumn !== null && targetColumn.grid === this.grid ? targetColumn : this.gestureRight ?
            this.grid.getRightmostVisibleColumn(visibleRange) :
            this.grid.getLeftmostVisibleColumn(visibleRange);
        if (focusTargetColumn === null || !mayFocus) {
            return;
        }
        if (focusedUntiled || focusedWindow === null || focusedWindow.column !== focusTargetColumn) {
            const target = focusTargetColumn.getWindowToFocus();
            if (target !== null) {
                target.focus(false);
            }
        }
    }

    public getParkOffset() {
        // measured from the output's top, not the tiling area's: a full-screen or maximized window starts above the tiling
        // area and would otherwise stay partly on the screens, where the effects don't take it for parked
        return this.parkTop === null ? null : this.parkTop - this.fullScreenArea.y;
    }

    // How far a parked window of this width, whose place in the strip is x, is moved from that place. A parked window that
    // kept its x would sit below a neighbouring output, and KWin and Plasma's task manager take a window that is on no
    // screen for one of the nearest: the column showed up in the neighbour's task manager. So it is moved sideways by
    // whole steps (the narrowest output's width) until its centre is below its own output. The effects have to paint it
    // from its place in the strip, and a message could arrive after the geometry, so the number of steps is in the
    // geometry itself: every step count has its own row below the screens (parkShift in the effects' KlassPark.h undoes it).
    public getParkShift(x: number, width: number): [number, number] {
        const park = this.getParkOffset();
        if (park === null) {
            return [0, 0];
        }
        const steps = this.parkUnit > 0 ? Math.floor((x + width / 2 - this.fullScreenArea.x) / this.parkUnit) : 0;
        const row = steps >= 0 ? 2 * steps : -2 * steps - 1;
        return [-steps * this.parkUnit, park + row * this.parkRow];
    }

    private updateParking() {
        const all = this.getOutputCount() > 1 ? Workspace.clientArea(ClientAreaOption.FullArea, this.getScreen(), this.kwinDesktop) : null;
        const parkTop = all !== null ? rectBottom(all) : null;
        const parkRow = all !== null ? Math.round(all.height) : 0;
        const parkUnit = all !== null ? Math.round(Math.min(...Workspace.screens.map(screen => Desktop.getFullScreenArea(screen, this.kwinDesktop).width))) : 0;
        if (parkTop !== this.parkTop || parkRow !== this.parkRow || parkUnit !== this.parkUnit) {
            this.parkTop = parkTop;
            this.parkRow = parkRow;
            this.parkUnit = parkUnit;
            this.dirty = true;
        }
    }

    // returns whether the layout was rebuilt (dirty before or made dirty by the area/parking/min-height checks)
    public arrange(): boolean {
        if (this.dirty || this.dirtyPins) {
            this.updateArea();
            this.updateParking();
            this.lastOutputCount = this.getOutputCount();
        } else if (this.getOutputCount() !== this.lastOutputCount) {
            this.lastOutputCount = this.getOutputCount();
            this.updateParking();
        }
        let changed = this.dirty;
        const shown = this.isShown();
        // KWin has no signal for a client's minimum size: refresh it for dirty desktops and the shown ones (a hidden
        // desktop is caught by the timer and when it is shown); the full arrange below still only runs when dirty
        if (this.dirty || shown) {
            this.grid.refreshMinHeights();
            if (this.dirty) {
                changed = true;
            }
        }
        if (this.dirty) {
            this.tabIndicators = [];
            this.grid.arrange(this.tilingArea.x - this.scrollX, this.getCurrentVisibleRange());
            this.dirty = false;
        }
        // tab indicators are only republished when their content changed or the desktop became shown/hidden
        if (changed || shown !== this.lastPublishedShown) {
            this.lastPublishedShown = shown;
            publishTabIndicators(this, this.tabIndicators);
        }
        return changed;
    }

    // on screen now: the desktop its output shows
    public isShown() {
        return this.kwinDesktop === currentDesktopOn(this.getScreen());
    }

    public addTabIndicator(indicator: TabIndicator) {
        this.tabIndicators.push(indicator);
    }

    public forceArrange() {
        this.dirty = true;
    }

    public onLayoutChanged() {
        this.dirty = true;
        this.dirtyScroll = true;
    }

    public onPinsChanged() {
        this.dirty = true;
        this.dirtyScroll = true;
        this.dirtyPins = true;
    }

    public destroy() {
        publishTabIndicators(this, []);
        this.grid.destroy();
    }
}

namespace Desktop {
    export interface Config {
        marginTop: number;
        marginBottom: number;
        marginLeft: number;
        marginRight: number;
        alwaysCenterSingleColumn: boolean;
        maximizeSingleColumn: boolean;
        gestureScroll: boolean;
        gestureScrollInvert: boolean;
        gestureScrollStep: number;
        scroller: Desktop.Scroller;
        clamper: Desktop.Clamper;
    }

    export class ColumnRange {
        private left: Column;
        private right: Column;
        private width: number;

        constructor(initialColumn: Column) {
            this.left = initialColumn;
            this.right = initialColumn;
            this.width = initialColumn.getWidth();
        }

        public addNeighbors(visibleRange: Range, gap: number) {
            const grid = this.left.grid;

            const columnRange = this;
            function canFit(column: Column) {
                return columnRange.width + gap + column.getWidth() <= visibleRange.getWidth();
            }
            function isUsable(column: Column|null) {
                return column !== null && canFit(column);
            }

            let leftColumn = grid.getLeftColumn(this.left);
            let rightColumn = grid.getRightColumn(this.right);
            function checkColumns() {
                if (!isUsable(leftColumn)) {
                    leftColumn = null;
                }
                if (!isUsable(rightColumn)) {
                    rightColumn = null;
                }
            }
            checkColumns();

            const visibleCenter = visibleRange.getLeft() + visibleRange.getWidth() / 2;
            while (leftColumn !== null || rightColumn !== null) {
                const leftToCenter = leftColumn === null ? Infinity : Math.abs(leftColumn.getLeft() - visibleCenter);
                const rightToCenter = rightColumn === null ? Infinity : Math.abs(rightColumn.getRight() - visibleCenter);
                if (leftToCenter < rightToCenter) {
                    this.addLeft(leftColumn!, gap);
                    leftColumn = grid.getLeftColumn(leftColumn!);
                } else {
                    this.addRight(rightColumn!, gap);
                    rightColumn = grid.getRightColumn(rightColumn!);
                }
                checkColumns();
            }
        }

        public addLeft(column: Column, gap: number) {
            this.left = column;
            this.width += column.getWidth() + gap;
        }

        public addRight(column: Column, gap: number) {
            this.right = column;
            this.width += column.getWidth() + gap;
        }

        public getLeft() {
            return this.left.getLeft();
        }

        public getRight() {
            return this.right.getRight();
        }

        public getWidth() {
            return this.width;
        }
    }

    export interface Scroller {
        readonly alwaysScroll?: boolean;
        scrollToColumn(desktop: Desktop, column: Column, previous: Column|null): void;
    }

    export interface Clamper {
        clampScrollX(desktop: Desktop, x: number): number;
    }
}
