#!/usr/bin/env python3
"""Generates package/contents/ui/config.ui (Klass's settings page) from the two definition files.

    python3 tools/gen_config_ui.py          # run from the repository root

HOW KEYS GET A PLACE ON THE PAGE
  Settings tabs (not Shortcuts) are built from src/lib/config/definition.ts. Every key there ends up in the page:
  1. If the key has a row in FIELDS below, it goes where that row says: (tab, group), in the order of FIELDS.
     The widget kind comes from the key's type in definition.ts (Bool: check box, UInt: spin box, Double: decimal
     spin box, String: line edit, Enum: drop-down). FIELDS only adds the label, tooltip, units and limits.
  2. Else, if the entry in definition.ts has a  section: "Tab/Group"  field (e.g. section: "Appearance/Shadow"),
     it goes there. Use this for new keys, it needs no change in this file. A "// comment" after the entry's name is
     used as its tooltip, and the label is made from the key name (focusRingWidth -> "Focus ring width").
  3. Else it is placed by its name (AUTO_TABS below: gesture* -> Gestures & Overview, shadow* -> Appearance,
     anim*/*Duration -> Animations, *Rules -> Window Rules, ...) in a group called "More" of that tab, and
     anything unknown lands in Advanced > More. Number fields get " ms"/" px"/" %" from the name (*Delay, *Duration,
     ...Width, ...Percent), so the page stays consistent without manual work.
  The script prints the keys it placed by rule 2 or 3 so that they can get a FIELDS row later (optional).
  Tab order is TABS; groups and rows appear in the order of FIELDS (auto-placed ones after them).
  Config key names and stored values never depend on this file: every widget is called kcfg_<key>.

  The Shortcuts tab is built from src/lib/keyBindings/definition.ts: a description "Focus: column left" becomes the
  row "Column left" in the group "Focus" (one page per group, listed on the left). Descriptions without "Group: "
  go to "Other". Numbered bindings ("{}" in name and description) get rows 1 to 9. Group order is SHORTCUT_GROUPS,
  unknown groups follow alphabetically; rows are sorted alphabetically like System Settings does.
"""
import re
import sys
from xml.sax.saxutils import escape

PATH = "package/contents/ui/config.ui"
CONFIG_DEF = "src/lib/config/definition.ts"
KEYS_DEF = "src/lib/keyBindings/definition.ts"

# "&" is a mnemonic marker in Qt tab titles, "&&" shows one
TABS = ["Layout", "Focus & Mouse", "Animations", "Appearance", "Gestures & Overview", "Window Rules", "Shortcuts", "Advanced"]
LABEL_WIDTH = 170  # px, the same in every group so the fields line up from group to group
SHORTCUT_GROUPS = ["Focus", "Move", "Column", "Width", "Height", "Window", "Scroll", "Desktop", "Screen", "Overview"]
# src/lib/keyBindings/loader.ts creates numKeyBinding.count ?? 12 slots for every "{}" action
NUMBERED_SHORTCUTS = 12

# name pattern -> tab, for keys that have no FIELDS row and no section field. First match wins.
AUTO_TABS = [
    (r"^(gesture|swipe|pinch|touchpad|hotCorner|overview)", "Gestures & Overview"),
    (r"(anim|Duration|Easing|Spring|Curve)", "Animations"),
    (r"^(focusRing|border|shadow|corner|decoration|tabIndicator|opacity|offScreenOpacity|color|theme|blur)", "Appearance"),
    (r"(Rules?|Classes)$", "Window Rules"),
    (r"^(focus|cursor|mouse|pointer|drag|untile|drop|skip)", "Focus & Mouse"),
    (r"^(gaps?|scroll|center|column|window|width|height|preset|default|tile|manual|vertical|workspace|desktop|strut)", "Layout"),
]

# Extra rows: (key, tab, group, label, tooltip, options). Options: suffix, lo, hi, step, decimals, special (spin box text
# for the lowest value), radio, color, lines (text edit height in lines), placeholder, mono, labels (drop-down texts, in
# the order of the choices), above (label above the field).
def F(key, tab, group, label, tip="", **o):
    return (key, tab, group, label, tip, o)

# Settings that do nothing without the compiled effects (klass_decorations, overview, motion, swipe, switch): the
# KDE Store version has no effects, so tools/store-config-ui.mjs drops the rows of these keys from its copy of the page.
# The full page (this file's output) keeps them. A key not in this list is shown in both. Why each one is here:
#   animations: only the effects play them (and the raw 3-finger swipe); the script moves windows without animation
#   shadows, insert hint, corner radius, backgrounds, overview look, blur: painted by the effects only
#   focus ring, border, tab indicator: the script draws a plain one when the effect is missing (width, active and
#     inactive color, accent), gradients and the urgent colors exist only in the effect
#   overview, hot corners, 4-finger gesture, pointer binds, middle drag scroll, focus-follows-mouse key,
#     drag to another desktop: effect only
EFFECT_ONLY = {
    "animationsOff", "animationsSlowdown", "animWindowOpen", "animWindowClose", "animWindowMovement", "animWindowResize",
    "animOverlayOpen", "animOverlayClose", "animOverlayMovement", "animOverlayResize", "overlayFadeOnly",
    "popupGrowFromPointer",
    "animHorizontalViewMovement", "animWorkspaceSwitch", "desktopSwitchSlideWallpaper", "animOverviewOpenClose",
    "backgroundColor", "fullscreenBackdropColor", "cornerRadius",
    "focusRingInactiveColor", "focusRingUrgentColor", "focusRingActiveGradient", "focusRingInactiveGradient", "focusRingUrgentGradient",
    "borderUrgentColor", "borderActiveGradient", "borderInactiveGradient", "borderUrgentGradient",
    "insertHintEnabled", "insertHintUseAccent", "insertHintColor", "insertHintGradient",
    "shadowEnabled", "shadowSoftness", "shadowSpread", "shadowOffsetX", "shadowOffsetY", "shadowColor", "shadowInactiveColor", "shadowDrawBehindWindow", "shadowUnderTiled",
    "tabIndicatorUrgentColor", "tabIndicatorActiveGradient", "tabIndicatorInactiveGradient", "tabIndicatorUrgentGradient",
    "focusFollowsMouseModifier", "pointerBinds", "middleDragScroll", "tabIndicatorWheelSwitches", "tabIndicatorStyle", "tabIndicatorBarHeight", "tabIndicatorBarPosition", "tabIndicatorBarColors",
    "tabIndicatorTitleActiveColor", "tabIndicatorTitleInactiveColor",
    "dndEdgeWorkspaceSwitchTriggerHeight", "dndEdgeWorkspaceSwitchDelay", "dndEdgeWorkspaceSwitchMaxSpeed",
    "gestureOverview", "touchscreenGestures", "gestureBinds", "gestureDiscreteThreshold", "hotCorner", "hotCornerTopLeft", "hotCornerTopRight", "hotCornerBottomLeft", "hotCornerBottomRight",
    "overviewZoom", "overviewBackdropColor", "overviewBackdropBlur", "overviewBackdropBlurRadius", "overviewDesktopCornerRadius",
    "overviewWindowIcons", "overviewWindowTitles",
    "overviewMinimap",
    "overviewShadowEnabled", "overviewShadowSoftness", "overviewShadowSpread", "overviewShadowOffsetX", "overviewShadowOffsetY", "overviewShadowColor",
    "motionEnhancements", "krunnerBlur", "krunnerBlurPolkit", "krunnerBlurChildPopups", "krunnerBlurRadius", "krunnerBlurSigma",
    "krunnerBlurDesaturation", "krunnerBlurBrightness", "krunnerBlurTint",
}
# a dynamic property on the widgets (and labels) of such a row
EFFECT_ONLY_MARK = '<property name="klassEffectOnly" stdset="0"><bool>true</bool></property>'

def mark(widget_xml):
    return widget_xml[:-len("</widget>")] + EFFECT_ONLY_MARK + "</widget>"

# the accent check box greys out the colour button next to it
ACCENT_LINKS = (
    "<connection><sender>kcfg_insertHintUseAccent</sender><signal>toggled(bool)</signal>"
    "<receiver>kcfg_insertHintColor</receiver><slot>setDisabled(bool)</slot></connection>")


FIELDS = [
    # Layout
    F("gapsInnerHorizontal", "Layout", "Spacing", "Between columns", "Horizontal gap between neighbouring columns", suffix="px", hi=999),
    F("gapsInnerVertical", "Layout", "Spacing", "Between windows", "Vertical gap between windows in a column", suffix="px", hi=999),
    F("gapsOuterTop", "Layout", "Spacing", "Top", "Gap between the windows and the top screen edge", suffix="px", hi=999),
    F("gapsOuterBottom", "Layout", "Spacing", "Bottom", "Gap between the windows and the bottom screen edge", suffix="px", hi=999),
    F("gapsOuterLeft", "Layout", "Spacing", "Left", "Gap between the windows and the left screen edge", suffix="px", hi=999),
    F("gapsOuterRight", "Layout", "Spacing", "Right", "Gap between the windows and the right screen edge", suffix="px", hi=999),
    F("defaultColumnWidth", "Layout", "Spacing", "Default width", "Width of new columns, like 50% or 800px. Empty keeps the window's own width", placeholder="window's own width"),
    F("presetWidths", "Layout", "Spacing", "Preset widths", "Widths used when cycling the column width. Comma-separated, units: px and %", placeholder="33.333%, 50%, 66.667%"),
    F("columnWidthStep", "Layout", "Spacing", "Key step", "Share of the screen a column grows or shrinks by with the width keys (niri: set-column-width \"+10%\")", suffix="%", lo=1, hi=100),
    F("presetHeights", "Layout", "Spacing", "Preset heights", "Heights used when cycling the window height. Comma-separated, units: px and %", placeholder="33.333%, 50%, 66.667%"),
    F("columnWidthSet", "Layout", "Spacing", "Widths to set", "Sizes for the \"Width: preset N\" keys", placeholder="50%, 800, +10%"),
    F("windowHeightSet", "Layout", "Spacing", "Heights to set", "Sizes for the \"Height: preset N\" keys", placeholder="50%, 400, +10%"),
    F("windowHeightStep", "Layout", "Spacing", "Key step", "Share of the screen a window grows or shrinks by with the height keys", suffix="%", lo=1, hi=100),
    F("verticalResizeStep", "Layout", "Spacing", "Fine key step", "Step when making a window taller or shorter with the up/down resize keys", suffix="px", lo=1, hi=999),
    F("scrollingLazy", "Layout", "Misc", "Focused column", "Move the view just enough to show the focused column (niri: never)", radio=True, label_text="Scroll only as needed (niri)"),
    F("scrollingCentered", "Layout", "Misc", "", "Keep the focused column in the middle of the screen (niri: always)", radio=True, label_text="Always center it"),
    F("scrollingOnOverflow", "Layout", "Misc", "", "No scrolling while the focused column fits next to its neighbours, otherwise center it (niri: on-overflow)", radio=True, label_text="Center it when columns overflow"),
    F("scrollingGrouped", "Layout", "Misc", "", "Center the group of columns that fit on screen", radio=True, label_text="Center all visible columns"),
    F("centerGridWhenFits", "Layout", "Misc", "", "If every column fits on screen, center them instead of aligning to the left", label_text="Center all columns when they fit"),
    F("alwaysCenterSingleColumn", "Layout", "Misc", "", "A lone column is centered even if the other settings would not", label_text="Always center a single column"),
    F("maximizeSingleColumn", "Layout", "Misc", "", "A lone column fills the width of the screen; it goes back to its own width when another column appears. Columns you resized yourself are left alone", label_text="Make a single column full width"),
    F("manualScrollStep", "Layout", "Misc", "Scroll key distance", "Distance moved by the scroll left/right keys", suffix="px", lo=1, hi=99999),
    F("tabbedColumnsByDefault", "Layout", "Misc", "", "New columns start in tabbed display (only the active window is visible)", label_text="New columns are tabbed"),
    F("tileMaximized", "Layout", "Misc", "", "They stay in their column and fill the work area; they stay maximized when focus moves away", label_text="Keep maximized windows in the grid"),
    F("tileFullScreen", "Layout", "Misc", "", "They stay in their column and fill the screen; you can scroll past them", label_text="Keep full-screen windows in the grid"),
    F("reMaximize", "Layout", "Misc", "", "Re-maximize and re-fullscreen tiled windows when they are focused again", label_text="Restore maximized and full-screen state on focus"),

    # Focus & Mouse
    F("focusFollowsMouse", "Focus & Mouse", "Focus", "", "Like niri: the window under the mouse gets the focus, except while a Plasma popup such as the launcher is open. Klass sets KWin's focus policy to \"Click to focus\" when installing", label_text="Focus follows mouse"),
    F("focusFollowsMouseModifier", "Focus & Mouse", "Focus", "Only while holding", "Focus follows the mouse and scroll at the screen edges only while this key is held, so that crossing a window on the way to a screen-edge bar does not change the focus. Needs the compiled effects (not in the store version): without them focus always follows the mouse and the edges always scroll. Meta alone, pressed and released, also opens Plasma's launcher", labels=["Always", "Meta", "Alt", "Ctrl", "Shift"]),
    F("focusFollowsMouseMaxScroll", "Focus & Mouse", "Focus", "Max scroll", "Like niri's max-scroll-amount: do not focus a window that needs more scrolling than this to be fully shown, in percent of the screen width", suffix="%", hi=100),
    F("focusFollowsMouseShortcutDelay", "Focus & Mouse", "Focus", "Shortcut hold", "After a Klass keyboard shortcut, keep the focus on the window it focused or moved for this long instead of letting focus-follows-mouse take it when the pointer is over another window", suffix="ms", lo=0, hi=5000),
    F("followMinVisiblePercent", "Focus & Mouse", "Focus", "Scroll only if hidden", "Not in niri. When the mouse focuses a window that is at least this much visible, the view stays where it is instead of scrolling it fully into view. 0 always scrolls", suffix="%", hi=100),
    F("edgeScroll", "Focus & Mouse", "Focus", "", "Not in niri. Pushing the pointer against the left or right edge of the screen focuses the neighbouring column, so the view scrolls to windows that are off screen. Only at an edge no other monitor continues past, not while a button is held, in the overview or with a full-screen window focused; with Only while holding set, only while that key is held", label_text="Scroll at the screen edges"),
    F("edgeScrollInner", "Focus & Mouse", "Focus", "", "Also at an edge next to another monitor, after the same delay: moving across quickly still just crosses. Needs KWin's edge barrier (System Settings > Screen Edges)", label_text="Also at edges between screens"),
    F("edgeScrollDelay", "Focus & Mouse", "Focus", "Edge delay", "How long the pointer must rest at the edge before the first step", suffix="ms", lo=0, hi=5000),
    F("edgeScrollRepeat", "Focus & Mouse", "Focus", "Edge repeat", "Time between further steps while the pointer stays at the edge", suffix="ms", lo=50, hi=5000),
    F("cursorFollowsFocus", "Focus & Mouse", "Focus", "", "Move the mouse cursor to a window focused from the keyboard (niri: warp-mouse-to-focus)", label_text="Cursor follows keyboard focus"),
    F("skipSwitcher", "Focus & Mouse", "Focus", "", "Hide tiled windows from the window switcher", label_text="Hide tiled windows from Alt+Tab"),
    F("pointerBinds", "Focus & Mouse", "Mouse wheel and buttons", "", "Mouse wheel and button binds", lines=8, above=True, fixed=True, placeholder="Meta+WheelScrollDown=desktop-next@150"),
    F("middleDragScroll", "Focus & Mouse", "Mouse wheel and buttons", "", "Like niri, Mod+middle button and dragging scrolls the view (horizontally) or switches the workspace (vertically). Turn off to give Mod+middle click back to Plasma's window actions", label_text="Mod+middle drag scrolls the view"),
    F("tabIndicatorWheelSwitches", "Focus & Mouse", "Mouse wheel and buttons", "", "A plain wheel notch over the tab indicator of a tabbed column focuses the next (down, right) or previous (up, left) window of the column, and the window underneath does not scroll. Touchpad scrolling is not used", label_text="Scroll on the tab indicator switches tabs"),
    F("untileOnDrag", "Focus & Mouse", "Dragging windows", "", "Dragging a tiled window takes it out of the grid", label_text="Float a window when it is dragged"),
    F("dropToTile", "Focus & Mouse", "Dragging windows", "", "Like niri: a window dragged out of the grid goes back in at the gap closest to the cursor when you let go", label_text="Tile a window where it is dropped"),
    F("resizeNeighborColumn", "Focus & Mouse", "Dragging windows", "", "When dragging a column's edge, inversely resize the column on the other side", label_text="Resize the neighbouring column too"),

    # Animations

    F("animWindowOpen", "Animations", "Windows", "Window opens", "How a new window appears", placeholder="ease-out-expo 150"),
    F("animWindowClose", "Animations", "Windows", "Window closes", "How a closing window disappears", placeholder="ease-out-quad 150"),
    F("animWindowMovement", "Animations", "Windows", "Windows move", "How windows move to a new place", placeholder="spring 1 800 0.0001"),
    F("animWindowResize", "Animations", "Windows", "Windows resize", "How windows change size", placeholder="spring 1 800 0.0001"),
    F("animOverlayOpen", "Animations", "Overlays", "Overlay opens", "How an overlay (such as GPU Screen Recorder's UI) appears; panels, wallpapers, notifications and OSDs are left alone", placeholder="ease-out-expo 150"),
    F("animOverlayClose", "Animations", "Overlays", "Overlay closes", "How an overlay disappears", placeholder="ease-out-quad 150"),
    F("animOverlayMovement", "Animations", "Overlays", "Overlays move", "How overlays move to a new place", placeholder="spring 1 800 0.0001"),
    F("animOverlayResize", "Animations", "Overlays", "Overlays resize", "How overlays change size", placeholder="spring 1 800 0.0001"),
    F("overlayFadeOnly", "Animations", "Overlays", "", "Fade overlays in and out without scaling them when they open or close", label_text="Fade overlays without scaling"),
    F("popupGrowFromPointer", "Animations", "Menus and flyouts", "", "Context menus, submenus and Plasma flyouts fade in quickly at a smaller size, then grow out from the pointer with a small spring at the end; closing runs the same steps in reverse. This replaces their separate popup fade. Tooltips, combo-box lists and notifications are not changed", label_text="Grow context menus and flyouts from the pointer"),
    F("animHorizontalViewMovement", "Animations", "View and desktops", "View scrolls", "How the columns scroll sideways", placeholder="spring 1 800 0.0001"),
    F("animWorkspaceSwitch", "Animations", "View and desktops", "Desktop switch", "How the desktops switch", placeholder="spring 1 1000 0.0001"),
    F("desktopSwitchSlideWallpaper", "Animations", "View and desktops", "", "When off, the wallpaper stays still and only the windows slide while the desktops switch", label_text="Slide the wallpaper with the desktops"),
    F("animOverviewOpenClose", "Animations", "View and desktops", "Overview opens and closes", "How the overview opens and closes", placeholder="spring 1 800 0.0001"),
    F("closeRelayoutDelay", "Animations", "Misc", "Delay before the gap closes", "Wait this long before the other columns close the gap, so the closing animation can finish", suffix="ms", hi=5000, special="None"),
    F("animationsOff", "Animations", "Misc", "", "Like niri's `off` in the animations block: every animation ends at once", label_text="Turn off all animations"),
    F("animationsSlowdown", "Animations", "Misc", "Slow down by", "Like niri's `slowdown`: all animations take this many times as long. Below 1 they are faster. It comes on top of Plasma's animation speed", lo=0.0, hi=100.0, step=0.1, decimals=2, suffix="x"),
    F("motionEnhancements", "Animations", "Misc", "", "Keep the configured springs and layer gentle distance based timing and per axis arcs on window movement and resizing; gesture releases also use the 25% / one second flick rule. Needs the compiled Klass effects", label_text="Enhanced motion (distance timing and arcs)"),

    # Appearance
    F("hideTitlebars", "Appearance", "Windows", "", "Like niri: tiled windows lose their title bar and frame (the focus ring is the outline). They get them back when they float or Klass stops", label_text="Hide title bars of tiled windows"),
    F("tiledState", "Appearance", "Windows", "", "Like niri's tiled-state: tell windows they are tiled, so apps with their own title bar (GTK, libadwaita) draw square corners and no shadow of their own, and Klass's corners and ring look the same on every window. Needs the Klass decorations effect; a window rule can set it per window", label_text="Tell tiled windows they are tiled (square corners, no app shadows)"),
    F("offScreenOpacity", "Appearance", "Windows", "Off-screen opacity", "Opacity of windows that are not fully visible", suffix="%", hi=100),
    F("tabIndicatorEnabled", "Appearance", "Tab indicator", "", "A strip next to a tabbed column showing its windows", label_text="Show the tab indicator next to tabbed columns"),
    F("tabIndicatorStyle", "Appearance", "Tab indicator", "Style", "A thin strip beside the column, or a bar on top of it with a tab per window showing its icon and title: separate tiles in the tab indicator colors, or attached to the window like a browser's tabs, in the window's colors with the focus ring around bar and window. On the bar a click shows the window, a middle click closes it, the wheel switches tabs, and dragging a tab moves it along the bar or, dragged away, takes the window out of the column. The tab bar always sits inside the column, on top or on the left (Tab bar position), so position, length and placement below do not apply to it", labels=["Thin strip", "Tab bar with titles", "Tab bar attached to the window"]),
    F("tabIndicatorBarHeight", "Appearance", "Tab indicator", "Tab bar height", "Height of the tab bar, or its width on the left. Thickness is used by the thin strip only", suffix="px", lo=12, hi=99),
    F("tabIndicatorBarPosition", "Appearance", "Tab indicator", "Tab bar position", "Side of the column where the tab bar sits. On the left the tabs share the column's height and their titles read upwards", labels=["Top", "Left"]),
    F("tabIndicatorBarColors", "Appearance", "Tab indicator", "Tab bar colors", "Colors of the attached tab bar and the titles: the color scheme's window colors, or its header colors (the toolbars of KDE apps like Dolphin and Kate), so the active tab blends into their toolbar", labels=["Window", "Header"]),
    F("tabIndicatorHideWhenSingleTab", "Appearance", "Tab indicator", "", "Hide the strip when the column has only one window", label_text="Hide it when the column has one window"),
    F("tabIndicatorPosition", "Appearance", "Tab indicator", "Position", "Side of the column where the indicator is drawn"),
    F("tabIndicatorWidth", "Appearance", "Tab indicator", "Thickness", "Thickness of the indicator strip", suffix="px", lo=1, hi=99),
    F("tabIndicatorGap", "Appearance", "Tab indicator", "Gap to column", "Distance between the column and the indicator", suffix="px", hi=99),
    F("tabIndicatorLength", "Appearance", "Tab indicator", "Length", "Length of the strip as a share of the column side (1 = full)", lo=0.05, hi=1.0, step=0.05, suffix=""),
    F("tabIndicatorPlaceWithinColumn", "Appearance", "Tab indicator", "", "Shrink the windows so the indicator fits inside the column", label_text="Place it inside the column"),
    F("tabIndicatorGapsBetweenTabs", "Appearance", "Tab indicator", "Gap between tabs", "Space between the tabs of the indicator", suffix="px", hi=99),
    F("tabIndicatorCornerRadius", "Appearance", "Tab indicator", "Corner radius", "Rounding of each tab. At 0 the tab bar is rounded like the windows", suffix="px", hi=99),
    F("tabIndicatorActiveColor", "Appearance", "Tab indicator", "Active color", "Empty uses the focus ring colors", placeholder="focus ring color"),
    F("tabIndicatorInactiveColor", "Appearance", "Tab indicator", "Inactive color", "Empty uses the focus ring colors", placeholder="focus ring color"),
    F("tabIndicatorTitleActiveColor", "Appearance", "Tab indicator", "Active title color", "Title of the shown window on the tab bar. Empty uses Plasma's text color", placeholder="text color"),
    F("tabIndicatorTitleInactiveColor", "Appearance", "Tab indicator", "Inactive title color", "Titles of the other windows on the tab bar. Empty uses Plasma's text color", placeholder="text color"),
    F("tabIndicatorUrgentColor", "Appearance", "Tab indicator", "Urgent color", "Empty uses the focus ring colors", placeholder="focus ring color"),
    F("tabIndicatorActiveGradient", "Appearance", "Tab indicator", "Active gradient", "Overrides the active color with a gradient", placeholder="from=#80c8ff to=#bbddff angle=45"),
    F("tabIndicatorInactiveGradient", "Appearance", "Tab indicator", "Inactive gradient", "Overrides the inactive color with a gradient", placeholder="from=#80c8ff to=#bbddff angle=45"),
    F("tabIndicatorUrgentGradient", "Appearance", "Tab indicator", "Urgent gradient", "Overrides the urgent color with a gradient", placeholder="from=#80c8ff to=#bbddff angle=45"),
    F("shadowEnabled", "Appearance", "Shadow", "", "A soft shadow under every window, like niri's", label_text="Draw window shadows"),
    F("shadowSoftness", "Appearance", "Shadow", "Softness", "Blur radius of the shadow", suffix="px", hi=999),
    F("shadowSpread", "Appearance", "Shadow", "Spread", "How far the shadow grows past the window", suffix="px", lo=-999, hi=999),
    F("shadowOffsetX", "Appearance", "Shadow", "Offset X", "Horizontal shift of the shadow", suffix="px", lo=-999, hi=999),
    F("shadowOffsetY", "Appearance", "Shadow", "Offset Y", "Vertical shift of the shadow", suffix="px", lo=-999, hi=999),
    F("shadowColor", "Appearance", "Shadow", "Color", "#RRGGBBAA, alpha allowed", placeholder="#00000077"),
    F("shadowInactiveColor", "Appearance", "Shadow", "Inactive color", "Shadow of unfocused windows. Empty uses the color above", placeholder="same as color"),
    F("shadowDrawBehindWindow", "Appearance", "Shadow", "", "Also draw the shadow under the window itself, for see-through windows", label_text="Draw behind the window too"),
    F("shadowUnderTiled", "Appearance", "Shadow", "", "Every tiled window's shadow is drawn below all tiled windows, so it falls only on the gaps and the wallpaper, not on the neighbouring windows (niri lets the focused window's shadow fall on them). Floating windows still cast onto tiled ones", label_text="Shadows stay under tiled windows"),
    F("insertHintEnabled", "Appearance", "Insert hint", "", "Shows where a dragged window will land", label_text="Show the insert hint"),
    F("insertHintUseAccent", "Appearance", "Insert hint", "", "The color follows the accent color chosen in System Settings, keeping the transparency set below. A gradient below still wins", label_text="Use the Plasma accent color"),
    F("insertHintColor", "Appearance", "Insert hint", "Color", "#RRGGBBAA, alpha allowed", placeholder="#7fc8ff80"),
    F("insertHintGradient", "Appearance", "Insert hint", "Gradient", "Overrides the color. Format: from=COLOR to=COLOR [angle=DEG]", placeholder="from=#80c8ff to=#bbddff angle=45"),
    F("backgroundColor", "Appearance", "Background", "Desktop color", "Paints the desktop in one color instead of the wallpaper. Empty keeps the wallpaper", placeholder="wallpaper"),
    F("fullscreenBackdropColor", "Appearance", "Background", "Behind full screen", "Color shown around a full-screen window that does not fill the screen", placeholder="#000000"),
    F("krunnerBlur", "Appearance", "Focus blur", "", "Blur, desaturate and dim the rest of the screen around KRunner while it is open, fading in and out as it opens and closes. Needs the compiled Klass effects", label_text="KRunner focus blur"),
    F("krunnerBlurPolkit", "Appearance", "Focus blur", "", "Also show the focus blur while a polkit authentication prompt is active", label_text="Also around polkit prompts"),
    F("krunnerBlurChildPopups", "Appearance", "Focus blur", "", "Also show the focus blur around transient child windows and popup menus, dropdowns and tooltips", label_text="Also around child popups"),
    F("krunnerBlurRadius", "Appearance", "Focus blur", "Falloff radius", "Distance from the active window where the blur, desaturation and dimming reach full strength", suffix="px", lo=0, hi=2000, step=10),
    F("krunnerBlurSigma", "Appearance", "Focus blur", "Blur strength", "Gaussian blur sigma at full strength; 0 turns blur off while keeping desaturation and dimming", suffix="px", lo=0, hi=16, step=0.1),
    F("krunnerBlurDesaturation", "Appearance", "Focus blur", "Desaturation", "Desaturation at full strength, from 0 (none) to 0.8 (80%)", lo=0, hi=0.8, step=0.05, suffix=""),
    F("krunnerBlurBrightness", "Appearance", "Focus blur", "Brightness drop", "Brightness reduction at full strength, from 0 (none) to 0.5 (50%)", lo=0, hi=0.5, step=0.01, suffix=""),
    F("krunnerBlurTint", "Appearance", "Focus blur", "", "Tint the desaturated areas of the veil with the theme's dominant colour: the more an area is desaturated, the more it takes on the tint", label_text="Tint with theme colour"),

    # Gestures & Overview
    F("gestureBinds", "Gestures & Overview", "Touchpad", "Gesture binds", "Touchpad gesture binds", lines=6, above=True, fixed=True, placeholder="3+SwipeHorizontal=view-scroll"),
    F("touchscreenGestures", "Gestures & Overview", "Touchpad", "", "The gesture binds below also work with three or more fingers on a touchscreen: the view follows the fingers one to one. niri has no such swipes, so this is off by default; touches of three fingers then no longer reach the windows", label_text="Use the gestures on a touchscreen too"),
    F("gestureDiscreteThreshold", "Gestures & Overview", "Touchpad", "Swipe threshold", "How far a swipe has to travel (or a pinch to scale: 100 units are a pinch to 0.7 times the size or out to 1.4 times) before letting go runs the action (about 100 is a deliberate swipe)", suffix="units", lo=1, hi=10000),
    F("gestureScroll", "Gestures & Overview", "Touchpad", "", "Scroll the columns with a three-finger horizontal swipe", label_text="Scroll the columns with a three-finger horizontal swipe"),
    F("gestureScrollInvert", "Gestures & Overview", "Touchpad", "", "Invert the swipe direction", label_text="Natural scrolling"),
    F("gestureScrollStep", "Gestures & Overview", "Touchpad", "Swipe distance", "Distance scrolled by one edge-to-edge swipe", suffix="px", lo=1, hi=99999),
    F("gestureSettleDuration", "Gestures & Overview", "Touchpad", "Settle time", "How long the view keeps following the fingers' momentum after release", suffix="ms", hi=5000),
    F("gestureDesktopSwitch", "Gestures & Overview", "Touchpad", "", "Three-finger swipe up/down changes the virtual desktop", label_text="Switch desktops with a three-finger vertical swipe"),
    F("gestureOverview", "Gestures & Overview", "Touchpad", "", "Four-finger swipe up/down opens and closes the overview. Turn the gestures off to leave them to KWin or to tools such as InputActions", label_text="Open the overview with a four-finger vertical swipe"),
    F("hotCorner", "Gestures & Overview", "Hot corners", "", "Like niri: pushing the pointer into a hot corner of the screen toggles the overview. Off turns every corner off", label_text="Hot corners open the overview"),
    F("hotCornerTopLeft", "Gestures & Overview", "Hot corners", "", "niri's default corner. niri turns it off when other corners are named and top-left is not", label_text="Top-left corner"),
    F("hotCornerTopRight", "Gestures & Overview", "Hot corners", "", "", label_text="Top-right corner"),
    F("hotCornerBottomLeft", "Gestures & Overview", "Hot corners", "", "", label_text="Bottom-left corner"),
    F("hotCornerBottomRight", "Gestures & Overview", "Hot corners", "", "", label_text="Bottom-right corner"),
    F("overviewZoom", "Gestures & Overview", "Overview", "Zoom", "How far the overview zooms out: 0.5 shows every desktop at half size (niri's overview zoom, 0 to 1)", lo=0.0, hi=1.0, step=0.05),
    F("overviewBackdropColor", "Gestures & Overview", "Overview", "Backdrop color", "Color behind the desktops in the overview (niri's backdrop-color)", placeholder="#262626"),
    F("overviewBackdropBlur", "Gestures & Overview", "Overview", "", "Shows this screen's wallpaper, blurred and enlarged to fill the screen, behind the desktops. The backdrop color then tints it when it has an alpha (#RRGGBBAA). The wallpaper is blurred once, at a quarter of the screen size, and kept while the overview is open; the cost is one small texture per screen and one blur each time the overview opens", label_text="Blurred wallpaper behind the desktops (instead of the plain backdrop color)"),
    F("overviewBackdropBlurRadius", "Gestures & Overview", "Overview", "Wallpaper blur radius", "How strong the wallpaper blur is, 0 to 64 (about that many pixels at a quarter of the screen size, so 48 is a strong blur)", suffix="px", hi=64),
    F("overviewDesktopCornerRadius", "Gestures & Overview", "Overview", "Desktop corner radius", "Rounds the corners of each desktop in the overview: its wallpaper and its shadow, and a full-screen window on it. In pixels of the normal view, so it shrinks with the zoom like the windows' corners; 0 keeps them square", suffix="px", hi=256),
    F("overviewWindowIcons", "Gestures & Overview", "Overview", "", "The app's icon at the bottom of every window in the overview", label_text="Show app icons on windows"),
    F("overviewWindowTitles", "Gestures & Overview", "Overview", "Window titles", "The window's title at the bottom of every window in the overview: never, only on the window under the pointer, or on every window", labels=["Never", "On hover", "Always"]),
    F("overviewMinimap", "Gestures & Overview", "Overview", "", "A strip of desktops at the right edge of the overview, shown while a window is dragged or when the pointer reaches the edge. Drop a window on a desktop there to send it to that desktop, or click one to scroll to it", label_text="Show a desktop minimap at the right edge"),
    F("overviewShadowEnabled", "Gestures & Overview", "Desktop shadow", "", "A shadow under every desktop in the overview (niri's workspace-shadow)", label_text="Draw desktop shadows in the overview"),
    F("overviewShadowSoftness", "Gestures & Overview", "Desktop shadow", "Softness", "Blur radius of the shadow", suffix="px", hi=1024),
    F("overviewShadowSpread", "Gestures & Overview", "Desktop shadow", "Spread", "How far the shadow grows past the desktop", suffix="px", lo=-1024, hi=1024),
    F("overviewShadowOffsetX", "Gestures & Overview", "Desktop shadow", "Offset X", "Horizontal shift of the shadow", suffix="px", lo=-999, hi=999),
    F("overviewShadowOffsetY", "Gestures & Overview", "Desktop shadow", "Offset Y", "Vertical shift of the shadow", suffix="px", lo=-999, hi=999),
    F("overviewShadowColor", "Gestures & Overview", "Desktop shadow", "Color", "#RRGGBBAA, alpha allowed", placeholder="#00000050"),
    F("dndEdgeViewScrollTriggerWidth", "Gestures & Overview", "Edge scrolling while dragging", "Side width", "Dragging a window this close to the left or right screen edge scrolls the columns (niri dnd-edge-view-scroll trigger-width)", suffix="px", hi=65535),
    F("dndEdgeViewScrollDelay", "Gestures & Overview", "Edge scrolling while dragging", "Side delay", "How long the pointer must stay in the zone before the columns scroll", suffix="ms", hi=65535),
    F("dndEdgeViewScrollMaxSpeed", "Gestures & Overview", "Edge scrolling while dragging", "Side max speed", "Scroll speed at the very edge", suffix="px/s", hi=1000000),
    F("dndEdgeWorkspaceSwitchTriggerHeight", "Gestures & Overview", "Edge scrolling while dragging", "Top/bottom height", "In the overview, dragging a window this close to the top or bottom edge snaps to the previous or next desktop when one exists (niri dnd-edge-workspace-switch trigger-height)", suffix="px", hi=65535),
    F("dndEdgeWorkspaceSwitchDelay", "Gestures & Overview", "Edge scrolling while dragging", "Top/bottom delay", "How long the pointer must stay at the top or bottom edge before it snaps to the previous or next desktop", suffix="ms", hi=65535),
    F("dndEdgeWorkspaceSwitchMaxSpeed", "Gestures & Overview", "Edge scrolling while dragging", "Top/bottom max speed", "Not used: the overview snaps to the neighbouring desktop with the same animation as wheel scrolling", suffix="px/s", hi=1000000),

    # Window Rules
    F("floatClasses", "Window Rules", "Simple rules", "Always float", "Window classes that are never tiled. One per line, regular expressions are allowed", lines=4, above=True, placeholder="calc\nmpv"),
    F("tileClasses", "Window Rules", "Simple rules", "Always tile", "Window classes that are always tiled, even if Klass would float them. One per line", lines=4, above=True, placeholder="kfind"),
    F("columnWidthRules", "Window Rules", "Simple rules", "Column width", "One class=width per line, like firefox=66.667%", lines=4, above=True, placeholder="firefox=66.667%\norg\\.kde\\.dolphin=800px"),
    F("windowRules", "Window Rules", "JSON rules", "Rules", "Window rules like niri's window-rule", lines=12, above=True),

    # Advanced
    F("tiledKeepBelow", "Advanced", "Stacking order", "Tiled windows", "Sets \"Keep Below\" on tiled windows so floating ones stay on top", radio=True, label_text="Keep below"),
    F("floatingKeepAbove", "Advanced", "Stacking order", "Floating windows", "Sets \"Keep Above\" on floating windows", radio=True, label_text="Keep above"),
    F("noLayering", "Advanced", "Stacking order", "", "Leave the stacking order to KWin", radio=True, label_text="Do not change it"),
    F("rememberColumnWidth", "Advanced", "Window state", "", "When on, an app's column reopens at the width it was closed with, including a column expanded with Meta+F. A window rule's width or maximized setting takes precedence", label_text="Remember column width per app"),
    F("hotkeyOverlaySkipAtStartup", "Advanced", "Hotkey overlay", "", "Like niri's hotkey-overlay skip-at-startup: on, the list of important hotkeys (Meta+Shift+/) shows only once, at Klass's first start; off, it shows every time Klass starts. The overlay's \"Show at startup\" box changes this too", label_text="Do not show the hotkey overlay at startup"),
    F("hotkeyOverlayHideNotBound", "Advanced", "Hotkey overlay", "", "Like niri's hotkey-overlay hide-not-bound: actions without a key are left out of the hotkey overlay instead of showing \"not bound\"", label_text="Hide actions without a key in the hotkey overlay"),
    F("dynamicDesktops", "Advanced", "Desktops", "Dynamic desktops", "Like niri's workspaces: there is always one empty desktop at the bottom, and empty desktops are removed when you leave them. Moving a window or column down from the last desktop opens a new one", label_text="Always keep one empty desktop"),
    F("emptyDesktopAboveFirst", "Advanced", "Desktops", "", "With dynamic desktops: also keep an empty desktop above the first one (niri: empty-workspace-above-first)", label_text="Keep an empty desktop above the first too"),
    F("desktopAutoBackAndForth", "Advanced", "Desktops", "", "Switching to the desktop you are on goes back to the previous one (niri: workspace-auto-back-and-forth)", label_text="Go back when switching to the current desktop"),
    F("namedDesktops", "Advanced", "Desktops", "Named desktops", "Desktops that always exist, at the top, in this order (niri: workspace \"name\"). A JSON list, e.g. [\"web\", \"chat\"]. The niri import fills it", placeholder='["web", "chat"]'),
    F("desktopLayouts", "Advanced", "Desktops", "Layout per desktop", "Layout settings that differ on a desktop", placeholder='{"web": {"gapsInnerHorizontal": 0, "presetWidths": "1/3, 2/3"}}', lines=4),
    F("outputOverrides", "Advanced", "Desktops", "Settings per output", "Settings that differ on a screen", placeholder='{"DP-1": {"layout": {"gapsInnerHorizontal": 4}, "backdropColor": "#101010"}}', lines=4),
    F("desktopBindNames", "Advanced", "Desktops", "Names for shortcuts", "The names the \"Desktop: focus named N\" shortcuts go to, Nth name for N (a JSON list). The niri import fills it", placeholder='["web", "chat"]'),
    F("tiledDesktops", "Advanced", "Desktops", "Tiled desktops", "Regular expression matched against the virtual desktop names. Only matching desktops are tiled", placeholder=".* (all)"),
    F("niriConfigEnabled", "Advanced", "Import niri config", "", "When off, the pasted text is kept but not used", label_text="Use this niri config"),
    F("niriConfig", "Advanced", "Import niri config", "", "Paste your niri config.kdl; Klass applies it on top of the other tabs", lines=14, above=True, placeholder="layout {\n    gaps 16\n}\nbinds {\n    Mod+H { focus-column-left; }\n}"),
    F("themeTabEnabled", "Advanced", "Theme", "", "Show the Theme tab in Klass's settings page", label_text="Enabled theme tab"),
    F("themeTabFirst", "Advanced", "Theme", "", "Place the Theme tab first in the tab bar", label_text="Theme tab first"),
    F("themeDisableScheduleWarning", "Advanced", "Theme", "", "Do not show a warning when manually changing the theme while the schedule is enabled", label_text="Disable manual theme warning"),
]

# One-line hints shown at the top of a group: (tab, group) -> text. Keep them to a line or two, details go in tooltips.
NOTES = {
    ("Window Rules", "Simple rules"): "Window classes can be regular expressions. To find a window's class, run: qdbus6 org.kde.KWin /KWin org.kde.KWin.queryWindowInfo and click the window",
    ("Window Rules", "JSON rules"): "Rules like niri's window-rule: what a window matches, and what it gets.",
    ("Advanced", "Import niri config"): "Klass applies the pasted config on top of the other tabs.",
}

# The Credits page in Advanced. It has no settings, only links; the names and addresses stay as they are.
CREDITS_INTRO = "Thank you to the people and projects that make Klass possible."
CREDITS_SECTIONS = [
    (None, [
        ("Klass", '<a href="https://github.com/NJMRgit">Stoned</a> — <a href="https://ko-fi.com/s7oned">Ko-fi</a> · <a href="https://github.com/NJMRgit/Klass">GitHub</a>'),
    ]),
    ("Based on", [
        ("Kiri", '<a href="https://github.com/SeniorMatt">Senior Matthew</a> — <a href="https://ko-fi.com/seniormatthew">Ko-fi</a> · <a href="https://github.com/SeniorMatt/kiri">GitHub</a>'),
        ("Karousel", '<a href="https://github.com/peterfajdiga">Peter Fajdiga</a> — <a href="https://github.com/peterfajdiga/karousel">GitHub</a>'),
        ("niri", '<a href="https://github.com/YaLTeR">YaLTeR</a> — <a href="https://github.com/YaLTeR/niri">GitHub</a>'),
    ]),
    ("Effects and theme", [
        ("Glass", '<a href="https://github.com/4v3ngR">4v3ngR</a> — <a href="https://github.com/4v3ngR/kwin-effects-glass">GitHub</a>'),
        ("Rounded Corners", '<a href="https://github.com/matinlotfali">Matin Lotfaliei</a> — <a href="https://github.com/matinlotfali/KDE-Rounded-Corners">GitHub</a>'),
        ("Darkly", '<a href="https://github.com/Bali10050">Bali10050</a> — <a href="https://github.com/Bali10050/Darkly">GitHub</a>'),
    ]),
]

# ---------------------------------------------------------------- reading the definition files

def read_config_def():
    """[(name, type, default, choices, section, comment)] in file order"""
    src = open(CONFIG_DEF, encoding="utf-8").read()
    body = src[src.index("const configDef"):]
    entries = []
    for block in re.findall(r"^    \{\n(.*?)^    \},?\n", body, re.M | re.S):
        name = re.search(r'name:\s*"(\w+)",?[ \t]*(?://\s*([^\n]*))?', block)
        typ = re.search(r'type:\s*"(\w+)"', block)
        if not name or not typ:
            continue
        choices = re.search(r"choices:\s*\[(.*?)\]", block, re.S)
        section = re.search(r'section:\s*"([^"]+)"', block)
        default = re.search(r"default:\s*([^\n]*?),?\s*(?://[^\n]*)?\n", block)
        entries.append(dict(
            name=name.group(1), comment=(name.group(2) or "").strip(), type=typ.group(1),
            default=default.group(1) if default else "",
            choices=re.findall(r'"([^"]*)"', choices.group(1)) if choices else None,
            section=section.group(1) if section else None))
    return entries

# kept in the config but not shown on the page: the hotkey overlay's check boxes and titles write
# hotkeyOverlayEntries, while corners, outlines and focus rings are configured by the bundled
# Rounded Corners effect in Appearance (KlassConfig.cpp embeds its panel).
HIDDEN = {
    "hotkeyOverlayEntries",
    "cornerRadius",
    "focusRingEnabled", "focusRingWidth", "focusRingUseAccent", "focusRingActiveColor",
    "focusRingInactiveColor", "focusRingUrgentColor", "focusRingActiveGradient",
    "focusRingInactiveGradient", "focusRingUrgentGradient",
    "borderEnabled", "borderWidth", "borderUseAccent", "borderActiveColor",
    "borderInactiveColor", "borderUrgentColor", "borderActiveGradient",
    "borderInactiveGradient", "borderUrgentGradient",
}
OVERLAY_DEFS = "src/lib/hotkeyOverlay/hotkeyOverlay.ts"

def overlay_defaults():
    """{action name: niri's title} of the hotkey overlay's default list"""
    src = open(OVERLAY_DEFS, encoding="utf-8").read()
    block = src[src.index("const DEFAULTS"):]
    block = block[:block.index("];\n")]
    return dict(re.findall(r'\["([\w-]+)", "([^"]+)"\]', block))

def read_key_bindings():
    """[(name, description)] in file order; numbered ones keep their "{}" """
    src = open(KEYS_DEF, encoding="utf-8").read()
    # "Klass internal: ..." are triggers that the effects send to the script; they have no place on the page
    return [(m.group(1), m.group(2).replace('\\"', '"')) for m in re.finditer(r'name:\s*"([\w{}-]+)",\s*description:\s*"((?:[^"\\]|\\.)*)"', src) if not m.group(2).startswith("Klass internal")] + \
           [(m.group(1), m.group(2).replace('\\"', '"')) for m in re.finditer(r'name:\s*"([\w{}-]+)",\s*defaultModifiers:[^\n]*\n\s*description:\s*"((?:[^"\\]|\\.)*)"', src)]

# ---------------------------------------------------------------- XML helpers

def prop(name, inner):
    return f'<property name="{name}">{inner}</property>'

def sprop(name, text, notr=False):
    return prop(name, f'<string{" notr=\"true\"" if notr else ""}>{escape(text)}</string>')

def tip(t):
    return sprop("toolTip", t) if t else ""

def tab_title(title):
    return title.replace("&", "&&")

def guess_suffix(name):
    if re.search(r"(Delay|Duration|Time|Ms|Millis)$", name):
        return "ms"
    if re.search(r"(Percent|Opacity|Share)$", name):
        return "%"
    if re.search(r"(Width|Height|Gap|Radius|Size|Offset|Spread|Distance|Margin|Step|Thickness|Length|Softness)", name):
        return "px"
    return ""

def humanize(name):
    words = re.sub(r"([a-z0-9])([A-Z])", r"\1 \2", name).split()
    return " ".join([words[0].capitalize()] + [w.lower() for w in words[1:]])

SPIN_WIDTH = 130  # px, every number field has the same width so they line up inside and across groups

def spin(entry, o):
    suffix = o.get("suffix", guess_suffix(entry["name"]))
    sp = (sprop("suffix", " " + suffix) if suffix else "") + prop("minimumSize", "<size><width>%d</width><height>0</height></size>" % SPIN_WIDTH)
    if entry["type"] == "Double":
        return (f'<widget class="QDoubleSpinBox" name="kcfg_{entry["name"]}">{prop("decimals", "<number>2</number>")}{sp}'
                f'{prop("minimum", f"<double>{o.get('lo', 0.0)}</double>")}{prop("maximum", f"<double>{o.get('hi', 1000.0)}</double>")}'
                f'{prop("singleStep", f"<double>{o.get('step', 0.1)}</double>")}')
    special = ""
    if "special" in o:
        special = sprop("specialValueText", o["special"])
    return (f'<widget class="QSpinBox" name="kcfg_{entry["name"]}">{sp}{special}'
            f'{prop("minimum", f"<number>{o.get('lo', 0)}</number>")}{prop("maximum", f"<number>{o.get('hi', 9999)}</number>")}')

def field_widget(entry, o, tooltip):
    """XML of the widget for a key, by its type; the closing tag is added here"""
    name, typ = entry["name"], entry["type"]
    t = tip(tooltip)
    if typ == "Bool":
        cls = "QRadioButton" if o.get("radio") else "QCheckBox"
        text = o.get("label_text") or humanize(name)
        return f'<widget class="{cls}" name="kcfg_{name}">{sprop("text", text)}{t}</widget>'
    if typ in ("UInt", "Int", "Double"):
        w = spin(entry, o)
        return w + t + "</widget>"
    if typ == "Enum":
        labels = o.get("labels") or [humanize(c) if c.islower() else c for c in entry["choices"]]
        labels = [l[:1].upper() + l[1:] for l in labels]
        its = "".join(f'<item>{sprop("text", l)}</item>' for l in labels)
        return f'<widget class="QComboBox" name="kcfg_{name}">{t}{its}</widget>'
    if o.get("color"):
        return f'<widget class="KColorButton" name="kcfg_{name}">{t}</widget>'
    if o.get("lines"):
        px = 17 * o["lines"] + 14
        mono = prop("font", "<font><family>Monospace</family></font>")
        ph = sprop("placeholderText", o["placeholder"]) if o.get("placeholder") else ""
        return (f'<widget class="QPlainTextEdit" name="kcfg_{name}">{prop("tabChangesFocus", "<bool>true</bool>")}'
                f'{prop("lineWrapMode", "<enum>QPlainTextEdit::NoWrap</enum>")}{mono}{t}{ph}'
                f'{prop("minimumSize", f"<size><width>0</width><height>{px}</height></size>")}'
                + (prop("maximumSize", f"<size><width>16777215</width><height>{px}</height></size>") if o["lines"] <= 6 or o.get("fixed") else "") + '</widget>')
    ph = sprop("placeholderText", o["placeholder"]) if o.get("placeholder") else ""
    width = ""
    if re.search(r"Color$", name):  # a colour is a few characters: no full-width box (gradients are longer and keep it)
        width = prop("maximumSize", "<size><width>260</width><height>16777215</height></size>")
    return f'<widget class="QLineEdit" name="kcfg_{name}">{t}{ph}{prop("clearButtonEnabled", "<bool>true</bool>")}{width}</widget>'

# one row of a form: (label, widget xml, tooltip, above)
def group_xml(title, rows):
    out = ['<item><widget class="QGroupBox">', sprop("title", title), '<layout class="QFormLayout">',
           prop("fieldGrowthPolicy", "<enum>QFormLayout::ExpandingFieldsGrow</enum>"),
           prop("labelAlignment", "<set>Qt::AlignRight|Qt::AlignTrailing|Qt::AlignVCenter</set>"),
           prop("verticalSpacing", "<number>6</number>")]
    r = 0
    labelled = any(label for label, _, _, _ in rows if label is not None)  # a group of bare check boxes has no label column
    for label, widget, tooltip, above in rows:
        if label is None:  # a note
            out.append(f'<item row="{r}" column="0" colspan="2"><widget class="QLabel">{sprop("text", widget)}{prop("wordWrap", "<bool>true</bool>")}'
                       '</widget></item>')
            r += 1
            continue
        lab = (f'<widget class="QLabel">{sprop("text", label)}{tip(tooltip)}'
               f'{prop("alignment", "<set>Qt::AlignRight|Qt::AlignTrailing|Qt::AlignVCenter</set>")}'
               f'{prop("minimumSize", "<size><width>%d</width><height>0</height></size>" % LABEL_WIDTH)}</widget>') if label else None
        if lab and EFFECT_ONLY_MARK in widget:
            lab = mark(lab)
        if above:
            if lab:
                lab = lab.replace("</widget>", prop("alignment", "<set>Qt::AlignLeading|Qt::AlignLeft|Qt::AlignVCenter</set>") + "</widget>")
                out.append(f'<item row="{r}" column="0" colspan="2">{lab}</item>')
                r += 1
            out.append(f'<item row="{r}" column="0" colspan="2">{widget}</item>')
        elif lab:
            out.append(f'<item row="{r}" column="0">{lab}</item>')
            out.append(f'<item row="{r}" column="1">{widget}</item>')
        elif labelled:
            out.append(f'<item row="{r}" column="1">{widget}</item>')
        else:
            out.append(f'<item row="{r}" column="0" colspan="2">{widget}</item>')
        r += 1
    out.append('</layout></widget></item>')
    return "".join(out)

def scroll_page(name, title, groups_xml):
    return (f'<widget class="QWidget" name="tab_{name}"><attribute name="title"><string>{escape(tab_title(title))}</string></attribute>'
            f'<layout class="QVBoxLayout">{prop("margin", "<number>0</number>")}<item><widget class="QScrollArea" name="scroll_{name}">'
            f'{prop("frameShape", "<enum>QFrame::NoFrame</enum>")}{prop("widgetResizable", "<bool>true</bool>")}'
            f'<widget class="QWidget" name="scrollContents_{name}"><layout class="QVBoxLayout">'
            + "".join(groups_xml) +
            f'<item><spacer name="spacer_{name}"><property name="orientation"><enum>Qt::Vertical</enum></property>'
            '<property name="sizeHint" stdset="0"><size><width>20</width><height>20</height></size></property></spacer></item>'
            '</layout></widget></widget></item></layout></widget>')

# ---------------------------------------------------------------- settings tabs

def place_by_name(name):
    for pattern, tab in AUTO_TABS:
        if re.search(pattern, name):
            return tab
    return "Advanced"

def build_settings():
    entries = {e["name"]: e for e in read_config_def()}
    layout = {t: {} for t in TABS}  # tab -> group -> rows
    used, auto, unknown = set(), [], []

    def add(tab, group, entry, o, label, tooltip):
        if tab not in layout:
            layout[tab] = {}
        w = field_widget(entry, o, tooltip)
        if entry["name"] in EFFECT_ONLY:
            w = mark(w)
        layout[tab].setdefault(group, []).append((label, w, tooltip, o.get("above", False)))

    for key, tab, group, label, tooltip, o in FIELDS:
        if key not in entries:
            unknown.append(key)
            continue
        used.add(key)
        add(tab, group, entries[key], o, label, tooltip)
    for e in entries.values():
        if e["name"] in used or e["name"] in HIDDEN or e["name"].startswith("key1_") or e["name"].startswith("key2_"):
            continue
        if e["section"]:
            tab, _, group = e["section"].partition("/")
            group = group or "More"
        else:
            tab, group = place_by_name(e["name"]), "More"
        o = {}
        add(tab, group, e, o, humanize(e["name"]) if e["type"] != "Bool" else "", e["comment"])
        auto.append(f'{e["name"]} -> {tab}/{group}')
    return layout, auto, unknown

def credits_group_xml():
    out = ['<item><widget class="QGroupBox" name="group_Credits">', sprop("title", "Credits"),
           '<layout class="QVBoxLayout" name="layout_Credits">',
           '<item><widget class="QLabel" name="label_CreditsIntro">' + sprop("text", CREDITS_INTRO) + '</widget></item>',
           '<item><layout class="QGridLayout" name="grid_Credits">'
           '<property name="horizontalSpacing"><number>18</number></property>'
           '<property name="verticalSpacing"><number>8</number></property>']
    row = 0
    for index, (section, entries) in enumerate(CREDITS_SECTIONS):
        if index:
            out.append(f'<item row="{row}" column="0" colspan="2"><widget class="QFrame" name="line_Credits{index}">'
                       '<property name="frameShape"><enum>QFrame::HLine</enum></property>'
                       '<property name="frameShadow"><enum>QFrame::Sunken</enum></property></widget></item>')
            row += 1
        if section:
            out.append(f'<item row="{row}" column="0" colspan="2"><widget class="QLabel">'
                       + sprop("text", f"<b>{section}</b>")
                       + '<property name="textFormat"><enum>Qt::RichText</enum></property></widget></item>')
            row += 1
        for name, links in entries:
            label = ('<widget class="QLabel">' + sprop("text", f"<b>{name}</b>", notr=True)
                     + '<property name="textFormat"><enum>Qt::RichText</enum></property>'
                     + prop("minimumSize", "<size><width>130</width><height>0</height></size>")
                     + '<property name="alignment"><set>Qt::AlignLeading|Qt::AlignLeft|Qt::AlignVCenter</set></property></widget>')
            link = ('<widget class="QLabel">' + sprop("text", links, notr=True)
                    + '<property name="textFormat"><enum>Qt::RichText</enum></property>'
                    + '<property name="openExternalLinks"><bool>true</bool></property>'
                    + '<property name="alignment"><set>Qt::AlignLeading|Qt::AlignLeft|Qt::AlignVCenter</set></property>'
                    + '<property name="sizePolicy"><sizepolicy hsizetype="Expanding" vsizetype="Preferred"><horstretch>0</horstretch><verstretch>0</verstretch></sizepolicy></property></widget>')
            out.append(f'<item row="{row}" column="0">{label}</item>')
            out.append(f'<item row="{row}" column="1">{link}</item>')
            row += 1
    out.append('</layout></item></layout></widget></item>')
    return "".join(out)

def settings_page(tab, groups):
    name = re.sub(r"\W+", "", tab)
    groups_xml = [group_xml(g, ([(None, NOTES[(tab, g)], "", False)] if (tab, g) in NOTES else []) + rows) for g, rows in groups.items()]
    if tab == "Advanced":
        groups_xml.append(credits_group_xml())
    return scroll_page(name, tab, groups_xml)

# ---------------------------------------------------------------- shortcuts tab

def keyfield(row, col, key):
    return (f'<item row="{row}" column="{col}"><widget class="KKeySequenceWidget" name="kcfg_key{col}_{key}">\n'
            '<property name="multiKeyShortcutsAllowed"><bool>false</bool></property>\n'
            '<property name="checkForConflictsAgainst"><set>KKeySequenceWidget::None</set></property>\n'
            '<property name="kcfg_property"><cstring>keySequence</cstring></property>\n'
            '<property name="kcfg_propertyNotify"><cstring>2keySequenceChanged(QKeySequence)</cstring></property>\n'
            '</widget></item>')

def ordinal(i):
    return f"{i}" + ("th" if 10 <= i % 100 <= 20 else {1: "st", 2: "nd", 3: "rd"}.get(i % 10, "th"))

SHORTER = [  # long names wrap to two lines and crowd the page: (pattern, replacement); the full name stays as the tooltip
    (r"Previous-used window of the same app on this (desktop|screen)", r"Last used of same app, this \1"),
    (r"Previous-used window on this (desktop|screen)", r"Last used, this \1"),
    (r"Previous-used window of the same app", "Last used of same app"),
    (r"Previous-used window", "Last used window"),
    (r", keep the focus in place", ", keep focus"),
    (r", stay on this one", ", stay here"),
    (r"Switch between floating and tiled", "Floating or tiled"),
    (r"Move this and later columns to", "Move this and later to"),
    (r"Decrease to fit visible columns", "Fit visible: decrease"),
    (r"Increase to fit visible columns", "Fit visible: increase"),
    (r"Squeeze (left|right) column onto screen", r"Squeeze \1 column"),
    (r"Gather all columns on this screen", "Gather all columns here"),
]

def shorten(label):
    for pattern, replacement in SHORTER:
        label = re.sub(pattern, replacement, label)
    return label

def shortcut_rows():
    """{group: [(label, config key)]}, sorted like System Settings sorts them"""
    groups = {}
    for name, desc in read_key_bindings():
        group, sep, label = desc.partition(": ")
        if not sep:
            group, label = "Other", desc
        label = label[:1].upper() + label[1:]
        label = label.replace("{}th", "{}")  # the ordinal is made per number below ("1th" is not English)
        if "{}" in name:
            for i in range(1, NUMBERED_SHORTCUTS + 1):
                groups.setdefault(group, []).append((label.replace("{}", ordinal(i) if "{}th" in desc else str(i)), name.replace("{}", str(i)).replace("-", "_"), label.replace("{}", "{") , i, name.replace("{}", "").replace("-", "_")))
        else:
            groups.setdefault(group, []).append((label, name.replace("-", "_"), label, 0, ""))
    result = {}
    for group, rows in groups.items():
        rows.sort(key=lambda r: (r[2].lower(), r[3]))
        # the last field: the family of a numbered action ("window_height_set_"); the page no longer folds it
        result[group] = [(label, key, family) for label, key, _, _, family in rows]
    order = [g for g in SHORTCUT_GROUPS if g in result] + sorted(g for g in result if g not in SHORTCUT_GROUPS and g != "Other") + \
            (["Other"] if "Other" in result else [])
    return {g: result[g] for g in order}

def overlay_cell(row, key, label, defaults):
    """a check box: shown in the hotkey overlay; KlassConfig.cpp keeps hotkeyOverlayEntries in step"""
    action = key.replace("_", "-")
    default = action in defaults
    return (f'<item row="{row}" column="5"><widget class="QCheckBox" name="overlayShow_{key}"><property name="overlayDefault" stdset="0"><bool>{str(default).lower()}</bool></property>'
            f'{tip("Show in the hotkey overlay (Meta+Shift+/)")}</widget></item>')

def shortcuts_page():
    groups = shortcut_rows()
    defaults = overlay_defaults()
    names = "".join(f'<item><property name="text"><string>{escape(g)}</string></property></item>' for g in groups)
    pages = []
    for index, (group, rows) in enumerate(groups.items()):
        cells = [f'<item row="0" column="1"><widget class="QLabel"><property name="text"><string>Shortcut</string></property></widget></item>',
                 f'<item row="0" column="2"><widget class="QLabel"><property name="text"><string>Alternate</string></property></widget></item>']
        cells.append('<item row="0" column="5"><widget class="QLabel">' + sprop("text", "Overlay") + tip("Show in the hotkey overlay (Meta+Shift+/)") + '</widget></item>')
        r = 0
        for index_in_group, (label, key, family) in enumerate(rows):
            r += 1
            label, paren, hint = label.partition(" (")  # "(niri's move-workspace-to-index)" is a tooltip, not part of the label
            full = label
            label = shorten(label)
            if label != full:
                hint = full + (" (" + hint if paren else ")")
                paren = " ("
            cells.append(f'<item row="{r}" column="0"><widget class="QLabel"><property name="text"><string>{escape(label)}</string></property>'
                         + prop("wordWrap", "<bool>true</bool>") + prop("minimumSize", "<size><width>80</width><height>0</height></size>")
                         + '<property name="sizePolicy"><sizepolicy hsizetype="Ignored" vsizetype="Preferred"><horstretch>0</horstretch><verstretch>0</verstretch></sizepolicy></property>'
                         + (tip(hint.rstrip(")")) if paren else "")
                         + '</widget></item>')
            cells += [keyfield(r, 1, key), keyfield(r, 2, key), overlay_cell(r, key, label, defaults)]
        pages.append(
            f'<widget class="QWidget" name="page_shortcuts_{index}"><layout class="QVBoxLayout">{prop("margin", "<number>0</number>")}'
            f'<item><widget class="QScrollArea" name="scroll_shortcuts_{index}">{prop("frameShape", "<enum>QFrame::NoFrame</enum>")}{prop("widgetResizable", "<bool>true</bool>")}'
            f'<widget class="QWidget" name="scrollContents_shortcuts_{index}"><layout class="QVBoxLayout"><item><layout class="QGridLayout" name="grid_shortcuts_{index}">{prop("verticalSpacing", "<number>2</number>")}\n' + "\n".join(cells) + '\n</layout></item>'
            '<item><spacer name="spacer_shortcuts_%d"><property name="orientation"><enum>Qt::Vertical</enum></property>'
            '<property name="sizeHint" stdset="0"><size><width>20</width><height>20</height></size></property></spacer></item>'
            '</layout></widget></widget></item></layout></widget>' % index)
    return ('<widget class="QWidget" name="tab_Shortcuts"><attribute name="title"><string>Shortcuts</string></attribute><layout class="QVBoxLayout">'
            '<item><widget class="QPlainTextEdit" name="kcfg_hotkeyOverlayEntries"><property name="visible"><bool>false</bool></property></widget></item>'
            '<item><widget class="QLabel" name="label_shortcutsRule">' +
            sprop("text", "Keys set here override Shortcuts > Klass in System Settings. An empty row uses the keys System Settings has for it (shown in grey).") +
            '<property name="wordWrap"><bool>true</bool></property></widget></item>'
            '<item><widget class="QLineEdit" name="edit_shortcutSearch">' + sprop("placeholderText", "Search shortcuts by name or key") +
            '<property name="clearButtonEnabled"><bool>true</bool></property></widget></item>'
            '<item><layout class="QHBoxLayout"><item><widget class="QListWidget" name="list_shortcutGroups">'
            '<property name="maximumSize"><size><width>120</width><height>16777215</height></size></property>' + names +
            '</widget></item><item><widget class="QStackedWidget" name="stack_shortcuts">' + "".join(pages) +
            '</widget></item></layout></item></layout></widget>')

# ---------------------------------------------------------------- the document

def main():
    out_path = sys.argv[1] if len(sys.argv) > 1 else PATH
    layout, auto, unknown = build_settings()
    pages = []
    for tab in TABS:
        if tab == "Shortcuts":
            pages.append(shortcuts_page())
        elif layout.get(tab):
            pages.append(settings_page(tab, layout[tab]))
    for tab in layout:
        if tab not in TABS and layout[tab]:
            pages.append(settings_page(tab, layout[tab]))  # a section field named a tab that does not exist yet
    doc = ('<?xml version="1.0" encoding="UTF-8"?>\n<ui version="4.0">\n<class>KWin::KarouselConfigForm</class>\n'
           '<widget class="QWidget" name="KWin::KarouselConfigForm"><property name="windowTitle"><string>Klass</string></property>'
           '<layout class="QVBoxLayout" name="layout_main"><item><widget class="QTabWidget" name="tabContainer">'
           + "".join(pages) +
           '</widget></item>'
           '</layout></widget>\n'
           '<resources/><connections>' + ACCENT_LINKS + '<connection><sender>list_shortcutGroups</sender><signal>currentRowChanged(int)</signal>'
           '<receiver>stack_shortcuts</receiver><slot>setCurrentIndex(int)</slot></connection></connections></ui>\n')
    open(out_path, "w", encoding="utf-8").write(doc)
    for line in auto:
        print("placed by rule:", line)
    for key in unknown:
        print("FIELDS row for a key that is not in definition.ts:", key)

main()
