# Klass Zen

This optional extra is bundled with Klass under `extras/zen/`. It is a Zen Browser extension
that:

- toggles Zen transparency on/off instantly from the toolbar button or a
  keyboard shortcut;
- applies the active Klass colour palette to web pages, in glass or opaque
  mode;
- reads the live palette and follows the active Klass theme's **Glass** switch
  through a small native messaging bridge.

## How the transparency toggle works

Instead of editing Zen's prefs, driving the Zen Mods settings UI in a
background tab, or rewriting another extension's IndexedDB while it runs, this
keeps Zen configured for transparency permanently:

    zen.widget.linux.transparency = true
    browser.tabs.allow_transparent_browser = true

The toggle then uses an official WebExtension API setting that maps to a normal
boolean pref (`ui.context_menus.after_mouseup` via
`browserSettings.contextMenuShowEvent`). A small `userChrome.css` block watches
that pref with `@media -moz-pref(...)` and paints `#main-window` opaque when it
is set. Everything happens in-process:

- the pref change restyles the browser chrome immediately;
- the extension stores the state in `browser.storage.local`, and content
  scripts update page CSS from `storage.onChanged`.

No background settings tabs, accessibility automation, restarts, or file
writes are needed for a toggle.

## Web pages

By default the content script only injects the Klass page theme while Zen is
**opaque**. While Zen is transparent, pages are left alone (so Zen Internet,
Transparent Zen, or the site's own styling keep working). An option
("Also theme pages while transparent") enables the palette in transparent mode
as well.

The opaque theme uses the current Klass palette for backgrounds, text, links,
controls, selection, scrollbars, code blocks, etc. It follows the mode's 0–100
opaque lightness slider: 0 is the dark palette, 100 the light palette and values
between blend the surfaces continuously (foregrounds stay readable on the
blended surfaces). YouTube gets a dedicated theme (it overrides its design
tokens and shell surfaces while leaving the video player and thumbnails
untouched) so its late-applied dark-mode rules do not override the Klass
background, and YouTube's ambient "cinematics" backdrop canvas is hidden so it
cannot darken the page once playback starts. The palette is derived from the
active Klass theme colours in `~/.config/kwinrc` (`OutlineColor` / `TintColor`)
and refreshed whenever Klass switches modes. If the native bridge is not
available, the extension still works with a built-in fallback palette.

## Install

    ./install.sh

The installer:

1. packages the extension and copies it to the active Zen profile's
   `extensions/klass-zen@local.xpi`;
2. adds the extension's managed block to `chrome/userChrome.css`;
3. adds required prefs to `user.js` (including side-loading prefs for the
   unsigned extension);
4. builds the small Rust native-messaging host (`native/zen_klass_host.rs`, no crate
   dependencies, works offline) and installs it as `~/.local/lib/zen-klass/zen_klass_host`;
   if no Rust toolchain is available it falls back to the Python bridge `zen_klass_host.py`;
5. registers the `zen_klass` native messaging host in `~/.mozilla/native-messaging-hosts/`.

Restart Zen after installation. On a profile that was running while the XPI was
copied, Firefox may register the side-loaded extension on the first restart and
start it on the next one; restart once more if the toolbar icon is not there
yet. Then click the toolbar icon or press `Alt+Shift+T` to toggle transparency.
Options (page palette, glass opacity, bridge status) are in the extension's
options page.

## Uninstall

    ./uninstall.sh

Removes the extension, managed config blocks, and native host. Restart Zen
afterwards.

## Klass integration

Klass's `theme-integrate.py` skips its old Zen Browser automation when the
native host manifest is present. The bridge follows the active Klass theme's
`<MODE>_GLASS_ENABLED` switch in the Klass script (falling back to `kwinrc`'s
current Glass effect state) and switches the extension whenever that theme's
Glass setting changes. Manual toggles from the extension are remembered in
`~/.local/state/klass/zen-transparency` until the Glass switch changes again.
