#!/usr/bin/env python3
"""app-gtk1.py GTK-EXE CLI-EXE WORKDIR [GROUP]... - the GTK app's Alerts and Events pages, what it does as the device's owner and
beside a service, read-only and the hidden position. Without GROUP all of them, side by side, about 80 s; "shots" (pictures
of the changed pages in WORKDIR/shots, in four themes and with 150 % text) only when it is named.

Simulator only (--sim, GPSDO_SIM=1, GPSDO_SIM_CHANNEL); each group has a control channel and folders of its own under WORKDIR, and
the webhooks go to a small server in this script on 127.0.0.1 (ports 21400 up). Clicks are messages posted to the app's own window,
found through its list of controls (GPSDO_GTK_LAYOUT); windows go to the ARZOPA screen and pictures are made with PrintWindow.
Run with a Windows Python that has ctypes (C:/msys64/ucrt64/bin/python.exe). Prints each failed check and PASS or FAIL.
The file dialogs are Windows' own: a path is typed by messages, read back and must be inside WORKDIR before the button is pressed.
Not driven: Report now... and Open folder."""
import ctypes, ctypes.wintypes as W, json, os, re, shutil, socket, struct, subprocess, sys, threading, time, urllib.request, zlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from concurrent.futures import ThreadPoolExecutor

GTK, CLI, WORK = (os.path.abspath(a) for a in sys.argv[1:4])
CHAN = re.sub(r'\W', '', os.environ.get('GPSDO_SIM_CHANNEL') or 'g1')
HERE = os.path.dirname(os.path.abspath(__file__))
u32, g32, dwm, k32 = ctypes.WinDLL('user32'), ctypes.WinDLL('gdi32'), ctypes.WinDLL('dwmapi'), ctypes.WinDLL('kernel32')
u32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))
for f in (u32.GetWindowDC, u32.ReleaseDC, u32.PrintWindow, u32.PostMessageW, u32.SetWindowPos, u32.GetWindowRect, u32.ScreenToClient,
          u32.IsWindowVisible, u32.GetWindowThreadProcessId, u32.GetClassNameW, u32.GetWindowTextW, u32.IsWindow, u32.GetDlgCtrlID, u32.EnumChildWindows, u32.SendMessageW): f.argtypes = None
bad, count, lock = [], [0], threading.Lock()

def check(group, ok, what, detail=''):
    with lock:
        count[0] += 1
        if not ok:
            bad.append(what)
            print(f'FAIL  {group}: {what}' + (f'\n      {str(detail)[:1800]}' if detail != '' else ''), flush=True)

def screen():
    p = os.path.join(HERE, '..', '..', '..', 'docs', 'test-screen.ps1')
    t = subprocess.run(['powershell', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-Command',
                        f"$s = & '{p}'; if ($s) {{ '{{0}} {{1}} {{2}} {{3}}' -f $s.WorkingArea.Left, $s.WorkingArea.Top, $s.WorkingArea.Right, $s.WorkingArea.Bottom }}"], capture_output=True, text=True).stdout.split()
    return [int(v) for v in t[:4]] if len(t) >= 4 else [0, 0, 99999, 99999]
AT = screen()

def wait(f, s=15):
    end = time.time() + s
    while not f() and time.time() < end: time.sleep(0.2)
    return f()

class Hook:
    """A server that keeps what it gets."""
    def __init__(self, port):
        self.got, me = [], self
        class H(BaseHTTPRequestHandler):
            def log_message(self, *a): pass
            def do_POST(self):
                body = self.rfile.read(int(self.headers.get('Content-Length', 0))).decode('utf-8')
                me.got.append((dict(self.headers), body))
                self.send_response(200); self.send_header('Content-Length', '0'); self.end_headers()
        self.url = f'http://127.0.0.1:{port}/topic'
        self.s = ThreadingHTTPServer(('127.0.0.1', port), H)
        threading.Thread(target=self.s.serve_forever, daemon=True).start()
    def bodies(self): return [b for h, b in self.got]

class App:
    """The GTK app in its own process: its controls by name, clicks, pictures."""
    def __init__(self, box, *args, size='1280x900', **env):
        box.n += 1
        self.file = os.path.join(box.dir, f'layout{box.n}.txt')
        self.err = open(os.path.join(box.dir, f'app{box.n}.err'), 'wb')
        si = subprocess.STARTUPINFO(); si.dwFlags = 1; si.wShowWindow = 4                       # SW_SHOWNOACTIVATE
        self.p = subprocess.Popen([GTK, '--sim', '--theme', 'light', '--size', size, *args], cwd=box.dir, startupinfo=si,
                                  env={**box.env, 'GPSDO_GTK_LAYOUT': self.file, **env}, stdout=self.err, stderr=self.err)
        box.started.append(self.p)
        self.h, end = None, time.time() + 60
        while not self.h and time.time() < end and self.p.poll() is None:
            w = self.windows(); self.h = w[0] if w else None; time.sleep(0.05)
        if self.h:                              # all of it on the screen: what is outside is not painted, and wrong in a picture
            q = W.RECT(); u32.GetWindowRect(W.HWND(self.h), ctypes.byref(q))
            x, y = (max(AT[i], min(AT[i] + 20 + 30 * box.nr, AT[i + 2] - size)) for i, size in enumerate((q.right - q.left, q.bottom - q.top)))
            u32.SetWindowPos(W.HWND(self.h), None, x, y, 0, 0, 0x15)
    def windows(self):
        l, me = [], self.p.pid
        @ctypes.WINFUNCTYPE(W.BOOL, W.HWND, W.LPARAM)
        def f(h, _):
            pid, c = W.DWORD(), ctypes.create_unicode_buffer(100)
            u32.GetWindowThreadProcessId(W.HWND(h), ctypes.byref(pid)); u32.GetClassNameW(W.HWND(h), c, 100)
            if pid.value == me and u32.IsWindowVisible(W.HWND(h)) and c.value.startswith('gdk'): l.append(h)
            return True
        u32.EnumWindows(f, 0)
        return l
    def controls(self):
        for _ in range(40):
            try: lines = open(self.file, encoding='utf-8').read().split('\n')
            except OSError: lines = []
            if len(lines) > 2: break
            time.sleep(0.1)
        else: return {}, (0, 0, 1)
        f = lines[0].split(); d = {'page': f[5]}
        for l in lines[1:]:
            a, _, t = l.partition(' | '); a = a.split(' ')
            if len(a) >= 5: d[a[0]] = ([float(v) for v in a[1:5]], t)
        return d, (float(f[1]), float(f[2]), float(f[3]))
    def text(self, name): v = self.controls()[0].get(name); return v[1] if v else None
    def until(self, name, pattern, s=15):
        end = time.time() + s
        while True:
            t = self.text(name)
            if t is not None and re.search(pattern, t) or time.time() > end or self.p.poll() is not None: return t
            time.sleep(0.2)
    def click(self, name):
        d, (x0, y0, k) = self.controls()
        if name not in d: return False
        (x, y, w, h), _ = d[name]
        dx = 10 if name in CHECKS else w / 2                                                    # a check box: on its mark
        pt = W.POINT(int((x0 + x + dx) * k), int((y0 + y + h / 2) * k))
        r = W.RECT(); u32.GetWindowRect(W.HWND(self.h), ctypes.byref(r))
        pt.x += r.left; pt.y += r.top; u32.ScreenToClient(W.HWND(self.h), ctypes.byref(pt))
        l = (pt.y & 0xffff) << 16 | pt.x & 0xffff
        u32.PostMessageW(W.HWND(self.h), 0x200, 0, l - 0x20002)                                 # a move to the same place is no move
        for m, v in ((0x200, 0), (0x201, 1), (0x202, 0)): u32.PostMessageW(W.HWND(self.h), m, v, l)
        time.sleep(0.8)
        return True
    def type(self, name, text):
        """Digits instead of what is in the box; the focus stays there."""
        self.click(name)
        for v in [0x23] + [8] * 8 + [ord(c) for c in text]:
            u32.PostMessageW(W.HWND(self.h), 0x100, v, 1); u32.PostMessageW(W.HWND(self.h), 0x101, v, 0xC0000001 - (1 << 32)); time.sleep(0.03)
        time.sleep(0.5)
    def page(self, key):
        for _ in range(4):
            self.click('nav-' + key)
            if wait(lambda: self.controls()[0].get('page') == key, 2): break
    def dialog(self):
        """The app's own message or question."""
        l, me = [], self.p.pid
        @ctypes.WINFUNCTYPE(W.BOOL, W.HWND, W.LPARAM)
        def f(h, _):
            pid, c = W.DWORD(), ctypes.create_unicode_buffer(100)
            u32.GetWindowThreadProcessId(W.HWND(h), ctypes.byref(pid)); u32.GetClassNameW(W.HWND(h), c, 100)
            if pid.value == me and u32.IsWindowVisible(W.HWND(h)) and h != self.h and c.value.startswith('gdk'): l.append(h)
            return True
        wait(lambda: (u32.EnumWindows(f, 0), l)[1], 10); time.sleep(1)
        return l[0] if l else None
    def answer(self, i, n):
        """Button i of n along the bottom of the app's dialog."""
        h = self.dialog()
        if not h: return False
        r = W.RECT(); dwm.DwmGetWindowAttribute(W.HWND(h), 9, ctypes.byref(r), 16)
        pt = W.POINT(int(r.left + (r.right - r.left) * (i + 0.5) / n), r.bottom - 24); u32.ScreenToClient(W.HWND(h), ctypes.byref(pt))
        l = (pt.y & 0xffff) << 16 | pt.x & 0xffff
        for m, v in ((0x200, 0), (0x201, 1), (0x202, 0)): u32.PostMessageW(W.HWND(h), m, v, l)
        time.sleep(1)
        return True
    def key(self, *keys):
        for v in keys:
            u32.PostMessageW(W.HWND(self.h), 0x100, v, 1); u32.PostMessageW(W.HWND(self.h), 0x101, v, 0xC0000001 - (1 << 32)); time.sleep(0.3)
    def dlg_click(self, name, title):
        """A control in one of the app's own dialogs, which the list has after the line "dialog"."""
        wait(lambda: name in self.controls()[0], 6)
        d, (_, _, k) = self.controls()
        t = ctypes.create_unicode_buffer(200)
        h = next((h for h in self.windows() if u32.GetWindowTextW(W.HWND(h), t, 200) and t.value == title), None)
        if not h or name not in d: return False
        (x0, y0, _, _), (x, y, w, q) = d['dialog'][0], d[name][0]
        r = W.RECT(); u32.GetWindowRect(W.HWND(h), ctypes.byref(r))
        pt = W.POINT(int(r.left + (x0 + x + w / 2) * k), int(r.top + (y0 + y + q / 2) * k)); u32.ScreenToClient(W.HWND(h), ctypes.byref(pt))
        l = (pt.y & 0xffff) << 16 | pt.x & 0xffff
        for m, v, z in ((0x200, 0, l + 2), (0x200, 0, l), (0x201, 1, l), (0x202, 0, l)): u32.PostMessageW(W.HWND(h), m, v, z)
        time.sleep(0.8)
        return True
    def pick(self, path):
        """The Windows file dialog: path, which must be inside WORK, into its name box, then its button. True = the dialog has gone."""
        back = lambda f: os.path.abspath(f).replace('/', '\\')
        path, found = back(path), []
        assert path.lower().startswith(back(WORK).lower() + '\\')
        F = ctypes.WINFUNCTYPE(W.BOOL, W.HWND, W.LPARAM); cls = ctypes.create_unicode_buffer(100)
        def of(h): u32.GetClassNameW(W.HWND(h), cls, 100); return cls.value
        @F
        def top(h, _):
            pid = W.DWORD(); u32.GetWindowThreadProcessId(W.HWND(h), ctypes.byref(pid))
            if pid.value == self.p.pid and u32.IsWindowVisible(W.HWND(h)) and of(h) == '#32770': found.append(h)
            return True
        if not wait(lambda: (u32.EnumWindows(top, 0), found)[1], 15): return False
        h, kids = found[0], []; time.sleep(1.5)
        @F
        def kid(c, _): kids.append((of(c), u32.GetDlgCtrlID(W.HWND(c)), c)); return True
        u32.EnumChildWindows(W.HWND(h), kid, 0)
        box = [c for n, i, c in kids if n == 'Edit' and i in (1001, 1148) and u32.IsWindowVisible(W.HWND(c))]; ok = [c for n, i, c in kids if n == 'Button' and i == 1]
        if not box or not ok: return False
        u32.PostMessageW(W.HWND(box[0]), 0xB1, 0, -1)
        for ch in path: u32.PostMessageW(W.HWND(box[0]), 0x102, ord(ch), 1)
        time.sleep(0.7); t = ctypes.create_unicode_buffer(1024); u32.SendMessageW(W.HWND(box[0]), 0xD, 1024, t)
        if t.value != path: u32.PostMessageW(W.HWND(h), 0x111, 2, 0); return False                # Cancel: never into a path that is not proven
        u32.PostMessageW(W.HWND(ok[0]), 0xF5, 0, 0); time.sleep(1.5)
        @F
        def two(q, _):                                                                           # "It exists. Replace it?": Yes, for the file above
            pid = W.DWORD(); u32.GetWindowThreadProcessId(W.HWND(q), ctypes.byref(pid))
            if pid.value == self.p.pid and q != h and u32.IsWindowVisible(W.HWND(q)) and of(q) == '#32770': u32.PostMessageW(W.HWND(q), 0x466, 6, 0)
            return True
        return wait(lambda: (u32.EnumWindows(two, 0), time.sleep(0.5), not u32.IsWindow(W.HWND(h)))[2], 15)
    def shot(self, path, h=None):
        h = h or self.h
        r, f = W.RECT(), W.RECT()
        u32.GetWindowRect(W.HWND(h), ctypes.byref(r)); dwm.DwmGetWindowAttribute(W.HWND(h), 9, ctypes.byref(f), 16)
        w, t = r.right - r.left, r.bottom - r.top
        u32.GetDC.restype = g32.CreateCompatibleDC.restype = g32.CreateCompatibleBitmap.restype = ctypes.c_void_p
        dc = u32.GetDC(None); m = g32.CreateCompatibleDC(ctypes.c_void_p(dc)); b = g32.CreateCompatibleBitmap(ctypes.c_void_p(dc), w, t)
        g32.SelectObject(ctypes.c_void_p(m), ctypes.c_void_p(b))
        u32.PrintWindow(W.HWND(h), ctypes.c_void_p(m), 2)
        head = struct.pack('<IiiHHIIiiII', 40, w, -t, 1, 32, 0, 0, 0, 0, 0, 0); hb = ctypes.create_string_buffer(head, 40)
        px = ctypes.create_string_buffer(w * t * 4)
        g32.GetDIBits(ctypes.c_void_p(m), ctypes.c_void_p(b), 0, t, px, hb, 0)
        g32.DeleteDC(ctypes.c_void_p(m)); g32.DeleteObject(ctypes.c_void_p(b)); u32.ReleaseDC(None, ctypes.c_void_p(dc))
        L, T, R, B = f.left - r.left, f.top - r.top, f.right - r.left, f.bottom - r.top
        rows = bytearray()
        for y in range(T, B):
            q = px.raw[(y * w + L) * 4:(y * w + R) * 4]; o = bytearray((R - L) * 3)
            o[0::3], o[1::3], o[2::3] = q[2::4], q[1::4], q[0::4]; rows += b'\0' + o
        c = lambda n, d: struct.pack('>I', len(d)) + n + d + struct.pack('>I', zlib.crc32(n + d))
        open(path, 'wb').write(b'\x89PNG\r\n\x1a\n' + c(b'IHDR', struct.pack('>IIBBBBB', R - L, B - T, 8, 2, 0, 0, 0)) + c(b'IDAT', zlib.compress(bytes(rows), 6)) + c(b'IEND', b''))
    def close(self, box):
        u32.PostMessageW(W.HWND(self.h), 0x10, 0, 0)
        try: self.p.wait(15); ok = True
        except subprocess.TimeoutExpired: self.p.kill(); ok = False
        self.err.close()
        box.check(ok and self.p.returncode == 0, f'the app closes by itself (exit code {self.p.returncode})', open(self.err.name, encoding='utf-8', errors='replace').read())

CHECKS = {'read-only', 'output', 'hide-position', 'heartbeat-on', 'report-send', 'lock-off', 'ubx-on', 'http-on', 'sound'}
NUMBERS = {n: i for i, n in enumerate(('own', 'plain', 'service', 'switches', 'unplug', 'light', 'black', 'dark', 'blue', 'big', 'beside', 'rule', 'copies', 'leaks', 'gap',
                                         'log', 'watch', 'status', 'antenna', 'sky', 'diag', 'cut', 'wait', 'theirs', 'slow', 'folder', 'said', 'typed', 'list', 'menu', 'refused', 'exact'))}

PARTS = {**dict.fromkeys(('log', 'watch', 'status', 'antenna', 'sky', 'diag', 'cut'), 'jobs'), 'theirs': 'wait', 'folder': 'slow'}      # boxes of a group with another name

class Box:
    """A group's own folders, channel and environment."""
    all = []
    def __init__(self, name):
        self.name, self.n, self.nr, self.started = name, 0, NUMBERS[name], []
        Box.all.append(self)
        self.dir = os.path.join(WORK, name)
        shutil.rmtree(self.dir, ignore_errors=True)
        e = {k: v for k, v in os.environ.items() if not k.startswith('GPSDO_')}
        d = lambda n: (os.makedirs(os.path.join(self.dir, n), exist_ok=True), os.path.join(self.dir, n).replace('\\', '/'))[1]
        self.data = os.path.join(self.dir, 'data')
        build = os.path.dirname(GTK)
        e.update(GPSDO_SIM='1', GPSDO_SIM_CHANNEL=(CHAN + 'abcdefghijklmnopqrstuvwxyz0123456789'[self.nr])[:16], TMP=d('tmp'), TEMP=d('tmp'), GPSDO_DATA_DIR=self.data.replace('\\', '/'),
                 HOME=d('home'), XDG_CONFIG_HOME=d('config'), XDG_DATA_HOME=d('xdg'), XDG_STATE_HOME=d('state'), XDG_CACHE_HOME=d('cache'), XDG_RUNTIME_DIR=d('run'),
                 GSK_RENDERER='cairo', DBUS_SESSION_BUS_ADDRESS='disabled:', __COMPAT_LAYER='HighDpiAware', PATH=f'C:\\msys64\\ucrt64\\bin;{build}\\zlib-name;C:\\Windows\\System32;C:\\Windows')
        os.makedirs(os.path.join(self.dir, 'config', 'gtk-4.0'))
        open(os.path.join(self.dir, 'config', 'gtk-4.0', 'gtk.css'), 'w').write('window.csd, window.csd:backdrop { box-shadow: none; margin: 0; }')
        self.env, self.hist = e, d('hist')
    def check(self, ok, what, detail=''): check(self.name, ok, what, detail)
    def cli(self, *args, **env):
        p = subprocess.Popen([CLI, '--sim', *args], cwd=self.dir, env={**self.env, **env}, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT, creationflags=0x08000000 | 0x200)
        self.started.append(p)
        return p
    def run(self, *args): p = self.cli(*args); o = p.communicate(timeout=60)[0].decode('utf-8', 'replace').replace('\r\n', '\n'); return p.returncode, o
    def events(self, source=None):
        f = os.path.join(self.data, 'events.csv')
        rows = [l.split(',', 3) for l in open(f, encoding='utf-8').read().split('\n')[1:] if l] if os.path.exists(f) else []
        return [(r[2], r[3].strip('"')) for r in rows if not source or r[1] == source]
    def settings(self):
        f = os.path.join(self.dir, 'config', 'lbe-mini-gpsdo-control-gtk', 'gtk.ini')
        return dict(l.split('=', 1) for l in open(f, encoding='utf-8').read().split('\n') if '=' in l) if os.path.exists(f) else {}
    def saved(self, key, value):
        end = time.time() + 6
        while self.settings().get(key) != value and time.time() < end: time.sleep(0.2)
        return self.settings().get(key) == value
    def end(self):
        for p in self.started:
            if p.poll() is None: p.kill(); self.check(False, 'no process left', p.args)

def sets(**kv): return [a for k, v in kv.items() for a in ('--set', f'{k.replace("_", "-")}={v}')]
def get(url): return urllib.request.urlopen(urllib.request.Request(url, headers={'Accept': 'application/json'}), timeout=5).read().decode('utf-8')

def g_own():
    """The app has the device: alerts with their limits, ntfy, still running, reports, output off, one entry each, the web page."""
    b, c, h = Box('own'), None, Hook(21400); c = b.check
    a = App(b, '--history-dir', b.hist, '--page', 'alerts',
            *sets(act_webhook=h.url, act_format=2, alert_hold=1, alert_sats=30, heartbeat=24, report=1, report_send=1, lock_off=1, lock_off_min=1),
            GPSDO_SIM_FAULT='9,14', GPSDO_SIM_MINUTE='5', GPSDO_SIM_HEARTBEAT='7', GPSDO_SIM_PERIOD='10', GPSDO_SIM_HURRY='30')
    a.until('act-state', 'sent', 12)
    c(a.text('alert-sats') == '30' and a.text('lock-off') == 'on' and a.text('act-format') == '2' and a.text('report') == '1' and a.text('heartbeat-on') == 'on',
      'the page shows the saved settings', a.controls()[0])
    c(a.text('al-why0') is None, 'nothing is greyed with a device of its own')
    wait(lambda: any('fix back' in t for _, t in b.events()), 60); time.sleep(3)
    ev = b.events('app'); text = [t for k, t in ev]
    c(ev[0] == ('start', 'app started, version ' + re.search(r'(\d+\.\d+\.\d+)', b.run('--version')[1]).group(1)) and ev[1] == ('connected', 'device connected, firmware 1.17'), 'start and connected come first', ev)
    for want in (r'only \d+ satellites used, limit 30', r'GPS signal lost', r'PLL UNLOCKED', r'GPS fix lost', r'GPS signal back after', r'PLL locked after', r'GPS fix back after',
                 r'Output switched off: the PLL has been without lock for 1 min', r'^output switched off$'):
        n = sum(bool(re.search(want, t)) for t in text); c(n == 1 or n == 2 and 'only' in want, f'one event "{want}", not {n}', ev)
    c(not any(re.search('RUNNING|REPORT|still running', t) for t in text), 'messages are no events', ev)
    got = h.bodies(); heads = [x[0] for x in h.got]
    c(all(x.get('Title', '').startswith('LBE-Mini GPSDO') and x.get('Priority') in '34' for x in heads) and heads, 'the messages are for ntfy', heads[:3])
    one = lambda s, lo=1, hi=1: c(lo <= sum(s in x for x in got) <= hi, f'message "{s}" {lo} to {hi} times', got)
    one('GPS signal lost. The device runs on'); one('The PLL has lost its lock'); one('Output switched off: the PLL'); one('The GPS signal is back'); one('Still running: GPS signal', 2, 6); one('Week sim-', 1, 5)
    rep = sorted(os.listdir(os.path.join(b.data, 'reports'))) if os.path.isdir(os.path.join(b.data, 'reports')) else []
    c(2 <= len(rep) <= 5 and all(re.fullmatch(r'report-sim-\d+\.txt', r) for r in rep), 'a report for each period', rep)
    c(rep and 'GPS signal' in open(os.path.join(b.data, 'reports', rep[-1]), encoding='utf-8').read(), 'with its text')
    c(sum('Week sim-' in x for x in got) == len(rep), 'each report is sent once', (rep, got))
    c('Report written' in (a.text('report-state') or ''), 'the page names the report', a.text('report-state'))
    rc, o = b.run('info'); c('disabled' in o, 'the output is off', o)
    a.page('events')
    e0 = a.until('event0-2', '.', 5); n = re.match(r'(\d+) events shown', a.text('events-note') or '')
    c(n and int(n.group(1)) >= len(ev) and re.match(r'20\d\d-\d\d-\d\d \d\d:\d\d:\d\d$', a.text('event0-0') or '') and a.text('event0-1') == 'app', 'the Events page lists them', (e0, a.text('events-note')))
    b.run('drive', '16', '-y')
    t = a.until('event0-2', 'drive', 6); c(t == 'drive set to 16 mA', 'a new event appears by itself, on top', t)
    a.page('settings'); a.click('clear-history'); a.answer(1, 2)
    c(wait(lambda: ('clear', 'saved history cleared') in b.events('app'), 5), 'a cleared history is an event', b.events()[-3:])
    a.close(b)
    c(b.events('app')[-1] == ('stop', 'app stopped'), 'stop comes last', b.events()[-3:])
    b2 = b.settings(); c(b2.get('heartbeat') == '24' and b2.get('act-format') == '2', 'settings kept', b2)
    b.end()

def g_plain():
    """No new setting: only the event log is new."""
    b = Box('plain'); c = b.check
    a = App(b, '--page', 'events', '--http', '21410', '--exec', 'http -p 21411', GPSDO_SIM_FAULT='6,8', GPSDO_SIM_MINUTE='2', GPSDO_SIM_HEARTBEAT='3', GPSDO_SIM_PERIOD='5')
    a.until('event0-2', 'connected', 10)
    a.page('alerts')
    d = a.controls()[0]; v = {k: d[k][1] for k in ('act-command', 'act-webhook', 'act-format', 'alert-hold', 'alert-sats', 'alert-signal', 'alert-holdover',
                                                   'heartbeat-on', 'heartbeat', 'report', 'report-send', 'lock-off', 'lock-off-min') if k in d}
    c(v == {'act-command': '', 'act-webhook': '', 'act-format': '0', 'alert-hold': '3', 'alert-sats': '0', 'alert-signal': '0', 'alert-holdover': '0', 'heartbeat-on': 'off',
            'heartbeat': '24', 'report': '0', 'report-send': 'off', 'lock-off': 'off', 'lock-off-min': '30'}, 'the defaults', v)
    wait(lambda: any('fix back' in t for _, t in b.events()), 40); time.sleep(1.5)
    last = {n: [x['text'][14:] for x in json.loads(get(f'http://127.0.0.1:{n}/status'))['last_alerts']] for n in (21410, 21411)}
    c(last[21410] == last[21411] and 4 <= len(last[21410]) == len(set(last[21410])), 'the last alerts are listed once for both status servers', last)
    ev = b.events()
    c([k for k, t in ev if k != 'lock'] == ['start', 'connected', 'signal', 'fix', 'signal', 'fix'] and len(set(ev)) == len(ev), 'the events of a loss, each once', ev)
    c(not os.path.exists(os.path.join(b.data, 'reports')), 'no report')
    c('enabled' in b.run('info')[1], 'the output is still on')
    # switched on with the mouse: saved and in use at once
    c(a.click('heartbeat-on') and b.saved('heartbeat', '24'), 'a click switches the message on', b.settings())
    c(a.click('lock-off') and b.saved('lock-off', '1'), 'and the output rule', b.settings())
    a.click('lock-off'); c(b.saved('lock-off', '0'), 'and off again', b.settings())
    a.click('heartbeat-on'); c(b.saved('heartbeat', '0'), '0 = off for the message', b.settings())
    a.close(b); b.end()

def g_service():
    """A service has the device: it acts, the app only shows. Then the service ends and the app acts."""
    b = Box('service'); c, h, s = b.check, Hook(21420), Hook(21421)
    svc = b.cli('--read-only', '--hide-position', 'serve', '--alerts', '--hold', '1', '--webhook', s.url, '--history', 'off', '-t', '26',
                GPSDO_SIM_FAULT='13,6', GPSDO_SIM_MINUTE='2')
    time.sleep(2.5)
    a = App(b, '--page', 'alerts', *sets(act_webhook=h.url, alert_hold=1, heartbeat=1, report=1, report_send=1, lock_off=1, lock_off_min=1),
            GPSDO_SIM_HEARTBEAT='4', GPSDO_SIM_PERIOD='5', GPSDO_SIM_MINUTE='2')
    t = a.until('al-why0', 'service', 8)
    d = a.controls()[0]
    c([d.get(f'al-why{i}', (0, ''))[1] for i in range(4)] == ['The service that has the device does this. See its configuration file.'] * 4, 'the page says who does it', t)
    c(a.click('lock-off') and a.text('lock-off') == 'on' and a.click('heartbeat-on') and a.text('heartbeat-on') == 'on', 'greyed boxes take no click')
    a.page('home'); c(re.search('hidden', a.until('fix-lines', 'hidden', 8) or ''), 'the position is hidden, as at the service', a.text('fix-lines'))
    a.page('frequency'); t = a.text('read-only-note'); c(t == 'Read-only: the background service refuses every change of the device.', 'the service is read-only', t)
    t = a.until('status1', 'GPS signal|PLL|GPS fix', 12); c(t, 'the app shows the alert', t)
    time.sleep(8)
    ev = b.events('app')
    c([k for k, _ in ev] == ['start'], 'the app writes no event of the device', b.events())
    c(sum('GPS signal lost' in t for _, t in b.events()) == 1 and sum('GPS signal lost' in x for x in s.bodies()) == 1, 'the alert is there once', (b.events(), s.bodies()))
    c(not h.got, 'and the app sent nothing', h.bodies())
    svc.wait(30)
    a.until('status2', '^Simulated device$', 20)
    a.page('alerts'); c(wait(lambda: a.text('al-why0') is None), 'the app has the device: nothing is greyed', (a.text('al-why0'), a.text('status2')))
    c(wait(lambda: any('till running' in x for x in h.bodies())), 'now its own messages go out', h.bodies())
    c(wait(lambda: any('REPORT ' in x for x in h.bodies())), 'and its reports', h.bodies())
    ev = b.events('app'); c(('connected', 'device connected, firmware 1.17') in ev and not any(k == 'disconnected' for k, _ in ev), 'taking over is an event, and no alert', ev)
    a.page('home'); t = a.text('fix-lines'); c(t and 'hidden' not in t, 'the position shows again', t)
    a.close(b); b.end()

def g_switches():
    """Read-only, hidden position and the time until ready: at the start, and at once on a change."""
    b = Box('switches'); c = b.check
    a = App(b, '--exec', 'output off -y', '--exec', 'set 28.8M -y', '--page', 'settings', *sets(read_only=1, ready_after=7, ubx_on=1, ubx_port=21432, reference='10.5,20.25'))
    a.until('status0', 'Ready', 10); time.sleep(3)
    rc, o = b.run('info'); c('enabled' in o and '10000000' in o.replace('.', ''), 'read-only from the start: nothing was changed', o)
    rc, o = b.run('output', 'off', '-y'); c(rc == 1 and 'Read-only' in o and 'Settings page' in o, 'another program is refused as well', (rc, o))
    wait(lambda: 'not locked' not in b.run('ready')[1]); rc, o = b.run('ready'); c('7 min' in o, 'the time until ready', o)
    a.page('frequency'); c(a.text('read-only-note') == 'Read-only: nothing can be changed from this app. Switch it off on the Settings page.', 'the Frequency page says so')
    a.page('settings'); a.click('read-only'); c(b.saved('read-only', '0'), 'switched off', b.settings())
    rc, o = b.run('output', 'off', '-y'); c(rc == 0, 'at once', (rc, o)); b.run('output', 'on', '-y')
    a.page('home'); c(re.search(r'\d+\.\d{6} N', a.until('fix-lines', r'\d+\.\d{6} [NS]', 10) or ''), 'the position is shown', a.text('fix-lines'))
    a.page('settings'); a.click('hide-position'); c(b.saved('hide-position', '1'), 'hidden', b.settings())
    a.page('home'); c(not re.search(r'\d+\.\d{6} [NS]', a.text('fix-lines')) and 'hidden' in a.text('fix-lines'), 'not on Home any more', a.text('fix-lines'))
    a.page('automation'); c(a.text('ubx-on') == 'off' and 'hidden' in (a.text('ubx-state') or ''), 'the UBX bridge has stopped and says why', a.text('ubx-state'))
    a.click('ubx-on'); c(a.text('ubx-on') == 'off' and 'hidden' in (a.text('ubx-state') or ''), 'and refuses to start', a.text('ubx-state'))
    a.page('position'); c(a.text('reference-note') == 'The position is hidden: the plot is measured from the average, without its place.', 'the reference is covered', a.text('reference-note'))
    a.page('settings'); a.click('hide-position'); a.page('home'); c(re.search(r'\d+\.\d{6} [NS]', a.text('fix-lines')), 'shown again', a.text('fix-lines'))
    a.page('automation'); c(a.text('ubx-on') == 'on' and 'hidden' not in a.text('ubx-state'), 'and the UBX bridge runs again', a.text('ubx-state'))
    a.close(b)
    a = App(b, '--page', 'home', *sets(hide_position=1)); t = a.until('fix-lines', 'hidden', 12); c('hidden' in t and not re.search(r'\d+\.\d{6} [NS]', t), 'hidden from the start', t); a.close(b)
    for v in ('alert-hold=3601', 'ready-after=0', 'lock-off-min=1441', 'act-format=3', 'heartbeat=169', 'report=3', 'alert-signal=61', 'alert-sats=51'):
        p = subprocess.run([GTK, '--sim', '--set', v, '--version'], env=b.env, capture_output=True, text=True); c(p.returncode == 2 and 'cannot set' in p.stderr, f'--set {v} is refused', p.stderr)
    b.end()

def g_unplug():
    """The device goes: one alert, one event, one message."""
    b = Box('unplug'); c, h = b.check, Hook(21440)
    gone = os.path.join(b.dir, 'gone')
    a = App(b, '--page', 'events', *sets(act_webhook=h.url), GPSDO_SIM_GONE='9', GPSDO_SIM_UNPLUGGED=gone)
    a.until('event0-2', 'connected', 8); open(gone, 'w').close()
    t = a.until('event0-2', 'disconnected', 15); time.sleep(1.5)
    ev = b.events(); c([k for k, _ in ev] == ['start', 'connected', 'disconnected'], 'connected and disconnected, each once', ev)
    c(len(h.got) == 1 and 'disconnected' in h.bodies()[0] and h.bodies()[0].startswith('{'), 'one message, as JSON', h.bodies())
    ini = os.path.join(b.dir, 'config', 'lbe-mini-gpsdo-control-gtk', 'gtk.ini'); os.remove(ini); os.mkdir(ini)
    a.page('settings'); a.click('sound'); t = a.until('status1', 'could not be saved', 4); c('could not be saved' in (t or ''), 'settings that cannot be saved are said', t)
    a.close(b)
    b.end()

def receive(port, seconds):
    """What a server on this computer sends within that time; None = nobody listens."""
    try: c = socket.create_connection(('127.0.0.1', port), 3)
    except OSError: return None
    got, end = b'', time.time() + seconds
    c.settimeout(0.5)
    while time.time() < end:
        try: d = c.recv(4096)
        except socket.timeout: continue
        except OSError: break
        if not d: break
        got += d
    c.close()
    return got

def g_rule():
    """Output off after a long loss of lock: not before there was a lock, not when it is switched off, not with a limit that is not reached."""
    b = Box('rule'); c = b.check
    a = App(b, '--page', 'alerts', *sets(lock_off=1, lock_off_min=1), GPSDO_SIM_FAULT='0,14', GPSDO_SIM_MINUTE='2')
    time.sleep(9); c('enabled' in b.run('info')[1], 'started during a loss: the output stays on', b.events())
    a.close(b)
    a = App(b, '--page', 'alerts', *sets(lock_off=1, lock_off_min=2), GPSDO_SIM_FAULT='10,99', GPSDO_SIM_MINUTE='4')
    a.until('status1', 'UNLOCKED|lost', 20); a.click('lock-off'); time.sleep(9)
    c('enabled' in b.run('info')[1], 'switched off during the loss: nothing happens', b.events())
    a.click('lock-off'); time.sleep(3); c('enabled' in b.run('info')[1], 'on again: the time begins anew', b.events())
    c(wait(lambda: any('Output switched off' in t for _, t in b.events()), 12), 'and then it acts', b.events())
    rc, o = b.run('output', 'on', '-y'); time.sleep(9)
    c(rc == 0 and 'enabled' in b.run('info')[1], 'switched on by a person: it stays on for the same loss', b.events())
    c(sum('Output switched off' in t for _, t in b.events()) == 1, 'one event', b.events())
    a.close(b); b.end()

def g_copies():
    """Two copies of the app: the one with the device acts, the other shows; its switches count in both."""
    b = Box('copies'); c, h = b.check, Hook(21460)
    keep = sets(act_webhook=h.url, alert_hold=1, lock_off=1, lock_off_min=1)
    a = App(b, '--page', 'settings', *keep, GPSDO_SIM_FAULT='16,5', GPSDO_SIM_MINUTE='2')
    a.until('status0', 'Ready', 10); time.sleep(2)
    d = App(b, '--page', 'alerts', *keep, GPSDO_SIM_MINUTE='2')
    t = d.until('al-why0', 'copy', 10); c(t == 'The copy of the app that has the device does this.', 'the second copy says who acts', t)
    d.page('home'); c(re.search(r'\d+\.\d{6} [NS]', d.until('fix-lines', r'\d+\.\d{6} [NS]', 10) or ''), 'it shows the position', d.text('fix-lines'))
    a.click('hide-position'); t = d.until('fix-lines', 'hidden', 5); c('hidden' in (t or ''), 'hidden in the first copy: hidden in the second', t)
    c(wait(lambda: any('PLL locked' in t for _, t in b.events()), 25), 'the loss is over', b.events()); time.sleep(3)
    n = lambda s: sum(s in x for x in h.bodies())
    c(n('GPS signal lost') == 1 and n('PLL UNLOCKED') == 1 and n('Output switched off') == 1, 'each message once', h.bodies())
    ev = [t for _, t in b.events()]; c(ev.count('GPS signal lost, holdover') == 1 and sum('Output switched off' in t for t in ev) == 1, 'each event once', ev)
    a.close(b)
    c(wait(lambda: any(k == 'connected' for k, _ in b.events()[-2:]), 20), 'the second copy takes the device', b.events()[-4:])
    d.close(b); b.end()

def g_leaks():
    """Hidden while things run: the command ubx ends, one that runs at a service is stopped, the terminal is cleared. And what is said and kept."""
    b = Box('leaks'); c = b.check
    a = App(b, '--exec', 'set 1000.0625 -y --no-wait', '--exec', 'ubx -p 21471', '--page', 'settings', *sets(ubx_on=1, ubx_port=21472))
    c(wait(lambda: b'\xb5b\x01\x07' in (receive(21471, 1.5) or b''), 15), 'the command ubx sends the position')
    a.click('hide-position'); time.sleep(1)
    c(b'\xb5b' not in (receive(21471, 2) or b''), 'it has ended'); t = a.until('status0', 'Ready', 5); c(t == 'Ready', 'the terminal is free', t)
    a.page('automation'); a.click('ubx-on'); time.sleep(0.5); c(b.settings().get('ubx-on') == '1', 'a refused start does not change the setting of the UBX bridge', b.settings())
    c(('setting', 'frequency set to 1000.0625 Hz') in b.events(), 'the event has the exact frequency', b.events())
    a.page('alerts'); a.type('alert-hold', '7'); a.close(b)
    c(b.settings().get('alert-hold') == '7', 'a number typed just before closing is kept', b.settings())
    b.end()

def g_gap():
    """A service that hides the position ends, and later the app has the device: hidden until then. A long command at a service is stopped."""
    b = Box('gap'); c = b.check
    svc = b.cli('--hide-position', 'serve', '--history', 'off', '-t', '9'); time.sleep(2)
    a = App(b, '--page', 'position', *sets(ubx_on=1, ubx_port=21481, reference='10.5,20.25'))
    t = a.until('status2', 'through', 10); c('through' in (t or '') and 'hidden' in (a.until('reference-note', 'hidden', 2) or ''), 'hidden as at the service', (t, a.text('reference-note')))
    svc.wait(30); seen = []; end = time.time() + 15; gone = os.path.join(b.dir, 'log.csv').replace('\\', '/')
    while time.time() < end:
        l = a.controls()[0]; get1 = lambda k: l.get(k, (0, ''))[1]
        seen.append((any(k == 'connected' for k, _ in b.events('app')), get1('reference-note')))
        if 'hidden' not in seen[-1][1]: time.sleep(0.5); seen[-1] = (any(k == 'connected' for k, _ in b.events('app')), seen[-1][1]); break
        time.sleep(0.1)
    early = [s for s in seen if not s[0] and 'hidden' not in s[1]]
    c(not early and 'hidden' not in seen[-1][1], 'not shown before the app has the device', (len(seen), early[:2], seen[-1]))
    a.close(b)
    svc = b.cli('serve', '--history', 'off', '-t', '14'); time.sleep(2)
    a = App(b, '--exec', f'log -o "{gone}"', '--page', 'settings'); a.until('status0', 'Running', 10); time.sleep(3)
    a.click('hide-position'); t = a.until('status0', 'Ready', 6); time.sleep(1.5)
    n = len(open(gone).read().split('\n')) if os.path.exists(gone) else -1; time.sleep(2)
    c(t == 'Ready' and n > 1 and n == len(open(gone).read().split('\n')), 'a recording through the service is stopped by the switch', (t, n))
    a.close(b); svc.wait(30); b.end()

def g_jobs():
    """A loss while a command of the terminal reads the data: events, message and status line, each once; and once in the terminal."""
    lines = {'log': ['log -o "{d}/log.csv"'], 'watch': ['watch'], 'status': ['status -t 90'], 'antenna': ['antenna -t 90'], 'sky': ['sky -t 90'], 'diag': ['diag'] * 12}
    def one(no, name):
        b = Box(name); c, h = b.check, Hook(21500 + no)
        run = [x for l in lines[name] for x in ('--exec', l.format(d=b.dir.replace('\\', '/')))]
        a = App(b, '--page', 'terminal', *sets(act_webhook=h.url), *run, GPSDO_SIM_FAULT='13,6')
        c('Running' in (a.until('status0', 'Running', 12) or ''), 'the command runs', a.text('status0'))
        wait(lambda: any('fix back' in t for _, t in b.events()), 35); time.sleep(3)
        ev, term, got = [t for _, t in b.events('app')], a.text('terminal-text') or '', h.bodies()
        for t in ('GPS signal lost, holdover', 'PLL UNLOCKED', 'GPS fix lost', 'GPS signal back', 'PLL locked', 'GPS fix back'):
            n = [sum(t in x for x in ev), sum(t in x for x in got), len(re.findall(r'UTC  \w+ +' + t, term))]
            c(n == [1, 1, 1], f'"{t}" in events, messages, terminal: {n}, not once each', (ev, got, term[-1500:]) if n != [1, 1, 1] else '')
        c(re.search('back after|locked after', a.text('status1') or ''), 'the status line shows the last one', a.text('status1'))
        a.close(b); b.end()
    with ThreadPoolExecutor(3) as ex: list(ex.map(lambda k: one(*k), enumerate(lines)))
    # the device goes while log runs, which says so itself
    b = Box('cut'); c, h = b.check, Hook(21508); gone = os.path.join(b.dir, 'gone')
    a = App(b, '--page', 'terminal', *sets(act_webhook=h.url), '--exec', 'log -o "' + b.dir.replace('\\', '/') + '/log.csv"', GPSDO_SIM_GONE='9', GPSDO_SIM_UNPLUGGED=gone)
    a.until('status0', 'Running', 10); open(gone, 'w').close()
    wait(lambda: any('disconnected' in t for _, t in b.events()), 20); time.sleep(3)
    n = [sum('disconnected' in t for _, t in b.events()), sum('disconnected' in x for x in h.bodies()), (a.text('terminal-text') or '').count('device disconnected')]
    c(n == [1, 1, 1], f'the loss of the device in events, messages, terminal: {n}', a.text('terminal-text'))
    a.close(b); b.end()

def g_wait():
    """A change that the user confirms does not wait until the one before has its lock, which can take 30 s; here and at a service."""
    def one(name):
        b = Box(name); c = b.check
        svc = b.cli('serve', '--history', 'off', GPSDO_SIM_RELOCK='90') if name == 'theirs' else None
        if svc: time.sleep(2)
        ini = os.path.join(b.dir, 'profile.ini'); open(ini, 'w').write('output=on\ndrive=16\nfrequency=12000000\n')
        a = App(b, '--page', 'frequency', '--freq', '28000000', size='1280x980', GPSDO_SIM_RELOCK='90')
        a.until('status0', 'Ready', 10); time.sleep(2)
        c(wait(lambda: 'Output' in (a.text('plan-running') or ''), 10), 'the device is there', a.text('plan-running'))
        said = lambda t: sum(t in x for _, x in b.events())
        def change(what, press, event):
            t = a.until('result', 'Waiting for the PLL', 8) if what else None
            if what: c('Waiting' in (t or ''), f'before {what}: the last change waits for the lock', t)
            n = said(event); press(); at = time.time()
            ok = wait(lambda: said(event) > n, 8); c(ok, f'{what or "a frequency"}: written at once', (round(time.time() - at, 1), b.events()[-3:], a.text('result')))
            if not ok:
                a.shot(os.path.join(b.dir, 'stuck.png'))
                for k, h in enumerate(x for x in a.windows() if x != a.h): a.shot(os.path.join(b.dir, f'stuck{k}.png'), h)
        def write(f): a.type('freq', f); a.click('write'); a.answer(1, 2)
        change('', lambda: (a.click('write'), a.answer(1, 2)), 'frequency set to 28 MHz')
        change('the drive', lambda: (a.click('drive'), a.key(0x26, 0x0D), a.answer(1, 2)), 'drive set to')
        write('26000000')
        change('another frequency', lambda: write('25000000'), 'frequency set to 25 MHz')
        change('another plan', lambda: (a.click('other-plans'), a.dlg_click('dlg-plan3', 'Other plans'), a.dlg_click('dlg-write', 'Other plans')), 'frequency set to 25 MHz')
        change('the factory settings', lambda: (a.click('factory'), a.answer(1, 2)), 'frequency set to 10 MHz')
        change('a profile', lambda: (a.click('load-profile'), a.pick(ini), a.answer(1, 2)), 'frequency set to 12 MHz')
        change('output off', lambda: (a.click('output'), a.answer(1, 2)), 'output switched off')
        t = a.until('result', 'verified|off', 5); c('Waiting' not in (t or '') and 'off' in (t or ''), 'the line is that of the last change', t)
        t = a.text('terminal-text') or ''; c('Stopped: the lock was not checked.' in t, 'the terminal says what became of the waiting', t[-900:])
        a.close(b)
        if svc: svc.kill(); svc.wait(10)
        b.end()
    with ThreadPoolExecutor(2) as ex: list(ex.map(one, ('wait', 'theirs')))

suspend = lambda p, on: (ctypes.WinDLL('ntdll').NtSuspendProcess if on else ctypes.WinDLL('ntdll').NtResumeProcess)(ctypes.c_void_p(int(p._handle)))
def reports(b): return os.listdir(os.path.join(b.data, 'reports')) if os.path.isdir(os.path.join(b.data, 'reports')) else []

def g_slow():
    """No report by the app while a service has the device or the history's folder, also when the service does not answer."""
    def slow():
        b = Box('slow'); c = b.check
        svc = b.cli('serve', '--history', 'off', '-t', '45'); time.sleep(2); suspend(svc, True)
        a = App(b, '--page', 'home', '--demo-history', '0.01', *sets(report=1), GPSDO_SIM_PERIOD='15')
        time.sleep(7); c(not reports(b), 'a service that does not answer: no report', reports(b))
        c('Another program is using the device' in (a.text('connection') or ''), 'the app says who has the device', a.text('connection'))
        suspend(svc, False); t = a.until('status2', 'through', 12); c('through' in (t or ''), 'then its data comes', t); time.sleep(3)
        suspend(svc, True); time.sleep(13); c(not reports(b), 'it stops answering later: no report', (reports(b), a.text('connection')))
        suspend(svc, False); time.sleep(4); c(not reports(b), 'and answers again: no report', (reports(b), a.text('connection')))
        svc.kill(); svc.wait(10); c(wait(lambda: reports(b), 40), 'the service has gone: a report', a.text('connection'))
        a.close(b); b.end()
    def folder():
        b = Box('folder'); c, h = b.check, Hook(21530); gone = os.path.join(b.dir, 'gone'); open(gone, 'w').close()
        args = ('--page', 'home', '--history-dir', b.hist, '--demo-history', '0.01', *sets(report=1, report_send=1, act_webhook=h.url))
        env = dict(GPSDO_SIM_PERIOD='10', GPSDO_SIM_UNPLUGGED=gone)
        a = App(b, *args, **env); time.sleep(1); d = App(b, *args, **env)
        at = time.time(); time.sleep(32); got = [x for x in h.bodies() if 'REPORT' in x]; n = reports(b)
        c(len(n) >= 2 and len(got) in (len(n), len(n) - 1), f'two copies without a device: {len(n)} reports, {len(got)} messages, not two for one', got)
        a.close(b); d.close(b); b.end()
    with ThreadPoolExecutor(2) as ex: list(ex.map(lambda f: f(), (slow, folder)))

def g_said():
    """Every control has a name of its own for a screen reader; and the line of a UBX bridge that could not start stays."""
    b = Box('said'); c = b.check
    s = socket.socket(); s.bind(('127.0.0.1', 21540)); s.listen()
    a = App(b, '--page', 'automation', '--ubx', '21540', *sets(ntp_menu=1), GTK_A11Y='test')
    time.sleep(5); t = a.text('ubx-state'); c('Cannot use port 21540' in (t or ''), 'a bridge that could not start says so', t); s.close()
    def names():
        time.sleep(0.8); return [l.split(' | ', 1)[1].split('\t') for l in open(a.file, encoding='utf-8').read().split('\n') if l.startswith('said ')]
    def look(where):
        l = names(); own = lambda x: x[2].strip('"') or x[3]
        c(l and not [x for x in l if not own(x)], f'{where}: no name', [x for x in l if not own(x)])
        n = [own(x) for x in l if where != 'self-test' or own(x) != 'Close']; c(len(set(n)) == len(n), f'{where}: the same name twice', sorted({x for x in n if n.count(x) > 1}))
        seen[0] += len(l);                                                                       # (the self-test has its button and the title bar's)
        every.extend([where] + x for x in l)
    seen, every = [0], []
    for p in ('home', 'dashboard', 'sky', 'satellites', 'history', 'stability', 'position', 'xy', 'frequency', 'nmea', 'automation', 'alerts', 'events', 'ntp', 'terminal', 'help', 'about', 'settings'):
        a.page(p); look(p)
    a.page('satellites'); a.click('antenna'); look('antenna test')
    a.page('frequency'); a.click('other-plans'); a.until('dlg-plans-head', '.', 5); look('other plans'); a.dlg_click('dlg-cancel', 'Other plans')
    a.click('favs-edit'); a.until('dlg-fav-name1', '', 5); look('my frequencies'); a.dlg_click('dlg-cancel', 'My frequencies')
    a.page('about'); a.click('about-selftest'); a.until('dlg-st-state', '.', 5); look('self-test'); a.dlg_click('dlg-cancel', 'Self-test')
    open(os.path.join(b.dir, 'names.txt'), 'w', encoding='utf-8').write('\n'.join('\t'.join(x) for x in every))
    c(seen[0] > 200, f'{seen[0]} controls looked at'); a.close(b); b.end()

def g_typed():
    """Numbers that were typed and not left: the window is closed, and the desktop session ends."""
    b = Box('typed'); c = b.check
    a = App(b, '--page', 'settings'); a.until('status0', 'Ready', 10)
    a.type('ntp-delay', '321'); a.close(b); c(b.settings().get('ntp-delay') == '321', 'the NTP correction at a close', b.settings())
    for key, page in (('ready-after', 'settings'), ('alert-hold', 'alerts')):
        a = App(b, '--page', page, '--exec', 'log -o "' + b.dir.replace('\\', '/') + '/log.csv"'); a.until('status0', 'Running', 10); time.sleep(2)
        a.type(key, '17')
        hs = []
        @ctypes.WINFUNCTYPE(W.BOOL, W.HWND, W.LPARAM)
        def f(h, _):
            pid = W.DWORD(); u32.GetWindowThreadProcessId(W.HWND(h), ctypes.byref(pid))
            if pid.value == a.p.pid: hs.append(h)
            return True
        u32.EnumWindows(f, 0); r = ctypes.c_size_t()                                             # as Windows does it: a question, then the end, to every window
        for m, w in ((0x11, 0), (0x16, 1)):
            for h in hs: u32.SendMessageTimeoutW(W.HWND(h), m, W.WPARAM(w), W.LPARAM(0), 2, 8000, ctypes.byref(r))
        c(b.saved(key, '17'), f'{key}: kept when the session ends', b.settings())
        if a.p.poll() is None: a.close(b)
        else: a.err.close()
        t = b.events('app'); c(t and t[-1] == ('stop', 'app stopped'), 'the end is in the event log', t[-3:])
    b.end()

def g_list():
    """The Events list when the file has more, fewer or other rows than it; and an export over the event log itself."""
    b = Box('list'); c = b.check; os.makedirs(b.data); log = os.path.join(b.data, 'events.csv')
    row = lambda i, t='x': f'2026-11-{1 + i // 1440:02d}T{i // 60 % 24:02d}:{i % 60:02d}:07Z,command,setting,row {t} {i}'
    def put(rows):
        t = log + '.new'; open(t, 'w', encoding='utf-8', newline='').write('\n'.join(['utc,source,kind,text'] + rows) + '\n')
        for _ in range(20):
            try: os.replace(t, log); return
            except OSError: time.sleep(0.1)
    put([row(i) for i in range(1200)])
    a = App(b, '--page', 'events'); a.until('event0-2', 'connected', 10); a.until('events-note', '500', 5)
    def shows(want, n, what):
        a.until('event0-2', '^' + want[0] + '$', 5); a.until('events-note', f'^{n} event', 5); got = [a.text(f'event{k}-2') for k in range(len(want))]
        c(got == want and re.match(f'{n} event', a.text('events-note') or ''), what, (got, a.text('events-note')))
    put([row(i) for i in range(1203)]); shows([f'row x {i}' for i in range(1202, 1192, -1)], 500, 'three newer rows')
    put([row(i) for i in range(600, 1203)] + [row(1300, 'x')]); shows(['row x 1300'] + [f'row x {i}' for i in range(1202, 1194, -1)], 500, 'one more, and the old end cut off')
    put([row(i) for i in range(1190, 1203)] + [row(1300, 'x')]); shows(['row x 1300'] + [f'row x {i}' for i in range(1202, 1189, -1)], 14, 'far fewer rows than the list holds')
    put([row(i) for i in range(1185, 1203)] + [row(1300, 'x')]); shows(['row x 1300'] + [f'row x {i}' for i in range(1202, 1190, -1)], 19, 'more old rows than the list holds')
    put([row(i, 'y') for i in range(3)]); shows(['row y 2', 'row y 1', 'row y 0'], 3, 'another file')
    put([row(7, 'z')] * 4); shows(['row z 7'] * 4, 4, 'equal rows')
    out = os.path.join(b.dir, 'out.csv'); a.click('events-export'); c(a.pick(out), 'the file dialog'); a.answer(0, 1)
    c(os.path.exists(out) and open(out).read().count('row z 7') == 4, 'the export has every row')
    put([row(i, 'w') for i in range(900)]); open(os.path.join(b.data, 'events-1.csv'), 'w', newline='').write('utc,source,kind,text\n' + row(5, 'older') + '\n')
    a.click('events-refresh'); time.sleep(1); was = open(log, 'rb').read()
    a.click('events-export'); ok = a.pick(log); h = a.dialog()
    if h: a.shot(os.path.join(b.dir, 'over.png'), h)
    a.answer(0, 1); now = open(log, 'rb').read()
    c(ok and now == was, 'the event log is not written over by its own export', (ok, len(was), len(now)))
    a.close(b); b.end()

def g_menu():
    """--page at 150 % text in the smallest window: the menu shows the row of that page."""
    b = Box('menu'); c = b.check
    open(os.path.join(b.dir, 'config', 'gtk-4.0', 'settings.ini'), 'w').write('[Settings]\ngtk-xft-dpi=147456\n')
    for p in ('settings', 'home', 'terminal'):
        a = App(b, '--page', p, *sets(ntp_menu=1), size='1000x640'); a.until('status0', 'Ready', 10); time.sleep(1.5)
        d, (_, _, k) = a.controls(); r = W.RECT(); u32.GetClientRect(W.HWND(a.h), ctypes.byref(r))
        x, y, w, h = d.get('nav-' + p, ((0, -1, 0, 0), ''))[0]; low = d['status0'][0][1]
        a.shot(os.path.join(b.dir, p + '.png'))
        c(d['page'] == p and y >= 0 and y + h <= low, f'{p}: its row is in view', (y, h, low))
        a.close(b)
    b.end()

def g_refused():
    """Output off after a long loss, but read-only: it is said once on the page, in the terminal, the events and the message. A refused change too."""
    b = Box('refused'); c, h = b.check, Hook(21560)
    a = App(b, '--page', 'frequency', *sets(act_webhook=h.url, alert_hold=1, read_only=1, lock_off=1, lock_off_min=1), '--exec', 'log -o "' + b.dir.replace('\\', '/') + '/log.csv"',
            size='1280x980', GPSDO_SIM_FAULT='9,30', GPSDO_SIM_MINUTE='4')
    say = 'The output stays on: read-only'
    c(wait(lambda: any(say in t for _, t in b.events()), 30), 'the event says that the output stays on', b.events()); time.sleep(1.5)
    n = [sum(say in t for _, t in b.events()), sum(say in x for x in h.bodies()), (a.text('terminal-text') or '').count(say), (a.text('status1') or '').count(say)]
    c(n == [1, 1, 1, 1], f'in events, messages, terminal, status line: {n}', (b.events(), a.text('status1')))
    c('enabled' in b.run('info')[1], 'the output is on'); a.close(b)
    a = App(b, '--page', 'frequency', '--exec', 'output off -y', *sets(lock_off=0), size='1280x980'); t = a.until('result', 'ead-only', 10)
    c('ead-only' in (t or ''), 'a refused command is said under the plan', t); a.close(b); b.end()

def g_exact():
    """No rounded frequency in the events, the still-running message, /status, /metrics and on the pages."""
    b = Box('exact'); c = b.check
    a = App(b, '--page', 'frequency', '--http', '21570', *sets(heartbeat=24), size='1280x980', GPSDO_SIM_HEARTBEAT='3')
    a.until('status0', 'Ready', 10); time.sleep(2)
    for f, event, js in (('10000000', '10 MHz', '10000000.000'), ('1234.56789', '1234.56789 Hz', '1234.567890000'), ('1000.0625', '1000.0625 Hz', '1000.062500000'),
                         ('2.1ms', 'about 476.19047619 Hz', '476.190476190'), ('1000.5', '1.0005 kHz', '1000.500'), ('28800000.25', '28.80000025 MHz', '28800000.250')):
        rc, o = b.run('set', f, '-y', '--no-wait'); c(rc == 0, f'{f}: set', o)
        c(b.events()[-1] == ('setting', 'frequency set to ' + event), f'{f}: the event', b.events()[-1])
        def got(): return json.loads(get('http://127.0.0.1:21570/status')) and re.search(r'"frequency_hz": ([\d.]+)', get('http://127.0.0.1:21570/status')).group(1)
        c(wait(lambda: got() == js, 8), f'{f}: /status', got())
        m = re.search(r'gpsdo_output_frequency_hz ([\d.]+)', get('http://127.0.0.1:21570/metrics')).group(1); c(m == js, f'{f}: /metrics', m)
        t = a.until('terminal-text', 'still running: .*output ' + re.escape(event) + ' o', 10); c('output ' + event + ' o' in (t or ''), f'{f}: still running', (t or '')[-300:])
        if f not in ('10000000', '1000.5', '28800000.25'): t = a.until('plan-running', re.escape(event), 6); c(event in (t or ''), f'{f}: the plan in the device', t)
    a.close(b); b.end()

def g_shots():
    """Pictures of the changed pages, for a person to look at; each set in a box of its own."""
    out = os.path.join(WORK, 'pictures'); shutil.rmtree(out, ignore_errors=True); os.makedirs(out)
    rows = ['utc,source,kind,text'] + [f'2026-11-{1 + i // 24:02d}T{i % 24:02d}:{i % 60:02d}:07Z,{"service" if i % 3 else "app"},alert,'
            + ('"GPS signal lost, holdover"' if i % 2 else f'GPS signal back after {i} s without it') for i in range(700)]
    every = ['alerts', 'events', 'settings', 'automation', 'home', 'frequency', 'position', 'help']
    hook = Hook(21450)
    some = sets(act_command='/home/pi/alert.sh', act_webhook=hook.url, heartbeat=24, report=1)
    def one(tag, pages, size, *args, big=False, serve=False):
        b = Box(tag)
        os.makedirs(b.data); open(os.path.join(b.data, 'events.csv'), 'w', encoding='utf-8', newline='').write('\n'.join(rows) + '\n')
        if big: open(os.path.join(b.dir, 'config', 'gtk-4.0', 'settings.ini'), 'w').write('[Settings]\ngtk-xft-dpi=147456\n')
        svc = b.cli('--read-only', '--hide-position', 'serve', '--history', 'off', '-t', '30') if serve else None
        if svc: time.sleep(2)
        a = App(b, '--page', pages[0], *args, size=size)
        time.sleep(4)
        for p in pages:
            a.page(p); time.sleep(1); a.shot(os.path.join(out, f'{tag}-{p}.png'))
            b.check(a.controls()[0].get('page') == p, f'page {p}')
        a.close(b)
        if svc: svc.wait(60)
        b.end()
    with ThreadPoolExecutor(3) as ex:
        list(ex.map(lambda f: f(), [
            lambda: one('light', every, '1280x860', *some),
            lambda: one('black', every, '1280x860', '--theme', 'black', *sets(read_only=1, hide_position=1, lock_off=1)),
            lambda: one('dark', every[:3], '1280x720', '--theme', 'dark'),
            lambda: one('blue', every[:2], '1000x640', '--theme', 'blue'),
            lambda: one('big', every + ['satellites', 'history', 'nmea', 'dashboard', 'about'], '1366x900', big=True),
            lambda: one('beside', ['alerts', 'settings', 'frequency'], '1280x860', serve=True)]))
    print('pictures in', out)

if __name__ == '__main__':
    groups = sys.argv[4:] or ['own', 'plain', 'service', 'switches', 'unplug', 'rule', 'copies', 'leaks', 'gap',
                              'jobs', 'wait', 'slow', 'said', 'typed', 'list', 'menu', 'refused', 'exact']
    os.makedirs(WORK, exist_ok=True)
    warm = Box('unplug'); a = App(warm, '--page', 'home')                   # the first start of a new build can take a minute
    if a.h: a.close(warm)
    def one(n):
        try: globals()['g_' + n]()
        except Exception as e:
            import traceback; check(n, False, 'the group ran to its end', traceback.format_exc())
            for q in [q for b in Box.all if PARTS.get(b.name, b.name) == n for q in b.started if q.poll() is None]: q.kill()     # its ports are free for the next run
    with ThreadPoolExecutor(6) as ex: list(ex.map(one, groups))
    print(f'{"FAIL" if bad else "PASS"}: {count[0]} checks, {len(bad)} failed')
    sys.exit(bool(bad))
