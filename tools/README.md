# Klass tools (`tools/`)

This directory contains the scripts that sit around the KWin script and compiled effects: installation and
updating, the user-facing `klass` mode switcher, the theme pipeline that synchronizes KDE and applications, the
schedule helper and developer/test utilities.

## At a glance

| File | Installed as / used by | Purpose |
|---|---|---|
| `install.sh` | `./install.sh` in release or checkout | Interactive installer/updater. Builds compiled effects against the installed KWin, installs package, Dorkly style, schemes, Plasma style, scripts, units and optional extras. |
| `uninstall.sh` | `./uninstall.sh` | Reverses the install; asks before changing anything and optionally purges user settings. |
| `klass` | `~/.local/bin/klass` | Shell entry point for applying a mode. Edits kwinrc/effects, wallpaper, OpenRGB, fastfetch, colour schemes, icons, then starts app integration and icon prewarm. Mode values live in the script itself. |
| `klass-theme-auto` | `~/.local/share/klass/klass-theme-auto` | Reads `~/.config/klass-theme-schedule.json` (written by the Theme tab), resolves the current mode (including sunrise/sunset/solar-noon anchors) and invokes `klass`. Run by systemd timer/cron. |
| `klass-mode` | `~/.local/bin/klass-mode` | Toggle between Klass and Plasma window-management modes (`Meta+Ctrl+Shift+K`). |
| `klass-update` | `~/.local/bin/klass-update` | Daily release check and rebuild of compiled effects after a KWin update. |
| `niri2klass.py` | command line | Convert a niri `config.kdl` into Klass shortcuts and settings; `--apply` writes to `kwinrc [Script-klass]`. Man page in `man/niri2klass.1`. |
| `theme-palette.py` | `~/.local/share/klass/` | Extract a dominant/average/vibrant/muted accent colour from a wallpaper. |
| `theme-tokens.py` | `~/.local/share/klass/` | Klass design tokens (surfaces, inset fields, glass, pointer glow, focus blur, motion, iconography); `--print-tokens` prints them as JSON. |
| `theme-colorscheme.py` | `~/.local/share/klass/` | Generate `klass-opaque.colors` from `klass.colors` and active theme colours/lightness. |
| `theme-effective.py` | `~/.local/share/klass/` | Merge Appearance defaults with per-mode Advanced overrides into `kwinrc` (`[Effect-blurplus]`, `[Round-Corners]`) and batch-write kwinrc atomically. |
| `theme-kde.py` | `~/.local/share/klass/` | KDE accent, icon integration (Breeze/Papirus folder recolouring/Klass Mono cache + prewarm), accent-before-scheme prep, Klass accent alpha repair, restore. |
| `theme-desktoptheme.py` | `~/.local/share/klass/` | Build/sync the single unified `klass` Plasma style with Glass/translucent/solid/opaque variants and radius matching. |
| `theme-gtk.py` | `~/.local/share/klass/` | Generate and select the `Klass` GTK 3/4 theme from active colours, Glass state and lightness. |
| `theme-kitty.py` | `~/.local/share/klass/` | Managed kitty colour block and reversible s2udio theme; see `../docs/theme-kitty.md`. |
| `theme-integrate.py` | `~/.local/share/klass/` | Apply a full Glass/opaque transition across Darkly/Dolphin, kitty/s2udio, Zen, GTK, Yapfast, Steam/Millennium, Plasma style and KDE; saves/restores state. |
| `glass-yapfast-theme.json` | helper data | Base Klass Yapfast theme template transformed into Klass live/opaque packages. |
| `steam-theme.css` | helper data | Base live Klass Steam theme CSS for the Steam Linux Transparency plugin; see `theme-integrate.py` docstring and STLT. |
| `gen_config_ui.py` | developer tool | Generates `package/contents/ui/config.ui` from config and shortcut definitions. |
| `store-config-ui.mjs` | developer tool | Produces the KDE Store light version of the config UI (removes effect-only rows). |
| `i18n-*.sh`, `i18n-*.py` | developer tools | Extract/merge/check translations. |
| `test-*.sh`, `test-theme-*.py` | tests | Shell and isolated Python theme/integration suites (see Testing below). |
| `systemd/` | user units | Timers/services for Klass update, radius sync and KDE repair. |
| `man/` | man pages | `klass-mode(1)`, `klass-update(1)`, `niri2klass(1)`. |
| `light/install-full.sh` | bundled in `.kwinscript` | Downloads, verifies and installs the full release from the KDE Store light build. |
| `container/` | developer/CI | Containerfiles and scripts for building/testing on atomic (KDE Linux) and Kubuntu images. |
| `stress/`, `swipe/` | developer tools/tests | Seeded fuzz/stress tools and swipe trace checks; see their READMEs. |
| `test/` | C++ tests | Small utilities and tests for config merging, colour helpers, version checks, pointer grab and niri animations. |

## Theme switch pipeline

A mode switch starts in `tools/klass`:

1. Mode values are read from variables in `klass` (`<MODE>_TINT`, `_OUTLINE_COLOR_*`, `_WALLPAPER`,
   `_GLASS_ENABLED`, `_LIGHT_THEME`, etc.) and merged into `kwinrc` via `theme-effective.py`.
2. Wallpaper and OpenRGB are updated if the mode sets them.
3. `theme-kde.py --set-accent` writes the new KDE accent before the colour scheme is applied, so selection and
   highlight roles are derived from the right accent.
4. Glass is loaded/reconfigured or unloaded in KWin. For opaque → Glass, `theme-integrate.py --prepare-darkly
   --glass on` restores Dorkly's opacity settings before `klass` is applied so running Dolphin windows can
   recreate their alpha surface.
5. `theme-colorscheme.py` regenerates `klass-opaque.colors` when Glass is off. `theme-kde.py --prepare-icons`
   switches the cached Klass-Mono icon variant before the scheme changes, then `plasma-apply-colorscheme` applies
   `klass` or `klass-opaque`.
6. `theme-integrate.py --glass on|off --active ... --inactive ... --lightness ...` runs in the background (or
   synchronously when `KLASS_WAIT_FOR_INTEGRATE=1`). It fans out integrations in parallel:
   - Darkly/Dolphin opacity settings (`darklyrc`, including `OpaqueApps=dolphin`)
   - kitty/s2udio palette
   - Zen Browser prefs/extension palettes
   - GTK theme generation/selection
   - Yapfast generated theme packages and layout selection
   - Steam/Millennium state and CSS
   - Plasma style sync (`theme-desktoptheme.py --sync --glass ...`)
   - KDE accent/icons and `theme-kde.py --repair`
7. `theme-kde.py --prewarm-script` warms missing Klass-Mono colour variants in the background.
8. The schedule helper `klass-theme-auto` runs the same path from the systemd timer/cron, with reduced priority.

State and restore:

- `$XDG_STATE_HOME/klass/theme-kde.json` records the original KDE accent, icon theme and Papirus symlink changes
  for `theme-kde.py --restore`/`--restore-all`.
- `$XDG_STATE_HOME/klass/integrations.json` records original Darkly values and per-app integration state;
  `theme-integrate.py --restore-all` reverses all app changes.
- `theme-desktoptheme.py` stores a manifest in the generated Plasma style (`.klass-theme.json`) and never rewrites
  files whose content is already current.
- Shared locks (`theme-transition.lock`, `integrate.lock`, `.theme-kde-icons.lock`) and request tokens
  (`theme-request`) keep rapid switches from racing; a newer request supersedes an older icon sync before it
  starts heavy work.
- Background integration lowers CPU/IO priority so theme switches do not starve the compositor.

## Running helpers manually

```sh
# apply a Glass or opaque mode with explicit colours
python3 tools/theme-integrate.py --glass on --active 234,133,170 --inactive 191,121,147 --lightness 0
python3 tools/theme-integrate.py --glass off --active 234,133,170 --inactive 191,121,147 --lightness 0
python3 tools/theme-integrate.py --restore-all

# KDE accent/icons only
python3 tools/theme-kde.py --glass on --active 234,133,170
python3 tools/theme-kde.py --prepare-icons --glass on --active 234,133,170
python3 tools/theme-kde.py --repair --settle 0.8

# Plasma style
python3 tools/theme-desktoptheme.py --sync --glass on --radius 12
python3 tools/theme-desktoptheme.py --sync --radius 12 --check

# schedule resolution (pretend it is 18:30)
python3 tools/klass-theme-auto --now 18:30

# kitty/s2udio palette report
python3 tools/theme-kitty.py --glass off --active 176,114,0 --lightness 50 --report
```

Most Python helpers accept `--help`; their module docstrings document argument formats and state behavior. Design
invariants live in `../docs/theme-constraints.md` and `../docs/theme-kitty.md`.

## Testing

Theme tests run in temporary `HOME`/`XDG_*` trees with an empty command `PATH`, so they never touch a live desktop:

```sh
make theme-test
# or individually
sh tools/test-theme-kde.sh
python3 tools/test-theme-gtk.py
python3 tools/test-theme-integrate.py
python3 tools/test-theme-design.py
```

`make test` additionally runs the TypeScript suite (`./run-ts.sh ./src/tests`), version/store/UI/color checks and
translation checks. `tools/stress/README.md` and `tools/swipe/README.md` describe the longer-running fuzz and
gesture trace tools.

## Systemd units

Installed user units include:

- `klass-update.timer` / `klass-update.service` — daily release check and effects rebuild.
- `klass-theme-radius.path` / `.service` — re-syncs Plasma style corners when `Round-Corners/Size` changes.
- `klass-kde-repair.path` / `.service` — runs `theme-kde.py --repair --settle 0.8` when `kdeglobals` changes,
  keeping Klass accent alpha and icon variants consistent after external accent edits.
- scheduler units for `klass-theme-auto` when installed by the Theme tab.

Unit files and install logic live in `install.sh`; templates are under `systemd/` for the updater.
