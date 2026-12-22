#!/usr/bin/env python3
"""Real-application survey, run INSIDE the container by `start.sh` (DRIVER=apps.py, XWL=1): starts each app next to
two ordinary tiled windows, waits, prints the window list (STINV) and the number of geometry changes (STGEO) so a
resize loop or a wrongly tiled / floated window shows up.   start.sh apps.py name [name...]   (no names: all)"""
import subprocess, os, re, sys, time, json, shlex

ST = os.environ.get('ST', '/st')
XR = '/tmp/xdgst'
LOG = ST + '/kwin.log'
disp = ''
env = dict(os.environ, XDG_RUNTIME_DIR=XR, HOME='/tmp/sthome', LIBGL_ALWAYS_SOFTWARE='1', QT_QPA_PLATFORM='wayland',
           MOZ_ENABLE_WAYLAND='1', GDK_BACKEND='wayland', NO_AT_BRIDGE='1', SDL_VIDEODRIVER='wayland')
env['WAYLAND_DISPLAY'] = subprocess.run(['sh', '-c', 'ls %s | grep -m1 "^wayland-[0-9]*$"' % XR], capture_output=True, text=True).stdout.strip()
def kwin_display():
    # run.sh-style cleanup removes stale sockets first, so the only socket is kwin's on-demand Xwayland
    xs = sorted(f for f in os.listdir('/tmp/.X11-unix') if f.startswith('X')) if os.path.isdir('/tmp/.X11-unix') else []
    return ":" + xs[0][1:] if xs else ':0'
xenv = dict(env, DISPLAY=kwin_display(), GDK_BACKEND='x11', QT_QPA_PLATFORM='xcb', SDL_VIDEODRIVER='x11')
CH = '--user-data-dir=/tmp/chr-%d --no-sandbox --disable-gpu --no-first-run --disable-features=Translate --ozone-platform=wayland'
APPS = {
    'chromium': ('chromium ' + CH % 1 + ' about:blank', env),
    'chromium-app': ('chromium ' + CH % 2 + ' --app=data:text/html,<title>electronish</title><h1>hi</h1>', env),
    'chromium-x11': ('chromium ' + CH.replace('wayland', 'x11') % 3 + ' about:blank', xenv),
    'firefox': ('sh -c "mkdir -p /tmp/ffp; exec firefox --no-remote --profile /tmp/ffp about:blank"', env),
    'kate': ('kate', env), 'kcalc': ('kcalc', env), 'dolphin': ('dolphin', env),
    'gnome-calc': ('gnome-calculator', env), 'gnome-text': ('gnome-text-editor', env),
    'xterm': ('xterm', xenv), 'xeyes': ('xeyes', xenv), 'glxgears': ('glxgears', xenv),
    'xterm-fs': ('xterm -fullscreen', xenv),
    'mpv-fs': ('mpv --fs --force-window=yes --idle=yes --vo=gpu --gpu-context=wayland', env),
    'mpv-wl': ('mpv --force-window=yes --idle=yes', env),
    'mpv': ('mpv --force-window=yes --idle=yes --vo=x11 --no-config', xenv),
    'zenity': ('zenity --info --text=hello', env),
    'zenity-file': ('zenity --file-selection', env),
    'kdialog': ('kdialog --msgbox hello', env),
    'kdialog-file': ('kdialog --getopenfilename /', env),
    'q-minw': ('qml6 /st/winmode.qml minw', env),
    'q-big': ('qml6 /st/winmode.qml big', env),
    'q-fixed': ('qml6 /st/winmode.qml fixed', env),
    'q-splash': ('qml6 /st/winmode.qml splash', env),
    'q-tool': ('qml6 /st/winmode.qml tool', env),
    'q-tiny': ('qml6 /st/winmode.qml tiny', env),
    'q-tall': ('qml6 /st/winmode.qml tall', env),
    'q-selfresize': ('qml6 /st/winmode.qml selfresize', env),
    'q-retitle': ('qml6 /st/winmode.qml retitle', env),
    'q-grow': ('qml6 /st/winmode.qml grow', env),
    'q-child': ('qml6 /st/winmode.qml child', env),
    'q-modalchild': ('qml6 /st/winmode.qml modalchild', env),
    'q-bigchild': ('qml6 /st/winmode.qml bigchild', env),
    'weston-term': ('weston-terminal', env),
}

def log_lines(pos):
    with open(LOG, 'rb') as f:
        f.seek(pos); raw = f.read()
    return raw.decode('utf-8', 'replace').split('\n'), pos + len(raw)

def last_inv(lines):
    inv = None
    for l in lines:
        if 'STINV ' in l:
            try: inv = json.loads(l[l.index('STINV ') + 6:])
            except Exception: pass
    return inv

def cmd(js):
    p = '/tmp/stwork/cmd.js'
    cmd.n = getattr(cmd, 'n', 0) + 1
    open(p + '.tmp', 'w').write('//%d\n' % cmd.n + js + '\nconsole.log("STCMD done");\n'); os.replace(p + '.tmp', p)
    time.sleep(0.6)

def show(inv, geos, t0=None):
    if not inv: print('   no inventory'); return
    a = inv['area']
    print('   area %s cur=%s all=%s' % (a, inv['cur'], [(w['cap'][:12], w['cls'][:8], w['normal'], w['special']) for w in inv['win'] if not w['cap'].startswith('klass-ring')]))
    for w in inv['win']:
        if w['cls'] in ('plasmashell', 'krunner') or w['dock'] or w['cap'].startswith('klass-ring') or (w['special'] and not w['normal']): continue
        n = sum(1 for g in geos if g[1] == w['cap'])
        print('   %-26s %-20s %5d,%-5d %4dx%-4d n=%d d=%d sp=%d fs=%d min=%d tf=%d ka=%d act=%d dk=%s' % (
            w['cap'][:26], w['cls'][:20], w['x'], w['y'], w['w'], w['h'], w['normal'], w['dialog'], w['special'], w['fs'], w['min'], w['tf'], w['ka'], w['act'], w['dk']) + '  geo-changes=%d' % n)

def survey(name):
    c, e = APPS[name]
    print('=== %s: %s' % (name, c), flush=True)
    cmd('console.log("ACT cur=" + workspace.currentActivity + " all=" + JSON.stringify(workspace.activities) + " desks=" + workspace.desktops.length + " curd=" + workspace.currentDesktop.x11DesktopNumber + " wins=" + workspace.windows.map(w => w.caption + ":" + JSON.stringify(w.activities) + ":" + w.desktops.length).join("|"));')
    base = [subprocess.Popen(['qml6', ST + '/win.qml', '#44aa44', 'base%d' % i], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) for i in (1, 2)]
    time.sleep(4)
    pos = os.path.getsize(LOG)
    p = subprocess.Popen(shlex.split(c), env=e, stdout=open('/tmp/stwork/%s.out' % name, 'w'), stderr=subprocess.STDOUT)
    for s in (3, 6, 10):
        time.sleep(s if s == 3 else s - (3 if s == 6 else 6))
        lines, np = log_lines(pos)
        geos = [re.search(r'STGEO (\d+) (.*) (-?\d+),(-?\d+) (\d+)x(\d+)$', l) for l in lines]
        geos = [(int(m.group(1)), m.group(2)) for m in geos if m]
        print('  -- after %ds' % s)
        show(last_inv(lines) or inv_cache.get('i'), geos)
        if last_inv(lines): inv_cache['i'] = last_inv(lines)
    if os.environ.get('FSCYCLE', '1') == '1':
        cur = '(w => w.caption.indexOf("base") !== 0 && w.caption.indexOf("klass-") !== 0 && w.normalWindow && w.resourceClass !== "plasmashell")'
        sel = 'workspace.windows.filter(%s).pop()' % cur
        for label, js in (('fullscreen on', 'const w = %s; if (w) { workspace.activeWindow = w; w.fullScreen = true; }' % sel),
                          ('fullscreen off', 'const w = %s; if (w) { w.fullScreen = false; }' % sel),
                          ('minimize', 'const w = %s; if (w) { w.minimized = true; }' % sel),
                          ('restore', 'const w = %s; if (w) { w.minimized = false; workspace.activeWindow = w; }' % sel)):
            pos = os.path.getsize(LOG)
            cmd(js); time.sleep(3)
            lines, np = log_lines(pos)
            geos = [re.search(r'STGEO (\d+) (.*) (-?\d+),(-?\d+) (\d+)x(\d+)$', l) for l in lines]
            geos = [(int(m.group(1)), m.group(2)) for m in geos if m]
            print('  -- %s' % label)
            show(last_inv(lines) or inv_cache.get('i'), geos)
            if last_inv(lines): inv_cache['i'] = last_inv(lines)
    errs = [l for l in lines if re.search(r'TypeError|ReferenceError|Klass: Error|Uncaught|STCMDERR', l)]
    for l in errs[:5]: print('  ERR', l[:200])
    p.terminate()
    try: p.wait(5)
    except Exception: p.kill()
    subprocess.run(['pkill', '-x', c.split()[0].split('/')[-1][:15]], env=env)
    for b in base: b.terminate()
    time.sleep(2)

inv_cache = {}
if __name__ == '__main__':
    names = [a for a in sys.argv[1:] if a in APPS] or list(APPS)
    for n in names:
        try: survey(n)
        except Exception as ex: print('FAIL', n, ex)
