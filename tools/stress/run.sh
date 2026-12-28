#!/bin/sh
# host side: run scenarios in the container, one nested KWin session for the whole list; output in /st/run-<tag>.out
#   run.sh TAG scenario [scenario...]        (deploy.sh first)
C=${C:-ksr-kdelinux}; tag=${1:?usage: run.sh TAG scenario [scenario...]}; shift
case $tag in
    ''|*[!A-Za-z0-9_-]*) echo "run.sh: TAG must match [A-Za-z0-9_-]+" >&2; exit 2 ;;
esac
# Pass TAG and scenario names as positional arguments into the container's fixed script;
# nothing from the caller is interpolated into a shell command string.
exec podman exec -e SAVETAG -e SAVEREF -e OVCASES -e EXTRA -e DESKTOPS -e W -e H "$C" sh -c '
ulimit -c 0
cd /st || exit 1
tag=$1; shift
timeout 3000 ./start.sh stress.py "$@" 2>&1 | grep --line-buffered -v -E "dbus-daemon|portal|^\$|fuse" > "/st/run-$tag.out"
' sh "$tag" "$@"
