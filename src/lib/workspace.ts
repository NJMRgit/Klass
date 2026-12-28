// Columns that are scrolled out of view are parked below the screens but keep their x, and next to another output that x is
// inside the neighbour: KWin then says the window is on the neighbour. Two things follow, and are corrected here.
let fixingActivation = false;

// Klass switched output O and KWin hands the focus to a parked window of another output's strip: O's own last focused window
// gets it instead, or nothing, with O staying the focused output. True when the activation was handled here.
function refocusOwnWindow(world: World, kwinClient: KwinClient) {
    const switchedName = klassSwitchOutput;
    if (switchedName === null || fixingActivation || !world.isPerScreenDesktops()) {
        return false;
    }
    let handled = false;
    world.doIfTiled(kwinClient, (clientManager, desktopManager, window) => {
        const output = Workspace.screens.find(screen => screen.name === switchedName);
        if (output === undefined || window.column.grid.desktop.outputName === switchedName) {
            return;
        }
        handled = true;
        fixingActivation = true;
        try {
            const own = desktopManager.getDesktopInCurrentActivity(currentDesktopOn(output), switchedName)?.grid.getLastFocusedWindow() ?? null;
            if (own !== null) {
                own.focus();
            } else {
                Workspace.activeWindow = null;
                desktopManager.setForcedOutput(switchedName);
            }
        } finally {
            fixingActivation = false;
        }
    });
    return handled;
}

// KWin switched output B and then activated a window of the strip of output A that it thinks is on B (`switched`) (the task manager,
// Alt+Tab): A shows that desktop, the window scrolls into A, B gets its desktop back, and the window keeps the focus.
function undoWrongSwitch(world: World, kwinClient: KwinClient, switched: typeof kwinSwitch) {
    if (switched === null || fixingActivation || !world.isPerScreenDesktops() || kwinClient.desktops.length !== 1 || kwinClient.desktops[0] !== switched.to) {
        return;
    }
    world.doIfTiled(kwinClient, (clientManager, desktopManager, window) => {
        const desktop = kwinClient.desktops[0];
        const stripOutput = desktopManager.getOutputByName(window.column.grid.desktop.outputName);
        if (stripOutput.name === switched.output.name || switched.from === undefined) {
            return;
        }
        fixingActivation = true;
        try {
            gotoDesktop(desktop, "activated-window-own-output", stripOutput);
            gotoDesktop(switched.from, "undo-wrong-output", switched.output);
        } finally {
            fixingActivation = false;
        }
    });
    if (Workspace.activeWindow !== kwinClient) {
        activateWindow(kwinClient, "undo-wrong-output");
    }
}

function initWorkspaceSignalHandlers(world: World, focusPasser: FocusPassing.Passer) {
    const manager = new SignalManager();

    manager.connect(Workspace.windowAdded, (kwinClient: KwinClient) => {
        if (Clients.isKlassSettings(kwinClient)) {
            world.onSettingsWindowAdded();
        }
        world.do((clientManager, desktopManager) => {
            clientManager.addClient(kwinClient);
        });
        world.overviewWarmSoon();
    });

    manager.connect(Workspace.windowRemoved, (kwinClient: KwinClient) => {
        world.onWindowRemoved(kwinClient);
        world.do((clientManager, desktopManager) => {
            const wasTiled = clientManager.findOwnTiledWindow(kwinClient) !== null;
            clientManager.removeClient(kwinClient, FocusPassing.Type.Immediate, true);
            if (wasTiled && !clientManager.hasClosedSlot()) {
                world.holdArrangeForClose();
                // niri warps to where the window that gets the focus ends up: the layout settles after the hold
                if (focusPasser.isPassing()) {
                    requestCursorWarp();
                }
            }
        });
    });

    manager.connect(Workspace.windowActivated, (kwinClient: KwinClient|null) => {
        if (kwinClient === null) {
            focusPasser.activate();
        } else {
            // taken before Klass scrolls the window: only while KWin thinks it is on the output it just switched
            const switched = kwinSwitch !== null && kwinClient.output?.name === kwinSwitch.output.name ? kwinSwitch : null;
            kwinSwitch = null;
            if (refocusOwnWindow(world, kwinClient)) {
                return;
            }
            focusPasser.clearIfDifferent(kwinClient);
            world.do((clientManager, desktopManager) => {
                clientManager.onClientFocused(kwinClient);
            });
            undoWrongSwitch(world, kwinClient, switched);
        }
    });

    initDesktopLog();
    manager.connect(Workspace.currentDesktopChanged, (previous, current, output) => {
        if (desktopCause === null && output !== undefined && Workspace.screens.length > 1) {
            kwinSwitch = { output: output, from: previous, to: current };
        }
        logDesktopChange(output);
        focusPasser.clear(); // a focus request from before the switch belongs to the old desktop
        world.onDesktopChanged();
        world.overviewWarmSoon();
        world.do((clientManager) => clientManager.gestureDragFollowDesktop(current, output)); // re-arranges the desktop too
    });

    manager.connect(Workspace.currentActivityChanged, () => {
        world.do(clientManager => clientManager.onActivityChanged()); // move all-activity windows, re-arrange desktop
    });

    manager.connect(Workspace.screensChanged, () => {
        world.do((clientManager, desktopManager) => {
            desktopManager.onScreensChanged();
            // monitor hotplug squeezes windows before they settle: mark every desktop as settling and keep the delayed
            // resize pass so a squeezed frame width is not adopted as the column width
            world.onScreenResized(true);
        });
    });

    manager.connect(Workspace.activitiesChanged, () => {
        world.do((clientManager, desktopManager) => {
            desktopManager.updateActivities();
        });
    });

    manager.connect(Workspace.desktopsChanged, () => {
        world.do((clientManager, desktopManager) => {
            desktopManager.updateDesktops();
            clientManager.pruneClosedSlots();
        });
    });

    manager.connect(Workspace.virtualScreenSizeChanged, () => {
        world.onScreenResized(true);
    });

    return manager;
}
