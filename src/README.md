# Klass tiling engine (`src/`)

This is the TypeScript implementation of Klass's scrolling tiling window manager. It is written against KWin's
QML/JavaScript environment, compiled into `package/contents/code/main.js`, and loaded by the KWin script package.

The design follows niri's layout model closely; the scripts are intentionally split into small, testable modules
rather than being written directly in QML.

## Layout of the source

| Path | Role |
|---|---|
| `main/main.ts` | Entry point: loads config/state and constructs `Klass`. |
| `lib/Klass.ts` | Top-level glue: config loading, saved state, persisting/restoring layout between runs, keybinding setup, effect channel flushing and the QML bridge. |
| `lib/world/` | Runtime state: `World` owns desktops, clients, focus, gestures, overview integration, dynamic desktops and edge scrolling. `ClientManager`, `DesktopManager`, `Clients`, `ClientWrapper` and `clientState/*` model how windows move between tiled, floating, pinned, docked, minimized and shell states. |
| `lib/layout/` | Pure-ish layout model: `Desktop` (a scrolling strip), `Grid` (columns), `Column`, `Window`, `LayoutConfig`, `Range`. Handles widths, focus order, scroll positions, sizing and per-desktop layout profiles. |
| `lib/behavior/` | Layout policy pieces: column resizing (`ContextualResizer`, `RawResizer`), scroll clamping (`CenterClamper`, `EdgeClamper`), scrollers (`CenteredScroller`, `GroupedScroller`, `LazyScroller`, `OnOverflowScroller`), preset widths and size changes (`SizeChange`, `PresetWidths`). |
| `lib/rules/` | Window rules: `WindowRule`, `WindowRuleEnforcer`, `ClientMatcher`, `DesktopFilter` and a Rust-compatible regex shim (`RustRegex`). |
| `lib/keyBindings/` | Action registry (`Actions.ts`), binding definitions and parsing, and the loader that maps KWin shortcut config into actions. |
| `lib/gestures/` | niri-style touchpad/pointer gesture bindings (`GestureBinds.ts`) and routing. |
| `lib/config/` | Config schema/defaults (`definition.ts`) and typed loading/sanitizing (`config.ts`). |
| `lib/niri/` | Import of niri `config.kdl` layouts, animations and settings into Klass config (`import.ts`, `kdl.ts`). |
| `lib/world/Overview.ts` | Overview state driven by the compiled `klass_overview` effect: geometry, drag/drop, desktop creation and focus. |
| `lib/extern/` | Thin bindings to KWin, Qt, DBus, notifications and KGlobalAccel available inside the script. |
| `lib/utils/` | Collections, linked list, timers, signal manager, math helpers, scroll/gesture helpers, i18n and logging. |
| `lib/hotkeyOverlay/` | State for the QML hotkey overlay. |
| `generators/config/` | Generates `package/contents/config/main.xml` from `lib/config/definition.ts`. |
| `generators/docs/` | Generates keybinding documentation (BBCode, Markdown, formatted text). |

## How a frame is driven

1. KWin emits workspace/window signals; `World` updates the relevant `ClientManager` or `DesktopManager` state.
2. Layout changes flow through `Desktop`/`Grid`/`Column`; geometry is computed for each window, and focus/scroll
   adjustments are scheduled with `Delayer` objects to coalesce bursts.
3. The script tells the compiled effects what to draw. Settings and visual state (decorations config, gestures,
   ring config, opaque window lists, overview look, etc.) are sent as batched channels through `lib/Klass.ts`
   rather than per-event property writes.
4. Persistent state (desktop/column layout, focus, scroll positions) is saved in `Klass.saveState()` and passed
   back into `init(savedState)` when the script reloads.

Key concepts worth knowing before changing code:

- **`Desktop` is a strip, not a page.** Columns are positioned on an unbounded horizontal axis; the view scrolls
  and clamps around the focused column.
- **Columns are linked lists** in `Grid`; focus history, `previousFocusedColumn`, open/return-to state and view
  restore behavior are tracked explicitly to mirror niri.
- **Client state is a state machine.** `clientState/*` (`Tiled`, `Floating`, `Pinned`, `Docked`, `Shell`,
  `TiledMinimized`, `Manager`) decides how each window is laid out and painted and handles transitions such as
  tiling/floating, minimize or maximizing.
- **Everything visual is optional to the model.** The tiling engine does not depend on the compiled effects
  rendering successfully; it still keeps state and falls back to KWin's normal painting where applicable.
- **Tests run the same modules** under Node with mocks in `tests/utils/mocks/` and a fake clock
  (`timeControl.ts`), so most behavior is tested without a live compositor.

## Configuration and UI generation

`lib/config/definition.ts` is the single source of truth for KWin script config keys, defaults and types.
`make build` runs:

- `pnpm exec tsc -p ./src/main --outFile ./package/contents/code/main.js`
- `./run-ts.sh ./src/generators/config > ./package/contents/config/main.xml`
- `./tools/i18n-check.sh` and `./tools/i18n-build.sh ./locale`

The settings QML page (`package/contents/ui/config.ui`) is generated from the config definition by
`tools/gen_config_ui.py`; the full settings integration (Theme/Appearance/etc. pushed over the KWin script
configuration channels) lives in `package/contents/ui/main.qml` and the compiled KCM in `effect-cpp/config/`.

## Tests

Unit, flow and property tests live under `src/tests/`. They use a small custom test runner (`tests/utils/TestRunner.ts`)
and mocks for KWin, Qt, Workspace, notifications and timers.

```sh
./run-ts.sh ./src/tests                 # all tests
./run-ts.sh ./src/tests "^Layout"       # filter by test name (PATTERN)
make fuzz FUZZ_SEEDS=2000 FUZZ_STEPS=300
```

The `flows/` directory covers end-to-end layout scenarios (columns, focus passing, drag/floating, gestures,
overview, rules, window states, multi-monitor, per-screen desktops, niri action compatibility). `units/` covers
smaller pieces, and `fixtures/` holds niri configs and swipe traces used by tests. `make fuzz` replays seeded random
action sequences through the same world model to catch invariants and regressions; see `tools/stress/README.md`.

The generated `package/contents/code/main.js` is checked in for release packaging; do not edit it by hand.
