.pragma library

// KWin puts a QML window above every panel, but in niri panels are above windows and their rings.
// The overlays use these helpers to leave out the parts that a panel (or a notification, a popup) above the window
// would cover.

// Index in the stacking order of the first window above `target` (see panelsAbove); -1 when the target is gone.
function firstAbove(order, target) {
    let from = 0;
    if (target) {
        from = -1;
        for (let i = 0; i < order.length; i++) {
            if (order[i] === target) {
                from = i + 1;
            }
        }
    } else {
        for (let i = 0; i < order.length; i++) {
            // the overlays are windows too, and KWin keeps them above the panels
            if ((order[i].normalWindow || order[i].dialog) && !order[i].caption.startsWith("klass-ring-")) {
                from = i + 1;
            }
        }
    }
    return from;
}

// The windows that panelsAbove looks at: when one of them moves, hides or shows, the cut-out changes.
function coveringWindows(order, target) {
    const from = firstAbove(order, target);
    const out = [];
    for (let i = from < 0 ? order.length : from; i < order.length; i++) {
        if (order[i].dock || coversRings(order[i]) || coversTarget(order[i], target)) {
            out.push(order[i]);
        }
    }
    return out;
}

// Rectangles of the visible panels, notifications and popups that are stacked above `target`.
// Without a target: above every normal window (for overlays that belong to several windows).
// A panel window can have a transparent margin (a shadow, a floating gap) that nothing paints; the panel's strut is
// what shows, so when `areaOf(panel)` gives the work area, only the part of the window outside of it is used.
function panelsAbove(order, target, areaOf) {
    const from = firstAbove(order, target);
    if (from < 0) {
        return [];
    }
    const out = [];
    for (let i = from; i < order.length; i++) {
        const w = order[i];
        if (!(w.dock || coversRings(w) || coversTarget(w, target)) || w.hidden || w.minimized || w.deleted) {
            continue;
        }
        const g = w.frameGeometry;
        const frame = { x: g.x, y: g.y, width: g.width, height: g.height };
        if (w.dock) {
            const shown = areaOf ? subtract(frame, areaOf(w)) : [];
            // a panel that reserves no space (it floats over the windows) is not inside the work area's edge: all of it shows
            Array.prototype.push.apply(out, shown.length > 0 ? shown : [frame]);
        } else {
            out.push(frame);
        }
    }
    return out;
}

// Notifications, on-screen displays, applet popups and menus are above windows and their rings too.
// KWin counts the rings' own windows as popups, and a ring must not cut itself out.
function coversRings(w) {
    if (w.caption.startsWith("klass-ring-")) {
        return false;
    }
    return w.notification === true || w.criticalNotification === true || w.onScreenDisplay === true ||
        w.appletPopup === true || w.popupWindow === true;
}

// A window stacked above the target (a floating window, a dialog, a window kept above) covers the target's ring too: the ring
// is a window of its own and KWin puts it above the dialogs of a window that is kept below, so the parts under such a window
// are left out. Only with a target (a ring belongs to one window), and only windows that are on one of the target's desktops.
function coversTarget(w, target) {
    if (!target || !(w.normalWindow || w.dialog) || w === target || w.caption.startsWith("klass-ring-")) {
        return false;
    }
    if (w.onAllDesktops || target.onAllDesktops) {
        return true;
    }
    return w.desktops.some((d) => target.desktops.indexOf(d) >= 0);
}

// `p` without the area of `c`, as up to 4 rectangles.
function subtract(p, c) {
    const x0 = Math.max(p.x, c.x), y0 = Math.max(p.y, c.y);
    const x1 = Math.min(p.x + p.width, c.x + c.width), y1 = Math.min(p.y + p.height, c.y + c.height);
    if (x0 >= x1 || y0 >= y1) {
        return [p];
    }
    const out = [];
    if (y0 > p.y) {
        out.push({ x: p.x, y: p.y, width: p.width, height: y0 - p.y });
    }
    if (y1 < p.y + p.height) {
        out.push({ x: p.x, y: y1, width: p.width, height: p.y + p.height - y1 });
    }
    if (x0 > p.x) {
        out.push({ x: p.x, y: y0, width: x0 - p.x, height: y1 - y0 });
    }
    if (x1 < p.x + p.width) {
        out.push({ x: x1, y: y0, width: p.x + p.width - x1, height: y1 - y0 });
    }
    return out;
}

// The parts of a window at (ox, oy) of size w x h that none of the `covers` (screen coordinates) hides,
// in the window's own coordinates.
function visibleParts(ox, oy, w, h, covers) {
    let parts = [{ x: 0, y: 0, width: w, height: h }];
    for (const c of covers) {
        const cut = { x: c.x - ox, y: c.y - oy, width: c.width, height: c.height };
        let next = [];
        for (const p of parts) {
            next = next.concat(subtract(p, cut));
        }
        parts = next;
    }
    return parts;
}
