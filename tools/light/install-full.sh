#!/bin/sh
# Part of the KDE Store (light) build of Klass only: turns it into the full install. The script's popup runs
#   sh install-full.sh status    prints "light VERSION", or "full" when a full install is on this machine
#   sh install-full.sh launch    opens a terminal that runs "install-full.sh run" (the releases page when there is none)
# and "run" is what the terminal shows, step by step: it downloads klass_X.tar.gz of the release that matches this script's
# version from github.com/NJMRgit/klass, checks its sha256 against the one GitHub publishes with the release, unpacks it
# to a temporary folder and runs its install.sh (which builds the effects and asks for sudo itself, only for build packages).
# Nothing is done before the user presses the popup's button, and "run" waits for Enter before it downloads anything.
# Test hooks: KLASS_FULL_TARBALL=/path/klass_X.tar.gz uses that file instead of downloading, KLASS_FULL_SHA256 is its checksum,
# KLASS_FULL_INSTALL_ARGS are extra options for install.sh (--yes --no-sudo).
set -u

here=$(cd "$(dirname "$0")" && pwd)
version=$(sed -n 's/.*"Version": *"\([^"]*\)".*/\1/p' "$here/../../metadata.json" 2>/dev/null | head -1)
version=${version%%+*}   # a git build of the script says 1.3+git.abc1234; the release it matches is 1.3
repo=NJMRgit/klass
data=${XDG_DATA_HOME:-$HOME/.local/share}
page=https://github.com/$repo/releases

full_installed() {
    [ -e "$data/klass/release/install.sh" ] && return 0
    # the installer's place, then the system's (a distro or AUR package, Nix profiles)
    [ -n "$(find "$HOME/.local/lib/qt6/plugins/kwin" /usr/lib/qt6/plugins/kwin /usr/lib64/qt6/plugins/kwin /usr/lib/*/qt6/plugins/kwin \
        "$HOME/.nix-profile/lib/qt-6/plugins/kwin" /run/current-system/sw/lib/qt-6/plugins/kwin -name 'klass_*.so' 2>/dev/null | head -1)" ]
}

case ${1:-} in
status)
    if full_installed || [ -z "$version" ]; then echo full; else echo "light $version"; fi
    ;;

launch)
    # the terminal the user chose in System Settings, then the usual ones; gnome-terminal and ptyxis take "--" for the command
    chosen=$(kreadconfig6 --file kdeglobals --group General --key TerminalApplication 2>/dev/null) || chosen=
    term=
    for c in "$chosen" konsole x-terminal-emulator gnome-terminal ptyxis kitty alacritty xfce4-terminal xterm; do
        [ -n "$c" ] || continue
        # shellcheck disable=SC2086
        set -- $c
        command -v "$1" >/dev/null 2>&1 && { term=$1; break; }
    done
    if [ -n "$term" ]; then
        case $term in gnome-terminal | ptyxis) flag=-- ;; *) flag=-e ;; esac
        if command -v setsid >/dev/null 2>&1; then
            setsid -f "$term" "$flag" sh "$here/install-full.sh" run </dev/null >/dev/null 2>&1
        else
            nohup "$term" "$flag" sh "$here/install-full.sh" run </dev/null >/dev/null 2>&1 &
        fi
        echo "terminal $term"
        exit 0
    fi
    # no terminal: the releases page, where the download and the steps are
    if command -v xdg-open >/dev/null 2>&1; then
        xdg-open "$page" </dev/null >/dev/null 2>&1 &
        echo "page $page"
        exit 2
    fi
    echo none
    exit 1
    ;;

run)
    pause() { printf '\nPress Enter to close. '; { read -r _ </dev/tty; } 2>/dev/null || read -r _ || true; }
    die() { echo "install-full: $*" >&2; pause; exit 1; }
    [ -n "$version" ] || die "can't read the version of this script"
    tag=v$version
    asset=klass_$(printf '%s' "$version" | tr . _).tar.gz
    work=$(mktemp -d) || die "no temporary folder"
    trap 'rm -rf "$work"' EXIT
    echo "Klass $version, the full version"
    echo
    echo "This will:"
    echo "  1. download $asset from $page/tag/$tag"
    echo "  2. check it against the sha256 GitHub lists for that release"
    echo "  3. unpack it in a temporary folder and run its install.sh, which builds Klass's effects for your KWin"
    echo "     (it asks before it uses sudo, for build packages only) and replaces this light version"
    echo "Nothing else is changed. Stop now with Ctrl+C."
    printf '\nPress Enter to go on. '
    { read -r _ </dev/tty; } 2>/dev/null || read -r _ || exit 1
    if [ -n "${KLASS_FULL_TARBALL:-}" ]; then
        cp "$KLASS_FULL_TARBALL" "$work/$asset" || die "can't read $KLASS_FULL_TARBALL"
        want=${KLASS_FULL_SHA256:-}
    else
        command -v curl >/dev/null 2>&1 || die "curl is needed"
        command -v python3 >/dev/null 2>&1 || die "python3 is needed"
        echo "Looking up the release $tag ..."
        curl -fsS --max-time 30 -H 'Accept: application/vnd.github+json' -o "$work/release.json" \
            "https://api.github.com/repos/$repo/releases/tags/$tag" || die "can't find the release $tag on GitHub (offline? see $page)"
        # prints the download URL and the sha256 of the asset (or - without one)
        set -- $(python3 -I - "$work/release.json" "$asset" <<'PY'
import json, sys
try:
    d = json.load(open(sys.argv[1]))
    for a in d.get("assets", []):
        if a.get("name") == sys.argv[2]:
            dg = a.get("digest") or ""
            print(a.get("browser_download_url") or "-", dg[7:] if dg.startswith("sha256:") else "-")
            break
    else:
        print("- -")
except (OSError, ValueError, AttributeError):
    print("- -")
PY
        )
        url=${1:--} want=${2:--}
        [ "$url" != - ] || die "the release $tag has no $asset"
        [ "$want" != - ] || want=
        echo "Downloading $url ..."
        curl -fL --progress-bar --max-time 900 -o "$work/$asset" "$url" || die "the download failed"
    fi
    got=$(sha256sum "$work/$asset" | cut -d' ' -f1)
    if [ -n "$want" ]; then
        [ "$got" = "$want" ] || die "the download does not match its sha256 (got $got, expected $want): not installing"
        echo "sha256 ok: $got"
    else
        echo "GitHub lists no sha256 for this release; the download's is $got."
        printf 'Install it anyway? [y/N] '
        { read -r a </dev/tty; } 2>/dev/null || read -r a || a=
        case $a in [yY]*) ;; *) echo "Nothing installed."; pause; exit 1 ;; esac
    fi
    mkdir "$work/x" && tar -xzf "$work/$asset" --no-same-owner -C "$work/x" || die "can't unpack $asset"
    dir=$(find "$work/x" -mindepth 1 -maxdepth 1 -type d | head -1)
    [ -n "$dir" ] && [ -f "$dir/install.sh" ] || die "$asset has no install.sh"
    echo
    # shellcheck disable=SC2086
    sh "$dir/install.sh" ${KLASS_FULL_INSTALL_ARGS:-}
    rc=$?
    echo
    if [ $rc -eq 0 ]; then echo "Klass $version is installed."; else echo "install.sh stopped (exit $rc); the light version is still there."; fi
    pause
    exit $rc
    ;;

*)
    echo "usage: install-full.sh status | launch | run" >&2
    exit 2
    ;;
esac
