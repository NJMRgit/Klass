namespace ClientState {
    export class Floating implements State {
        private readonly client: ClientWrapper;
        private readonly config: ClientManager.Config;
        private readonly signalManager: SignalManager;
        private readonly recoverDelayer: Delayer | null = null;
        private raisedKeepAbove = false; // Klass set keepAbove, so it takes it back

        constructor(world: World, client: ClientWrapper, config: ClientManager.Config, limitHeight: boolean, tileAfterFullScreen = false, recoverTiling = false) {
            this.client = client;
            this.config = config;
            setWindowFloating(String(client.kwinClient.internalId), true);
            if (config.floatingKeepAbove) {
                this.raisedKeepAbove = !client.kwinClient.keepAbove;
                client.kwinClient.keepAbove = true;
            }
            if (limitHeight && client.kwinClient.tile === null) {
                Floating.limitHeight(client);
            }
            const kwinClient = client.kwinClient;
            if (recoverTiling || tileAfterFullScreen) {
                // debounced: a window that is on two desktops for a moment (Pager drag) or on none (lock, sleep).
                // A window Klass floated by itself (on all desktops, not resizable yet) is tiled once it is on one
                // desktop; one the user floated by hand stays floating
                this.recoverDelayer = new Delayer(1000, () => {
                    world.do((clientManager, desktopManager) => {
                        // still on several desktops (or none): leave it there rather than pull it onto one
                        if (Clients.canTileNow(kwinClient) && (recoverTiling || !clientManager.wasToggledManually(kwinClient))) {
                            clientManager.tileClientIfPossible(kwinClient);
                        }
                    });
                });
            }
            this.signalManager = Floating.initSignalManager(world, this.client, kwinClient, tileAfterFullScreen, this.recoverDelayer);
        }

        public destroy(passFocus: FocusPassing.Type) {
            setWindowFloating(String(this.client.kwinClient.internalId), false);
            this.signalManager.destroy();
            this.recoverDelayer?.destroy();
            if (this.raisedKeepAbove) {
                this.client.kwinClient.keepAbove = false;
            }
        }

        // TODO: move to `Tiled.restoreClientAfterTiling`
        private static readonly minFloatingWidth = 40;

        private static limitHeight(client: ClientWrapper) {
            const placementArea = Workspace.clientArea(
                ClientAreaOption.PlacementArea,
                client.kwinClient.output,
                Clients.getKwinDesktopApprox(client.kwinClient),
            );
            const clientRect = client.kwinClient.frameGeometry;
            // a window that was mapped at 0x0 or 1x1 never had a real width of its own: it keeps the column's
            const width = client.preferredWidth < Floating.minFloatingWidth ? Math.max(clientRect.width.round(), 1) : client.preferredWidth;
            client.place(
                clientRect.x.round(),
                clientRect.y.round(),
                width,
                Math.min(clientRect.height.round(), Math.round(placementArea.height / 2)),
            );
        }

        private static initSignalManager(world: World, client: ClientWrapper, kwinClient: KwinClient, tileAfterFullScreen: boolean, recoverDelayer: Delayer | null) {
            const manager = new SignalManager();

            if (recoverDelayer !== null) {
                manager.connect(kwinClient.desktopsChanged, () => recoverDelayer.run());
                manager.connect(kwinClient.activitiesChanged, () => recoverDelayer.run());
            }

            if (tileAfterFullScreen) {
                // floating only because Klass could not tile it when it appeared (games that are not resizable
                // until they go full-screen, or leave it): try again whenever full-screen mode changes
                manager.connect(kwinClient.fullScreenChanged, () => {
                    world.do((clientManager, desktopManager) => {
                        clientManager.tileClientIfPossible(kwinClient);
                    });
                });
            }

            // niri: a floating window is dragged as a floating one; the other mouse button turns it into a tiled drag
            manager.connect(kwinClient.interactiveMoveResizeStarted, () => {
                if (kwinClient.move) {
                    world.do((clientManager, desktopManager) => clientManager.floatingDragStarted(client));
                }
            });

            manager.connect(kwinClient.minimizedChanged, () => {
                if (kwinClient.minimized) {
                    world.do((clientManager, desktopManager) => clientManager.floatingMinimized(kwinClient));
                } else {
                    // it may have been put on one desktop while minimized
                    recoverDelayer?.run();
                }
            });

            manager.connect(kwinClient.tileChanged, () => {
                // on X11, this fires after `frameGeometryChanged`
                if (kwinClient.tile !== null) {
                    world.do((clientManager, desktopManager) => {
                        clientManager.pinClient(kwinClient);
                    });
                }
            });

            manager.connect(kwinClient.frameGeometryChanged, () => {
                // on Wayland, this fires after `tileChanged`
                if (kwinClient.tile !== null) {
                    world.do((clientManager, desktopManager) => {
                        clientManager.pinClient(kwinClient);
                    });
                }
            });

            return manager;
        }
    }
}
