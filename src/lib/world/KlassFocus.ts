// Remembers which window Klass itself is focusing (a key action, focus passed on when a window closes, a new
// window), so the cursor only follows those focus changes, like niri's warp-mouse-to-focus. Focus that comes from
// the pointer or from an app activating itself (e.g. a chat app raising itself when a file is dropped on it)
// must not move the cursor.
namespace KlassFocus {
    const validMs = 500;
    let target: KwinClient|null = null;
    let time = 0;
    let quiet = false;

    // quiet: Klass's own focus change that does not bring the cursor along (the focus a touchpad swipe leaves on the column
    // it ended at: niri only warps for its actions, not for gestures)
    export function mark(kwinClient: KwinClient, isQuiet = false) {
        target = kwinClient;
        time = Date.now();
        quiet = isQuiet;
    }

    export function peek(kwinClient: KwinClient) {
        return target === kwinClient && Date.now() - time <= validMs;
    }

    // a pointer focus that must not scroll the view (the window is mostly visible already)
    let keepView: KwinClient|null = null;
    let keepViewTime = 0;

    export function holdView(kwinClient: KwinClient) {
        keepView = kwinClient;
        keepViewTime = Date.now();
    }

    export function takeHoldView(kwinClient: KwinClient) {
        const result = keepView === kwinClient && Date.now() - keepViewTime <= validMs;
        keepView = null;
        return result;
    }

    export function take(kwinClient: KwinClient) {
        const result = target === kwinClient && Date.now() - time <= validMs && !quiet;
        if (target === kwinClient) {
            target = null;
        }
        return result;
    }
}
