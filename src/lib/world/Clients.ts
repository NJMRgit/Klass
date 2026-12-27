namespace Clients {
    const prohibitedClasses = [
        "ksmserver-logout-greeter",
        "xwaylandvideobridge",
    ];

    export function isProhibitedClass(kwinClient: KwinClient) {
        return prohibitedClasses.includes(kwinClient.resourceClass);
    }

    // Plasma's own windows (notifications, OSDs, KRunner, the launcher and other popups) put themselves where they
    // belong, e.g. next to the panel, and the default window rules make them float, so Kiri must not move them.
    // So are windows hidden from the task bar (drop-down terminals like Yakuake): they sit where they chose.
    export function placesItself(kwinClient: KwinClient) {
        return keepsOwnPlace(kwinClient) || kwinClient.skipTaskbar;
    }

    // placesItself, but a window that is only hidden from the task bar (picture-in-picture) still follows a window
    // rule's floating position and size
    export function keepsOwnPlace(kwinClient: KwinClient) {
        return !(kwinClient.normalWindow || kwinClient.dialog) || !kwinClient.moveable ||
            isPlasmaShell(kwinClient) || /^(org\.kde\.)?yakuake$/.test(kwinClient.resourceClass);
    }

    // A borderless window of Plasma's shell, KRunner or the lock screen (panel settings, edit mode toolbars). Plasma's
    // windows with a title bar (a widget's or the wallpaper's settings) are ordinary windows that float.
    export function isPlasmaShell(kwinClient: KwinClient) {
        return /^(org\.kde\.)?(krunner|kscreenlocker_greet)$/.test(kwinClient.resourceClass) ||
            (/^(org\.kde\.)?plasmashell$/.test(kwinClient.resourceClass) &&
                (ownNoBorder(kwinClient) || !(kwinClient.normalWindow || kwinClient.dialog)));
    }

    // the border windows have of their own while Kiri hides their title bars (ClientWrapper.ownNoBorder), by internalId
    const ownNoBorders = new Map<string, boolean>();

    export function setOwnNoBorder(kwinClient: KwinClient, noBorder: boolean | null) {
        const id = String(kwinClient.internalId);
        if (noBorder === null) {
            ownNoBorders.delete(id);
        } else {
            ownNoBorders.set(id, noBorder);
        }
    }

    // a title bar that Kiri took away still counts: the window stays what it was
    function ownNoBorder(kwinClient: KwinClient) {
        return ownNoBorders.get(String(kwinClient.internalId)) ?? kwinClient.noBorder;
    }

    // Plasma's shell and other transient UI (panels and their popups, the launcher, KRunner, notifications, OSDs, menus,
    // tooltips, the desktop, the lock screen): it keeps the keyboard focus, but the pointer never warps to it and it
    // does not scroll the strip. Only windows that are not apps, never a window that cannot be moved (a full-screen app).
    export function isShellUi(kwinClient: KwinClient) {
        return kwinClient.dock || kwinClient.desktopWindow || kwinClient.popupWindow || kwinClient.appletPopup ||
            !(kwinClient.normalWindow || kwinClient.dialog) ||
            isPlasmaShell(kwinClient) ||
            isProhibitedClass(kwinClient);
    }

    // no application id and hidden from the task bar or without a title: a helper surface, not an app window (issue 109)
    export function isPhantom(kwinClient: KwinClient) {
        return kwinClient.resourceClass === "" && (kwinClient.skipTaskbar || kwinClient.caption === "");
    }

    // KWin paints it with no opacity (xwaylandvideobridge's window): the overview shows nothing of it and never hit-tests it (issue 126)
    export function isInvisible(kwinClient: KwinClient) {
        return kwinClient.opacity <= 0;
    }

    // full-screen borderless keep-above overlays (GPU Screen Recorder's UI): they sit above the desktops, not in the overview's layout
    export function isOverlay(kwinClient: KwinClient) {
        return !kwinClient.dock && !kwinClient.desktopWindow && !kwinClient.popupWindow && !kwinClient.appletPopup &&
            kwinClient.notification !== true && kwinClient.criticalNotification !== true && kwinClient.onScreenDisplay !== true &&
            !isPlasmaShell(kwinClient) && !isProhibitedClass(kwinClient) &&
            kwinClient.fullScreen && kwinClient.keepAbove && !kwinClient.normalWindow;
    }

    // Plasma's own UI that Kiri never treats as a window: not an app's utility or tool window
    export function isPlasmaUi(kwinClient: KwinClient) {
        return kwinClient.dock || kwinClient.desktopWindow || kwinClient.popupWindow || kwinClient.appletPopup ||
            kwinClient.notification === true || kwinClient.criticalNotification === true || kwinClient.onScreenDisplay === true ||
            isPlasmaShell(kwinClient);
    }

    // the window of Kiri's own settings page (opened by the settings-toggle shortcut): it floats above the strip, centered.
    // kcmshell6 gives a settings page the window class of its plugin (its caption is only "kcmshell6" at first)
    export function isKiriSettings(kwinClient: KwinClient) {
        return /^(org\.kde\.)?kcm_kiri$/.test(kwinClient.resourceClass);
    }

    // a window KWin cannot resize (Wine windows without a resizable frame, fixed-size games) can still be tiled, like
    // niri tiles them: it opens floating by default (isFixedSize), and the user's toggle or a window rule tiles it at its
    // own size
    export function canTileEver(kwinClient: KwinClient) {
        // full-screen windows may become movable after exiting full-screen mode
        return (kwinClient.moveable || kwinClient.fullScreen) &&
            !kwinClient.popupWindow &&
            !prohibitedClasses.includes(kwinClient.resourceClass);
    }

    export function isFixedSize(kwinClient: KwinClient) {
        return !kwinClient.resizeable && !kwinClient.fullScreen;
    }

    export function canTileNow(kwinClient: KwinClient) {
        // activities.length === 0: the window is on every activity, or KWin started before kactivitymanagerd and never
        // assigned any (see DesktopManager.getDesktopForClient). Either way it belongs on the current activity's layout.
        return canTileEver(kwinClient) &&
            !kwinClient.minimized &&
            kwinClient.desktops.length === 1 &&
            kwinClient.activities.length <= 1;
    }

    export function makeTileable(kwinClient: KwinClient) {
        if (kwinClient.minimized) {
            kwinClient.minimized = false;
        }
        if (kwinClient.desktops.length !== 1) {
            kwinClient.desktops = [currentDesktopOn(kwinClient.output)];
        }
        if (kwinClient.activities.length !== 1 && Workspace.currentActivity) {
            kwinClient.activities = [Workspace.currentActivity];
        }
    }

    export function getKwinDesktopApprox(kwinClient: KwinClient) {
        const desktop = kwinDesktopApprox(kwinClient);
        // KWin may still name a desktop it has removed (as a window's or the current one) before it moves them on
        return Workspace.desktops.includes(desktop) || Workspace.desktops.length === 0 ? desktop : Workspace.desktops[0];
    }

    function kwinDesktopApprox(kwinClient: KwinClient) {
        switch (kwinClient.desktops.length) {
        case 0:
            return currentDesktopOn(kwinClient.output);
        case 1:
            return kwinClient.desktops[0];
        default:
            if (kwinClient.desktops.includes(currentDesktopOn(kwinClient.output))) {
                return currentDesktopOn(kwinClient.output);
            } else {
                return kwinClient.desktops[0];
            }
        }
    }

    export function isFullScreenGeometry(kwinClient: KwinClient) {
        const fullScreenArea = Workspace.clientArea(ClientAreaOption.FullScreenArea, kwinClient.output, getKwinDesktopApprox(kwinClient));
        return kwinClient.clientGeometry.width.round() >= fullScreenArea.width &&
            kwinClient.clientGeometry.height.round() >= fullScreenArea.height;
    }

    // right after a window leaves full-screen mode its frame still covers the screen, but the title bar is back,
    // so `isFullScreenGeometry` is already false: such a frame is KWin's, not the size the window wants to tile at
    export function isFrameFullScreenSize(kwinClient: KwinClient) {
        const fullScreenArea = Workspace.clientArea(ClientAreaOption.FullScreenArea, kwinClient.output, getKwinDesktopApprox(kwinClient));
        return kwinClient.frameGeometry.width.round() >= fullScreenArea.width &&
            kwinClient.frameGeometry.height.round() >= fullScreenArea.height;
    }

    export function isOnVirtualDesktop(kwinClient: KwinClient, kwinDesktop: KwinDesktop) {
        return kwinClient.desktops.length === 0 || kwinClient.desktops.includes(kwinDesktop);
    }

    export function isOnOneOfVirtualDesktops(kwinClient: KwinClient, kwinDesktops: KwinDesktop[]) {
        return kwinClient.desktops.length === 0 || kwinClient.desktops.some(d => kwinDesktops.includes(d));
    }
}
