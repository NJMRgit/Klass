# Klass Zen

This optional extra is bundled with Klass under `extras/zen/`. It is a Zen Browser extension
that:

- enables/disables Klass Zen theming and the native bridge from the toolbar
  button, options page or keyboard shortcut; disabling restores Zen's default
  styling and settings;
- recolours web pages with a fast, built-in Klass page engine driven directly
  by the active Klass palette;
- pauses Zen Internet's page styling while Klass owns pages so the two do not
  stack;
- reads the live palette and follows the active Klass theme's **Glass** switch
  through a small native messaging bridge.

## How the enable/disable toggle works

The toolbar button, options switch and `Alt+Shift+T` toggle Klass Zen itself.
When enabled, the extension connects its native bridge and follows the active
Klass theme's **Glass** switch; when disabled, it disconnects the bridge, clears
Klass page styles, restores Zen Internet, and asks Klass to return Zen's managed
palette/prefs to defaults.

While enabled, Zen stays configured for transparency:

    zen.widget.linux.transparency = true
    browser.tabs.allow_transparent_browser = true

The extension uses an official WebExtension API setting that maps to a normal
boolean pref (`ui.context_menus.after_mouseup` via
`browserSettings.contextMenuShowEvent`). A small `userChrome.css` block watches
that pref with `@media -moz-pref(...)` and paints `#main-window` opaque when
Klass is in opaque mode.

## Web pages

Page colouring is handled by the extension's built-in Klass page engine. It
uses the current Klass palette for backgrounds, text, links, borders, controls,
selection and scrollbars. The palette is derived from the active Klass theme
colours in `~/.config/kwinrc` (`OutlineColor` / `TintColor`) and refreshed
whenever Klass switches modes.

The main background colour preserves Klass's original semantics: the old dark
and light base surfaces are linearly blended by the opaque lightness level, so
mid-level backgrounds keep the mid-tone tint that matches the rest of the
desktop instead of brightening. Contrast is created on the elements themselves:
buttons, selection, controls and hover fills are tinted and placed away from
the main background, existing borders/outlines are strengthened, and text, dim
text, links and selection foregrounds are checked against every actual ground
(background, surfaces, controls, accent and selection), choosing black or white
and the best achievable contrast on mid-tone backgrounds. Links use readable
palette link tones (dark navy when body text is dark, light active-hue tints
when body text is light) and are underlined as a non-colour cue; visited and
hover states stay readable too.

Site backgrounds (including plain CSS gradients and translucent tonal fills) are
mapped into the palette's tinted surface band so large cards, sidebars and
description panels do not remain near-black or near-white, including content
inside open shadow roots. Detected cards/panels get the raised tinted surface
and a visible inset ring when they have no border. Form controls and shaped
buttons/pills/circular controls get the dedicated control fill and a visible
border/ring while plain text buttons are left unboxed. Page body backgrounds
use the main background colour directly.

The engine is designed to be fast on large pages:

- computed styles are batch-read before any inline styles are written;
- only elements that actually need overrides are changed;
- text colours are only written when an element overrides its parent colour;
- media and video-player subtrees are skipped;
- later DOM changes (elements added or attributes changed) are handled by a
  MutationObserver, with theme swathes coalesced through a debounced drain;
- a full theme pass reads and writes synchronously in one pass so a palette
  change never flashes native styles between clear and re-apply.

While Zen is **opaque**, the extension pauses Zen Internet's page styling so
the two do not stack and the Klass engine themes every page. While Zen is
**transparent**, Zen Internet keeps styling the pages it covers, and the Klass
page engine styles all the other pages so they still match the active system
theme. An option ("Also theme Zen Internet pages while transparent") makes the
Klass engine take priority there too and pauses Zen Internet.

## Install

    ./install.sh

The installer:

1. packages the extension and copies it to the active Zen profile's
   `extensions/klass-zen@local.xpi`;
2. adds the extension's managed block to `chrome/userChrome.css`;
3. adds the required theme/transparency prefs to `user.js`. Extension signature
   enforcement stays enabled; userChrome.css customisations require Zen's
   `toolkit.legacyUserProfileCustomizations.stylesheets` pref, and loading the
   locally built extension may require Zen's normal developer/side-loading
   opt-in;
4. builds the small Rust native-messaging host (`native/zen_klass_host.rs`, no crate
   dependencies, works offline) and installs it as `~/.local/lib/zen-klass/zen_klass_host`;
   if no Rust toolchain is available it falls back to the Python bridge `zen_klass_host.py`;
5. registers the `zen_klass` native messaging host in `~/.mozilla/native-messaging-hosts/`.

If an older version of this installer left a patched Zen Internet XPI, a systemd
watcher unit or the old `xpinstall.signatures.required` / `extensions.autoDisableScopes`
prefs in the managed `user.js` block, a normal install restores the original XPI,
removes the watcher and rewrites the managed block without those prefs.

### Optional Zen Internet bridge (explicit opt-in)

Pausing Zen Internet's own page styling while Klass's page engine runs previously
relied on rewriting Zen Internet's signed XPI. That is no longer done by default
because it disables extension signature verification in the whole profile and
silently modifies third-party signed code. If you explicitly want the old
behaviour, run:

    ./install.sh --with-zen-internet-bridge

This opt-in patches the installed Zen Internet XPI in place (adding the bridge
and removing its `META-INF` signatures), writes
`xpinstall.signatures.required=false` and `extensions.autoDisableScopes=0` into
the profile's managed `user.js` block, and keeps the original XPI in
`~/.local/share/klass-zen/extension-backups/` so `uninstall.sh` can restore it.
No systemd watcher is installed; re-run
`python3 tools/install_helper.py patch-extensions <profile>` after Zen Internet
updates. Without this opt-in, Klass's built-in page engine still themes pages and
the Zen Internet bridge is simply reported unavailable.

Restart Zen after installation. Then click the toolbar icon or press
`Alt+Shift+T` to enable or disable Klass Zen. Options (page engine toggle,
transparent mode theming, bridge status) are in the extension's options page.

## Uninstall

    ./uninstall.sh

Removes the extension, managed config blocks, native host and any legacy
watcher, and restores the original Zen Internet XPI from the backup directory if
it was patched. Restart Zen afterwards.

## Klass integration

Klass's `theme-integrate.py` applies Zen palette/prefs only while the extension
is installed, enabled in the Zen profile, and enabled via its toolbar/options
switch. If the extension is missing or disabled, Klass removes its managed
palette/prefs and returns Zen's settings to their defaults. The bridge follows
the active Klass theme's
`<MODE>_GLASS_ENABLED` switch in the Klass script (falling back to `kwinrc`'s
current Glass effect state) and switches the extension whenever that theme's
Glass setting changes. Manual toggles from the extension are remembered in
`~/.local/state/klass/zen-transparency` until the Glass switch changes again.
