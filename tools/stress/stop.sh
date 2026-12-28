#!/bin/sh
# host side: stop the stress session(s) this harness started in the container.
# Scoped to the process group/session recorded by start.sh in /st/stress.pid (verified by process
# start time, group and session); never kills unrelated /st or system processes by name.
C=${C:-ksr-kdelinux}
PIDFILE=${ST:-/st}/stress.pid
podman exec -i -e PIDFILE="$PIDFILE" "$C" python3 - <<'PY'
import os, signal, time

path = os.environ.get('PIDFILE', '/st/stress.pid')
try:
    pid_s, pgrp_s, sess_s, start = open(path).read().split()
    pid, pgrp, session = int(pid_s), int(pgrp_s), int(sess_s)
except Exception as exc:
    print('stop: no valid pidfile %s (%s)' % (path, exc))
    raise SystemExit(0)


def proc_stat(pid):
    try:
        raw = open('/proc/%d/stat' % pid).read()
    except OSError:
        return None
    rest = raw[raw.rfind(')') + 2:].split()
    return {'state': rest[0], 'pgrp': int(rest[2]), 'session': int(rest[3]), 'start': rest[19]}


leader = proc_stat(pid)
if leader is None:
    print('stop: recorded session is not running')
    try:
        os.unlink(path)
    except OSError:
        pass
    raise SystemExit(0)
if leader['start'] != start or leader['pgrp'] != pgrp or leader['session'] != session:
    print('stop: pidfile no longer matches the recorded process; refusing to signal')
    raise SystemExit(1)


def members():
    found = []
    me = os.getpid()
    for entry in os.listdir('/proc'):
        if not entry.isdigit():
            continue
        p = int(entry)
        if p == me:
            continue
        st = proc_stat(p)
        if st and (st['pgrp'] == pgrp or st['session'] == session):
            found.append(p)
    return found


targets = members()
if not targets:
    print('stop: nothing to stop')
    raise SystemExit(0)
for p in targets:
    try:
        os.kill(p, signal.SIGTERM)
    except OSError:
        pass
deadline = time.time() + 5
while time.time() < deadline and members():
    time.sleep(0.2)
remaining = members()
for p in remaining:
    st = proc_stat(p)
    if st and (st['pgrp'] == pgrp or st['session'] == session):
        try:
            os.kill(p, signal.SIGKILL)
        except OSError:
            pass
try:
    os.unlink(path)
except OSError:
    pass
print('stopped %d' % len(targets))
PY
