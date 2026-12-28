# Klass theme design constraints

These are the invariants the theme helpers are expected to keep as the project grows.
They are enforced by the isolated tests run by `make theme-test` (and `make test`):

* `tools/test-theme-kde.sh` — accent/icon/Papirus/Klass Mono state, restore and alpha repair
* `tools/test-theme-gtk.py` — GTK palette model, contrast floor and CSS structure
* `tools/test-theme-integrate.py` — end-to-end opaque palette updates, Glass/opaque switches and restore
* `tools/test-theme-design.py` — cross-generator palette/contrast/opacity/radius invariants

All suites work in temporary `HOME`/`XDG_*` trees with an empty command `PATH`, so they
do not require (or modify) a running Plasma/KWin session.

## Switching and palette updates

* Applying the same Glass state, palette and lightness twice must not rewrite any file
  (content and timestamps stay unchanged).
* `glass=off` pins Darkly/Dolphin to opaque values, adds Dolphin to `OpaqueApps`, and
  stores the original values once. Switching back to `glass=on` restores those files
  exactly and removes the saved state.
* Changing the active palette or lightness while opaque updates every generated output:
  KDE accent, kitty/s2udio, GTK, Zen palette, Yapfast live/opaque packages, Steam state/CSS
  and the Plasma style, without resetting saved originals or creating duplicate themes.
* Switching to opaque after a palette change while in Glass mode uses the latest palette,
  not a stale cached theme.
* Kitty managed blocks are appended once, preserve all lines outside the block byte for
  byte, keep file permissions, and restore exactly to the original file. Glass blocks
  contain no `background_opacity`/`background_blur` override; opaque blocks start with
  `background_opacity 1.0`.
* The repair service waits for `kdeglobals` to stay unchanged for a short settle
  window and serializes Klass-Mono generation behind a shared icon lock, so the rapid
  writes of a palette/Glass transition do not trigger concurrent or stale full icon
  recolours; `klass` skips its own synchronous icon pass when `theme-integrate` will run.
  The fast app integrations run concurrently in a thread pool and the instance
  lock is released as soon as those outputs and state are saved. The slow KDE/icon
  sync continues afterward with its own icon lock, and a newer request token
  supersedes an older one before it starts that pass (and is rechecked under the icon
  lock), so rapid switches therefore don't queue behind the previous icon recolour.
* `klass` writes the new mode's `AccentColor` (with restore state preserved) *before*
  applying `klass`/`klass-opaque`, and re-applies Klass when only the accent changed.
  KDE's accent blender derives selection/highlight roles from the current `AccentColor`,
  so applying the scheme first made highlights and focus colours lag one mode behind.
  Opaque schemes also get the Selection `ForegroundActive` contrast repair.
* `klass` also switches the cached icon variant **before** applying the colour scheme, so
  the palette-change notification that makes Kirigami/Plasma/KWin icon items reload their
  icons sees the new theme instead of leaving them one mode behind.
* Generated `Klass-Mono-<hash>` variants are cached per colour instead of renaming/deleting
  the active tree on every switch. A cache miss builds a temporary tree (hardlinking
  unchanged files from a same-source variant), then atomically publishes it, leaving the
  currently active icon theme valid throughout. `theme-kde.py --prewarm-script` builds
  missing variants for all modes in the background with reduced CPU/IO priority, yields
  while a real theme transition is active, and `klass` rejects unknown/option-like mode
  arguments instead of expanding malformed shell variables.
* Opaque -> Glass prepares Dorkly before applying `klass`: when the current scheme is not
  `klass`, `klass` runs `theme-integrate.py --prepare-darkly --glass on` first so Dolphin
  drops `OpaqueApps`/100% sliders while the palette is still opaque and recreates its
  alpha-capable surface before translucent colours arrive. Dorkly registers the blur region
  on that new surface (with the Dolphin flag set before computing the region), refreshes blur
  for kept translucent windows on later palette-only updates, and re-polishes Dolphin's
  `KItemListContainer` scroll areas so their transparent main-view paint path survives the
  opaque -> Glass transition instead of leaving the view as an opaque black hole.
* QtQuick/Kirigami windows created while opaque (e.g. System Monitor's Overview) keep a stale
  full-surface `wl_surface` opaque region after the palette switches to `klass`; they must
  become Glass without being relaunched. Glass treats an alpha-capable client buffer as
  force-blurred even when that stale opaque region is present (so KWin marks the window
  translucent), and `klass_decorations` stops injecting the rounded-corner shader's
  `opaqueRect` alpha override when the window is blurred, has an alpha-capable buffer, and
  the active window palette is translucent. Opaque palettes still honor the client's opaque
  region so GL windows that clear to alpha 0 do not show the wallpaper through.
* Dolphin's inline item-rename editor is a `KItemListRoleEditor` (KTextEdit) overlay whose
  viewport paints `QPalette::Base` directly. Dorkly makes that editor's Base/Window colour
  opaque and theme-tinted in the Dolphin process only (base mixed with the palette Highlight
  accent, matching the Glass window tint), so the original item label cannot show through
  under the editor text. Other non-toolbar Dolphin line edits use the same tinted fill; the
  Dolphin URL navigator and search bar keep their Glass translucency.
* While any `theme-integrate` process is active it holds a shared
  `theme-transition.lock`; the debounced `theme-kde.py --repair` service skips
  instead of taking the icon lock from an intermediate palette. `klass` also
  skips its synchronous repair when `theme-integrate` is present.
* The scheduler systemd units set `KLASS_WAIT_FOR_INTEGRATE=1`; `klass` waits for
  `theme-integrate` only under that explicit marker. `INVOCATION_ID` is inherited by
  desktop processes such as `kcmshell6` and must not make the GUI wait for integration.
* Background integration runs with reduced CPU and idle I/O priority (`os.nice` +
  `ionice -c 3`), and the repair service unit uses `Nice=15`/`IOSchedulingClass=idle`,
  so the Klass-Mono file rewrite and Plasma/KDE updates cannot starve the compositor
  or pointer input.
* The Theme panel ignores stale `$XDG_STATE_HOME/klass/schedule` watcher updates (with a
  read-only fallback to the legacy `~/.klass-schedule`) while an apply is
  running/queued or when the file predates the current apply, preventing selection bounce.
* Yapfast keeps exactly one `--theme-dev "<live path>"` flag in the menu and autostart
  desktop entries, quoted so paths with spaces work, and never uses the malformed
  `--themedev` spelling. Yapfast's Glass package uses 80% see-through with the composer
  art overlay; the opaque package uses 0% see-through with solid account/profile art.
* `--restore-all` reverses the integrations: Darkly/kitty/KDE accent/GTK/s2udio/Zen palette/
  Steam state return to the original values and the integration state file is removed.

## Opaque palette and colour scheme rules

* `klass-opaque.colors` written by `theme-colorscheme.py` has no alpha components in any
  `Colors:*` role (all values are exactly `r,g,b`), keeps every section/key from the
  source Klass scheme, is deterministic, and keeps `ColourScheme=klass-opaque`.
* Opaque main layers (`Window`, `Header`, `WindowAlternate`) match the shared GTK palette
  model in `theme-gtk.py`, so the colour scheme and GTK theme do not drift apart.
* Opaque window luminance is monotonic from lightness 0 (dark) to 100 (light).
* Selection text uses the higher-contrast dark/light ink and meets 4.5:1 for the
  representative modes across lightness 0/25/50/75/100.

## Per-application constraints

### kitty / s2udio (`tools/theme-kitty.py`)

* Opaque background is exactly
  `mix(mix((10,11,12), active, 0.18), mix(white, active, 0.47), lightness/100)`
  (evening L50 = `#816e48`, foreground `#ffffff`, selection `#bfa77a`/`#3f3f3f`).
* Across the representative modes × lightness 0–100 × both Glass states:
  foreground ≥ 4.5:1, ANSI colours meet the dynamic target (4.6:1 on dark/light endpoints,
  scaled down to a 2.2:1 floor on mid-tone surfaces so the palette stays visibly
  saturated rather than pastel), selection foreground ≥ 4.5:1 and selection background
  differs from the terminal background by ≥ 2.0:1.
* Glass background stays near-black; opaque lightness increases monotonically.
* s2udio colours derived from the kitty palette meet the documented floors: text ≥ 4.93,
  muted ≥ 4.76, accent ≥ 3.95, border ≥ 3.20, selection foreground ≥ 4.50, error/success
  ≥ 3.95 across the representative modes/levels/glass states, and replace the legacy
  low-contrast literals. Apply/restore is exact and idempotent.

### Yapfast (`tools/theme-integrate.py`)

* Glass and opaque palettes contain every required colour token, use lowercase
  `#rrggbb` values, lock `live`/`loud`/`faint` to `#3ecf7e`/`#ff8c42`/`#8c8fa1`, and omit
  the disabled danger tokens.
* Text roles (`text`, `secondary`, `muted`, `link`, `accent-text`) meet 4.5:1 on every
  text surface and `on-accent` meets 4.5:1 on accent/hover. If a bright neutral accent makes
  4.5 mathematically impossible across all surfaces simultaneously, the palette must fall
  back to the best achievable contrast rather than mid-grey mush.
* Surface separation against `panel`: boxes/fields/menus/tooltip/composer/embed ≥ 1.44,
  code ≥ 1.38, sunken ≥ 1.31, buttons ≥ 1.55 (hover ≥ 1.80), hover/row-hover ≥ 1.40/1.38,
  active/row-selected ≥ 1.60, accent-soft ≥ 1.50; outlines ≥ 2.36 and edge ≥ 2.95.
* Opaque themes are dark at lightness 0 and light at lightness 100; panel luminance stays
  monotonic with lightness. Glass themes stay dark, and their package determines the
  `see_through` window layer (80 Glass, 0 opaque).
* Package manifests are deterministic and contain valid generated PNG art, metadata and
  the surface layout rules above.

### Steam/Millennium (`tools/theme-integrate.py`)

* Palette colours are RGB tuples, background luminance is monotonic with lightness, the
  light endpoint is light, and endpoint body text meets 4.5:1. Selection text is always the
  higher-contrast of the dark/light inks.
* The opaque CSS replaces `transparent` and all non-zero-alpha `rgba(...)` colours with
  opaque palette hex values, adds the scoped Klass override, and declares `color-scheme`
  matching the background. State/CSS writes are idempotent.

### Plasma style (`tools/theme-desktoptheme.py`)

* Glass off: every surface/variant alpha is 1.0 and BlurBehind is disabled.
* Glass on/auto: base surface alphas stay in `GLASS_ALPHA` (0.4–0.7), translucent variants
  are `base - 0.18` (clamped at 0.24), while solid/opaque variants stay 1.0. Generated SVG
  `ColorScheme-Background` fills carry those alphas and BlurBehind is enabled.
* Glass window top/bottom corner radii are synced to `Round-Corners/Size` while Glass is
  active unless `UseDeclaredCornerRadius` is true.
* Generated files, metadata and manifests are deterministic; `--check` reports hand edits.

* The settings KCM never blocks the GUI thread on KWin D-Bus replies: effect
  reconfigure/unload/load calls and the ShapeCorners window-list query are chained
  asynchronously, so a busy compositor during a theme switch cannot freeze the window.
* `KlassConfig::save` skips its duplicate external-effect reload when the Theme tab's
  script will perform the reload itself.

### Effective appearance settings (`tools/theme-effective.py`)

* Mode colour keys (`TintColor`, `ShadowColor`, `OutlineColor`, ...) are never copied from
  defaults or overrides into `kwinrc` by the merger; the theme script owns them.
* `Effect-blurplus` top/bottom radii match `Round-Corners/Size` unless
  `UseDeclaredCornerRadius` is true.
* Overrides apply only when `advanced: true`; writes are atomic, preserve comments,
  unrelated groups and permissions, and a second apply produces no operations.
