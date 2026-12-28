// niri's touchpad gestures, in the format of GestureBinds.ts
const defaultGestureBinds = [
    "3+SwipeHorizontal=view-scroll",
    "3+SwipeVertical=desktop-switch",
    "4+SwipeVertical=overview",
].join("\n");

const defaultWindowRules = `[
    {
        "class": "(org\\\\.kde\\\\.)?plasmashell",
        "tile": false
    },
    {
        "class": "(org\\\\.kde\\\\.)?polkit-kde-authentication-agent-1",
        "tile": false
    },
    {
        "class": "(org\\\\.kde\\\\.)?kded6",
        "tile": false
    },
    {
        "class": "(org\\\\.kde\\\\.)?kcalc",
        "tile": false
    },
    {
        "class": "(org\\\\.kde\\\\.)?kfind",
        "tile": true
    },
    {
        "class": "(org\\\\.kde\\\\.)?kruler",
        "tile": false
    },
    {
        "class": "(org\\\\.kde\\\\.)?krunner",
        "tile": false
    },
    {
        "class": "(org\\\\.kde\\\\.)?spectacle",
        "tile": false
    },
    {
        "class": "wl-copy|wl-paste",
        "caption": "wl-clipboard",
        "tile": false
    },
    {
        "class": "steam",
        "caption": "Steam Big Picture Mode",
        "tile": false
    },
    {
        "class": "zoom",
        "caption": "Zoom Cloud Meetings|zoom|zoom <2>",
        "tile": false
    },
    {
        "class": "(org\\\\.mozilla\\\\.)?(firefox|firefox-esr|librewolf|zen|floorp|waterfox)",
        "caption": "Picture-in-Picture",
        "tile": false
    },
    {
        "class": "(org\\\\.chromium\\\\.Chromium|com\\\\.google\\\\.Chrome|com\\\\.brave\\\\.Browser|chromium|chromium-browser|[Gg]oogle-chrome|brave-browser|vivaldi-stable|microsoft-edge|opera)",
        "caption": "Picture in picture",
        "tile": false
    },
    {
        "class": "jetbrains-.*",
        "caption": "splash",
        "tile": false
    },
    {
        "class": "jetbrains-.*",
        "caption": "Unstash Changes|Paths Affected by stash@.*",
        "tile": true
    }
]`;

// Where a key goes in the settings page is decided by tools/gen_config_ui.py (see the comment at its top). A new key
// needs nothing here, but may say  section: "Appearance/Shadow"  (tab/group) to choose its place; a "// comment" after its
// name becomes its tooltip.
const configDef = [
    {
        name: "gapsOuterTop",
        type: "UInt",
        default: 16,
    },
    {
        name: "gapsOuterBottom",
        type: "UInt",
        default: 16,
    },
    {
        name: "gapsOuterLeft",
        type: "UInt",
        default: 16,
    },
    {
        name: "gapsOuterRight",
        type: "UInt",
        default: 16,
    },
    {
        name: "gapsInnerHorizontal",
        type: "UInt",
        default: 16,
    },
    {
        name: "gapsInnerVertical",
        type: "UInt",
        default: 16,
    },
    {
        name: "manualScrollStep",
        type: "UInt",
        default: 200,
    },
    {
        name: "presetWidths",
        type: "String",
        default: "33.333%, 50%, 66.667%",
    },
    {
        name: "columnWidthStep",
        type: "UInt",
        default: 10,
    },
    {
        name: "windowHeightStep",
        type: "UInt",
        default: 10,
    },
    {
        name: "verticalResizeStep",
        type: "UInt",
        default: 32,
    },
    {
        name: "offScreenOpacity",
        type: "UInt",
        default: 100,
    },
    {
        name: "untileOnDrag",
        type: "Bool",
        default: true,
    },
    {
        name: "dropToTile",
        type: "Bool",
        default: true,
    },
    {
        name: "focusFollowsMouse", // needs KWin's focus policy on "Click to focus" (install.sh sets it)
        type: "Bool",
        default: false, // off like niri
    },
    {
        name: "focusFollowsMouseModifier", // "off": always; else focus and edge scrolling only while this key is held
        type: "Enum",
        default: "off",
        choices: ["off", "Meta", "Alt", "Ctrl", "Shift"],
    },
    {
        name: "focusFollowsMouseMaxScroll", // niri's max-scroll-amount, percent of the screen width; 100 = no limit
        type: "UInt",
        default: 100,
    },
    {
        name: "focusFollowsMouseShortcutDelay", // keep the focus on a window a Klass keyboard shortcut manipulated for this long
        type: "UInt",
        default: 450,
    },
    {
        name: "followMinVisiblePercent", // not in niri: pointer focus leaves the view alone when this much of the window is visible; 0 = always scroll
        type: "UInt",
        default: 0,
    },
    {
        name: "edgeScroll", // not in niri: the pointer pushed against the left or right screen edge focuses the neighbouring column
        type: "Bool",
        default: false,
    },
    {
        name: "edgeScrollInner", // also at an edge another output continues past (the pointer steps on the screen it is on)
        type: "Bool",
        default: false,
    },
    {
        name: "edgeScrollDelay", // ms the pointer rests at the edge before the first step
        type: "UInt",
        default: 250,
    },
    {
        name: "edgeScrollRepeat", // ms between the further steps while it stays there
        type: "UInt",
        default: 450,
    },
    {
        name: "cursorFollowsFocus",
        type: "Bool",
        default: false,
    },
    {
        name: "hotCorner",
        type: "Bool",
        default: true,
    },
    {
        name: "hotCornerTopLeft",
        type: "Bool",
        default: true,
    },
    {
        name: "hotCornerTopRight",
        type: "Bool",
        default: false,
    },
    {
        name: "hotCornerBottomLeft",
        type: "Bool",
        default: false,
    },
    {
        name: "hotCornerBottomRight",
        type: "Bool",
        default: false,
    },
    {
        name: "overviewZoom",
        type: "Double",
        default: 0.5,
    },
    {
        name: "overviewBackdropColor",
        type: "String",
        default: "#262626",
    },
    {
        name: "overviewBackdropBlur",
        type: "Bool",
        default: false,
    },
    {
        name: "overviewBackdropBlurRadius",
        type: "UInt",
        default: 48,
    },
    {
        name: "overviewDesktopCornerRadius",
        type: "UInt",
        default: 0,
    },
    {
        name: "overviewWindowIcons",
        type: "Bool",
        default: false,
    },
    {
        name: "overviewWindowTitles",
        type: "Enum",
        default: "off",
        choices: ["off", "hover", "always"],
    },
    {
        name: "overviewMinimap",
        type: "Bool",
        default: false,
    },
    {
        name: "overviewShadowEnabled",
        type: "Bool",
        default: true,
    },
    {
        name: "overviewShadowOffsetX",
        type: "Double",
        default: 0,
    },
    {
        name: "overviewShadowOffsetY",
        type: "Double",
        default: 10,
    },
    {
        name: "overviewShadowSoftness",
        type: "Double",
        default: 40,
    },
    {
        name: "overviewShadowSpread",
        type: "Double",
        default: 10,
    },
    {
        name: "overviewShadowColor",
        type: "String",
        default: "#00000050",
    },
    {
        name: "dndEdgeViewScrollTriggerWidth",
        type: "Double",
        default: 30,
    },
    {
        name: "dndEdgeViewScrollDelay",
        type: "UInt",
        default: 100,
    },
    {
        name: "dndEdgeViewScrollMaxSpeed",
        type: "Double",
        default: 1500,
    },
    {
        name: "dndEdgeWorkspaceSwitchTriggerHeight",
        type: "Double",
        default: 50,
    },
    {
        name: "dndEdgeWorkspaceSwitchDelay",
        type: "UInt",
        default: 450,
    },
    {
        name: "dndEdgeWorkspaceSwitchMaxSpeed",
        type: "Double",
        default: 1500,
    },
    {
        name: "tabbedColumnsByDefault",
        type: "Bool",
        default: false,
    },
    {
        name: "tabIndicatorEnabled",
        type: "Bool",
        default: true,
    },
    {
        // the compiled effect reads it (kwinrc [Script-klass]): the mouse wheel over a tab indicator switches tabs
        name: "tabIndicatorWheelSwitches",
        type: "Bool",
        default: false,
    },
    {
        // "tabs": a tab bar with the icon and title of every window on top of the column, instead of the thin strip;
        // "attached": the same bar as part of the window's frame, like a browser's tabs
        name: "tabIndicatorStyle",
        type: "Enum",
        default: "indicator",
        choices: ["indicator", "tabs", "attached"],
    },
    {
        name: "tabIndicatorBarHeight",
        type: "UInt",
        default: 28,
    },
    {
        // the tab bar's side of the column; on the left the titles read upwards
        name: "tabIndicatorBarPosition",
        type: "Enum",
        default: "top",
        choices: ["top", "left"],
    },
    {
        // the colour scheme group the attached bar and the titles take: Window, or Header (KDE apps' toolbars)
        name: "tabIndicatorBarColors",
        type: "Enum",
        default: "window",
        choices: ["window", "header"],
    },
    {
        name: "tabIndicatorWidth",
        type: "UInt",
        default: 4,
    },
    {
        name: "tabIndicatorGap",
        type: "Int",
        default: 5,
    },
    {
        name: "tabIndicatorLength",
        type: "Double",
        default: 0.5,
    },
    {
        name: "tabIndicatorPosition",
        type: "Enum",
        default: "left",
        choices: ["left", "right", "top", "bottom"],
    },
    {
        name: "tabIndicatorHideWhenSingleTab",
        type: "Bool",
        default: false,
    },
    {
        name: "tabIndicatorPlaceWithinColumn",
        type: "Bool",
        default: false,
    },
    {
        name: "tabIndicatorGapsBetweenTabs",
        type: "UInt",
        default: 0,
    },
    {
        name: "tabIndicatorCornerRadius",
        type: "UInt",
        default: 0,
    },
    {
        name: "tabIndicatorActiveColor",
        type: "String",
        default: "",
    },
    {
        name: "tabIndicatorInactiveColor",
        type: "String",
        default: "",
    },
    {
        // the tab bar's titles; empty: Plasma's text colours
        name: "tabIndicatorTitleActiveColor",
        type: "String",
        default: "",
    },
    {
        name: "tabIndicatorTitleInactiveColor",
        type: "String",
        default: "",
    },
    {
        name: "tabIndicatorUrgentColor",
        type: "String",
        default: "",
    },
    {
        name: "tabIndicatorActiveGradient",
        type: "String",
        default: "",
    },
    {
        name: "tabIndicatorInactiveGradient",
        type: "String",
        default: "",
    },
    {
        name: "tabIndicatorUrgentGradient",
        type: "String",
        default: "",
    },
    {
        name: "resizeNeighborColumn",
        type: "Bool",
        default: false,
    },
    {
        name: "reMaximize",
        type: "Bool",
        default: false,
    },
    {
        name: "tileMaximized",
        type: "Bool",
        default: true,
    },
    {
        name: "tileFullScreen",
        type: "Bool",
        default: true,
    },
    {
        name: "hideTitlebars",
        type: "Bool",
        default: true,
    },
    {
        name: "tiledState",
        type: "Bool",
        default: true,
    },
    {
        name: "skipSwitcher",
        type: "Bool",
        default: false,
    },
    {
        name: "scrollingLazy",
        type: "Bool",
        default: true,
    },
    {
        name: "scrollingCentered",
        type: "Bool",
        default: false,
    },
    {
        name: "scrollingGrouped",
        type: "Bool",
        default: false,
    },
    {
        name: "scrollingOnOverflow",
        type: "Bool",
        default: false,
    },
    {
        name: "centerGridWhenFits",
        type: "Bool",
        default: false,
    },
    {
        name: "alwaysCenterSingleColumn",
        type: "Bool",
        default: false,
    },
    {
        name: "maximizeSingleColumn", // a lone column fills the tiling area, unless its width was set by hand
        type: "Bool",
        default: false,
    },
    {
        name: "defaultColumnWidth",
        type: "String",
        default: "50%",
    },
    {
        name: "presetHeights",
        type: "String",
        default: "33.333%, 50%, 66.667%",
    },
    {
        name: "columnWidthSet",
        type: "String",
        default: "",
    },
    {
        name: "windowHeightSet",
        type: "String",
        default: "",
    },
    {
        // the compiled effect reads it (kwinrc [Script-klass]): niri's Mod+middle-button drag that scrolls the view; off
        // gives Mod+middle click back to Plasma's window actions
        name: "middleDragScroll",
        type: "Bool",
        default: true,
    },
    {
        // the compiled effect reads it (kwinrc [Script-klass]): the gestureBinds with three or more fingers also work on a
        // touchscreen. Off by default: niri has no such swipes, and a touch that lands with three fingers is the app's
        name: "touchscreenGestures",
        type: "Bool",
        default: false,
    },
    {
        // the wheel and mouse button binds of the compiled effect, one per line (";" works too, older configs have it):
        // "Meta+WheelScrollDown=desktop-next@150", each "<modifiers>+<trigger>=<Klass action>[@<cooldown ms>]" like
        // niri's binds (the default is niri's default wheel binds); a mouse button among the modifiers of a wheel trigger,
        // "MouseBack+WheelScrollDown=focus-right", is held as the modifier (the effect's PointerChordFilter)
        name: "pointerBinds",
        type: "String",
        default: [
            "Meta+WheelScrollDown=desktop-next@150",
            "Meta+WheelScrollUp=desktop-previous@150",
            "Meta+Ctrl+WheelScrollDown=column-move-to-next-desktop@150",
            "Meta+Ctrl+WheelScrollUp=column-move-to-previous-desktop@150",
            "Meta+WheelScrollRight=focus-right",
            "Meta+WheelScrollLeft=focus-left",
            "Meta+Ctrl+WheelScrollRight=column-move-right",
            "Meta+Ctrl+WheelScrollLeft=column-move-left",
            "Meta+Shift+WheelScrollDown=focus-right",
            "Meta+Shift+WheelScrollUp=focus-left",
            "Meta+Ctrl+Shift+WheelScrollDown=column-move-right",
            "Meta+Ctrl+Shift+WheelScrollUp=column-move-left",
        ].join("\n"),
    },
    {
        // touchpad gesture binds, one per line: "<modifiers>+<fingers>+<trigger>=<action>[@<step>]", see GestureBinds.ts.
        // The default is niri's own gestures. gestureScroll, gestureDesktopSwitch and gestureOverview off drop the
        // matching default line
        name: "gestureBinds",
        type: "String",
        default: defaultGestureBinds,
    },
    {
        // a discrete gesture action fires after this much finger travel (libinput units)
        name: "gestureDiscreteThreshold",
        type: "UInt",
        default: 100,
    },
    {
        name: "gestureScroll",
        type: "Bool",
        default: true,
    },
    {
        name: "gestureScrollInvert",
        type: "Bool",
        default: false,
    },
    {
        name: "gestureScrollStep",
        type: "UInt",
        default: 1920,
    },
    {
        name: "gestureSettleDuration",
        type: "UInt",
        default: 250,
    },
    {
        name: "gestureDesktopSwitch",
        type: "Bool",
        default: true,
    },
    {
        name: "gestureOverview",
        type: "Bool",
        default: true,
    },
    {
        name: "closeRelayoutDelay",
        type: "UInt",
        default: 0,
    },
    // niri's `animations` block. Every animation is one text: "off", "spring <damping-ratio> <stiffness> <epsilon>",
    // "<linear|ease-out-quad|ease-out-cubic|ease-out-expo> <duration-ms>" or "cubic-bezier <duration-ms> <x1> <y1> <x2>
    // <y2>".
    // The compiled effects read them from kwinrc ([Script-klass]); defaults are niri's.
    // Optional motion extensions (motionEnhancements=false by default) keep these
    // configured springs and only layer gentle distance timing and per-axis arcs.
    {
        name: "animationsOff",
        type: "Bool",
        default: false,
    },
    {
        name: "animationsSlowdown",
        type: "Double",
        default: 1.0,
    },
    {
        name: "motionEnhancements", // keep configured springs, add gentle distance timing and per-axis arcs
        type: "Bool",
        default: false,
    },
    {
        name: "animWindowOpen",
        type: "String",
        default: "ease-out-expo 150",
    },
    {
        name: "animWindowClose",
        type: "String",
        default: "ease-out-quad 150",
    },
    {
        name: "animWindowMovement",
        type: "String",
        default: "spring 1 800 0.0001",
    },
    {
        name: "animWindowResize",
        type: "String",
        default: "spring 1 800 0.0001",
    },
    // layer-shell overlays (GPU Screen Recorder's fullscreen UI and the like): Klass's own animation category, not in niri
    {
        name: "animOverlayOpen",
        type: "String",
        default: "ease-out-expo 150",
    },
    {
        name: "animOverlayClose",
        type: "String",
        default: "ease-out-quad 150",
    },
    {
        name: "animOverlayMovement",
        type: "String",
        default: "spring 1 800 0.0001",
    },
    {
        name: "animOverlayResize",
        type: "String",
        default: "spring 1 800 0.0001",
    },
    {
        name: "overlayFadeOnly", // overlays fade in and out without the open/close scale; off restores the scale
        type: "Bool",
        default: true,
    },
    {
        name: "popupGrowFromPointer", // menus fade in at a small size, then grow from the pointer with a small spring
        type: "Bool",
        default: false,
    },
    {
        name: "animHorizontalViewMovement",
        type: "String",
        default: "spring 1 800 0.0001",
    },
    {
        name: "animWorkspaceSwitch",
        type: "String",
        default: "spring 1 1000 0.0001",
    },
    {
        name: "desktopSwitchSlideWallpaper",
        type: "Bool",
        default: true,
    },
    {
        name: "animOverviewOpenClose",
        type: "String",
        default: "spring 1 800 0.0001",
    },
    {
        name: "tiledKeepBelow",
        type: "Bool",
        default: true,
    },
    {
        name: "floatingKeepAbove",
        type: "Bool",
        default: false,
    },
    {
        name: "noLayering",
        type: "Bool",
        default: false,
    },
    {
        name: "rememberColumnWidth",
        type: "Bool",
        default: false,
    },
    {
        name: "cornerRadius",
        type: "UInt",
        default: 0,
    },
    {
        name: "focusRingEnabled",
        type: "Bool",
        default: true,
    },
    {
        name: "focusRingWidth",
        type: "UInt",
        default: 4,
    },
    {
        name: "focusRingUseAccent",
        type: "Bool",
        default: false,
    },
    {
        name: "focusRingActiveColor",
        type: "String",
        default: "#7fc8ff",
    },
    {
        name: "focusRingInactiveColor",
        type: "String",
        default: "#505050",
    },
    {
        name: "focusRingUrgentColor",
        type: "String",
        default: "#9b0000",
    },
    {
        name: "focusRingActiveGradient",
        type: "String",
        default: "",
    },
    {
        name: "focusRingInactiveGradient",
        type: "String",
        default: "",
    },
    {
        name: "focusRingUrgentGradient",
        type: "String",
        default: "",
    },
    {
        name: "borderEnabled",
        type: "Bool",
        default: false,
    },
    {
        name: "borderWidth",
        type: "UInt",
        default: 4,
    },
    {
        name: "borderUseAccent",
        type: "Bool",
        default: false,
    },
    {
        name: "borderActiveColor",
        type: "String",
        default: "#ffc87f",
    },
    {
        name: "borderInactiveColor",
        type: "String",
        default: "#505050",
    },
    {
        name: "borderUrgentColor",
        type: "String",
        default: "#9b0000",
    },
    {
        name: "borderActiveGradient",
        type: "String",
        default: "",
    },
    {
        name: "borderInactiveGradient",
        type: "String",
        default: "",
    },
    {
        name: "borderUrgentGradient",
        type: "String",
        default: "",
    },
    {
        name: "shadowEnabled",
        type: "Bool",
        default: false,
    },
    {
        name: "shadowOffsetX",
        type: "Int",
        default: 0,
    },
    {
        name: "shadowOffsetY",
        type: "Int",
        default: 5,
    },
    {
        name: "shadowSoftness",
        type: "UInt",
        default: 30,
    },
    {
        name: "shadowSpread",
        type: "Int",
        default: 5,
    },
    {
        name: "shadowDrawBehindWindow",
        type: "Bool",
        default: false,
    },
    {
        name: "shadowUnderTiled",
        type: "Bool",
        default: false,
    },
    {
        name: "shadowColor",
        type: "String",
        default: "#00000077",
    },
    {
        name: "shadowInactiveColor",
        type: "String",
        default: "",
    },
    {
        name: "insertHintEnabled",
        type: "Bool",
        default: true,
    },
    {
        name: "insertHintUseAccent",
        type: "Bool",
        default: false,
    },
    {
        name: "insertHintColor",
        type: "String",
        default: "#7fc8ff80",
    },
    {
        name: "insertHintGradient",
        type: "String",
        default: "",
    },
    {
        name: "fullscreenBackdropColor",
        type: "String",
        default: "#000000",
    },
    {
        name: "backgroundColor",
        type: "String",
        default: "",
    },
    {
        name: "krunnerBlur", // focus blur while KRunner is active
        type: "Bool",
        default: false,
    },
    {
        name: "krunnerBlurPolkit", // focus blur around polkit authentication prompts
        type: "Bool",
        default: false,
    },
    {
        name: "krunnerBlurChildPopups", // focus blur around transient child windows and popup surfaces
        type: "Bool",
        default: false,
    },
    {
        name: "krunnerBlurRadius", // falloff radius in px
        type: "Double",
        default: 900.0,
    },
    {
        name: "krunnerBlurSigma", // maximum Gaussian blur sigma in px
        type: "Double",
        default: 2.0,
    },
    {
        name: "krunnerBlurDesaturation", // maximum desaturation (0..0.8)
        type: "Double",
        default: 0.5,
    },
    {
        name: "krunnerBlurBrightness", // maximum brightness drop (0..0.5)
        type: "Double",
        default: 0.03,
    },
    {
        name: "krunnerBlurTint", // tint the desaturated veil areas with the theme's dominant colour
        type: "Bool",
        default: false,
    },
    {
        name: "floatClasses",
        type: "String",
        default: "",
    },
    {
        name: "tileClasses",
        type: "String",
        default: "",
    },
    {
        name: "columnWidthRules",
        type: "String",
        default: "",
    },
    {
        name: "windowRules",
        type: "String",
        default: defaultWindowRules,
    },
    {
        name: "dynamicDesktops",
        type: "Bool",
        default: true, // niri's workspaces
    },
    {
        name: "emptyDesktopAboveFirst",
        type: "Bool",
        default: false, // niri: layout { empty-workspace-above-first }
    },
    {
        name: "desktopAutoBackAndForth",
        type: "Bool",
        default: false, // niri: input { workspace-auto-back-and-forth }
    },
    {
        name: "namedDesktops",
        type: "String",
        default: "", // niri's `workspace "name"`: a JSON list of names; the desktops exist from the start and are never removed
    },
    {
        name: "desktopLayouts",
        type: "String",
        default: "", // niri's `workspace "name" { layout { } }`: a JSON object, the desktop's name -> the layout keys it overrides
    },
    {
        name: "outputOverrides",
        type: "String",
        // niri's `output "name" { layout {} backdrop-color hot-corners }`: a JSON object, the output's name -> { layout,
        // backdropColor, hotCorners }
        default: "",
    },
    {
        name: "desktopBindNames",
        type: "String",
        default: "", // the names the niri binds refer to (a JSON list); the shortcuts "...-named-N" mean the Nth of them
    },
    {
        name: "tiledDesktops",
        type: "String",
        default: ".*",
    },
    {
        name: "hotkeyOverlaySkipAtStartup",
        type: "Bool",
        default: true, // niri's hotkey-overlay skip-at-startup; the overlay still shows once, at Klass's very first start
    },
    {
        name: "hotkeyOverlayHideNotBound",
        type: "Bool",
        default: false, // niri's hotkey-overlay hide-not-bound
    },
    {
        name: "hotkeyOverlayEntries",
        type: "String",
        // niri's hotkey-overlay-title: a JSON object, an action (or a program's .desktop file) -> a title, true or null
        default: "",
    },
    {
        name: "niriConfigEnabled",
        type: "Bool",
        default: false,
    },
    {
        name: "niriConfig",
        type: "String",
        default: "",
    },
    {
        name: "themeTabEnabled",
        type: "Bool",
        default: true, // show the Theme tab in Klass's settings page
    },
    {
        name: "themeTabFirst",
        type: "Bool",
        default: false, // place the Theme tab first in the tab bar
    },
    {
        name: "themeDisableScheduleWarning",
        type: "Bool",
        default: false, // do not warn when manually changing the theme while the schedule is enabled
    },
];

// a function, so that code in files that come before this one can ask for the list without a use-before-declaration
function getConfigDef() {
    return configDef;
}

// a number typed into kwinrc by hand (or imported) can be absurd: 99999999999 px of gap overflows KWin's integer geometry
// and throws the windows off the screen. Numbers keep to +-100000; a trimmed decimal string is accepted, but empty
// strings, arrays, booleans, hex/exponent strings and non-finite numbers fall back to the default. UInt floors and Int
// rounds so settings that KWin reads as integers are never fractional.
function sanitizeConfigNumber(type: string, value: unknown, fallback: unknown) {
    if (type !== "UInt" && type !== "Int" && type !== "Double") {
        return value;
    }
    let n: number;
    if (typeof value === "number") {
        n = value;
    } else if (typeof value === "string") {
        const trimmed = value.trim();
        if (!/^[+-]?(?:\d+(?:\.\d*)?|\.\d+)$/.test(trimmed)) {
            return fallback;
        }
        n = Number(trimmed);
    } else {
        return fallback;
    }
    if (!Number.isFinite(n)) {
        return fallback;
    }
    const limit = 100000;
    if (type === "UInt") {
        return Math.min(limit, Math.max(0, Math.floor(n)));
    }
    if (type === "Int") {
        return Math.min(limit, Math.max(-limit, Math.round(n)));
    }
    return Math.min(limit, Math.max(-limit, n));
}

// one setting from the config definition, with the same type-aware clamping used when kwinrc is read
function sanitizeConfigValue(name: string, value: unknown): unknown {
    const def = configDef.find(entry => entry.name === name);
    if (def === undefined) {
        return value;
    }
    return sanitizeConfigNumber(def.type, value, def.default);
}
