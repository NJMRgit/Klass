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

valid_digest() {
    [ "${#1}" -eq 64 ] || return 1
    case $1 in *[!0-9a-f]*) return 1 ;; esac
    return 0
}
# safe_extract ARCHIVE DEST: reject traversal, absolute paths and escaping links before tar unpacks it
safe_extract() {
    python3 -I - "$1" "$2" <<'PY'
import posixpath, sys, tarfile
archive = sys.argv[1]
try:
    with tarfile.open(archive, "r:gz") as tf:
        for member in tf.getmembers():
            name = member.name
            if not name or name.startswith("/") or "\\" in name or "\0" in name:
                raise ValueError("unsafe member path: %r" % (name,))
            norm = posixpath.normpath(name)
            if norm == ".":
                if not member.isdir():
                    raise ValueError("unsafe member path: %r" % (name,))
                continue
            if norm == ".." or norm.startswith("../") or norm.startswith("/"):
                raise ValueError("unsafe member path: %r" % (name,))
            if member.issym() or member.islnk():
                link = member.linkname
                if not link or link.startswith("/") or "\\" in link or "\0" in link:
                    raise ValueError("unsafe link target: %r" % (link,))
                base = posixpath.dirname(norm) if member.issym() else ""
                target = posixpath.normpath(posixpath.join(base, link))
                if target in (".", "..") or target.startswith("../") or target.startswith("/"):
                    raise ValueError("escaping link: %r -> %r" % (name, link))
            elif not (member.isfile() or member.isdir()):
                raise ValueError("unsupported archive entry: %r" % (name,))
except (tarfile.TarError, OSError, ValueError) as error:
    print(error, file=sys.stderr)
    sys.exit(1)
PY
}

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
    # the terminal the user chose in System Settings, then the usual ones; gnome-terminal and ptyxis take "--" for the command.
    # Keep all arguments of the configured terminal command (no shell word splitting).
    chosen=$(kreadconfig6 --file kdeglobals --group General --key TerminalApplication 2>/dev/null) || chosen=
    if command -v python3 >/dev/null 2>&1; then
        xdg_open_path=$(command -v xdg-open 2>/dev/null) || xdg_open_path=
        python3 -I - "$chosen" "$here/install-full.sh" "$page" "$xdg_open_path" <<'PY'
import os, shlex, shutil, subprocess, sys
chosen, script, page, xdg_open = sys.argv[1:5]
candidates = [chosen] + ["konsole", "x-terminal-emulator", "gnome-terminal", "ptyxis", "kitty",
                         "alacritty", "xfce4-terminal", "xterm"]
for candidate in candidates:
    if not candidate:
        continue
    try:
        parts = shlex.split(candidate)
    except ValueError:
        parts = candidate.split()
    if not parts:
        continue
    exe = parts[0]
    if not (shutil.which(exe) or (os.path.isabs(exe) and os.access(exe, os.X_OK))):
        continue
    flag = "--" if os.path.basename(exe) in ("gnome-terminal", "ptyxis") else "-e"
    args = [exe] + parts[1:] + [flag, "sh", script, "run"]
    try:
        subprocess.Popen(args, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                         stderr=subprocess.DEVNULL, start_new_session=True, close_fds=True)
    except OSError:
        continue
    print("terminal " + os.path.basename(exe))
    sys.exit(0)
if xdg_open:
    try:
        subprocess.Popen([xdg_open, page], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                         stderr=subprocess.DEVNULL, start_new_session=True, close_fds=True)
        print("page " + page)
        sys.exit(2)
    except OSError:
        pass
print("none")
sys.exit(1)
PY
        exit $?
    fi
    term=
    for c in "${chosen%%[[:space:]]*}" konsole x-terminal-emulator gnome-terminal ptyxis kitty alacritty xfce4-terminal xterm; do
        [ -n "$c" ] || continue
        case $c in *" "*) continue ;; esac
        command -v "$c" >/dev/null 2>&1 && { term=$c; break; }
    done
    if [ -n "$term" ]; then
        case $(basename "$term") in gnome-terminal | ptyxis) flag=-- ;; *) flag=-e ;; esac
        if command -v setsid >/dev/null 2>&1; then
            setsid -f "$term" "$flag" sh "$here/install-full.sh" run </dev/null >/dev/null 2>&1
        else
            nohup "$term" "$flag" sh "$here/install-full.sh" run </dev/null >/dev/null 2>&1 &
        fi
        echo "terminal $(basename "$term")"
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
    command -v python3 >/dev/null 2>&1 || die "python3 is needed"
    tag=v$version
    asset=klass_$(printf '%s' "$version" | tr . _).tar.gz
    case $asset in */* | *..* | .*) die "invalid release asset name $asset" ;; esac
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
    url=
    want=
    if [ -n "${KLASS_FULL_TARBALL:-}" ]; then
        cp "$KLASS_FULL_TARBALL" "$work/$asset" || die "can't read $KLASS_FULL_TARBALL"
        want=${KLASS_FULL_SHA256:-}
        valid_digest "$want" || die "KLASS_FULL_SHA256 must be the 64-character sha256 of the tarball"
    else
        command -v curl >/dev/null 2>&1 || die "curl is needed"
        echo "Looking up the release $tag ..."
        curl -fsS --max-time 30 -H 'Accept: application/vnd.github+json' -o "$work/release.json" \
            "https://api.github.com/repos/$repo/releases/tags/$tag" || die "can't find the release $tag on GitHub (offline? see $page)"
        # validate the URL and digest in Python and write them one per line (no shell word splitting/globbing)
        if ! python3 -I - "$work/release.json" "$asset" "$repo" >"$work/release.fields" <<'PY'
import json, re, sys
manifest, asset, repo = sys.argv[1:4]
try:
    data = json.load(open(manifest, encoding="utf-8"))
    assets = data.get("assets", [])
    if not isinstance(assets, list):
        raise ValueError("assets is not a list")
    found = None
    for item in assets:
        if isinstance(item, dict) and item.get("name") == asset:
            found = item
            break
    if found is None:
        raise ValueError("release has no %s" % asset)
    url = found.get("browser_download_url")
    if not isinstance(url, str) or not url.startswith("https://github.com/" + repo + "/releases/download/"):
        raise ValueError("unexpected download URL")
    if not url.endswith("/" + asset) or ".." in url or any(ch.isspace() or ch in "\\\\" for ch in url):
        raise ValueError("invalid download URL")
    digest = found.get("digest") or ""
    if not isinstance(digest, str) or not digest.startswith("sha256:"):
        raise ValueError("release has no sha256 digest")
    digest = digest[7:]
    if not re.fullmatch(r"[0-9a-f]{64}", digest):
        raise ValueError("release has an invalid sha256 digest")
    print(url)
    print(digest)
except (OSError, ValueError, AttributeError) as error:
    print("install-full: %s" % error, file=sys.stderr)
    sys.exit(1)
PY
        then
            die "the release metadata for $tag is invalid or has no sha256 digest"
        fi
        { IFS= read -r url; IFS= read -r want; } <"$work/release.fields" || die "could not read the release metadata"
        [ -n "$url" ] || die "the release $tag has no download URL for $asset"
        valid_digest "$want" || die "the release has no valid sha256 digest"
        echo "Downloading $url ..."
        curl -fL --progress-bar --max-time 900 -o "$work/$asset" "$url" || die "the download failed"
    fi
    got=$(sha256sum "$work/$asset" | cut -d' ' -f1) || die "could not hash the download"
    [ "$got" = "$want" ] || die "the download does not match its sha256 (got $got, expected $want): not installing"
    echo "sha256 ok: $got"
    mkdir "$work/x" && safe_extract "$work/$asset" "$work/x" && tar -xzf "$work/$asset" --no-same-owner --no-same-permissions -C "$work/x" || die "can't unpack $asset (unsafe or corrupt archive)"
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
