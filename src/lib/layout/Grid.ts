class Grid {
    public readonly desktop: Desktop;
    public readonly focusPasser: FocusPassing.Passer;
    private readonly columns: LinkedList<Column>;
    private lastFocusedColumn: Column|null;
    private previousFocusedColumn: Column|null;
    // niri's activate_prev_column_on_removal
    private opened: { column: Column, previous: Column, scrollX: number } | null = null;
    private returnTo: { column: Column, scrollX: number } | null = null;
    // niri's view_offset_to_restore: kept while the active column is full-screen or maximized, dropped when the column
    // changes or moves
    private viewRestore: { column: Column, offset: number } | null = null;
    private focusMemo: { from: Column, scrollX: number, time: number } | null = null;
    private width: number;
    // one column held at the left or right edge while the rest scrolls; it stays first or last in the list
    private pinned: { column: Column, end: boolean } | null = null;
    private userResized = false;
    private userResize: boolean; // is any part of the grid being resized by the user
    private readonly userResizeFinishedDelayer: Delayer;

    public get config(): LayoutConfig {
        return this.desktop.profile.layout;
    }

    constructor(desktop: Desktop, focusPasser: FocusPassing.Passer) {
        this.desktop = desktop;
        this.focusPasser = focusPasser;
        this.columns = new LinkedList();
        this.lastFocusedColumn = null;
        this.previousFocusedColumn = null;
        this.width = 0;
        this.userResize = false;
        this.userResizeFinishedDelayer = new Delayer(50, () => {
            // this delay prevents windows' contents from freezing after resizing
            this.desktop.onLayoutChanged();
            const focused = this.getLastFocusedColumn();
            const resized = this.userResized;
            this.userResized = false;
            if (focused !== null && resized) {
                this.desktop.recenterWhileResizing(focused, true);
                // niri's interactive_resize_end: the view moves only to bring the column into view
                if (!Range.contains(this.desktop.getCurrentVisibleRange(), focused)) {
                    this.desktop.autoAdjustScroll();
                }
            } else {
                this.desktop.autoAdjustScroll();
            }
            this.desktop.arrange();
        });
    }

    private getNaturalLeft(column: Column) {
        const left = this.columns.getPrev(column);
        return left === null || this.isStartPin(left) ? 0 : left.getRight() + left.getOverflow()[1] + this.config.gapsInnerHorizontal;
    }

    public onColumnSizingLeftNormal(column: Column, scrollX: number) {
        if (column === this.getLastFocusedColumn()) {
            this.viewRestore = { column: column, offset: scrollX - this.getNaturalLeft(column) };
        }
    }

    // `column` is back to its normal size: niri puts the view back unless the user is resizing or swiping
    public onColumnSizingBecameNormal(column: Column) {
        if (column !== this.getLastFocusedColumn()) {
            return;
        }
        const restore = this.viewRestore;
        this.viewRestore = null;
        if (restore === null || restore.column !== column || this.userResize || this.desktop.isGestureScrolling()) {
            return;
        }
        this.desktop.setScroll(this.getNaturalLeft(column) + restore.offset, false);
        this.desktop.scrollToColumn(column, false);
    }

    public clearViewRestore(column?: Column) {
        if (column === undefined || (this.viewRestore !== null && this.viewRestore.column === column)) {
            this.viewRestore = null;
        }
    }

    public getViewRestoreOffset(column: Column) {
        return this.viewRestore !== null && this.viewRestore.column === column ? this.viewRestore.offset : null;
    }

    public setViewRestoreOffset(column: Column, offset: number) {
        if (column === this.getLastFocusedColumn()) {
            this.viewRestore = { column: column, offset: offset };
        }
    }

    public getScrollBeforeFocusLeft(column: Column) {
        const memo = this.focusMemo;
        return memo !== null && memo.from === column && Date.now() - memo.time < 200 ? memo.scrollX : null;
    }

    public moveColumn(column: Column, leftColumn: Column|null) {
        if (column === leftColumn) {
            return;
        }
        this.viewRestore = null;
        if (this.pinned !== null && column === this.pinned.column) {
            this.pinned = null;
        }
        leftColumn = this.keepOffPin(leftColumn);
        if (column === leftColumn) {
            return;
        }
        const movedLeft = leftColumn === null ? true : column.isToTheRightOf(leftColumn);
        const firstMovedColumn = movedLeft ? column : this.getRightColumn(column);
        this.columns.move(column, leftColumn);
        this.columnsSetX(firstMovedColumn);
        this.desktop.onLayoutChanged();
        this.desktop.autoAdjustScroll();
    }

    public moveColumnLeft(column: Column) {
        if (this.pinned !== null) {
            if (column === this.pinned.column) {
                this.pinned = null;
            } else if (this.isStartPin(this.columns.getPrev(column))) {
                return;
            }
        }
        this.viewRestore = null;
        this.columns.moveBack(column);
        this.columnsSetX(column);
        this.desktop.onLayoutChanged();
        this.desktop.autoAdjustScroll();
    }

    public moveColumnRight(column: Column) {
        const rightColumn = this.columns.getNext(column);
        if (rightColumn === null) {
            return;
        }
        if (this.pinned !== null) {
            if (column === this.pinned.column) {
                this.pinned = null;
            } else if (rightColumn === this.pinned.column && this.pinned.end) {
                return;
            }
        }
        this.moveColumnLeft(rightColumn);
    }

    // the scrolling part: a pinned column is not counted
    public getWidth() {
        return this.width;
    }

    private isStartPin(column: Column|null) {
        return column !== null && this.pinned !== null && !this.pinned.end && this.pinned.column === column;
    }

    public isPinned(column: Column) {
        return this.pinned !== null && this.pinned.column === column;
    }

    public getPinnedColumn() {
        return this.pinned === null ? null : this.pinned.column;
    }

    // how much of the desktop's width the pinned column takes on the left and on the right
    public getPinInset(): [number, number] {
        if (this.pinned === null) {
            return [0, 0];
        }
        const taken = this.pinned.column.getWidth() + this.config.gapsInnerHorizontal;
        return this.pinned.end ? [0, taken] : [taken, 0];
    }

    // a column that is put beside the pinned one must not end up outside it
    private keepOffPin(leftColumn: Column|null) {
        if (this.pinned === null) {
            return leftColumn;
        }
        if (this.pinned.end && leftColumn === this.pinned.column) {
            return this.columns.getPrev(leftColumn);
        }
        if (!this.pinned.end && leftColumn === null) {
            return this.pinned.column;
        }
        return leftColumn;
    }

    // Pins the column to the left or right edge, or lets it go when it is pinned there already.
    public togglePin(column: Column, end: boolean) {
        if (!this.hasColumn(column)) {
            return;
        }
        if (this.pinned !== null && this.pinned.column === column && this.pinned.end === end) {
            this.pinned = null;
        } else {
            if (this.columns.length() < 2) {
                return;
            }
            this.pinned = null;
            if (end ? this.columns.getLast() !== column : this.columns.getFirst() !== column) {
                this.columns.move(column, end ? this.columns.getLast() : null);
            }
            this.pinned = { column: column, end: end };
        }
        this.viewRestore = null;
        this.columnsSetX(this.columns.getFirst());
        this.desktop.onLayoutChanged();
        this.desktop.autoAdjustScroll();
    }

    public onPinnedWidthChanged() {
        if (this.pinned === null) {
            return;
        }
        this.columnsSetX(this.columns.getFirst());
    }

    public isUserResizing() {
        return this.userResize;
    }

    public hasColumn(column: Column) {
        return column.grid === this && this.columns.contains(column);
    }

    public getLeftColumn(column: Column) {
        return this.columns.getPrev(column);
    }

    public getRightColumn(column: Column) {
        return this.columns.getNext(column);
    }

    public getColumns() {
        return Array.from(this.columns.iterator());
    }

    public getFirstColumn() {
        return this.columns.getFirst();
    }

    public getLastColumn() {
        return this.columns.getLast();
    }

    // first and last column of the scrolling part, the pinned one left out
    public getFirstScrollingColumn() {
        const first = this.columns.getFirst();
        return this.isStartPin(first) ? this.columns.getNext(first!) : first;
    }

    public getLastScrollingColumn() {
        const last = this.columns.getLast();
        return last !== null && this.pinned !== null && this.pinned.end && this.pinned.column === last ? this.columns.getPrev(last) : last;
    }

    public getScrollingColumns() {
        const pin = this.getPinnedColumn();
        return this.getColumns().filter(c => c !== pin);
    }

    public getColumnAtIndex(i: number) {
        return this.columns.getItemAtIndex(i);
    }

    public getLastFocusedColumn() {
        if (this.lastFocusedColumn === null || this.lastFocusedColumn.grid !== this) {
            return null;
        }
        return this.lastFocusedColumn;
    }

    // niri's focus-column-left/right-under-mouse on a desktop that is not the active one: only its active column changes
    public setActiveColumn(column: Column) {
        if (column.grid === this && column !== this.lastFocusedColumn) {
            this.previousFocusedColumn = this.lastFocusedColumn;
            this.lastFocusedColumn = column;
        }
    }

    public getPreviousFocusedColumn() {
        if (this.previousFocusedColumn === null || !this.hasColumn(this.previousFocusedColumn)) {
            return null;
        }
        return this.previousFocusedColumn;
    }

    public getLastFocusedWindow() {
        const lastFocusedColumn = this.getLastFocusedColumn();
        if (lastFocusedColumn === null) {
            return null;
        }
        return lastFocusedColumn.getFocusTaker();
    }

    private columnsSetX(firstMovedColumn: Column|null) {
        const pin = this.pinned === null ? null : this.pinned.column;
        let lastUnmovedColumn = firstMovedColumn === null ? this.columns.getLast() : this.columns.getPrev(firstMovedColumn);
        if (lastUnmovedColumn !== null && lastUnmovedColumn === pin) {
            lastUnmovedColumn = this.isStartPin(pin) ? null : this.columns.getPrev(pin);
        }
        let x = lastUnmovedColumn === null ? 0 : lastUnmovedColumn.getRight() + lastUnmovedColumn.getOverflow()[1] + this.config.gapsInnerHorizontal;
        if (firstMovedColumn !== null) {
            for (const column of this.columns.iteratorFrom(firstMovedColumn)) {
                if (column === pin) {
                    continue;
                }
                const [overflowLeft, overflowRight] = column.getOverflow();
                column.gridX = x + overflowLeft;
                x = column.getRight() + overflowRight + this.config.gapsInnerHorizontal;
            }
        }
        this.width = x - this.config.gapsInnerHorizontal;
        if (this.pinned !== null) {
            const gap = this.config.gapsInnerHorizontal;
            this.pinned.column.gridX = this.pinned.end ? this.width + gap : -(this.pinned.column.getWidth() + gap);
        }
    }

    public getLeftmostVisibleColumn(visibleRange: Range) {
        for (const column of this.columns.iterator()) {
            if (Range.contains(visibleRange, column)) {
                return column;
            }
        }
        return null;
    }

    public getRightmostVisibleColumn(visibleRange: Range) {
        let last = null;
        for (const column of this.columns.iterator()) {
            if (Range.contains(visibleRange, column)) {
                last = column;
            } else if (last !== null) {
                break;
            }
        }
        return last;
    }

    public *getVisibleColumns(visibleRange: Range) {
        for (const column of this.columns.iterator()) {
            if (Range.contains(visibleRange, column)) {
                yield column;
            }
        }
    }

    public minHeightsChanged() {
        for (const column of this.columns.iterator()) {
            if (column.minHeightsChanged()) {
                return true;
            }
        }
        return false;
    }

    public refreshMinHeights() {
        for (const column of this.columns.iterator()) {
            column.refreshMinHeights();
        }
    }

    public arrange(x: number, visibleRange: Range) {
        const area = this.desktop.tilingArea;
        const gap = this.config.gapsInnerHorizontal;
        for (const column of this.columns.iterator()) {
            if (this.pinned !== null && column === this.pinned.column) {
                // fixed at its edge, whatever the scroll is
                column.arrange(this.pinned.end ? area.x + area.width + gap : area.x - gap - column.getWidth(), visibleRange, this.userResize);
            } else {
                column.arrange(x + column.gridX, visibleRange, this.userResize);
            }
        }

        const focusedWindow = this.getLastFocusedWindow();
        if (focusedWindow !== null) {
            focusedWindow.client.ensureTransientsVisible(this.desktop.clientArea);
        }
        this.arrangeZ();
    }

    // The tiled windows stacked like niri draws them (ScrollingSpace::render, front to back): the active column, then the
    // columns before it, then the ones after it; inside a column see Column.zOrder. Windows are raised only when the
    // order is not right already, so a focus change that KWin answered with a raise is put right and nothing else moves.
    public arrangeZ() {
        const columns = Array.from(this.columns.iterator());
        const active = this.getLastFocusedColumn() ?? columns[0];
        if (active === undefined) {
            return;
        }
        const index = columns.indexOf(active);
        let frontToBack = [active, ...columns.slice(0, index), ...columns.slice(index + 1)];
        if (this.pinned !== null && active !== this.pinned.column) {
            // scrolled columns slide under the pinned one
            frontToBack = [this.pinned.column, ...frontToBack.filter(column => column !== this.pinned!.column)];
        }
        const wanted: KwinClient[] = [];
        for (const column of frontToBack.reverse()) {
            for (const window of column.zOrder()) {
                if (!window.client.isGone()) {
                    wanted.push(window.client.kwinClient);
                }
            }
        }
        // a floating window (or one on another output) has the focus: raising the tiles would put them over it
        const activeWindow = Workspace.activeWindow;
        if (activeWindow !== null && !wanted.includes(activeWindow)) {
            return;
        }
        const stack = Workspace.stackingOrder;
        let last = -1;
        let right = true;
        for (const kwinClient of wanted) {
            const position = stack.indexOf(kwinClient);
            if (position < 0) {
                continue;
            }
            if (position < last) {
                right = false;
                break;
            }
            last = position;
        }
        if (!right) {
            for (const kwinClient of wanted) {
                Workspace.raiseWindow(kwinClient);
            }
        }
    }

    // maximizeSingleColumn: with one or two columns, adding or removing one changes the width of the other
    private lonelinessChanges() {
        return this.desktop.profile.desktop.maximizeSingleColumn && this.columns.length() <= 2;
    }

    public onColumnAdded(column: Column, leftColumn: Column|null) {
        leftColumn = this.keepOffPin(leftColumn);
        if (leftColumn === null) {
            this.columns.insertStart(column);
        } else {
            this.columns.insertAfter(column, leftColumn);
        }
        this.columnsSetX(this.lonelinessChanges() ? this.columns.getFirst() : column);
        if (this.getLastFocusedColumn() === null) {
            this.lastFocusedColumn = column;
        }
        this.desktop.onLayoutChanged();
        this.desktop.autoAdjustScroll();
    }

    public onColumnOpened(column: Column, previous: Column|null, scrollX: number) {
        if (previous === null || this.getLeftColumn(column) !== previous) {
            return;
        }
        if (this.lastFocusedColumn === column) {
            this.returnTo = { column: previous, scrollX: scrollX };
        } else {
            this.opened = { column: column, previous: previous, scrollX: scrollX };
        }
    }

    public onColumnRemoved(column: Column, passFocus: FocusPassing.Type) {
        const isLastColumn = this.columns.length() === 1;
        const rightColumn = this.getRightColumn(column);
        const leftColumn = this.getLeftColumn(column);
        // like niri: the right neighbour gets the focus, or the left one when the closed one was the last, or the one it
        // was opened from
        const returnTo = this.returnTo !== null && column === this.lastFocusedColumn && this.returnTo.column === leftColumn ? this.returnTo : null;
        let columnToFocus = isLastColumn ? null : returnTo !== null ? leftColumn : rightColumn ?? leftColumn;
        if (columnToFocus !== null && columnToFocus.isEmpty()) {
            const goRight = columnToFocus === rightColumn;
            columnToFocus = this.findNonEmptyColumn(columnToFocus, goRight, column) ?? this.findNonEmptyColumn(columnToFocus, !goRight, column);
        }
        if (this.opened !== null && this.opened.column === column) {
            this.opened = null;
        }
        if (this.viewRestore !== null && this.viewRestore.column === column) {
            this.viewRestore = null;
        }
        if (column === this.lastFocusedColumn) {
            this.lastFocusedColumn = columnToFocus;
            this.returnTo = null;
        } else if (this.returnTo !== null && (this.returnTo.column === column || this.lastFocusedColumn === null)) {
            this.returnTo = null;
        }

        if (this.pinned !== null && this.pinned.column === column) {
            this.pinned = null;
        }
        this.columns.remove(column);
        // a pin needs something to scroll beside it
        if (this.pinned !== null && this.columns.length() < 2) {
            this.pinned = null;
        }
        this.columnsSetX(this.lonelinessChanges() ? this.columns.getFirst() : rightColumn);

        this.desktop.onLayoutChanged();
        if (returnTo !== null) {
            this.desktop.setScroll(returnTo.scrollX, false);
        }
        this.desktop.recenterLoneColumn();
        if (columnToFocus !== null) {
            const target = columnToFocus.getWindowToFocus();
            if (target !== null) {
                switch (passFocus) {
                case FocusPassing.Type.Immediate:
                    target.focus();
                    this.focusPasser.request(target.client.kwinClient, false, FocusPassing.Type.Immediate);
                    this.ensureInView(columnToFocus);
                    return;
                case FocusPassing.Type.OnUnfocus:
                    this.focusPasser.request(target.client.kwinClient, false, FocusPassing.Type.OnUnfocus);
                    this.ensureInView(columnToFocus);
                    return;
                }
            }
        }
        this.desktop.autoAdjustScroll();
    }

    private findNonEmptyColumn(start: Column, goRight: boolean, removed: Column) {
        for (let c: Column | null = start; c !== null; c = goRight ? this.getRightColumn(c) : this.getLeftColumn(c)) {
            if (c !== removed && !c.isEmpty()) {
                return c;
            }
        }
        return null;
    }

    // set while a closed window's column is removed; floating or moving a window does not re-place the view
    public static closingWindow = false;

    // a view left where a closed window was would show an empty desktop when KWin had already focused the neighbour; a
    // centering scroller places the column that takes the closed one's place even when it is in view already, as niri does
    private ensureInView(column: Column) {
        const recenter = Grid.closingWindow && this.desktop.centersFocusedColumn();
        if (this.columns.length() > 0 && (recenter || !Range.contains(this.desktop.getCurrentVisibleRange(), column))) {
            this.desktop.autoAdjustScroll(recenter);
        }
    }

    public onColumnWidthChanged(column: Column) {
        // niri: the view offset is relative to the active column, whichever column changes its width; the active column
        // itself is fitted into the view afterwards
        const focused = this.lastFocusedColumn !== null && this.lastFocusedColumn.grid === this ? this.lastFocusedColumn : null;
        const keepOffset = !this.userResize && focused !== null && this.desktop.keepsViewOffset();
        const offset = keepOffset ? this.desktop.getScrollX() - focused!.getLeft() : 0;
        const overflowed = this.width > this.desktop.tilingArea.width;
        this.columnsSetX(column);
        this.desktop.onLayoutChanged();
        if (keepOffset) {
            this.desktop.setScroll(focused!.getLeft() + offset, true);
            if (column === focused) {
                this.desktop.fitColumnInView(column);
            }
            // a strip that was scrolled because it overflowed and fits again would keep empty space beside it (issue 116);
            // a view placed by center-visible-columns stays
            if (overflowed && this.getWidth() <= this.desktop.tilingArea.width) {
                this.desktop.setScroll(this.desktop.getScrollX(), false);
            }
        } else if (!this.userResize) {
            this.desktop.autoAdjustScroll();
        }
    }

    // niri's consume-or-expel-window-left/right for the focused window: it keeps the focus all the way, so no neighbour
    // is focused or scrolled to while its column is left. An expel keeps the view on the column it came from, a consume
    // keeps the view where it is (or where it was when the window was opened from the target); then the target is
    // fitted, except after a consume to the right, where niri's active index already points at the target
    public consumeOrExpel(window: Window, left: boolean) {
        const source = window.column;
        const consume = source.getWindowCount() === 1;
        const neighbour = left ? this.getLeftColumn(source) : this.getRightColumn(source);
        const sourceLeft = source.getLeft();
        let scrollX = this.desktop.getScrollX();
        if (consume && left && source === this.lastFocusedColumn && this.returnTo !== null && this.returnTo.column === neighbour) {
            scrollX = this.returnTo.scrollX;
        }
        let target: Column;
        if (consume) {
            if (neighbour === null) {
                return;
            }
            target = neighbour;
        } else {
            target = new Column(this, left ? neighbour : source);
            target.setWidth(source.getRegularWidth(), false);
        }
        const fit = !consume || left;
        const previous = this.previousFocusedColumn;
        if (source === this.lastFocusedColumn) {
            this.lastFocusedColumn = target;
        }
        this.returnTo = null;
        this.opened = null;
        this.viewRestore = null;
        window.moveToColumn(target, true, FocusPassing.Type.None);
        this.previousFocusedColumn = previous;
        if (!consume) {
            scrollX += source.getLeft() - sourceLeft;
        }
        this.desktop.setScroll(scrollX, false);
        if (fit) {
            if (this.desktop.keepsViewOffset()) {
                this.desktop.fitColumnInView(target);
            } else {
                this.desktop.scrollToColumn(target, true, consume ? null : source);
            }
        }
        this.desktop.recenterLoneColumn();
    }

    public onColumnFocused(column: Column, window: Window) {
        const lastFocusedColumn = this.getLastFocusedColumn();
        if (lastFocusedColumn !== null) {
            lastFocusedColumn.restoreToTiled(window);
        }
        const previous = this.getLastFocusedColumn();
        if (column !== this.lastFocusedColumn) {
            this.previousFocusedColumn = this.lastFocusedColumn;
            this.viewRestore = null;
            this.focusMemo = this.lastFocusedColumn === null ? null : { from: this.lastFocusedColumn, scrollX: this.desktop.getScrollX(), time: Date.now() };
            this.returnTo = null;
            if (this.opened !== null && this.opened.column === column) {
                this.returnTo = { column: this.opened.previous, scrollX: this.opened.scrollX };
            }
            this.opened = null;
        }
        this.lastFocusedColumn = column;
        this.desktop.scrollToColumn(column, false, previous === column ? null : previous);
    }

    public onScreenSizeChanged() {
        for (const column of this.columns.iterator()) {
            column.updateWidth();
            column.resizeWindows();
        }
        this.columnsSetX(this.columns.getFirst());
    }

    // the tiling area changed because pinned windows appeared, went away or moved, while the screen stayed the same:
    // preserve the columns' widths and presets and only clamp to the new limits
    public onTilingAreaChanged() {
        for (const column of this.columns.iterator()) {
            column.fitToArea();
        }
        this.columnsSetX(this.columns.getFirst());
    }

    public onUserResizeStarted() {
        this.userResize = true;
        this.userResized = true;
    }

    public onUserResizeFinished() {
        this.userResize = false;
        for (const column of this.columns.iterator()) {
            column.clearUserResizeTarget();
        }
        this.userResizeFinishedDelayer.run();
    }

    public evacuateTail(targetGrid: Grid, startColumn: Column) {
        // a snapshot: moving a column makes KWin and Klass move windows around, and the list changes under a live walk
        for (const column of Array.from(this.columns.iteratorFrom(startColumn))) {
            if (column.grid === this) {
                column.moveToGrid(targetGrid, targetGrid.getLastColumn());
            }
        }
    }

    public evacuate(targetGrid: Grid) {
        const focused = this.getLastFocusedColumn();
        for (const column of Array.from(this.columns.iterator())) {
            if (column.grid !== this) {
                continue;
            }
            column.moveToGrid(targetGrid, targetGrid.getLastColumn());
        }
        if (focused !== null && focused.grid === targetGrid && targetGrid.getLastFocusedColumn() === null) {
            targetGrid.lastFocusedColumn = focused;
        }
    }

    public destroy() {
        this.userResizeFinishedDelayer.destroy();
    }
}
