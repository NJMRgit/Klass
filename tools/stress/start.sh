#!/bin/sh
# Inside the container (ksr-kdelinux). Starts a nested virtual KWin with Klass and the compiled effects in a throwaway HOME,
# runs the python driver against it, then stops everything it started.
#   start.sh stress.py scenario [scenario...]        ST=/st is the work dir (see run.sh for what it holds)
# This harness installs the probe KWin script and enables QML file reads; it is for disposable test
# containers only, never a live desktop session. All mutable session state lives in a private mktemp
# directory that is removed on exit.
ST=${ST:-/st}
case $ST in /|'') echo "start.sh: refusing unsafe ST=$ST" >&2; exit 2;; esac
# Disposable test container only, unless the user explicitly opts in with KLASS_ALLOW_HOST_TEST=1
# or a marker file $ST/.klass-stress-optin.
if [ ! -e /.dockerenv ] && [ ! -e /run/.containerenv ] && [ "${KLASS_ALLOW_HOST_TEST:-0}" != 1 ] && [ ! -e "$ST/.klass-stress-optin" ]; then
    echo "start.sh: refusing to run outside a disposable container (set KLASS_ALLOW_HOST_TEST=1 or touch $ST/.klass-stress-optin to override)" >&2
    exit 2
fi

# Put the whole run in its own session/process group so stop.sh can target only this run's processes.
if [ -z "${KLASS_STRESS_SESSION:-}" ] && command -v setsid >/dev/null 2>&1; then
    KLASS_STRESS_SESSION=1 exec setsid -w "$0" "$@"
fi
export KLASS_STRESS_SESSION=1

case "${W:-1920}" in ''|*[!0-9]*|0) echo "start.sh: W must be a positive integer" >&2; exit 2;; esac
case "${H:-1080}" in ''|*[!0-9]*|0) echo "start.sh: H must be a positive integer" >&2; exit 2;; esac
case "${DESKTOPS:-3}" in ''|*[!0-9]*|0) echo "start.sh: DESKTOPS must be a positive integer" >&2; exit 2;; esac
W=${W:-1920}; H=${H:-1080}; export W H
DESKTOPS=${DESKTOPS:-3}; export DESKTOPS
if [ -n "${EXTRA:-}" ]; then
    echo "start.sh: EXTRA shell eval was removed; edit start.sh to add test-specific kwinrc settings" >&2
    exit 2
fi
case "${DRIVER:-stress.py}" in
    stress.py|apps.py|idle.py|niri_fuzz.py) ;;
    *) echo "start.sh: unsupported DRIVER: ${DRIVER:-}" >&2; exit 2 ;;
esac
DRIVER=${DRIVER:-stress.py}; export DRIVER
export ST
export XWL="${XWL:-}"
export FOCUS="${FOCUS:-ClickToFocus}"

RUNROOT=$(mktemp -d "${TMPDIR:-/tmp}/klass-stress.XXXXXX") || exit 1
chmod 700 "$RUNROOT" || { rm -rf -- "$RUNROOT"; exit 1; }
export KLASS_STRESS_RUNROOT="$RUNROOT"
export XDG_RUNTIME_DIR="$RUNROOT/run"
export HOME="$RUNROOT/home"
export KLASS_STRESS_WORK="$RUNROOT/work"
mkdir -p "$XDG_RUNTIME_DIR" "$HOME/.config" "$KLASS_STRESS_WORK" || exit 1
chmod 700 "$XDG_RUNTIME_DIR" "$HOME" "$KLASS_STRESS_WORK"

export KWIN_SCREENSHOT_NO_PERMISSION_CHECKS=1 KWIN_WAYLAND_NO_PERMISSION_CHECKS=1
export KLASS_OVERVIEW_TRACE=1
export QT_PLUGIN_PATH="$ST/qtplug" QML_XHR_ALLOW_FILE_READ=1
export QT_LOGGING_RULES="js=true;kwin_scripting=true;kwin_*.debug=false" QT_FORCE_STDERR_LOGGING=1

w() { kwriteconfig6 --file kwinrc --group "$1" --key "$2" "$3"; }
w Plugins klassEnabled true; w Plugins stprobeEnabled true; w Plugins klass_gesturesimEnabled true
for e in decorations motion swipe overview desktop_switch; do w Plugins "klass_${e}Enabled" true; done
for e in slide kwin4_effect_geometry_change fade scale glide maximize overview; do w Plugins "${e}Enabled" false; done
w Script-klass borderEnabled true
# The probe receives its private command-channel path via script config, never a fixed /tmp path.
w Script-stprobe cmdFile "$KLASS_STRESS_WORK/cmd.js"
w Desktops Number "$DESKTOPS"; w Desktops Rows 1
w Windows FocusPolicy "$FOCUS"

# Record pid/pgid/session/starttime for stop.sh (starttime guards against pid reuse).
python3 - "$ST/stress.pid" "$$" <<'PY'
import os, sys
path, pid = sys.argv[1], sys.argv[2]
try:
    stat = open('/proc/%s/stat' % pid, 'r').read()
except OSError:
    sys.exit(1)
# comm may contain spaces/parens; fields after the final ')' start at state.
rest = stat[stat.rfind(')') + 2:].split()
# rest[0]=state(3), [1]=ppid(4), [2]=pgrp(5), [3]=session(6), ... [19]=starttime(22)
pgrp, session, starttime = rest[2], rest[3], rest[19]
with open(path, 'w') as f:
    f.write('%s %s %s %s\n' % (pid, pgrp, session, starttime))
PY

exec dbus-run-session sh -c '
set -u
ST=${ST:?}
W=${W:?}; H=${H:?}
rm -f -- "$ST/kwin.pid" "$ST/panel.pid"
cleanup() {
    if [ -f "$ST/panel.pid" ]; then kill "$(cat "$ST/panel.pid")" 2>/dev/null || true; fi
    if [ -f "$ST/kwin.pid" ]; then kill "$(cat "$ST/kwin.pid")" 2>/dev/null || true; fi
    if [ -n "${KACT:-}" ]; then kill "$KACT" 2>/dev/null || true; fi
    sleep 1
    if [ -n "${KLASS_STRESS_RUNROOT:-}" ]; then rm -rf -- "$KLASS_STRESS_RUNROOT"; fi
    rm -f -- "$ST/stress.pid"
}
trap cleanup EXIT HUP INT TERM
timeout 60 kpackagetool6 --type=KWin/Script --install "$ST/package" >/dev/null 2>&1
timeout 60 kpackagetool6 --type=KWin/Script --install "$ST/probe" >/dev/null 2>&1
QT_QPA_PLATFORM=offscreen /usr/lib/kactivitymanagerd >/dev/null 2>&1 &
KACT=$!
sleep 2
if [ -n "${XWL:-}" ]; then
    kwin_wayland --xwayland --virtual --no-lockscreen --width "$W" --height "$H" > "$ST/kwin.log" 2>&1 &
else
    kwin_wayland --virtual --no-lockscreen --width "$W" --height "$H" > "$ST/kwin.log" 2>&1 &
fi
KW=$!
echo "$KW" > "$ST/kwin.pid"
for i in $(seq 1 60); do qdbus6 org.kde.KWin /KWin org.kde.KWin.supportInformation >/dev/null 2>&1 && break; sleep 0.5; done
sleep 8
WAYLAND_DISPLAY=$(ls "$XDG_RUNTIME_DIR" | grep -m1 "^wayland-[0-9]*$")
export WAYLAND_DISPLAY
(QT_QPA_PLATFORM=wayland "$ST/panel" >/dev/null 2>&1 & echo $! > "$ST/panel.pid")
sleep 2
python3 "$ST/$DRIVER" "$@"
RC=$?
exit $RC
' sh "$@"
