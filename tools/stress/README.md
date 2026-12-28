# Klass stress harness

Drives a real nested KWin (virtual output) with Klass and the compiled effects, in the podman container with the KDE stack.
Real key and pointer events (the `kwin_fake_input` protocol, `inp`), real client windows (`qml6 win.qml`, each paints a
circle of its own colour), and after every scenario:

- every window exists once, is on the expected desktop, has a sane geometry and opacity, tiled windows do not overlap;
- the focused window is visible and on the current desktop; no Klass effect is still active (overview closed);
- KWin is alive and the log has no script errors or `TRACE other-desktop window painted` lines;
- the screen (ScreenShot2) shows each uncovered window's colour at its centre;
- the visual pass: ScreenShot2 frames captured during and after each key burst (14 to 27 fps here) are checked for black
  frames, windows of other desktops, windows present/absent/present once settled, and unstable settled frames.

`probe/` is a **test-only** KWin script for a disposable container (never install it in a live desktop profile). It logs
event-loop stalls (`STFT`), geometry changes (`STGEO`), a JSON dump of all windows (`STINV`) and runs JS the driver writes
to its private `cmd.js` file (`repeat(ms, n, fn)`, `byName(name)`, `workspace` available). The file path is passed through
`kwinrc` `[Script-stprobe] cmdFile` as a per-run `mktemp -d` directory (mode 0700), not a shared `/tmp` path; `start.sh`
removes it on exit. `QML_XHR_ALLOW_FILE_READ=1` is set only for this container-only harness.

Session state (`XDG_RUNTIME_DIR`, `HOME`, `cmd.js`, screenshots) lives in a private per-run temp directory removed on exit.
`start.sh` refuses to run outside a container unless `KLASS_ALLOW_HOST_TEST=1` or `$ST/.klass-stress-optin` is set, and it no
longer evaluates an `EXTRA` shell string. `stop.sh` stops only the process group/session recorded in `/st/stress.pid`
(verified by start time).

    ./deploy.sh [effects]      copy harness + built package (+ rebuild the effects with -j1) into the container's /st
    ./run.sh TAG scenario...   run scenarios in one nested KWin; output in /st/run-TAG.out ; `stress.py --list` lists them

`/st` needs once: `cmake` builds of `effect-cpp` into `/st/eb`, the `inp` (inp/ here) and `shot` (shot.cpp) binaries,
`/st/panel` (a layer-shell dock) and `/st/qtplug` (the built plugins). The host side needs `pnpm exec tsc -p src/main` and
the config generator first (see the Makefile) so that `package/` is complete. Don't kill processes of other test runs.
`niri_fuzz.py` and `src/tests/units/niri/NiriImportOdd.ts` fuzz the niri config importers.

`apps.py` + `winmode.qml` survey real applications (needs an image with them installed, e.g. chromium, firefox, kate, mpv,
xterm, gnome-calculator) next to two ordinary tiled windows: `XWL=1 DRIVER=apps.py ./start.sh kcalc xterm chromium ...`
prints every window's geometry after 3, 6 and 10 s, then full-screen on/off and minimize/restore. Start from a clean
container (no stale kwin_wayland of an earlier run: they share the wayland socket) and remove /tmp/.X11-unix/X* first.
