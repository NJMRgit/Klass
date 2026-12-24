# Yapfast build notes (unpatched or patched)

These notes cover upstream `yapfast/yapfast` at commit
`c02ce74c66a61f44b81b772fd40781e47e3c7505` (2026-12-10, after v0.5.0), with or
without the optional local patch set. That upstream is the **iced** window
(`crates/yapfast-iced`), the one that replaced Slint at `57d199ce` (2026-11-17);
there is no Slint tree after `0694104`. It builds the Discord desktop app
(`desktop,discord` features).

**Theming is upstream:** custom themes, `--theme-dev`, `yapfast theme check`,
See-through window (`see_through`) and GPU rendering (`gpu_rendering`) are
Yapfast features. The Glass'd theme and `apply-glass-theme.sh` work on an
unpatched upstream checkout too. The only theme-related local fix makes dialogs
keep their opaque background with package/custom palette themes instead of
painting that background transparent.

The last Slint-era sync is the `sync-slint` branch (tag `patched-0694104`); this
branch, `sync-iced`, is its successor.

## Quick start

From a checkout, with either unpatched upstream sources or the local patch set
applied:

```bash
./build.sh      # downloads the pinned native deps into .build/, then builds
./install.sh    # installs to ~/.local (or PREFIX=/somewhere)
~/.local/bin/yapfast
```

When running the helpers from Klass's `extras/yapfast/` against an unpatched
checkout, pass the checkout path:

```bash
/path/to/klass/extras/yapfast/build.sh /path/to/yapfast
YAPFAST_SRC=/path/to/yapfast /path/to/klass/extras/yapfast/install.sh --no-mime
```

`install.sh` also accepts `YAPFAST_BIN=/path/to/yapfast` for an already-built
binary.

`build.sh` needs internet for the pinned native archive and Cargo crates. The
first build takes roughly 20–45 minutes and 5–8 GiB of disk. Later builds are
incremental. The output binary is `.build/target/release/yapfast`.

`install.sh --no-mime` installs without changing your default `discord://`
handler. The installer leaves `~/.local/share/yapfast/layout.json` untouched, so
a fresh Yapfast starts on its default **Yap** theme. The **Glass'd** theme is an
optional extra; see below.

## Build dependencies (Arch names)

From Yapfast's Arch package and the iced window:

- Rust 1.100.1 (the repo's `rust-toolchain.toml` pins it; use rustup)
- `clang`, `cmake`, `nasm`, `pkgconf`, `protobuf` (`protoc`), `python`
- Runtime/link libraries: `fontconfig glib2 glibc libgcc libpulse libstdc++
  wayland libxkbcommon libx11 libxcb libxcursor libxi libxkbcommon-x11
  libglvnd alsa-lib vulkan-icd-loader`
- Optional for voice/screenshare: `pipewire`, `libdrm`, `mesa`, `libva`,
  `libxcomposite`, `libxdamage`, `libxext`, `libxfixes`, `libxrandr`

The iced window draws on the CPU with tiny-skia by default and with wgpu (Vulkan)
when GPU rendering is on; a GPU that can't start falls back to the CPU.

## Pinned native dependency

`build.sh` downloads and verifies the libwebrtc archive, unchanged from 0.4.x
and still matching 0.5.0's `nix/native.nix`:

- WebRTC: `webrtc-linux-x64-release.zip` from
  `https://github.com/livekit/rust-sdks/releases/download/webrtc-51ef663/`
  SHA-256 `dce9d9414cd8e2cc9a471c054481851b257ad2a879112ce5be56369b4fefdaed`

The iced window has no Skia, so the Skia download and
`nix/prepare-skia-native.py` step the Slint build needed are gone. The
environment is:

```bash
CC=clang CXX=clang++ PROTOC=protoc
LK_CUSTOM_WEBRTC=$PWD/.build/native/linux-x64-release
cargo build --locked --release --no-default-features --features desktop,discord
```

`vendor/ffmpeg-src` builds only the GPU encoders and the HEVC decoders; it is a
workspace member and builds itself, as upstream's `build.rs` expects. On a
machine with less than 8 GB of memory set `CARGO_BUILD_JOBS=2`, as upstream's
`docs/building.md` says.

## What the patches change

Five code patches remain local, plus the Glass'd theme data/helper files.
None of the patches touch Yapfast's theme loader, theme package format,
`--theme-dev`, See-through window or rendering code; all of that is upstream.
Everything else the local Slint patch set used to change is now upstream's own
code in the iced window; see the next section.

1. **Monochrome tray icon** (`src/icon.rs`): the default tray logo is white
   instead of marigold, and unread messages are shown as a cut-out bite in its
   corner instead of a red dot, so the icon shows the panel's own colour there.
   Upstream moved the tray logo into `Artwork::tray`, which the tray, the theme
   icons and `--set-icon` all share; a theme's icon keeps its accent and a
   custom picture its own badge.
2. **Tray click toggles the window** (`src/tray.rs`, `src/desktop.rs`,
   `crates/yapfast-iced/src/desktop.rs`, `crates/yapfast-iced/src/shell.rs`):
   left-clicking the tray icon shows the window if it is hidden and closes it to
   the tray if it already shows; a minimized window is brought back rather than
   closed. The tray menu's "Open Yapfast" still always opens, with its Wayland
   activation token.
3. **Server rail top inset** (`crates/yapfast-iced/src/rail.rs`): 12 px above the
   DM home and its divider, so the first tile has a clear gap and is not clipped
   by the window's rounded top edge or its outline. A theme's own inset only adds
   to it.
4. **Touchpad scroll momentum** (`crates/yapfast-iced-kit/src/widgets/smooth.rs`,
   `.../smooth/flick.rs`, `crates/yapfast-iced/src/app/view.rs`): a touchpad
   gesture's deltas still move the list as the fingers do, and when the axis
   stops (winit's `TouchPhase::Ended`, which iced drops and a zero-delta wheel
   event is) the list carries on, as Slint's release simulation did: the speed
   is Flutter's iOS tracker on the gesture's last four deltas (Slint's tracker
   on Linux), and the coast is Android's `OverScroller` spline with its 0.015
   friction (500 px/s coasts about 58 px over a third of a second, 2,000 px/s
   about 650 px over one). A release more than 40 ms after the last delta, or
   slower than 50 px/s, doesn't coast; a new delta takes the list back at once,
   a press, the wheel or a jump stops it, and Reduce motion turns it off.
5. **Opaque dialogs with palette package themes**
   (`crates/yapfast-iced-kit/src/dialog.rs`): dialogs in themes that supply a
   palette paint (custom themes and the generated Klass themes) used to leave
   their card ground transparent because the kit treated any `raised` paint as
   if the dialog art were drawn under it. A dialog is now only left clear when
   the theme actually decorates the dialog surface, while the other custom
   dialogs painted directly with `dialog()` stay filled with the theme's raised
   or chat colour. This also fixes the Delete Message confirmation being
   see-through in the opaque Klass theme.
6. **Glass'd theme through See-through** (`glass-theme.json`,
   `apply-glass-theme.sh`): a theme layout and helper using upstream's
   **See-through window** (`see_through` in `layout.json`), the iced window's
   own way of letting the desktop through. The helper writes both, keeping
   window sizes, accounts and other preferences. This is data/scripting only;
   the same theme and helper work on unpatched Yapfast builds.

### What upstream now does itself

The sync dropped five patches because the iced window already does what they
did:

- **Typing indicator background**: the iced typing strip is a row over the
  conversation and paints no ground of its own, so an alpha theme can't
  double-darken it.
- **Opaque floating surfaces**: upstream's `See-through window` fades only the
  window's grounds and keeps what rises over it (menus, popouts, cards,
  tooltips, dialogs) solid. The Glass'd theme is now solid colours, so nothing
  shows through floating UI.
- **Enhanced Role Styles**: upstream parses a role's `colors.primary_color`,
  `secondary_color` and `tertiary_color` and draws a member's gradient or
  holographic role colour across message authors, member lists and profile
  cards, combined with the person's name style, with its own Appearance switch
  (`name_colours`).
- **Auto-scroll follow**: the iced timeline anchors its scrollable to the end
  and tracks `from_end`/`at_end`, so a row growing (a preview or a reaction
  arriving) keeps the follow and only a real scroll stops it.
- **H265 video attachments**: upstream's `native/video_hevc.c` decodes a file's
  HEVC pictures with the `vendor/ffmpeg-src` decoder, and `video.c` uses it in
  place of libwebrtc's FFmpeg (which has no HEVC decoder). Its own tests cover
  `gif-hevc-10bit.mp4` and `video-hevc-opus.mp4`.

## Verified

- `cargo fmt --check` is clean, and
  `cargo clippy --release --no-default-features --features desktop,discord
  --all-targets -- -D warnings` has no warning.
- `cargo test --release -p yapfast-iced`: 772 passed, 1 failed. The failure is
  upstream's `tests::calls::stream_audio_can_change_while_sharing_without_
  picking_a_new_source`, which fails the same way on a clean checkout of
  `c02ce74c` (checked in a worktree), so it is not the patches.
- `cargo test --release -p yapfast-iced-kit`: 97 passed, the touchpad fling's
  speed, distance, late release and reduced-motion off among them.
- `cargo test --release -p yapfast-core video`: 24 passed, 1 ignored, H265 file
  fixtures included. `cargo test --release -p yapfast tray`: 3 passed, the
  white logo with its bite among them.
- `--smoke-test` passes, and `--version` names `c02ce74c` (2026-12-10).

## Re-syncing

The repository keeps upstream `main` as a normal remote:

```bash
cd ~/Projects/yapfast-sync
git fetch origin
git checkout sync-iced
git merge origin/main          # or a chosen upstream commit
```

`local-patches.patch` is regenerated with
`git diff <upstream-commit> HEAD > local-patches.patch`.

## Optional Glass'd theme

`glass-theme.json` is a minimal Yapfast layout that selects the Glass'd custom
theme and its see-through window. `install.sh` does not use it, so a fresh
install starts on the default Yap theme. To opt in:

```bash
# close Yapfast first; it writes layout.json when it exits
./apply-glass-theme.sh
```

The helper adds the theme to an existing `layout.json` (keeping window sizes,
accounts and other preferences), selects it, enables GPU rendering and sets
Appearance's See-through window. Running it again updates the Glass'd entry in
place. On a fresh profile it copies `glass-theme.json` directly. Glass'd is also
listed in Settings -> Appearance and can be switched off there.

## Transparency / glass theme

Real desktop transparency requires:

- Yapfast's **GPU renderer**: `gpu_rendering: true` in `layout.json` (the helper
  sets it; `glass-theme.json` also carries it). The CPU renderer's buffer has no
  alpha, so See-through is off without a GPU.
- **See-through window** above 0: `see_through.amount` in `layout.json`, or
  Settings -> Appearance -> See-through window (the helper sets 88%).
- A compositor blur effect. On KDE Plasma the tested setup is
  `kwin-effects-glass` (force blur), enabled in Desktop Effects. Yapfast asks
  the desktop to blur behind the window through KWin's blur protocol; keep the
  effect enabled for the frosted look.

The theme colours are colours only; Yapfast has no CSS theming.

## Base and licence

- Upstream base: `yapfast/yapfast` commit
  `c02ce74c66a61f44b81b772fd40781e47e3c7505` (2026-12-10, after v0.5.0).
- The local changes are the four patches and the Glass'd theme above; see
  `local-patches.patch`.
- Yapfast is GPL-3.0-or-later; the bundled `LICENSE` applies. Third-party
  components and fonts keep their own licences in `vendor/` and
  `assets/licenses/`.
- Third-party Discord clients are against Discord's Terms of Service. The same
  warning as upstream applies.
