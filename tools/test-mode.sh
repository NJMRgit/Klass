#!/bin/sh
# Test of install.sh, klass-mode and uninstall.sh against a nested kwin_wayland --virtual with a throwaway HOME.
# Run it inside a container that has KWin, cmake and the KWin headers, with the repository copied to /m:
#   podman cp . ksr-kdelinux:/m; podman exec ksr-kdelinux sh /m/tools/test-mode.sh [/m]
# KLASS_SHARD=1|2|3 runs only the groups the map below gives to that shard (all of them when unset); tools/test-mode-par.sh runs the
# three in parallel containers. Every shard does the same setup (KWin, install, the windows); function definitions are always read.
# KLASS_SHARD_MAP="group=shard ..." overrides the map. KLASS_SEED_ONLY=1 only builds the effects into $repo/.klass-build-seed, which the
# shards then start from (KLASS_BUILD_SEED, a hook of install.sh) so they do not compile three times.
shard_map=${KLASS_SHARD_MAP:-"cli=1 modes=1 gest=1 prev=1 blur=1 warm=1 tabs=1 tail=1 drag=2 ring=2 fs=2 gtime=2 anim=3 out=3 post=3"}
GON=1 cur_grp= grp_t0=0
grp() { # NAME: a group of sections starts here; GON says whether this shard runs it
    _now=$(date +%s)
    if [ -n "$cur_grp" ] && [ "$GON" = 1 ]; then echo "## time $cur_grp $((_now - grp_t0)) s"; fi
    cur_grp=$1 grp_t0=$_now GON=1
    [ -n "$KLASS_SHARD" ] || return 0
    case $1 in setup|winsetup) return 0 ;; esac
    GON=0
    for _e in $shard_map; do [ "${_e%%=*}" = "$1" ] && [ "${_e#*=}" = "$KLASS_SHARD" ] && GON=1; done
    if [ "$GON" = 1 ] && command -v "prep_$1" >/dev/null 2>&1; then "prep_$1"; fi
    return 0
}
repo=${1:-/m}
KWIN_EXTRA=
[ -n "$KLASS_TEST_INNER" ] || exec env KLASS_TEST_INNER=1 dbus-run-session sh "$0" "$@"
# This test mutates a throwaway HOME and starts a nested KWin. Only run it in a disposable container
# (or with explicit opt-in: KLASS_ALLOW_HOST_TEST=1 or a marker file $repo/.klass-test-mode-optin).
if [ ! -e /.dockerenv ] && [ ! -e /run/.containerenv ] && \
        [ "${KLASS_ALLOW_HOST_TEST:-0}" != 1 ] && [ ! -e "$repo/.klass-test-mode-optin" ]; then
    echo "test-mode.sh: refusing to run outside a container; use a disposable container or set KLASS_ALLOW_HOST_TEST=1 / touch $repo/.klass-test-mode-optin" >&2
    exit 2
fi
KLASS_TEST_RUNROOT=$(mktemp -d "${TMPDIR:-/tmp}/klass-mode-test.XXXXXX") || exit 1
chmod 700 "$KLASS_TEST_RUNROOT"
export XDG_RUNTIME_DIR="$KLASS_TEST_RUNROOT/run" HOME="$KLASS_TEST_RUNROOT/home"
export KWIN_WAYLAND_NO_PERMISSION_CHECKS=1 KWIN_SCREENSHOT_NO_PERMISSION_CHECKS=1 QT_QPA_PLATFORM=offscreen KLASS_OPEN_TRACE=1 QT_FORCE_STDERR_LOGGING=1 KLASS_TEST_HOOKS=1
export PATH=$HOME/.local/bin:/usr/sbin:/usr/bin:/bin
mkdir -p "$XDG_RUNTIME_DIR" "$HOME/.config"
chmod 700 "$XDG_RUNTIME_DIR" "$HOME"
cleanup() {
    if [ -f "$HOME/kwin.pid" ]; then
        kill "$(cat "$HOME/kwin.pid")" 2>/dev/null || true
    fi
    rm -rf -- "$KLASS_TEST_RUNROOT"
}
trap cleanup 0 1 2 15 HUP
fail=0 okc=0
# timing checks in shards: shard 1 holds the others (at their next check) while it measures, /sync is shared by the shard containers of one image
hold_others() { [ -n "$KLASS_SHARD" ] && [ -d /sync ] && { date +%s >/sync/hold; sleep 8; }; return 0; }
release_others() { rm -f /sync/hold 2>/dev/null; return 0; }
wait_hold() { [ "$KLASS_SHARD" != 1 ] && [ -e /sync/hold ] || return 0; for _h in $(seq 1 60); do [ -e /sync/hold ] || return 0; sleep 1; done; }
check() { # description condition-command...
    wait_hold
    desc=$1; shift
    if "$@" >/dev/null 2>"$HOME/chk.err"; then okc=$((okc + 1)); echo "ok   $desc"; else echo "FAIL $desc $(tail -3 "$HOME/chk.err")"; fail=$((fail + 1)); fi
}
rk() { kreadconfig6 --file kwinrc --group "$1" --key "$2"; }
loaded() { qdbus6 org.kde.KWin /Effects org.kde.kwin.Effects.isEffectLoaded "$1"; }
is_loaded() { [ "$(loaded "$1")" = true ]; }
not_loaded() { [ "$(loaded "$1")" != true ]; }
script_on() { [ "$(qdbus6 org.kde.KWin /Scripting org.kde.kwin.Scripting.isScriptLoaded klass)" = true ]; }
script_off() { ! script_on; }
eq() { [ "$1" = "$2" ] || { echo "   got [$1] want [$2]" >&2; false; }; }
diff_show() { diff "$@" >&2; }
dump() { for g in Plugins Windows Desktops; do awk -v g="[$g]" '/^\[/ { on = ($0 == g) } on && NF && !/^Id_/' "$HOME/.config/kwinrc" | sort; done; }
# KWin's live options (what edge tiling and snapping really use), read by a script that calls a D-Bus method nobody serves
live_opts() {
    cat >"$HOME/opts.js" <<'JS'
callDBus("org.klass.Probe", "/p", "org.klass.Probe", "report", "OPT tiling=" + options.electricBorderTiling + " max=" + options.electricBorderMaximize + " border=" + options.borderSnapZone + " win=" + options.windowSnapZone + " center=" + options.centerSnapZone);
callDBus("org.kde.KWin", "/Scripting", "org.kde.kwin.Scripting", "unloadScript", "klass-optprobe");
JS
    timeout 6 dbus-monitor "interface='org.klass.Probe'" >"$HOME/opts.out" 2>&1 &
    sleep 1
    qdbus6 org.kde.KWin /Scripting org.kde.kwin.Scripting.unloadScript klass-optprobe >/dev/null 2>&1
    _id=$(qdbus6 org.kde.KWin /Scripting org.kde.kwin.Scripting.loadScript "$HOME/opts.js" klass-optprobe)
    qdbus6 org.kde.KWin /Scripting/Script$_id org.kde.kwin.Script.run >/dev/null
    sleep 1.5
    grep -o 'OPT.*' "$HOME/opts.out" | tr -d '"' | tail -1
    wait
}
wait_effect() { for _ in $(seq 1 30); do is_loaded "$1" && return 0; sleep 0.5; done; return 1; }

# the user's Plasma settings before Klass: wrap-around on, focus under mouse, fade chosen, one row of three desktops
w() { kwriteconfig6 --file kwinrc --group "$1" --key "$2" "$3"; }
w Windows FocusPolicy FocusUnderMouse; w Windows RollOverDesktops true
w Desktops Number 3; w Desktops Rows 1; w Plugins fadeEnabled true
w Windows BorderSnapZone 15; w Script-klass focusFollowsMouse true
dump >"$HOME/before.txt"

start_kwin() {
    kwin_wayland --virtual --no-lockscreen --width 1280 --height 720 $KWIN_EXTRA >"$HOME/kwin.log" 2>&1 &
    echo $! >"$HOME/kwin.pid"
    for _ in $(seq 1 40); do qdbus6 org.kde.KWin /KWin org.kde.KWin.supportInformation >/dev/null 2>&1 && break; sleep 0.5; done
    sleep 3
}
stop_kwin() {
    _kp=$(cat "$HOME/kwin.pid" 2>/dev/null || true)
    if [ -n "$_kp" ]; then kill "$_kp" 2>/dev/null || true; fi
    sleep 2
    rm -f "$HOME/kwin.pid"
}
# the new login install.sh asks for: Plasma's env script sets QT_PLUGIN_PATH to the effects under ~/.local, then KWin starts again
relogin() { envsh=$HOME/.config/plasma-workspace/env/klass.sh; [ -f "$envsh" ] && . "$envsh"; stop_kwin; start_kwin; }


start_kwin
grp setup
if [ "$GON" = 1 ]; then
echo "-- install"
datadir=${XDG_DATA_HOME:-$HOME/.local/share}
[ -z "$KLASS_SEED_ONLY" ] && [ -z "$KLASS_BUILD_SEED" ] && [ -d "$repo/.klass-build-seed" ] && export KLASS_BUILD_SEED=$repo/.klass-build-seed
(cd "$repo" && sh tools/install.sh </dev/null >"$HOME/install.log" 2>&1); tail -3 "$HOME/install.log"
if [ -n "$KLASS_SEED_ONLY" ]; then rm -rf "$repo/.klass-build-seed"; cp -a "$HOME/.cache/klass-build" "$repo/.klass-build-seed"; stop_kwin; echo "seed: built"; exit 0; fi
relogin
sleep 3
fi
grp cli
if [ "$GON" = 1 ]; then
check "install: klass-mode installed" test -x "$HOME/.local/bin/klass-mode"
# an atomic image that ships the headers of its own KWin (KDE Linux) builds on the host: no toolbox (whose Arch KWin differs from the
# git KWin it runs, so the effects would never load), and the effects in the build tree are for exactly the running KWin
case " $(. /etc/os-release; echo "$ID") " in *" kde-linux "*)
    check "install (KDE Linux): built on the host, not in a toolbox container" sh -c '! grep -q "container named" "$HOME/install.log" && grep -q "Built and installed the compiled effects" "$HOME/install.log"'
    check "install (KDE Linux): effects recorded for the running KWin" eq "$(cat "$HOME/.local/share/klass/kwin-version")" "$(kwin_wayland --version | sed -n 's/^kwin[a-z_]* //p')" ;;
esac
check "install: ~/.local/bin in the session PATH" grep -qx "PATH=$HOME/.local/bin\${PATH:+:\$PATH}" "$HOME/.config/environment.d/klass-path.conf"
check "install: PATH env script adds ~/.local/bin once" eq "$(PATH=/usr/bin:$HOME/.local/bin sh -c ". $HOME/.config/plasma-workspace/env/klass-path.sh; echo \$PATH")$(PATH=/usr/bin sh -c ". $HOME/.config/plasma-workspace/env/klass-path.sh; echo \$PATH")" "/usr/bin:$HOME/.local/bin$HOME/.local/bin:/usr/bin"
check "install: automatic updates on by default" test ! -e "$HOME/.local/share/klass/updates-off"
check "install: desktop file has the shortcut" grep -q "X-KDE-Shortcuts=Meta+Ctrl+Shift+K" "$HOME/.local/share/applications/klass-mode.desktop"
check "install: kwinrc does not switch Plasma effects off" eq "$(rk Plugins fadeEnabled)$(rk Plugins slideEnabled)" true
check "install: klass effects not enabled in kwinrc" eq "$(rk Plugins klass_motionEnabled)" ""

fi
rc_is() { want=$1; shift; "$@" >/dev/null 2>&1; [ $? = "$want" ]; }
stdout_has() { pat=$1; shift; "$@" 2>/dev/null | grep -q -- "$pat"; }
stderr_has() { pat=$1; shift; "$@" 2>&1 >/dev/null | grep -q -- "$pat"; }
stderr_empty() { [ -z "$("$@" 2>&1 >/dev/null)" ]; }
if [ "$GON" = 1 ]; then
echo "-- command line of the three tools: help, version, errors, completions, man pages"
for t in klass-mode klass-update niri2klass; do
    check "$t: -h exits 0 and prints Usage on stdout" sh -c "$t -h | grep -q '^Usage: $t'"
    check "$t: --help exits 0, stdout only" rc_is 0 "$t" --help
    check "$t: --help prints nothing on stderr" stderr_empty "$t" --help
    check "$t: --help has the man-style sections" sh -c "$t --help | grep -q '^Examples:' && $t --help | grep -q '^Exit status:' && $t --help | grep -q '^See also:'"
    check "$t: --help fits 80 columns" sh -c "$t --help | awk 'length > 80 { bad = 1 } END { exit bad }'"
    check "$t: -V prints '$t VERSION'" sh -c "$t -V | grep -q '^$t [0-9]'"
    check "$t: --version exits 0" rc_is 0 "$t" --version
    check "$t: unknown option exits 2" rc_is 2 "$t" --foo
    check "$t: unknown option message" stderr_has "^$t: unknown option '--foo'" "$t" --foo
    check "$t: unknown option gives the Try line" stderr_has "^Try '$t --help' for more information" "$t" --foo
    check "$t: nothing on stdout for an error" sh -c "[ -z \"\$($t --foo 2>/dev/null)\" ]"
done
for t in klass-mode klass-update; do
    check "$t: no command exits 2" rc_is 2 "$t"
    check "$t: unknown command exits 2" rc_is 2 "$t" frobnicate
    check "$t: unknown command message" stderr_has "unknown command 'frobnicate'" "$t" frobnicate
    check "$t: help exits 0" rc_is 0 "$t" help
    check "$t: help COMMAND exits 0" sh -c "$t help status | grep -q '^Usage: $t .*status'"
    check "$t: COMMAND --help exits 0" sh -c "$t status --help | grep -q '^Usage: $t .*status'"
    check "$t: help with an unknown command exits 2" rc_is 2 "$t" help frobnicate
    check "$t: --color without value exits 2" rc_is 2 "$t" status --color
    check "$t: --color=bogus exits 2" rc_is 2 "$t" --color=bogus status
    check "$t: -- ends the options" rc_is 2 "$t" -- --help
    check "$t: --color=never has no escape codes" sh -c "[ -z \"\$($t --color=never --help | grep -c \"\$(printf '\\033')\" | grep -v '^0$')\" ]"
    check "$t: --color=always bolds the headings" sh -c "$t --color=always --help | grep -q \"\$(printf '\\033')\\[1mUsage:\""
    check "$t: NO_COLOR keeps --color=auto plain" sh -c "NO_COLOR=1 $t --color=auto --help | grep -vq \"\$(printf '\\033')\""
    check "$t: completion needs a shell (exit 2)" rc_is 2 "$t" completion
    check "$t: completion rejects an unknown shell (exit 2)" rc_is 2 "$t" completion tcsh
done
for t in klass-update; do
    for c in check install kwin enable disable status log completion help; do
        check "$t: $c --help exits 0" sh -c "$t $c --help | grep -q '^Usage: $t'"
    done
done
for c in klass plasma toggle status export import completion help; do
    check "klass-mode: $c --help exits 0" sh -c "klass-mode $c --help | grep -q '^Usage: klass-mode'"
done
echo "-- klass-mode export / import"
io=$HOME/io; mkdir -p "$io"; datadir=${XDG_DATA_HOME:-$HOME/.local/share}
w Script-klass animationsSlowdown 2.5; w Script-klass key1_overview Meta+Tab; w Script-klass tiledDesktopsRegex 'a\d b'
w Script-karousel gapsOuterTop 17; w Script-karousel stackOffsetX 9; w Script-karousel stackColumnsByDefault true
klass-mode export "$io/a.conf" >"$io/out.txt" 2>&1
check "export: says where it wrote and how many" grep -q "^Exported [0-9][0-9]* settings to $io/a.conf" "$io/out.txt"
check "export: header comment" sh -c "head -1 '$io/a.conf' | grep -q '^# Klass settings, [0-9-]*, klass-mode import FILE to restore'"
check "export: key=value lines" grep -qx "animationsSlowdown=2.5" "$io/a.conf"
check "export: shortcut keys included" grep -qx "key1_overview=Meta+Tab" "$io/a.conf"
check "export: no group header" sh -c "! grep -q '^\[' '$io/a.conf'"
check "export: to stdout, note on stderr" sh -c "klass-mode export 2>'$io/err.txt' >'$io/b.conf'; grep -q '^klass-mode: exported [0-9]* settings' '$io/err.txt' && ! grep -q exported '$io/b.conf' && grep -qx 'animationsSlowdown=2.5' '$io/b.conf'"
check "export: file and stdout hold the same lines" sh -c "diff '$io/a.conf' '$io/b.conf'"
w Script-klass animationsSlowdown 9; w Script-klass key1_overview Meta+O; kwriteconfig6 --file kwinrc --group Script-klass --key tiledDesktopsRegex --delete
check "import --dry-run: shows old -> new" sh -c "klass-mode import --dry-run '$io/a.conf' | grep -q 'animationsSlowdown: 9 -> 2.5'"
check "import --dry-run: shows an unset key" sh -c "klass-mode import -n '$io/a.conf' | grep -q 'tiledDesktopsRegex: (unset) -> a'"
check "import --dry-run: writes nothing" eq "$(rk Script-klass animationsSlowdown)$(rk Script-klass key1_overview)" "9Meta+O"
check "import: restores the changed values" sh -c "klass-mode import '$io/a.conf' | grep -q '^Imported [0-9]* settings'"
check "import: animationsSlowdown back" eq "$(rk Script-klass animationsSlowdown)" 2.5
check "import: shortcut key back" eq "$(rk Script-klass key1_overview)" Meta+Tab
check "import: value with a backslash survives" eq "$(rk Script-klass tiledDesktopsRegex)" 'a\d b'
printf '# pasted\n\n[Script-klass]\nanimationsSlowdown=4\nthis is not a setting\n[Other]\nzzz=1\n' >"$io/p.conf"
check "import: snippet with header imports" rc_is 0 klass-mode import "$io/p.conf"
check "import: snippet value written" eq "$(rk Script-klass animationsSlowdown)" 4
check "import: a bad line warns" stderr_has "warning: line 5" klass-mode import "$io/p.conf"
check "import: another group is not imported" eq "$(rk Other zzz)" ""
check "import: a missing file exits 1" rc_is 1 klass-mode import "$io/nonexistent.conf"
check "import: no file exits 2" rc_is 2 klass-mode import
printf '# nothing\njunk\n' >"$io/n.conf"
check "import: nothing importable exits 1" rc_is 1 klass-mode import "$io/n.conf"
check "import --karousel: copies a value" sh -c "klass-mode import --karousel | grep -q '^Imported'"
check "import --karousel: gapsOuterTop arrived" eq "$(rk Script-klass gapsOuterTop)" 17
check "import --karousel: stackOffsetX skipped" eq "$(rk Script-klass stackOffsetX)$(rk Script-klass stackColumnsByDefault)" ""
check "import --karousel: says what it skipped" stderr_has "Skipped 2" klass-mode import --karousel
check "import --karousel --dry-run: writes nothing" sh -c "kwriteconfig6 --file kwinrc --group Script-karousel --key gapsOuterTop 21; klass-mode import --karousel -n | grep -q 'gapsOuterTop: 17 -> 21' && [ \$(kreadconfig6 --file kwinrc --group Script-klass --key gapsOuterTop) = 17 ]"
check "import --karousel: with a FILE exits 2" rc_is 2 klass-mode import --karousel "$io/a.conf"
kwriteconfig6 --file kwinrc --group Script-karousel --delete-group >/dev/null 2>&1 || sed -i '/^\[Script-karousel\]/,/^$/d' "$HOME/.config/kwinrc"
check "import --karousel: no Karousel settings exits 1" rc_is 1 klass-mode import --karousel
check "help: klass-mode import --help fits 80 columns" sh -c "klass-mode import --help | awk 'length > 80 { bad = 1 } END { exit bad }'"
check "help: klass-mode export --help fits 80 columns" sh -c "klass-mode export --help | awk 'length > 80 { bad = 1 } END { exit bad }'"
check "help: bash completion offers import" bash -c ". '$datadir/bash-completion/completions/klass-mode'; COMP_WORDS=(klass-mode imp); COMP_CWORD=1; _klass_mode; [ \"\${COMPREPLY[0]}\" = import ]"
check "klass-mode: options after the command (status --no-osd -q)" rc_is 0 sh -c "klass-mode status --no-osd -q || [ \$? = 3 ]"
check "klass-update: -y rejected for status (exit 2)" rc_is 2 klass-update -y status
check "klass-update: --force rejected for check (exit 2)" rc_is 2 klass-update check --force
check "klass-update: log -n needs a number (exit 2)" rc_is 2 klass-update log -n abc
check "klass-update: old spelling 'on' still works" rc_is 0 klass-update on
check "klass-update: old spelling 'off' still works" rc_is 0 klass-update off
check "klass-update: 'enable' works" rc_is 0 klass-update enable
check "klass-update: status exits 0" rc_is 0 klass-update status
check "klass-update: status --json is valid JSON" sh -c "klass-update status --json | python3 -m json.tool"
check "klass-update: status --json has the documented keys" sh -c "klass-update status --json | python3 -c 'import json, sys; d = json.load(sys.stdin); assert {\"version\", \"latest\", \"last_check\", \"kwin_built\", \"kwin_running\", \"effects_current\", \"automatic\", \"units\", \"log\"} <= set(d)'"
check "klass-update: status -q prints nothing" sh -c "[ -z \"\$(klass-update -q status)\" ]"
check "klass-update: log exits 0" rc_is 0 klass-update log -n 5
check "klass-update: a release answer that is not JSON prints no traceback" sh -c "echo 'not json' >'$HOME/rel.json'; ! KLASS_UPDATE_API=file://'$HOME'/rel.json klass-update install 2>&1 | grep -q Traceback"
check "klass-update: install with an unreachable server exits 1" rc_is 1 env KLASS_UPDATE_API=file:///nonexistent klass-update install
check "niri2klass: a missing config exits 1 with a message" stderr_has "^niri2klass: can't read /nonexistent/x.kdl" niri2klass /nonexistent/x.kdl
check "niri2klass: a missing config exits 1" rc_is 1 niri2klass /nonexistent/x.kdl
check "niri2klass: an extra argument exits 2" rc_is 2 niri2klass a b c
check "niri2klass: --completion needs a known shell (exit 2)" rc_is 2 niri2klass --completion tcsh
check "niri2klass: --json of the repository's default config" sh -c "niri2klass --json '$repo/src/tests/fixtures/niri-default.kdl' 2>/dev/null | python3 -m json.tool"
check "niri2klass: default config path is used" sh -c "mkdir -p '$HOME/.config/niri' && cp '$repo/src/tests/fixtures/niri-default.kdl' '$HOME/.config/niri/config.kdl' && niri2klass --json 2>/dev/null | python3 -m json.tool; r=\$?; rm -rf '$HOME/.config/niri'; exit \$r"
check "niri2klass: -q hides the skipped lines" stderr_empty niri2klass -q --json "$repo/src/tests/fixtures/niri-default.kdl"
check "niri2klass: an unclosed type annotation exits non-zero without hanging" sh -c "printf '(' >'$HOME/bad.kdl'; timeout 10 niri2klass --json '$HOME/bad.kdl' >/dev/null 2>&1; rc=\$?; [ \$rc -ne 0 ] && [ \$rc -ne 124 ]"
check "niri2klass: a multi-line spawn-sh bind makes a valid .desktop file (no raw line break)" python3 -I -c "import importlib.util as u; sp = u.spec_from_file_location('n', '$repo/tools/niri2klass.py'); n = u.module_from_spec(sp); sp.loader.exec_module(n); t = n.spawn_files([('Meta+M', ['sh', '-c', 'echo a' + chr(10) + ' echo b'])]); assert all(l == '' or '=' in l or l[0] in '[#' for v in t.values() for l in v.split(chr(10))), t"
check "niri2klass: -- ends the options" stderr_has "can't read --json" niri2klass -- --json
datadir=${XDG_DATA_HOME:-$HOME/.local/share}
for t in klass-mode klass-update niri2klass; do
    check "install: man page $t.1 installed" test -s "$datadir/man/man1/$t.1"
    check "install: bash completion for $t" test -s "$datadir/bash-completion/completions/$t"
    check "install: zsh completion for $t" test -s "$datadir/zsh/site-functions/_$t"
    check "install: fish completion for $t" test -s "$HOME/.config/fish/completions/$t.fish"
    check "install: bash completion of $t parses (bash -n)" bash -n "$datadir/bash-completion/completions/$t"
    if command -v man >/dev/null 2>&1; then
        check "install: $t's man page renders without warnings (man)" sh -c "[ -z \"\$(MANWIDTH=80 man --warnings -l '$datadir/man/man1/$t.1' 2>&1 >/dev/null)\" ]"
        check "install: man finds $t through PATH" sh -c "man -w $t | grep -q '$t.1'"
    elif command -v groff >/dev/null 2>&1; then
        check "install: $t's man page renders without warnings (groff)" sh -c "[ -z \"\$(groff -man -ww -Tutf8 -z '$datadir/man/man1/$t.1' 2>&1)\" ]"
    fi
    if command -v zsh >/dev/null 2>&1; then check "install: zsh completion of $t parses (zsh -n)" zsh -n "$datadir/zsh/site-functions/_$t"; fi
    if command -v fish >/dev/null 2>&1; then check "install: fish completion of $t parses (fish --no-execute)" fish --no-execute "$HOME/.config/fish/completions/$t.fish"; fi
done
check "install: bash completion completes klass-mode commands" bash -c ". '$datadir/bash-completion/completions/klass-mode'; COMP_WORDS=(klass-mode to); COMP_CWORD=1; _klass_mode; [ \"\${COMPREPLY[0]}\" = toggle ]"
check "install: bash completion completes niri2klass options" bash -c ". '$datadir/bash-completion/completions/niri2klass'; COMP_WORDS=(niri2klass --rem); COMP_CWORD=1; _niri2klass; [ \"\${COMPREPLY[0]}\" = --remove-spawn ]"

fi
klass_state() {
    check "$1: klass mode" eq "$(rk Plugins klassEnabled)" true
    check "$1: script loaded" script_on
    check "$1: klass_motion loaded" is_loaded klass_motion
    check "$1: klass_decorations loaded" is_loaded klass_decorations
    check "$1: slide unloaded" not_loaded slide
    check "$1: fade unloaded" not_loaded fade
    check "$1: focus policy ClickToFocus" eq "$(rk Windows FocusPolicy)" ClickToFocus
    check "$1: rollover false" eq "$(rk Windows RollOverDesktops)" false
    check "$1: rows follow the live desktop count (dynamic desktops)" eq "$(rk Desktops Rows)" "$(qdbus6 org.kde.KWin /VirtualDesktopManager org.freedesktop.DBus.Properties.Get org.kde.KWin.VirtualDesktopManager count)"
    check "$1: user focus policy kept" eq "$(rk Klass-mode focusPolicy)" FocusUnderMouse
    check "$1: user rollover kept" eq "$(rk Klass-mode rollOver)" true
    check "$1: user rows kept" eq "$(rk Klass-mode rows)" 1
    check "$1: edge tiling and snapping off in kwinrc" eq "$(rk Windows ElectricBorderTiling)$(rk Windows ElectricBorderMaximize)$(rk Windows BorderSnapZone)$(rk Windows WindowSnapZone)$(rk Windows CenterSnapZone)" falsefalse000
    check "$1: user snap zone kept" eq "$(rk Klass-mode borderSnapZone)" 15
    check "$1: edge tiling and snapping off in KWin" eq "$(live_opts)" "OPT tiling=false max=false border=0 win=0 center=0"
}
plasma_state() {
    check "$1: plasma mode" eq "$(rk Plugins klassEnabled)" false
    check "$1: script not loaded" script_off
    check "$1: klass_motion unloaded" not_loaded klass_motion
    check "$1: klass_decorations unloaded" not_loaded klass_decorations
    check "$1: klass_swipe unloaded" not_loaded klass_swipe
    check "$1: slide loaded" is_loaded slide
    check "$1: fade loaded (user chose it)" is_loaded fade
    check "$1: focus policy back" eq "$(rk Windows FocusPolicy)" FocusUnderMouse
    check "$1: rollover back" eq "$(rk Windows RollOverDesktops)" true
    check "$1: rows back" eq "$(rk Desktops Rows)" 1
    check "$1: edge tiling and snapping back in kwinrc (default keys removed)" eq "$(rk Windows ElectricBorderTiling)$(rk Windows ElectricBorderMaximize)$(rk Windows WindowSnapZone)$(rk Windows CenterSnapZone)/$(rk Windows BorderSnapZone)" "/15"
    check "$1: edge tiling and snapping back in KWin" eq "$(live_opts)" "OPT tiling=true max=true border=15 win=10 center=0"
    check "$1: saved values gone" eq "$(rk Klass-mode focusPolicy)$(rk Klass-mode rows)" ""
}
if [ "$GON" = 1 ]; then
klass_state "after install"
check "import: reaches the running Klass (backup file follows)" sh -c "kwriteconfig6 --file kwinrc --group Script-klass --key animationsSlowdown 3.5; klass-mode import '$io/a.conf' >/dev/null; sleep 3; [ \$(kreadconfig6 --file '$HOME/.config/klass-settings-backup' --group Script-klass --key animationsSlowdown) = 2.5 ]"
# the import checks changed real settings: put them back so the later checks start from the defaults
for _k in animationsSlowdown key1_overview tiledDesktopsRegex; do kwriteconfig6 --file kwinrc --group Script-klass --key $_k --delete; done; sleep 1
for step in plasma klass plasma; do
    echo "-- klass-mode $step"
    klass-mode $step --no-osd
    sleep 1
    if [ $step = klass ]; then klass_state "$step"; else plasma_state "$step"; fi
done
fi
grp modes
if [ "$GON" = 1 ]; then
echo "-- Plasma mode switched on without klass-mode (KWin Scripts page): the values saved before stay the user's"
klass-mode klass --no-osd; sleep 2
w Plugins klassEnabled false
klass-mode klass --no-osd; sleep 2
klass-mode plasma --no-osd; sleep 1
plasma_state "after a leftover Klass mode"
check "after a leftover Klass mode: user desktops back" eq "$(qdbus6 org.kde.KWin /VirtualDesktopManager org.freedesktop.DBus.Properties.Get org.kde.KWin.VirtualDesktopManager count)" 3
echo "-- fast switching: the effects are all there after every switch to Klass"
for round in 1 2 3 4 5 6; do
    klass-mode plasma --no-osd
    [ $((round % 2)) = 0 ] && sleep 0.3
    klass-mode klass --no-osd
    sleep 8
    check "fast $round: klass_decorations loaded" is_loaded klass_decorations
    check "fast $round: klass_motion loaded" is_loaded klass_motion
    check "fast $round: klass_swipe loaded" is_loaded klass_swipe
    check "fast $round: script loaded" script_on
done
echo "-- timing: a switch is done when klass-mode returns (no waiting after it), quickly, and stays done"
fi
ms() { echo $(($(date +%s%N) / 1000000)); }
klass_now() {
    script_on && is_loaded klass_decorations && is_loaded klass_motion && is_loaded klass_swipe && is_loaded klass_overview &&
        is_loaded klass_desktop_switch && not_loaded slide && not_loaded fade && not_loaded overview && not_loaded scale &&
        eq "$(rk Windows FocusPolicy)" ClickToFocus
}
plasma_now() {
    script_off && not_loaded klass_decorations && not_loaded klass_motion && not_loaded klass_overview && is_loaded slide &&
        is_loaded fade && is_loaded overview && eq "$(rk Windows FocusPolicy)" FocusUnderMouse
}
if [ "$GON" = 1 ]; then
klass-mode klass --no-osd; sleep 8
check "full install: Klass mode swaps Plasma's Overview for klass_overview" klass_now
qdbus6 org.kde.kglobalaccel /component/klass org.kde.kglobalaccel.Component.invokeShortcut overview >/dev/null 2>&1; sleep 3
check "full install: Klass's overview bind opens klass_overview" sh -c "qdbus6 org.kde.KWin /Effects org.kde.kwin.Effects.activeEffects 2>/dev/null | grep -qx klass_overview"
qdbus6 org.kde.kglobalaccel /component/klass org.kde.kglobalaccel.Component.invokeShortcut overview >/dev/null 2>&1; sleep 2
max_ms=700
hold_others
sleep 3
for round in 1 2 3; do
    t0=$(ms); klass-mode plasma --no-osd; t1=$(ms)
    check "timing $round: Plasma mode when klass-mode plasma returns" plasma_now
    sleep 3
    check "timing $round: still Plasma mode 3 s later" plasma_now
    t2=$(ms); klass-mode klass --no-osd; t3=$(ms)
    check "timing $round: Klass mode when klass-mode klass returns" klass_now
    sleep 3
    check "timing $round: still Klass mode 3 s later" klass_now
    echo "     round $round: to Plasma $((t1 - t0)) ms, to Klass $((t3 - t2)) ms"
    # a busy machine only makes a round slower, so the speed is judged on the fastest of the three
    [ "$round" = 1 ] || [ $((t1 - t0)) -lt "$best_p" ] && best_p=$((t1 - t0))
    [ "$round" = 1 ] || [ $((t3 - t2)) -lt "$best_k" ] && best_k=$((t3 - t2))
done
check "timing: to Plasma within $max_ms ms (fastest of 3 rounds, $best_p ms)" test "$best_p" -lt $max_ms
check "timing: to Klass within $max_ms ms (fastest of 3 rounds, $best_k ms)" test "$best_k" -lt $max_ms
release_others
echo "-- a klass effect unloaded and loaded again while Klass runs gets its state from the script within a few seconds"
fi
state_of() { qdbus6 org.kde.KWin "$1" "$2.debugState" 2>/dev/null; }
wait_state() { for _ in $(seq 1 12); do [ "$(state_of "$1" "$2")" = "$3" ] && return 0; sleep 0.5; done; return 1; }
if [ "$GON" = 1 ]; then
for pair in "klass_decorations /KlassDecorations org.kde.klass.Decorations config" "klass_overview /KlassOverview org.kde.klass.Overview style"; do
    set -- $pair
    wait_state "$2" "$3" "$4"
    check "reload $1: has its state at first" eq "$(state_of "$2" "$3")" "$4"
    qdbus6 org.kde.KWin /Effects org.kde.kwin.Effects.unloadEffect "$1" >/dev/null 2>&1
    qdbus6 org.kde.KWin /Effects org.kde.kwin.Effects.loadEffect "$1" >/dev/null 2>&1
    check "reload $1: loaded again" is_loaded "$1"
    sleep 1
    check "reload $1: its D-Bus object is still there" qdbus6 org.kde.KWin "$2"
    wait_state "$2" "$3" "$4"
    check "reload $1: gets its state back" eq "$(state_of "$2" "$3")" "$4"
done
fi
grp gest
if [ "$GON" = 1 ]; then
echo "-- touchpad gestures: klass_swipe's debug hook feeds a synthetic swipe through the real input spies and filters"
fi
swipe() { qdbus6 org.kde.KWin /KlassSwipe org.kde.kwin.KWin.SwipeEffect.debugSwipe "$1" "$2" "${3:-0}"; }
# KWin's own gestures count as triggered from 200 units of travel
# the field of the hook's JSON: poll (the swipe as the script polls it), fired, consumed
kwin_saw() { sleep 1; qdbus6 org.kde.KWin /KlassSwipe org.kde.kwin.KWin.SwipeEffect.debugProbeHits; } # how many of KWin's own gestures (4 probes, one per direction; the wrong directions are cancelled, which fires them too) saw the last swipe: 0 if none
swf() { swipe "$1" "$2" "${4:-0}" | python3 -c "import sys,json;d=json.load(sys.stdin);print($3)"; }
reload_swipe() {
    qdbus6 org.kde.KWin /Effects org.kde.kwin.Effects.unloadEffect klass_swipe >/dev/null 2>&1
    qdbus6 org.kde.KWin /Effects org.kde.kwin.Effects.loadEffect klass_swipe >/dev/null 2>&1
    wait_effect klass_swipe; sleep 1
}
if [ "$GON" = 1 ]; then
sleep 2
check "gestures: the debug hook answers" test -n "$(swipe 3 '20,0;end')"
check "gestures: natural() answers true or false" test "$(qdbus6 org.kde.KWin /KlassSwipe org.kde.kwin.KWin.SwipeEffect.natural)" = false
check "gestures defaults: 3 fingers horizontal is the view scroll" eq "$(swf 3 '20,0;30,0;40,0;end' "d['poll']['a'] + d['poll']['phase'] + str(len(d['poll']['ev']))")" "sh3"
check "gestures defaults: 4 fingers vertical is the overview" eq "$(swf 4 '0,20;0,30;end' "d['poll']['a'] + d['poll']['phase'] + str(len(d['poll']['ev']))")" "ov2"
check "gestures defaults: nothing is run once" eq "$(swf 3 '20,0;30,0;end' "d['fired']")" "[]"
check "gestures defaults: 3 fingers vertical is not the view scroll's" eq "$(swf 3 '0,-20;0,-30;end' "d['poll']['phase'] + str(len(d['poll']['ev']))")" "v0"
check "gestures defaults: 5 fingers (no bind) are not consumed" eq "$(swf 5 '-50,0;-50,0;-50,0;end' "d['consumed']")" "[False, False, False, False, False]"
swipe 5 '-90,0;-90,0;-90,0;end' >/dev/null
check "gestures defaults: 5 fingers reach KWin" test "$(kwin_saw)" -gt 0
w Script-klass gestureBinds "5+SwipeLeft=focus-left
5+SwipeUp=focus-up@50
4+SwipeLeft=column-move-left
4+SwipeHorizontal=focus-right
4+SwipeVertical=overview
Meta+5+SwipeDown=desktop-next
5+SwipeSideways=focus-left
Meta+3+SwipeUp=focus-window-up-or-bottom
MouseBack+3+SwipeLeft=focus-left
MouseForward+MouseBack+4+SwipeUp=focus-right
3+SwipeHorizontal=view-scroll
3+SwipeVertical=desktop-switch"
reload_swipe
check "gestures binds: reloaded" is_loaded klass_swipe
check "gestures discrete: a swipe past the threshold runs the action once" eq "$(swf 5 '-30,0;-40,0;-50,0;-200,0;end' "d['fired']")" "['focus-left']"
swipe 5 '-100,0;-100,0;-100,0;end' >/dev/null
check "gestures discrete: ... and is consumed, KWin does not see it" eq "$(kwin_saw)" 0
check "gestures discrete: every event of it is consumed" eq "$(swf 5 '-100,0;-100,0;-100,0;end' "set(d['consumed'])")" "{True}"
check "gestures discrete: released before the threshold runs nothing" eq "$(swf 5 '-30,0;end' "d['fired']")" "[]"
check "gestures discrete: a cancelled swipe past the threshold is a release (a finger lifted early): it runs" eq "$(swf 5 '-60,0;-60,0;cancel' "d['fired']")" "['focus-left']"
check "gestures discrete: a slow release below the threshold decides cancel and runs nothing" eq "$(swf 5 '-20,0@100;-20,0@100;end' "d['fired'], d['decision']")" "[] cancel"
check "gestures discrete: a slow release past the threshold commits" eq "$(swf 5 '-60,0@100;-60,0@100;end' "d['fired'], d['decision']")" "['focus-left'] commit"
check "gestures discrete: a quick flick short of the threshold commits (velocity projection)" eq "$(swf 5 '-40,0@10;-40,0@10;end' "d['fired']")" "['focus-left']"
check "gestures discrete: going back before the release cancels" eq "$(swf 5 '-90,0@100;70,0@100;end' "d['fired']")" "[]"
check "gestures discrete: @50 repeats every 50 units of further travel" eq "$(swf 5 '0,-50;0,-50;0,-50;0,-50;0,-50;0,-50;end' "len(d['fired'])")" 5
check "gestures discrete: the repeats are the bound action" eq "$(swf 5 '0,-50;0,-50;0,-50;end' "d['fired']")" "['focus-up', 'focus-up']"
check "gestures unbound: only the begin and the first update are held, then it flows on" eq "$(swf 5 '50,0;50,0;50,0;end' "d['consumed']")" "[True, True, False, False, False]"
swipe 5 '90,0;90,0;90,0;end' >/dev/null
check "gestures unbound: ... KWin gets all of it" test "$(kwin_saw)" -gt 0
check "gestures unbound: ... and nothing of ours runs" eq "$(swf 5 '50,0;50,0;50,0;end' "d['fired']")" "[]"
check "gestures direction: a direction bind beats the axis bind (left)" eq "$(swf 4 '-60,0;-60,0;end' "d['fired']")" "['column-move-left']"
check "gestures direction: the axis bind runs for the other direction" eq "$(swf 4 '60,0;60,0;end' "d['fired']")" "['focus-right']"
check "gestures modifiers: a Meta bind does not run without Meta" eq "$(swf 5 '0,60;0,60;end' "d['fired']")" "[]"
check "gestures modifiers: ... and runs with it" eq "$(swf 5 '0,60;0,60;end' "d['fired']" 268435456)" "['desktop-next']"
check "gestures Meta+3 up: runs the discrete bind while Meta is held" eq "$(swf 3 '0,-60;0,-60;end' "d['fired']" 268435456)" "['focus-window-up-or-bottom']"
check "gestures Meta+3 up: the unmodified 3-finger vertical stays the desktop switch (nothing run once)" eq "$(swf 3 '0,-60;0,-60;end' "d['fired']")" "[]"
check "gestures Meta+3 down: Meta held, no bind for down: the desktop switch still follows" eq "$(swf 3 '0,60;0,60;end' "d['fired']" 268435456)" "[]"
check "gestures mouse: MouseBack+3+SwipeLeft runs with the back button held (bit 8)" eq "$(swf 3 '-60,0;-60,0;end' "d['fired']" 8)" "['focus-left']"
check "gestures mouse: ... not without it" eq "$(swf 3 '-60,0;-60,0;end' "d['fired']")" "[]"
check "gestures mouse: ... not with another button (forward)" eq "$(swf 3 '-60,0;-60,0;end' "d['fired']" 16)" "[]"
check "gestures mouse: two buttons as modifiers (forward+back, 4 fingers up)" eq "$(swf 4 '0,-60;0,-60;end' "d['fired']" 24)" "['focus-right']"
check "gestures mixed: a continuous bind on a finger count with discrete ones still follows the fingers" eq "$(swf 4 '0,20;0,30;end' "d['poll']['a'] + d['poll']['phase'] + str(len(d['poll']['ev']))")" "ov2"
swipe 4 '0,-130;0,-130;end' >/dev/null
check "gestures mixed: ... and KWin gets that swipe too (replayed)" test "$(kwin_saw)" -gt 0
check "gestures bad lines: skipped, the others work" eq "$(swf 3 '20,0;30,0;end' "d['poll']['a']")" "s"
w Script-klass gestureScroll false
w Script-klass gestureBinds ""
sed -i '/^gestureBinds=/d' "$HOME/.config/kwinrc"
reload_swipe
check "gestures migration: gestureScroll=false drops the 3-finger scroll (not polled at all)" eq "$(swf 3 '20,0;30,0;40,0;end' "d['poll']['a'] + d['poll']['phase']")" "i"
check "gestures migration: the overview stays" eq "$(swf 4 '0,20;0,30;end' "d['poll']['a']")" "o"
w Script-klass gestureScroll true
reload_swipe
check "gestures migration: back on" eq "$(swf 3 '20,0;30,0;40,0;end' "d['poll']['a']")" "s"
echo "-- touchpad pinch: three to five fingers, consumed when bound, a two-finger pinch is never touched"
fi
pinch() { qdbus6 org.kde.KWin /KlassSwipe org.kde.kwin.KWin.SwipeEffect.debugPinch "$1" "$2" "${3:-0}"; }
pwf() { pinch "$1" "$2" "${4:-0}" | python3 -c "import sys,json;d=json.load(sys.stdin);print($3)"; }
if [ "$GON" = 1 ]; then
w Script-klass gestureBinds "4+PinchIn=focus-left
4+PinchOut=focus-right@50
3+PinchIn=overview
Meta+5+PinchIn=focus-up"
reload_swipe
check "pinch: a bound pinch in past the threshold (scale 0.7) runs the action on release" eq "$(pwf 4 '0.95@50;0.85@50;0.7@50;end' "d['fired'], d['decision']")" "['focus-left'] commit"
check "pinch: ... every event of it is consumed" eq "$(pwf 4 '0.95@50;0.85@50;0.7@50;end' "set(d['consumed'])")" "{True}"
pinch 4 '0.95@50;0.85@50;0.7@50;end' >/dev/null
check "pinch: ... and KWin's own pinch gestures see nothing" eq "$(kwin_saw)" 0
check "pinch: a pinch that stops at scale 0.9 and lets go runs nothing" eq "$(pwf 4 '0.95@50;0.9@50;end' "d['fired'], d['decision']")" "[] cancel"
check "pinch: a cancelled pinch past the threshold runs nothing" eq "$(pwf 4 '0.85@50;0.65@50;cancel' "d['fired']")" "[]"
check "pinch: pinching in past the threshold and back out cancels" eq "$(pwf 4 '0.85@50;0.65@50;0.9@50;1.0@50;end' "d['fired']")" "[]"
check "pinch: @50 on PinchOut runs as the scale grows (not cancellable): 1.4 is 100 units, 1.6 is 150" eq "$(pwf 4 '1.1@50;1.4@50;1.6@50;end' "d['fired']")" "['focus-right', 'focus-right']"
check "pinch: an unbound direction is held, then replayed to KWin" eq "$(pwf 5 '1.05@20;1.1@20;1.2@20;end' "d['consumed']")" "[False, False, False, False, False]"
check "pinch: a bound finger count, the other direction: held for the first update, then passed" eq "$(pwf 3 '1.05@20;1.1@20;1.2@20;end' "d['consumed']")" "[True, True, False, False, False]"
pinch 3 '1.1@20;1.3@20;1.5@20;end' >/dev/null
check "pinch: ... KWin gets all of it" test "$(kwin_saw)" -gt 0
check "pinch: a two-finger pinch is never consumed" eq "$(pwf 2 '0.9@20;0.7@20;0.5@20;end' "d['consumed']")" "[False, False, False, False, False]"
check "pinch: a modifier bind does not run without the modifier" eq "$(pwf 5 '0.9@20;0.7@20;0.5@20;end' "d['fired']")" "[]"
check "pinch: ... and runs with it" eq "$(pwf 5 '0.9@20;0.7@20;0.5@20;end' "d['fired']" 268435456)" "['focus-up']"
check "pinch: a bad trigger line is skipped, the others work" eq "$(pwf 4 '0.9@50;0.7@50;end' "d['fired']")" "['focus-left']"
check "defaults: the shipped gestureBinds default is exactly niri's three lines (no pinch, no tiling)" python3 -I -c "
import xml.etree.ElementTree as E
for e in E.parse('$HOME/.local/share/kwin/scripts/klass/contents/config/main.xml').getroot().iter('{http://www.kde.org/standards/kcfg/1.0}entry'):
    if e.get('name') == 'gestureBinds':
        t = e.find('{http://www.kde.org/standards/kcfg/1.0}default').text
        assert t.strip().split() == ['3+SwipeHorizontal=view-scroll', '3+SwipeVertical=desktop-switch', '4+SwipeVertical=overview'], t
        break
else:
    raise SystemExit('no gestureBinds entry')
"
w Script-klass gestureBinds ""
sed -i '/^gestureBinds=/d' "$HOME/.config/kwinrc"
reload_swipe
echo "-- toggle, status"
klass-mode plasma --no-osd; sleep 1
klass-mode toggle --no-osd; sleep 1
klass_state "toggle"
check "status says klass" eq "$(klass-mode status | head -1)" "klass mode"
check "status exits 0 in Klass mode" rc_is 0 klass-mode -q status
check "status --json is valid JSON" sh -c "klass-mode status --json | python3 -m json.tool"
check "status --json says klass, script loaded" sh -c "klass-mode status --json | python3 -c 'import json, sys; d = json.load(sys.stdin); assert d[\"mode\"] == \"klass\" and d[\"script_loaded\"] is True and \"klass_motion\" in d[\"effects_loaded\"]'"
check "status -q prints nothing" sh -c '[ -z "$(klass-mode -q status)" ]'
klass-mode plasma --no-osd; sleep 1
check "status exits 3 in Plasma mode" rc_is 3 klass-mode -q status
check "status --json says plasma" sh -c "klass-mode status --json 2>/dev/null | python3 -c 'import json, sys; d = json.load(sys.stdin); assert d[\"mode\"] == \"plasma\" and d[\"script_loaded\"] is False'"
klass-mode toggle --no-osd; sleep 1
check "toggle from Plasma goes to Klass mode" rc_is 0 klass-mode -q status
fi
grp winsetup
if [ "$GON" = 1 ]; then
echo "-- with windows open: every way back from Plasma mode really tiles them and the Klass shortcuts work"
# Klass tiles only windows on exactly one activity, so the activity manager has to run; the windows are real Wayland clients
# (the path differs: /usr/lib/kactivitymanagerd on Arch, under libexec on Debian and Ubuntu; the D-Bus service file says where)
kamd=/usr/lib/kactivitymanagerd
[ -x "$kamd" ] || kamd=$(sed -n 's/^Exec=//p' /usr/share/dbus-1/services/org.kde.ActivityManager.service 2>/dev/null | cut -d' ' -f1)
[ -x "$kamd" ] && { nice "$kamd" >"$HOME/kamd.log" 2>&1 & sleep 3; }
WAYLAND_DISPLAY=$(ls "$XDG_RUNTIME_DIR" | grep -m1 '^wayland-[0-9]*$')
for _ in 1 2 3; do WAYLAND_DISPLAY=$WAYLAND_DISPLAY QT_QPA_PLATFORM=wayland konsole --separate >/dev/null 2>&1 & sleep 3; done
sleep 2
# "<windows> <windows without title bar> <index of the active one>": Klass takes the title bars off the windows it tiles
fi
layout_now() {
    cat >"$HOME/lay.js" <<'JS'
var n = 0, nb = 0, act = -1;
workspace.windowList().forEach(function (w) {
    if (!w.normalWindow) { return; }
    if (w === workspace.activeWindow) { act = n; }
    n++;
    if (w.noBorder) { nb++; }
});
callDBus("org.klass.Probe", "/p", "org.klass.Probe", "report", "LAY " + n + " " + nb + " " + act);
callDBus("org.kde.KWin", "/Scripting", "org.kde.kwin.Scripting", "unloadScript", "klass-layprobe");
JS
    timeout 6 dbus-monitor "interface='org.klass.Probe'" >"$HOME/lay.out" 2>&1 &
    _mon=$!
    sleep 0.7
    qdbus6 org.kde.KWin /Scripting org.kde.kwin.Scripting.unloadScript klass-layprobe >/dev/null 2>&1
    _id=$(qdbus6 org.kde.KWin /Scripting org.kde.kwin.Scripting.loadScript "$HOME/lay.js" klass-layprobe)
    qdbus6 org.kde.KWin /Scripting/Script$_id org.kde.kwin.Script.run >/dev/null
    sleep 1
    grep -o 'LAY [-0-9 ]*' "$HOME/lay.out" | tail -1 | cut -c5-
    kill $_mon 2>/dev/null; wait $_mon 2>/dev/null
}
all_tiled() { set -- $(layout_now); [ -n "$1" ] && [ "$1" -ge 3 ] && [ "$1" = "$2" ]; }
none_tiled() { set -- $(layout_now); [ -n "$1" ] && [ "$1" -ge 3 ] && [ "$2" = 0 ]; }
key() { qdbus6 org.kde.kglobalaccel "/component/$1" org.kde.kglobalaccel.Component.invokeShortcut "$2" >/dev/null 2>&1; sleep 1; }
# a Klass shortcut reaches the script: focus-left moves the focus, focus-right gives it back
shortcuts_work() {
    _a=$(layout_now | cut -d' ' -f3)
    key klass focus-left
    _b=$(layout_now | cut -d' ' -f3)
    key klass focus-right
    _c=$(layout_now | cut -d' ' -f3)
    [ "$_a" != "$_b" ] && [ "$_a" = "$_c" ]
}
if [ "$GON" = 1 ]; then
klass-mode klass --no-osd; sleep 3
if [ -n "$KLASS_SHARD" ]; then # shards: a Konsole needs longer to show up when the machine is full; wait for the three (and start one more when one never came)
    for _i in $(seq 1 60); do
        [ "$(layout_now | cut -d' ' -f1)" -ge 3 ] 2>/dev/null && break
        [ $((_i % 20)) = 0 ] && { WAYLAND_DISPLAY=$WAYLAND_DISPLAY QT_QPA_PLATFORM=wayland konsole --separate >/dev/null 2>&1 & }
        sleep 1
    done
    sleep 2
fi
fi
grp prev
if [ "$GON" = 1 ]; then
check "windows: tiled in Klass mode" all_tiled
check "windows: Klass shortcuts work in Klass mode" shortcuts_work

echo "-- gesture previews on real windows: pinch-close, cancel, tiling"
fi
jsprobe() { # JS that sets `out`; prints it
    cat >"$HOME/pr.js" <<JS
var out = "";
$1
callDBus("org.klass.Probe", "/p", "org.klass.Probe", "report", "PR " + out);
callDBus("org.kde.KWin", "/Scripting", "org.kde.kwin.Scripting", "unloadScript", "klass-prprobe");
JS
    timeout 6 dbus-monitor "interface='org.klass.Probe'" >"$HOME/pr.out" 2>&1 &
    _mon=$!
    sleep 0.7
    qdbus6 org.kde.KWin /Scripting org.kde.kwin.Scripting.unloadScript klass-prprobe >/dev/null 2>&1
    _id=$(qdbus6 org.kde.KWin /Scripting org.kde.kwin.Scripting.loadScript "$HOME/pr.js" klass-prprobe)
    qdbus6 org.kde.KWin /Scripting/Script$_id org.kde.kwin.Script.run >/dev/null
    sleep 1
    grep -o 'PR .*' "$HOME/pr.out" | tail -1 | cut -c4- | tr -d '"'
    kill $_mon 2>/dev/null; wait $_mon 2>/dev/null
}
# "<normal windows> <x> <width> <noBorder 1/0> <work area x> <work area width>" of the active window
act_info() { jsprobe 'var a = workspace.activeWindow; var area = workspace.clientArea(KWin.PlacementArea, a); out = [workspace.windowList().filter(function (w) { return w.normalWindow; }).length, Math.round(a.frameGeometry.x), Math.round(a.frameGeometry.width), a.noBorder ? 1 : 0, Math.round(area.x), Math.round(area.width)].join(" ");'; }
mframes() { qdbus6 org.kde.KWin /KlassMotion debugFrames "$1"; }
gest() { qdbus6 org.kde.KWin /KlassSwipe org.kde.kwin.KWin.SwipeEffect.debugGesture "$@" >/dev/null; }
# a pinch in, event by event with real time between them, frames painted meanwhile; $1: last scale, $2: release (end|cancel), $3: pause before the release in seconds
live_pinch() {
    mframes true >/dev/null
    gest pinch begin 4 ""
    for sc in 0.98 0.95 0.92 0.89 0.86 0.83 0.8 0.77 0.74 0.71 0.68 0.65; do
        gest pinch update 4 $sc
        sleep 0.05
        [ "$sc" = "$1" ] && break
    done
    sleep "${3:-0}"
    [ "${2:-end}" = none ] || gest pinch "${2:-end}" 4 ""
}
# frames as "phase zoom opacity" lines; the checks: max jump between consecutive frames, per phase change
frame_stats() { # file -> "frames maxjump_drag maxjump_release handoff_jump monotonic_release final_zoom final_opacity last_phase"
    python3 -I - "$1" <<'PY'
import json, sys
f = json.load(open(sys.argv[1]))
if not f:
    print("0 0 0 0 0 0 0 -")
    raise SystemExit
dragj = relj = hand = 0.0
mono = 1
for a, b in zip(f, f[1:]):
    d = max(abs(a[3] - b[3]), abs(a[2] - b[2]) * 5)  # opacity, or zoom (which spans a fifth of it)
    if a[1] == "d" and b[1] == "d":
        dragj = max(dragj, d)
    else:
        relj = max(relj, d)
        if a[1] != b[1]:
            hand = max(hand, d)
    if a[1] in "cx" and b[1] in "cx" and b[3] > a[3] + 0.002:
        mono = 0
last = f[-1]
print(len(f), round(dragj, 4), round(relj, 4), round(hand, 4), mono, last[2], last[3], last[1])
PY
}
if [ "$GON" = 1 ]; then
w Script-klass gestureBinds "4+PinchIn=window-close
4+SwipeLeft=window-tile-left
4+SwipeRight=window-tile-right
4+SwipeUp=window-tile-up
4+SwipeDown=window-tile-down"
reload_swipe
sleep 1
key klass focus-right; key klass focus-right
start_info=$(act_info)
check "preview: three tiled windows, the active one has a title bar off" eq "$(echo $start_info | cut -d' ' -f1,4)" "3 1"
# cancel: pinch in to 0.8 (p = 0.67: below the threshold), hold still, let go
live_pinch 0.8 end 0.3
sleep 1.2
mframes false >"$HOME/fr-cancel.json"
check "preview cancel: the window is still open" eq "$(act_info | cut -d' ' -f1)" 3
set -- $(frame_stats "$HOME/fr-cancel.json")
echo "   cancel frames=$1 maxjump drag=$2 release=$3 handoff=$4 monotonic-close=$5 last: zoom=$6 opacity=$7 phase=$8"
check "preview cancel: frames were painted (preview followed the fingers)" test "$1" -gt 8
check "preview cancel: the window springs back to identity (scale 1, opacity 1)" python3 -I -c "assert abs($6 - 1) < 0.002 and abs($7 - 1) < 0.002, ($6, $7)"
check "preview cancel: ... the last frame is the spring's, a cancel" eq "$8" k
check "preview cancel: no frame jumps (drag steps <= 0.1, release <= 0.1)" python3 -I -c "assert $2 <= 0.1 and $3 <= 0.1, ($2, $3)"
check "preview cancel: ... nothing runs" eq "$(qdbus6 org.kde.KWin /KlassSwipe org.kde.kwin.KWin.SwipeEffect.debugLive | python3 -c 'import sys,json;print(json.load(sys.stdin)["decision"])')" cancel
# a cancel by the touchpad (fingers interrupted) also springs back
live_pinch 0.68 cancel 0.1
sleep 1.2
mframes false >"$HOME/fr-cancel2.json"
check "preview cancel by the touchpad: the window is still open" eq "$(act_info | cut -d' ' -f1)" 3
set -- $(frame_stats "$HOME/fr-cancel2.json")
check "preview cancel by the touchpad: back to identity" python3 -I -c "assert abs($6 - 1) < 0.002 and abs($7 - 1) < 0.002, ($6, $7)"
# commit: pinch in to 0.65 (p = 1.17), let go
live_pinch 0.65 end 0.05
sleep 1.5
mframes false >"$HOME/fr-commit.json"
check "preview commit: the window is closed" eq "$(act_info | cut -d' ' -f1)" 2
set -- $(frame_stats "$HOME/fr-commit.json")
echo "   commit frames=$1 maxjump drag=$2 release=$3 handoff(c->x)=$4 monotonic=$5 last: zoom=$6 opacity=$7 phase=$8"
check "preview commit: the close animation went on after the release (frames of the closing window)" eq "$8" x
check "preview commit: no frame jumps (drag steps <= 0.1, release and handoff <= 0.12)" python3 -I -c "assert $2 <= 0.1 and $3 <= 0.12 and $4 <= 0.12, ($2, $3, $4)"
check "preview commit: scale and opacity only go down from the release on" eq "$5" 1
check "preview commit: ends fully faded" python3 -I -c "assert $7 < 0.05, $7"
# tiling: a swipe with the preview; the real windows (the active one is the 2nd of two now)
before=$(act_info)
gest swipe begin 4 ""; for dx in -10 -20 -20 -15; do gest swipe update 4 "$dx,0"; sleep 0.05; done; gest swipe end 4 ""
sleep 1.5
check "tile cancel (released below the threshold): the layout is unchanged" eq "$(act_info)" "$before"
swf 4 '-40,0@60;-40,0@60;-40,0@60;end' "d['fired'], d['decision']" >/dev/null
sleep 1.5
set -- $(act_info)
echo "   after tile-left: windows=$1 x=$2 width=$3 noBorder=$4 area x=$5 width=$6"
check "tile-left commit: the column is about half the work area wide" python3 -I -c "assert abs($3 - $6 / 2) <= $6 * 0.06, ($3, $6)"
check "tile-left commit: ... against the left edge" python3 -I -c "assert abs($2 - $5) <= 30, ($2, $5)"
key klass window-toggle-floating
check "tile floating: the window floats (title bar back)" eq "$(act_info | cut -d' ' -f4)" 0
swf 4 '40,0@60;40,0@60;40,0@60;end' "d['fired']" >/dev/null
sleep 1.5
set -- $(act_info)
echo "   after tile-right of a floating window: x=$2 width=$3 noBorder=$4 area x=$5 width=$6"
check "tile-right tiles a floating window" eq "$4" 1
check "tile-right: half the work area wide" python3 -I -c "assert abs($3 - $6 / 2) <= $6 * 0.06, ($3, $6)"
check "tile-right: against the right edge" python3 -I -c "assert abs(($2 + $3) - ($5 + $6)) <= 30, ($2, $3, $5, $6)"
# the windows the later checks count on: the one that closed is replaced
# (a Konsole can take longer than 4 s to show up on a busy machine: each one is waited for, up to 20 s, before the next is started)
fi
ensure_windows() {
    for _ in 1 2 3 4; do
        _n=$(act_info | cut -d' ' -f1)
        [ "${_n:-0}" -ge "${1:-3}" ] && return 0
        WAYLAND_DISPLAY=$WAYLAND_DISPLAY QT_QPA_PLATFORM=wayland konsole --separate >/dev/null 2>&1 &
        for _w in $(seq 1 20); do
            sleep 1
            _m=$(act_info | cut -d' ' -f1)
            [ "${_m:-0}" -gt "${_n:-0}" ] && break
        done
    done
}
if [ "$GON" = 1 ]; then
ensure_windows 3
echo "-- previews of focus, column moves and hints; dialogs, maximized and full-screen windows, desktop switch, mirror, ring"
w Script-klass gestureBinds "4+PinchIn=window-close
5+SwipeLeft=focus-left
5+SwipeRight=focus-right
5+SwipeUp=column-move-left
5+SwipeDown=column-move-right
4+SwipeUp=column-center-visible
4+SwipeDown=focus-down"
reload_swipe
sleep 1
fi
vframes() { qdbus6 org.kde.KWin /KlassSwipe debugVisual "$1"; }
live_swipe() { # fingers dx,dy count release pause: a swipe event by event, frames painted in between
    vframes true >/dev/null
    gest swipe begin "$1" ""
    _i=0; while [ "$_i" -lt "$3" ]; do gest swipe update "$1" "$2"; sleep 0.05; _i=$((_i + 1)); done
    sleep "${5:-0}"
    [ "${4:-end}" = none ] || gest swipe "${4:-end}" "$1" ""
}
vis_stats() { # file -> "frames dragjump releasejump handoff lastlean lastphase maxoffset"
    python3 -I - "$1" <<'PY'
import json, sys
f = json.load(open(sys.argv[1]))
if not f:
    print("0 0 0 0 0 - 0")
    raise SystemExit
dragj = relj = hand = 0.0
for a, b in zip(f, f[1:]):
    d = abs(a[3] - b[3])
    if a[1] == "d" and b[1] == "d":
        dragj = max(dragj, d)
    else:
        relj = max(relj, d)
        if a[1] != b[1]:
            hand = max(hand, d)
print(len(f), round(dragj, 4), round(relj, 4), round(hand, 4), round(f[-1][3], 4), f[-1][1], max(abs(r[4]) for r in f))
PY
}
# the active window's id, and every normal window's id left to right
act_id() { jsprobe 'out = String(workspace.activeWindow.internalId);'; }
order_now() { jsprobe 'out = workspace.windowList().filter(function (w) { return w.normalWindow; }).sort(function (a, b) { return a.frameGeometry.x - b.frameGeometry.x; }).map(function (w) { return String(w.internalId).substring(1, 5); }).join(",");'; }
if [ "$GON" = 1 ]; then
key klass focus-left
a0=$(act_id); o0=$(order_now)
# column-move-right: cancel (below the threshold), then commit
live_swipe 5 "0,10" 6 end 0.3
sleep 1.2; vframes false >"$HOME/vf-cm-cancel.json"
set -- $(vis_stats "$HOME/vf-cm-cancel.json")
echo "   column-move cancel frames=$1 drag-jump=$2 release-jump=$3 handoff=$4 last lean=$5 phase=$6 max offset=$7 px"
check "slide cancel: the order of the columns is unchanged" eq "$(order_now)" "$o0"
check "slide cancel: frames were painted, the columns moved with the fingers (offset > 100 px)" python3 -I -c "assert $1 > 8 and $7 > 100, ($1, $7)"
check "slide cancel: no frame jumps (drag <= 0.16, release <= 0.12)" python3 -I -c "assert $2 <= 0.16 and $3 <= 0.12, ($2, $3)"
check "slide cancel: springs back to its place (lean 0, a cancel)" python3 -I -c "assert abs($5) < 0.01 and '$6' == 'k', ($5, '$6')"
live_swipe 5 "0,14" 9 end 0.05
sleep 1.5; vframes false >"$HOME/vf-cm-commit.json"
set -- $(vis_stats "$HOME/vf-cm-commit.json")
echo "   column-move commit frames=$1 drag-jump=$2 release-jump=$3 handoff=$4 last lean=$5 phase=$6 max offset=$7 px"
check "slide commit: the column moved (two columns swapped places)" python3 -I -c "
a, b = '$o0'.split(','), '$(order_now)'.split(',')
assert a != b and sorted(a) == sorted(b), (a, b)"
check "slide commit: no frame jumps (drag <= 0.16, release <= 0.25 of the whole offset, handoff <= 0.12)" python3 -I -c "assert $2 <= 0.16 and $3 <= 0.25 and $4 <= 0.12, ($2, $3, $4)"
check "slide commit: the preview offset ends at 0 (the real layout took over)" python3 -I -c "assert abs($5) < 0.01 and '$6' == 'c', ($5, '$6')"
# focus: cancel keeps the focus, commit moves it
a1=$(act_id)
live_swipe 5 "10,0" 5 end 0.3
sleep 1.2
check "focus slide cancel: the focus stays" eq "$(act_id)" "$a1"
live_swipe 5 "-14,0" 9 end 0.05
sleep 1.5
check "focus slide commit: the focus moved" test "$(act_id)" != "$a1"
# an action on the window without a visual of its own: the window lifts a little (preview kind lift)
vframes true >/dev/null
gest swipe begin 4 ""; for _i in 1 2 3 4; do gest swipe update 4 "0,-10"; sleep 0.05; done
check "hint: a live preview of kind lift runs while the fingers are down" eq "$(qdbus6 org.kde.KWin /KlassSwipe debugLive | python3 -c 'import sys,json;print(json.load(sys.stdin)["kind"])')" lift
gest swipe cancel 4 ""
sleep 1.2; vframes false >"$HOME/vf-hint.json"
set -- $(vis_stats "$HOME/vf-hint.json")
check "hint cancel: it fades away (last value 0, a cancel) and nothing ran" python3 -I -c "assert abs($5) < 0.01 and '$6' == 'k' and $1 > 4, ($1, $5, '$6')"
check "hint commit: the action ran on release" eq "$(swf 4 '0,40@60;0,40@60;0,40@60;end' "d['fired']")" "['focus-down']"
fi
grp drag
if [ "$GON" = 1 ]; then
echo "-- window-drag: the window follows the fingers, dropped between columns or into a column; directional placement"
w Script-klass gestureBinds "4+Swipe=window-drag
5+SwipeLeft=window-consume-or-expel-left
5+SwipeRight=window-consume-or-expel-right
5+SwipeUp=window-move-up
5+SwipeDown=window-move-down"
reload_swipe
sleep 1
fi
geo_all() { jsprobe 'out = workspace.windowList().filter(function (w) { return w.normalWindow; }).map(function (w) { var g = w.frameGeometry; return [String(w.internalId).substring(1, 5), Math.round(g.x), Math.round(g.y), Math.round(g.width), Math.round(g.height)].join(" "); }).join(";");'; }
geo_of() { echo "$1" | tr ';' '\n' | awk -v id="$2" '$1 == id { print $2, $3, $4, $5 }'; }
act_short() { act_id | cut -c2-5; }
dec_hint() { qdbus6 org.kde.KWin /KlassDecorations debugHint; }
run_drag_hook() {
    case "${DRAG_HOOK:-}" in
        "") ;;
        hint) dec_hint >"$HOME/hint.txt" ;;
        hint2) dec_hint >"$HOME/hint2.txt" ;;
        geo) geo_all >"$HOME/fgeo-mid.txt" ;;
        sleep) sleep 1.5 ;;
        *) echo "test-mode.sh: unknown DRAG_HOOK '$DRAG_HOOK'" >&2; return 1 ;;
    esac
}
# carries the active window's pointer through the waypoints ("x,y" in screen px, "cy" keeps the height) and lets go ($1: end or cancel)
drag_run() {
    _rel=$1; shift
    _c=$(jsprobe 'var a = workspace.activeWindow, g = a.frameGeometry; out = [g.x + g.width / 2, g.y + g.height / 2].join(" ");')
    vframes true >/dev/null
    python3 -I - $_c "$@" >"$HOME/drag-steps" <<'PY'
import re, sys

def coord(expr, cx, cy):
    m = re.fullmatch(r"\s*(cx|cy|[+-]?\d+(?:\.\d+)?)\s*(?:([+-])\s*(\d+(?:\.\d+)?))?\s*", expr)
    if not m:
        raise SystemExit("test-mode.sh: invalid waypoint expression: %r" % expr)
    token = m.group(1)
    base = cx if token == "cx" else cy if token == "cy" else float(token)
    if m.group(2):
        delta = float(m.group(3))
        base += delta if m.group(2) == "+" else -delta
    return base

cx, cy = float(sys.argv[1]), float(sys.argv[2])
x, y = cx, cy
for wp in sys.argv[3:]:
    tx_s, ty_s = wp.split(",")
    tx, ty = coord(tx_s, cx, cy), coord(ty_s, cx, cy)
    dx, dy = (tx - x) / 3.3, (ty - y) / 3.3
    n = max(6, int(max(abs(dx), abs(dy)) / 25) + 1)
    for i in range(n):
        print("%.2f,%.2f" % (dx / n, dy / n))
    x, y = tx, ty
PY
    gest swipe begin 4 ""
    while read -r _step; do gest swipe update 4 "$_step"; sleep 0.05; done <"$HOME/drag-steps"
    sleep 0.8
    run_drag_hook
    gest swipe "$_rel" 4 ""
    sleep 2
}
drag_stats() { # file -> "frames handoff-px monotonic final-px"
    python3 -I - "$1" <<'PY'
import json, math, sys
f = json.load(open(sys.argv[1]))
carry = [r for r in f if r[1] == "d"]
rel = [r for r in f if r[1] == "k"]
if not carry or not rel:
    print(len(f), 999, 0, 999)
    raise SystemExit
mag = lambda r: math.hypot(r[4], r[5])
hand = math.hypot(rel[0][4] - carry[-1][4], rel[0][5] - carry[-1][5])
mono = all(mag(b) <= mag(a) + 1.5 for a, b in zip(rel, rel[1:]))
print(len(f), round(hand, 1), 1 if mono else 0, round(mag(rel[-1]), 1))
PY
}
if [ "$GON" = 1 ]; then
ensure_windows 3
key klass focus-right; key klass focus-right
o0=$(order_now)
i1=$(echo "$o0" | cut -d, -f1); i2=$(echo "$o0" | cut -d, -f2); i3=$(echo "$o0" | cut -d, -f3)
check "drag: the active window is the last column" eq "$(act_short)" "$i3"
g0=$(geo_all)
# 1. out and back to the start (net zero): nothing changes
drag_run end "cx+250,cy" "cx,cy"
check "drag back to the start: nothing changes" eq "$(geo_all)" "$g0"
# 2. to the gap left of the previous column: a column of its own between the first and the second
DRAG_HOOK=hint
drag_run end "60,cy"
DRAG_HOOK=
check "drag: the insert hint was shown at the target gap" test -s "$HOME/hint.txt"
check "drag to the gap left of the previous column: a new column there" eq "$(order_now)" "$i1,$i3,$i2"
# 3. onto the lower half of the neighbour column: stacked under its window
g1=$(geo_all)
set -- $(python3 -I -c "
import sys
rows = [r.split() for r in '$g1'.split(';')]
a = [r for r in rows if r[0] == '$i3'][0]
ax = int(a[1]) + int(a[3]) / 2
best = None
for r in rows:
    if r[0] == '$i3':
        continue
    cx = int(r[1]) + int(r[3]) / 2
    if 100 <= cx <= 1180 and (best is None or abs(cx - ax) < abs(best[0] - ax)):
        best = (cx, int(r[2]) + int(r[4]) * 0.8, r[0], int(r[1]))
# the drop point is the window's centre pushed ahead in the carried direction (ClientManager.gestureDragCursor: up to 0.34 of its
# width, eased in over half a width of travel): aim so that this point, not the pointer, is over the middle of the neighbour column
w = int(a[3])
tx = best[0]
for _ in range(60):
    tx = best[0] - max(-1, min(1, (tx - ax) / (w / 2))) * w * 0.34
print(round(tx, 1), best[1], best[2], best[3])
")
nx=$1; ny=$2; nid=$3; nleft=$4
DRAG_HOOK=hint2
drag_run end "$nx,$ny"
DRAG_HOOK=
vframes false >"$HOME/vf-drag.json"
set -- $(geo_of "$(geo_all)" "$i3") ; a_x=$1; a_y=$2
set -- $(geo_of "$(geo_all)" "$nid") ; n_x=$1; n_y=$2
echo "   drag into a column: active x=$a_x y=$a_y, neighbour x=$n_x y=$n_y, hint $(cat "$HOME/hint2.txt")"
check "drag onto the lower half of the neighbour column: stacked in its column" python3 -I -c "assert abs($a_x - $n_x) <= 3, ($a_x, $n_x)"
check "drag onto the lower half of the neighbour column: under its window" test "$a_y" -gt "$n_y"
check "drag: the insert hint was over the neighbour's column (same left edge)" python3 -I -c "h = [float(v) for v in '$(cat "$HOME/hint2.txt")'.split(',')]; assert abs(h[0] - $nleft) <= 3, (h, $nleft)"
set -- $(drag_stats "$HOME/vf-drag.json")
echo "   drag frames=$1 handoff=$2 px monotonic=$3 final=$4 px"
check "drag: the window was painted under the fingers and springs to its place (frames, handoff <= 60 px, only closer, ends at 0)" python3 -I -c "assert $1 > 10 and $2 <= 60 and $3 == 1 and $4 < 1.5, ($1, $2, $3, $4)"
# 4. directional placement: the window now is the lower one of a stack
fi
gest5() { # dx,dy count release pause
    vframes true >/dev/null
    gest swipe begin 5 ""
    _i=0; while [ "$_i" -lt "$2" ]; do gest swipe update 5 "$1"; sleep 0.05; _i=$((_i + 1)); done
    sleep "${4:-0}"
    gest swipe "${3:-end}" 5 ""
    sleep 1.5
}
same_column() { set -- $(geo_of "$(geo_all)" "$i3") $(geo_of "$(geo_all)" "$i2"); python3 -I -c "print('same' if abs($1 - $5) <= 3 else 'apart')"; }
if [ "$GON" = 1 ]; then
g2=$(geo_all)
check "directional: the window is stacked under the second one to begin with" eq "$(same_column)" same
gest5 "10,0" 5 end 0.3
check "expel right, cancelled below the threshold: nothing moves" eq "$(geo_all)" "$g2"
gest5 "14,0" 9 end 0.05
check "expel right: out into a column of its own" eq "$(same_column)" apart
gest5 "-10,0" 5 cancel 0.2
check "consume left, cancelled: still a column of its own" eq "$(same_column)" apart
vframes true >/dev/null
gest swipe begin 5 ""; for _i in 1 2 3 4 5; do gest swipe update 5 "-14,0"; sleep 0.05; done
sleep 0.5
dec_hint >"$HOME/hint3.txt"
gest swipe cancel 5 ""
sleep 1.5
check "consume left: the insert hint shows the slot in the neighbour column during the gesture" test -s "$HOME/hint3.txt"
gest5 "-14,0" 9 end 0.05
check "consume left: into the neighbour's column" eq "$(same_column)" same
gest5 "0,-10" 5 end 0.3
check "move up, cancelled: still under" python3 -I -c "
r = {k: [int(v) for v in x.split()] for k, x in (e.split(' ', 1) for e in '$(geo_all)'.split(';'))}
assert r['$i3'][1] > r['$i2'][1], r"
gest5 "0,-14" 9 end 0.05
check "move up: above the other window" python3 -I -c "
r = {k: [int(v) for v in x.split()] for k, x in (e.split(' ', 1) for e in '$(geo_all)'.split(';'))}
assert r['$i3'][1] < r['$i2'][1], r"
vframes false >/dev/null
gest5 "0,14" 9 end 0.05
vframes false >"$HOME/vf-down.json"
set -- $(vis_stats "$HOME/vf-down.json")
echo "   move down commit frames=$1 drag-jump=$2 release-jump=$3 handoff=$4 last lean=$5 phase=$6 max offset=$7 px"
check "move down: back under the other window" python3 -I -c "
r = {k: [int(v) for v in x.split()] for k, x in (e.split(' ', 1) for e in '$(geo_all)'.split(';'))}
assert r['$i3'][1] > r['$i2'][1], r"
check "move down: smooth (no frame jumps: drag <= 0.16, release <= 0.25, handoff <= 0.12, ends at 0)" python3 -I -c "assert $2 <= 0.16 and $3 <= 0.25 and $4 <= 0.12 and abs($5) < 0.01, ($2, $3, $4, $5)"
echo "-- window-drag: a floating window is painted from the first frame and dropped where it was carried; edge dwell; overview"
fi
win_desk() { jsprobe 'var d = workspace.activeWindow.desktops; out = d.length ? d[0].x11DesktopNumber : 0;'; }
cur_desk() { jsprobe 'out = workspace.currentDesktop.x11DesktopNumber;'; }
if [ "$GON" = 1 ]; then
key klass window-toggle-floating
check "drag floating: the window floats" eq "$(act_info | cut -d' ' -f4)" 0
fg0=$(geo_all)
set -- $(geo_of "$fg0" "$i3"); fx0=$1; fy0=$2
DRAG_HOOK=geo
drag_run end "cx+120,cy+60"
DRAG_HOOK=
vframes false >"$HOME/vf-fdrag.json"
check "drag floating: the real window did not move while it was carried" eq "$(cat "$HOME/fgeo-mid.txt")" "$fg0"
set -- $(geo_of "$(geo_all)" "$i3"); fx1=$1; fy1=$2
echo "   floating drag: from $fx0,$fy0 to $fx1,$fy1"
check "drag floating: dropped where it was carried (+120,+60 within 6 px)" python3 -I -c "assert abs($fx1 - $fx0 - 120) <= 6 and abs($fy1 - $fy0 - 60) <= 6, ($fx0, $fy0, $fx1, $fy1)"
set -- $(drag_stats "$HOME/vf-fdrag.json")
echo "   floating drag frames=$1 handoff=$2 px monotonic=$3 final=$4 px"
check "drag floating: painted from the first frame, springs into place (frames > 10, handoff <= 60, ends at 0)" python3 -I -c "assert $1 > 10 and $2 <= 60 and $4 < 1.5, ($1, $2, $3, $4)"
# a floating window held beyond the bottom edge goes to the next desktop with the view and is dropped there; a cancel sends it back
scr_h=$(jsprobe 'out = workspace.activeScreen.geometry.y + workspace.activeScreen.geometry.height;')
fd0=$(win_desk)
fgd=$(geo_all)
# a finger lifted early: libinput cancels the swipe, which is a release (the window stays where it was carried)
drag_run cancel "cx,$((scr_h + 120))"
sleep 1.5
check "floating drag cancelled after an edge dwell: the window stays on the next desktop" eq "$(win_desk)" "$((fd0 + 1))"
check "floating drag cancelled after an edge dwell: the view followed it" eq "$(cur_desk)" "$((fd0 + 1))"
check "floating drag cancelled after an edge dwell: it is still a floating window" eq "$(act_info | cut -d' ' -f4)" 0
drag_run end "cx,-120"
sleep 1
check "floating drag cancelled test: brought back to the first desktop" eq "$(win_desk)" "$fd0"
fx=$(geo_of "$fgd" "$i3" | cut -d' ' -f1)
DRAG_HOOK=sleep # holding still after the dwell, no events for 1.5 s: the window stays on the new desktop
drag_run end "cx,$((scr_h + 120))"
DRAG_HOOK=
vframes false >"$HOME/vf-fdwell.json"
sleep 1
fd1=$(win_desk)
echo "   floating edge dwell: desktop $fd0 -> $fd1 (current $(cur_desk))"
check "floating drag held beyond the bottom edge: the window is on the next desktop" eq "$fd1" "$((fd0 + 1))"
check "floating drag held beyond the bottom edge: the view followed it" eq "$(cur_desk)" "$fd1"
set -- $(geo_of "$(geo_all)" "$i3")
echo "   floating edge dwell: dropped at $1,$2 ${3}x$4, screen height $scr_h"
check "floating drag held beyond the bottom edge: dropped where released (centre at the screen's bottom edge, same column of x)" python3 -I -c "assert abs($2 + $4 / 2 - $scr_h) <= 8 and abs($1 - $fx) <= 8, ($1, $2, $4, $scr_h, $fx)"
check "floating drag held beyond the bottom edge: still a floating window" eq "$(act_info | cut -d' ' -f4)" 0
python3 -I - "$HOME/vf-fdwell.json" <<'PY' >"$HOME/fdwell-stats.txt"
import json, sys
f = json.load(open(sys.argv[1]))
t = [r[0] for r in f if r[1] in "dk"]
gap = max([b - a for a, b in zip(t, t[1:])] or [99])
rel = [r for r in f if r[1] == "k"]
print(len(f), round(gap, 3), len(rel))
PY
set -- $(cat "$HOME/fdwell-stats.txt")
echo "   floating edge dwell frames=$1 max gap=$2 s release frames=$3"
check "floating drag through the desktop switch: painted all the way (frames > 20, no gap over 0.25 s, a release spring)" python3 -I -c "assert $1 > 20 and $2 <= 0.25 and $3 > 3, ($1, $2, $3)"
set -- $(drag_stats "$HOME/vf-fdwell.json")
check "floating drag through the desktop switch: the picture ends in place (final <= 1.5 px)" python3 -I -c "assert $4 < 1.5, ($1, $2, $3, $4)"
# back up past the top edge to the first desktop
drag_run end "cx,-120"
sleep 1
check "floating drag held beyond the top edge: the window is back on the previous desktop" eq "$(win_desk)" "$fd0"
# a finger lifted early: libinput cancels the 4-finger swipe and begins a 3-finger one with the fingers left. The cancel is a
# release, and the 3-finger swipe that follows within 300 ms is swallowed (it must not switch the desktop); 500 ms later it works
w Script-klass gestureBinds "4+Swipe=window-drag
3+SwipeVertical=desktop-switch
5+SwipeLeft=window-consume-or-expel-left
5+SwipeRight=window-consume-or-expel-right
5+SwipeUp=window-move-up
5+SwipeDown=window-move-down"
reload_swipe
qdbus6 org.kde.KWin /Effects org.kde.kwin.Effects.unloadEffect klass_desktop_switch >/dev/null 2>&1
qdbus6 org.kde.KWin /Effects org.kde.kwin.Effects.loadEffect klass_desktop_switch >/dev/null 2>&1
wait_effect klass_desktop_switch; sleep 1
fi
three() { # dy: a 3-finger vertical swipe, five events 50 ms apart
    gest swipe begin 3 ""; for _i in 1 2 3 4 5; do gest swipe update 3 "0,$1"; sleep 0.05; done; gest swipe end 3 ""
}
if [ "$GON" = 1 ]; then
cd0=$(cur_desk)
sleep 0.6
for _dy in -30 30; do
    three $_dy; sleep 2.5
    [ "$(cur_desk)" = "$cd0" ] || break
done
check "3 fingers vertical: the desktop switches when nothing came before" test "$(cur_desk)" != "$cd0"
sw_dy=$_dy
three $((0 - sw_dy)); sleep 2.5
check "3 fingers vertical: and back again" eq "$(cur_desk)" "$cd0"
# the window sits at the top edge from the drag above (it cannot be carried higher there): bring it to mid-screen first
drag_run end "cx,360"
sleep 1
set -- $(geo_of "$(geo_all)" "$(act_short)"); wy0=$2; wx0=$1
gest swipe begin 4 ""; for _i in 1 2 3 4 5; do gest swipe update 4 "0,-10"; sleep 0.05; done
sleep 0.3
echo "   carried: window $(geo_of "$(geo_all)" "$(act_short)")"
gest swipe cancel 4 ""
sleep 0.05
three $sw_dy
sleep 2.5
set -- $(geo_of "$(geo_all)" "$(act_short)")
echo "   cancel then 3 fingers: window $wx0,$wy0 -> $1,$2, desktop $(cur_desk)"
check "4-finger drag cancelled, 3 fingers within 100 ms: the desktop did not change" eq "$(cur_desk)" "$cd0"
check "... the window stays where it was carried (up by about 160 px)" python3 -I -c "assert $wy0 - $2 > 80 and abs($1 - $wx0) < 8, ($wy0, $2)"
sleep 0.6
three $sw_dy
sleep 2.5
check "the same 3-finger swipe 500 ms after a cancel: the desktop switches" test "$(cur_desk)" != "$cd0"
three $((0 - sw_dy)); sleep 2.5
check "... and back" eq "$(cur_desk)" "$cd0"
# a gesture with the same or more fingers right after a cancel works as usual
gest swipe begin 4 ""; for _i in 1 2 3; do gest swipe update 4 "0,-6"; sleep 0.05; done; gest swipe cancel 4 ""
sleep 0.05
gest swipe begin 5 ""; gest swipe cancel 5 ""
w Script-klass gestureBinds "4+Swipe=window-drag
5+SwipeLeft=window-consume-or-expel-left
5+SwipeRight=window-consume-or-expel-right
5+SwipeUp=window-move-up
5+SwipeDown=window-move-down"
reload_swipe
key klass window-toggle-floating
sleep 1
# dwell beyond the bottom edge: the window goes to the next desktop and the view follows
d0=$(win_desk)
scr_h=$(jsprobe 'out = workspace.activeScreen.geometry.y + workspace.activeScreen.geometry.height;')
# ... and a cancel after that (a finger lifted early) is a release: it stays there, in the column it was dropped in
g_before=$(geo_all)
drag_run cancel "cx,$((scr_h + 120))"
sleep 1.5
check "drag cancelled after an edge dwell: the window stays on the next desktop" eq "$(win_desk)" "$((d0 + 1))"
check "drag cancelled after an edge dwell: the view followed it" eq "$(cur_desk)" "$((d0 + 1))"
drag_run end "cx,-120"
sleep 1
check "drag cancelled test: brought back to the first desktop" eq "$(win_desk)" "$d0"
DRAG_HOOK=sleep # holding still after the dwell, no events for 1.5 s: the window stays on the new desktop
drag_run end "cx,$((scr_h + 120))"
DRAG_HOOK=
sleep 1
d1=$(win_desk)
echo "   edge dwell: desktop $d0 -> $d1 (current $(cur_desk))"
check "drag held beyond the bottom edge: the window is on the next desktop" python3 -I -c "assert $d1 == $d0 + 1, ($d0, $d1)"
check "drag held beyond the bottom edge: the view followed it" eq "$(cur_desk)" "$d1"
# held beyond the top edge it comes back to the first desktop
drag_run end "cx,-120"
sleep 1
check "drag held beyond the top edge: the window is on the previous desktop" eq "$(win_desk)" "$d0"
# the overview: the fingers carry a tile over the desktop rows, letting go drops it on the row they are over
act_id >/dev/null
d2=$(win_desk)
# the pointer where no tile is: the fingers carry the focused window's tile
qdbus6 org.kde.KWin /KlassDecorations warpPointer "640,4" >/dev/null 2>&1
sleep 0.5
key klass overview
sleep 2
gest swipe begin 4 ""
for _i in 1 2 3 4 5; do gest swipe update 4 "0,30"; sleep 0.05; done
sleep 0.3
gest swipe end 4 ""
sleep 2
key klass overview
sleep 2
d3=$(win_desk)
echo "   overview drag: desktop $d2 -> $d3"
check "overview drag: dropped on a lower desktop row, the window moved to that desktop" python3 -I -c "assert $d3 > $d2, ($d2, $d3)"
# overview two-finger touchpad scroll: the axis is chosen after a few px of travel, so a horizontal swipe whose first event has a little y still scrolls the view
fi
ovs() { qdbus6 org.kde.KWin /KlassOverview org.kde.klass.Overview.debugScroll "$1" "$2"; }
if [ "$GON" = 1 ]; then
dsc0=$(cur_desk)
key klass overview
sleep 2
ovs 14 3 >/dev/null
r1=$(ovs 14 1)
sleep 0.5
check "overview touchpad scroll: a horizontal swipe with a little y first locks the horizontal axis and scrolls the view" python3 -I -c "a, x = '$r1'.split(); assert a == '1' and float(x) > 0, '$r1'"
check "overview touchpad scroll: a horizontal swipe leaves the desktop alone" eq "$(cur_desk)" "$dsc0"
ovs 2 12 >/dev/null
r2=$(ovs 1 12)
sleep 0.5
check "overview touchpad scroll: a mostly vertical swipe locks the vertical axis" eq "${r2%% *}" 2
key klass overview
sleep 2
# back to the first desktop (held beyond the top edge) and stacked again for the tabs test below
drag_run end "cx,-120"
sleep 1
key klass window-consume-or-expel-left
[ "$(same_column)" = same ] || key klass window-consume-or-expel-right
w Script-klass gestureBinds "4+PinchIn=window-close
5+SwipeLeft=focus-left
5+SwipeRight=focus-right
5+SwipeUp=column-move-left
5+SwipeDown=column-move-right
4+SwipeDown=focus-down"
reload_swipe
sleep 1
fi
grp blur
if [ "$GON" = 1 ]; then
echo "-- overview backdrop blur: the blurred wallpaper follows a wallpaper that changes while the overview opens"
# a layer-shell wallpaper whose colour is the first line of $HOME/wp.color (read every 100 ms), and a screenshot taken over
# KWin's ScreenShot2 D-Bus interface by a pure python D-Bus client (no python-gi: the Kubuntu image has none)
cat >"$HOME/wp.qml" <<'QML'
import QtQuick
import org.kde.layershell as LayerShell
Window {
    id: win
    width: 1280; height: 720; visible: false; color: "#00ff00"
    LayerShell.Window.layer: LayerShell.Window.LayerBackground
    LayerShell.Window.scope: "desktop"
    LayerShell.Window.anchors: LayerShell.Window.AnchorTop | LayerShell.Window.AnchorBottom | LayerShell.Window.AnchorLeft | LayerShell.Window.AnchorRight
    LayerShell.Window.exclusionZone: -1
    LayerShell.Window.keyboardInteractivity: LayerShell.Window.KeyboardInteractivityNone
    // Plasma fades to a new wallpaper over a second or so, it does not cut
    Behavior on color { ColorAnimation { duration: 1500 } }
    Timer {
        interval: 100; running: true; repeat: true
        onTriggered: {
            var x = new XMLHttpRequest();
            x.open("GET", "file://" + Qt.application.arguments[Qt.application.arguments.length - 1]);
            x.onreadystatechange = function () { if (x.readyState === 4 && x.responseText.trim() !== "") win.color = x.responseText.trim(); };
            x.send();
        }
    }
    Component.onCompleted: visible = true
}
QML
cat >"$HOME/shot.py" <<'PY'
# shot.py X Y: the green channel (0-255) of the screen pixel at X Y
import os, socket, struct, sys
x, y = int(sys.argv[1]), int(sys.argv[2])
kind, addr = os.environ["DBUS_SESSION_BUS_ADDRESS"].split(",")[0].split(":", 1)[1].split("=", 1)
s = socket.socket(socket.AF_UNIX); s.connect("\0" + addr if kind == "abstract" else addr)
s.sendall(b"\0AUTH EXTERNAL " + str(os.getuid()).encode().hex().encode() + b"\r\n"); s.recv(4096)
s.sendall(b"NEGOTIATE_UNIX_FD\r\n"); s.recv(4096)
s.sendall(b"BEGIN\r\n")
def pad(b, n): return b + b"\0" * (-len(b) % n)
def st(v): return struct.pack("<I", len(v)) + v.encode() + b"\0"
def sg(v): return bytes([len(v)]) + v.encode() + b"\0"
def msg(serial, path, iface, member, dest, sig, body, nfd):
    f = b""
    for code, vsig, val in ((1, "o", st(path)), (2, "s", st(iface)), (3, "s", st(member)), (6, "s", st(dest))):
        f = pad(f, 8) + bytes([code]) + sg(vsig) + val
    if sig: f = pad(f, 8) + bytes([8]) + sg("g") + sg(sig)
    if nfd: f = pad(f, 8) + bytes([9]) + sg("u") + struct.pack("<I", nfd)
    return pad(struct.pack("<BBBBIII", ord("l"), 1, 0, 1, len(body), serial, len(f)) + f, 8) + body
hello = msg(1, "/org/freedesktop/DBus", "org.freedesktop.DBus", "Hello", "org.freedesktop.DBus", "", b"", 0)
r, w = os.pipe()
body = struct.pack("<I", 0) + b"\0" * 4 + struct.pack("<I", 0)  # an empty a{sv}, then the fd index 0
call = msg(2, "/org/kde/KWin/ScreenShot2", "org.kde.KWin.ScreenShot2", "CaptureWorkspace", "org.kde.KWin", "a{sv}h", body, 1)
s.sendall(hello)
socket.send_fds(s, [call], [w]); os.close(w)
data = b""
while True:
    c = os.read(r, 1 << 20)
    if not c: break
    data += c
W, H = 1280, 720
stride = len(data) // H
o = y * stride + x * 4
print(data[o + 1])
PY
fi
shot_g() { python3 -I "$HOME/shot.py" "$1" "$2" 2>/dev/null; }
if [ "$GON" = 1 ]; then
echo '#00ff00' >"$HOME/wp.color"
QML_XHR_ALLOW_FILE_READ=1 WAYLAND_DISPLAY=$WAYLAND_DISPLAY QT_QPA_PLATFORM=wayland QT_WAYLAND_SHELL_INTEGRATION=layer-shell /usr/lib/qt6/bin/qml "$HOME/wp.qml" "$HOME/wp.color" >"$HOME/wp.log" 2>&1 &
wp_pid=$!
sleep 3
qdbus6 org.kde.KWin /KlassOverview org.kde.klass.Overview.setStyle '{"overviewBackdropBlur":true,"overviewBackdropBlurRadius":48}' >/dev/null
sleep 1
# the pointer where no tile is; a screen corner is the backdrop in the overview
qdbus6 org.kde.KWin /KlassDecorations warpPointer "640,4" >/dev/null 2>&1
key klass overview
sleep 2
g_first=$(shot_g 6 6)
key klass overview
sleep 2
if [ -z "$g_first" ] || [ "$g_first" -lt 150 ] 2>/dev/null; then
    echo "skip overview backdrop: no wallpaper window or no screenshot here ($g_first)"
else
    # the wallpaper starts to change a moment after the overview started to open (Plasma loads a new picture late and fades to it)
    key klass overview
    sleep 0.2
    echo '#ff00ff' >"$HOME/wp.color"
    sleep 3
    g_open=$(shot_g 6 6)
    key klass overview
    sleep 2
    g_real=$(shot_g 6 6)
    echo "   corner green: first opening $g_first, new wallpaper seen while open $g_open, desktop $g_real"
    check "overview backdrop: the desktop shows the new wallpaper" python3 -I -c "assert $g_real < 100, $g_real"
    check "overview backdrop: a wallpaper that changes while the overview opens is followed by the blurred backdrop" python3 -I -c "assert $g_open < 100, $g_open"
fi
kill $wp_pid 2>/dev/null
qdbus6 org.kde.KWin /KlassOverview org.kde.klass.Overview.setStyle '{"overviewBackdropBlur":false}' >/dev/null
sleep 1
fi
grp warm
if [ "$GON" = 1 ]; then
echo "-- overview: a window that appeared since the warm-up has its tile built before the next opening shows"
# a magenta window with something moving in it (a stand-in for a video). The effect builds the tile of a new window on idle a couple of
# seconds after it appeared, and an opening that comes sooner builds it first, before the first frame: either way the number of tiles
# it has built (debugWarmed) grows by one window before the opening is on screen. The frames taken from the moment of the shortcut are
# only logged: where the tile is on them depends on how the earlier tests left the desktops
cat >"$HOME/mag.qml" <<'QML'
import QtQuick
Window {
    width: 600; height: 400; visible: true; color: "#ff00ff"
    Rectangle { width: 80; height: 80; color: "#101010"; y: 160
        NumberAnimation on x { from: 0; to: 500; duration: 1000; loops: Animation.Infinite }
    }
}
QML
fi
warmed() { qdbus6 org.kde.KWin /KlassOverview org.kde.klass.Overview.debugWarmed 2>/dev/null; }
if [ "$GON" = 1 ]; then
key klass overview-close; sleep 2
for mag_delay in 0.4 4; do
    warm0=$(warmed)
    QT_QPA_PLATFORM=wayland WAYLAND_DISPLAY=$WAYLAND_DISPLAY /usr/lib/qt6/bin/qml "$HOME/mag.qml" >"$HOME/mag.log" 2>&1 &
    mag_pid=$!
    sleep $mag_delay
    warm_before=$(warmed)
    qdbus6 org.kde.kglobalaccel /component/klass org.kde.kglobalaccel.Component.invokeShortcut overview >/dev/null 2>&1
    for _ in $(seq 1 30); do [ "$(qdbus6 org.kde.KWin /KlassOverview org.kde.klass.Overview.debugOpen 2>/dev/null)" = true ] && break; sleep 0.1; done
    warm_open=$(warmed)
    sleep 2
    echo "   tiles built: $warm0 before the window, $warm_before ${mag_delay}s after it, $warm_open right after the shortcut"
    check "overview new window (${mag_delay}s): the tile is built before the opening shows" python3 -I -c "assert $warm_open >= $warm0 + 1, ($warm0, $warm_open)"
    if [ "$mag_delay" = 4 ]; then
        check "overview new window (4s): ... on idle, before any opening" python3 -I -c "assert $warm_before >= $warm0 + 1, ($warm0, $warm_before)"
    fi
    key klass overview-close; sleep 2
    kill $mag_pid 2>/dev/null; sleep 1
done
sleep 1
fi
# issue 134: the overview keeps its views while closed (the warm-up above built them), and KWin's QuickSceneEffect takes every touch
# while it holds views: with Klass loaded a touchscreen was dead (no taps, no swipes). A real touchscreen through libei (eitouch.py)
# taps a full-screen client, which must see the tap, and after an opening and closing of the overview too
if [ "$GON" = 1 ]; then
echo "-- touchscreen: taps reach the windows while the overview is closed (issue 134)"
cat >"$HOME/tap.qml" <<'QML'
import QtQuick
import QtQuick.Window
Window {
    visible: true; visibility: Window.FullScreen; title: "klass-tap"; color: "#335577"
    TapHandler { onTapped: console.log("TAPPED") }
}
QML
rm -f "$HOME/tin"; mkfifo "$HOME/tin"; exec 9<>"$HOME/tin"
python3 -I "$(dirname "$0")/test/eitouch.py" <&9 >"$HOME/eitouch.log" 2>&1 &
eit_pid=$!
sleep 3
if kill -0 $eit_pid 2>/dev/null; then
    QT_FORCE_STDERR_LOGGING=1 QT_QPA_PLATFORM=wayland WAYLAND_DISPLAY=$WAYLAND_DISPLAY /usr/lib/qt6/bin/qml "$HOME/tap.qml" >"$HOME/tap.log" 2>&1 &
    tap_pid=$!
    sleep 5
    tap() { printf 'd 1 %s %s\nw 100\nu 1\nw 300\n' "$1" "$2" >&9; sleep 1.5; grep -c TAPPED "$HOME/tap.log"; }
    check "touchscreen: the overview has views built while it is closed (what took the touches)" python3 -I -c "assert $(warmed) > 0"
    check "touchscreen: a tap reaches the client" eq "$(tap 300 200)" 1
    qdbus6 org.kde.kglobalaccel /component/klass org.kde.kglobalaccel.Component.invokeShortcut overview >/dev/null 2>&1
    sleep 2; key klass overview-close; sleep 2
    check "touchscreen: a tap reaches the client after the overview was open and closed" eq "$(tap 640 360)" 2
    kill $tap_pid 2>/dev/null; sleep 1
else
    echo "skip touchscreen: no libei, python-gi or touch device here"
fi
exec 9<&-; kill $eit_pid 2>/dev/null; rm -f "$HOME/tin"
fi
prep_std_binds() { # the gesture binds the sequential run has from the tabs group on (ring, fs, gtime and out count on them)
    w Script-klass gestureBinds "4+PinchIn=window-close
5+SwipeLeft=focus-left
5+SwipeRight=focus-right
5+SwipeUp=column-move-left
5+SwipeDown=column-move-right
4+SwipeDown=focus-down"
    reload_swipe
    sleep 1
}
prep_ring() { prep_std_binds; }
prep_out() { prep_std_binds; }
prep_tabs() { # the tabs checks need a column of two windows (the drag section leaves it so): stack the active one onto its neighbour
    ensure_windows 3
    [ "$(jsprobe 'var a = workspace.activeWindow; out = workspace.windowList().filter(function (w) { return w.normalWindow && w !== a && Math.abs(w.frameGeometry.x - a.frameGeometry.x) < 4; }).length;')" -gt 0 ] 2>/dev/null || { key klass window-consume-or-expel-left; sleep 1; }
}
grp tabs
if [ "$GON" = 1 ]; then
echo "-- tabs by gesture: Meta+3+SwipeUp/Down switch the shown tab of a tabbed column"
w Script-klass gestureBinds "Meta+3+SwipeUp=focus-window-up-or-bottom
Meta+3+SwipeDown=focus-window-down-or-top
3+SwipeHorizontal=view-scroll
3+SwipeVertical=desktop-switch"
reload_swipe
qdbus6 org.kde.KWin /Effects org.kde.kwin.Effects.unloadEffect klass_desktop_switch >/dev/null 2>&1
qdbus6 org.kde.KWin /Effects org.kde.kwin.Effects.loadEffect klass_desktop_switch >/dev/null 2>&1
wait_effect klass_desktop_switch
sleep 1
key klass column-display-tabbed
t0=$(act_short)
swf 3 '0,-60;0,-60;end' "d['fired']" 268435456 >/dev/null; sleep 1.5
t1=$(act_short)
echo "   tabs: t0=$t0 t1=$t1 windows: $(jsprobe 'out = workspace.windowList().filter(function (w) { return w.normalWindow; }).map(function (w) { return String(w.internalId).substring(1, 5) + (w.minimized ? "m" : "") + (w == workspace.activeWindow ? "*" : "") + "@" + Math.round(w.frameGeometry.x) + "," + Math.round(w.frameGeometry.y); }).join(" ") + " active=" + (workspace.activeWindow ? "yes" : "none");')"
check "tabs: Meta+3+SwipeUp switched to another tab of the column" test "$t1" != "$t0"
echo "   tabs: down fired=$(swf 3 '0,60;0,60;end' "d['fired'], d['decision']" 268435456) desktop=$(jsprobe 'out = String(workspace.currentDesktop.x11DesktopNumber) + " active=" + (workspace.activeWindow ? "yes" : "none");')"; sleep 1.5
check "tabs: the desktop did not switch (Meta+3+SwipeDown is the bind's, not the desktop switch's)" eq "$(jsprobe 'out = String(workspace.currentDesktop.x11DesktopNumber);')" 1
check "tabs: Meta+3+SwipeDown switched back" eq "$(act_short)" "$t0"
echo "-- edge scroll: the pointer resting at a screen edge focuses the neighbouring column"
w Script-klass edgeScroll true; w Script-klass edgeScrollDelay 150; w Script-klass edgeScrollRepeat 400
qdbus6 org.kde.KWin /KWin org.kde.KWin.reconfigure >/dev/null 2>&1; sleep 3
es_id0=$(act_id)
es_w=$(jsprobe 'var s = workspace.activeScreen.geometry; out = s.x + s.width - 1;')
es_h=$(jsprobe 'var s = workspace.activeScreen.geometry; out = s.y + Math.round(s.height / 2);')
qdbus6 org.kde.KWin /KlassDecorations warpPointer "$es_w,$es_h" >/dev/null 2>&1; sleep 1.5
es_id1=$(act_id)
qdbus6 org.kde.KWin /KlassDecorations warpPointer "$(jsprobe 'out = workspace.activeScreen.geometry.x;'),$es_h" >/dev/null 2>&1; sleep 1.5
es_id2=$(act_id)
qdbus6 org.kde.KWin /KlassDecorations warpPointer "$((es_w / 2)),$es_h" >/dev/null 2>&1
check "edge scroll: resting at the right or left screen edge moved the focus" python3 -I -c "assert '$es_id0' != '$es_id1' or '$es_id1' != '$es_id2', ('$es_id0', '$es_id1', '$es_id2')"
w Script-klass edgeScroll false
qdbus6 org.kde.KWin /KWin org.kde.KWin.reconfigure >/dev/null 2>&1; sleep 3
echo "-- modifiers on a gesture that follows the fingers: Meta+4+SwipeVertical=overview"
w Script-klass gestureBinds "Meta+4+SwipeVertical=overview
3+SwipeHorizontal=view-scroll"
reload_swipe
check "modifiers: Meta+4 vertical is the overview" eq "$(swf 4 '0,20;0,30;end' "d['poll']['a'] + d['poll']['phase']" 268435456)" "ov"
check "modifiers: 4 vertical without Meta runs nothing" eq "$(swf 4 '0,20;0,30;end' "d['poll']['a'] + str(d['fired'])")" "[]"
echo "-- Meta alone opens the launcher, but not after a gesture, and not while the overview is open"
# Plasma's launcher is a global shortcut on Meta alone; here a script registers the same kind of shortcut and reports to a method
# nobody serves, which dbus-monitor sees
cat >"$HOME/launcher.js" <<'JS'
registerShortcut("klass-test-launcher", "Klass test: Meta alone", "Meta", function () {
    callDBus("org.klass.Probe", "/p", "org.klass.Probe", "report", "LAUNCHER");
});
registerShortcut("klass-test-volume", "Klass test: volume up", "Volume Up", function () {
    callDBus("org.klass.Probe", "/p", "org.klass.Probe", "report", "VOLUME");
});
registerShortcut("klass-test-lock", "Klass test: the lock shortcut", "Meta+F11", function () {
    callDBus("org.klass.Probe", "/p", "org.klass.Probe", "report", "LOCK");
});
registerShortcut("klass-test-other", "Klass test: a shortcut that is not allowed", "Meta+F12", function () {
    callDBus("org.klass.Probe", "/p", "org.klass.Probe", "report", "OTHER");
});
registerShortcut("klass-test-ctrlalt", "Klass test: Ctrl+Alt+K (like Ctrl+Alt+T, which Konsole owns)", "Ctrl+Alt+K", function () {
    callDBus("org.klass.Probe", "/p", "org.klass.Probe", "report", "CTRLALT");
});
registerShortcut("klass-test-desk2", "Klass test: Meta+2 (a desktop switch, like the user's binds)", "Meta+2", function () {
    workspace.currentDesktop = workspace.desktops[1];
});
registerShortcut("klass-test-desk1", "Klass test: Meta+1", "Meta+1", function () {
    workspace.currentDesktop = workspace.desktops[0];
});
registerShortcut("klass-test-chord", "Klass test: a Meta+Shift shortcut (a user's terminal)", "Meta+Shift+C", function () {
    callDBus("org.klass.Probe", "/p", "org.klass.Probe", "report", "CHORD");
});
JS
# what the session component binds to lock the screen is read from kglobalshortcutsrc, not guessed
kwriteconfig6 --file kglobalshortcutsrc --group ksmserver --key "Lock Session" "$(printf 'Meta+F11\tScreensaver,Meta+F11\tScreensaver,Lock Session')"
_id=$(qdbus6 org.kde.KWin /Scripting org.kde.kwin.Scripting.loadScript "$HOME/launcher.js" klass-test-launcher)
qdbus6 org.kde.KWin /Scripting/Script$_id org.kde.kwin.Script.run >/dev/null
sleep 2
fi
fkey() { qdbus6 org.kde.KWin /KlassSwipe org.kde.kwin.KWin.SwipeEffect.debugKey "$@" >/dev/null; sleep 0.2; } # Qt key, down (true) or up, modifiers held
if [ "$GON" = 1 ]; then
KMETA=16777250; MMETA=268435456; KV=86; KQ=81
fi
ov_open() { [ "$(qdbus6 org.kde.KWin /KlassOverview org.kde.klass.Overview.debugOpen)" = true ]; }
launcher_count() { sleep 1; grep -c LAUNCHER "$HOME/lm.out"; }
if [ "$GON" = 1 ]; then
timeout 300 dbus-monitor "interface='org.klass.Probe'" >"$HOME/lm.out" 2>&1 &
lm_mon=$!
sleep 1
lc0=$(launcher_count)
fkey $KMETA true 0; fkey $KMETA false 0
check "meta alone: tapping Meta fires the launcher shortcut" eq "$(launcher_count)" $((lc0 + 1))
lc1=$(launcher_count)
w Script-klass gestureBinds "4+SwipeVertical=overview"
reload_swipe
fkey $KMETA true 0
check "meta held, 4-finger swipe: the bound gesture (the overview) ran" eq "$(swf 4 '0,20;0,30;end' "d['poll']['a'] + d['poll']['phase']")" "ov"
sleep 2
fkey $KMETA false 0
check "meta held, 4-finger swipe: letting go of Meta does not fire the launcher shortcut" eq "$(launcher_count)" "$lc1"
key klass overview-close; sleep 2
w Script-klass gestureBinds "3+SwipeHorizontal=view-scroll"
reload_swipe
fkey $KMETA true 0
gest swipe begin 4 ""; gest swipe update 4 "30,0"; sleep 0.1; gest swipe end 4 ""
gest pinch begin 3 ""; gest pinch update 3 0.9; gest pinch end 3 ""
fkey $KMETA false 0
check "meta + an unbound swipe and a pinch: no launcher shortcut either" eq "$(launcher_count)" "$lc1"
fkey $KMETA true 0; fkey $KMETA false 0
check "meta alone still fires it after the gestures" eq "$(launcher_count)" $((lc1 + 1))
lc2=$(launcher_count)
# the overview open: Meta alone opens nothing behind it; every other shortcut works as in niri
fl0=$(act_info | cut -d' ' -f4)
key klass overview-open; sleep 2
check "overview shortcuts: the overview is open" ov_open
fkey $KMETA true 0; fkey $KMETA false 0
check "overview open: Meta alone does not fire the launcher shortcut" eq "$(launcher_count)" "$lc2"
check "overview open: ... and the overview stays open" ov_open
fkey $KV true $MMETA; fkey $KV false $MMETA
check "overview open: Meta+V (toggle floating) works like outside it (niri)" test "$(act_info | cut -d' ' -f4)" != "$fl0"
check "overview open: ... the overview stays open" ov_open
fkey $KMETA true 0; fkey $KV true $MMETA; fkey $KV false $MMETA; fkey $KMETA false 0
check "overview open: Meta held, Meta+V, Meta let go: no launcher either" eq "$(launcher_count)" "$lc2"
check "overview open: ... and Meta+V toggled floating back" eq "$(act_info | cut -d' ' -f4)" "$fl0"
key klass overview-close; sleep 2
check "overview closed: the overview is closed" test "$(ov_open && echo y || echo n)" = n
fkey $KMETA true 0; fkey $KMETA false 0
check "overview closed: Meta alone fires the launcher shortcut again" eq "$(launcher_count)" $((lc2 + 1))
fkey $KV true $MMETA; fkey $KV false $MMETA
check "overview closed: Meta+V toggles floating again" test "$(act_info | cut -d' ' -f4)" != "$fl0"
fkey $KV true $MMETA; fkey $KV false $MMETA
check "overview closed: ... and back" eq "$(act_info | cut -d' ' -f4)" "$fl0"
fi
# keys of the session, audio and media and every Meta shortcut reach the global shortcuts with the overview open (niri)
count_of() { sleep 1; grep -c "$1" "$HOME/lm.out"; }
if [ "$GON" = 1 ]; then
KVOL=16777330; KF11=16777274; KF12=16777275; XVOL=269025043
v0=$(count_of VOLUME); k0=$(count_of LOCK); o0=$(count_of OTHER)
key klass overview-open; sleep 2
sleep 1.2
fkey $KVOL true 0 $XVOL; fkey $KVOL false 0 $XVOL
check "overview open: a volume key (XF86AudioRaiseVolume) still reaches the global shortcuts" eq "$(count_of VOLUME)" $((v0 + 1))
fkey $KF11 true $MMETA 65480; fkey $KF11 false $MMETA 65480
check "overview open: the lock shortcut read from kglobalshortcutsrc (ksmserver) still works" eq "$(count_of LOCK)" $((k0 + 1))
fkey $KF12 true $MMETA 65481; fkey $KF12 false $MMETA 65481
check "overview open: another Meta shortcut works too" eq "$(count_of OTHER)" $((o0 + 1))
check "overview open: ... the overview is still open" ov_open
# typing goes into the overview's search
fkey 65 true 0 97 a; fkey 65 false 0 97 a
check "overview open: a typed letter reaches the search field" eq "$(qdbus6 org.kde.KWin /KlassOverview org.kde.klass.Overview.debugSearch)" a
fkey 16777216 true 0; fkey 16777216 false 0
check "overview open: Escape clears the search first" eq "$(qdbus6 org.kde.KWin /KlassOverview org.kde.klass.Overview.debugSearch)" ""
check "overview open: ... and the overview stays open" ov_open
# Meta+Q is not a Klass shortcut here: it must reach the overview's scene only (nothing to observe but the overview staying open)
key klass overview-open; sleep 2
fkey $KQ true $MMETA; fkey $KQ false $MMETA
check "overview open: an unknown Meta+Q changes nothing, the overview stays open" ov_open
fkey 16777216 true 0; fkey 16777216 false 0
sleep 1.5
check "overview open: Escape (the scene's own key) closes it" test "$(ov_open && echo y || echo n)" = n
# Meta+Shift+C typed through the real input path (libei), not the effects' debug hook: it must fire with the overview closed, after a
# gesture, and after the overview was open and closed again (this is what the user's terminal shortcut is)
ei_keys() { python3 -I "$(dirname "$0")/test/eikey.py"; }
chord() { printf 'w 200\nk 125 1\nw 50\nk 42 1\nw 50\nk 46 1\nw 50\nk 46 0\nw 50\nk 42 0\nw 50\nk 125 0\nw 300\n' | ei_keys; }
c0=$(count_of CHORD)
chord; ei_rc=$?
if [ "$ei_rc" = 2 ]; then
    echo "skip real-key shortcuts: no libei or python-gi here"
else
    check "real keys: Meta+Shift+C fires its global shortcut with the overview closed" eq "$(count_of CHORD)" $((c0 + 1))
    swipe 3 '20,0;30,0;40,0;end' >/dev/null; sleep 1
    chord
    ca1=$(count_of CTRLALT)
    printf 'w 200\nk 29 1\nw 50\nk 56 1\nw 50\nk 37 1\nw 50\nk 37 0\nw 50\nk 56 0\nw 50\nk 29 0\nw 300\n' | ei_keys
    check "real keys: Ctrl+Alt+K (a Ctrl+Alt bind like Ctrl+Alt+T) fires its shortcut with the overview closed (after a gesture)" eq "$(count_of CTRLALT)" $((ca1 + 1))
    check "real keys: ... after a touchpad gesture" eq "$(count_of CHORD)" $((c0 + 2))
    key klass overview-open; sleep 2
    chord
    check "real keys: ... and while the overview is open (niri: binds work there)" eq "$(count_of CHORD)" $((c0 + 3))
    check "real keys: ... the C did not go into the overview's search" eq "$(qdbus6 org.kde.KWin /KlassOverview org.kde.klass.Overview.debugSearch)" ""
    # the same with the overview open: Ctrl+Alt+T and Meta+2 / Meta+1 (desktop switch) reach their shortcuts, nothing is typed into the search
    ca0=$(count_of CTRLALT)
    printf 'w 200\nk 29 1\nw 50\nk 56 1\nw 50\nk 37 1\nw 50\nk 37 0\nw 50\nk 56 0\nw 50\nk 29 0\nw 300\n' | ei_keys
    check "real keys, overview open: Ctrl+Alt+K (a Ctrl+Alt bind like Ctrl+Alt+T) fires its shortcut" eq "$(count_of CTRLALT)" $((ca0 + 1))
    printf 'w 200\nk 125 1\nw 50\nk 3 1\nw 50\nk 3 0\nw 50\nk 125 0\nw 800\n' | ei_keys
    check "real keys, overview open: Meta+2 switches to desktop 2" eq "$(jsprobe 'out = workspace.currentDesktop.x11DesktopNumber;')" 2
    printf 'w 200\nk 125 1\nw 50\nk 2 1\nw 50\nk 2 0\nw 50\nk 125 0\nw 800\n' | ei_keys
    check "real keys, overview open: Meta+1 switches back to desktop 1" eq "$(jsprobe 'out = workspace.currentDesktop.x11DesktopNumber;')" 1
    check "real keys, overview open: nothing was typed into the search" eq "$(qdbus6 org.kde.KWin /KlassOverview org.kde.klass.Overview.debugSearch)" ""
    key klass overview-close; sleep 2
    chord
    check "real keys: ... and again after the overview was open and closed" eq "$(count_of CHORD)" $((c0 + 4))
    printf 'w 200\nk 125 1\nw 80\nk 125 0\nw 300\n' | ei_keys
    check "real keys: Meta alone fires the launcher shortcut after all that" eq "$(launcher_count)" $((lc2 + 2))
fi
ov_search() { qdbus6 org.kde.KWin /KlassOverview org.kde.klass.Overview.debugSearch; }
echo "-- overview closing: input is not blocked while the close animation plays (niri)"
w Script-klass animationsSlowdown 12
qdbus6 org.kde.KWin /KWin org.kde.KWin.reconfigure >/dev/null 2>&1; sleep 3
rm -f "$HOME/typed"
WAYLAND_DISPLAY=$WAYLAND_DISPLAY QT_QPA_PLATFORM=wayland konsole --separate -e sh -c "printf '\\033]0;klass-reader\\007'; read x; echo \$x > $HOME/typed; sleep 100" >/dev/null 2>&1 &
sleep 6
act_cap() { jsprobe 'out = String(workspace.activeWindow ? workspace.activeWindow.caption : "none");'; }
focus_reader() { jsprobe 'workspace.windowList().forEach(function (w) { if (String(w.caption).indexOf("klass-reader") >= 0) { workspace.activeWindow = w; } }); out = "ok";' >/dev/null; }
focus_other() { jsprobe 'workspace.windowList().forEach(function (w) { if (w.normalWindow && String(w.caption).indexOf("klass-reader") < 0) { workspace.activeWindow = w; } }); out = "ok";' >/dev/null; }
focus_other; sleep 1
check "overview closing: the reader window exists and is not active" test "$(act_cap)" != klass-reader
printf 'w 100\n' | ei_keys; ei_rc=$?
if [ "$ei_rc" = 2 ]; then
    echo "skip overview closing keys: no libei or python-gi here"
    key klass overview-open; sleep 3
    qdbus6 org.kde.kglobalaccel /component/klass org.kde.kglobalaccel.Component.invokeShortcut overview-close >/dev/null 2>&1
    focus_reader
    sleep 10
    check "overview closing: the window activated mid-close is still active after the animation" eq "$(act_cap | grep -o ": sh")" ": sh"
    check "overview closing: the overview is closed" test "$(ov_open && echo y || echo n)" = n
else
    key klass overview-open; sleep 3
    check "overview closing: opened" ov_open
    # opening behaves as open: plain typing reaches the search
    printf 'w 100\nk 30 1\nw 50\nk 30 0\nw 200\n' | ei_keys
    check "overview open: a plain key reaches the search" eq "$(ov_search)" a
    qdbus6 org.kde.kglobalaccel /component/klass org.kde.kglobalaccel.Component.invokeShortcut overview-close >/dev/null 2>&1
    # the close animation is slowed down: activate the reader now, and type into it (a, Enter)
    focus_reader
    t1=$(date +%s)
    printf 'w 100\nk 30 1\nw 50\nk 30 0\nw 100\nk 28 1\nw 50\nk 28 0\nw 300\n' | ei_keys
    t2=$(date +%s)
    echo "   closing: window now: $(act_cap); typing took $((t2 - t1)) s"
    check "overview closing: a key typed during the close animation reached the window activated meanwhile" eq "$(cat "$HOME/typed" 2>/dev/null)" a
    check "overview closing: ... and not the overview's search (still only the first a)" eq "$(ov_search)" a
    sleep 8
    check "overview closing: the window activated mid-close is still active after the animation" eq "$(act_cap | grep -o sleep)" sleep
    check "overview closing: the overview is closed" test "$(ov_open && echo y || echo n)" = n
    # re-open during the close animation, smoothly
    key klass overview-open; sleep 3
    qdbus6 org.kde.kglobalaccel /component/klass org.kde.kglobalaccel.Component.invokeShortcut overview-close >/dev/null 2>&1
    sleep 0.5
    qdbus6 org.kde.kglobalaccel /component/klass org.kde.kglobalaccel.Component.invokeShortcut overview-open >/dev/null 2>&1
    sleep 4
    check "overview closing: opening again during the close animation re-opens it" ov_open
    printf 'w 100\nk 31 1\nw 50\nk 31 0\nw 300\n' | ei_keys
    check "overview closing: ... and keys go to the search again (the grab is back)" eq "$(ov_search)" s
    key klass overview-close; sleep 10
fi
kwriteconfig6 --file kwinrc --group Script-klass --key animationsSlowdown --delete; qdbus6 org.kde.KWin /KWin org.kde.KWin.reconfigure >/dev/null 2>&1
kill $lm_mon 2>/dev/null; wait $lm_mon 2>/dev/null
qdbus6 org.kde.KWin /Scripting org.kde.kwin.Scripting.unloadScript klass-test-launcher >/dev/null 2>&1
kwriteconfig6 --file kglobalshortcutsrc --group ksmserver --key "Lock Session" --delete
key klass column-display-normal
w Script-klass gestureBinds "4+PinchIn=window-close
5+SwipeLeft=focus-left
5+SwipeRight=focus-right
5+SwipeUp=column-move-left
5+SwipeDown=column-move-right
4+SwipeDown=focus-down"
reload_swipe
sleep 1
fi
grp ring
# the ring is where the window is painted during a preview (klass_decorations draws it with the same paint data)
ring_check() { # the ring rect of the active window against the rect the preview paints it at
    _info=$(jsprobe 'var a = workspace.activeWindow; var g = a.frameGeometry; out = [String(a.internalId), g.x, g.y, g.width, g.height].join(" ");')
    set -- $_info
    _ring=$(qdbus6 org.kde.KWin /KlassDecorations debugRing "$1")
    python3 -I - "$_ring" "$2" "$3" "$4" "$5" "$HOME/fr-ring.json" <<'PY'
import json, sys
ring = [float(v) for v in sys.argv[1].split(",")] if sys.argv[1] else None
x, y, w, h = (float(v) for v in sys.argv[2:6])
frames = [f for f in json.load(open(sys.argv[6])) if f[1] == "d"]
assert ring and frames, (ring, len(frames))
zoom = frames[-1][2]
want = (x + w * (1 - zoom) / 2, y + h * (1 - zoom) / 2, w * zoom, h * zoom)
print("   ring", [round(v, 1) for v in ring], "visual", [round(v, 1) for v in want], "zoom", zoom)
assert all(abs(a - b) <= 2.0 for a, b in zip(ring, want)), (ring, want)
PY
}
if [ "$GON" = 1 ]; then
live_pinch 0.8 none 0.5
sleep 0.5
mframes false >"$HOME/fr-ring.json"
check "ring: during the preview the ring rect equals the window's visual rect (scaled about its centre)" ring_check
gest pinch cancel 4 ""
sleep 1.2
# a dialog follows its window's preview: the window is the active one, its dialog scales and fades with it
cat >"$HOME/dlg.qml" <<'QML'
import QtQuick
import QtQuick.Window
Window {
    id: parentWin
    width: 480; height: 360; visible: true; title: "klass-tparent"; color: "#335577"
    Window { transientParent: parentWin; flags: Qt.Dialog; width: 220; height: 140; visible: true; title: "klass-tdialog"; color: "#aa5533" }
}
QML
WAYLAND_DISPLAY=$WAYLAND_DISPLAY QT_QPA_PLATFORM=wayland /usr/lib/qt6/bin/qml "$HOME/dlg.qml" >/dev/null 2>&1 &
sleep 5
jsprobe 'workspace.windowList().forEach(function (w) { if (String(w.caption).indexOf("klass-tparent") >= 0) { workspace.activeWindow = w; } }); out = "ok";' >/dev/null
sleep 1
n_before=$(act_info | cut -d' ' -f1)
live_pinch 0.8 end 0.3
sleep 1.2
mframes false >"$HOME/fr-dlg.json"
check "dialog: the preview scales the window and its dialog together (same zoom in every frame)" python3 -I -c "
import json
f = json.load(open('$HOME/fr-dlg.json'))
by = {}
for r in f:
    by.setdefault(r[0], {})[r[5]] = r[2]
both = [v for v in by.values() if 'klass-tparent' in v and 'klass-tdialog' in v]
assert len(both) >= 4, (len(both), sorted({r[5] for r in f}))
assert all(abs(v['klass-tparent'] - v['klass-tdialog']) < 1e-4 for v in both)
assert min(v['klass-tparent'] for v in both) < 0.95
"
live_pinch 0.65 end 0.05
sleep 2
check "dialog: committing closes the window and its dialog" eq "$(jsprobe 'out = String(workspace.windowList().filter(function (w) { return String(w.caption).indexOf("klass-t") >= 0; }).length);')" 0
fi
grp fs
if [ "$GON" = 1 ]; then
ensure_windows 3
# maximized: previews like any window; full-screen: no preview, the action runs on release
jsprobe 'workspace.activeWindow.setMaximize(true, true); out = "ok";' >/dev/null; sleep 1.5
live_pinch 0.8 end 0.3
sleep 1.2
mframes false >"$HOME/fr-max.json"
set -- $(frame_stats "$HOME/fr-max.json")
check "maximized: the preview follows the fingers and the window springs back to identity" python3 -I -c "assert $1 > 8 and abs($6 - 1) < 0.002 and abs($7 - 1) < 0.002, ($1, $6, $7)"
check "maximized: the window is still open and maximized" eq "$(jsprobe 'var a = workspace.activeWindow; out = [workspace.windowList().filter(function (w) { return w.normalWindow; }).length, a.frameGeometry.width >= workspace.clientArea(KWin.MaximizeArea, a).width ? 1 : 0].join(" ");')" "3 1"
jsprobe 'workspace.activeWindow.setMaximize(false, false); out = "ok";' >/dev/null; sleep 1
cat >"$HOME/fs.qml" <<'QML'
import QtQuick
import QtQuick.Window
Window { visible: true; visibility: Window.FullScreen; title: "klass-fs"; color: "#224466" }
QML
WAYLAND_DISPLAY=$WAYLAND_DISPLAY QT_QPA_PLATFORM=wayland /usr/lib/qt6/bin/qml "$HOME/fs.qml" >/dev/null 2>&1 &
sleep 5
fi
win_count() { jsprobe 'out = String(workspace.windowList().filter(function (w) { return w.normalWindow; }).length);'; }
if [ "$GON" = 1 ]; then
check "full-screen: a client's full-screen window is the active one" eq "$(jsprobe 'var a = workspace.activeWindow; out = String(a.fullScreen) + " " + String(a.caption);')" "true klass-fs"
n_fs=$(win_count)
live_pinch 0.65 end 0.05
sleep 1.5
mframes false >"$HOME/fr-fs.json"
fi
pframes() { python3 -I -c "import json;print(sum(1 for f in json.load(open('$1')) if f[1] in 'dck'))"; }
if [ "$GON" = 1 ]; then
check "full-screen: no preview is painted (only the close animation, after the release)" eq "$(pframes "$HOME/fr-fs.json")" 0
check "full-screen: the action still runs on release (the window closed)" eq "$(win_count)" "$((n_fs - 1))"
ensure_windows 3
# a desktop switch during the preview takes it over: the gesture is a cancel, nothing is closed
n_ds=$(act_info | cut -d' ' -f1)
live_pinch 0.8 none 0.2
key klass desktop-next
sleep 1
gest pinch update 4 0.6
gest pinch end 4 ""
check "desktop switch during a preview: the gesture counts as cancelled" eq "$(qdbus6 org.kde.KWin /KlassSwipe debugLive | python3 -c 'import sys,json;print(json.load(sys.stdin)["decision"])')" cancel
key klass desktop-previous
sleep 1.5
check "desktop switch during a preview: no window was closed" eq "$(act_info | cut -d' ' -f1)" "$n_ds"
# the mirror effect running: a cancelled and a committed preview behave the same
qdbus6 org.kde.KWin /Effects org.kde.kwin.Effects.loadEffect klass_mirror >/dev/null 2>&1; sleep 1
live_pinch 0.8 end 0.3
sleep 1.2
mframes false >"$HOME/fr-mir.json"
set -- $(frame_stats "$HOME/fr-mir.json")
check "mirror effect loaded: a cancelled preview still springs back to identity" python3 -I -c "assert $1 > 8 and abs($6 - 1) < 0.002 and abs($7 - 1) < 0.002, ($1, $6, $7)"
check "mirror effect loaded: KWin is alive" qdbus6 org.kde.KWin /KWin org.kde.KWin.supportInformation
qdbus6 org.kde.KWin /Effects org.kde.kwin.Effects.unloadEffect klass_mirror >/dev/null 2>&1
# the springs are the user's own animation settings: a slowdown stretches the way back, animations off take the preview away
fi
kframes() { python3 -I -c "import json;print(sum(1 for f in json.load(open('$1')) if f[1] == 'k'))"; }
if [ "$GON" = 1 ]; then
live_pinch 0.8 end 0.2
sleep 1.5
mframes false >"$HOME/fr-k1.json"
fi
reload_fx() { for _e in klass_swipe klass_motion; do qdbus6 org.kde.KWin /Effects org.kde.kwin.Effects.unloadEffect $_e >/dev/null 2>&1; qdbus6 org.kde.KWin /Effects org.kde.kwin.Effects.loadEffect $_e >/dev/null 2>&1; wait_effect $_e; done; sleep 2; }
if [ "$GON" = 1 ]; then
w Script-klass animationsSlowdown 4
reload_fx
live_pinch 0.8 end 0.2
sleep 4
mframes false >"$HOME/fr-k4.json"
check "animation settings: slowdown 4 stretches the spring back (more frames of it than at 1)" python3 -I -c "a, b = $(kframes "$HOME/fr-k1.json"), $(kframes "$HOME/fr-k4.json"); assert a >= 3 and b >= 1.8 * a, (a, b)"
w Script-klass animationsSlowdown 1
w Script-klass animationsOff true
reload_fx
n_off=$(win_count)
live_pinch 0.65 end 0.05
sleep 1.5
mframes false >"$HOME/fr-off.json"
check "animation settings: with animations off the gesture's preview is painted all the same" python3 -I -c "assert $(pframes "$HOME/fr-off.json") > 8"
check "animation settings: ... and the action still runs on release" eq "$(win_count)" "$((n_off - 1))"
fi
grp gtime
# a gesture feels the same with the animations on or off: the release (the way back after a cancelled preview, the horizontal
# swipe's settle, the overview's open and close after the fingers lift) lasts as long, with the off switch and with KWin's
# animation speed at instant (AnimationDurationFactor=0)
rel_ms() { # file -> ms from the first frame of the given phases to the last, 0 if none (frames are [time, phase, ...])
    python3 -I -c "
import json
f = [x for x in json.load(open('$1')) if x[1] in '$2']
print(round((f[-1][0] - f[0][0]) * 1000) if len(f) > 1 else 0)"
}
same_ms() { python3 -I -c "a, b = $1, $2; assert a > 150 and abs(a - b) <= max(120, 0.25 * a), (a, b)"; }
if [ "$GON" = 1 ]; then
w Script-klass animationsOff false
reload_fx
fi
gest_pinch_ms() { live_pinch 0.8 end 0.2; sleep 1.8; mframes false >"$HOME/fr-g.json"; rel_ms "$HOME/fr-g.json" k; }
if [ "$GON" = 1 ]; then
g_on=$(gest_pinch_ms)
w Script-klass animationsOff true
reload_fx
g_off=$(gest_pinch_ms)
w Script-klass animationsOff false
kwriteconfig6 --file kdeglobals --group KDE --key AnimationDurationFactor 0
reload_fx
g_zero=$(gest_pinch_ms)
echo "   pinch release: on $g_on ms, off $g_off ms, duration factor 0: $g_zero ms"
check "gesture release (pinch, cancelled): lasts as long with animations off" same_ms "$g_on" "$g_off"
check "gesture release (pinch, cancelled): ... and with AnimationDurationFactor=0" same_ms "$g_on" "$g_zero"
kwriteconfig6 --file kdeglobals --group KDE --key AnimationDurationFactor --delete 2>/dev/null
sed -i '/^AnimationDurationFactor=/d' "$HOME/.config/kdeglobals"
w Script-klass animationsOff false
reload_fx
# the same for the touchpad gestures that need the script and the other effects: the 3-finger horizontal swipe (the strip's
# settle), the 4-finger overview open, the 3-finger vertical desktop switch; each with animations on, off, and
# AnimationDurationFactor=0
binds_before=$(kreadconfig6 --file kwinrc --group Script-klass --key gestureBinds)
w Script-klass gestureBinds "3+SwipeHorizontal=view-scroll
3+SwipeVertical=desktop-switch
4+SwipeVertical=overview"
reload_swipe
reconf_all
qdbus6 org.kde.KWin /Effects org.kde.kwin.Effects.loadEffect klass_desktop_switch >/dev/null 2>&1; wait_effect klass_desktop_switch
fi
go_desk() { qdbus6 org.kde.KWin /KWin org.kde.KWin.setCurrentDesktop "$1" >/dev/null 2>&1; }
variant() { # on|off|zero
    w Script-klass animationsOff false
    sed -i '/^AnimationDurationFactor=/d' "$HOME/.config/kdeglobals" 2>/dev/null
    case "$1" in off) w Script-klass animationsOff true ;; zero) kwriteconfig6 --file kdeglobals --group KDE --key AnimationDurationFactor 0 ;; esac
    reload_fx; reconf_all; sleep 1
}
# ms from the first change after the fingers lifted to the end of the motion, from a trace [[t, value], ...] (t in ms)
settle_ms() {
    python3 -I -c "
import json
f = json.load(open('$1'))
v = [x[1] for x in f]
end = v[-1]
i = next((k for k in range(1, len(v)) if abs(v[k] - v[k - 1]) > 0.002 and k > $2), None)
j = next((k for k in range(len(v) - 1, 0, -1) if abs(v[k] - end) > 0.01), None)
print(round(f[j][0] - f[i][0]) if i is not None and j is not None and j > i else 0)"
}
swipe_trace() { # label -> $HOME/sw-LABEL.json as [[t, shift]] of the settle ('h') frames
    vframes true >/dev/null
    gest swipe begin 3 ""
    _i=0; while [ "$_i" -lt 8 ]; do gest swipe update 3 "-18,0"; sleep 0.05; _i=$((_i + 1)); done
    gest swipe end 3 ""
    sleep 2.5
    vframes false | python3 -I -c "
import json, sys
f = [[x[0] * 1000, x[3]] for x in json.load(sys.stdin) if x[1] == 'h']
json.dump(f, open('$HOME/sw-$1.json', 'w'))"
}
ov_trace() { # label: the overview opens by a 4-finger swipe
    qdbus6 org.kde.KWin /KlassOverview org.kde.klass.Overview.close >/dev/null; sleep 2
    qdbus6 org.kde.KWin /KlassOverview org.kde.klass.Overview.debugProgressTrace true >/dev/null
    gest swipe begin 4 ""
    _i=0; while [ "$_i" -lt 6 ]; do gest swipe update 4 "0,-30"; sleep 0.05; _i=$((_i + 1)); done
    sleep 0.2
    gest swipe end 4 ""
    sleep 2
    qdbus6 org.kde.KWin /KlassOverview org.kde.klass.Overview.debugProgressTrace false >"$HOME/ov-$1.json"
    qdbus6 org.kde.KWin /KlassOverview org.kde.klass.Overview.close >/dev/null; sleep 2
}
ovs_trace() { # label: a 2-finger touchpad scroll of the overview's strip, and the strip settling after it
    qdbus6 org.kde.KWin /KlassOverview org.kde.klass.Overview.close >/dev/null; sleep 2
    key klass overview; sleep 2
    qdbus6 org.kde.KWin /KlassOverview org.kde.klass.Overview.debugProgressTrace true >/dev/null
    _i=0; while [ "$_i" -lt 6 ]; do qdbus6 org.kde.KWin /KlassOverview debugScroll 120 0 >/dev/null; sleep 0.04; _i=$((_i + 1)); done
    sleep 2.5
    qdbus6 org.kde.KWin /KlassOverview org.kde.klass.Overview.debugProgressTrace false | python3 -I -c "
import json, sys
json.dump([[x[0], x[2]] for x in json.load(sys.stdin)], open('$HOME/ovs-$1.json', 'w'))"
    qdbus6 org.kde.KWin /KlassOverview org.kde.klass.Overview.close >/dev/null; sleep 2
}
ws_trace() { # label: the 3-finger vertical swipe switches the desktop
    go_desk 1; sleep 3
    qdbus6 org.kde.KWin /KlassDesktopSwitch debugPositionTrace true >/dev/null
    gest swipe begin 3 ""
    _i=0; while [ "$_i" -lt 6 ]; do gest swipe update 3 "0,30"; sleep 0.05; _i=$((_i + 1)); done
    sleep 0.2
    gest swipe end 3 ""
    sleep 3
    qdbus6 org.kde.KWin /KlassDesktopSwitch debugPositionTrace false >"$HOME/ws-$1.json"
    go_desk 1; sleep 3
}
if [ "$GON" = 1 ]; then
w Script-klass gestureBinds "5+SwipeDown=column-move-right
5+SwipeUp=column-move-left
3+SwipeHorizontal=view-scroll
3+SwipeVertical=desktop-switch
4+SwipeVertical=overview"
reload_swipe
_sd=14
fi
slide_trace() { # label: a committed column move (the preview's release, and the real windows moving after it)
    _d=$_sd; _sd=$((0 - _sd)) # right, then left: the second brings the columns back
    vframes true >/dev/null
    gest swipe begin 5 ""
    _i=0; while [ "$_i" -lt 9 ]; do gest swipe update 5 "0,$_d"; sleep 0.05; _i=$((_i + 1)); done
    gest swipe end 5 ""
    sleep 2
    vframes false | python3 -I -c "
import json, sys
f = [[x[0] * 1000, abs(x[4])] for x in json.load(sys.stdin) if x[1] in 'ck']
json.dump(f, open('$HOME/sl-$1.json', 'w'))"
}
if [ "$GON" = 1 ]; then
ws_trace warm # the first 3-finger vertical swipe after the effect was loaded is only a warm-up
for _v in on off zero; do
    variant $_v
    swipe_trace $_v; ov_trace $_v; ovs_trace $_v; ws_trace $_v; slide_trace $_v
done
for _g in sw ov ovs ws sl; do
    _on=$(settle_ms "$HOME/$_g-on.json" 0); _off=$(settle_ms "$HOME/$_g-off.json" 0); _zero=$(settle_ms "$HOME/$_g-zero.json" 0)
    echo "   gesture release $_g: on $_on ms, off $_off ms, duration factor 0: $_zero ms"
    check "gesture release $_g: lasts as long with animations off" same_ms "$_on" "$_off"
    check "gesture release $_g: ... and with AnimationDurationFactor=0" same_ms "$_on" "$_zero"
done
variant on
w Script-klass gestureBinds "$binds_before"
reload_swipe
# the settings page sends no kconfig notification, only reconfigureEffect: the overview has to pick the setting up from that
fi
reconf_ov() { qdbus6 org.kde.KWin /Effects org.kde.kwin.Effects.reconfigureEffect klass_overview >/dev/null 2>&1; sleep 1; }
if [ "$GON" = 1 ]; then
w Script-klass animationsOff true
reconf_ov
check "animation settings: the overview takes animations off on the settings page's reconfigure" eq "$(qdbus6 org.kde.KWin /KlassOverview org.kde.klass.Overview.debugTimeFactor)" 0
w Script-klass animationsOff false
w Script-klass animationsSlowdown 4
reconf_ov
check "animation settings: ... and a slowdown of 4 stretches its time 4 times" eq "$(qdbus6 org.kde.KWin /KlassOverview org.kde.klass.Overview.debugTimeFactor)" 4
# every effect has a setting right after it was changed: with or without the settings page's reconfigure (the effects also notice
# kwinrc changing by themselves), for each of the seven animations and every kind of setting; and the animations end where they should
fi
grp anim
if [ "$GON" = 1 ]; then
echo "-- animation settings: all effects, all animations"
w Script-klass animationsSlowdown 1
anim_objs="/KlassDecorations /KlassMotion /KlassSwipe /KlassOverview /KlassDesktopSwitch"
fi
reconf_all() { for _e in klass_decorations klass_motion klass_swipe klass_overview klass_desktop_switch; do qdbus6 org.kde.KWin /Effects org.kde.kwin.Effects.reconfigureEffect $_e >/dev/null 2>&1; done; sleep 0.3; }
anim_has() { # key text: every effect reports the text for the key
    for _o in $anim_objs; do
        _got=$(qdbus6 org.kde.KWin $_o debugAnim "$1" 2>&1)
        [ "$_got" = "$2" ] || { echo "   $_o has [$_got] for $1, want [$2]" >&2; return 1; }
    done
}
time_is() { # factor: every effect has this time factor
    for _o in $anim_objs; do
        _got=$(qdbus6 org.kde.KWin $_o debugTimeFactor 2>&1)
        [ "$_got" = "$1" ] || { echo "   $_o has time factor [$_got], want [$1]" >&2; return 1; }
    done
}
if [ "$GON" = 1 ]; then
for _eff in klass_decorations klass_motion klass_swipe klass_overview klass_desktop_switch; do wait_effect $_eff; done
anim_texts="off|linear 300|ease-out-quad 120|ease-out-cubic 250|ease-out-expo 150|cubic-bezier 400 0.25 0.1 0.25 1|spring 0.4 600 0.0001|spring 1 800 0.0001|spring 3 1000 0.0001"
for _key in animWindowOpen animWindowClose animWindowMovement animWindowResize animOverlayOpen animOverlayClose animOverlayMovement animOverlayResize animHorizontalViewMovement animWorkspaceSwitch animOverviewOpenClose; do
    _lazy_bad=0 _reconf_bad=0
    _IFS=$IFS; IFS='|'
    for _text in $anim_texts; do
        IFS=$_IFS
        w Script-klass $_key "$_text"; sleep 0.15
        anim_has $_key "$_text" 2>"$HOME/anim.err" || { _lazy_bad=$((_lazy_bad + 1)); cat "$HOME/anim.err" >&2; }
        w Script-klass $_key "spring 1 800 0.0001"; w Script-klass $_key "$_text"; reconf_all
        anim_has $_key "$_text" 2>"$HOME/anim.err" || { _reconf_bad=$((_reconf_bad + 1)); cat "$HOME/anim.err" >&2; }
        IFS='|'
    done
    IFS=$_IFS
    check "animation settings: $_key: every effect has each of 9 settings at once (no reconfigure)" eq "$_lazy_bad" 0
    check "animation settings: $_key: ... and after the settings page's reconfigure" eq "$_reconf_bad" 0
done
w Script-klass animationsOff true; sleep 0.15
check "animation settings: animations off reach every effect at once" time_is 0
w Script-klass animationsOff false; reconf_all
check "animation settings: ... and on again" time_is 1
w Script-klass animationsSlowdown 2.5; sleep 0.15
check "animation settings: a slowdown of 2.5 reaches every effect at once" time_is 2.5
w Script-klass animationsSlowdown 1; reconf_all
check "animation settings: ... and back to 1" time_is 1
sed -i '/^anim[A-Z]/d' "$HOME/.config/kwinrc"; reconf_all
check "animation settings: the defaults are back" anim_has animWindowOpen "ease-out-expo 150"
# the desktop switch ends on the desktop, whatever its setting; with `off` there is not a single frame in between
qdbus6 org.kde.KWin /Effects org.kde.kwin.Effects.loadEffect klass_desktop_switch >/dev/null 2>&1; wait_effect klass_desktop_switch
fi
dpos() { qdbus6 org.kde.KWin /KlassDesktopSwitch debugPosition; }
go_desk() { qdbus6 org.kde.KWin /KWin org.kde.KWin.setCurrentDesktop "$1" >/dev/null 2>&1; }
moving() { [ "$1" != idle ] && ! integral "$1"; }
integral() { case "$1" in idle) true ;; *) python3 -I -c "import sys; a = '$1'.split(); sys.exit(0 if all(abs(float(v) - round(float(v))) < 1e-3 for v in a) else 1)" ;; esac; }
if [ "$GON" = 1 ]; then
go_desk 1; sleep 1
for _text in "off" "linear 3000" "ease-out-expo 600" "spring 0.4 600 0.0001" "spring 3 1000 0.0001"; do
    w Script-klass animWorkspaceSwitch "$_text"; reconf_all
    go_desk 2
    case "$_text" in "linear 3000") sleep 0.5 ;; esac
    _first=$(dpos)
    case "$_text" in
    off) check "workspace-switch off: the first frame is already at the desktop ($_first)" integral "$_first" ;;
    "linear 3000") check "workspace-switch linear 3000: the desktops are moving half a second in ($_first)" moving "$_first" ;;
    esac
    sleep 3
    check "workspace-switch $_text: at rest on desktop 2 after 3 s" eq "$(dpos)" idle
    check "workspace-switch $_text: ... and the current desktop is 2" eq "$(cur_desk)" 2
    go_desk 1; sleep 3.2
    check "workspace-switch $_text: and back on desktop 1" eq "$(cur_desk)" 1
done
w Script-klass animWorkspaceSwitch "linear 3000"; reconf_all
go_desk 2; sleep 0.8; go_desk 1; sleep 0.5
_mid=$(dpos)
check "workspace-switch: turned around mid-way it goes on from where it is ($_mid)" moving "$_mid"
sleep 4
check "workspace-switch: ... and ends at rest on desktop 1" eq "$(dpos)" idle
# a client that is slow to commit the size Klass asks for (Electron at its start) opens in its place: it is not painted where KWin put it and then animated from there
_xml=$(ls /usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml /usr/share/qt6/wayland/protocols/xdg-shell/xdg-shell.xml 2>/dev/null | head -1)
if command -v gcc >/dev/null && [ -n "$_xml" ] && mkdir -p "$HOME/slow" && (cd "$HOME/slow" && wayland-scanner client-header "$_xml" xdg-shell-client-protocol.h && wayland-scanner private-code "$_xml" xdg-shell-protocol.c && gcc -I. -o slow-csd "$repo/tools/test/slow-csd.c" xdg-shell-protocol.c -lwayland-client) >/dev/null 2>&1; then
    mbusy() { qdbus6 org.kde.KWin /KlassMotion debugBusy; }
    w Script-klass animWindowMovement "linear 3000"; reconf_all
    WAYLAND_DISPLAY=$WAYLAND_DISPLAY "$HOME/slow/slow-csd" -t klass-slowcsd -g 400 300 -d 600 >/dev/null 2>&1 &
    _slow=$!
    sleep 3
    check "open of a slow client-side-decorated window: nothing animates once it is in its place (it did not move there from where KWin put it)" eq "$(mbusy)" 0
    kill $_slow 2>/dev/null; wait $_slow 2>/dev/null
    sed -i '/^animWindowMovement=/d' "$HOME/.config/kwinrc"; reconf_all
else
    echo "skip open of a slow client-side-decorated window: no gcc or xdg-shell.xml"
fi
ensure_windows 3
# window animations end, and ones that are running when the animations are turned off end at once (they used to stand still for good)
fi
mbusy() { qdbus6 org.kde.KWin /KlassMotion debugBusy; }
if [ "$GON" = 1 ]; then
ensure_windows 3
for _text in "off" "linear 300" "ease-out-quad 150" "spring 0.4 600 0.0001" "spring 3 1000 0.0001"; do
    w Script-klass animWindowClose "$_text"; reconf_all
    ensure_windows 3
    _n=$(win_count)
    jsprobe 'workspace.activeWindow.closeWindow();' >/dev/null
    sleep 3
    check "window-close $_text: the window is gone and nothing is left animating" eq "$(win_count) $(mbusy)" "$((_n - 1)) 0"
done
ensure_windows 3
w Script-klass animWindowClose "linear 20000"; reconf_all
_n=$(win_count)
qdbus6 org.kde.KWin /KWin org.kde.KWin.setCurrentDesktop 1 >/dev/null 2>&1
jsprobe 'workspace.activeWindow.closeWindow();' >/dev/null
check "window-close linear 20000: the close is still running 1 s later" eq "$(mbusy)" 1
w Script-klass animationsOff true; sleep 0.3; qdbus6 org.kde.KWin /KlassMotion debugAnim animWindowClose >/dev/null
check "window-close: animations turned off during it end it at once" eq "$(mbusy)" 0
w Script-klass animationsOff false
w Script-klass animWindowClose "ease-out-quad 150"
reconf_all
w Script-klass animationsOff false
sed -i '/^animationsOff=/d; /^animationsSlowdown=/d; /^anim[A-Z]/d' "$HOME/.config/kwinrc"
reload_fx
ensure_windows 3
# regression: a window entering or leaving full screen animates like any other window, while a window that opens
# full-screen (a game) is left untouched from its first frame; layer-shell overlay opens animate too
w Script-klass animWindowResize "linear 3000"
w Script-klass animWindowMovement "linear 3000"
reconf_all
jsprobe 'var ws = workspace.windowList().filter(function (w) { return w.normalWindow && !w.fullScreen; }); if (ws.length > 0) { workspace.activeWindow = ws[0]; } out = String(ws.length);' >/dev/null
sleep 1
check "full-screen transition: nothing animates at rest" eq "$(mbusy)" 0
qdbus6 org.kde.kglobalaccel /component/klass org.kde.kglobalaccel.Component.invokeShortcut window-toggle-fullscreen >/dev/null 2>&1
sleep 0.5
check "full-screen transition: entering full screen animates" test "$(mbusy)" -gt 0
sleep 3.2
check "full-screen transition: entering ends at rest" eq "$(mbusy)" 0
check "full-screen transition: the window is full screen" eq "$(jsprobe 'out = String(workspace.activeWindow.fullScreen);')" true
qdbus6 org.kde.kglobalaccel /component/klass org.kde.kglobalaccel.Component.invokeShortcut window-toggle-fullscreen >/dev/null 2>&1
sleep 0.5
check "full-screen transition: leaving full screen animates" test "$(mbusy)" -gt 0
sleep 3.2
check "full-screen transition: leaving ends at rest" eq "$(mbusy)" 0
check "full-screen transition: the window is windowed again" eq "$(jsprobe 'out = String(workspace.activeWindow.fullScreen);')" false
sed -i '/^animWindowResize=/d; /^animWindowMovement=/d' "$HOME/.config/kwinrc"
reconf_all
_w_before=$(jsprobe 'out = String(workspace.windowList().length);')
cat >"$HOME/game.qml" <<'QML'
import QtQuick
import QtQuick.Window
Window { visible: true; visibility: Window.FullScreen; title: "klass-game"; color: "#224466" }
QML
WAYLAND_DISPLAY=$WAYLAND_DISPLAY QT_QPA_PLATFORM=wayland /usr/lib/qt6/bin/qml "$HOME/game.qml" >/dev/null 2>&1 &
_fs_game=$!
_i=0
while [ "$_i" -lt 25 ]; do
    sleep 0.2
    [ "$(jsprobe 'out = String(workspace.windowList().length);')" -gt "${_w_before:-0}" ] && break
    _i=$((_i + 1))
done
sleep 0.3
check "full-screen game: opening full-screen animates nothing" eq "$(mbusy)" 0
_fs_game_id=$(jsprobe 'var w = workspace.windowList().filter(function (w) { return String(w.caption) === "klass-game"; })[0]; out = w ? String(w.internalId) : "";')
check "full-screen game: no ring is painted on it" eq "$(qdbus6 org.kde.KWin /KlassDecorations debugRing "$_fs_game_id")" ""
kill $_fs_game 2>/dev/null; wait $_fs_game 2>/dev/null
sleep 0.5
w Script-klass animOverlayOpen "linear 3000"
w Script-klass overlayFadeOnly true
reconf_all
cat >"$HOME/overlay.qml" <<'QML'
import QtQuick
import QtQuick.Window
import org.kde.layershell as LayerShell
Window {
    width: 1280; height: 720; visible: true; color: "#3355aa"
    LayerShell.Window.layer: LayerShell.Window.LayerOverlay
    LayerShell.Window.scope: "utility"
    LayerShell.Window.anchors: LayerShell.Window.AnchorTop | LayerShell.Window.AnchorBottom | LayerShell.Window.AnchorLeft | LayerShell.Window.AnchorRight
    LayerShell.Window.exclusionZone: -1
    LayerShell.Window.keyboardInteractivity: LayerShell.Window.KeyboardInteractivityNone
}
QML
_ovl_before=$(jsprobe 'out = String(workspace.windowList().length);')
WAYLAND_DISPLAY=$WAYLAND_DISPLAY QT_QPA_PLATFORM=wayland QT_WAYLAND_SHELL_INTEGRATION=layer-shell /usr/lib/qt6/bin/qml "$HOME/overlay.qml" >/dev/null 2>&1 &
_fs_overlay=$!
_i=0
while [ "$_i" -lt 30 ]; do
    sleep 0.05
    [ "$(jsprobe 'out = String(workspace.windowList().length);')" -gt "${_ovl_before:-0}" ] && break
    _i=$((_i + 1))
done
check "overlay open: animation is running" test "$(mbusy)" -gt 0
sleep 0.8
check "overlay open: animation is still running 1 s later" test "$(mbusy)" -gt 0
sleep 3
check "overlay open: animation ends at rest" eq "$(mbusy)" 0
kill $_fs_overlay 2>/dev/null; wait $_fs_overlay 2>/dev/null
sleep 0.5
sed -i '/^animOverlayOpen=/d; /^overlayFadeOnly=/d' "$HOME/.config/kwinrc"
reconf_all
fi
grp out
if [ "$GON" = 1 ]; then
# two outputs at a fractional scale (the nested KWin restarts with them; the windows are opened again)
stop_kwin
KWIN_EXTRA="--output-count 2 --scale 1.5"; start_kwin
sleep 4
ensure_windows 3
check "two outputs, scale 1.5: Klass is running" script_on
live_pinch 0.8 none 0.5
sleep 0.5
mframes false >"$HOME/fr-ring.json"
check "two outputs, scale 1.5: the ring rect equals the window's visual rect" ring_check
gest pinch cancel 4 ""
sleep 1.2
set -- $(frame_stats "$HOME/fr-ring.json")
key klass column-move-to-monitor-right
sleep 1
live_pinch 0.8 end 0.3
sleep 1.2
mframes false >"$HOME/fr-two.json"
set -- $(frame_stats "$HOME/fr-two.json")
check "two outputs, scale 1.5: a window on the second output previews and springs back to identity" python3 -I -c "assert $1 > 8 and abs($6 - 1) < 0.002 and abs($7 - 1) < 0.002, ($1, $6, $7)"
n_two=$(win_count)
live_pinch 0.65 end 0.05
sleep 1.5
check "two outputs, scale 1.5: a committed pinch closes that window" eq "$(win_count)" "$((n_two - 1))"
# issue 124: a column that hangs over the shared edge is painted only on its own output, and it takes no pointer
# either: over the other output's window and over the empty desktop the focus is not the invisible overhang
ensure_windows 4
# new windows open on the focused output (niri), so which output has them is set here: all on the first, one moved to the second
mf_edge=$(jsprobe 'out = String(workspace.screens[0].geometry.x + workspace.screens[0].geometry.width);')
fi
mf_empty_second() { # every window onto the first output, the focus on one of them
    for _i in 1 2 3 4 5 6 7 8; do
        [ "$(jsprobe 'out = String(workspace.windowList().filter(function (w) { return w.normalWindow && w.frameGeometry.x >= '$mf_edge' && w.frameGeometry.y < 1000; }).length);')" = 0 ] && break
        key klass focus-monitor-right
        key klass column-move-to-monitor-left
    done
}
if [ "$GON" = 1 ]; then
mf_empty_second
key klass column-move-to-monitor-right
key klass focus-monitor-left
for _i in 1 2 3; do key klass column-width-increase; key klass focus-left; done
sleep 1
fi
oh_probe() {
    echo $(jsprobe 'var e = workspace.screens[0].geometry.x + workspace.screens[0].geometry.width, over = null, vis = null; workspace.windowList().filter(function (w) { return w.normalWindow && w.frameGeometry.y < 500; }).forEach(function (w) { var g = w.frameGeometry; if (g.x < e && g.x + g.width > e) { over = w; } else if (g.x >= e) { vis = w; } }); out = over && vis ? [String(over.internalId), String(vis.internalId), e, vis.frameGeometry.x].join(" ") : "none";')
}
if [ "$GON" = 1 ]; then
oh=$(oh_probe)
set -- $oh
oh_over=$1; oh_vis=$2; oh_edge=$3; oh_visx=$4
check "overhang: a column hangs over the edge and the other output has a window" test "$oh_over" != none
# a settings change reloads the script: every window keeps its width (also the column wider than the screen), place and focus
rl_before=$(geo_all); rl_act=$(act_id)
w Script-klass focusFollowsMouseMaxScroll 123
qdbus6 org.kde.KWin /KWin org.kde.KWin.reconfigure >/dev/null 2>&1; sleep 4
check "reload: the widths and places of all windows are the same after a settings change" eq "$(geo_all)" "$rl_before"
check "reload: the focused window is the same" eq "$(act_id)" "$rl_act"
kwriteconfig6 --file kwinrc --group Script-klass --key focusFollowsMouseMaxScroll --delete
qdbus6 org.kde.KWin /KWin org.kde.KWin.reconfigure >/dev/null 2>&1; sleep 4
check "reload: and back again" eq "$(geo_all)" "$rl_before"
# focus follows the mouse would scroll the hovered column into view and move the overhang away: off while the pointer is tested
w Windows FocusPolicy ClickToFocus; w Script-klass focusFollowsMouse false
qdbus6 org.kde.KWin /KWin org.kde.KWin.reconfigure >/dev/null 2>&1; sleep 3
# two warps: the first one can start window activation (focus follows mouse), which makes KWin look the pointer focus up again
fi
pfocus() { qdbus6 org.kde.KWin /KlassDecorations warpPointer "$1,300" >/dev/null 2>&1; sleep 0.7; qdbus6 org.kde.KWin /KlassDecorations warpPointer "$1,301" >/dev/null 2>&1; sleep 0.3; qdbus6 org.kde.KWin /KlassDecorations pointerFocus; }
if [ "$GON" = 1 ]; then
set -- $(oh_probe)
oh_over=$1; oh_vis=$2; oh_edge=$3; oh_visx=$4
# the control first: with no clip known to the effect, KWin's own hit test gives the overhang the pointer (so the checks can fail);
# the clip map is then given back as the script keeps it (window -> the output of its strip: here the second output holds only the moved window)
qdbus6 org.kde.KWin /KlassDecorations setWindowOutputs '{}' >/dev/null 2>&1; sleep 1
oh_ctl=$(pfocus $((oh_edge + 6)))
oh_map=$(jsprobe 'var m = {}, e = workspace.screens[0].geometry.x + workspace.screens[0].geometry.width; workspace.windowList().filter(function (w) { return w.normalWindow; }).forEach(function (w) { m[String(w.internalId)] = workspace.screens[w.frameGeometry.x >= e && w.frameGeometry.y < 500 ? 1 : 0].name; }); out = JSON.stringify(m).replace(/"/g, "\x27");' | tr "'" '"')
qdbus6 org.kde.KWin /KlassDecorations setWindowOutputs "$oh_map" >/dev/null 2>&1; sleep 1
check "overhang control: without a clip the point beside the other output's window goes to the overhang" eq "$oh_ctl" "$oh_over"
check "overhang: over the other output's window the pointer focus is that window" eq "$(pfocus $((oh_visx + 20)))" "$oh_vis"
oh_empty=$(pfocus $((oh_edge + 6)))
check "overhang: over the empty desktop the focus is not the overhanging window" test "$oh_empty" != "$oh_over"
check "overhang: on its own output the overhanging window still gets the pointer" eq "$(pfocus $((oh_edge - 40)))" "$oh_over"
# with focus follows mouse the hovered window is activated: where the overhang is, that is the visible window
w Windows FocusPolicy FocusUnderMouse; w Script-klass focusFollowsMouse true
qdbus6 org.kde.KWin /KWin org.kde.KWin.reconfigure >/dev/null 2>&1; sleep 3
pfocus $((oh_visx + 20)) >/dev/null; sleep 1
check "overhang: focus follows mouse activates the visible window, not the overhang" eq "$(act_id)" "$oh_vis"
# niri has one focused monitor: new windows open on it, the pointer that only moves to an empty output does not change it
# (KWin's active output follows the pointer), a click on the empty output does
echo "-- monitor focus: the pointer alone, then a click"
w Windows FocusPolicy ClickToFocus; w Script-klass focusFollowsMouse false
qdbus6 org.kde.KWin /KWin org.kde.KWin.reconfigure >/dev/null 2>&1; sleep 3
mf_empty_second
fi
mf_pointer_second() { qdbus6 org.kde.KWin /KlassDecorations warpPointer "$((mf_edge + 300)),300" >/dev/null 2>&1; sleep 1; }
mf_new_window() { # waits for one more window, prints the output (first/second) it was tiled on
    _n=$(win_count)
    ensure_windows "$((_n + 1))"
    sleep 2
    jsprobe 'out = workspace.activeWindow && workspace.activeWindow.frameGeometry.x >= '$mf_edge' ? "second" : "first";'
}
if [ "$GON" = 1 ]; then
mf_pointer_second
check "monitor focus: the pointer is on the empty output and KWin's active output follows it" eq "$(jsprobe 'out = workspace.activeScreen === workspace.screens[1] ? "yes" : "no";')" yes
check "monitor focus: a new window opens on the focused output, not on the one under the pointer" eq "$(mf_new_window)" first
mf_pointer_second
key klass focus-output-at-pointer
check "monitor focus: after a click on the empty output a new window opens there" eq "$(mf_new_window)" second
w Windows FocusPolicy FocusUnderMouse; w Script-klass focusFollowsMouse true
qdbus6 org.kde.KWin /KWin org.kde.KWin.reconfigure >/dev/null 2>&1; sleep 3
# the overview keeps its views between openings: when an output changes its scale, mode or rotation they must be built
# again, or the overview fills only a part of the output (or spills over it). A pixel in the far corner tells.
cat >"$HOME/ovshot.py" <<'PY'
# ovshot.py OUTPUT: "first last" pixel (r,g,b) of the CaptureScreen image of an output at its native size, over a raw D-Bus socket
# (no python-gi): the near corner (4, 4) and the far corner (width - 5, height - 5). Exits 1 on any failure or after 15 s.
import os, select, socket, struct, sys, threading, time
name = sys.argv[1]
deadline = time.time() + 15
kind, addr = os.environ["DBUS_SESSION_BUS_ADDRESS"].split(",")[0].split(":", 1)[1].split("=", 1)
s = socket.socket(socket.AF_UNIX); s.settimeout(10); s.connect("\0" + addr if kind == "abstract" else addr)
s.sendall(b"\0AUTH EXTERNAL " + str(os.getuid()).encode().hex().encode() + b"\r\n"); s.recv(4096)
s.sendall(b"NEGOTIATE_UNIX_FD\r\n"); s.recv(4096)
s.sendall(b"BEGIN\r\n")
def pad(b, n): return b + b"\0" * (-len(b) % n)
def st(v): return struct.pack("<I", len(v)) + v.encode() + b"\0"
def sg(v): return bytes([len(v)]) + v.encode() + b"\0"
def msg(serial, path, iface, member, dest, sig, body, nfd):
    f = b""
    for code, vsig, val in ((1, "o", st(path)), (2, "s", st(iface)), (3, "s", st(member)), (6, "s", st(dest))):
        f = pad(f, 8) + bytes([code]) + sg(vsig) + val
    if sig: f = pad(f, 8) + bytes([8]) + sg("g") + sg(sig)
    if nfd: f = pad(f, 8) + bytes([9]) + sg("u") + struct.pack("<I", nfd)
    return pad(struct.pack("<BBBBIII", ord("l"), 1, 0, 1, len(body), serial, len(f)) + f, 8) + body
hello = msg(1, "/org/freedesktop/DBus", "org.freedesktop.DBus", "Hello", "org.freedesktop.DBus", "", b"", 0)
r, w = os.pipe()
# the array length is 4 aligned, its first element 8 aligned (offsets are counted from the start of the body)
head = st(name)
head += b"\0" * (-len(head) % 4)
off = len(head) + 4
epad = b"\0" * (-off % 8)
# the entry's key must itself start on an 8 byte boundary of the body: the offset is known, so its inner padding is exact
k = st("native-resolution"); sigb = sg("b")
inner = k + sigb
inner += b"\0" * (-(off + len(epad) + len(inner)) % 4) + struct.pack("<I", 1)
body = head + struct.pack("<I", len(inner)) + epad + inner
body += b"\0" * (-len(body) % 4) + struct.pack("<I", 0)  # the fd index 0
call = msg(2, "/org/kde/KWin/ScreenShot2", "org.kde.KWin.ScreenShot2", "CaptureScreen", "org.kde.KWin", "sa{sv}h", body, 1)
s.sendall(hello)
socket.send_fds(s, [call], [w]); os.close(w)
chunks = []
def reader():
    while time.time() < deadline:
        if not select.select([r], [], [], 0.5)[0]: continue
        c = os.read(r, 1 << 20)
        if not c: break
        chunks.append(c)
t = threading.Thread(target=reader, daemon=True); t.start()
buf = b""; reply = None
while reply is None:
    if time.time() > deadline: sys.exit("timeout")
    try: c = s.recv(1 << 16)
    except socket.timeout: sys.exit("socket timeout")
    if not c: sys.exit("socket closed")
    buf += c
    while len(buf) >= 16:
        blen, flen = struct.unpack("<I", buf[4:8])[0], struct.unpack("<I", buf[12:16])[0]
        total = 16 + flen + (-flen % 8) + blen
        if len(buf) < total: break
        m, buf = buf[:total], buf[total:]
        mtype = m[1]
        if mtype == 3: sys.exit("D-Bus error: " + repr(m[16:]))  # an error reply
        if mtype == 2 and b"width" in m: reply = m
t.join(max(0.1, deadline - time.time()))
if t.is_alive() or not chunks: sys.exit("no image data")
def u32(key):
    i = reply.index(struct.pack("<I", len(key)) + key.encode() + b"\0")
    j = i + 4 + len(key) + 1
    assert reply[j:j + 3] == b"\x01u\0"
    j += 3
    j += -j % 4
    return struct.unpack("<I", reply[j:j + 4])[0]
data = b"".join(chunks)
width, height, stride = u32("width"), u32("height"), u32("stride")
if len(data) < stride * height or width < 20 or height < 20: sys.exit("bad image %s %s %s %s" % (len(data), width, height, stride))
px = lambda x, y: ",".join(str(v) for v in data[y * stride + x * 4:y * stride + x * 4 + 3])
print(px(4, 4), px(width - 5, height - 5), width, height)
PY
fi
ov_corner() { python3 -I "$HOME/ovshot.py" "$1"; }
ov_fills() { # the overview paints the far corner of the output like the near one (and not black)
    key klass overview
    sleep 2.5
    _c=$(ov_corner "$1")
    key klass overview
    sleep 1.5
    echo "   corners: $_c" >&2
    set -- $_c
    [ -n "$2" ] && [ "$1" != 0,0,0 ] && [ "$2" != 0,0,0 ] && python3 -c '
import sys
a=[int(v) for v in sys.argv[1].split(",")]; b=[int(v) for v in sys.argv[2].split(",")]
sys.exit(0 if max(abs(x-y) for x,y in zip(a,b)) <= 12 else 1)' "$1" "$2"
}
if [ "$GON" = 1 ]; then
_out1=$(jsprobe 'out = workspace.screens[workspace.screens.length - 1].name;')
echo "   second output: [$_out1]"
check "overview before a rotation: the overview of an output fills it" ov_fills "$_out1"
# kscreen-doctor is a Wayland client: with the offscreen platform of this script it sees no outputs
fi
out_rot() { QT_QPA_PLATFORM=wayland WAYLAND_DISPLAY=$WAYLAND_DISPLAY timeout 20 kscreen-doctor "output.$_out1.rotation.$1" >/dev/null 2>&1; sleep 3; }
out_wh() { jsprobe "var g = workspace.screens[workspace.screens.length - 1].geometry; out = g.width + \"x\" + g.height;"; }
if [ "$GON" = 1 ]; then
if ! command -v kscreen-doctor >/dev/null 2>&1; then
    echo "skip overview after a rotation: no kscreen-doctor here (the Kubuntu image has no libkscreen)"
else
_wh0=$(out_wh)
out_rot left
check "the second output rotated: its size turned around" test "$(out_wh)" != "$_wh0"
check "overview after a rotation: the cached views are built again for the new size" ov_fills "$_out1"
out_rot normal
fi
# the control: with no clipping known to the effect KWin's own hit test gives the overhang the pointer (so the checks can fail)
stop_kwin
KWIN_EXTRA=; start_kwin
sleep 4
fi
grp post
if [ "$GON" = 1 ]; then
ensure_windows 3
check "tile: the live state is clear afterwards" eq "$(qdbus6 org.kde.KWin /KlassSwipe org.kde.kwin.KWin.SwipeEffect.debugLive | python3 -c 'import sys,json;print(json.load(sys.stdin)["on"])')" False
w Script-klass gestureBinds ""
sed -i '/^gestureBinds=/d' "$HOME/.config/kwinrc"
reload_swipe
fi
kwin_is_old() { [ "$(printf '%s\n6.7.0\n' "$(kwin_wayland --version | sed -n 's/^kwin[a-z_]* \([0-9][0-9.]*\).*/\1/p')" | sort -V | head -1)" != 6.7.0 ]; }
if [ "$GON" = 1 ]; then
for how in "toggle" "klass" "kglobalaccel"; do
    # KWin 6.6 (Kubuntu 26.04) does not make a kglobalaccel component of klass-mode.desktop in the nested session: skip that way back there
    if [ $how = kglobalaccel ] && kwin_is_old && ! qdbus6 org.kde.kglobalaccel /component/klass_mode_desktop >/dev/null 2>&1; then
        echo "skip windows: back from Plasma mode via kglobalaccel (KWin before 6.7 has no klass_mode_desktop component here)"
        continue
    fi
    klass-mode plasma --no-osd; sleep 2
    check "windows: back from Plasma mode via $how: not tiled while in Plasma mode" none_tiled
    case $how in
        toggle) klass-mode toggle --no-osd ;;
        klass) klass-mode klass --no-osd ;;
        kglobalaccel) key klass_mode_desktop _launch ;;
    esac
    sleep 4
    check "windows: back from Plasma mode via $how: tiled" all_tiled
    check "windows: back from Plasma mode via $how: Klass shortcuts work" shortcuts_work
done
echo "-- a script KWin lists as loaded that does not run is replaced"
klass-mode plasma --no-osd; sleep 2
echo '// does nothing' >"$HOME/dead.js"
fi
dead_script() { _i=$(qdbus6 org.kde.KWin /Scripting org.kde.kwin.Scripting.loadScript "$HOME/dead.js" klass); qdbus6 org.kde.KWin /Scripting/Script$_i org.kde.kwin.Script.run >/dev/null; }
if [ "$GON" = 1 ]; then
dead_script
check "dead script: left behind in Plasma mode" script_on
klass-mode toggle --no-osd; sleep 4
check "dead script: toggle to Klass mode tiles the windows" all_tiled
check "dead script: toggle to Klass mode, shortcuts work" shortcuts_work
# a script that is loaded in Klass mode but never sent its settings: klass-mode klass starts it again
qdbus6 org.kde.KWin /Effects org.kde.kwin.Effects.unloadEffect klass_decorations >/dev/null 2>&1
qdbus6 org.kde.KWin /Scripting org.kde.kwin.Scripting.unloadScript klass >/dev/null 2>&1; sleep 1
dead_script
qdbus6 org.kde.KWin /Effects org.kde.kwin.Effects.loadEffect klass_decorations >/dev/null 2>&1; sleep 1
klass-mode klass --no-osd; sleep 4
check "dead script: klass-mode klass in Klass mode starts a new one" shortcuts_work
check "dead script: ... and the effect has its settings" eq "$(qdbus6 org.kde.KWin /KlassDecorations org.kde.klass.Decorations.debugState)" config
echo "-- a script replaced in the running session is the one that starts (KWin's QML cache keeps old code by URL)"
sm=$HOME/.local/share/kwin/scripts/klass/contents/ui/main.qml
cp "$sm" "$HOME/main.qml.orig"
klass-mode plasma --no-osd; sleep 2
sed -i '0,/Component.onCompleted: {/s//Component.onCompleted: { if (true) return;/' "$sm"
klass-mode klass --no-osd; sleep 4
check "replaced script: the new (here: broken) main.qml runs, nothing is tiled" none_tiled
klass-mode plasma --no-osd; sleep 2
cp "$HOME/main.qml.orig" "$sm"
klass-mode klass --no-osd; sleep 4
check "replaced script: the restored main.qml tiles again" all_tiled
echo "-- animations off: a new window is held until Klass has placed it, it is never painted at its own size and place"
w Script-klass animationsOff true; qdbus6 org.kde.KWin /KWin org.kde.KWin.reconfigure >/dev/null 2>&1; sleep 3
tr_n=$(grep -c "TRACE open-" "$HOME/kwin.log")
WAYLAND_DISPLAY=$WAYLAND_DISPLAY QT_QPA_PLATFORM=wayland konsole --separate >/dev/null 2>&1 &
konsole_pid=$!
sleep 6
fi
tr_size() { grep -o 'frame=.*' | grep -o '[0-9]*x[0-9]*' | tail -1; }
if [ "$GON" = 1 ]; then
tr_final=$(jsprobe 'var g = workspace.activeWindow.frameGeometry; out = Math.round(g.width) + "x" + Math.round(g.height);')
check "animations off: the new window is held (TRACE open-hold)" sh -c "tail -n +$((tr_n + 1)) '$HOME/kwin.log' | grep -q 'TRACE open-hold'"
check "animations off: it is released at the size Klass tiled it to ($tr_final)" eq "$(tail -n +$((tr_n + 1)) "$HOME/kwin.log" | grep 'TRACE open-release' | tail -1 | tr_size)" "$tr_final"
w Script-klass animationsOff false; qdbus6 org.kde.KWin /KWin org.kde.KWin.reconfigure >/dev/null 2>&1; sleep 3
kill "$konsole_pid" 2>/dev/null || true; sleep 1
echo "-- user changes focus policy in Klass mode, then switches to Plasma"
w Windows FocusPolicy FocusFollowsMouse
klass-mode plasma --no-osd; sleep 1
check "a change made in Klass mode is kept" eq "$(rk Windows FocusPolicy)" FocusFollowsMouse
w Windows FocusPolicy FocusUnderMouse
echo "-- restart of kwin in Plasma mode stays Plasma"
stop_kwin; start_kwin
plasma_state "restart plasma"
echo "-- restart of kwin in Klass mode comes back as Klass"
klass-mode klass --no-osd; sleep 1
stop_kwin; start_kwin
wait_effect klass_motion
check "restart klass: script loaded" script_on
check "restart klass: klass_motion loaded" is_loaded klass_motion
check "restart klass: slide unloaded" not_loaded slide
check "restart klass: values saved" eq "$(rk Klass-mode focusPolicy)" FocusUnderMouse
klass-mode plasma --no-osd; sleep 1
plasma_state "after restart"
fi
grp tail
if [ "$GON" = 1 ]; then
echo "-- uninstall"
klass-mode klass --no-osd; sleep 1
(cd "$repo" && sh tools/uninstall.sh --yes </dev/null >"$HOME/uninstall.log" 2>&1); tail -2 "$HOME/uninstall.log"
sleep 1
dump >"$HOME/after.txt"
check "uninstall: kwinrc as before install" diff_show "$HOME/before.txt" "$HOME/after.txt"
diff "$HOME/before.txt" "$HOME/after.txt"
check "uninstall: klass-mode removed" test ! -e "$HOME/.local/bin/klass-mode"
for t in klass-mode klass-update niri2klass; do
    check "uninstall: man page and completions of $t removed" sh -c "! test -e '$datadir/man/man1/$t.1' && ! test -e '$datadir/bash-completion/completions/$t' && ! test -e '$datadir/zsh/site-functions/_$t' && ! test -e '$HOME/.config/fish/completions/$t.fish'"
done
check "uninstall: desktop file removed" test ! -e "$HOME/.local/share/applications/klass-mode.desktop"
check "uninstall: PATH files removed" sh -c '! test -e "$1" && ! test -e "$2"' - "$HOME/.config/environment.d/klass-path.conf" "$HOME/.config/plasma-workspace/env/klass-path.sh"
check "uninstall: script not loaded" script_off
check "uninstall: klass_motion unloaded" not_loaded klass_motion
check "uninstall: slide loaded" is_loaded slide
echo "-- store edition (script only, no compiled effects), issue 133: Plasma's Overview survives a new login"
rm -rf "$HOME/lightpkg"; cp -r "$repo/package" "$HOME/lightpkg"
sed -i 's#readonly property bool light: false#readonly property bool light: true#' "$HOME/lightpkg/contents/ui/Edition.qml"
kpackagetool6 --type=KWin/Script --install "$HOME/lightpkg" >/dev/null 2>&1 || kpackagetool6 --type=KWin/Script --upgrade "$HOME/lightpkg" >/dev/null 2>&1
w Plugins klassEnabled true; w Script-klass hotkeyOverlaySkipAtStartup true
relogin
sleep 14
check "store edition: script loaded after a new login" script_on
check "store edition: no compiled overview effect" not_loaded klass_overview
check "store edition: Plasma's Overview is still loaded 14 s after the login" is_loaded overview
qdbus6 org.kde.kglobalaccel /component/kwin org.kde.kglobalaccel.Component.invokeShortcut Overview >/dev/null 2>&1; sleep 2
check "store edition: Plasma's Overview shortcut opens it" sh -c "qdbus6 org.kde.KWin /Effects org.kde.kwin.Effects.activeEffects 2>/dev/null | grep -qx overview"
qdbus6 org.kde.kglobalaccel /component/kwin org.kde.kglobalaccel.Component.invokeShortcut Overview >/dev/null 2>&1; sleep 1
w Plugins klassEnabled false; qdbus6 org.kde.KWin /Scripting org.kde.kwin.Scripting.unloadScript klass >/dev/null 2>&1
kpackagetool6 --type=KWin/Script --remove klass >/dev/null 2>&1; sleep 1
echo "-- migration of a 0.10.5 install"
w Windows FocusPolicy ClickToFocus; w Windows RollOverDesktops false; w Desktops Rows 3
kwriteconfig6 --file kwinrc --group Klass-install --key modeSwitch --delete
w Klass-install focusPolicyBefore FocusUnderMouse; w Klass-install rollOverBefore true; w Klass-install effectsEnabled done
w Plugins slideEnabled false; w Plugins fadeEnabled false; w Plugins klass_motionEnabled true; w Plugins klassEnabled true
(cd "$repo" && sh tools/install.sh </dev/null >"$HOME/install2.log" 2>&1); sleep 3; relogin
check "migrated: Plasma effect keys gone" eq "$(rk Plugins slideEnabled)$(rk Plugins fadeEnabled)$(rk Plugins klass_motionEnabled)" ""
check "migrated: focus policy moved" eq "$(rk Klass-mode focusPolicy)" FocusUnderMouse
check "migrated: rollover moved" eq "$(rk Klass-mode rollOver)" true
check "migrated: old keys gone" eq "$(rk Klass-install focusPolicyBefore)$(rk Klass-install rollOverBefore)" ""
check "migrated: klass mode" script_on
klass-mode plasma --no-osd; sleep 1
check "migrated: plasma restores focus policy" eq "$(rk Windows FocusPolicy)" FocusUnderMouse
check "migrated: plasma restores rollover" eq "$(rk Windows RollOverDesktops)" true
echo "-- settings backup: a script removal in System Settings loses [Script-klass], install.sh brings it back"
backup=$HOME/.config/klass-settings-backup
fi
bk() { kreadconfig6 --file "$backup" --group Script-klass --key "$1"; }
if [ "$GON" = 1 ]; then
klass-mode klass --no-osd; sleep 3
w Script-klass animationsSlowdown 2.5; w Script-klass gestureScroll false
qdbus6 org.kde.KWin /KWin org.kde.KWin.reconfigure >/dev/null 2>&1; sleep 3
check "backup: written while Klass runs" eq "$(bk animationsSlowdown)" 2.5
check "backup: has every key" eq "$(bk gestureScroll)" false
kpackagetool6 --type=KWin/Script --remove klass >/dev/null 2>&1
echo "     after the removal: [Script-klass] has $(awk '/^\[/{g=($0=="[Script-klass]");next} g&&NF' "$HOME/.config/kwinrc" | wc -l) lines"
kwriteconfig6 --file kwinrc --group Script-klass --delete-group >/dev/null 2>&1 || true
sed -i '/^\[Script-klass\]/,/^$/d' "$HOME/.config/kwinrc"
qdbus6 org.kde.KWin /KWin org.kde.KWin.reconfigure >/dev/null 2>&1; sleep 3
check "backup: kept when the group is gone" eq "$(bk animationsSlowdown)" 2.5
check "backup: group really gone" eq "$(rk Script-klass animationsSlowdown)" ""
(cd "$repo" && sh tools/install.sh </dev/null >"$HOME/install3.log" 2>&1); grep "Restored" "$HOME/install3.log"
check "backup: install says it restored" grep -q "^Restored [0-9]* Klass settings from " "$HOME/install3.log"
check "backup: setting is back" eq "$(rk Script-klass animationsSlowdown)" 2.5
check "backup: second setting is back" eq "$(rk Script-klass gestureScroll)" false
(cd "$repo" && sh tools/install.sh </dev/null >"$HOME/install4.log" 2>&1)
check "backup: no restore when kwinrc has settings" sh -c '! grep -q "^Restored" "$HOME/install4.log"'
# a deliberate reset: the settings page removes the backup, then nothing is restored
# the group goes first: an effect that reloads kwinrc in between would write the backup again from the old group
sed -i '/^\[Script-klass\]/,/^$/d' "$HOME/.config/kwinrc"; sleep 3; rm -f "$backup"
(cd "$repo" && sh tools/install.sh </dev/null >"$HOME/install5.log" 2>&1)
check "backup: no backup, no restore" eq "$(rk Script-klass animationsSlowdown)" ""
w Script-klass animationsSlowdown 3; qdbus6 org.kde.KWin /KWin org.kde.KWin.reconfigure >/dev/null 2>&1; sleep 3
check "backup: written again" eq "$(bk animationsSlowdown)" 3
echo "-- automatic updates: --no-updates / --updates, and the question (Enter = yes)"
(cd "$repo" && sh tools/install.sh --no-updates </dev/null >"$HOME/install6.log" 2>&1)
check "updates: --no-updates turns them off" test -e "$HOME/.local/share/klass/updates-off"
(cd "$repo" && sh tools/install.sh </dev/null >"$HOME/install7.log" 2>&1)
check "updates: a later install without a flag keeps them off" test -e "$HOME/.local/share/klass/updates-off"
(cd "$repo" && sh tools/install.sh --updates </dev/null >"$HOME/install8.log" 2>&1)
check "updates: --updates turns them on" test ! -e "$HOME/.local/share/klass/updates-off"
if command -v script >/dev/null 2>&1; then
    (cd "$repo" && printf 'y\nn\nn\n' | script -qec "sh tools/install.sh" /dev/null >"$HOME/install9.log" 2>&1)
    check "updates: the question asks" grep -q "Turn on automatic updates? \[Y/n\]" "$HOME/install9.log"
    check "updates: answering n turns them off" test -e "$HOME/.local/share/klass/updates-off"
    (cd "$repo" && printf 'y\n\nn\n' | script -qec "sh tools/install.sh" /dev/null >"$HOME/install10.log" 2>&1)
    check "updates: Enter turns them on" test ! -e "$HOME/.local/share/klass/updates-off"
fi
(cd "$repo" && sh tools/uninstall.sh --yes --purge </dev/null >"$HOME/uninstall2.log" 2>&1)
check "uninstall --purge: backup removed" test ! -e "$backup"
stop_kwin
fi
grp end
echo "shard ${KLASS_SHARD:-all}: $okc ok, $fail FAIL"
cp "$HOME/kwin.log" "$repo/kwin-shard-${KLASS_SHARD:-all}.log" 2>/dev/null
echo "failures: $fail"
exit $fail
