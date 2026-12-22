# Handoff: create a new desktop by dragging beyond the overview

## Task

In the Klass overview, dragging a window above the first desktop or below the last desktop should offer to create a new desktop.

- Dragging past the first/last desktop should meet resistance (like dragging a tiled window out of the grid: the held tile trails the pointer with rubber-band resistance rather than moving 1:1).
- Pulling far enough past the edge should animate a new desktop into existence as a provisional/preview desktop.
- If the window is dropped there, create the real desktop and put the window on it.
- If the window is dragged back towards the existing desktops before it is dropped, cancel the creation: the preview collapses/animates away and no real desktop is created.
- Works for both tiled and floating windows being dragged in the overview.
- Must coexist with the existing overview drag-and-drop edge-workspace scrolling (`dnd-edge-workspace-switch`) and the normal overview insert hint/drop handling.

## Repo / environment

- Repo: `/home/nick/Projects/klass`
- **Preserve the many existing uncommitted worktree changes** (prior tasks: overview effects, desktop removal/button, focus-follows-mouse, edge scroll, height/full-screen fixes, theme/glass/rounded work, translations, tests). Do not reset or overwrite unrelated files.
- Do not restart `plasma-kwin_wayland.service` from inside the session; that previously caused nested-Wayland/login freezes. Build/test safely instead.
- Node is not in the default PATH. A usable Node exists at `/tmp/opencode/node/bin` (and a small `pnpm` shim in the same directory from the previous session). Run TS tests with:
  `PATH=/tmp/opencode/node/bin:$PWD/node_modules/.bin:$PATH ./run-ts.sh ./src/tests '<pattern>'`
  (`^Fuzz` for fuzz tests; omit pattern for the full suite). C++ build dir from previous work: `/tmp/opencode/klass-build` (cmake/ninja configured against current `effect-cpp`); or reconfigure a fresh temp build dir with `cmake -S effect-cpp -B <dir> -G Ninja -DCMAKE_BUILD_TYPE=Release`.
- Previous task built and copied plugins/script into `~/.local/lib/qt6/plugins/kwin/effects/...` and `~/.local/share/kwin/scripts/klass/contents/code/main.js`; update those after changes if installing for local testing.

## Current relevant implementation

### Overview QML / effect

- `effect-cpp/overview/qml/Main.qml` is the scene and owns the drag interaction:
  - Dragging state: `dragWid`, `dragFloating`, `dragX`, `dragY`, `grabbed`, `pressOn` / `pressMoved` / `startDrag` / `dropHeld` / `abandonDrag` / `cancelDrag`.
  - `pressMoved` already has the tiled-window rubber-band feel: `moveThreshold` (256 layout px scaled by zoom) and `f = 0.5 + 0.5 * Math.min(1, dist / thr)` for the held tile's offset. Reuse/adapt that model for resistance beyond the first/last desktop.
  - `insertTarget(d, cur, dragWid)` computes the tiled drop target within an existing desktop; `updateHint()` derives `hint` from `dragY`/`desktopAt()` and publishes `effect.setDrag` / `effect.setDropTarget` for other outputs. There is no provisional new-desktop target today.
  - `dropHeld()` dispatches tiled drops via `effect.dropWindow(wid, h.did, h.col, h.tile, outName)` and floating drops via `effect.dropFloating(wid, desktopId, x, y, outName)`. A drop with no target cancels the drag.
  - Overview layout comes from `lay.desktops[]` (`id`, `scroll`, `gapH`, `gapV`, `area`, `cols`, `floats`, `empty`). Helpers: `wsW`, `wsH`, `wsY(i)`, `gap`, `zm`, `wsIndex`, `desktopAt(y)`.
  - Existing top/bottom edge drag timer `dndEdge` calls `effect.dndEdgeWorkspace(...)` near screen top/bottom (`dndEdgeWorkspaceSwitchTriggerHeight`); coordinate this carefully with the new “past first/last desktop” gesture so both don’t fire together unexpectedly.
  - Existing desktop removal UI (previous task) is a Meta-held `x` button in each empty desktop row; `effect.metaHeld` is already exposed. Existing row delegates use KWin `VirtualDesktopModel`; a provisional desktop row is not a real KWin desktop yet.
- `effect-cpp/overview/OverviewEffect.cpp/.h` bridges QML to the script through queued events:
  - `dragStarted` queues `{"t":"dragstart","w":...}`; `dropWindow` queues `{"t":"drop",...}` (sets `m_noCloseUntil`); `dropFloating` queues `{"t":"dropf",...}`; `removeDesktop` queues `{"t":"remove","d":...}`.
  - `setDrag`/`setDropTarget` hold cross-output drag state (`m_drag`, `m_dropTarget`).
  - `applyLayout` consumes the layout JSON, animates workspace rows (`startWorkspace`), and updates `m_ws`/`m_scrolls`.
  - `poll()` drains the event queue to the script; the script sends layouts back via `setLayout`.
- `effect-cpp/common/NiriAnim.h`, `AnimConfig.h` provide animation specs (`workspaceSwitch`, etc.) if a C++ preview animation is needed.

### Script side

- `src/lib/world/Overview.ts`:
  - `buildOutputLayout()` builds `desktops[]` from `Workspace.desktops` and `desktopManager`, including the `empty` flag (`dynamicDesktops.hasNoWindows`).
  - `poll()` applies effect events; `apply()` handles `activate`, `goto`, `remove`, `scroll`, `focuscol`, `dragstart`, `dragend`, `drop`, `dropf`.
  - `endDrag()` calls `clientManager.overviewDragEnd()` (restores a held tiled window after `dragstart`).
  - Events include `event.o` (output name); map output as `eventOutput(event)`.
- `src/lib/world/DynamicDesktops.ts`:
  - `emptyDesktopNextToCurrent(below)` creates a desktop next to current and returns its index (uses `Workspace.createDesktop`, `renumber`, `reserved` for 3 s); `removeDesktop(kwinDesktop)` removes an existing one; `publishRows()` calls `setDesktopRows(count)` lazily in `update()` so KWin rows match desktop count.
  - `syncNamed`, `cleanup`, `removeExtraTrailing`, `removable`, `reserved` protect/handle dynamic desktop creation/removal. New desktop creation for this feature should set a reservation or ensure the drop moves the window immediately so dynamic cleanup does not delete it; prefer creating at index 0 for above / `Workspace.desktops.length` for below and mark as reserved/occupied as appropriate.
  - Desktop names use `DynamicDesktops.freeName()` and `renumber()`.
- `src/lib/world/ClientManager.ts`:
  - `overviewDragStart(kwinClient)` detaches a tiled window from its column temporarily (keeps layout showing it via `Overview.dragged`), `overviewDragEnd()` cancels/restores it.
  - `overviewDrop(kwinClient, kwinDesktop, column, tile, outputName)` drops a tiled window into an existing desktop layout; `overviewDropFloating(kwinClient, kwinDesktop, x, y, output)` moves a floating window to a desktop.
  - `Tiled.moveWindowToGrid` is publicly accessible now.
- `src/lib/layout/Window.ts` / `Column.ts` / `Grid.ts` hold layout; dynamic layout changes trigger `Desktop.arrange()` and UI updates.
- `src/tests/flows/overview.ts` has existing overview tests (layout JSON, drops, floating drops, removal). `src/tests/flows/dynamicDesktops.ts` and `workspaces.ts` cover desktop creation/removal/clamping. `docs/niri-parity.md` notes the overview “drop between workspaces: new workspace” is still partial/not done; update relevant rows after implementing.

## Suggested design / notes

- Keep the provisional new desktop primarily in the overview scene/QML (derived preview row instead of creating a real KWin desktop during hover), so dragging back can cancel cleanly with no `Workspace.createDesktop`/`removeDesktop` side effects. On drop, send a script event that creates the real desktop (index 0 or end, using `freeName`/reserved) and places the dragged window there; send a fresh layout back.
- Alternatively, if the script must create early for layout/effect coordination, ensure cancellation removes it and doesn’t trip cleanup/reservation; avoid visible pop/jump and verify no race with `DynamicDesktops.update()`.
- Resistance/animation: beyond the first/last desktop, have the held tile lag with a rubber-band offset (similar to `pressMoved` `moveThreshold`/factor). Once a pull threshold is crossed, animate the provisional desktop row open (and shift/push the existing stack as needed); returning inside the threshold animates it closed and cancels the creation hint. Reuse `NiriAnim` specs / effect animation clock where possible.
- Clearly define edge geometry: dragging a window above the top of the first desktop vs below the bottom of the last visible desktop (including the backdrop gaps), not merely hitting the screen edge; reconcile with `dndEdge` workspace scrolling so an intentional edge-scroll among existing desktops still works and the new creation affordance only appears past the ends.
- Handle both tiled and floating dragged windows, multi-output layouts (`outName`, `foreignDrag` between outputs), and the existing `hint`/insert-hint behavior (don’t leave a stale insert hint on an existing row when targeting a new desktop).
- When a drop creates a desktop and moves a window, ensure existing dynamic desktop invariants (empty trailing desktop, removal cleanup, reserved ids, rows reflow via `setDesktopRows`, `renumber`) hold. For tiled windows moving out of a column, preserve/close the source column correctly; for floating windows preserve geometry/float state and clamp as existing `dropf` does.
- Add/adjust TS tests in `src/tests/flows/overview.ts` (and possibly `dynamicDesktops.ts`) covering:
  - drop above first desktop / below last creates a desktop at the correct end and moves the window there;
  - returning/cancelling before drop leaves `Workspace.desktops` unchanged;
  - no creation when dropping back on an existing desktop;
  - tiled and floating drags;
  - coexistence with existing desktop remove/create and overview edge-scroll behavior;
  - update any affected existing overview/dynamic desktop tests and docs.
- QML-only animations may not be unit-testable in TS; verify with `qmllint` (`/usr/lib/qt6/bin/qmllint -I /usr/lib/qt6/qml effect-cpp/overview/qml/Main.qml`) and, if possible, safe nested KWin/manual checks without restarting the live compositor. Rebuild `klass_overview`/`klass_desktop_switch`/script and run full JS tests + eslint + i18n-check before finishing.
