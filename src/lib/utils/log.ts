function log(...args: any[]) {
    console.log("Klass:", ...args);
}

// Every change of the current desktop goes to the journal: "Klass: desktop 1 -> 2 (swipe)" when Klass did it,
// "(KWin)" when something else did (a KWin gesture, the pager, a shortcut Klass does not own).
let desktopCause: string|null = null;
// the shortcut event being handled ("desktop-next press"), so that the journal says which key signal switched the desktop
let shortcutEvent: string|null = null;

function runShortcutEvent(name: string, kind: string, action: () => void) {
    shortcutEvent = name + " " + kind;
    if (name.startsWith("desktop-")) {
        log("shortcut", shortcutEvent);
    }
    try {
        action();
    } finally {
        shortcutEvent = null;
    }
}
// the output Klass is switching right now, and the last switch that KWin made on its own (see workspace.ts)
let klassSwitchOutput: string|null = null;
let kwinSwitch: { output: Output, from: KwinDesktop|undefined, to: KwinDesktop|undefined }|null = null;
// the desktop each output showed at the last logged change
const lastDesktopLabels = new Map<string, string>();

function desktopLabel(desktop: KwinDesktop) {
    const index = Workspace.desktops.indexOf(desktop);
    return index >= 0 ? String(index + 1) : "?";
}

function initDesktopLog() {
    for (const output of Workspace.screens) {
        lastDesktopLabels.set(output.name, desktopLabel(currentDesktopOn(output)));
    }
}

// the only way for Klass to switch the desktop, so that the journal can say why
function gotoDesktop(desktop: KwinDesktop, cause: string, output: Output = Workspace.activeScreen) {
    if (desktop === currentDesktopOn(output)) {
        return;
    }
    const previousCause = desktopCause;
    const previousSwitchOutput = klassSwitchOutput;
    const previousKwinSwitch = kwinSwitch;
    desktopCause = cause;
    klassSwitchOutput = output.name;
    kwinSwitch = null;
    try {
        setCurrentDesktopOn(desktop, output);
    } finally {
        // a desktop-change signal can call gotoDesktop again while this one is still running: restore the outer state
        desktopCause = previousCause;
        klassSwitchOutput = previousSwitchOutput;
        kwinSwitch = previousKwinSwitch;
    }
}

// Backstop against focus ping-pong: when KWin answers an activation with another one (a modal dialog that takes the focus
// back from its parent) and Klass reacts to that, the script's own activation signals back into the script and KWin's
// main thread never returns (the whole session hangs). Activations nest at most `maxActivationDepth` deep (KWin emits
// windowActivated inside the assignment), and at most `maxActivations` happen per `activationWindowMs`.
const activationTimes: number[] = [];
const maxActivations = 5000;
const activationWindowMs = 1000;
const maxActivationDepth = 8;
let activationDepth = 0;
// for the tests: a mock runs far faster than KWin, and every test starts with a fresh script
function resetActivationGuard() {
    activationTimes.length = 0;
    activationDepth = 0;
}

function activationAllowed(cause: string) {
    const now = Date.now();
    while (activationTimes.length > 0 && now - activationTimes[0] > activationWindowMs) {
        activationTimes.shift();
    }
    if (activationTimes.length >= maxActivations || activationDepth >= maxActivationDepth) {
        log("too many window activations in a row, not activating (" + cause + ")");
        return false;
    }
    activationTimes.push(now);
    return true;
}

// Workspace.activeWindow = ..., logged when the window is on another desktop: KWin then switches to that desktop,
// which can undo a desktop switch that is still running
function activateWindow(kwinClient: KwinClient, cause: string) {
    if (!activationAllowed(cause)) {
        return;
    }
    if (!isOnCurrentActivity(kwinClient)) {
        // KWin would switch the activity to show it; only Plasma's activity switcher does that
        log("not activating a window of another activity:", cause);
        return;
    }
    if (!isOnShownDesktop(kwinClient)) {
        log("activating a window of another desktop:", cause, "desktop", desktopLabel(kwinClient.desktops[0]), "now on", desktopLabel(currentDesktopOn(kwinClient.output)));
    }
    activationDepth++;
    try {
        Workspace.activeWindow = kwinClient;
    } finally {
        activationDepth--;
    }
}

function logDesktopChange(output: Output|undefined) {
    const outputName = output?.name ?? "";
    const now = desktopLabel(currentDesktopOn(output));
    const last = lastDesktopLabels.get(outputName);
    const on = output === undefined || Workspace.screens.length < 2 ? "" : " on " + outputName;
    if (now === last) {
        // every emission is logged, so that a switch that is undone inside the same signal cascade shows up
        log("desktop", now, "->", now + on, "(" + (desktopCause ?? "KWin") + ", unchanged, of", Workspace.desktops.length, "desktops)");
        return;
    }
    log("desktop", last ?? "?", "->", now + on, "(" + (desktopCause ?? "KWin") + ")");
    lastDesktopLabels.set(outputName, now);
}
