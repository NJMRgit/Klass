# Klass extras

These optional pieces live alongside Klass because Klass's Glass/opaque integration and theme
colours work with them, but they are maintained separately from the core window manager and
effects:

- **[zen](zen/README.md)** — the Klass Zen Browser extension and native messaging bridge. It
  adds the transparency toggle, keeps Zen's transparency prefs in step with Klass, and applies the
  live Klass palette to web pages in opaque or glass mode.
- **[yapfast](yapfast/README.md)** — build/install and Klass theme helpers for the iced
  Yapfast client, plus an optional local patch set. The theming helpers work with unpatched
  upstream Yapfast too; Klass writes its generated `Klass` and `Klass Opaque` Yapfast themes under
  `~/.local/share/yapfast/themes/klass/`.

Each extra has its own README with installation and update instructions.
