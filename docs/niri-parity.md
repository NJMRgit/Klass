# niri parity list for Klass 1.0

Goal: every niri feature, behaving like niri. Source of truth: niri `main` (release v26.04 line): `niri-config/src/*.rs`,
`src/layout/*.rs`, `src/input/*.rs`, `docs/wiki/*.md`, `resources/default-config.kdl`.

Status: **done** = same behaviour; **partial** = works but differs or lacks options (the Klass column says what);
**missing** = not implemented, feasible in KWin; **impossible** = KWin gives scripts/effects no way (reason given);
**n/a** = not window management, or Plasma owns it.

Klass places: `TS` = `src/lib/...`; `FX` = `effect-cpp/<name>/`; `QML` = `package/contents/ui/` or `effect-cpp/overview/qml/`.
Tests: names are files in `src/tests/flows/` (`units/` for units); "-" = no test (visual or KWin-only).


The subtle behaviours are in these rows: focus after close, new-window placement and column width rounding (3.1), scroll
animations and gesture scrolling (3.1), interactive move and resize (3.2), workspace creation, removal and back-and-forth (4),
overview interactions (5).

## 1. Layout options (`layout {}`)

| Item | niri behaviour | niri source | Status | Klass | Test |
|---|---|---|---|---|---|
| gaps | one number: inner gap and outer gap | layout.rs `gaps`; scrolling.rs `resolve_column_width` | done | `gapsInner*`/`gapsOuter*` (two inner, four outer) in config/definition.ts; superset | layout, columnWidthView |
| struts | extra outer space per side (may be negative) added to gaps | layout.rs `Struts` | partial | native: `gapsOuter*` (no negative values: UInt); import adds strut to gap (niri/import.ts) | NiriImport |
| focus-ring on/off/width/active-color/inactive-color | ring around the focused window, width 4, #7fc8ff / #505050 | appearance.rs `FocusRing` | done | `focusRing*`; QML Ring.qml, FX src/ (klass_decorations) | focusMatrix (ring rule) |
| focus-ring urgent-color, gradients (`from/to/angle/relative-to/in`) | urgent window ring #9b0000; linear gradients with colour-space interpolation | appearance.rs | done | `focusRing{Active,Inactive,Urgent}{Color,Gradient}`; gradients ported from niri's border.frag (shaders/klass_ring_core.frag); urgent from KWin `demandsAttention` | decorations, NiriImport |
| border on/off/width/colours | border inside the tile, off by default, #ffc87f / #505050 | appearance.rs `Border` | done | `border*`; FX src/ | - |
| border urgent colour, gradients | as for focus-ring | appearance.rs | done | `border{Urgent,Active,Inactive}{Color,Gradient}`, same shader | decorations, NiriImport |
| shadow (on, offset, softness, spread, draw-behind-window, color, inactive-color) | drop shadow under tiled and floating windows, off by default | appearance.rs `Shadow`; layout/shadow.rs | done | `shadow*` keys; shaders/klass_shadow_core.frag is niri's shadow.frag (Evan Wallace's gaussian box shadow), geometry as layout/shadow.rs; FX drawShadow | decorations, NiriImport |
| tab-indicator off/on, width, gap, length total-proportion, position, hide-when-single-tab | bar of tabs at the side of a tabbed column | appearance.rs `TabIndicator`; layout/tab_indicator.rs | done | `tabIndicator*`; FX src/ + QML TabIndicator.qml + Column.ts tab geometry | tabbed |
| tab-indicator place-within-column, gaps-between-tabs, corner-radius, active/inactive/urgent colour and gradient | window shrinks to make room; spaced tabs; own colours | appearance.rs | done | `tabIndicator*` keys; Column.ts `tabRects` / `tabIndicatorExtra` and FX `tabRects` follow niri's tab_rects / extra_size; a click on a tab (FX clickOnTab) shows its window | decorations |
| Tab bar with the icon and title of every window on top of a tabbed column | not in niri, optional (off: the indicator above) | | done | `tabIndicatorStyle` = `tabs` (separate tiles) or `attached` (browser tabs: a strip in the window's colours on top of the shown window, the active tab merging into it, the ring, border and shadow around bar and window, the window's top corners square), `tabIndicatorBarHeight` (28 px), `tabIndicatorBarPosition` (`top`, or `left`: tabs share the column's height, titles turned to read upwards), `tabIndicatorBarColors` (`window`, or `header`: the scheme's Header colours, KDE apps' toolbars, inactive Header for a window out of focus), `tabIndicatorTitleActiveColor` / `tabIndicatorTitleInactiveColor` (empty: Plasma's text colours): the indicator inside the column, full length; titles lose a trailing ` — <app name>` of the window's own app; FX src/ draws each tab's icon and elided title into a texture kept until the title, icon, size or colours change. Click shows, middle click closes, the wheel switches, a drag reorders (`window-move-up/down`) or, away from the bar, becomes KWin's move of the window (FX `TabBarFilter`) | decorations |
| insert-hint (on/off, color, gradient) | translucent rectangle where a dragged window will land, default rgba(127,200,255,128) | appearance.rs `InsertHint`; layout/insert_hint_element.rs | done | `insertHint{Enabled,Color,Gradient}`; FX drawInsertHint is a gradient fill like insert_hint_element.rs (a focus ring of width 0) | decorations, dragTiled, overview |
| preset-column-widths | list of `proportion`/`fixed`, default 1/3, 1/2, 2/3 | layout.rs `PresetSize` | done | `presetWidths` ("33.333%, 50%, 66.667%", `px` too); behavior/PresetWidths.ts | presetWidths, units/behavior/PresetWidths |
| preset-window-heights | same for heights | layout.rs | done | `presetHeights`; Column.ts | windowHeights |
| default-column-width | initial width; empty block = window decides; default proportion 0.5 | layout.rs, `DefaultPresetSize` | done | `defaultColumnWidth` ("" = window's own); import handles the empty block | behaviorOptions |
| center-focused-column never/always/on-overflow | when to centre on focus change | scrolling.rs | done | `scrollingLazy/Centered/OnOverflow` (+ Klass-only `scrollingGrouped`); behavior/scroller/*.ts | behaviorOptions, centerFocused |
| always-center-single-column | lone column centred | scrolling.rs `compute_new_view_offset` | done | `alwaysCenterSingleColumn`; scrollClamper/*.ts | singleColumnResize |
| empty-workspace-above-first | extra empty workspace above the first one too | layout.rs; monitor.rs `clean_up_workspaces` | done | `emptyDesktopAboveFirst` (needs `dynamicDesktops`); DynamicDesktops.ts `ensureEmptyDesktops`, `cleanup` incl. niri's two-empty special case | workspaces |
| default-column-display normal/tabbed | new columns tabbed | layout.rs; scrolling.rs | done | `tabbedColumnsByDefault`; Column.ts | tabbed |
| background-color | colour behind the workspace (wallpaper replaced) | layout.rs; appearance.rs `DEFAULT_BACKGROUND_COLOR` | done | `backgroundColor` (empty keeps the wallpaper); the FX paints the desktop window as a solid colour, so desktop icons and widgets go too. Not exercised visually: the nested KWin has no plasmashell | decorations (config only) |
| fullscreen-backdrop-color | solid backdrop behind a full-screen window (default black; transparent lets it see through) | layout.rs; tile.rs; wiki Fullscreen-and-Maximize | done | `fullscreenBackdropColor`; FX drawBackdrop paints it over the whole screen under a full-screen window, faded in with the expand spring | decorations (config only) |
| Per-workspace `layout {}` override | named workspace with its own layout options | workspace.rs `WorkspaceLayoutPart`; layout/mod.rs `with_merged_layout`, workspace.rs | done | `desktopLayouts` (JSON: desktop name -> the layout keys it changes); LayoutProfiles.ts merges global, output and desktop layout key by key into `desktop.profile`; colours go to the effect as the per-window look. Both importers map it; not per desktop: the floating layer's preset sizes | layoutOverrides, NiriImport: layout {}|
| Per-output `layout {}` / `background-color` / `backdrop-color` / `hot-corners` | per monitor override | output.rs; niri.rs | partial | `outputOverrides` (JSON: output name or "Make Model Serial" -> `layout`, `backdropColor`, `hotCorners`); the overview effect reads backdrop and corners per output from kwinrc (`backdropFor`, `inHotCorner`), by connector name only. Missing: `insert-hint` and `empty-workspace-above-first` inside an output layout, "Make Model Serial" matching in the effect | layoutOverrides, NiriImport: layout {}|

## 2. Column and window sizing, actions (`binds {}`)

Action list = niri `Action` enum, `niri-config/src/binds.rs` 240-540 (every variant, including those marked `skip` = IPC only).

### 2.1 Focus

| Item | niri behaviour | niri source | Status | Klass | Test |
|---|---|---|---|---|---|
| focus-column-left/right, first/last | no wrapping | scrolling.rs `focus_left` etc. | done | `focus-left/right/start/end`; Grid.ts, World.ts `doFocusInDirection` | layout, focusMatrix |
| focus-column-right-or-first, left-or-last | wraps | scrolling.rs | done | same names in keyBindings/definition.ts | nirActions |
| focus-column N | clamps to the last | scrolling.rs | done | `focus-{}` | nirActions |
| focus-window-up/down | in the column; tabs in tabbed columns | scrolling.rs | done | `focus-up/down` | layout |
| focus-window-down-or-column-left/right, up-or-column-left/right | at column end, go to neighbour column | scrolling.rs | done | `focus-window-*-or-column-*` | nirActions |
| focus-window-top/bottom, down-or-top, up-or-bottom | | scrolling.rs | done | `focus-window-top` etc. | nirActions |
| focus-window-in-column N | 1-based, clamps | scrolling.rs | done | `focus-window-in-column-{}` | nirActions |
| focus-window-or-workspace-up/down | window, else workspace | layout/mod.rs | done | `focus-window-or-desktop-up/down` | nirActions |
| focus-window-previous (scope, filter props) | go to the previously focused window (MRU) | niri.rs `focus_window_previous`; ui/mru.rs | done | `focus-window-previous` and the `scope`/`filter` variants `focus-window-previous-{workspace,output,app,workspace-app,output-app}` (ClientManager.findPreviousFocused); the import picks the variant | nirActions, niriSizeActions |
| window marks (not in niri; scroll `trailmark`, sway marks) | bookmark windows and hop between them, across desktops | n/a | beyond niri | `window-toggle-mark`, `window-focus-next-mark`, `window-focus-previous-mark`, no default keys; a closed window drops off the list (ClientManager.toggleMark/findMark) | marks |
| focus-window-or-monitor-up/down, focus-column-or-monitor-left/right | window/column, else monitor | layout/mod.rs | done | one output only: the import maps them to `focus-up/down`, `focus-left/right` (niri does exactly that when no output lies in that direction); other monitors do not exist for Klass (see focus-monitor) | NiriImport |
| focus-floating, focus-tiling, switch-focus-between-floating-and-tiling | layer focus | layout/workspace.rs | done | `focus-floating`, `focus-tiling`, `window-switch-focus-floating-tiling` | floatingKeys, leaveUntiled |
| focus-workspace-down/up, N, previous | | monitor.rs | done | `desktop-next/previous`, `desktop-{}`, `desktop-previous-used`; DesktopManager.ts, DynamicDesktops.ts `clampIndex` | keyBindings, dynamicDesktops |
| focus-workspace "name" | by workspace name | layout/mod.rs `find_workspace_by_name` | done | `desktop-named-N` (the Nth name of `desktopBindNames`, which the importer fills); DynamicDesktops.ts `findByName` | workspaces |
| focus-monitor-left/right/up/down/next/previous/NAME | | layout/mod.rs | done (no NAME) | `focus-monitor-*`: the active window of the strip on the next output (an output without windows only gets the pointer); DesktopManager.ts | multiMonitor |
| focus-window ID (IPC) | | binds.rs `skip` | n/a | no IPC | - |

### 2.2 Move

| Item | niri behaviour | niri source | Status | Klass | Test |
|---|---|---|---|---|---|
| move-column-left/right, to-first/last, to-index | keeps the column in view; `focus=false` property | scrolling.rs | done | `column-move-*` and `column-move-to-column-{}` keep niri's focus; `focus=false` is `column-move-{left,right,start,end}-no-focus` and `column-move-to-column-no-focus-{}`; the import maps `focus=false` | layout, nirActions, niriSizeActions, NiriImport |
| move-window-up/down | inside the column; `focus` property | scrolling.rs | done | `window-move-up/down`; `focus=false` is `window-move-{up,down}-no-focus` (Actions.windowMoveVerticalNoFocus); `swap-window-left/right focus=false` is `window-swap-{left,right}-no-focus` | layout, niriSizeActions, NiriImport |
| move-window-down-or-to-workspace-down, up | | layout/mod.rs | done | `window-move-down-or-to-desktop-down` etc. | nirActions |
| consume-or-expel-window-left/right, consume-window-into-column, expel-window-from-column | | scrolling.rs | done | `window-consume-or-expel-*`, `window-consume-into-column`, `window-expel-from-column` | layout |
| swap-window-left/right | swap with the neighbour column's window | scrolling.rs | done | `window-swap-left/right` | nirActions |
| move-column-left-or-to-monitor-left, right | move, else to monitor | layout/mod.rs | done | one output only: the import maps them to `column-move-left/right`, which is what niri does with no output in that direction | NiriImport |
| move-column-to-workspace-down/up/N | follows the column unless `focus=false` | layout/mod.rs | done | `column-move-to-*desktop*`; `focus=false`: `column-move-to-next/previous-desktop-no-focus`, `column-move-to-desktop-no-focus-N` | columnMoveToDesktop, followWindowToDesktop, workspaces |
| move-window-to-workspace-down/up/N | same for a window | layout/mod.rs | done | `window-move-to-*desktop*`; `focus=false`: `window-move-to-next/previous-desktop-no-focus`, `window-move-to-desktop-no-focus-N` | followWindowToDesktop, workspaces |
| move-column-to-workspace "name", move-window-to-workspace "name" | | layout/mod.rs | done | `column-move-to-desktop-named-N`, `window-move-to-desktop-named-N` (see focus-workspace "name"); `focus=false` with a name is not mapped | workspaces |
| move-window-to-new-workspace-below/above, move-column-to-new-workspace-below/above | new workspace next to the current one | layout/mod.rs | done | `window/column-move-to-new-desktop-below/above` (+ `-no-focus`); the empty desktop at the bottom/top is reused like `add_or_reuse_empty_workspace_at`; a workspace reference argument is not mapped | workspaces |
| move-window/column-to-monitor-* | | layout/mod.rs | done | `column-move-to-monitor-*`, `window-move-to-monitor-*` (also floating windows): to the right of the active column of the other output, the focus goes along. Mod+Shift+Ctrl+K is the klass-mode switch, so `column-move-to-monitor-up` is not bound to it | multiMonitor, keyBindings |
| move-workspace-down/up | reorder workspaces | monitor.rs `move_workspace_down` | done | `desktop-move-down/up` emulated by replacing the neighbour desktop (DynamicDesktops.moveCurrent: columns, view and focus move along, named stays named, previous desktop follows); KWin cannot reorder | dynamicDesktops, workspaces |
| move-workspace-to-index N | | monitor.rs | done | `move-desktop-to-index-N`, the same emulation repeated | workspaces |
| move-workspace-to-monitor-* | | layout/mod.rs | partial | `screen-switch` gathers the strips of all outputs on the active one | multiMonitor |
| set-workspace-name / unset-workspace-name | name a workspace | layout/mod.rs | done | `set-desktop-name-N` (the Nth of `desktopBindNames`), `unset-desktop-name`; the script sets `desktop.name`. A named desktop counts as occupied. The `reference` variants are not mapped | workspaces |

### 2.3 Sizes, display, state

| Item | niri behaviour | niri source | Status | Klass | Test |
|---|---|---|---|---|---|
| switch-preset-column-width, -back | next preset wider than now, wraps | scrolling.rs `toggle_width` | done | `cycle-preset-widths`, `-reverse`; PresetWidths.ts | presetWidths |
| switch-preset-window-width, -back | the column width cycles through the presets, measured at that window | scrolling.rs | done | in niri's scrolling layout a window's width is its column's (`toggle_window_width` calls the column's `toggle_width`), so the actions are `cycle-preset-widths(-reverse)`; the import maps both names | presetWidths, NiriImport |
| switch-preset-window-height, -back | | scrolling.rs | done | `window-height-cycle-presets(-reverse)` | windowHeights |
| reset-window-height | back to auto | scrolling.rs | done | `window-height-reset` | windowHeights |
| maximize-column | toggle full width (proportion 1.0), restores | scrolling.rs `toggle_full_width` | done | `column-width-maximize` | maximizeToggles |
| maximize-window-to-edges | toggle maximize to work-area edges | scrolling.rs | done | `window-maximize-to-edges` | maximizeToggles |
| expand-column-to-available-width | | scrolling.rs | done | `column-width-expand` | behaviorOptions |
| set-column-width "+10%" / "-10%" | proportion step of the working area | scrolling.rs | done | `column-width-increase/decrease`, step `columnWidthStep` | nirActions, columnWidthView |
| set-column-width "50%" / "800" (absolute) | set exactly | scrolling.rs | done | `column-width-set-{}`: entry N of `columnWidthSet` ("50%, 800, +100, -5%", niri's SizeChange syntax); tiled and floating windows; the import fills the setting and binds the slot (12 slots) | niriSizeActions, NiriImport |
| set-window-width (absolute or relative) | per window | scrolling.rs | done | same as set-column-width: niri's scrolling layout sets the column's width (`Scrolling::set_window_width` calls `Column::set_column_width`); the import maps it to the same slots | niriSizeActions, NiriImport |
| set-window-height "+-10%" | | scrolling.rs | done | `window-height-increase/decrease` | nirActions |
| set-window-height "50%" / "400" (absolute) |  | scrolling.rs | done | `window-height-set-{}`: entry N of the setting `windowHeightSet`, same syntax; tiled and floating windows; the import fills it (12 slots) | niriSizeActions, NiriImport |
| toggle-column-tabbed-display, set-column-display normal/tabbed | | scrolling.rs | done | `column-toggle-tabbed`, `column-display-normal/tabbed` | tabbed, nirActions |
| center-column, center-window | centre the column (floating: centre the window) | scrolling.rs; workspace.rs | done | `grid-scroll-focused`; floating via windowRules | centerFocused, windowRules |
| center-visible-columns | centre the group of visible columns | scrolling.rs | done | `column-center-visible` | centerFocused |
| (extra, from scroll fit_size / hyprscroller fitsize) | fit visible columns to the screen keeping their ratios | - | extra | `columns-width-fit-visible-proportional` (same as `columns-width-equalize` when the ratios are equal) | - |
| fullscreen-window (toggle) | | layout/mod.rs; scrolling.rs | done | `window-toggle-fullscreen` | fullScreenToggle |
| set-window-fullscreen, unset-window-fullscreen | explicit, not toggling | binds.rs | done | `window-set-fullscreen`, `window-unset-fullscreen` (a windowed full-screen window becomes real on set; unset ends windowed full-screen too, like niri's `set_fullscreen`) | niriSizeActions, NiriImport |
| toggle-windowed-fullscreen | app thinks full-screen, window keeps its tile | wiki Fullscreen-and-Maximize | done | `window-toggle-windowed-fullscreen` | windowedFullScreen |
| set/unset-windowed-fullscreen, set/unset-window-maximized-to-edges | explicit | binds.rs | done | `window-set-windowed-fullscreen`, `window-unset-windowed-fullscreen`, `window-set-maximized-to-edges`, `window-unset-maximized-to-edges` | niriSizeActions, NiriImport |
| toggle-window-floating, move-window-to-floating, move-window-to-tiling | | layout/mod.rs | done | `window-toggle-floating`, `window-move-to-floating/tiling` | floatingKeys |
| move-floating-window -x -y (relative or absolute) | position a floating window | binds.rs `MoveFloatingWindowById` | n/a | `MoveFloatingWindowById` is `knuffel(skip)`: only `niri msg action move-floating-window` (IPC) has it, a config bind cannot; the arrow keys move floating windows by 50 px | floatingKeys |
| close-window | | | done | `window-close` | closePick |
| toggle-overview, open-overview, close-overview |  | layout/mod.rs | done | `overview` toggles, `overview-open` and `overview-close` do nothing when the overview is already in that state | overview, niriSizeActions |
| toggle-window-rule-opacity | flips the rule's opacity | binds.rs | done | `window-toggle-rule-opacity` (no default key, like niri) | windowRules |
| set-dynamic-cast-window/monitor, clear-dynamic-cast-target, stop-cast | screencast target | binds.rs | n/a | Plasma screencasts through KWin/xdg-portal | - |
| switch-layout | keyboard layout | binds.rs | n/a | Plasma keyboard KCM | - |
| show-hotkey-overlay | list of binds | binds.rs; ui/hotkey_overlay.rs | done | `show-hotkey-overlay` (Meta+Shift+/): a Plasma-styled card drawn by the script (`QML` HotkeyOverlay.qml), niri's list grouped plus the bound application shortcuts, keys read live from kglobalaccel; typing filters, "Show all" lists every global shortcut. `hotkey-overlay-title` on spawn binds is not read (spawn binds are Plasma's) | hotkeyOverlay (units) |
| spawn, spawn-sh, spawn-at-startup | run commands | binds.rs, misc.rs | n/a | Plasma custom shortcuts and autostart | - |
| screenshot, screenshot-screen, screenshot-window, screenshot-path | | binds.rs, misc.rs | n/a | Spectacle | - |
| quit, suspend, power-off/on-monitors, change-vt, toggle-touchpad, do-screen-transition | session and hardware | binds.rs | n/a | Plasma | - |
| toggle-keyboard-shortcuts-inhibit | | binds.rs | n/a | KWin's own inhibit key | - |
| toggle-debug-tint, debug-toggle-opaque-regions, debug-toggle-damage | | binds.rs | n/a | niri renderer debugging | - |
| load-config-file, mru-* (skip) | | binds.rs | n/a | | - |
| `*-by-id` variants (IPC) | | binds.rs `skip` | n/a | niri has an IPC socket; Klass only has D-Bus debug hooks in the effects | - |

### 2.4 Bind syntax

| Item | niri behaviour | niri source | Status | Klass | Test |
|---|---|---|---|---|---|
| Key triggers with Mod/Super/Ctrl/Shift/Alt | | binds.rs `Trigger` | done | kglobalaccel via KGlobalAccelBridge.qml; keySequence.ts; import convertKey | keyBindings, units/niri/NiriImport |
| `Mod` = Super (mod-key / mod-key-nested) | configurable | input.rs `ModKey` | done | the import reads `input { mod-key }` (Super, Alt, Ctrl, Shift; the ISO_Level shifts are reported) and makes `Mod` that modifier in the keys it writes; Klass's own default keys stay on Meta | NiriImportConfigs |
| Mouse-wheel triggers WheelScroll up/down/left/right with `cooldown-ms` | binds | binds.rs `Trigger` | done | `pointerBinds` (one bind per line like "Meta+WheelScrollDown=desktop-next@150"; default: niri's twelve wheel binds); the effect registers them (DecorationsEffect.cpp `registerPointerBinds`), `@ms` is `cooldown-ms`; a pointer command cancels Plasma's pending Meta-only launcher (`KlassModifierOnly::cancel`), so releasing Meta after a Klass mouse bind or gesture does not open KRunner, while a plain Meta tap still does; the import writes the setting from the wheel binds | NiriImportConfigs (import); nested KWin (effect) |
| Mouse-button triggers (MouseLeft, ...), TouchpadScroll*, TabletStylusButton* | binds | binds.rs | partial | MouseLeft/Right/Middle/Back/Forward with modifiers work like the wheel binds (`registerPointerShortcut`; imported); beyond niri, a held button can be the modifier of a wheel trigger ("MouseBack+WheelScrollDown=focus-right", `PointerChordFilter`: one step per notch, a press without scrolling is sent on as a click); TouchpadScroll* has no KWin hook (`registerAxisShortcut` cannot tell a touchpad from a wheel), TabletStylusButton* has none either | NiriImportConfigs; nested KWin |
| `repeat=false`, `allow-when-locked`, `allow-inhibiting`, `hotkey-overlay-title`, `cooldown-ms` | bind properties | binds.rs | partial | keys repeat per action (the NO_REPEAT list), not per bind; `cooldown-ms` works on wheel and mouse button binds (`@ms` in `pointerBinds`) but not on keys; `allow-when-locked`, `allow-inhibiting`, `hotkey-overlay-title` are not read | floatingKeys ("A held key repeats move keys but not toggles") |
| `Mod release { toggle-overview }` | action on release | binds.rs `BoundAction::Release` | impossible | kglobalaccel cannot bind a bare modifier or a release; Plasma uses it for the launcher | - |
| Press and Release actions |  | binds.rs | impossible | same; a `press { action }` block is imported as a plain bind, a `release` one is reported as skipped | - |
| niri `include` | split config | wiki Configuration:-Include | impossible | KWin scripts cannot read files; use `tools/niri2klass.py`, which reads the file and writes kwinrc | - |
| Import: paste a config.kdl into settings | n/a for niri |  | done | niri/import.ts, niri/kdl.ts, tools/niri2klass.py (`--json` prints the same result); every bind and option is mapped or reported on stderr as `<path>: <reason>` | units/niri/NiriImport, NiriImportConfigs (a custom config and niri's default config) |

## 3. Scrolling, animation, input behaviour

### 3.1 Scrolling and layout behaviours

| Item | niri behaviour | niri source | Status | Klass | Test |
|---|---|---|---|---|---|
| Focus after closing a column | the column that takes its index (right neighbour) gets focus, the last goes left; a window opened right of the active column returns focus to its origin with the old view | scrolling.rs `remove_column_by_idx` | done | Grid.ts `onColumnRemoved`, FocusPassing.ts | closeFocus |
| Focus after closing a window in a column | tile below, else above | scrolling.rs `remove_tile_by_idx` | done | Column.ts, FocusPassing.ts | closeFocus |
| Focus after closing a floating or full-screen window | | layout/mod.rs; workspace.rs | done | ClientManager.ts | closeFullScreen, closePick |
| New window placement | new column right of the active column; width from default-column-width / rule; window rule heights | scrolling.rs `add_tile`, `new_window_size` | done | ClientManager.ts `addClient`, Tiled.ts, Grid.ts | layout, windowRules |
| New window opens floating if it has a parent or has a fixed height | | window/mod.rs `compute_open_floating` | done | a dialog with a parent floats; so does a window whose min and max height are the same (WindowRuleEnforcer.ts `hasFixedHeight`) or that cannot be resized (Clients.canTileEver); `open-floating false` tiles a resizable dialog or fixed-height window | leaveUntiled, windowRules |
| New window gets focus; `open-focused` rule; `on-xdg-activate`; debug `strict-new-window-focus-policy` | | handlers/compositor.rs; window_rule.rs | partial | KWin's focus-stealing prevention decides; Klass warps the pointer to a new activated window; `open-focused` is done; on-xdg-activate is impossible | cursorFollowsFocus, windowRules |
| Column width formula | `(working_w - gaps) * proportion - gaps - extra`; window sizes floor to integer | scrolling.rs `resolve_column_width`, `new_window_size` | done | PresetWidths.ts `getRatioFunction` (same formula when outer gap = inner gap, floor) | units/behavior/PresetWidths, presetWidths |
| Preset cycle with a client that rounds the width | cycles by index after a preset was applied | scrolling.rs `toggle_width` | done | PresetWidths.ts | presetWidths |
| Window heights: auto weights and fixed, last window takes the remainder, integer rounding | | scrolling.rs `update_tile_sizes` | done | Column.ts 330-470 | windowHeights |
| View offset rules: fit, centre, on-overflow | | scrolling.rs `compute_new_view_offset` | done | behavior/scroller/*.ts, scrollClamper/*.ts | lazyScroller, behaviorOptions |
| View offset after width change keeps the left edge of the active column | | scrolling.rs `update_window` | done | Grid.ts `onColumnWidthChanged` | columnWidthView |
| View offset restored after leaving full-screen / unmaximize | | scrolling.rs | done | Grid.ts view restore | viewRestore |
| Horizontal view movement animation | spring damping 1.0, stiffness 800, epsilon 0.0001 | animations.rs `HorizontalViewMovementAnim` | partial | `animHorizontalViewMovement` (any of niri's forms, see section 9): where a swipe settles (FX swipe/, niriSwipe.ts `niriViewAnimation`), the view of a desktop in the overview, and a window that only slides sideways (FX motion/). A layout change that only slides columns cannot be told from a scroll in an effect, so it uses it too, where niri uses window-movement | gestureScroll (niriAnimation), NiriImportAnimations |
| Window movement animation | spring 1.0 / 800 / 0.0001 | animations.rs | done | `animWindowMovement`; FX motion/MotionEffect.cpp, common/NiriAnim.h | NiriImportAnimations |
| Window resize animation | spring 1.0 / 800 / 0.0001, cross-fade of old and new contents | animations.rs; tile.rs | done | `animWindowResize`; FX motion/MotionEffect.cpp | NiriImportAnimations |
| Window open (150 ms ease-out-expo, scale+fade), close (150 ms ease-out-quad) | | animations.rs | done | `animWindowOpen`, `animWindowClose`; FX motion/; the scale uses the unclamped progress, the fade the clamped one, like opening_window.rs / closing_window.rs | NiriImportAnimations |
| Workspace switch animation | spring 1.0 / 1000 / 0.0001 | animations.rs | done | `animWorkspaceSwitch`; FX switch/DesktopSwitchEffect.cpp (a spring or easing, or `off`; an easing runs only along a column of desktops, with desktops side by side the switch is instant) | NiriImportAnimations |
| Overview open/close | spring 1.0 / 800 / 0.0001 | animations.rs | done | `animOverviewOpenClose`; FX overview/ `m_progressSpring` (the desktops inside it use `animWorkspaceSwitch`, the view of a desktop `animHorizontalViewMovement`, like niri) | overview, NiriImportAnimations |
| Mouse wheel scroll (Mod+wheel binds) | focus-column / workspace with cooldown | default-config.kdl wheel binds | done | FX src/ `registerWheelShortcuts` | - |
| Touchpad 3-finger horizontal swipe: view scroll with rubber band, velocity projection, release spring | | scrolling.rs `view_offset_gesture_*`; input/swipe_tracker.rs | done | FX swipe/, common/NiriSwipe.h, utils/gestureScroll.ts, utils/niriSwipe.ts, verified against niri's own Rust (tools/swipe/) | gestureNiri, gestureScroll, units/utils/gestureScroll |
| Touchpad 3-finger vertical swipe: workspace switch gesture | | monitor.rs `workspace_switch_gesture_*` | done | FX switch/ | gestureNiri |
| Touchpad 4-finger vertical swipe: overview | | layout/mod.rs | done | FX overview/ | overview |
| Touchscreen swipes (one finger scroll, long-press move, Mod+drag) | niri 26.04 has no touchscreen swipe gestures: only Mod+drag of a window and edge scroll while drag-and-dropping | input/touch_overview_grab.rs; wiki Gestures | partial | not niri, so off by default: `touchscreenGestures` lets the `gestureBinds` with 3 to 5 fingers work on a touchscreen too (the view follows the fingers 1:1, the vertical swipes switch desktops and open the overview). FX swipe/ (TouchFilter turns the touch points into the swipe events of a touchpad). Mod+drag of a window and one-finger scroll are not done | - |
| Scroll factor / `scroll-factor` rule, `pinch-sensitivity` | | window_rule.rs | n/a | Plasma input / client side | - |

### 3.2 Interactive move and resize

| Item | niri behaviour | niri source | Status | Klass | Test |
|---|---|---|---|---|---|
| Mod+left drag moves a window | needs `Mod`; the tile stays until the pointer is 256 px away, rubber-banded | layout/mod.rs `interactive_move_begin`, `_update`; input/move_grab.rs | partial | KWin's own drag (Meta+drag is set by Plasma "Window Actions"); 256 px threshold in Tiled.ts `dragLimit`. The window keeps its place on the way out (`restoreClientAfterTiling`), glides to the pointer with the window-movement spring at alpha 0.75 (FX src/ `setInsertHint`, `m_alpha`), and glides into its slot on the drop. klass_decorations paints ring, border and tab indicator at the painted place. `klass-mode` turns off Plasma's snapping while Klass mode runs | dragTiled |
| Insert hint while dragging; drop at the closest gap (between columns, in a column) | | scrolling.rs `insert_position`; layout/mod.rs `interactive_move_end` | done | ClientManager.ts hint + `dropToTile`; FX src/ draws the hint | dragTiled, overview |
| Right click during a move toggles floating | the other button of the grab: a tiled window dragged as tiled becomes a floating drag (opaque, no hint, no edge scroll, floating size back), and back; before the 256 px it leaves the grid at once | input/move_grab.rs `on_toggle_floating`; layout/mod.rs `toggle_window_floating` | done | FX src/ sees the right button press during a window move (`mouseChanged`) and runs `window-drag-toggle-floating`; ClientManager.ts `toggleDragFloating`/`startDrag`, Tiled.ts, Floating.ts. No touch drags | dragToggleFloating |
| Dragging a floating window | follows pointer at once | layout/mod.rs | done | KWin | floatingKeys |
| Drag a tiled window against the view edge: view scrolls | | input/move_grab.rs `begin_view_offset`; scrolling.rs | done | DndEdgeScroll.ts (see section 7); stops while the drag is a floating one, like niri | dragTiled |
| Mod+right drag resizes | width of column, height of window, neighbours move | scrolling.rs `interactive_resize_*`; input/resize_grab.rs | done | Tiled.ts interactiveMoveResizeStepped path, Grid.ts | userResize, columnWidthView, verticalResize |
| Resize keeps view frozen, centred lone column stays centred | | scrolling.rs | partial | the centred-column growth by 2*dx is impossible (KWin sizes the dragged window from the pointer); rest done | singleColumnResize, userResize |
| Double click on a left/right resize edge: toggle full width; top/bottom: reset window height | | input/mod.rs | done | two resize presses on the same edge within 400 ms (niri's DOUBLE_CLICK_TIME); Tiled.ts, World.ts `doResizeEdgeDoubleClick` | userResize |
| Mod+middle drag: scroll view horizontally, vertically: workspace | after 8 px the axis is chosen; the view follows the pointer 1:1 and settles with the swipe's momentum and snapping; vertically the desktops follow it; never over the overview; a user bind on Mod+MouseMiddle wins, as does turning off `middleDragScroll`; the press is not passed on, but a click (under 8 px) does Plasma's `CommandAll2` for the window under the pointer as far as an effect can (window menu, activate, minimize) | input/spatial_movement_grab.rs; input/mod.rs | done | FX swipe/ (input spy and filter), FX switch/ (vertical), common/PointerGrab.h; the script drives the settle like a touchpad swipe (World.gestureRaw `ptr`). Mod is the Plasma window-action key (`[MouseBindings] CommandAllKey`, Meta by default). Mod+wheel is `pointerBinds` | gestureNiri (pointer drag) |

## 4. Workspaces

| Item | niri behaviour | niri source | Status | Klass | Test |
|---|---|---|---|---|---|
| One empty workspace always at the bottom | filling it creates a new empty one below | monitor.rs `clean_up_workspaces`; wiki Workspaces | done | `dynamicDesktops` option, on by default; DynamicDesktops.ts. Nothing is added or removed while a desktop switch animates; klass-mode puts the user's own desktops back in Plasma mode | dynamicDesktops, workspaces |
| Empty workspace in the middle is removed when switching away | | monitor.rs | done | same option; removed 500 ms after the last switch (niri: when the animation ends) | dynamicDesktops, workspaces |
| workspace-auto-back-and-forth | `focus-workspace N` on the current workspace goes to the previous one | input.rs `workspace_auto_back_and_forth`; layout/mod.rs; monitor.rs | done | `desktopAutoBackAndForth`; applies to `desktop-N` and `desktop-named-N` | workspaces |
| focus-workspace-previous | | monitor.rs | done | `desktop-previous-used` | keyBindings |
| Workspaces per monitor, move between monitors | | wiki Workspaces | partial | every output has its own strip of columns on each desktop; with Plasma's "Switch desktops independently for each screen" each output also shows a desktop of its own (switches, moves to a desktop, the swipe and the overview act on one output; outputDesktops.ts, FX PerScreen.h), but the desktop list is shared by all outputs; an unplugged output hands its columns to the first remaining one and gets them back (`homeOutput`); a column completely out of the view is parked below all outputs | multiMonitor |
| Named workspaces (`workspace "name" {}`, open-on-output, layout) | persist when empty, addressable by name | workspace.rs; wiki Configuration:-Named-Workspaces; layout/mod.rs `ensure_named_workspace` | partial | `namedDesktops` (JSON list; the importer maps `workspace "name"`): created at the top in config order, never removed. `open-on-output` is not mapped; the per-workspace `layout {}` is (`desktopLayouts`). `open-on-workspace` uses `world.dynamicDesktops.findByName(name)` | workspaces |
| Workspace index addressing (`focus-workspace 2` = whatever is 2nd) | | wiki Workspaces | done | desktop order | keyBindings |
| Workspace switch with a window moved along | | layout/mod.rs | done | `window-move-to-*desktop` + follow | followWindowToDesktop |
| Windows keep their layout on other desktops | | | done | World.ts / DesktopManager.ts | otherDesktopLayout |

## 5. Overview

| Item | niri behaviour | niri source | Status | Klass | Test |
|---|---|---|---|---|---|
| Overview: workspaces stacked, zoom 0.5, gap 0.1*height, active centred | | monitor.rs `set_overview_progress`; misc.rs `Overview` | done | FX overview/ + QML overview/qml/Main.qml | overview |
| `overview { zoom }` | 0..1 | misc.rs | done | `overviewZoom` (kwinrc Script-klass), read by FX overview/ (`m_zoom`, applied at the next opening) | NiriImport overview and dnd edge options |
| `overview { backdrop-color }` | default #262626 | misc.rs | done | `overviewBackdropColor`; Main.qml `backdropColor` | NiriImport overview and dnd edge options |
| `overview { workspace-shadow }` (off, offset, softness, spread, color) | default 0/10, 40, 10, #00000050 | appearance.rs | done | `overviewShadow{Enabled,OffsetX,OffsetY,Softness,Spread,Color}`; Main.qml ShadowedRectangle | NiriImport overview and dnd edge options |
| Click a window: activate and close overview | | layout/mod.rs; input/mod.rs | done | Main.qml | overview |
| Click a workspace: go to it | | | done | Main.qml | overview |
| Wheel scrolls workspaces without Mod; right-drag scrolls the view | | wiki Overview | done | plain wheel: one desktop per notch, 50 ms cooldown; Shift+wheel and the horizontal wheel: focus column left/right of the desktop under the pointer; right-drag scrolls the view (Main.qml WheelHandler) | - |
| Two-finger touchpad scroll like the 3-finger gestures | | wiki Overview | done | `OverviewEffect::touchpadScroll`: vertical drags the desktops (rubber band, momentum), horizontal scrolls the view of the desktop under the pointer; a scroll ends after a 120 ms pause. Not verified with a real touchpad | - |
| Drag a window: rubber band, 256 px, insert hint, drop in column / new column / other workspace / floating | | layout/mod.rs | done | Main.qml, Overview.ts, ClientManager.ts | overview |
| Drop a window onto the space between workspaces: new workspace | | layout/mod.rs `InsertWorkspace` | done | dragging above the first or below the last desktop meets rubber-band resistance, opens a provisional preview desktop row (spring; it is a compact strip at the top/bottom screen edge under the held window), cancels if pulled back before the drop; dropping there creates the real desktop at that end (`DynamicDesktops.createDesktopAtEdge`, events `dropnew`/`dropfnew`), moves the tiled or floating window to it, and the preview expands smoothly into the real desktop row. Works across outputs, leaves no stale insert hint, and pauses edge workspace scrolling while past an end | overview |
| Remove an empty desktop by dragging it left (not in niri) | hold Meta in the overview | | done | Main.qml: while Meta is held an empty desktop row can be grabbed and dragged horizontally; a grabbed row is raised to the front (z-order) and no longer switches desktops mid-drag, dragging right has rubber-band resistance, dragging left lights the left screen edge red, and releasing with 40% or more of the desktop off screen slides it out and removes it; KWin hands focus to the desktop below, or above if it was last. Deleting with the Meta-held x button plays the minimize/close animation on the desktop row, and the remaining rows below it slide up into place with the workspace-switch spring (`Glider` kind 4); the same spring moves tiles on them, and for drag-removal the slide-up starts as soon as the desktop begins sliding off the left edge. The slide-out is an independent state (`deskSlideOutId`/`deskSlideOutG`), so the next desktop can be grabbed and slid off as soon as it starts replacing the previous one | overview |
| DnD edge workspace switch (`dnd-edge-workspace-switch`: trigger-height 50, delay-ms 450, max-speed ignored) | | gestures.rs; layout/mod.rs `dnd_update` | done | `dndEdgeWorkspaceSwitchTriggerHeight`, `dndEdgeWorkspaceSwitchDelay` (default 450 ms); dragging a window at the top/bottom edge of the overview snaps to the previous/next desktop with the workspace switch spring (`stepDesktop`, the same animation as wheel scrolling); at the first/last desktop the new-desktop preview takes over instead. `dndEdgeWorkspaceSwitchMaxSpeed` is kept for niri import compatibility but no longer used | - |
| DnD edge view scroll (`dnd-edge-view-scroll`: trigger-width 30, delay-ms 100, max-speed 1500) | | gestures.rs; scrolling.rs | done | `dndEdgeViewScroll{TriggerWidth,Delay,MaxSpeed}`; DndEdgeScroll.ts for a window dragged on the strip, Main.qml `dndEdge` in the overview. A drag from another application is not seen by KWin scripts: not done | DndEdgeScroll zone |
| DnD hold to activate (a window, a workspace) | 750 ms (gnome-shell's), no config key in niri, only a real drag-and-drop (not a window move), moving to another target restarts the time | layout/mod.rs `DndHold` | done | OverviewEffect `dndHoldTick` (polls the cursor every 50 ms during a drag, `activateWindow` of the window under it) in the normal view; Main.qml Timer `dndHold` in the overview. Tested in nested KWin; no mock test: it is C++/QML only | - |
| Hot corners | top-left default; `off`, `top-left/right`, `bottom-left/right`; toggles overview, works while dragging | gestures.rs `HotCorners`; input/mod.rs | done | `hotCorner` (all off) + `hotCornerTopLeft/TopRight/BottomLeft/BottomRight`, importer sets them like niri (none named = top-left); FX overview/ `inHotCorner`; works while dragging in the overview | NiriImport hot corners |
| Keys while the overview is open (all binds keep working) | | wiki Overview | done | Left/Right/Up/Down run focus-left/right, focus-window-or-desktop-up/down; Enter/Escape close, and the overview's own key (a kglobalaccel shortcut, whatever it is bound to); other binds are kglobalaccel shortcuts and keep working | - |
| Floating windows in the overview | | | done | Main.qml | overview |
| Rounded desktops in the overview | not in niri, optional (0: square) | | done | `overviewDesktopCornerRadius` (px of the normal view, scaled with the zoom); Main.qml `deskRadius`, desk.frag rounds each desktop's wallpaper, its shadow follows | Decorations: rounded desktops option |
| Layer rules: place-within-backdrop; top/overlay layers stay above | | layer_rule.rs | n/a | Plasma panels and wallpaper are KWin-managed | - |
| No cursor warp / focus follows mouse while the overview is up | | | done | | overview |
| Pointer pushed against a screen edge scrolls to the neighbouring column | not in niri, optional (off) | | done | `edgeScroll`, `edgeScrollInner` (off: also edges between monitors), `edgeScrollDelay` (250 ms), `edgeScrollRepeat` (450 ms); EdgeScroll.ts (script only): outer left/right edges only (also the ones between monitors with `edgeScrollInner`), not while a button is held, in the overview or with a full-screen window focused | edgeScroll, edgeScrollInner |
| Mouse focus leaves the view alone for a mostly visible window | not in niri, optional (0 = off) | | done | `followMinVisiblePercent`: when the pointer focuses a window at least this much visible, the view does not scroll | followMinVisible |

## 6. Input config (`input {}`)

| Item | niri behaviour | niri source | Status | Klass | Test |
|---|---|---|---|---|---|
| focus-follows-mouse (max-scroll-amount, outputs-only) | focus under the pointer, no scrolling beyond the limit | input.rs `FocusFollowsMouse`; input/mod.rs | partial | `focusFollowsMouse`, `focusFollowsMouseMaxScroll`, `focusFollowsMouseShortcutDelay` (default 450 ms: a Klass keyboard shortcut holds the focus on the window it manipulated after the last command; pointer binds and mouse gestures are marked by the effects and do not hold it); `outputs-only` n/a; needs KWin "click to focus" (install.sh) | focusFollowsMouse |
| warp-mouse-to-focus (mode center-xy, center-xy-always) | pointer to the focused window | input.rs | partial | `cursorFollowsFocus` bool: no mode choice | cursorFollowsFocus |
| workspace-auto-back-and-forth | | input.rs | done | see section 4 | workspaces |
| mod-key, mod-key-nested | | input.rs | partial | fixed to Meta | - |
| disable-power-key-handling | | input.rs | n/a | Plasma | - |
| keyboard (xkb, repeat, numlock, track-layout), touchpad, mouse, trackpoint, trackball, tablet, touch, scroll-factor | device settings | input.rs | n/a | Plasma System Settings | - |

## 7. Window rules (`window-rule {}`)

Klass's rules are the JSON list `windowRules` (Window Rules tab); the niri importer fills it from `window-rule` blocks. A block
without `match` lines applies to every window, several `match` lines become one Klass rule each. All matching rules are merged in
order and the last one that sets a property wins (niri's `ResolvedWindowRules::compute`).
`appId` and `title` are niri's regexes: Rust `regex` syntax, matching anywhere in the app id (resource class) and title
(rules/RustRegex.ts translates inline flags, `\A`, `\z`, `(?P<n>)`, `\x{..}`, POSIX classes, `\pL` and punctuation escapes; class
intersection and `\b{..}` are errors, which drop the rule with a log line). Klass's older `class` and `caption` match the whole string.

Matchers (`match` / `exclude`, window_rule.rs; window/mod.rs `window_matches`):

| Item | niri behaviour | niri source | Status | Klass | Test |
|---|---|---|---|---|---|
| app-id, title (regex, matches anywhere) | | window_rule.rs `Match` | done | `appId`, `title` (and the older whole-string `class`, `caption`, which also match `resourceName`) | rules/RustRegex, rules/WindowRuleEnforcer, windowRules |
| is-active, is-focused, is-floating | not for a window that is still opening | window/mod.rs | done | rules/WindowRuleEnforcer.ts `RuleMatcher`; opening windows get false (floating, active, focused) | windowRules |
| is-active-in-column | true for an opening window | window/mod.rs `is_active_in_column` | done | `isActiveInColumn`, ClientManager.ts `isActiveInColumn` | windowRules, rules/WindowRuleEnforcer |
| is-urgent | | window/mod.rs | done | `isUrgent`: KWin `demandsAttention` (and its signal) | windowRules |
| is-window-cast-target | | window/mod.rs | impossible | KWin does not tell which windows are screen cast targets, so `is-window-cast-target=true` never matches and `=false` always does | rules/WindowRuleEnforcer |
| at-startup (first 60 s) | | niri.rs | done | `atStartup`: 60 s after Klass started (not after a settings reload); the rules are evaluated again when they are over | windowRules |
| Multiple match / exclude lines, no match line = every window | | window/mod.rs | done | `exclude` list; importer | rules/WindowRuleEnforcer, NiriImport |
| Rules are evaluated again when title, app-id, focus, active window of the column, floating state or urgency change | | window/mod.rs `recompute_window_rules`; niri.rs `refresh_window_rules` | done | `ClientManager.refreshRules` (after every action, only when a rule uses a dynamic matcher; on caption, class and urgency signals) | windowRules |

Properties:

| Item | niri behaviour | niri source | Status | Klass | Test |
|---|---|---|---|---|---|
| open-floating (and false) | false tiles a window that has a parent or a fixed height | window/mod.rs `compute_open_floating` | done | `tile: false/true` | windowRules |
| Windows that open floating without a rule | a window with a parent (dialog) or a fixed height (min height = max height after the min/max-height rules) | window/mod.rs | done | WindowRuleEnforcer.shouldTile: transient or modal windows float, `hasFixedHeight` floats the rest. KWin's own X11 window types (utility, splash, ...) also float, niri has no such types | windowRules, rules/WindowRuleEnforcer |
| default-column-width, default-window-height | `{}` lets the window pick | window/mod.rs; workspace.rs `resolve_default_width` | done | `width`, `height` (`""` is the empty block) | windowRules |
| open-fullscreen (and false) | false refuses the window's own request | handlers/xdg_shell.rs | done | `fullscreen` | windowRules |
| open-maximized | the new column opens at the full width (maximize-column goes back) | xdg_shell.rs | done | `maximized`; Column.widthBeforeMaximize | windowRules |
| open-maximized-to-edges | | xdg_shell.rs | done | `maximizedToEdges` | windowRules |
| open-focused | false: the window opens without the focus | compositor.rs | done | `focused`: the focus goes back to the window that had it, or to the new one for `true` | windowRules |
| open-on-workspace | by name | xdg_shell.rs | done | `workspace`: the desktop with that name, a named desktop before another one (`world.dynamicDesktops.findByName`). A window on a desktop that is not the current one does not take the focus (unless open-focused true) | windowRules |
| open-on-output | | | n/a | Klass has one layout for all screens; the importer lists it | - |
| on-xdg-activate (ignore, set-urgent, focus) | | | impossible | KWin's focus stealing prevention decides, a script cannot tell an activation request from a click | - |
| min-width, min-height, max-width, max-height | applied on top of the client's own limits; a fixed height (min = max) makes a tile fixed | window/mod.rs `apply_min_size`, `apply_max_size`; scrolling.rs | done | `minWidth`, ..., ClientWrapper `getMinWidth` etc. used by Column.ts; floating windows are fitted at open | windowRules |
| default-column-display | tabbed for the column the window opens | scrolling.rs | done | `columnDisplay` | windowRules |
| default-floating-position (x, y, relative-to) | | floating.rs `stored_or_default_tile_pos` | done | `floatingPosition`; ClientManager.floatingPositionIn | windowRules |
| opacity, toggle-window-rule-opacity | opacity applies to the window; the action turns it off and on for the focused window | tile.rs; binds.rs | done | `opacity`: KWin's window opacity (multiplied with offScreenOpacity); `window-toggle-rule-opacity` | windowRules |
| focus-ring / border / shadow / tab-indicator rules | per-window overrides of the global options | window_rule.rs; tile.rs | done | the rules are merged per window (colour replaces gradient and the other way round) and given to the effect with `setWindowDecorations(id, rule)` (Klass.ts) | windowRules, decorations |
| geometry-corner-radius | per window | layout/mod.rs | partial | same channel, one radius per window; niri's four corners give their largest one (the effect's corner shader and ring have one radius). A rule without match lines is the global `cornerRadius` | windowRules |
| clip-to-geometry | clips the window to its rounded corners | tile.rs | partial | the effect clips every window that has a corner radius, whether the rule says so or not; the importer accepts the property | - |
| draw-border-with-background, baba-is-float | border or ring drawn as a rectangle under the window; the window bobs up and down | tile.rs update_render_elements, bob_offset | done | border or ring fills under the window (default: only for a window without a KWin title bar, niri: without SSD); baba bobs by output height/96, period 3.6 s, like niri on every window with the rule | NiriImport, windowRules |
| tiled-state | tells the window it is tiled (xdg_toplevel tiled_left/right/top/bottom), so it draws square corners and no shadow | utils/mod.rs update_tiled_state | done | the decorations effect sets the four states on every window it decorates, floating ones too like niri, and clears them when the setting or Klass is off; a window the user put in a KWin tile keeps KWin's states; X11 windows have none. Rule `tiledState`, setting `tiledState` (the importer turns it on with prefer-no-csd, as niri does) | NiriImport, windowRules |
| scroll-factor, pinch-sensitivity | | window_rule.rs | n/a | Plasma's input settings; KWin has no per-window scroll scaling. The importer lists them | - |
| variable-refresh-rate | | window_rule.rs `VrrRule` | n/a | Plasma's display settings (adaptive sync is per output); the importer lists it | - |
| block-out-from (screencast, screen-capture) | | | impossible | KWin offers no per-window exclusion from screen casts | - |
| tiled-state | tell the client it is tiled | | impossible | KWin does not expose xdg tiled states to scripts | - |
| background-effect (blur, xray, noise, saturation) and top-level `blur {}` | | appearance.rs | impossible | the blur effect is Plasma's and has no per-window script API | - |
| popups { opacity, corner-radius, background-effect } | | window_rule.rs `PopupsRule` | impossible | KWin draws popups itself | - |
| Rule order: later rules win, merged | | window/mod.rs | done | `WindowRuleEnforcer.resolve` | rules/WindowRuleEnforcer |
| Klass-only rules: `tile`, class lists, `columnWidthRules`, defaults for Plasma's windows | | | n/a | config/definition.ts | windowRules |

The look fields of a rule (`cornerRadius`, `focusRing`, `border`, `shadow`, `tabIndicator`, with the colour and gradient strings of
the settings) are those of `WindowDecorationRule` in Klass.ts; the window's merged ones go to the effect with `setWindowDecorations`.

Layer rules (layer_rule.rs): **n/a**, layer-shell surfaces are managed by KWin and Plasma.

## 8. Floating windows

| Item | niri behaviour | niri source | Status | Klass | Test |
|---|---|---|---|---|---|
| Floating always above tiled; own focus layer; layer-bound focus keys | | wiki Floating-Windows; floating.rs | done | `floatingKeepAbove` / `tiledKeepBelow`; World.ts `doFocusLayered` | floatingKeys, layering, leaveUntiled |
| Move floating windows by keys (50 px) | | floating.rs `move_by` | partial | keys move by 50 px; Klass clamps to the work area, niri does not | floatingKeys |
| Resize floating windows by keys, preset sizes, centre-window | | floating.rs | partial | set-column-width etc. do not act on floating windows | floatingKeys |
| New floating window size from rule, centred | | floating.rs `new_window_size` | done | ClientManager.ts `applyOpenRules` | windowRules |
| Full-screen / maximize of a floating window goes into the grid and returns | | wiki Fullscreen-and-Maximize | done | Floating.ts, Tiled.ts | fullScreenToggle, leaveUntiled |
| Floating windows keep position per desktop on reload | | | done | state save in ClientManager.ts | stateReload |

## 9. Gestures, misc config

| Item | niri behaviour | niri source | Status | Klass | Test |
|---|---|---|---|---|---|
| animations off / slowdown | global | animations.rs `Animations` | done | `animationsOff`, `animationsSlowdown`; every effect scales its time by 1 / slowdown and `off` ends every animation at once; imported | NiriImportAnimations |
| Per-animation `off`, spring (damping-ratio, stiffness, epsilon), easing (duration-ms, curve) for workspace-switch, window-open, window-close, horizontal-view-movement, window-movement, window-resize, overview-open-close | | animations.rs | done | one text per animation (`animWindowOpen` and the others, defaults niri's), on the Animations tab; read by the effects from kwinrc (common/AnimConfig.h); both importers write it the way niri decodes a node; niri's limits apply | NiriImportAnimations, gestureScroll |
| Overlay animations: open, close, movement, resize | | (Klass only) | done | `animOverlayOpen`, `animOverlayClose`, `animOverlayMovement`, `animOverlayResize`, on the Animations tab in the Overlays group; apply to overlay windows: layer-shell overlays and borderless full-screen keep-above windows such as GPU Screen Recorder's UI (it can also run through XWayland), but not Plasma's panels, wallpapers, KRunner, notifications or OSDs; FX motion/MotionEffect.cpp uses `overlayWindow()`, layout and settings page have the fields; niri imports neither. Set `animOverlayOpen=linear 150` to replace the window-open spring for overlays; `overlayFadeOnly` (on by default) makes overlays fade in and out over the whole open/close animation without scaling, and turning it off restores the scale. Overlays are left out of the overview's layout (so opening one while leaving the overview does not join the overview's closing spring); if one opens while the overview is still running, klass_motion holds it until the overview hands the screen back and then plays its own open animation | - |
| animations `custom-shader` (open, close, resize) | | animations.rs | missing | feasible in the effects (GLSL) but niri's shader contract differs from KWin's | - |
| config-notification / exit-confirmation / screenshot-ui / recent-windows-close animations | | animations.rs | n/a | no such UI: the importers skip them with a reason (KWin scripts have no config reload notice, Klass has no exit confirmation, the screenshot UI is Spectacle's, Alt+Tab is KWin's) | NiriImportAnimations |
| prefer-no-csd | server-side decorations | lib.rs | partial | `hideTitlebars` hides title bars on tiled windows (default on); does not ask clients to drop CSD; the tiled state niri sends with it is `tiledState` (see tiled-state) | hideTitlebars |
| cursor { xcursor-theme, size, hide-when-typing, hide-after-inactive-ms } | | misc.rs | n/a | Plasma | - |
| hotkey-overlay { skip-at-startup, hide-not-bound } | | misc.rs | done | `hotkeyOverlaySkipAtStartup` (default on: Klass shows the overlay once, at its first start; the overlay's "Show at startup" box sets it too), `hotkeyOverlayHideNotBound` | NiriImport |
| screenshot-path, clipboard, config-notification, environment, xwayland-satellite, spawn-at-startup | | misc.rs | n/a | | - |
| recent-windows (alt-tab MRU UI: debounce, open-delay, highlight, previews, binds) | | recent_windows.rs; ui/mru.rs | n/a | KWin's Alt+Tab is Plasma's; `focus-window-previous` covers the quick toggle | nirActions |
| switch-events (lid, tablet mode) | | wiki Configuration:-Switch-Events | n/a | Plasma power management | - |
| outputs (mode, scale, transform, position, vrr, focus-at-startup) | | output.rs | n/a | Plasma Display settings | - |
| debug {} options (all 22) | renderer / DRM / pipewire switches | debug.rs | n/a | none apply to KWin | - |
| IPC (`niri msg`, event stream) | | wiki IPC | n/a | | - |
| Accessibility, screencasting, xwayland, layer-shell wiki pages | | wiki | n/a | KWin / Plasma | - |
