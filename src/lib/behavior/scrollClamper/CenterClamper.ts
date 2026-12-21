class CenterClamper {
    public clampScrollX(desktop: Desktop, x: number) {
        const firstColumn = desktop.grid.getFirstScrollingColumn();
        if (firstColumn === null) {
            return 0;
        }
        const lastColumn = desktop.grid.getLastScrollingColumn()!;

        const minScroll = Math.round(firstColumn.getLeft() - (desktop.tilingArea.width - firstColumn.getWidth()) / 2);
        const maxScroll = Math.round(lastColumn.getLeft() - (desktop.tilingArea.width - lastColumn.getWidth()) / 2);
        return clamp(x, minScroll, maxScroll);
    }
}
