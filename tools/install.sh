#!/bin/sh
# Installs or updates Klass on this machine. Run it from the extracted release (klass_X.tar.gz) or a git checkout:
#   ./install.sh
# It builds the compiled KWin effects against the KWin you have installed (so run it again after a KWin
# update), installs the Klass script for your user (and the klass_animations effect if the build fails) and the
# klass-mode switch (Meta+Ctrl+Shift+K), and starts in Klass mode. Plasma's own settings stay as they are in kwinrc.
# If the build fails, Klass still works: it draws its rings itself.
# The effects go into ~/.local/lib/qt6/plugins on every distro and are made visible to KWin with QT_PLUGIN_PATH (a new
# login is needed once), so Klass can rebuild them without sudo when KWin changes. sudo is only used to install the build
# packages and to remove effects an older install put into the system plugin folder.
# On atomic distros (Kinoite, Bazzite, Aurora, Kalpa, KDE Linux; /usr is read-only) no sudo is needed at all: the
# effects are built in a toolbox/distrobox container called klass-build.
# It also installs klass-update (daily release check, rebuild of the effects after a KWin update; klass-update off stops it)
# and asks whether to turn it on, and adds ~/.local/bin to the session's PATH so every shell finds klass-mode and klass-update.
# It lists what it is going to do and asks first, and asks to log out at the end when KWin needs a new session.
#   ./install.sh --no-build    skip the compiled effects
#   ./install.sh --yes         no questions (automatic updates stay as they were: on for a first install)
#   ./install.sh --updates / --no-updates   turn automatic updates on / off without asking
#   ./install.sh --no-sudo     never use sudo; exit 4 if it would be needed (what klass-update runs)
#   ./install.sh --effects-only   only rebuild the effects for the current KWin (what klass-update runs after a KWin update)
# On NixOS it only points to the flake (README, "NixOS"). KLASS_SKIP_SYSTEM_CHECKS=1 builds there by hand anyway, inside
# nix develop (or nix-shell) in a git checkout after make package: no /usr checks, the effects and shaders go under
# ~/.local and klass-update is left out (KLASS_NIXOS=1 or 0 overrides the NixOS guess).
set -e

# KLASS-ESCAPE-HELPERS-BEGIN
# Managed paths end up in systemd units, environment files and shell snippets: refuse control characters/newlines.
reject_bad_path() {
    case $1 in
        *"$nl"* | *[[:cntrl:]]*) echo "install.sh: managed path contains control characters; refusing: $1" >&2; exit 1 ;;
    esac
}
nl='
'
case ${HOME:-} in '' | /) echo "install.sh: HOME is not set to a usable directory" >&2; exit 1 ;; esac
reject_bad_path "$HOME"
for _p in "${XDG_DATA_HOME:-}" "${XDG_CONFIG_HOME:-}" "${XDG_CACHE_HOME:-}" "${XDG_STATE_HOME:-}"; do
    [ -z "$_p" ] || reject_bad_path "$_p"
done
# single-quote for /bin/sh snippets (paths with spaces, quotes, $, ...)
shell_quote() {
    printf "'%s'" "$(printf '%s' "$1" | sed "s/'/'\\\\''/g")"
}
# a value for systemd environment.d: plain when safe (keeps simple paths readable), quoted otherwise
env_file_value() {
    case $1 in
        *[!A-Za-z0-9_./:@+-]*)
            printf '"%s"' "$(printf '%s' "$1" | sed 's/[\\"$`]/\\&/g')" ;;
        *) printf '%s' "$1" ;;
    esac
}
# one ExecStart argument for a systemd unit
systemd_quote() {
    printf '"%s"' "$(printf '%s' "$1" | sed 's/\\/\\\\/g; s/"/\\"/g; s/%/%%/g; s/[$]/$$/g')"
}
# a path value in a systemd unit (PathChanged=): escape specifier '%' characters
unit_path() {
    printf '%s' "$1" | sed 's/%/%%/g'
}
# a replacement string for sed s#...#...#
sed_escape_repl() {
    printf '%s' "$1" | sed 's/[\\&#]/\\&/g'
}
# a quoted argument in a Desktop Entry Exec line
desktop_exec_arg() {
    printf '"%s"' "$(printf '%s' "$1" | sed 's/[\\"`$]/\\&/g')"
}
# KLASS-ESCAPE-HELPERS-END


nixos=false
case ${KLASS_NIXOS:-auto} in
    1) nixos=true ;;
    0) ;;
    *) { [ -e /etc/NIXOS ] || [ -e /run/current-system ]; } && nixos=true ;;
esac
if $nixos && [ "${KLASS_SKIP_SYSTEM_CHECKS:-}" != 1 ]; then
    echo "install.sh: this is NixOS, where Klass is installed from its flake: it builds the effects against your KWin"
    echo "and again after every KWin update. See https://github.com/NJMRgit/klass#nixos"
    echo "To build it by hand anyway (in nix develop in a git checkout, after make package): KLASS_SKIP_SYSTEM_CHECKS=1 ./install.sh"
    exit 1
fi

here=$(cd "$(dirname "$0")" && pwd)
root=$here
[ -d "$root/package" ] || root=$(dirname "$here")
# the file of the tarball (next to this script) or of the git checkout (tools/)
src_file() { if [ -e "$here/$1" ]; then echo "$here/$1"; else echo "$root/tools/$1"; fi; }
# a directory/file at the root of the release or of the git checkout (darkly-fork/, ...)
root_file() { if [ -e "$here/$1" ]; then echo "$here/$1"; else echo "$root/$1"; fi; }

# the version this install shows (About page, klass-update, klass-mode): the metadata.json one, plus +git.<sha> for a git
# checkout that is not exactly the release tag (the tracked metadata.json only changes when a release is made, so a commit
# after 1.3 would say 1.3). The release copy kept for klass-update has no .git: it keeps what was stamped into it.
# klass-update strips the "+..." part wherever it compares versions.
# git_build_version ROOT: prints the version
# KLASS-VERSION-BEGIN
git_build_version() {
    _gv=$(sed -n 's/.*"Version": *"\([^"]*\)".*/\1/p' "$1/package/metadata.json" 2>/dev/null | head -1)
    _gb=${_gv%%+*}
    if [ -n "$_gb" ] && [ -e "$1/.git" ] && command -v git >/dev/null 2>&1; then
        _gs=$(git -C "$1" rev-parse --short=7 HEAD 2>/dev/null) || _gs=
        if [ -n "$_gs" ] && ! git -C "$1" tag --points-at HEAD 2>/dev/null | grep -qx "v$_gb"; then
            _gv=$_gb+git.$_gs
        fi
    fi
    printf '%s\n' "$_gv"
}
# KLASS-VERSION-END
build_version=$(git_build_version "$root")
# set_script_version FILE: writes build_version into a copy of metadata.json (never into the tracked one)
set_script_version() {
    [ -n "$build_version" ] && [ -f "$1" ] && sed -i "s/\"Version\": *\"[^\"]*\"/\"Version\": \"$build_version\"/" "$1"
    return 0
}
[ -d "$root/package" ] || { echo "install.sh: can't find the package/ directory next to this script" >&2; exit 1; }
# GitHub's "Source code" downloads and git clones don't have the built script, settings or settings page
for f in contents/code/main.js contents/config/main.xml contents/ui/config.ui; do
    if [ ! -f "$root/package/$f" ]; then
        echo "install.sh: this is Klass's source code, not a release (package/$f is missing)." >&2
        echo "Download klass_<version>.tar.gz from https://github.com/NJMRgit/klass/releases (not \"Source code\")," >&2
        echo "or build it first with: make package" >&2
        exit 1
    fi
done
effect=$root/effect
cpp=$root/effect-cpp
darkly=$(root_file darkly-fork)
build=true
asked_no_build=false
yes=false
nosudo=false
effects_only=false
updates=
want_pillow=false
want_openrgb=false
want_we10x=false
want_matugen=false
we10x_commit=ee2475ecbd35bb5b9f28407a21ce1c005b4db663
for arg in "$@"; do
    case $arg in
        --no-build) build=false; asked_no_build=true ;;
        --yes) yes=true ;;
        --no-sudo) nosudo=true ;;
        --updates) updates=on ;;
        --no-updates) updates=off ;;
        --effects-only) effects_only=true; yes=true ;;
        *) echo "install.sh: unknown option $arg" >&2; exit 2 ;;
    esac
done

SUDO=sudo
[ "$(id -u)" = 0 ] && SUDO=

# ---- progress bar ---------------------------------------------------------------------------------------
# On a terminal one line is redrawn in place for the whole install; anywhere else (pipes, CI) there are plain
# one-line step messages. Everything the build and the installers print goes to $log; if a step fails the end of
# it is shown.
bar=false
[ -t 1 ] && [ "${TERM:-dumb}" != dumb ] && bar=true
cols=80
if $bar; then
    cols=$(tput cols 2>/dev/null) || cols=
    case $cols in ''|*[!0-9]*) cols=$(stty size 2>/dev/null | cut -d' ' -f2) ;; esac
    case $cols in ''|*[!0-9]*|0) cols=80 ;; esac
fi
barw=20
builddir=${XDG_CACHE_HOME:-$HOME/.cache}/klass-build
log=$builddir/log.txt

bar_clear() { if $bar; then printf '\r\033[K'; fi; return 0; }
sys_old_file=
locale_tmp=
release_tmp=
trap 'bar_clear; [ -z "${sys_old_file:-}" ] || rm -f -- "$sys_old_file"; [ -z "${locale_tmp:-}" ] || rm -rf -- "$locale_tmp"; [ -z "${release_tmp:-}" ] || rm -rf -- "$release_tmp"' EXIT
trap 'exit 130' INT TERM
# bar_draw PERCENT LABEL: [#########...........]  45%  label
bar_draw() {
    n=$(($1 * barw / 100)) f= e= i=0
    while [ $i -lt $barw ]; do
        if [ $i -lt $n ]; then f=$f#; else e=$e.; fi
        i=$((i + 1))
    done
    max=$((cols - barw - 9))
    [ "$max" -ge 12 ] || max=12
    l=$2
    if [ ${#l} -gt $max ]; then l="$(printf '%s' "$l" | cut -c1-$((max - 3)))..."; fi
    printf '\r\033[K[%s%s] %3d%%  %s' "$f" "$e" "$1" "$l"
}
# step PERCENT LABEL: a new phase (the bar, or one plain line)
step() { if $bar; then bar_draw "$1" "$2"; else echo "$2 ..."; fi; return 0; }
# tick PERCENT LABEL: progress inside a phase (the bar only)
tick() { if $bar; then bar_draw "$1" "$2"; fi; return 0; }
bar_done() { if $bar; then bar_draw 100 Done; echo; fi; return 0; }
# the end of the log, when something failed
fail_log() {
    bar_clear
    if [ -s "$log" ]; then
        echo "--- last lines of $log ---" >&2
        tail -n 30 "$log" >&2
        echo "--- full log: $log ---" >&2
    fi
}
# q COMMAND: with the bar the output goes to the log instead of the screen
q() { if $bar; then "$@" >>"$log" 2>&1; else "$@"; fi; }
# qx COMMAND: q, and stop with the end of the log if it fails
qx() { rc=0; q "$@" || rc=$?; if [ $rc -ne 0 ]; then fail_log; exit $rc; fi; return 0; }
# run_build ON COMMAND...: runs COMMAND with its output in the log. make prints "[ 45%]", ninja "[12/40]": those
# drive the bar (10..85 %) and the target name is the label. ON=0: only start after a KLASS-PHASE build line (the
# container script prints KLASS-PHASE deps/configure/build/install lines). Succeeds if COMMAND did.
run_build() {
    on=$1; shift
    rcf=$builddir/rc
    rm -f "$rcf"
    {
        export NINJA_STATUS='[%f/%t] '
        if "$@" 2>&1; then echo 0 >"$rcf"; else echo $? >"$rcf"; fi
    } | tee -a "$log" | awk -v on="$on" '
        function emit(p, l,   s) { s = p "|" l; if (s != last) { print s; fflush(); last = s } }
        BEGIN { name = ""; if (on) emit(10, "Building the effects") }
        /^KLASS-PHASE / {
            on = 0
            if ($2 == "deps") emit(4, "Installing the build packages in the container")
            else if ($2 == "configure") emit(8, "Configuring the build")
            else if ($2 == "build") { on = 1; emit(10, "Building the effects") }
            else if ($2 == "install") emit(86, "Collecting the effects")
            next
        }
        on {
            if (match($0, /[A-Za-z0-9_]+\.dir\//)) name = substr($0, RSTART, RLENGTH - 5)
            else if (match($0, /target [A-Za-z0-9_]+/)) name = substr($0, RSTART + 7, RLENGTH - 7)
            else if (match($0, /[A-Za-z0-9_]+\.so/)) name = substr($0, RSTART, RLENGTH - 3)
            sub(/_autogen.*$/, "", name)
            pct = -1
            if ($0 ~ /^\[ *[0-9]+%\]/) { t = $0; sub(/^\[ */, "", t); sub(/%\].*/, "", t); pct = t + 0 }
            else if ($0 ~ /^\[[0-9]+\/[0-9]+\]/) {
                t = $0; sub(/^\[/, "", t); sub(/\].*/, "", t); split(t, a, "/")
                if (a[2] > 0) pct = a[1] * 100 / a[2]
            }
            if (pct >= 0) emit(10 + int(pct * 75 / 100), "Building the effects" (name != "" ? " (" name ")" : ""))
        }' | while IFS='|' read -r p l; do tick "$p" "$l"; done
    [ "$(cat "$rcf" 2>/dev/null)" = 0 ]
}

# qdbus is called qdbus6 (Arch, Kubuntu), qdbus-qt6 (Fedora, openSUSE) or lives only in Qt's own bin dir
qdbus=
for c in qdbus6 qdbus-qt6 qdbus; do
    command -v "$c" >/dev/null 2>&1 && { qdbus=$c; break; }
done
if [ -z "$qdbus" ]; then
    for c in /usr/lib*/qt6/bin/qdbus* /usr/lib/*/qt6/bin/qdbus*; do
        [ -x "$c" ] && { qdbus=$c; break; }
    done
fi
qd() { if [ -n "$qdbus" ]; then "$qdbus" "$@"; else return 127; fi; }

# atomic distro: /usr is read-only and there is no compiler on the host (KLASS_ATOMIC=1 or 0 overrides the guess)
atomic=false
case ${KLASS_ATOMIC:-auto} in
    1) atomic=true ;;
    0) ;;
    *)
        [ -e /run/ostree-booted ] && atomic=true
        case ",$(findmnt -T /usr -no OPTIONS 2>/dev/null)," in *,ro,*) atomic=true ;; esac
        case " $(. /etc/os-release 2>/dev/null; echo "$ID $VARIANT_ID $ID_LIKE") " in
            *" kinoite "*|*" bazzite "*|*" aurora "*|*" kalpa "*|*" kde-linux "*|*" kdelinux "*|*" opensuse-microos "*|*" microos "*) atomic=true ;;
        esac
        ;;
esac
$nixos && atomic=false

# where Qt (and so KWin) looks for plugins: /usr/lib/qt6/plugins, /usr/lib64/qt6/plugins, /usr/lib/x86_64-linux-gnu/qt6/plugins ...
qt_plugins() {
    for c in qtpaths6 qtpaths-qt6 qmake6 qmake-qt6 qtpaths qmake; do
        command -v "$c" >/dev/null 2>&1 || continue
        d=$("$c" -query QT_INSTALL_PLUGINS 2>/dev/null) || d=
        [ -d "$d" ] || d=$("$c" --query QT_INSTALL_PLUGINS 2>/dev/null) || d=
        [ -d "$d" ] && { echo "$d"; return; }
    done
}
plugindir=$(qt_plugins)
if [ -z "$plugindir" ]; then
    for c in /usr/lib*/qt6/plugins /usr/lib/*/qt6/plugins; do
        [ -d "$c/kwin" ] && { plugindir=$c; break; }
    done
fi
# the system plugin folder only matters for effects an older install put there
sysplugindir=$plugindir
plugindir=$HOME/.local/lib/qt6/plugins
$atomic && SUDO=
effectdir=$plugindir/kwin/effects/plugins
kcmdir=$plugindir/plasma/kcms/systemsettings
# the package a system file belongs to (the AUR's kwin-klass, a distro package), empty when none: such files are not ours to delete
pkg_owner() {
    if command -v pacman >/dev/null 2>&1; then
        pacman -Qqo "$1" 2>/dev/null || true
    elif command -v rpm >/dev/null 2>&1; then
        rpm -qf --qf '%{NAME}\n' "$1" 2>/dev/null | grep -v ' ' || true
    elif command -v dpkg >/dev/null 2>&1; then
        dpkg -S "$1" 2>/dev/null | cut -d: -f1 || true
    fi
}
# effects and shaders of an older install in the system folders (removed once, with sudo; two copies would load twice)
sys_old=
sys_found=$(mktemp) || { echo "install.sh: cannot create temporary file" >&2; exit 1; }
if ! $atomic && ! $nixos; then
    find "$sysplugindir/kwin/effects/plugins" "$sysplugindir/kwin/effects/configs" /usr/lib/qt6/plugins/kwin/effects /usr/lib64/qt6/plugins/kwin/effects /usr/lib/*/qt6/plugins/kwin/effects /usr/share/kwin/shaders /usr/local/share/kwin/shaders \( -name 'klass_*' -o -name 'kcm_klass.so' -o -name 'glassfix.so' -o -name 'kwin4_effect_shapecorners.so' -o -name 'kwin_glassfix_config.so' -o -name 'kwin_shapecorners_config.so' -o -name 'shapecorners.frag' -o -name 'shapecorners_core.frag' \) 2>/dev/null | sort -u >"$sys_found" || true
fi
sys_pkgs=
if [ -s "$sys_found" ]; then
    sys_old_file=$(mktemp) || { rm -f "$sys_found"; echo "install.sh: cannot create temporary file" >&2; exit 1; }
    while IFS= read -r f; do
        [ -n "$f" ] || continue
        owner=$(pkg_owner "$f")
        if [ -n "$owner" ]; then
            case " $sys_pkgs " in *" $owner "*) ;; *) sys_pkgs="${sys_pkgs:+$sys_pkgs }$owner" ;; esac
        else
            printf '%s\n' "$f" >>"$sys_old_file"
        fi
    done <"$sys_found"
    sys_old=$(cat "$sys_old_file")
fi
rm -f "$sys_found"
[ -z "$sys_pkgs" ] || echo "install.sh: Klass's effects are also installed by the package $sys_pkgs; they are left alone, remove the package so the effects don't load twice." >&2

# which package manager line installs the build dependencies
distro=
[ -r /etc/os-release ] && distro=$(. /etc/os-release; echo "$ID $ID_LIKE")
dep_hint() {
    $nixos && { echo "nix develop (or nix-shell) in a git checkout of Klass, then KLASS_SKIP_SYSTEM_CHECKS=1 ./install.sh"; return; }
    case " $distro " in
        *" arch "*|*" cachyos "*|*" manjaro "*|*" endeavouros "*)
            echo "sudo pacman -S --needed base-devel cmake extra-cmake-modules kwin kdecoration libepoxy qt6-base qt6-tools qt6-declarative kconfig kconfigwidgets kcmutils kcoreaddons kglobalaccel kguiaddons ki18n kxmlgui kwindowsystem kpackage wayland libdrm vulkan-headers kcolorscheme kiconthemes kirigami frameworkintegration" ;;
        *" fedora "*|*" rhel "*)
            echo "sudo dnf install cmake gcc-c++ make extra-cmake-modules kwin-devel kdecoration-devel kf6-kconfig-devel kf6-kconfigwidgets-devel kf6-kcmutils-devel kf6-kcoreaddons-devel kf6-kglobalaccel-devel kf6-kguiaddons-devel kf6-ki18n-devel kf6-kxmlgui-devel libepoxy-devel libdrm-devel vulkan-headers qt6-qtbase-devel qt6-qttools-devel qt6-qtdeclarative-devel kf6-kpackage" ;;
        *" suse "*|*" opensuse "*|*" opensuse-tumbleweed "*)
            echo "sudo zypper install cmake gcc-c++ make kf6-extra-cmake-modules kwin6-devel kdecoration6-devel kf6-kconfig-devel kf6-kconfigwidgets-devel kf6-kcmutils-devel kf6-kcoreaddons-devel kf6-kglobalaccel-devel kf6-kguiaddons-devel kf6-ki18n-devel kf6-kxmlgui-devel libepoxy-devel libdrm-devel vulkan-headers qt6-base-devel qt6-uitools-devel qt6-declarative-devel kf6-kwindowsystem-devel qt6-tools-qdbus kf6-kpackage kwin6" ;;
        *" debian "*|*" ubuntu "*|*" neon "*)
            echo "sudo apt install build-essential cmake extra-cmake-modules kwin-dev libkdecorations3-dev libkf6config-dev libkf6configwidgets-dev libkf6kcmutils-dev libkf6coreaddons-dev libkf6globalaccel-dev libkf6i18n-dev libkf6xmlgui-dev libkf6package-dev libepoxy-dev libdrm-dev libvulkan-dev libxcb-shape0-dev pkgconf qt6-base-dev qt6-tools-dev qt6-declarative-dev kpackagetool6 qdbus-qt6" ;;
        *" nixos "*)
            echo "use nix develop or nix-shell in the repo (flake.nix / shell.nix provided)" ;;
        *) echo "install cmake, a C++ compiler, extra-cmake-modules, the KWin and KDecoration development packages, KF6 Config, ConfigWidgets, KCMUtils, CoreAddons, GuiAddons, KDecoration3, libepoxy, the Vulkan headers and Qt6 base and UiTools development files" ;;
    esac
}

# the effects build against KWin 6.6, 6.7 and 6.8 (the paint hooks differ, effect-cpp/common/KwinCompat.h); an older KWin keeps the script and the script effect
kwinver=
# in a nix shell the KWin development files are in one of the (NIXPKGS_)CMAKE_PREFIX_PATH folders
nixkwin=
if $nixos; then
    oldifs=$IFS; IFS=:
    for c in ${NIXPKGS_CMAKE_PREFIX_PATH:-} ${CMAKE_PREFIX_PATH:-}; do
        [ -f "$c/lib/cmake/KWin/KWinConfigVersion.cmake" ] && { nixkwin=$c/lib/cmake/KWin; break; }
    done
    IFS=$oldifs
fi
for c in ${nixkwin:+"$nixkwin/KWinConfigVersion.cmake"} /usr/lib*/cmake/KWin/KWinConfigVersion.cmake /usr/lib/*/cmake/KWin/KWinConfigVersion.cmake; do
    [ -f "$c" ] && { kwinver=$(sed -n 's/^set(PACKAGE_VERSION "\(.*\)")/\1/p' "$c" | head -1); break; }
done
# on an atomic host there are no KWin headers; ask the running KWin
if [ -z "$kwinver" ] && $atomic; then
    kwinver=$({ kwin_wayland --version 2>/dev/null || /usr/bin/kwin_wayland --version 2>/dev/null; } | sed -n 's/^kwin[a-z_]* \([0-9][0-9.]*\).*/\1/p' | head -1)
fi
if [ -n "$kwinver" ] && [ "$(printf '%s\n6.6.0\n' "$kwinver" | sort -V | head -1)" != 6.6.0 ]; then
    echo "KWin $kwinver is older than 6.6 (Plasma 6.6): skipping the compiled effects; Klass draws its rings itself." >&2
    build=false
fi

# KDE Linux (and any atomic image) that already ships the compiler, cmake and the headers of its own KWin: build right here.
# The toolbox container has the distro's KWin (Arch's), never the git KWin of KDE Linux, and an effect built for another KWin
# is refused by the 153 check; the headers on the host are exactly the running KWin's. Only taken when they say the same version.
hostbuild=false
if $atomic && $build && [ -d "$cpp" ] && ! $nixos && [ "${KLASS_HOSTBUILD:-auto}" != 0 ]; then
    hostver=
    for c in /usr/lib*/cmake/KWin/KWinConfigVersion.cmake /usr/lib/*/cmake/KWin/KWinConfigVersion.cmake; do
        [ -f "$c" ] && { hostver=$(sed -n 's/^set(PACKAGE_VERSION "\(.*\)")/\1/p' "$c" | head -1); break; }
    done
    runver=$({ kwin_wayland --version 2>/dev/null || /usr/bin/kwin_wayland --version 2>/dev/null; } | sed -n 's/^kwin[a-z_]* \([0-9][0-9.]*\).*/\1/p' | head -1)
    if [ -n "$hostver" ] && [ "$hostver" = "${runver:-$hostver}" ] && [ -d /usr/share/ECM ] &&
        [ -f /usr/include/kwin/effect/effecthandler.h ] && [ -f /usr/include/epoxy/gl.h ] &&
        command -v cmake >/dev/null 2>&1 && { command -v g++ >/dev/null 2>&1 || command -v c++ >/dev/null 2>&1; }; then
        hostbuild=true
        atomic=false
        kwinver=$hostver
    fi
fi

# no host headers, so the toolbox would be used; but a KWin x.y.80 or higher is a development build (KDE Linux runs KWin from KDE
# git) that no distro container has (Arch's is 6.8.4 while KDE Linux runs 6.8.80): skip at once instead of after a 1 GB download
if $atomic && $build && [ -d "$cpp" ] && [ -n "$kwinver" ] && [ "${kwinver##*.}" -ge 80 ] 2>/dev/null &&
    case " $distro " in *" kde-linux "*|*" kdelinux "*|*" arch "*) true ;; *) false ;; esac; then
    echo "KWin $kwinver is a development build and this system has no headers for it (no container has them either): skipping the compiled effects; Klass draws its rings itself." >&2
    build=false
fi

# the KWin the effects are built for, as recorded for klass-update (the running binary's version, else the headers')
running_kwin() {
    v=$({ kwin_wayland --version 2>/dev/null || /usr/bin/kwin_wayland --version 2>/dev/null; } | sed -n 's/^kwin[a-z_]* \([0-9][0-9.]*\).*/\1/p' | head -1)
    echo "${v:-$kwinver}"
}

tty=false
[ -r /dev/tty ] && (: </dev/tty) 2>/dev/null && tty=true

# the container the effects are built in on atomic distros: toolbox for Fedora-based ones, distrobox for the rest
box=klass-build
boxtool=
boximage=
if $atomic && $build && [ -d "$cpp" ]; then
    . /etc/os-release 2>/dev/null || true
    case " $distro " in
        *" fedora "*|*" rhel "*) boxfamily=fedora; boximage=registry.fedoraproject.org/fedora-toolbox:${VERSION_ID:-rawhide} ;;
        *" suse "*|*" opensuse "*|*" opensuse-tumbleweed "*|*" kalpa "*|*" microos "*) boxfamily=suse; boximage=registry.opensuse.org/opensuse/distrobox:latest ;;
        *" arch "*|*" kde-linux "*|*" kdelinux "*) boxfamily=arch; boximage=quay.io/toolbx/arch-toolbox:latest ;;
        *) boxfamily= ;;
    esac
    if [ "$boxfamily" = fedora ] && command -v toolbox >/dev/null 2>&1; then boxtool=toolbox
    elif command -v distrobox >/dev/null 2>&1; then boxtool=distrobox
    elif command -v toolbox >/dev/null 2>&1; then boxtool=toolbox
    fi
fi

if [ -n "${KLASS_BUILD_CMD:-}" ]; then boxtool=custom; fi
find_missing() {
    _m=
    if $atomic && $build && [ -d "$cpp" ]; then
        [ -n "$boxtool" ] || _m="$_m toolbox-or-distrobox"
        [ -n "$boximage" ] || [ -n "${KLASS_BUILD_CMD:-}" ] || _m="$_m a-known-distro-image"
        [ -n "$kwinver" ] || _m="$_m the-KWin-version"
    elif $build && [ -d "$cpp" ] && $nixos; then
        # nothing is in /usr: the nix shell has the build packages; an effect built for another KWin can crash it
        command -v cmake >/dev/null 2>&1 || _m="$_m cmake"
        command -v g++ >/dev/null 2>&1 || command -v c++ >/dev/null 2>&1 || _m="$_m a-C++-compiler"
        if [ -z "$nixkwin" ]; then
            _m="$_m kwin-headers(run-it-in-nix-develop)"
        else
            running=$({ kwin_wayland --version 2>/dev/null; } | sed -n 's/^kwin[a-z_]* \([0-9][0-9.]*\).*/\1/p' | head -1)
            [ -z "$running" ] || [ "$running" = "$kwinver" ] || _m="$_m a-shell-with-your-KWin($kwinver-in-the-shell,$running-running)"
        fi
    elif $build && [ -d "$cpp" ]; then
        command -v cmake >/dev/null 2>&1 || _m="$_m cmake"
        command -v g++ >/dev/null 2>&1 || command -v c++ >/dev/null 2>&1 || _m="$_m a-C++-compiler"
        [ -d /usr/share/ECM ] || _m="$_m extra-cmake-modules"
        [ -f /usr/include/kwin/effect/effecthandler.h ] || _m="$_m kwin-headers"
        [ -f /usr/include/epoxy/gl.h ] || _m="$_m libepoxy"
        # KWin 6.8's CMake files need the Vulkan headers
        for c in /usr/lib*/cmake/KWin/KWinConfig.cmake /usr/lib/*/cmake/KWin/KWinConfig.cmake; do
            [ -f "$c" ] || continue
            grep -q Vulkan "$c" && [ ! -f /usr/include/vulkan/vulkan.h ] && _m="$_m vulkan-headers"
            break
        done
    fi
    printf '%s\n' "$_m"
}
missing=$(find_missing)
# effects of an earlier install: KWin keeps the loaded ones until the next login
old_effects=$(find "$effectdir" -name 'klass_*.so' 2>/dev/null | head -1)
[ -n "$sys_old" ] && old_effects=$sys_old
data=${XDG_DATA_HOME:-$HOME/.local/share}

# klass-update runs with --no-sudo: when this install would need sudo it stops before changing anything
if $nosudo && $build && [ -d "$cpp" ] && [ -n "$missing$sys_old" ]; then
    [ -z "$missing" ] || echo "install.sh: needs the build packages (missing:$missing); run install.sh yourself once to install them." >&2
    [ -z "$sys_old" ] || echo "install.sh: effects of an older Klass sit in the system folders; run install.sh yourself once to move them (sudo)." >&2
    exit 4
fi
$effects_only && ! $build && exit 0

# ---- what is going to happen ---------------------------------------------------------------------------
if [ -d "$data/kwin/scripts/klass" ]; then echo "This updates Klass. It will:"; else echo "This installs Klass. It will:"; fi
if $build && [ -d "$cpp" ] && $atomic && [ -z "$missing" ]; then
    boxname=$boxtool
    [ "$boxtool" = custom ] && boxname=build
    echo "  - build Klass's effects for your KWin $kwinver inside a $boxname container named $box (about 1 GB download the"
    echo "    first time, kept for later updates; your system is not touched, no sudo) and put them in $plugindir/kwin"
elif $build && [ -d "$cpp" ] && ! $atomic && { [ -z "$missing" ] || command -v pacman >/dev/null 2>&1; }; then
    [ -n "$missing" ] && echo "  - install the build tools and KWin headers it needs with pacman (sudo)"
    echo "  - build Klass's effects (borders, animations, gestures, overview, desktop switch, settings page) for your KWin"
    echo "    and put them in $plugindir/kwin (no sudo)"
elif $build && [ -d "$cpp" ]; then
    echo "  - skip Klass's compiled effects, these are missing:$missing"
fi
if $build && [ -d "$cpp" ] && { [ -z "$missing" ] || { ! $atomic && command -v pacman >/dev/null 2>&1; }; }; then
    [ -n "$sys_old" ] && echo "  - remove the Klass effects an older install put into the system folders (sudo), so they don't load twice"
    echo "  - add ~/.config/environment.d/klass.conf so KWin and System Settings find the effects (needs one new login)"
fi
if [ -d "$darkly" ] && ! $effects_only; then
    echo "  - install the bundled Dorkly application style, Klass colour schemes, QML popup fixes and the unified Klass Plasma style"
fi
echo "  - install the Klass KWin script into $data/kwin/scripts/klass"
$effects_only || $nixos || echo "  - add klass-update (daily check for a new Klass, rebuild of the effects after a KWin update; klass-update off stops it)"
echo "  - add the klass-mode command and the klass theme script to ~/.local/bin and a \"Switch Klass / Plasma\" shortcut (Meta+Ctrl+Shift+K)"
$effects_only || echo "  - add ~/.local/bin to your session's PATH (~/.config/environment.d/klass-path.conf), so every shell finds them"
echo "  - switch to Klass mode. Your Plasma settings stay as they are; Klass's own apply only in Klass mode,"
echo "    and klass-mode plasma (or uninstall.sh) brings Plasma's back"
if ! $yes && $tty; then
    printf 'Go on? [Y/n] '
    read -r answer </dev/tty || answer=
    case $answer in [nN]*) echo "Nothing changed."; exit 0 ;; esac
    if [ -z "$updates" ] && ! $effects_only; then
        echo "Automatic updates: once a day klass-update looks for a new Klass release and asks before installing it,"
        echo "and after a KWin update it rebuilds Klass's effects so they keep working. klass-update off/on changes them later."
        printf 'Turn on automatic updates? [Y/n] '
        read -r answer </dev/tty || answer=
        case $answer in [nN]*) updates=off ;; *) updates=on ;; esac
    fi
    if ! $effects_only && ! $nixos; then
        echo
        echo "Optional additions (most of these were installed by STTM, which Klass replaces):"
        if ! $nosudo && ! python3 -c 'import PIL' >/dev/null 2>&1; then
            printf 'Install Pillow for wallpaper colour generation? [Y/n] '
            read -r answer </dev/tty || answer=
            case $answer in [nN]*) ;; *) want_pillow=true ;; esac
        fi
        if ! $nosudo && ! command -v openrgb >/dev/null 2>&1; then
            printf 'Install OpenRGB for per-theme RGB lighting profiles? [Y/n] '
            read -r answer </dev/tty || answer=
            case $answer in [nN]*) ;; *) want_openrgb=true ;; esac
        fi
        have_we10x=false
        for d in "$HOME/.themes" "$data/themes" /usr/share/themes; do
            [ -d "$d" ] && ls "$d" 2>/dev/null | grep -qi we10x && have_we10x=true
        done
        if ! $nosudo && ! $have_we10x; then
            printf 'Install the We10X GTK theme from GitHub? [Y/n] '
            read -r answer </dev/tty || answer=
            case $answer in [nN]*) ;; *) want_we10x=true ;; esac
        fi
        if ! $nosudo && ! command -v matugen >/dev/null 2>&1; then
            printf 'Install Matugen for Material You wallpaper colour generation? [Y/n] '
            read -r answer </dev/tty || answer=
            case $answer in [nN]*) ;; *) want_matugen=true ;; esac
        fi
    fi
fi
echo
rm -rf "$builddir"
mkdir -p "$builddir"
# test hook (tools/test-mode.sh): start from the build tree of an earlier run at the same paths, so only what changed is compiled
if [ -d "${KLASS_BUILD_SEED:-}" ]; then
    cp -a "$KLASS_BUILD_SEED/." "$builddir/" && rm -rf "$builddir/old" "$builddir/log.txt" "$builddir/rc"
fi
step 2 "Checking the dependencies"

# ---- the compiled effects ----------------------------------------------------------------------------
compiled=false
if $build && [ -d "$cpp" ]; then
    if $atomic; then
        [ -z "$missing" ] || { bar_clear; echo "Missing:$missing. Skipping the compiled effects." >&2; build=false; }
    elif [ -n "$missing" ]; then
        if command -v pacman >/dev/null 2>&1; then
            bar_clear
            echo "Installing build tools and KWin headers (sudo pacman -S --needed) ..."
            if ! $SUDO pacman -S --needed --noconfirm base-devel cmake extra-cmake-modules kwin kdecoration libepoxy qt6-base qt6-tools kconfig kconfigwidgets kcmutils kcoreaddons kglobalaccel kguiaddons ki18n kxmlgui kwindowsystem qt6-declarative wayland libdrm vulkan-headers kcolorscheme kiconthemes kirigami frameworkintegration; then
                bar_clear
                echo "install.sh: installing the build packages failed (sudo declined or package error); skipping the compiled effects." >&2
                build=false
            else
                missing=$(find_missing)
                if [ -n "$missing" ]; then
                    bar_clear
                    echo "Missing:$missing. Skipping the compiled effects; to build them, run" >&2
                    echo "    $(dep_hint)" >&2
                    echo "and then ./install.sh again." >&2
                    build=false
                fi
            fi
        else
            bar_clear
            echo "Missing:$missing. Skipping the compiled effects; to build them, run" >&2
            echo "    $(dep_hint)" >&2
            echo "and then ./install.sh again." >&2
            build=false
        fi
    fi
fi
# make KWin and System Settings look in a plugin dir under your home: environment.d (read at login by Plasma's
# systemd session) and Plasma's own env script as a second way; an existing QT_PLUGIN_PATH is kept
use_plugin_path() {
    _path=$1
    reject_bad_path "$_path"
    envd=${XDG_CONFIG_HOME:-$HOME/.config}/environment.d
    mkdir -p "$envd" "${XDG_CONFIG_HOME:-$HOME/.config}/plasma-workspace/env"
    _envval=$(env_file_value "$_path")
    _sq=$(shell_quote "$_path")
    _pat=$(shell_quote ":$_path:")
    # shellcheck disable=SC2016
    printf 'QT_PLUGIN_PATH=%s${QT_PLUGIN_PATH:+:$QT_PLUGIN_PATH}\n' "$_envval" >"$envd/klass.conf"
    # shellcheck disable=SC2016
    printf 'case ":$QT_PLUGIN_PATH:" in *%s*) ;; *) QT_PLUGIN_PATH=%s${QT_PLUGIN_PATH:+:$QT_PLUGIN_PATH}; export QT_PLUGIN_PATH ;; esac\n' "$_pat" "$_sq" >"${XDG_CONFIG_HOME:-$HOME/.config}/plasma-workspace/env/klass.sh"
    case ":$QT_PLUGIN_PATH:" in *":$_path:"*) ;; *) need_login=true ;; esac
}
need_login=false
# Qt reads the org.kde.desktop and org.kde.breeze QML style from the C++ style plugins, which embed the QML
# files in their resources. Put a shadow copy of those modules first in QML_IMPORT_PATH, symlinking the
# installed QML files and replacing only the popup backgrounds with Klass's opaque versions so QML menus stay
# readable in Glass mode while normal QML windows keep using the translucent colour scheme.
use_qml_import_path() {
    _path=$1
    reject_bad_path "$_path"
    envd=${XDG_CONFIG_HOME:-$HOME/.config}/environment.d
    mkdir -p "$envd" "${XDG_CONFIG_HOME:-$HOME/.config}/plasma-workspace/env"
    _envval=$(env_file_value "$_path")
    _sq=$(shell_quote "$_path")
    _pat=$(shell_quote ":$_path:")
    # shellcheck disable=SC2016
    printf 'QML_IMPORT_PATH=%s${QML_IMPORT_PATH:+:$QML_IMPORT_PATH}\n' "$_envval" >"$envd/klass-qml.conf"
    # shellcheck disable=SC2016
    printf 'case ":$QML_IMPORT_PATH:" in *%s*) ;; *) QML_IMPORT_PATH=%s${QML_IMPORT_PATH:+:$QML_IMPORT_PATH}; export QML_IMPORT_PATH ;; esac\n' "$_pat" "$_sq" >"${XDG_CONFIG_HOME:-$HOME/.config}/plasma-workspace/env/klass-qml.sh"
    case ":$QML_IMPORT_PATH:" in *":$_path:"*) ;; *) need_login=true ;; esac
}
install_qml_overrides() {
    src=$1
    [ -d "$src" ] || return 0
    qmlroot=
    for c in qtpaths6 qtpaths-qt6 qmake6 qmake-qt6 qtpaths qmake; do
        command -v "$c" >/dev/null 2>&1 || continue
        qmlroot=$("$c" -query QT_INSTALL_QML 2>/dev/null) || qmlroot=$("$c" --query QT_INSTALL_QML 2>/dev/null) || qmlroot=
        [ -n "$qmlroot" ] && [ -d "$qmlroot/org/kde/desktop" ] && break
        qmlroot=
    done
    if [ -z "$qmlroot" ]; then
        for d in /usr/lib/qt6/qml /usr/lib64/qt6/qml /usr/lib/qt6/qml6 /usr/lib/x86_64-linux-gnu/qt6/qml /usr/lib/aarch64-linux-gnu/qt6/qml; do
            [ -d "$d/org/kde/desktop" ] && { qmlroot=$d; break; }
        done
    fi
    [ -n "$qmlroot" ] || return 0
    # Install into a Klass-owned shadow module tree, never over a user's existing ~/.local QML directories.
    destroot=$data/klass/qml/org/kde
    mkdir -p "$destroot"
    installed=false
    for style in desktop breeze; do
        sys=$qmlroot/org/kde/$style
        srcstyle=$src/org.kde.$style
        [ -f "$sys/qmldir" ] || continue
        [ -d "$srcstyle" ] && [ -f "$src/KlassPopup.js" ] || continue
        dest=$destroot/$style
        stage=$(mktemp -d "$destroot/.${style}.XXXXXX") || { echo "install.sh: could not stage QML overrides for $style" >&2; return 1; }
        if ! mkdir -p "$stage"; then rm -rf "$stage"; return 1; fi
        ok=true
        for f in "$sys"/*.qml; do
            [ -f "$f" ] || continue
            ln -s "$f" "$stage/$(basename "$f")" || ok=false
        done
        for f in "$srcstyle"/*.qml; do
            [ -f "$f" ] || continue
            install -m 644 "$f" "$stage/$(basename "$f")" || ok=false
        done
        install -m 644 "$src/KlassPopup.js" "$stage/KlassPopup.js" || ok=false
        # No plugin/prefer lines: the shadow module is plain QML, so its own
        # files (including the popup overrides) are loaded instead of the
        # resources embedded in the style plugin.
        sed -e '/^prefer /d' -e '/^optional plugin /d' -e '/^classname /d' -e '/^typeinfo /d' -e '/^linktarget /d' "$sys/qmldir" > "$stage/qmldir" || ok=false
        if $ok; then
            if [ -L "$dest" ]; then rm -f "$dest"; else rm -rf "$dest"; fi
            if mv "$stage" "$dest"; then
                installed=true
            else
                rm -rf "$stage"
                return 1
            fi
        else
            rm -rf "$stage"
            return 1
        fi
    done
    $installed && use_qml_import_path "$data/klass/qml"
    return 0
}

# builds in the container (atomic distros); the files land in $builddir/stage and are copied to ~/.local after
box_exists() {
    case $boxtool in
        toolbox) toolbox list -c 2>/dev/null | awk -v b="$box" '$2 == b { f = 1 } END { exit !f }' ;;
        distrobox) distrobox list 2>/dev/null | awk -F'|' -v b="$box" '{ gsub(/ /, "", $2) } $2 == b { f = 1 } END { exit !f }' ;;
    esac
}
box_create() {
    case $boxtool in
        toolbox) toolbox create --assumeyes --image "$boximage" "$box" ;;
        distrobox) distrobox create --yes --name "$box" --image "$boximage" ;;
    esac
}
# only ever removes the container called $box (klass-build), never another one
box_remove() {
    case $boxtool in
        toolbox) toolbox rm --force "$box" >/dev/null 2>&1 || podman rm -f "$box" >/dev/null 2>&1 || true ;;
        distrobox) distrobox rm --force --yes "$box" >/dev/null 2>&1 || podman rm -f "$box" >/dev/null 2>&1 || true ;;
    esac
}
build_in_box() {
    case $boxtool in
        toolbox) boxrun="toolbox run --container $box" ;;
        distrobox) boxrun="distrobox enter --name $box --" ;;
        custom) boxrun=$KLASS_BUILD_CMD ;;
    esac
    if [ "$boxtool" != custom ]; then
        box_exists || box_create || return 1
        # a container made by an older toolbox ("too old and no longer supported") or a broken one cannot be entered:
        # recreate klass-build once; the new one has the same name, so klass-update finds it later
        if ! $boxrun true >/dev/null 2>&1; then
            echo "The container $box cannot be entered, recreating it ..."
            box_remove
            box_create || return 1
            $boxrun true >/dev/null 2>&1 || { echo "The new container $box still cannot be entered."; return 1; }
        fi
    fi
    cat >"$builddir/box-build.sh" <<'BOXSCRIPT'
#!/bin/sh
# runs inside the container: $1 distro family, $2 KWin version of the host, $3 sources, $4 build dir, $5 plugin dir,
# $6 release of the host's kwin rpm (Fedora, may be empty)
set -e
family=$1 want=$2 src=$3 bd=$4 plug=$5 hostrel=${6:-}
ulimit -c 0
S=sudo
[ "$(id -u)" = 0 ] && S=
echo KLASS-PHASE deps
case $family in
    fedora)
        pkgs="cmake gcc-c++ make extra-cmake-modules kdecoration-devel kf6-kconfig-devel kf6-kconfigwidgets-devel kf6-kcmutils-devel kf6-kcoreaddons-devel kf6-kglobalaccel-devel kf6-kguiaddons-devel kf6-ki18n-devel kf6-kxmlgui-devel libepoxy-devel libdrm-devel qt6-qtbase-devel qt6-qttools-devel qt6-qtdeclarative-devel kf6-kpackage"
        if ! $S dnf install -y --setopt=install_weak_deps=False $pkgs "kwin-devel-$want"; then
            $S dnf install -y --setopt=install_weak_deps=False $pkgs kwin-devel
            # the repos only keep the newest KWin, so a host a week behind (atomic stable images) gets its exact build
            # from Fedora's build system instead
            if ! rpm -q kwin-devel | grep -q "^kwin-devel-$want-"; then
                koji=https://kojipkgs.fedoraproject.org/packages/kwin/$want fc=fc$(. /etc/os-release; echo "$VERSION_ID")
                arch=$(uname -m) rel=$hostrel
                case $rel in *."$fc") ;; *) rel=$(curl -fsS "$koji/" | grep -o "href=\"[0-9][^\"]*\.$fc/\"" |
                    sed 's/^href="//; s/\/"$//' | sort -V | tail -1) || true ;; esac
                if [ -n "$rel" ]; then
                    urls=
                    for p in kwin-devel kwin-common kwin-libs; do urls="$urls $koji/$rel/$arch/$p-$want-$rel.$arch.rpm"; done
                    # shellcheck disable=SC2086
                    $S dnf install -y --setopt=install_weak_deps=False $urls || true
                fi
            fi
        fi ;;
    suse)
        pkgs="cmake gcc-c++ make kf6-extra-cmake-modules kdecoration6-devel kf6-kconfig-devel kf6-kconfigwidgets-devel kf6-kcmutils-devel kf6-kcoreaddons-devel kf6-kglobalaccel-devel kf6-kguiaddons-devel kf6-ki18n-devel kf6-kxmlgui-devel libepoxy-devel libdrm-devel qt6-base-devel qt6-uitools-devel qt6-declarative-devel kf6-kwindowsystem-devel qt6-tools-qdbus kf6-kpackage"
        $S zypper --non-interactive install --no-recommends $pkgs "kwin6-devel=$want" ||
            $S zypper --non-interactive install --no-recommends $pkgs kwin6-devel ;;
    arch)
        $S pacman -Syu --needed --noconfirm base-devel cmake extra-cmake-modules kwin kdecoration libepoxy qt6-base qt6-tools qt6-declarative kconfig kconfigwidgets kcmutils kcoreaddons kglobalaccel kguiaddons ki18n kxmlgui kwindowsystem kpackage wayland libdrm vulkan-headers ;;
esac
have=
for c in /usr/lib*/cmake/KWin/KWinConfigVersion.cmake /usr/lib/*/cmake/KWin/KWinConfigVersion.cmake; do
    [ -f "$c" ] && { have=$(sed -n 's/^set(PACKAGE_VERSION "\(.*\)")/\1/p' "$c" | head -1); break; }
done
if [ "$have" != "$want" ]; then
    echo "KLASS-VERSION-MISMATCH container=$have host=$want"
    exit 3
fi
echo KLASS-PHASE configure
cmake -S "$src" -B "$bd" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$HOME/.local" -DKDE_INSTALL_QTPLUGINDIR="$plug"
echo KLASS-PHASE build
cmake --build "$bd" -j "$(nproc)"
echo KLASS-PHASE install
DESTDIR="$bd/stage" cmake --install "$bd"
BOXSCRIPT
    # shellcheck disable=SC2086
    hostrel=$(rpm -q --qf '%{RELEASE}' kwin-common 2>/dev/null) || hostrel=
    $boxrun sh "$builddir/box-build.sh" "$boxfamily" "$kwinver" "$cpp" "$builddir/b" "$plugindir" "$hostrel"
}

try_build() {
    if $atomic; then
        step 3 "Building in the $boxname container $box (the first time this downloads the image and the KDE development packages)"
        run_build 0 build_in_box
    else
        step 8 "Configuring the build"
        cmake -S "$cpp" -B "$builddir" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$HOME/.local" -DKDE_INSTALL_QTPLUGINDIR="$plugindir" >>"$log" 2>&1 || return 1
        step 10 "Building the effects"
        run_build 1 cmake --build "$builddir" -j "$(nproc)"
    fi
}
if $build && [ -d "$cpp" ]; then
    if try_build; then
        step 88 "Installing the effects"
        if [ -n "$sys_old" ]; then bar_clear; echo "Removing the effects of an older install from the system folders (sudo) ..."; fi
        # let KWin let go of the old plugins before replacing the files
        for e in klass_decorations klass_desktop_switch klass_motion klass_swipe klass_mirror klass_overview; do
            qd org.kde.KWin /Effects org.kde.kwin.Effects.unloadEffect $e >/dev/null 2>&1 || true
        done
        # move the old ones away first (a new file instead of overwriting one KWin may have mapped); they come back if the
        # install fails
        mkdir -p "$builddir/old"
        # Glass and Rounded Corners are built and installed by Klass too now (their plugin ids stay
        # glassfix and kwin4_effect_shapecorners so existing kwinrc/theme colours keep working).
        # They are not unloaded first: a running KWin keeps the old mapped copy until logout.
        if [ -d "$effectdir" ]; then
            find "$effectdir" -maxdepth 1 -name 'klass_*.so' -exec mv -f -- {} "$builddir/old/" \; 2>/dev/null || true
        fi
        for f in "$effectdir/glassfix.so" "$effectdir/kwin4_effect_shapecorners.so" \
                 "$plugindir/kwin/effects/configs/kcm_klass.so" \
                 "$plugindir/kwin/effects/configs/kwin_glassfix_config.so" \
                 "$plugindir/kwin/effects/configs/kwin_shapecorners_config.so" \
                 "$kcmdir/kcm_kwin_effects.so"; do
            if [ -f "$f" ]; then mv -f -- "$f" "$builddir/old/$(basename "$f")"; fi
        done
        restore_old() {
            for f in "$builddir"/old/*.so; do
                [ -f "$f" ] || continue
                case "$(basename "$f")" in
                    kcm_klass.so|kwin_glassfix_config.so|kwin_shapecorners_config.so) mv -f "$f" "$plugindir/kwin/effects/configs/" ;;
                    kcm_kwin_effects.so) mkdir -p "$kcmdir" && mv -f "$f" "$kcmdir/" ;;
                    *) mv -f "$f" "$effectdir/" ;;
                esac
            done
            return 0
        }
        # a failing sudo (no terminal, no rights) must not leave the install half done
        if [ -n "$sys_old_file" ] && [ -s "$sys_old_file" ]; then
            while IFS= read -r f; do
                [ -n "$f" ] || continue
                $SUDO rm -f -- "$f" || echo "Could not remove $f; remove it yourself (sudo rm) or the effect loads twice." >&2
            done <"$sys_old_file"
        fi
        if $atomic; then
            mkdir -p "$HOME/.local"
            cp -a "$builddir/b/stage$HOME/.local/." "$HOME/.local/" || { restore_old; fail_log; exit 1; }
        else
            cmake --install "$builddir" >>"$log" 2>&1 || { restore_old; fail_log; exit 1; }
        fi
        use_plugin_path "$plugindir"
        compiled=true
        bar_clear
        echo "Built and installed the compiled effects (klass_decorations, klass_desktop_switch, klass_motion, klass_swipe, klass_mirror, klass_overview, Glass, Rounded Corners)."
    elif $atomic && grep -q KLASS-VERSION-MISMATCH "$log"; then
        bar_clear
        echo "The $boxtool container has $(grep -o 'container=[^ ]*' "$log" | head -1 | cut -d= -f2) but your KWin is $kwinver: an effect built for another KWin can crash it, so none was installed." >&2
        echo "Klass still works without the compiled effects (it draws its rings itself). Try again after your system or the container image catches up." >&2
    else
        fail_log
        echo "Building the compiled effects failed ($(grep -m1 -i 'error' "$log" | cut -c1-150)), see $log. Klass still works without them." >&2
    fi
fi

# what klass-update compares: the KWin these effects were built for
statedir=$data/klass
mkdir -p "$statedir"
if $compiled; then
    running_kwin >"$statedir/kwin-version"
    rm -f "$statedir/kwin-failed" "$statedir/effects-off"
elif $asked_no_build && [ -z "$old_effects" ]; then
    : >"$statedir/effects-off" # klass-update leaves the effects alone until a full install builds them
fi
if $effects_only; then
    bar_clear
    $compiled || { echo "install.sh: the effects were not rebuilt, see $log" >&2; exit 1; }
    exit 0
fi

# ---- bundled Dorkly application style and Klass colour scheme ------------------------------------------------
# Dorkly is Klass's fork of Darkly with early ARGB surface setup for Qt Widgets; together with the Klass colour
# scheme (whose window colour has alpha < 255) it lets Qt applications use transparent windows.
if [ -d "$darkly" ]; then
    cfgdir=${XDG_CONFIG_HOME:-$HOME/.config}
    step 90 "Installing the Dorkly application style, colour schemes, QML popup fixes and Klass Plasma style"
    mkdir -p "$data/color-schemes" "$data/kstyle/themes" "$data/plasma/desktoptheme"
    install -m 644 "$darkly/colors/klass.colors" "$data/color-schemes/klass.colors"
    install -m 644 "$darkly/colors/klass-opaque.colors" "$data/color-schemes/klass-opaque.colors"
    rm -f "$data/color-schemes/glassd.colors" "$data/color-schemes/glassd-opaque.colors"
    install -m 644 "$darkly/kstyle/dorkly.themerc" "$data/kstyle/themes/dorkly.themerc"
    install_qml_overrides "$darkly/qml"
    rm -f "$data/kstyle/themes/darklyfork.themerc" "$plugindir/styles/darklyfork6.so"
    if [ -d "$darkly/desktoptheme" ]; then
        mkdir -p "$data/klass"
        rm -rf "$data/klass/desktoptheme"
        cp -r "$darkly/desktoptheme" "$data/klass/desktoptheme"
        install -m 755 "$(src_file theme-desktoptheme.py)" "$data/klass/theme-desktoptheme.py" 2>/dev/null || true
        install -m 755 "$(src_file theme-tokens.py)" "$data/klass/theme-tokens.py" 2>/dev/null || true
        rm -rf "$data/plasma/desktoptheme/klass-opaque" "$data/plasma/desktoptheme/Iridescent-round"
        if command -v python3 >/dev/null 2>&1 && [ -f "$data/klass/theme-desktoptheme.py" ]; then
            python3 "$data/klass/theme-desktoptheme.py" \
                --source-dir "$data/klass/desktoptheme" \
                --install-dir "$data/plasma/desktoptheme/klass" --glass auto --quiet >>"$log" 2>&1 || true
        fi
        if command -v plasma-apply-desktoptheme >/dev/null 2>&1; then
            plasma-apply-desktoptheme klass >/dev/null 2>&1 || kwriteconfig6 --file "$cfgdir/plasmarc" --group Theme --key name klass >/dev/null 2>&1 || true
        elif command -v kwriteconfig6 >/dev/null 2>&1; then
            kwriteconfig6 --file "$cfgdir/plasmarc" --group Theme --key name klass >/dev/null 2>&1 || true
        fi
    fi
    darkly_installed=false
    if $build; then
        darkly_ready=true
        command -v cmake >/dev/null 2>&1 || darkly_ready=false
        command -v g++ >/dev/null 2>&1 || command -v c++ >/dev/null 2>&1 || darkly_ready=false
        if $darkly_ready; then
            for pkg in Qt6Core Qt6Gui Qt6Widgets Qt6DBus Qt6Quick Qt6QuickWidgets KF6CoreAddons KF6ColorScheme KF6Config KF6GuiAddons KF6I18n KF6IconThemes KF6WindowSystem KF6KirigamiPlatform; do
                found=
                for d in /usr/lib*/cmake /usr/lib/*/cmake; do
                    [ -d "$d" ] || continue
                    if find "$d" -maxdepth 2 -name "${pkg}Config.cmake" -print -quit 2>/dev/null | grep -q .; then found=1; break; fi
                done
                [ -n "$found" ] || { darkly_ready=false; break; }
            done
        fi
        if $darkly_ready; then
            if { cmake -S "$darkly" -B "$builddir/darkly" \
                    -DBUILD_QT5=OFF -DBUILD_QT6=ON -DBUILD_TESTING=OFF -DWITH_DECORATIONS=OFF \
                    -DKDE_INSTALL_USE_QT_SYS_PATHS=ON -DCMAKE_INSTALL_PREFIX="$HOME/.local" \
                    -DCMAKE_BUILD_TYPE=Release -Wno-dev && \
                 cmake --build "$builddir/darkly" --target darkly6 -j "$(nproc)"; } >>"$log" 2>&1 &&
               [ -f "$builddir/darkly/bin/dorkly6.so" ]; then
                mkdir -p "$plugindir/styles"
                cp "$builddir/darkly/bin/dorkly6.so" "$plugindir/styles/.dorkly6.so.new"
                chmod 755 "$plugindir/styles/.dorkly6.so.new"
                mv -f "$plugindir/styles/.dorkly6.so.new" "$plugindir/styles/dorkly6.so"
                darkly_installed=true
            else
                bar_clear
                echo "Skipping the Dorkly style build (missing Qt6/KF6 development packages?); the Klass colour scheme is still installed." >&2
            fi
        else
            bar_clear
            echo "Skipping the Dorkly style build: Qt6/KF6 development packages are missing; the Klass colour scheme is still installed." >&2
        fi
    fi
    if $darkly_installed || [ -f "$plugindir/styles/dorkly6.so" ]; then
        use_plugin_path "$plugindir"
        rm -f "$cfgdir/environment.d/50-darkly-fork.conf" "$cfgdir/plasma-workspace/env/50-darkly-fork.sh" \
            "$cfgdir/environment.d/50-dorkly.conf" "$cfgdir/plasma-workspace/env/50-dorkly.sh"
        if command -v kwriteconfig6 >/dev/null 2>&1; then
            kwriteconfig6 --file "$cfgdir/kdeglobals" --group KDE --key widgetStyle Dorkly
            if command -v plasma-apply-colorscheme >/dev/null 2>&1; then
                plasma-apply-colorscheme klass >/dev/null 2>&1 || kwriteconfig6 --file "$cfgdir/kdeglobals" --group General --key ColorScheme klass
            else
                kwriteconfig6 --file "$cfgdir/kdeglobals" --group General --key ColorScheme klass
            fi
        fi
        bar_clear
        echo "Installed the Dorkly application style, Klass colour schemes, QML popup fixes and Klass Plasma style."
    fi
fi

# ---- optional additions (offered interactively, replacing STTM's installer options) --------------------------------
if ! $effects_only && ! $nixos && { $want_pillow || $want_openrgb || $want_we10x || $want_matugen; }; then
    cfgdir=${XDG_CONFIG_HOME:-$HOME/.config}
    step 91 "Installing optional themes and tools"
    pkg_install() {
        for pkg in "$@"; do
            if command -v pacman >/dev/null 2>&1; then
                $SUDO pacman -S --needed --noconfirm "$pkg" >>"$log" 2>&1 && return 0
            elif command -v apt-get >/dev/null 2>&1; then
                $SUDO apt-get install -y "$pkg" >>"$log" 2>&1 && return 0
            elif command -v dnf >/dev/null 2>&1; then
                $SUDO dnf install -y "$pkg" >>"$log" 2>&1 && return 0
            elif command -v zypper >/dev/null 2>&1; then
                $SUDO zypper --non-interactive install "$pkg" >>"$log" 2>&1 && return 0
            else
                return 1
            fi
        done
        return 1
    }
    if $want_pillow; then
        if pkg_install python-pillow python3-pil python3-pillow; then
            bar_clear; echo "Installed Pillow for wallpaper colour generation."
        else
            bar_clear; echo "Could not install Pillow automatically; install python3-pil/python-pillow for wallpaper colour generation." >&2
        fi
    fi
    if $want_openrgb; then
        if pkg_install openrgb; then
            bar_clear; echo "Installed OpenRGB."
        else
            bar_clear; echo "Could not install OpenRGB automatically." >&2
        fi
    fi
    if $want_matugen; then
        matugen_ok=false
        if pkg_install matugen && command -v matugen >/dev/null 2>&1; then
            matugen_ok=true
        elif command -v cargo >/dev/null 2>&1 && cargo install matugen >>"$log" 2>&1; then
            if [ -x "$HOME/.cargo/bin/matugen" ] && [ ! -e "$HOME/.local/bin/matugen" ]; then
                mkdir -p "$HOME/.local/bin"
                ln -s "$HOME/.cargo/bin/matugen" "$HOME/.local/bin/matugen"
            fi
            command -v matugen >/dev/null 2>&1 || [ -x "$HOME/.cargo/bin/matugen" ] && matugen_ok=true
        fi
        if $matugen_ok; then
            bar_clear; echo "Installed Matugen."
        else
            bar_clear; echo "Could not install Matugen automatically; install it with your package manager or cargo install matugen." >&2
        fi
    fi
    if ! $nosudo && $want_we10x; then
        have_we10x=false
        for d in "$HOME/.themes" "$data/themes" /usr/share/themes; do
            [ -d "$d" ] && ls "$d" 2>/dev/null | grep -qi we10x && have_we10x=true
        done
        if $have_we10x; then
            bar_clear; echo "We10X GTK theme is already installed."
        elif command -v git >/dev/null 2>&1; then
            we10x_dir=$builddir/We10X-gtk-theme
            we10x_ready=false
            if git init -q "$we10x_dir" >>"$log" 2>&1 &&
                git -C "$we10x_dir" remote add origin https://github.com/yeyushengfan258/We10X-gtk-theme.git >>"$log" 2>&1 &&
                git -C "$we10x_dir" fetch -q --depth 1 origin "$we10x_commit" >>"$log" 2>&1 &&
                git -C "$we10x_dir" checkout -q --detach FETCH_HEAD >>"$log" 2>&1 &&
                [ "$(git -C "$we10x_dir" rev-parse HEAD 2>/dev/null)" = "$we10x_commit" ] &&
                [ -x "$we10x_dir/install.sh" ]; then
                we10x_ready=true
            fi
            if $we10x_ready; then
                if ( cd "$we10x_dir" && ./install.sh -t grey -c dark -s compact -i arch --tweaks float round blur noborder ) >>"$log" 2>&1; then
                    for v in 3.0 4.0; do
                        mkdir -p "$cfgdir/gtk-$v.0"
                        kwriteconfig6 --file "$cfgdir/gtk-$v.0/settings.ini" --group Settings --key gtk-theme-name "We10X-round-grey-Dark-compact" >/dev/null 2>&1 || true
                    done
                    command -v gsettings >/dev/null 2>&1 && gsettings set org.gnome.desktop.interface gtk-theme "We10X-round-grey-Dark-compact" >/dev/null 2>&1 || true
                    bar_clear; echo "Installed the We10X GTK theme (We10X-round-grey-Dark-compact)."
                else
                    bar_clear; echo "Could not build the We10X GTK theme (is sassc installed?)." >&2
                fi
            else
                bar_clear; echo "Could not fetch the pinned We10X GTK theme (git/network missing)." >&2
            fi
        else
            bar_clear; echo "Could not install the We10X GTK theme (git/network missing)." >&2
        fi
    fi
fi

# kwinrc writer (defined before first use: /usr/bin/w exists, so a late definition fails silently)
w() { kwriteconfig6 --file kwinrc --group "$1" --key "$2" "$3"; }
d() { kwriteconfig6 --file kwinrc --group "$1" --key "$2" --delete; }

# ---- the script and the animation effect ---------------------------------------------------------------
step 92 "Installing the Klass script"
# keep the old package until the new one is really installed, so a failed install does not leave no Klass at all
script_pkg_dir=$data/kwin/scripts/klass
script_backup=$builddir/klass-script-old
rm -rf "$script_backup"
if [ -d "$script_pkg_dir" ]; then
    if ! cp -a "$script_pkg_dir" "$script_backup"; then
        fail_log
        echo "install.sh: could not back up the installed Klass script; nothing was replaced." >&2
        exit 1
    fi
fi
restore_script_pkg() {
    if [ -d "$script_backup" ]; then
        rm -rf "$script_pkg_dir"
        mkdir -p "$(dirname "$script_pkg_dir")"
        cp -a "$script_backup" "$script_pkg_dir" || true
    fi
}
install_script_failed=false
if ! kpackagetool6 --type=KWin/Script --upgrade "$root/package" >/dev/null 2>&1; then
    if ! kpackagetool6 --type=KWin/Script --install "$root/package" >/dev/null 2>&1; then
        install_script_failed=true
    fi
fi
# an upgrade that left the old files (System Settings then still shows the old version on the About page): reinstall
want_version=$build_version
have_version=$(sed -n 's/.*"Version": *"\([^"]*\)".*/\1/p' "$script_pkg_dir/metadata.json" 2>/dev/null | head -1)
if ! $install_script_failed && [ -n "$want_version" ] && [ "$want_version" != "$have_version" ]; then
    kpackagetool6 --type=KWin/Script --remove klass >/dev/null 2>&1 || true
    if ! kpackagetool6 --type=KWin/Script --install "$root/package" >/dev/null 2>&1; then
        install_script_failed=true
    fi
fi
if $install_script_failed; then
    restore_script_pkg
    fail_log
    echo "install.sh: installing the Klass script failed; restored the previous script." >&2
    exit 1
fi
# a git build shows 1.3+git.abc1234 on the About page; only the installed copy gets it
set_script_version "$script_pkg_dir/metadata.json"
# the settings page with reset buttons is a compiled plugin; without it KWin's generic page shows the same settings
if [ -f "$script_pkg_dir/metadata.json" ]; then
    if [ ! -f "$plugindir/kwin/effects/configs/kcm_klass.so" ]; then
        _kcm_module=kwin/effects/configs/kcm_kwin4_genericscripted
    else
        reject_bad_path "$plugindir"
        # a full path, so System Settings finds the page even before QT_PLUGIN_PATH reaches the session
        _kcm_module=$plugindir/kwin/effects/configs/kcm_klass
    fi
    if command -v python3 >/dev/null 2>&1 && python3 - "$script_pkg_dir/metadata.json" "$_kcm_module" <<'PY'
import json, os, stat, sys, tempfile
path, value = sys.argv[1], sys.argv[2]
tmp = None
try:
    with open(path, encoding="utf-8") as handle:
        data = json.load(handle)
    data["X-KDE-ConfigModule"] = value
    mode = stat.S_IMODE(os.stat(path).st_mode)
    fd, tmp = tempfile.mkstemp(prefix=".metadata.", dir=os.path.dirname(path))
    with os.fdopen(fd, "w", encoding="utf-8") as handle:
        json.dump(data, handle, indent=4, ensure_ascii=False)
        handle.write("\n")
        handle.flush()
        os.fsync(handle.fileno())
    os.chmod(tmp, mode)
    os.replace(tmp, path)
    tmp = None
except (OSError, ValueError) as error:
    print(f"install.sh: could not update {path}: {error}", file=sys.stderr)
    if tmp:
        try:
            os.unlink(tmp)
        except OSError:
            pass
    sys.exit(1)
PY
    then
        :
    else
        _kcm_repl=$(sed_escape_repl "$_kcm_module")
        sed -i "s#\"kwin/effects/configs/kcm_klass\"#\"$_kcm_repl\"#" "$script_pkg_dir/metadata.json" || true
    fi
fi
# System Settings > KWin Scripts deletes the whole [Script-klass] group when a script called klass is removed (the one from
# the KDE Store too); Klass keeps a copy in ~/.config/klass-settings-backup and puts it back when no setting is left
cfgdir=${XDG_CONFIG_HOME:-$HOME/.config}
backup=$cfgdir/klass-settings-backup
if [ -f "$backup" ] && ! awk '/^\[/{g=($0=="[Script-klass]");next} g&&/^[^#;]*=/{f=1} END{exit !f}' "$cfgdir/kwinrc" 2>/dev/null; then
    n=$(awk '/^\[/{g=($0=="[Script-klass]");next} g&&/^[^#;]*=/{n++} END{print n+0}' "$backup")
    if [ "$n" -gt 0 ]; then
        { echo; echo "[Script-klass]"; awk '/^\[/{g=($0=="[Script-klass]");next} g&&/^[^#;]*=/' "$backup"; } >>"$cfgdir/kwinrc"
        echo "Restored $n Klass settings from $backup"
    fi
fi
step 94 "Installing the animation effect"
if $compiled; then
    # klass_motion replaces the klass_animations script effect; with both on every window animates twice, so the
    # fallback is not installed at all and doesn't show up in Desktop Effects
    kpackagetool6 --type=KWin/Effect --remove klass_animations >/dev/null 2>&1 || true
    kwriteconfig6 --file kwinrc --group Plugins --key klass_animationsEnabled --delete
else
    kpackagetool6 --type=KWin/Effect --upgrade "$effect" >/dev/null 2>&1 || qx kpackagetool6 --type=KWin/Effect --install "$effect"
fi

step 96 "Writing the settings"
# 0.10.3: Spectacle is not tiled by default; a saved list of window rules (changed in the settings) gets the rule once
if [ "$(kreadconfig6 --file kwinrc --group Klass-install --key spectacleRule)" != done ]; then
    rules=$(kreadconfig6 --file kwinrc --group Script-klass --key windowRules)
    if [ -n "$rules" ] && ! printf '%s' "$rules" | grep -qi spectacle; then
        rules=$(printf '%s' "$rules" | sed '0,/\[/s//[\n    {\n        "class": "(org\\\\.kde\\\\.)?spectacle",\n        "tile": false\n    },/')
        w Script-klass windowRules "$rules"
    fi
    w Klass-install spectacleRule done
fi
# 1.3: dynamic desktops are on by default; the "off" that 0.10.4 wrote for everyone is removed once, so the default applies
if [ "$(kreadconfig6 --file kwinrc --group Klass-install --key dynamicDesktopsOn)" != done ]; then
    d Script-klass dynamicDesktops
    w Klass-install dynamicDesktopsOn done
fi
# 1.0: the wheel and mouse button binds are one per line in the settings; a saved list from before is converted once
binds=$(kreadconfig6 --file kwinrc --group Script-klass --key pointerBinds)
case "$binds" in
    *\;*) w Script-klass pointerBinds "$(printf '%s' "$binds" | tr ';' '\n' | sed 's/^ *//; s/ *$//; /^$/d')" ;;
esac
# ---- 0.10.6: the mode switch -----------------------------------------------------------------------------
# Up to 0.10.5 install.sh wrote Klass's choices into kwinrc: Plasma's effects off, the klass_* effects on, the focus
# policy, wrap-around and rows. Now kwinrc keeps the user's settings and Klass mode applies its own at runtime
# (klass-mode), so those entries go: Plasma's effects are back at their defaults (we can't know which ones the user
# had off before Klass) and the klass_* effects are no longer switched on in kwinrc, the script loads them.
old_install=false
for k in effectsEnabled motionEnabled swipeEnabled overviewEnabled decorations010 focusPolicyBefore rollOverBefore; do
    [ -n "$(kreadconfig6 --file kwinrc --group Klass-install --key $k)" ] && old_install=true
done
if [ "$(kreadconfig6 --file kwinrc --group Klass-install --key modeSwitch)" != done ]; then
    if $old_install; then for e in slide overview kwin4_effect_geometry_change fade scale glide maximize klass_animations klass_decorations klass_desktop_switch klass_motion klass_swipe klass_mirror klass_overview; do
        d Plugins ${e}Enabled
    done; fi
    # the values saved by older versions are the user's, now kept in [Klass-mode]
    policy=$(kreadconfig6 --file kwinrc --group Klass-install --key focusPolicyBefore)
    if [ -n "$policy" ]; then
        w Klass-mode focusPolicy "$policy"
        w Klass-mode focusPolicyApplied ClickToFocus
    fi
    rollover=$(kreadconfig6 --file kwinrc --group Klass-install --key rollOverBefore)
    if [ -n "$rollover" ]; then
        w Klass-mode rollOver "$rollover"
        w Klass-mode rollOverApplied false
    fi
    d Klass-install focusPolicyBefore
    d Klass-install rollOverBefore
    for k in effectsEnabled motionEnabled swipeEnabled overviewEnabled decorations010; do
        d Klass-install $k
    done
    w Klass-install modeSwitch done
fi

# ---- translations -----------------------------------------------------------------------------------------------------
# klass.mo of every language goes to the user's locale folder: KWin's ki18n finds it there for the script (i18nd "klass"), and
# the effects and settings page that use the same domain. A release has them compiled in locale/; a git checkout (after make
# package) has them too, else they are compiled from po/ when msgfmt is there.
if ! $effects_only; then
    step 97 "Installing the translations"
    locale_src=$root/locale
    if [ ! -d "$locale_src" ] && [ -d "$root/po" ] && command -v msgfmt >/dev/null 2>&1; then
        locale_src=$(mktemp -d)
        locale_tmp=$locale_src
        for po in "$root"/po/*.po; do
            [ -f "$po" ] || continue
            l=$(basename "$po" .po)
            mkdir -p "$locale_src/$l/LC_MESSAGES"
            msgfmt -o "$locale_src/$l/LC_MESSAGES/klass.mo" "$po" 2>/dev/null || true
        done
    fi
    for mo in "$locale_src"/*/LC_MESSAGES/klass.mo; do
        [ -f "$mo" ] || continue
        l=$(basename "$(dirname "$(dirname "$mo")")")
        mkdir -p "$data/locale/$l/LC_MESSAGES"
        install -m 644 "$mo" "$data/locale/$l/LC_MESSAGES/klass.mo"
    done
    if [ "$locale_src" != "$root/locale" ]; then rm -rf "$locale_src"; locale_tmp=; fi
fi

# ---- the switch: klass-mode and its shortcut ------------------------------------------------------------------
step 98 "Adding the klass-mode command and its shortcut"
# Migrate custom shortcuts saved under the old Kiri shortcut component (one-time rename from Kiri to Klass).
shortcutrc=${XDG_CONFIG_HOME:-$HOME/.config}/kglobalshortcutsrc
if [ -f "$shortcutrc" ] && command -v python3 >/dev/null 2>&1; then
    python3 - "$shortcutrc" <<'PYEOF'
import os, shutil, stat, sys, tempfile
from pathlib import Path
path = Path(sys.argv[1])
def warn(message):
    print(f"install.sh: {message}", file=sys.stderr)
try:
    original_text = path.read_bytes().decode("utf-8")
except UnicodeDecodeError:
    warn(f"skipping shortcut migration: {path} is not valid UTF-8")
    sys.exit(0)
except OSError as error:
    warn(f"skipping shortcut migration: can't read {path}: {error}")
    sys.exit(0)
lines = original_text.splitlines()
blocks = []
current = []
for line in lines:
    if line.startswith("["):
        if current:
            blocks.append(current)
        current = [line]
    else:
        current.append(line)
if current:
    blocks.append(current)

def header(block):
    return block[0].strip() if block else ""

def find(name):
    for i, block in enumerate(blocks):
        if header(block) == name:
            return i
    return -1

def split_fields(raw):
    fields = []
    cur = ""
    esc = False
    for ch in raw:
        if esc:
            cur += ch
            esc = False
            continue
        if ch == "\\":
            cur += ch
            esc = True
            continue
        if ch == "," and len(fields) < 2:
            fields.append(cur)
            cur = ""
        else:
            cur += ch
    fields.append(cur)
    while len(fields) < 3:
        fields.append("")
    return fields

old_i = find("[kiri]")
new_i = find("[klass]")
if old_i >= 0 and new_i >= 0:
    old_entries = {}
    for line in blocks[old_i][1:]:
        if "=" in line:
            k, v = line.split("=", 1)
            old_entries[k] = v
    out = [blocks[new_i][0]]
    for line in blocks[new_i][1:]:
        if "=" not in line:
            out.append(line)
            continue
        k, v = line.split("=", 1)
        if k in old_entries and k != "_k_friendly_name":
            old_active = split_fields(old_entries[k])[0]
            nf = split_fields(v)
            desc = nf[2].replace("Kiri", "Klass")
            line = f"{k}={old_active},{nf[1]},{desc}"
        out.append(line)
    blocks[new_i] = out
    del blocks[old_i]
    new_i = find("[klass]")
elif old_i >= 0:
    # the new component was never saved yet: rename the old group and its texts
    renamed = []
    for i, line in enumerate(blocks[old_i]):
        if i == 0:
            renamed.append("[klass]")
        else:
            renamed.append(line.replace("Kiri", "Klass"))
    blocks[old_i] = renamed
# migrate the old mode switch global shortcut group
old_svc_i = find("[services][kiri-mode.desktop]")
new_svc_i = find("[services][klass-mode.desktop]")
if old_svc_i >= 0:
    if new_svc_i < 0:
        blocks[old_svc_i][0] = "[services][klass-mode.desktop]"
    else:
        del blocks[old_svc_i]
new_text = "\n".join(line for block in blocks for line in block) + "\n"
if new_text == original_text:
    sys.exit(0)
tmp = None
try:
    backup = path.with_name(path.name + ".bak")
    shutil.copy2(path, backup)
    mode = stat.S_IMODE(path.stat().st_mode)
    fd, tmp = tempfile.mkstemp(prefix=f".{path.name}.", dir=str(path.parent))
    with os.fdopen(fd, "w", encoding="utf-8", newline="") as handle:
        handle.write(new_text)
        handle.flush()
        os.fsync(handle.fileno())
    os.chmod(tmp, mode)
    os.replace(tmp, path)
    tmp = None
    try:
        dirfd = os.open(str(path.parent), os.O_RDONLY)
        try:
            os.fsync(dirfd)
        finally:
            os.close(dirfd)
    except OSError:
        pass
except OSError as error:
    warn(f"could not update {path}: {error}")
finally:
    if tmp:
        try:
            os.unlink(tmp)
        except OSError:
            pass
sys.exit(0)
PYEOF
fi
bin=$HOME/.local/bin
apps=${XDG_DATA_HOME:-$HOME/.local/share}/applications
mkdir -p "$bin" "$apps"
install -m 755 "$here/klass-mode" "$bin/klass-mode" 2>/dev/null || install -m 755 "$root/tools/klass-mode" "$bin/klass-mode"
# the converter the settings page's "Import niri config..." button runs
install -m 755 "$here/niri2klass.py" "$bin/niri2klass" 2>/dev/null || install -m 755 "$root/tools/niri2klass.py" "$bin/niri2klass" 2>/dev/null || true
# wallpaper colour helper for the Theme tab in the settings page
mkdir -p "$data/klass"
install -m 755 "$here/theme-palette.py" "$data/klass/theme-palette.py" 2>/dev/null || install -m 755 "$root/tools/theme-palette.py" "$data/klass/theme-palette.py" 2>/dev/null || true
install -m 755 "$(src_file theme-colorscheme.py)" "$data/klass/theme-colorscheme.py" 2>/dev/null || true
install -m 755 "$(src_file theme-integrate.py)" "$data/klass/theme-integrate.py" 2>/dev/null || true
install -m 755 "$(src_file theme-effective.py)" "$data/klass/theme-effective.py" 2>/dev/null || true
install -m 755 "$(src_file theme-kitty.py)" "$data/klass/theme-kitty.py" 2>/dev/null || true
install -m 755 "$(src_file theme-desktoptheme.py)" "$data/klass/theme-desktoptheme.py" 2>/dev/null || true
install -m 755 "$(src_file theme-kde.py)" "$data/klass/theme-kde.py" 2>/dev/null || true
install -m 755 "$(src_file theme-gtk.py)" "$data/klass/theme-gtk.py" 2>/dev/null || true
install -m 755 "$(src_file theme-tokens.py)" "$data/klass/theme-tokens.py" 2>/dev/null || true
if [ -d "$darkly/desktoptheme" ] && [ ! -d "$data/klass/desktoptheme" ]; then
    cp -r "$darkly/desktoptheme" "$data/klass/desktoptheme"
fi
install -m 644 "$(src_file glass-yapfast-theme.json)" "$data/klass/glass-yapfast-theme.json" 2>/dev/null || true
install -m 644 "$(src_file steam-theme.css)" "$data/klass/steam-theme.css" 2>/dev/null || true
install -m 755 "$(src_file klass-theme-auto)" "$data/klass/klass-theme-auto" 2>/dev/null || true
# Klass's bundled theme-switching script
install -m 755 "$(src_file klass)" "$bin/klass" 2>/dev/null || true
# Meta+Ctrl+Shift+K, unless something else already has it (kglobalacceld takes the shortcut from a .desktop file with X-KDE-Shortcuts)
shortcut=Meta+Ctrl+Shift+K
reject_bad_path "$bin"
if [ ! -f "$apps/klass-mode.desktop" ] && grep -rqs -- "$shortcut" "${XDG_CONFIG_HOME:-$HOME/.config}/kglobalshortcutsrc"; then
    shortcut=
fi
_desktop_bin=$(desktop_exec_arg "$bin/klass-mode")
cat >"$apps/klass-mode.desktop" <<DESKTOP
[Desktop Entry]
Type=Application
Name=Switch Klass / Plasma
Comment=Switch between Klass mode and Plasma mode
Icon=klass
Exec=$_desktop_bin toggle
Terminal=false
StartupNotify=false
Categories=Utility;
X-KDE-GlobalAccel-CommandShortcut=true
${shortcut:+X-KDE-Shortcuts=$shortcut}
DESKTOP
command -v kbuildsycoca6 >/dev/null 2>&1 && kbuildsycoca6 --noincremental >/dev/null 2>&1 || true
# ~/.local/bin in the session's PATH, for every shell (bash, zsh and fish don't all add it themselves): environment.d is
# read at login by Plasma's systemd session, Plasma's env script is the second way; terminals get it after a new login
if ! $effects_only; then
    cfg=${XDG_CONFIG_HOME:-$HOME/.config}
    mkdir -p "$cfg/environment.d" "$cfg/plasma-workspace/env"
    _bin_env=$(env_file_value "$bin")
    _bin_sq=$(shell_quote "$bin")
    _bin_pat=$(shell_quote ":$bin:")
    # shellcheck disable=SC2016
    printf 'PATH=%s${PATH:+:$PATH}\n' "$_bin_env" >"$cfg/environment.d/klass-path.conf"
    # shellcheck disable=SC2016
    printf 'case ":$PATH:" in *%s*) ;; *) PATH=%s${PATH:+:$PATH}; export PATH ;; esac\n' "$_bin_pat" "$_bin_sq" >"$cfg/plasma-workspace/env/klass-path.sh"
fi

# ---- klass-update: daily release check, rebuild of the effects after a KWin update ----------------------------------
# not on NixOS: it can't rebuild outside the nix shell (run this again in it after a KWin update)
if ! $nixos; then
step 99 "Adding klass-update"
install -m 755 "$(src_file klass-update)" "$bin/klass-update"
sysd=${XDG_CONFIG_HOME:-$HOME/.config}/systemd/user
mkdir -p "$sysd"
for u in klass-update.service klass-update.timer klass-update-kwin.service klass-update-login.service klass-update-gone.service; do
    install -m 644 "$(src_file systemd/$u)" "$sysd/$u"
done
# the path unit watches the KWin binary and its plugin folder, wherever this distro keeps them
watch=
for c in "$(command -v kwin_wayland 2>/dev/null)" /usr/bin/kwin_wayland "$sysplugindir/kwin"; do
    [ -e "$c" ] || continue
    reject_bad_path "$c"
    _watch_line="PathChanged=$(unit_path "$c")"
    printf '%s' "$watch" | grep -qxF "$_watch_line" || watch="${watch}${_watch_line}
"
done
cat >"$sysd/klass-update-kwin.path" <<UNIT
[Unit]
Description=Rebuild Klass's effects after a KWin update

[Path]
${watch}Unit=klass-update-kwin.service

[Install]
WantedBy=default.target
UNIT
cat >"$sysd/klass-theme-radius.service" <<UNIT
[Unit]
Description=Sync Klass Plasma style corners with the Rounded Corners radius

[Service]
Type=oneshot
TimeoutStartSec=2min
ExecStart=/usr/bin/env python3 $(systemd_quote "$data/klass/theme-desktoptheme.py") --sync-radius --reload --quiet
UNIT
cat >"$sysd/klass-theme-radius.path" <<UNIT
[Unit]
Description=Watch kwinrc for Klass Rounded Corners radius changes

[Path]
PathChanged=$(unit_path "$cfgdir/kwinrc")
Unit=klass-theme-radius.service

[Install]
WantedBy=default.target
UNIT
cat >"$sysd/klass-kde-repair.service" <<UNIT
[Unit]
Description=Repair Klass accent alpha values after KDE changes colors

[Service]
Type=oneshot
Nice=15
IOSchedulingClass=idle
TimeoutStartSec=2min
ExecStart=/usr/bin/env python3 $(systemd_quote "$data/klass/theme-kde.py") --repair --settle 0.8
UNIT
cat >"$sysd/klass-kde-repair.path" <<UNIT
[Unit]
Description=Watch kdeglobals for KDE accent rewrites of the Klass scheme

[Path]
PathChanged=$(unit_path "$cfgdir/kdeglobals")
Unit=klass-kde-repair.service

[Install]
WantedBy=default.target
UNIT
# System Settings > KWin Scripts and the KDE Store's "Get New" page remove only the script folder: this unit notices when
# it is gone and runs uninstall.sh for the rest (klass-update gone). It does not depend on the automatic updates being on.
cat >"$sysd/klass-update-gone.path" <<UNIT
[Unit]
Description=Remove the rest of Klass when its script is deleted

[Path]
PathChanged=$(unit_path "$data/kwin/scripts")
Unit=klass-update-gone.service

[Install]
WantedBy=default.target
UNIT
# man pages and shell completions of the three commands (the completions come from the commands themselves)
xdg_data=${XDG_DATA_HOME:-$HOME/.local/share}
xdg_conf=${XDG_CONFIG_HOME:-$HOME/.config}
mkdir -p "$xdg_data/man/man1" "$xdg_data/bash-completion/completions" "$xdg_data/zsh/site-functions" "$xdg_conf/fish/completions"
for t in klass-mode klass-update niri2klass; do
    install -m 644 "$(src_file man/$t.1)" "$xdg_data/man/man1/$t.1" 2>/dev/null || true
    [ -x "$bin/$t" ] || continue
    if [ "$t" = niri2klass ]; then sub=--completion; else sub=completion; fi
    "$bin/$t" $sub bash >"$xdg_data/bash-completion/completions/$t" 2>/dev/null || rm -f "$xdg_data/bash-completion/completions/$t"
    "$bin/$t" $sub zsh >"$xdg_data/zsh/site-functions/_$t" 2>/dev/null || rm -f "$xdg_data/zsh/site-functions/_$t"
    "$bin/$t" $sub fish >"$xdg_conf/fish/completions/$t.fish" 2>/dev/null || rm -f "$xdg_conf/fish/completions/$t.fish"
done
# a copy of this release: klass-update rebuilds the effects from it without downloading anything
version=$build_version
rel=$statedir/release
if [ "$root" != "$rel" ] && [ "$here" != "$rel" ]; then
    release_tmp=$rel.new
    rm -rf "$release_tmp" 2>/dev/null || true
    rel_ok=true
    if ! mkdir -p "$release_tmp/systemd"; then rel_ok=false; fi
    if $rel_ok; then
        for _d in "$root/package" "$root/effect" "$root/effect-cpp"; do
            [ -e "$_d" ] || continue
            if ! cp -r "$_d" "$release_tmp/"; then rel_ok=false; break; fi
        done
    fi
    if $rel_ok && [ -d "$root/locale" ]; then cp -r "$root/locale" "$release_tmp/" || rel_ok=false; fi
    if $rel_ok && [ -d "$darkly" ]; then cp -r "$darkly" "$release_tmp/darkly-fork" || rel_ok=false; fi
    if $rel_ok; then
        rm -rf "$release_tmp/effect-cpp/build" "$release_tmp/darkly-fork/build"
        set_script_version "$release_tmp/package/metadata.json"
        cp -r "$(src_file man)" "$release_tmp/man" 2>/dev/null || true
        for f in install.sh uninstall.sh klass-mode niri2klass.py theme-palette.py theme-colorscheme.py theme-integrate.py theme-effective.py theme-kitty.py theme-desktoptheme.py theme-kde.py theme-gtk.py theme-tokens.py glass-yapfast-theme.json steam-theme.css klass-theme-auto klass klass-update; do
            if ! cp "$(src_file "$f")" "$release_tmp/$f"; then rel_ok=false; break; fi
        done
    fi
    if $rel_ok; then
        for _u in klass-update.service klass-update.timer klass-update-kwin.service klass-update-login.service klass-update-gone.service; do
            if ! cp "$sysd/$_u" "$release_tmp/systemd/$_u"; then rel_ok=false; break; fi
        done
    fi
    if $rel_ok && { [ ! -f "$release_tmp/install.sh" ] || [ ! -f "$release_tmp/package/metadata.json" ]; }; then rel_ok=false; fi
    if $rel_ok; then
        rel_old=$rel.old
        rm -rf "$rel_old" 2>/dev/null || true
        if [ -d "$rel" ] && ! mv "$rel" "$rel_old"; then rel_ok=false; fi
        if $rel_ok && mv "$release_tmp" "$rel"; then
            release_tmp=
            rm -rf "$rel_old" 2>/dev/null || true
        else
            if [ -d "$rel_old" ] && [ ! -e "$rel" ]; then mv "$rel_old" "$rel" 2>/dev/null || true; fi
            rm -rf "$release_tmp" 2>/dev/null || true
            release_tmp=
            echo "install.sh: could not prepare the release copy for klass-update; the previous copy was kept." >&2
        fi
    else
        rm -rf "$release_tmp" 2>/dev/null || true
        release_tmp=
        echo "install.sh: could not prepare the release copy for klass-update; the previous copy was kept." >&2
    fi
fi
[ -n "$version" ] && echo "$version" >"$statedir/version"
case $updates in
    on) "$bin/klass-update" on >/dev/null 2>&1 || true ;;
    off) "$bin/klass-update" off >/dev/null 2>&1 || true ;;
    *) if [ ! -e "$statedir/updates-off" ]; then "$bin/klass-update" on >/dev/null 2>&1 || true; fi ;;
esac
if command -v systemctl >/dev/null 2>&1 && systemctl --user list-units >/dev/null 2>&1; then
    systemctl --user daemon-reload >/dev/null 2>&1 || true
    systemctl --user enable --now klass-update-gone.path klass-theme-radius.path klass-kde-repair.path >/dev/null 2>&1 || true
fi
fi

# ---- start in Klass mode (settings and effects switch at runtime where KWin allows it) ----------------------------
step 99 "Starting Klass mode"
applied=false
if qd org.kde.KWin /KWin org.kde.KWin.reconfigure >/dev/null 2>&1; then
    applied=true
    for e in klass_animations klass_decorations klass_desktop_switch klass_motion klass_swipe klass_mirror klass_overview; do
        qd org.kde.KWin /Effects org.kde.kwin.Effects.unloadEffect $e >/dev/null 2>&1 || true
    done
    # a new version of the script: stop the running one, klass-mode starts it again
    qd org.kde.KWin /Scripting org.kde.kwin.Scripting.unloadScript klass >/dev/null 2>&1 || true
    # KWin deletes it a moment later: until then klass-mode would take it for the running one
    for _ in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20 21 22 23 24 25 26 27 28 29 30; do
        [ "$(qd org.kde.KWin /Scripting org.kde.kwin.Scripting.isScriptLoaded klass 2>/dev/null)" = true ] || break
        sleep 0.1
    done
    q "$bin/klass-mode" klass || true
else
    w Plugins klassEnabled true
fi

# the Shortcuts page looks up an icon named after the shortcut group, "klass"
icons=${XDG_DATA_HOME:-$HOME/.local/share}/icons/hicolor
for kwin_icon in /usr/share/icons/breeze/apps/48/kwin.svg /usr/share/icons/hicolor/scalable/apps/kwin.svg; do
    if [ -f "$kwin_icon" ]; then
        mkdir -p "$icons/scalable/apps"
        ln -sf "$kwin_icon" "$icons/scalable/apps/klass.svg"
        break
    fi
done
if [ ! -e "$icons/scalable/apps/klass.svg" ]; then
    kwin_icon=$(find /usr/share/icons/hicolor -name 'kwin.png' 2>/dev/null | sort -V | tail -1)
    if [ -n "$kwin_icon" ]; then
        mkdir -p "$icons/48x48/apps"
        ln -sf "$kwin_icon" "$icons/48x48/apps/klass.png"
    fi
fi

bar_done
relogin=false
$applied || relogin=true
$compiled && [ -n "$old_effects" ] && relogin=true
$need_login && relogin=true
if $need_login && $compiled; then
    echo "KWin needs a new login to find the effects in $plugindir. Until then Klass's settings show KWin's plain page;"
    echo "after logging in, run ./install.sh again to get the settings page with the reset buttons."
fi
if $nixos && $compiled; then
    echo "NixOS: KWin finds the effects through QT_PLUGIN_PATH=$plugindir (set in environment.d/klass.conf and"
    echo "plasma-workspace/env/klass.sh of ${XDG_CONFIG_HOME:-$HOME/.config}) and the shaders in $data/kwin/shaders. There is no"
    echo "klass-update here: after a KWin update run this again in a nix shell with the new KWin (or use the flake)."
fi
if $applied; then
    echo "Klass installed and running. Switch between Klass and Plasma with Meta+Ctrl+Shift+K or: klass-mode toggle"
fi
# zsh and fish don't add ~/.local/bin to PATH by themselves
case ":$PATH:" in
    *":$bin:"*) ;;
    *) echo "Note: terminals find klass-mode and klass-update after your next login. Until then run them as $bin/klass-update." ;;
esac
$relogin || exit 0
if $applied; then
    echo "KWin keeps the old effects until you log in again: log out and back in to use the new ones."
else
    echo "Done. Log out and log back in to finish."
fi
if ! $yes && $tty; then
    printf 'Log out now? [y/N] '
    read -r answer </dev/tty || answer=
    case $answer in
        [yY]*)
            qd org.kde.Shutdown /Shutdown org.kde.Shutdown.logout >/dev/null 2>&1 ||
                qd org.kde.ksmserver /KSMServer org.kde.KSMServerInterface.logout 0 0 0 >/dev/null 2>&1 ||
                echo "Couldn't log out automatically; please log out yourself." >&2
            ;;
    esac
fi
