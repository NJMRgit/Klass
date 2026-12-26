namespace ClientState {
    export class TiledMinimized implements State {
        private readonly signalManager: SignalManager;

        constructor(world: World, client: ClientWrapper, slot: { grid: Grid, placement: Tiled.Placement } | null = null, maximized: MaximizedMode | null = null, public readonly savedWidth: SavedColumnWidth | null = null) {
            this.signalManager = TiledMinimized.initSignalManager(world, client, slot, maximized);
        }

        public destroy(passFocus: FocusPassing.Type) {
            this.signalManager.destroy();
        }

        private static initSignalManager(world: World, client: ClientWrapper, slot: { grid: Grid, placement: Tiled.Placement } | null, maximized: MaximizedMode | null) {
            const manager = new SignalManager();

            manager.connect(client.kwinClient.minimizedChanged, () => {
                console.assert(!client.kwinClient.minimized);
                world.do((clientManager, desktopManager) => {
                    const desktop = desktopManager.getDesktopForClient(client.kwinClient, slot?.grid.desktop.outputName);
                    if (desktop !== undefined) {
                        clientManager.tileClient(client, desktop.grid, slot !== null && slot.grid === desktop.grid ? slot.placement : undefined);
                        if (maximized !== null && !client.kwinClient.fullScreen) {
                            client.setMaximize(
                                maximized === MaximizedMode.Maximized || maximized === MaximizedMode.Horizontally,
                                maximized === MaximizedMode.Maximized || maximized === MaximizedMode.Vertically,
                            );
                        }
                    } else {
                        clientManager.floatClient(client);
                    }
                });
            });

            return manager;
        }
    }
}
