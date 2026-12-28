# Klass Zen Handoff

Last updated: 2026-12-23 22:45 local

## Where things live

- Source of truth (git repo `~/Projects/kiri`, uncommitted changes):
  `~/Projects/kiri/extras/zen`
- Mirrored copy:
  `~/Projects/zen-klass`
- Installed Zen profile:
  `~/.config/zen/8vivh5ym.Default (release)`
- Installed extension XPI:
  `<profile>/extensions/klass-zen@local.xpi` (manifest version 1.2.0)
- Native messaging host (Rust, Python fallback):
  `~/.local/lib/zen-klass/zen_klass_host`
  manifest: `~/.mozilla/native-messaging-hosts/zen_klass.json`
- Zen Internet XPI patch backup:
  `~/.local/share/klass-zen/extension-backups/{91aa3897-2634-4a8a-9092-279db23a7689}.xpi`
- Installed watcher helper + bridge:
  `~/.local/lib/zen-klass/tools/install_helper.py`
  `~/.local/lib/zen-klass/tools/bridges/zen-internet-bridge.js`
- Systemd user watcher:
  `~/.config/systemd/user/klass-zen-extension-watch.{path,service}`
  enabled path unit re-patches Zen Internet when its XPI changes.

Install / update:

```bash
/home/nick/Projects/kiri/extras/zen/install.sh \
  '/home/nick/.config/zen/8vivh5ym.Default (release)'
```

Then sync mirror:

```bash
cp -a /home/nick/Projects/kiri/extras/zen/. /home/nick/Projects/zen-klass/
```

**Restart Zen** to load a changed extension XPI. The running Zen process is not restarted by install.sh.

## Current architecture

Klass Zen no longer uses Midnight Lizard. `midnight.js` and
`tools/bridges/midnight-lizard-bridge.js` were removed; do not restore them.

### Features

1. Transparency toggle (`Alt+Shift+T` / toolbar) via `browserSettings.contextMenuShowEvent`
   -> userChrome.css `@media -moz-pref("ui.context_menus.after_mouseup")`.
2. Built-in Klass page recolouring engine (`content.js`), driven by palette in
   `browser.storage.local` key `klassZen`.
3. Native messaging host (`native/zen_klass_host.rs`, `.py` fallback) reports live
   Klass palette and follows `<MODE>_GLASS_ENABLED` from `~/.local/bin/klass`
   (falling back to kwinrc Glass state).
4. Zen Internet bridge is an explicit opt-in (`install.sh --with-zen-internet-bridge`)
   that patches its XPI; the default install keeps signature enforcement on and does
   not touch third-party XPIs.

### Files

- `manifest.json`: MV2, background `["background.js"]`, content script
  `content.js` on `<all_urls>` at `document_start`, all frames.
- `background.js`: native host connection, transparency state, palette state,
  page engine sync, Zen Internet bridge control (`sendExternal`,
  `ZEN_INTERNET_EXTENSION_ID`), `klassWaitSettled` coordination.
- `content.js`: fast lightweight page engine:
  - batch read phase (getComputedStyle) -> write phase (inline `!important` styles);
  - only elements with non-transparent backgrounds / non-inherited text colours /
    visible borders get inline overrides;
  - skips media/player/SVG/cinematics subtrees;
  - MutationObserver for dynamically added nodes;
  - maps all backgrounds into palette `bg`/`surface`/`raised` lightness band and
    palette bg hue/saturation; links always use palette link hue with muted
    saturation and contrast against actual element bg;
  - hides YouTube ambient mode (`#cinematics*`, ambient backdrop/canvas classes);
  - temporarily disables `#zeninternet-styles` via `CSSStyleSheet.disabled`
    while reading computed styles, so Zen Internet transparency CSS does not make
    Klass think surfaces are transparent;
  - processes each full theme pass synchronously (no chunking) so the read/write
    pair does not flicker;
  - `klassWaitSettled` runtime message resolves once current storage state is
    applied/settled;
  - `clearTheme()` restores saved inline style values and removes injected style.
- `options.html/css/js`: Klass page engine enabled checkbox (`pageEngine: klass|off`),
  transparent-mode option (label: "Also theme Zen Internet pages while transparent"),
  palette swatches/mode, Zen Internet bridge status.
- `tools/bridges/zen-internet-bridge.js`: external-message bridge:
  `klassDisableStyling`, `klassRestore`, `klassGetStyledHosts`, `klassStatus`.
  `klassDisableStyling`/`klassRestore` await Zen Internet's `refreshAllTabs()`
  before resolving. `klassGetStyledHosts` derives hosts from ZI settings
  (`whitelistStyleMode` -> `skipThemingList`; otherwise styles/mappings).
- `tools/install_helper.py`:
  - packages extension (no MT files);
  - applies profile `userChrome.css` / `user.js` blocks;
  - default profile setup writes only safe userChrome/user.js prefs (signature
    enforcement stays on) and cleans legacy watcher/patch artifacts;
  - opt-in bridge commands: patches Zen Internet XPI (bridge + manifest, removes
    META-INF), backs up/restores original XPI, and can install explicitly requested
    watcher units with safely quoted paths;
  - subcommands: `profile`, `package`, `apply-profile [--allow-unsigned]`,
    `undo-profile`, `patch-extensions`, `unpatch-extensions`, `install-watch`,
    `uninstall-watch`, `register-host`, `unregister-host`.
- `install.sh` / `uninstall.sh`: default install sets up extension, profile files and
  native host and cleans legacy ZI patch/watcher; `--with-zen-internet-bridge` opts in
  to the legacy ZI patch. Uninstall removes those and restores ZI XPI if patched.
- `native/zen_klass_host.rs` + Cargo.toml, `native/zen_klass_host.py`: palette/host.
- `userChrome.css`: opaque window override block.

## Intended behavior matrix

- **Opaque mode (transparency off)**
  - Klass page engine active on all pages.
  - Zen Internet styling paused (bridge `klassDisableStyling`).
  - Transition glass -> opaque:
    1. content scripts see state `transparent=false` and apply Klass theme
       while ZI stylesheet is still present (read phase ignores ZI stylesheet);
    2. background waits for tabs via `klassWaitSettled` (bounded timeout), rechecks
       state, then disables Zen Internet;
    3. ZI removes its CSS only after Klass inline theme is in place.
- **Glass mode (transparency on), default `themeWhenTransparent=false`**
  - Zen Internet styling restored on its own hosts (profile currently ZI
    whitelist = `reddit.com`, `github.com`; verify live storage if needed).
  - On ZI-styled hosts: Klass engine clears live.
  - On all other hosts (e.g. YouTube): Klass engine stays active and continues
    matching the system palette. Same-palette transitions do not clear/reapply.
  - Background queries ZI hosts while paused, restores ZI, then publishes
    `zenInternetHosts` / `zenInternetAll`; stale sync results are guarded.
- **Glass mode + `themeWhenTransparent=true`**
  - Klass engine takes priority on all pages including ZI hosts; ZI paused.

## Important bugs already fixed (do not regress)

1. ML old integration removed completely; no ML dependency/patch/watcher.
2. Custom engine performance: batch read/write, skip media; avoids ML
   layout thrashing/delays.
3. Video player boxes: video player subtree and ambient mode are skipped/hidden.
4. Links: use palette link hue/sat with contrast relative to element bg; no
   site cyan/blue links; foreground chooses dark/light based on palette direction.
5. Dark pages: backgrounds normalized to palette bg/surface/raised band (no dark
   header/teal/green survivors on light palettes).
6. Glass/opaque live transitions:
   - stale host list/order fixed;
   - ZI bridge waits for refreshAllTabs;
   - ZI detached style node bug fixed by installer patch;
   - content engine disables ZI stylesheet during style reads;
   - background waits `klassWaitSettled` before clearing ZI;
   - content `update()` preserves inline theme if active and same palette.

## Known caveats / things to watch

- By default Zen Internet is not modified and signature enforcement is unchanged.
  Only `install.sh --with-zen-internet-bridge` patches it and writes
  `xpinstall.signatures.required=false` / `extensions.autoDisableScopes=0` to the
  managed `user.js` block; re-run `patch-extensions` after ZI updates (no automatic
  watcher is installed). Without the opt-in, `zenInternetBridge` is unavailable;
  Klass engine still works and styles all pages itself.
- If user enables `themeWhenTransparent`, ZI is paused in glass too.
- Current installed extension mtime ~22:44; running Zen process may predate it.
  Restart Zen after changes.
- Source changes in `~/Projects/kiri/extras/zen` are uncommitted in git. Mirror
  `~/Projects/zen-klass` was manually synced; keep both in sync if editing.
- Temp test artifacts under `/tmp/opencode` were cleaned. Bootstrapping headless
  tests: copy profile, run Zen with `--headless --no-remote --marionette`, fake
  `HOME` with `.config/kwinrc`, `.local/state/klass/schedule`, `.local/bin/klass`, and
  `.mozilla/native-messaging-hosts/zen_klass.json`, then use Marionette to
  navigate and toggle `GLASS_ENABLED` in fake `klass` script.

## Quick next-session checks

```bash
cd /home/nick/Projects/kiri && git status --short extras/zen
cat ~/.local/state/klass/schedule; cat ~/.local/state/klass/zen-transparency
systemctl --user status klass-zen-extension-watch.path --no-pager
node --check /home/nick/Projects/kiri/extras/zen/content.js
node --check /home/nick/Projects/kiri/extras/zen/background.js
python3 -m py_compile /home/nick/Projects/kiri/extras/zen/tools/install_helper.py
```

If the user reports another live transition issue, inspect:
`background.js` `syncPageTheme()`, `content.js` `shouldTheme()/update()/applyTheme()/clearTheme()`,
and ZI bridge `klassDisableStyling()/klassRestore()`/`getOrCreateStyleEl` patch.
