#!/bin/sh
# KDE Linux (KDE's own image-based distro, https://kde.org/linux) build and install-test image, no root needed:
#   sh tools/container/kdelinux.sh [KDE_LINUX_VERSION]     (default: the newest testing image, e.g. 202612110721)
# Downloads the official live ISO from KDE's S3 bucket (what files.kde.org/kde-linux redirects to, ~8 GB), checks it against
# the published SHA256SUMS, extracts the root filesystem (an erofs partition inside the ISO) with fsck.erofs in a throwaway
# Ubuntu container, imports it as localhost/klass-kdelinux:base and adds what the nested-KWin test (tools/test-mode.sh) needs
# on top (Containerfile.kdelinux). The result is localhost/klass-kdelinux:latest: KDE Linux's own userland (KWin from KDE git,
# 6.8.80 in the 2026-12-11 image, with its headers, cmake and g++ in /usr) and nothing else. About 10 GB of disk (during the build up to 40 GB: the import copies the tree twice); the ISO and
# the extracted tree are deleted at the end (KLASS_KEEP_DL=1 keeps them).
# The PGP signature SHA256SUMS.gpg is not checked (KDE's signing key is on no key server); the sums file comes from the same bucket.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
base=${KLASS_KDL_WORK-${HOME:?HOME is not set}/.local/state/klass-wt/kdl-dl}
case $base in
    '' | / | . | .. | /*..* | *'/../'* | *'/..' | *'/./'* | *'/.' | *'//'*)
        echo "kdelinux.sh: unsafe KLASS_KDL_WORK '$base' (need a dedicated work directory)" >&2
        exit 1 ;;
esac
case $base in
    /*) ;;
    *) echo "kdelinux.sh: KLASS_KDL_WORK must be an absolute path" >&2; exit 1 ;;
esac
while [ "${base%/}" != "$base" ] && [ "$base" != / ]; do base=${base%/}; done
work=$base/klass-kdl
case $work in '' | / | /root | /root/*) echo "kdelinux.sh: refusing unsafe work directory '$work'" >&2; exit 1 ;; esac
bucket=https://kde-linux-images.s3.kde.org/testing
ubuntu_base=docker.io/library/ubuntu:26.04@sha256:a8417def3fc37c2d8cf513fe69ef871d415a45a27847779fae461c5047710edd
tarfile=
cleanup() { if [ -n "${tarfile:-}" ]; then rm -f -- "$tarfile"; fi; }
trap cleanup EXIT
mkdir -p "$work/root"
cd "$work"
curl -fsS -o SHA256SUMS "$bucket/SHA256SUMS"
ver=${1:-$(sed -n 's/.*kde-linux_\([0-9]*\)\.iso$/\1/p' SHA256SUMS | sort -n | tail -1)}
case $ver in '' | *[!0-9]*) echo "kdelinux.sh: invalid KDE Linux version '$ver'" >&2; exit 1 ;; esac
iso=kde-linux_$ver.iso
want=$(awk -v f="$iso" '$2 == f { print $1 }' SHA256SUMS)
[ -n "$want" ] || { echo "no $iso in SHA256SUMS" >&2; exit 1; }
if [ ! -f "$iso" ] || [ "$(sha256sum "$iso" | cut -d' ' -f1)" != "$want" ]; then
    # the bucket sometimes throttles one connection to a crawl: resume, and retry on every error
    curl -fS --http1.1 --retry 50 --retry-delay 3 --retry-all-errors -C - -O "$bucket/$iso"
fi
[ "$(sha256sum "$iso" | cut -d' ' -f1)" = "$want" ] || { echo "checksum of $iso does not match SHA256SUMS" >&2; exit 1; }
# the ISO is a GPT disk; the partition called KDELinuxLive holds the erofs root filesystem
off=$(python3 -I - "$iso" <<'PY'
import struct, sys
f = open(sys.argv[1], 'rb'); f.seek(512); h = f.read(92)
lba, n, sz = struct.unpack('<Q', h[72:80])[0], *struct.unpack('<II', h[80:88])
f.seek(lba * 512)
for _ in range(n):
    e = f.read(sz)
    if e[56:128].decode('utf-16le').strip('\0') == 'KDELinuxLive':
        print(struct.unpack('<Q', e[32:40])[0] * 512)
PY
)
[ -n "$off" ] || { echo "no KDELinuxLive partition in $iso" >&2; exit 1; }
rm -rf -- "$work/root/r"
podman run --rm --ulimit core=0 --cpus=3 -v "$work:/dl" "$ubuntu_base" sh -c "
    apt-get update -qq >/dev/null && apt-get install -y -qq erofs-utils >/dev/null &&
    mkdir -p /dl/root/r && fsck.erofs --offset=$off --extract=/dl/root/r --preserve --overwrite /dl/$iso"
# the tree holds files of the container's subuids: work on it from inside the user namespace. Drop what a test never needs
# (4 GB of preinstalled flatpaks, firmware, kernel modules, wallpapers, container and Rust tooling): 15 GB become 9 GB
podman unshare sh -c 'cd "$1" && rm -rf usr/share/factory/var/lib/flatpak usr/lib/firmware usr/lib/modules usr/lib/rustlib usr/lib/incus usr/lib/docker usr/share/wallpapers' sh "$work/root/r"
tarfile=$work/root.tar
rm -f -- "$tarfile"
podman unshare tar --numeric-owner -C "$work/root/r" -cf "$tarfile" .
podman import --change 'ENV LANG=C.UTF-8' --change 'CMD ["/bin/sh"]' "$tarfile" localhost/klass-kdelinux:base
rm -f -- "$tarfile"
tarfile=
podman build --ulimit core=0 -t localhost/klass-kdelinux:latest -f "$here/Containerfile.kdelinux" "$here"
if [ -z "${KLASS_KEEP_DL:-}" ]; then
    podman unshare rm -rf -- "$work/root" || rm -rf -- "$work/root"
    rm -f -- "$work/$iso"
    podman rmi localhost/klass-kdelinux:base >/dev/null 2>&1 || true
fi
podman run --rm --ulimit core=0 localhost/klass-kdelinux:latest sh -c '. /etc/os-release; echo "$PRETTY_NAME $VERSION_ID"; kwin_wayland --version'
