// Columns that are scrolled out of view are parked below the screens but keep their x, and next to another output that x is
// inside the neighbour: KWin then says the window is on the neighbour. Two things follow, and are corrected here.
let fixingActivation = false;

// Kiri switched output O and KWin hands the focus to a parked window of another output's strip: O's own last focused window
// gets it instead, or nothing, with O staying the focused output. True when the activation was handled here.
function refocusOwnWindow(world: World, kwinClient: KwinClient) {
    const switchedName = kiriSwitchOutput;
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

// The on-screen keyboard (issue 174): while it is up KWin makes the window that is typed into shorter, and again after
// every move Kiri makes. That height is not the app's answer, and the window gets its place back when the keyboard goes.
let screenKeyboard: KwinClient | null = null;

function isUnderScreenKeyboard(kwinClient: KwinClient, place: QmlRect | null) {
    if (screenKeyboard === null || screenKeyboard.hidden !== false || place === null) {
        return false;
    }
    const keyboard = screenKeyboard.frameGeometry;
    // the candidate popup of an input method is one of these windows too, but KWin moves nothing for it
    if (keyboard.width < place.width / 2 && keyboard.width < 400) {
        return false;
    }
    return screenKeyboard.output?.name === kwinClient.output?.name &&
        place.x < rectRight(keyboard) && rectRight(place) > keyboard.x && rectBottom(place) > keyboard.y && place.y < rectBottom(keyboard);
}

function initWorkspaceSignalHandlers(world: World, focusPasser: FocusPassing.Passer) {
    const manager = new SignalManager();

    screenKeyboard = null;
    const trackScreenKeyboard = (kwinClient: KwinClient) => {
        if (kwinClient.inputMethod !== true) {
            return;
        }
        screenKeyboard = kwinClient;
        if (kwinClient.hiddenChanged !== undefined) {
            manager.connect(kwinClient.hiddenChanged, () => {
                if (kwinClient.hidden) {
                    world.relayout();
                }
            });
        }
    };
    Workspace.windows.forEach(trackScreenKeyboard);

    manager.connect(Workspace.windowAdded, (kwinClient: KwinClient) => {
        trackScreenKeyboard(kwinClient);
        if (Clients.isKiriSettings(kwinClient)) {
            world.onSettingsWindowAdded();
        }
        world.do((clientManager, desktopManager) => {
            clientManager.addClient(kwinClient);
        });
        world.overviewWarmSoon();
    });

    manager.connect(Workspace.windowRemoved, (kwinClient: KwinClient) => {
        world.onWindowRemoved(kwinClient);
        if (kwinClient === screenKeyboard) {
            screenKeyboard = null;
            world.relayout();
        }
        world.do((clientManager, desktopManager) => {
            const wasTiled = clientManager.findTiledWindow(kwinClient) !== null;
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
            // taken before Kiri scrolls the window: only while KWin thinks it is on the output it just switched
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
        });
    });

    manager.connect(Workspace.virtualScreenSizeChanged, () => {
        world.onScreenResized(true);
    });

    return manager;
}
