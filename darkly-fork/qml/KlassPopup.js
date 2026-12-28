.pragma library

// QML menus, popups, tooltips and drawers are rendered inside the application
// window, over its other content, so KWin's Glass backdrop cannot sit behind
// them. Flatten the palette background's alpha channel so they stay readable;
// its RGB already carries the colour scheme's base (35, 35, 35 for Klass dark,
// light values for light translucent schemes), so we preserve that base instead
// of forcing every menu onto a dark tint. Opaque schemes are returned unchanged.
function surface(color) {
    if (!color || !color.isValid || color.r === undefined || color.g === undefined || color.b === undefined) {
        return color;
    }
    return Qt.rgba(color.r, color.g, color.b, 1.0);
}
