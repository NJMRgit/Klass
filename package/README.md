# Klass KWin script package (`package/`)

This folder is the KWin/Script package installed to `~/.local/share/kwin/scripts/klass` (or managed with
`kpackagetool6`). It contains the generated tiling engine, the QML shell pieces that need a KWin/QML environment,
and the generated config schema and settings page.

## Package layout

```text
package/
├── metadata.json                  # KPlugin metadata, script id "klass", main script ui/main.qml
└── contents/
    ├── code/main.js               # generated from src/ (do not edit by hand)
    ├── config/main.xml            # generated KConfigXT schema from src/lib/config/definition.ts
    └── ui/
        ├── config.ui              # generated settings page (tools/gen_config_ui.py)
        ├── main.qml               # QML base object exposed to the script; overlays and effects bridge
        ├── ConfigWatcher.qml      # debounced kwinrc change watcher
        ├── Edition.qml            # full build vs KDE Store "light" build flag
        ├── HotkeyOverlay.qml      # niri-style "Important Hotkeys" popup
        ├── KGlobalAccelBridge.qml # D-Bus bridge to kglobalacceld shortcuts
        ├── LightInstall.qml       # light-build prompt to install the full release
        ├── Panels.js              # stacking helpers so overlays respect panels
        ├── Ring.qml               # fallback focus ring window when effects are unavailable
        ├── SchemeColors.qml       # lazily loaded extra colour-scheme roles
        └── TabIndicator.qml       # fallback tab indicator window
```

## Runtime structure

- `contents/ui/main.qml` is the `X-Plasma-MainScript`. It creates the QML base object (`qmlBase`) that the compiled
  script interacts with, supplies Qt/KWin QML objects, hosts visual fallback overlays, and imports the built
  `contents/code/main.js`.
- The script initialises through `init(savedState)` in `main.js` (see `src/main/main.ts`), reads its settings from
  `kwinrc` through `KWin.readConfig`, and writes persistent tiling state back through KWin script config/state.
- Compiled effects are configured through properties the script sets on `qmlBase` (decorations, gestures, ring,
  overview and visual state channels). The same channels are batched and deduplicated in `src/lib/Klass.ts`.
- `Ring.qml` and `TabIndicator.qml` are plain QML fallback overlays used when the compiled decoration effect is not
  installed (for example the KDE Store light package or a failed build). The full build normally uses
  `klass_decorations` from `effect-cpp/src`.
- `KGlobalAccelBridge.qml` registers Klass's shortcuts in their own group in System Settings' Shortcuts page.
- `ConfigWatcher.qml` notices `kwinrc` writes and debounces; `main.qml` only reloads Klass when its own
  `[Script-klass]` values changed (unrelated kwinrc writes do not reload scripts).
- `Edition.qml` is patched to `light: true` in the `.kwinscript` build by `make package`; `LightInstall.qml` and
  `contents/tools/install-full.sh` then offer to download and install the full release.

## Generated files and build flow

Do not edit `contents/code/main.js`, `contents/config/main.xml` or `contents/ui/config.ui` directly. They are built
by `make build` from source:

- `contents/code/main.js` — `pnpm exec tsc -p ./src/main --outFile ...` from `src/` (see `src/README.md`).
- `contents/config/main.xml` — `./run-ts.sh ./src/generators/config`; key definitions, defaults, enums and types
  come from `src/lib/config/definition.ts`.
- `contents/ui/config.ui` — `python3 tools/gen_config_ui.py`; placement rules, labels, tooltips and effect-only
  filtering are documented at the top of `tools/gen_config_ui.py`. Shortcut pages come from
  `src/lib/keyBindings/definition.ts`. `make check-config-ui` (also run by `make test`/`make build`) regenerates
  the page to a temporary file and diffs it so it cannot drift from the definitions.
- Translations are checked/built by `tools/i18n-check.sh` and `tools/i18n-build.sh ./locale`.

## Packaging variants

`make package` produces two artifacts:

1. **Release tarball** (`klass_<version>.tar.gz`) — contains `package/`, `effect/`, `effect-cpp/`, `darkly-fork/`,
   `extras/`, theme scripts and the installer. This is the full version.
2. **KDE Store `.kwinscript`** — the light package without compiled effects or `kcm_klass.so`. `make package` runs
   `tools/store-config-ui.mjs` to remove effect-only rows from its copy of `config.ui`, changes the config module to
   KWin's generic scripted page, sets `Edition.light: true`, and bundles `tools/light/install-full.sh`.

The installer (`tools/install.sh`) installs the package directory and the compiled KCM; if the KCM is unavailable it
falls back to KWin's generic script settings page by rewriting the config module entry in the installed copy.
