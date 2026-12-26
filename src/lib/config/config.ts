// the tab bar styles are the tab indicator on top of the column (or on its left), inside it, as long as it and as thick as
// the bar, rounded like the windows unless it has a radius of its own; the attached bar (browser tabs) also sits right on
// the window, with no gaps.
// The layout and the effects get these values
function resolveTabIndicator(config: Config): Config {
    const attached = config.tabIndicatorStyle === "attached";
    if (config.tabIndicatorStyle !== "tabs" && !attached) {
        return config;
    }
    return Object.assign({}, config, {
        tabIndicatorPosition: config.tabIndicatorBarPosition === "left" ? "left" : "top",
        tabIndicatorLength: 1,
        tabIndicatorPlaceWithinColumn: true,
        tabIndicatorWidth: config.tabIndicatorBarHeight,
        tabIndicatorCornerRadius: config.tabIndicatorCornerRadius > 0 ? config.tabIndicatorCornerRadius : config.cornerRadius,
    }, attached ? { tabIndicatorGap: 0, tabIndicatorGapsBetweenTabs: 0 } : {});
}

interface Config {
    gapsOuterTop: number;
    gapsOuterBottom: number;
    gapsOuterLeft: number;
    gapsOuterRight: number;
    gapsInnerHorizontal: number;
    gapsInnerVertical: number;
    manualScrollStep: number;
    presetWidths: string;
    verticalResizeStep: number;
    columnWidthStep: number;
    windowHeightStep: number;
    offScreenOpacity: number;
    untileOnDrag: boolean;
    dropToTile: boolean;
    dndEdgeViewScrollTriggerWidth: number;
    dndEdgeViewScrollDelay: number;
    dndEdgeViewScrollMaxSpeed: number;
    cursorFollowsFocus: boolean;
    focusFollowsMouse: boolean;
    focusFollowsMouseModifier: string;
    focusFollowsMouseMaxScroll: number;
    focusFollowsMouseShortcutDelay: number;
    followMinVisiblePercent: number;
    edgeScroll: boolean;
    edgeScrollInner: boolean;
    edgeScrollDelay: number;
    edgeScrollRepeat: number;
    tabbedColumnsByDefault: boolean;
    tabIndicatorEnabled: boolean;
    tabIndicatorWheelSwitches: boolean;
    tabIndicatorStyle: string;
    tabIndicatorBarHeight: number;
    tabIndicatorBarPosition: string;
    tabIndicatorBarColors: string;
    tabIndicatorTitleActiveColor: string;
    tabIndicatorTitleInactiveColor: string;
    tabIndicatorWidth: number;
    tabIndicatorGap: number;
    tabIndicatorLength: number;
    tabIndicatorPosition: string;
    tabIndicatorHideWhenSingleTab: boolean;
    tabIndicatorPlaceWithinColumn: boolean;
    tabIndicatorGapsBetweenTabs: number;
    tabIndicatorCornerRadius: number;
    tabIndicatorActiveColor: string;
    tabIndicatorInactiveColor: string;
    tabIndicatorUrgentColor: string;
    tabIndicatorActiveGradient: string;
    tabIndicatorInactiveGradient: string;
    tabIndicatorUrgentGradient: string;
    resizeNeighborColumn: boolean;
    reMaximize: boolean;
    tileMaximized: boolean;
    tileFullScreen: boolean;
    hideTitlebars: boolean;
    tiledState: boolean;
    skipSwitcher: boolean;
    scrollingLazy: boolean;
    scrollingCentered: boolean;
    scrollingGrouped: boolean;
    scrollingOnOverflow: boolean;
    centerGridWhenFits: boolean;
    alwaysCenterSingleColumn: boolean;
    maximizeSingleColumn: boolean;
    defaultColumnWidth: string;
    presetHeights: string;
    columnWidthSet: string;
    pointerBinds: string;
    windowHeightSet: string;
    gestureBinds: string;
    gestureDiscreteThreshold: number;
    gestureScroll: boolean;
    gestureScrollInvert: boolean;
    gestureScrollStep: number;
    gestureSettleDuration: number;
    gestureDesktopSwitch: boolean;
    gestureOverview: boolean;
    closeRelayoutDelay: number;
    animationsOff: boolean;
    animationsSlowdown: number;
    animWindowOpen: string;
    animWindowClose: string;
    animWindowMovement: string;
    animWindowResize: string;
    animOverlayOpen: string;
    animOverlayClose: string;
    animOverlayMovement: string;
    animOverlayResize: string;
    overlayFadeOnly: boolean;
    animHorizontalViewMovement: string;
    animWorkspaceSwitch: string;
    animOverviewOpenClose: string;
    motionEnhancements: boolean;
    tiledKeepBelow: boolean;
    floatingKeepAbove: boolean;
    rememberColumnWidth: boolean;
    cornerRadius: number;
    focusRingEnabled: boolean;
    focusRingWidth: number;
    focusRingUseAccent: boolean;
    focusRingActiveColor: string;
    focusRingInactiveColor: string;
    borderEnabled: boolean;
    borderWidth: number;
    borderUseAccent: boolean;
    borderActiveColor: string;
    borderInactiveColor: string;
    focusRingUrgentColor: string;
    focusRingActiveGradient: string;
    focusRingInactiveGradient: string;
    focusRingUrgentGradient: string;
    borderUrgentColor: string;
    borderActiveGradient: string;
    borderInactiveGradient: string;
    borderUrgentGradient: string;
    shadowEnabled: boolean;
    shadowOffsetX: number;
    shadowOffsetY: number;
    shadowSoftness: number;
    shadowSpread: number;
    shadowDrawBehindWindow: boolean;
    shadowUnderTiled: boolean;
    shadowColor: string;
    shadowInactiveColor: string;
    insertHintEnabled: boolean;
    insertHintUseAccent: boolean;
    insertHintColor: string;
    insertHintGradient: string;
    fullscreenBackdropColor: string;
    backgroundColor: string;
    krunnerBlur: boolean;
    krunnerBlurPolkit: boolean;
    krunnerBlurChildPopups: boolean;
    krunnerBlurRadius: number;
    krunnerBlurSigma: number;
    krunnerBlurDesaturation: number;
    krunnerBlurBrightness: number;
    floatClasses: string;
    tileClasses: string;
    columnWidthRules: string;
    windowRules: string;
    tiledDesktops: string;
    dynamicDesktops: boolean;
    emptyDesktopAboveFirst: boolean;
    desktopAutoBackAndForth: boolean;
    namedDesktops: string;
    desktopLayouts: string;
    outputOverrides: string;
    desktopBindNames: string;
    hotkeyOverlaySkipAtStartup: boolean;
    hotkeyOverlayHideNotBound: boolean;
    hotkeyOverlayEntries: string;
    niriConfigEnabled: boolean;
    niriConfig: string;
    themeTabEnabled: boolean;
    themeTabFirst: boolean;
    themeDisableScheduleWarning: boolean;
    shortcutKeys: Record<string, string[]>;
}
