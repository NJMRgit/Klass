#!/bin/sh
# Runs tools/test-mode.sh as three shards in three containers at the same time and prints the combined result.
#   tools/test-mode-par.sh STAGED_DIR IMAGE TAG [WORKDIR]
# STAGED_DIR: the repository as the container sees it at /m (no node_modules, no .git); it is not changed except for the effects'
#   build tree, which a first short container leaves in STAGED_DIR/.klass-build-seed, so the shards do not compile three times.
# IMAGE: localhost/ksr-kdelinux:gpu (Arch) or localhost/klass-kubuntu:26.04. TAG: a short word for the names (a, k, ...).
# WORKDIR (default ~/.local/state/klass-wt): shard copies in mnt-sh<N><TAG>, logs in mnt-sh<N><TAG>.log, containers kv-sh<N><TAG>.
# Environment: CPUS per shard container (default 1.3: two images at once are six containers on eight cores), SEED_CPUS (4),
# KLASS_SHARD_MAP (passed on), KEEP=1 keeps the shard copies.
set -u
staged=${1:?usage: test-mode-par.sh STAGED_DIR IMAGE TAG [WORKDIR]}
image=${2:?image}
tag=${3:?tag}
work=${4:-$HOME/.local/state/klass-wt}
cpus=${CPUS:-1.3}
seed_cpus=${SEED_CPUS:-4}

case $tag in
    ''|*[!A-Za-z0-9_-]*) echo "test-mode-par.sh: TAG must match [A-Za-z0-9_-]+" >&2; exit 2 ;;
esac
case $cpus in ''|*[!0-9.]*) echo "test-mode-par.sh: invalid CPUS" >&2; exit 2 ;; esac
case $seed_cpus in ''|*[!0-9.]*) echo "test-mode-par.sh: invalid SEED_CPUS" >&2; exit 2 ;; esac

mkdir -p "$work" || exit 2
work=$(cd "$work" && pwd -P) || exit 2
case $work in /|'') echo "test-mode-par.sh: refusing unsafe workdir '$work'" >&2; exit 2 ;; esac
[ "$staged" != / ] && [ -f "$staged/tools/test-mode.sh" ] || {
    echo "test-mode-par.sh: STAGED_DIR is not a klass checkout: $staged" >&2
    exit 2
}
staged=$(cd "$staged" && pwd -P) || exit 2
case $staged in /|'') echo "test-mode-par.sh: refusing unsafe staged dir '$staged'" >&2; exit 2 ;; esac

# Mark the workdir as ours before any recursive delete; every path removed below must be
# a direct child of this directory and must never be the workdir or filesystem root.
marker="$work/.klass-test-mode-par"
: >"$marker" || exit 2
chmod 600 "$marker" 2>/dev/null || true

safe_rm() {
    _target=$1
    [ -e "$marker" ] || { echo "test-mode-par.sh: missing workdir marker" >&2; exit 2; }
    case $_target in
        "$work"/*) ;;
        *) echo "test-mode-par.sh: refusing to remove path outside workdir: $_target" >&2; exit 2 ;;
    esac
    [ "$_target" != "$work" ] || { echo "test-mode-par.sh: refusing to remove workdir itself" >&2; exit 2; }
    [ ! -L "$_target" ] || { echo "test-mode-par.sh: refusing symlink target: $_target" >&2; exit 2; }
    rm -rf -- "$_target"
}

case $image in
    *kubuntu*) devs="--device /dev/dri/renderD128 --device /dev/dri/card1"; mounts="" ;;
    *) devs="--device /dev/dri"; mounts="-v /usr/include/vulkan:/usr/include/vulkan:ro -v /usr/include/vk_video:/usr/include/vk_video:ro" ;;
esac
run() { # NAME CPUS MOUNTDIR LOG [env...]: one container, test-mode.sh in it
    _name=$1 _cpus=$2 _dir=$3 _log=$4; shift 4
    _sync= _envfile=
    case $_name in kv-sh0*) ;; *) _sync=$work/sync-$tag ;; esac
    _envfile=$work/.env-$_name
    : >"$_envfile"
    for _e in "$@"; do
        case $_e in
            [A-Za-z_][A-Za-z0-9_]*=*) printf '%s\n' "$_e" >>"$_envfile" ;;
            *) echo "test-mode-par.sh: invalid environment entry: $_e" >&2; exit 2 ;;
        esac
    done
    if [ "$_cpus" = "$seed_cpus" ]; then
        # shellcheck disable=SC2086
        flock "$work/build.lock" nice -n 19 podman run --rm --name "$_name" --cpus="$_cpus" $devs --group-add keep-groups --ulimit core=0 $mounts \
            --env-file "$_envfile" -v "$_dir:/m:Z" ${_sync:+-v "$_sync:/sync:z"} "$image" sh /m/tools/test-mode.sh /m >"$_log" 2>&1
    else
        # shellcheck disable=SC2086
        nice -n 19 podman run --rm --name "$_name" --cpus="$_cpus" $devs --group-add keep-groups --ulimit core=0 $mounts \
            --env-file "$_envfile" -v "$_dir:/m:Z" ${_sync:+-v "$_sync:/sync:z"} "$image" sh /m/tools/test-mode.sh /m >"$_log" 2>&1
    fi
    _rc=$?
    rm -f -- "$_envfile"
    return $_rc
}
t0=$(date +%s)
safe_rm "$work/sync-$tag"; mkdir -p "$work/sync-$tag"
# the effects are compiled once
if [ -e "$staged/.klass-build-seed" ]; then rm -rf -- "$staged/.klass-build-seed"; fi
run "kv-sh0$tag" "$seed_cpus" "$staged" "$work/mnt-sh0$tag.log" KLASS_SEED_ONLY=1
[ -d "$staged/.klass-build-seed" ] || { echo "seed build failed, see $work/mnt-sh0$tag.log" >&2; tail -5 "$work/mnt-sh0$tag.log" >&2; exit 2; }
t1=$(date +%s)
for n in 1 2 3; do
    safe_rm "$work/mnt-sh$n$tag"
    cp -a "$staged" "$work/mnt-sh$n$tag"
done
for n in 1 2 3; do
    run "kv-sh$n$tag" "$cpus" "$work/mnt-sh$n$tag" "$work/mnt-sh$n$tag.log" "KLASS_SHARD=$n" ${KLASS_SHARD_MAP:+"KLASS_SHARD_MAP=$KLASS_SHARD_MAP"} &
done
wait
t2=$(date +%s)
ok=0 bad=0
for n in 1 2 3; do
    log=$work/mnt-sh$n$tag.log
    o=$(grep -c '^ok ' "$log"); f=$(grep -c '^FAIL ' "$log")
    echo "shard $n: $o ok, $f FAIL, $(grep -c '^## time' "$log") groups, $(sed -n 's/^## time \([a-z]*\) \([0-9]*\) s$/\1 \2s/p' "$log" | tr '\n' ' ')"
    grep -q "^shard $n: " "$log" || echo "   shard $n did not reach its end (see $log)"
    ok=$((ok + o)); bad=$((bad + f))
done
echo "total ($tag): $ok ok, $bad FAIL; seed build $((t1 - t0)) s, shards $((t2 - t1)) s, all $((t2 - t0)) s"
grep -h '^FAIL ' "$work/mnt-sh1$tag.log" "$work/mnt-sh2$tag.log" "$work/mnt-sh3$tag.log"
safe_rm "$work/sync-$tag"
[ "${KEEP:-0}" = 1 ] || for n in 1 2 3; do safe_rm "$work/mnt-sh$n$tag"; done
[ "$bad" = 0 ]
