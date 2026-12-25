# Klass technical documentation

This directory holds the deeper design notes that do not belong in the user-facing README. Screenshots and short
demo clips used by the root README live in [`screenshots/`](screenshots). For an overview of each source tree,
start with the README inside that folder:

- [`../effect-cpp/README.md`](../effect-cpp/README.md) — compiled KWin effects and settings page.
- [`../src/README.md`](../src/README.md) — TypeScript tiling engine and tests.
- [`../package/README.md`](../package/README.md) — KWin script package, QML UI and generated config.
- [`../tools/README.md`](../tools/README.md) — theme script, helpers and installer.
- [`../darkly-fork/README.md`](../darkly-fork/README.md) — Dorkly style fork notes and upstream Darkly build docs.
- [`../extras/README.md`](../extras/README.md) — Zen Browser and Yapfast integrations.

## Topic guides

- **[theme-constraints.md](theme-constraints.md)** — invariants for the theme helpers: opaque vs Glass switching,
  accent ordering, cached Klass Mono icons, alpha repairs, per-app contrast/surface targets and restore behavior.
  These are enforced by `make theme-test`.
- **[theme-kitty.md](theme-kitty.md)** — how the kitty/s2udio palette is generated, contrast targets, background
  blending, s2udio managed theme files and restore semantics.
- **[niri-parity.md](niri-parity.md)** — the feature-by-feature map between niri and Klass: layout, scrolling,
  focus, gestures, window rules, overview, animations and configuration import.
- **[handoff-overview-new-desktop.md](handoff-overview-new-desktop.md)** — implementation notes for overview
  drop targets, dynamic workspaces and floating drops.

## Architecture at a glance

Klass has three cooperating layers:

1. **KWin script (`package/`, built from `src/`)** owns the tiling model: columns, workspaces, focus, rules,
   keybindings, gestures and the overview scene state. It runs inside KWin's JavaScript environment and sends
   configuration/state channels to the compiled effects.
2. **Compiled KWin effects (`effect-cpp/`)** do the per-frame work that a script cannot: window decorations and
   focus rings, spring animations, overview rendering and blur, raw touchpad swipe delivery, desktop-switch
   animation and the bundled Glass / Rounded Corners effects. A widget-based KCM provides the Klass settings page.
3. **Theme tooling (`tools/` and `darkly-fork/`)** owns everything outside the tiling engine: Dorkly application
   style, color schemes, Plasma style, the KDE accent/icons, GTK, terminals, browsers, Steam/Yapfast themes,
   wallpapers and scheduling. `tools/klass` is the entry point a mode switch invokes.

## Testing map

| Layer | Command | Location |
|---|---|---|
| Tiling engine, layout, rules, gestures, overview flows | `./run-ts.sh ./src/tests` | `src/tests/` |
| Theme helpers and design invariants | `make theme-test` | `tools/test-theme-*.py`, `tools/test-theme-kde.sh` |
| C++ utility tests | `make test` or the test binaries in `tools/test/` | `tools/test/` |
| Stress / niri parity fuzzing | `make fuzz` | `tools/stress/README.md` |
| Swipe motion checks | `tools/swipe/README.md` | `tools/swipe/` |
| Package and version plumbing | `tools/test-*.sh` | `tools/` |

See the individual READMEs for build prerequisites and more detailed commands.
