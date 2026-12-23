.pragma library

// QML menus, popups, tooltips and drawers are rendered inside the application
// window, over its other content, so KWin's Glass backdrop cannot sit behind
// them. Composite the colour scheme's translucent surface onto the Glass'd
// dark base colour (35, 35, 35) so they stay readable. Opaque colour schemes
// already have alpha 1 and are returned unchanged.
function surface(color) {
    var base = 35.0 / 255.0;
    var alpha = color.a;
    return Qt.rgba(color.r * alpha + base * (1.0 - alpha),
                   color.g * alpha + base * (1.0 - alpha),
                   color.b * alpha + base * (1.0 - alpha),
                   1.0);
}
