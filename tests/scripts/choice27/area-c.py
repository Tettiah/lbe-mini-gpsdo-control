#!/usr/bin/env python3
"""area-c.py CLI WORKDIR [UNIT-EXE] - alerts, event log, still-running message and reports (functions 22 to 26 and 30).

Simulator only (--sim and GPSDO_SIM=1 on every run). Webhooks go to small servers in this script on 127.0.0.1, ports 21200 up.
The groups run side by side, each with a control channel, a temporary and a data folder of its own. UNIT-EXE is
events-test-win.exe or -posix.exe of events-test-build.sh; it is run too. A CLI without webhooks (the POSIX test build) skips the
checks that need them; with it GPSDO_SIM_CHANNEL and WORKDIR must be short (a socket's path). Prints one line per failed check and PASS or FAIL at the end; about a minute."""
import os, sys, subprocess, threading, time, re, shutil, json, struct, math, socket
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from concurrent.futures import ThreadPoolExecutor

CLI, WORK = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2])
UNIT = os.path.abspath(sys.argv[3]) if len(sys.argv) > 3 else None
POSIX = 'posix' in os.path.basename(CLI) or sys.platform.startswith('linux')
CHAN = os.environ.get('GPSDO_SIM_CHANNEL', 'areac')
HERE = os.path.dirname(os.path.abspath(__file__))
fwd = lambda p: p.replace('\\', '/')
bad, count, lock = [], [0], threading.Lock()

def check(group, ok, what, detail=''):
    with lock:
        count[0] += 1
        if not ok:
            bad.append(what)
            print(f'FAIL  {group}: {what}' + (f'\n      {str(detail)[:1500]}' if detail != '' else ''), flush=True)

class Hook:
    """A server that keeps what it gets."""
    def __init__(self, port, code=200, where=None):
        self.got, me = [], self
        class H(BaseHTTPRequestHandler):
            def handle(self):
                try: super().handle()
                except OSError: pass
            def log_message(self, *a): pass
            def do_GET(self): me.got.append(('GET', self.path, dict(self.headers), '')); self.send_response(200); self.end_headers()
            def do_POST(self):
                body = self.rfile.read(int(self.headers.get('Content-Length', 0))).decode('utf-8')
                me.got.append(('POST', self.path, dict(self.headers), body))
                self.send_response(code)
                if where: self.send_header('Location', where)
                self.send_header('Content-Length', '0'); self.end_headers()
        self.s = ThreadingHTTPServer(('127.0.0.1', port), H)
        threading.Thread(target=self.s.serve_forever, daemon=True).start()
    def bodies(self): return [b for m, p, h, b in self.got]

class Box:
    """A group's own folders, channel and environment."""
    def __init__(self, name):
        self.name, self.dir = name, os.path.join(WORK, name)
        shutil.rmtree(self.dir, ignore_errors=True)
        os.makedirs(os.path.join(self.dir, 'tmp'))
        letter = dict(events='e', refused='f', watch='w', serve='s', report='p', writers='t', unit='u')[name]
        run = os.path.join(WORK, letter)                # short, as the channel: a socket's path has 107 characters at most
        shutil.rmtree(run, ignore_errors=True)
        os.makedirs(run, exist_ok=True)
        self.data = os.path.join(self.dir, 'data')
        e = {k: v for k, v in os.environ.items() if not k.startswith('GPSDO_')}
        t = fwd(os.path.join(self.dir, 'tmp'))
        cyg = lambda p: '/' + p[0].lower() + p[2:] if POSIX and p[1:2] == ':' else p
        e.update(GPSDO_SIM='1', GPSDO_SIM_CHANNEL=(CHAN + letter)[:16], TMP=t, TEMP=t, TMPDIR=cyg(t),
                 XDG_RUNTIME_DIR=cyg(fwd(run)), GPSDO_DATA_DIR=cyg(fwd(self.data)))
        self.env, self.path = e, cyg
        if POSIX and os.name == 'nt': os.environ['PATH'] = 'C:\\msys64\\usr\\bin;' + os.environ['PATH']; e['PATH'] = 'C:\\msys64\\usr\\bin;' + e['PATH']
    def start(self, *args, **env):
        return subprocess.Popen([CLI, '--sim', *args], cwd=self.dir, env={**self.env, **env}, stdin=subprocess.DEVNULL,
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    def end(self, p, limit=60):
        try: o, e = p.communicate(timeout=limit)
        except subprocess.TimeoutExpired: p.kill(); o, e = p.communicate(); check(self.name, False, 'a run did not end', p.args)
        return p.returncode, o.decode('utf-8', 'replace').replace('\r\n', '\n'), e.decode('utf-8', 'replace').replace('\r\n', '\n')
    def run(self, *args, **env): return self.end(self.start(*args, **env))
    def events(self):
        f = os.path.join(self.data, 'events.csv')
        return open(f, encoding='utf-8', newline='').read() if os.path.exists(f) else ''
    def check(self, ok, what, detail=''): check(self.name, ok, what, detail)

def g_events():
    b = Box('events'); c = b.check
    b.run('drive', '16'); b.run('set', '28.8M', '-y'); b.run('output', 'off'); b.run('reg', '1', '2', '--force')
    b.run('info'); b.run('status', '-t', '1'); b.run('blink', 'on'); b.run('drive', '7'); b.run('set', '10M')
    ev = b.events(); lines = ev.split('\n')
    c(lines[0] == 'utc,source,kind,text' and len(lines) == 6 and '\r' not in ev, 'only the changes are events', ev)
    c([l.split(',', 1)[1] for l in lines[1:5]] == ['command,setting,drive set to 16 mA', 'command,setting,frequency set to 28.8 MHz',
      'command,output,output switched off', 'command,setting,register 1 set to 2'], 'their texts', ev)
    c(all(re.match(r'20\d\d-\d\d-\d\dT\d\d:\d\d:\d\dZ,', l) for l in lines[1:5]), 'their times', ev)
    rc, o, e = b.run('events'); c(rc == 0 and o.count('\n') == 4 and 'UTC  command' in o and not e, 'events prints them', o + e)
    rc, o, e = b.run('events', '-n', '1'); c(rc == 0 and o.count('\n') == 1 and 'register 1' in o, 'events -n 1', o + e)
    rc, o, e = b.run('events', '--since', '2099-01-01'); c(rc == 0 and o.startswith('No events since then'), 'events --since later', o + e)
    rc, o, e = b.run('events', '--since', '2026-01-01'); c(o.count('\n') == 4, 'events --since', o + e)
    rc, o, e = b.run('events', '-o', 'out.csv'); c(rc == 0 and open(os.path.join(b.dir, 'out.csv'), newline='').read() == ev, 'events -o gives the same file', o + e)
    rc, o, e = b.run('events', '-o', 'out.csv'); c(rc == 1 and 'y/N' in o, 'events -o asks before it writes over a file', o + e)
    rc, o, e = b.run('events', '-o', 'out.csv', '-n', '2', '-y'); c(rc == 0 and '2 events written' in o, 'events -o -y', o + e)
    for args in (['-n', '0'], ['-n', 'x'], ['-n'], ['--since', 'x'], ['--since', '2026-02-30'], ['--since', '2026-2-3'], ['--hold', '3']):
        rc, o, e = b.run('events', *args); c(rc == 2 and e and not o, f'events {args} is refused', o + e)
    if os.name == 'nt' and not POSIX: rc, o, e = b.run('events', '--system'); c(rc == 2 and 'Linux' in e, 'events --system on Windows', e)
    # a folder that cannot be made: said once, and the command does its work
    open(os.path.join(b.dir, 'file'), 'w').close()
    no = b.path(fwd(os.path.join(b.dir, 'file'))) + '/data'
    rc, o, e = b.run('output', 'on', GPSDO_DATA_DIR=no); c(rc == 0 and 'verified' in o and e.count('cannot be written') == 1, 'a folder that cannot be written', o + e)
    rc, o, e = b.run('serve', '-t', '2', GPSDO_DATA_DIR=no); c(rc == 0 and e.count('cannot be written') == 1, 'the service says it once', o + e)
    # a log that is there but cannot be read is not "no events"
    d = os.path.join(b.dir, 'd2'); os.makedirs(os.path.join(d, 'events.csv'))
    rc, o, e = b.run('events', GPSDO_DATA_DIR=b.path(fwd(d))); c(rc == 1 and 'cannot be read' in e and not o, 'a log that cannot be read', o + e)
    # every part of the service at once
    rc, o, e = b.run('serve', '-t', '3', '--nmea', '21210', '--http', '21211', '--ubx', '21212', '--ntp', '21213', '-o', 'l.csv', '--history', b.path(fwd(os.path.join(b.dir, 'hist'))),
                     '--alerts', '--heartbeat', '1', '--report', 'week', '--min-sats', '4', '--delay', '5', *(['--chrony', '/tmp/areac-none'] if POSIX else []))
    c(rc == 0 and not e and all(f'\n{p}: ' in '\n' + o for p in ('nmea', 'http', 'ubx', 'ntp', 'log', 'history', 'alerts', 'reports') + (('chrony',) if POSIX else ())), 'all parts at once', o + e)

def g_refused():
    b = Box('refused'); c = b.check
    for args, text in ((['watch', '--min-sats', '51'], '0 to 50'), (['watch', '--min-sats', '-1'], '0 to 50'), (['watch', '--min-signal', '61'], '0 to 60'),
                       (['log', '--max-holdover', '10081'], '0 to 10080'), (['watch', '--webhook-format', 'xml'], 'auto, json or ntfy'),
                       (['serve', '--heartbeat', '0'], '1 to 168'), (['serve', '--heartbeat', '169'], '1 to 168'), (['serve', '--report', 'day'], 'week, month'),
                       (['serve', '--beep'], 'does not apply'), (['watch', '--heartbeat', '1'], 'does not apply'), (['status', '--min-sats', '5'], 'does not apply'),
                       (['report', '--period', 'off'], 'week or month'), (['report', '--period', 'week', 'x.csv'], 'not both'), (['report', '--previous'], '--period'),
                       (['report'], "Missing argument: usage is 'report FILE'."), (['serve', '--webhook', 'ftp://x'], 'http'),
                       (['serve', '--report', 'week'], '--history DIR'), (['serve', '--report-send', '--report', 'week', '--history', 'h'], '--webhook')):
        rc, o, e = b.run(*args); c(rc == 2 and text in e, ' '.join(args) + ' is refused', f'rc {rc} {o}{e}')
    def conf(text, *more):
        open(os.path.join(b.dir, 'c.conf'), 'w', newline='').write(text)
        return b.run('serve', '--config', 'c.conf', '-t', '1', *more)
    for text in ('alerts=maybe', 'min_sats=99', 'heartbeat=x', 'report=year', 'webhook_format=x', 'report_send=2', 'webhook=nothing'):
        rc, o, e = conf(text + '\n'); c(rc == 2 and e, f'configuration {text} is refused', o + e)
    rc, o, e = conf('alerts=no\nhold=5\nwebhook=http://127.0.0.1:9/x\nmin_sats=4\nheartbeat=off\nreport=off\nreport_send=no\nsyslog=no\n')
    c(rc == 0 and 'Alerts are off, so their actions are not used' in o and 'STARTED' not in o, 'configuration with everything off', o + e)
    # found before anything starts: no message and no event of a service that never ran
    rc, o, e = conf('alerts=yes\nreport=week\n'); c(rc == 2 and 'STARTED' not in o and b.events().count(',start,') == 1, 'a report without a history starts nothing', o + e + b.events())
    rc, o, e = conf('alerts=yes\nrun=\n'); c(rc == 2, 'an empty value is refused', o + e)
    text = open(os.path.join(HERE, '../../../plat/lbe-mini-gpsdo-control.conf'), encoding='utf-8').read()
    keys = dict(re.findall(r'^#(\w+)=(.*)$', text, re.M))
    c({'alerts', 'hold', 'syslog', 'run', 'webhook', 'webhook_format', 'min_sats', 'min_signal', 'max_holdover', 'heartbeat', 'report', 'report_send'} <= set(keys), 'the example names every key', keys)

def g_watch():
    b = Box('watch'); c = b.check
    js, nt, red, target, err = Hook(21201), Hook(21202), Hook(21203, 302, 'http://127.0.0.1:21204/moved'), Hook(21204), Hook(21207, 500)
    mute = socket.create_server(('127.0.0.1', 21208), backlog=20)      # takes the connection and never answers
    f = dict(GPSDO_SIM_FAULT='7,5', GPSDO_SIM_HURRY='60')
    runs = [b.start('--direct', 'watch', '-t', '16', '--hold', '1', '--max-holdover', '3', '--webhook', 'http://127.0.0.1:21201/a?key=1', **f),
            b.start('--direct', 'watch', '-t', '16', '--hold', '1', '--min-sats', '11', '--min-signal', '39', '--webhook', 'http://127.0.0.1:21202/topic', '--webhook-format', 'ntfy', **f),
            b.start('--direct', 'watch', '-t', '10', '--hold', '1', '--webhook', 'http://127.0.0.1:21203/x', **f),
            b.start('--direct', 'watch', '-t', '10', '--hold', '1', '--webhook', 'http://127.0.0.1:21207/x', **f),
            b.start('--direct', 'watch', '-t', '14', '--hold', '1', '--webhook', 'http://127.0.0.1:21208/x', **f)]
    (rc, o, e), (rc2, o2, e2), (rc3, o3, e3), (rc4, o4, e4), (rc5, o5, e5) = [b.end(p) for p in runs]
    c(rc == 3 and 'more than 3 min' in o and re.search(r'RECOVERED  holdover ended after [4-6] s', o), 'watch --max-holdover', o + e)
    c(rc2 == 3 and re.search(r'only \d+ satellites used, limit 11', o2) and re.search(r'weak signal, 3\d\.\d dBHz on average, limit 39', o2), 'watch --min-sats --min-signal', o2 + e2)
    c('4 alerts' in o and 'Also reported: holdover of more than 3 min.' in o, 'counted', o)
    if POSIX: c('LBE_NO_CURL' in e or not e, 'the build without webhooks says so', e); return
    c(len(js.got) == 8, '8 JSON messages', js.bodies())
    for m, path, h, body in js.got:
        j = json.loads(body)
        c(m == 'POST' and path == '/a?key=1' and h.get('Content-Type') == 'application/json' and 'Title' not in h and
          list(j) == ['text', 'content', 'raised', 'app', 'version'] and j['text'].startswith('LBE-Mini GPSDO Control: ') and isinstance(j['raised'], bool), 'JSON as before', body)
    texts = {b: h for m, p, h, b in nt.got}
    first = next((t for t in texts if t.startswith('GPS signal lost.')), None)
    c(first == 'GPS signal lost. The device runs on without GPS (holdover).', 'ntfy: a sentence', list(texts))
    h = texts.get(first, {})
    c(h.get('Title') == 'LBE-Mini GPSDO: alert' and h.get('Priority') == '4' and h.get('Tags') == 'warning' and h.get('Content-Type', '').startswith('text/plain'), 'ntfy: headers of an alert', h)
    back = next((t for t in texts if t.startswith('The GPS signal is back, after ')), None); h = texts.get(back, {})
    c(back and h.get('Title') == 'LBE-Mini GPSDO: recovered' and h.get('Priority') == '3' and h.get('Tags') == 'white_check_mark', 'ntfy: headers of a recovery', h)
    c(any(t.startswith('Only ') for t in texts) and any(t.startswith('The satellite signals are weak') for t in texts), 'ntfy: the limits', list(texts))
    c(red.got and not target.got and 'redirects' in e3, 'a redirect is not followed', (len(red.got), target.got, e3))
    c(rc3 == 3, 'and the watch goes on', rc3)
    c(rc4 == 3 and err.got and e4.count('answered with HTTP status 500') == len(err.got), 'a server with an error is reported', (rc4, o4, e4))
    c(rc5 == 3 and 'RECOVERED' in o5 and e5.count('no answer') == o5.count(' UTC  '), 'a server that never answers holds nothing up', (rc5, o5, e5))
    mute.close()

def g_serve():
    b = Box('serve'); c = b.check
    nt = Hook(21205)
    # each run writes a file of its own, not named after its process, whose number Windows may use again: two cmd.exe cannot have one file open for >> at the same time
    open(os.path.join(b.dir, 'ran.py'), 'w').write("import os, uuid\nopen(f'ran-{uuid.uuid4()}.txt', 'w').write(os.environ['GPSDO_RAISED'] + ' ' + os.environ['GPSDO_ALERT'])\n")
    cmd = f'"{b.path(fwd(sys.executable))}" ran.py'
    conf = f'# test\nalerts=yes\nhold=1\nrun={cmd}\nwebhook=http://127.0.0.1:21205/secret-topic\nwebhook_format=ntfy\nheartbeat=24\nmax_holdover=2\n'
    open(os.path.join(b.dir, 'c.conf'), 'w', newline='').write(conf)
    p = b.start('serve', '--config', 'c.conf', GPSDO_SIM_FAULT='12,4', GPSDO_SIM_GONE='22', GPSDO_SIM_HEARTBEAT='9', GPSDO_SIM_HURRY='60')
    time.sleep(3)
    rc, o, e = b.run('drive', '8'); c(rc == 0 and '8 mA' in o and not e, 'a client changes a setting', o + e)
    rc, o, e = b.run('watch', '-t', '1', '--webhook', 'http://127.0.0.1:21205/x'); c(rc == 2 and 'no actions for its clients' in e, 'a client cannot add an action', o + e)
    rc, o, e = b.run('watch', '-t', '1', '--webhook-format', 'json'); c(rc == 2, 'nor its format', o + e)
    rc, o, e = b.run('watch', '-t', '2', '--min-sats', '50'); c(rc == 3, 'a client may watch with limits', f'{rc} {o}{e}')
    rc, o, e = b.end(p)
    c(rc == 1 and 'device unplugged' in e, 'the service ends when the device is gone', f'{rc} {e}')
    seq = re.findall(r'^alerts: \d\d:\d\d:\d\d UTC  (\w+) +(.*)$', o, re.M)
    heads = [a for a, t in seq]
    c(heads.count('STARTED') == 1 and heads.count('RUNNING') == 2 and heads.count('ALERT') == 5 and heads.count('RECOVERED') == 4 and seq[-1] == ('ALERT', 'device disconnected'), 'its messages', o)
    run = [t for a, t in seq if a == 'RUNNING']
    c(len(run) == 2 and re.match(r'still running: GPS signal yes, PLL locked, output 10 MHz on, no alert in \d+ s$', run[0]) and re.search(r'last alert \d+ s ago$', run[1]), 'still running', run)
    ev = b.events()
    kinds = [l.split(',')[2] for l in ev.split('\n')[1:-1]]
    c(kinds[:3] == ['start', 'connected', 'setting'] and kinds[-2:] == ['disconnected', 'stop'], 'events from start to stop', ev)
    c(all(k in kinds for k in ('signal', 'lock', 'fix', 'alert')) and kinds.count('signal') == 2 and ev.count('drive set') == 1 and ',service,setting,drive set to 8 mA' in ev, 'events of losses, one of the client', ev)
    c('secret' not in ev and '127.0.0.1' not in ev and '51.4' not in ev, 'no address and no position in it', ev)
    c('secret' not in o + e, 'nor in the output', o + e)
    for _ in range(40):                             # they run by themselves: a busy PC may still be starting the last one
        time.sleep(0.25)
        if sum(f.startswith('ran-') for f in os.listdir(b.dir)) >= len(seq): break
    time.sleep(0.25)
    ran = [open(os.path.join(b.dir, f)).read() for f in os.listdir(b.dir) if f.startswith('ran-')]
    c(len(ran) == len(seq) and sum(r.startswith('1 ') for r in ran) == 5, 'the command ran for each message', ran)
    if not POSIX:
        texts = [t for t in nt.bodies()]
        c(len(texts) == len(seq) and any(t.startswith('Alerts are on') for t in texts) and any(t.startswith('Still running') for t in texts) and
          any(t.startswith('The device was unplugged') for t in texts), 'the webhook got each message, also the last', texts)
        c({h['Title'] for m, q, h, t in nt.got} == {'LBE-Mini GPSDO: ' + t for t in ('alert', 'recovered', 'still running', 'alerts are on')}, 'their titles', nt.got)
    # alerts off: silent, but the event log goes on; heartbeat alone
    rc, o, e = b.run('serve', '-t', '16', GPSDO_SIM_FAULT='7,4')
    c(rc == 0 and 'alerts:' not in o and not e, 'without --alerts the service prints as before', o + e)
    c(b.events().count(',signal,') == 4 and b.events().count(',stop,') == 2, 'and the event log goes on', b.events())
    rc, o, e = b.run('serve', '-t', '8', '--heartbeat', '1', GPSDO_SIM_HEARTBEAT='3', GPSDO_SIM_FAULT='4,2')
    c(o.count('RUNNING') == 2 and 'ALERT ' not in o and 'STARTED' not in o, 'a heartbeat without alerts', o + e)

def history(f, seconds, end, lost=()):
    """A history.bin of one-second samples; lost: seconds before the end without signal."""
    def s(t):
        x = bytearray(96); l = (end - t) in lost
        struct.pack_into('<5I4B', x, 0, t, 1, l, l, l, 1, 0, 12 if l else 0, 0x80 | (15 if l else 0))
        struct.pack_into('<5f', x, 24, -1 if l else 44, -1 if l else 36, 2, 0 if l else 9, 0 if l else 12)
        struct.pack_into('<2H', x, 76, l, l)
        return bytes(x)
    out = b'LBEHIST1' + struct.pack('<3I', 96, 248, 4) + struct.pack('<3I', 1, seconds, 0) + bytes(248)
    out += b''.join(s(end - seconds + i) for i in range(seconds))
    for step in (10, 300, 3600): out += struct.pack('<3I', step, 0, 0) + bytes(248)
    open(f, 'wb').write(out)

def g_report():
    b = Box('report'); c = b.check
    js = Hook(21206)
    P, h = 20, os.path.join(b.dir, 'hist'); os.makedirs(h); rep = os.path.join(b.data, 'reports')
    env = dict(GPSDO_SIM_PERIOD=str(P))
    now = int(time.time()); first = (now // P - 1) * P
    # the "week" that has ended was seen before this start, with a loss of 3 s; only its last 15 s
    history(os.path.join(h, 'history.bin'), now - first - 5, now, [now - first - 10 - i for i in range(3)])
    args = ['serve', '--history', b.path(fwd(h)), '--report', 'week'] + ([] if POSIX else ['--report-send', '--webhook', 'http://127.0.0.1:21206/r'])
    rc, o, e = b.run(*args, '-t', '4', **env)
    f1 = os.path.join(rep, f'report-sim-{first}.txt')
    t = open(f1, newline='').read() if os.path.exists(f1) else ''
    c(rc == 0 and 'Report written: ' in o and t, 'the missing report is made at the start', o + e)
    c('saw only a part' in t and re.search(r'Time covered +15 s of 20 s \(75\.0 %\)', t) and re.search(r'losses +1\n +time lost +3 s\n +longest loss +3 s', t) and '80.00 %' in t, 'its figures', t)
    c('\r' not in t and 'latitude' not in t, 'plain text without a position', t)
    before = os.stat(f1).st_mtime_ns if t else 0
    wrote = o.count('Report written')
    rc, o2, e = b.run(*args, '-t', '3', **env)
    wrote += o2.count('Report written')
    c(t and os.stat(f1).st_mtime_ns == before and f'sim-{first}.' not in o2, 'after a restart it is not made again', o2 + e)
    rc, o, e = b.run(*args, '-t', str(P + 6), **env)
    names = sorted(os.listdir(rep))
    c(rc == 0 and wrote + o.count('Report written') == len(names) and len(names) in (2, 3) and not any(x.endswith('.tmp') for x in names), 'one for each that ends while it runs', (names, o + e))
    last = open(os.path.join(rep, names[-1])).read()
    c('Signal          3' in last or 'Satellites' in last, 'with satellites and signal', last)
    if not POSIX:
        c(len(js.got) == len(names) and all('report week' not in x and 'week sim-' in x and 'GPS signal' in x for x in js.bodies()), 'each is sent once', js.bodies())
    # a folder that cannot be written
    open(os.path.join(b.dir, 'file'), 'w').close()
    history(os.path.join(h, 'history.bin'), 60, int(time.time()))
    rc, o, e = b.run('serve', '--history', b.path(fwd(h)), '--report', 'month', '-t', '4', **env, GPSDO_DATA_DIR=b.path(fwd(os.path.join(b.dir, 'file'))) + '/x')
    c(rc == 0 and e.count('Cannot write the report') == 1, 'reports that cannot be written are said once', o + e)
    # report --period, with the time given
    h2 = os.path.join(b.dir, 'h2'); os.makedirs(h2)
    subprocess.run([sys.executable, os.path.join(HERE, '../phase8b/hist8b.py'), 'make', os.path.join(h2, 'history.bin'), '30'], check=True)
    size = os.path.getsize(os.path.join(h2, 'history.bin'))
    for kind, more in (('week', []), ('week', ['--previous']), ('month', []), ('month', ['--previous'])):
        rc, o, e = b.run('report', '--period', kind, *more, '--history', b.path(fwd(h2)))
        c(rc == 0 and f'report for the {kind} 20' in o and ('so far' in o) == (not more) and ('(100.0 %)' in o or '(99.9 %)' in o) and not e, f'report --period {kind} {more}', o + e)
    c(os.path.getsize(os.path.join(h2, 'history.bin')) == size and os.listdir(h2) == ['history.bin'], 'it only reads the history', os.listdir(h2))
    rc, o, e = b.run('report', '--period', 'week', '--history', b.path(fwd(h2)), GPSDO_SIM_NOW='1000000000'); c(rc == 1 and 'nothing of the week 2001-w36' in e, 'nothing seen of a week', o + e)
    open(os.path.join(h2, 'history.bin'), 'wb').write(b'x' * 1000)
    rc, o, e = b.run('report', '--period', 'week', '--history', b.path(fwd(h2))); c(rc == 1 and 'could not be read in full' in e and os.listdir(h2) == ['history.bin'], 'a damaged history', o + e)
    rc, o, e = b.run('report', '--period', 'week'); c(rc == 1 and 'There is no history in' in e, 'no history', o + e)

def g_writers():
    """Many writers at once: no line is lost or mixed; with a small limit the file is renamed and never lost twice."""
    b = Box('writers'); c = b.check
    if not UNIT: return
    d = b.path(fwd(b.data))
    for most, each in ((None, 60), ('9000', 60)):
        shutil.rmtree(b.data, ignore_errors=True)
        env = {**b.env, **({'GPSDO_SIM_EVENTS_MAX': most} if most else {})}
        ps = [subprocess.Popen([UNIT, d, 'append', str(each)], env=env) for _ in range(5)]
        for p in ps: p.wait(60)
        files = [os.path.join(b.data, f) for f in ('events-1.csv', 'events.csv')]
        text = [open(f, newline='').read() if os.path.exists(f) else '' for f in files]
        good = re.compile(r'20\d\d-\d\d-\d\dT\d\d:\d\d:\d\dZ,command,setting,"thread \d, event \d+, ""quoted"""$')
        lines = [l for t in text for l in t.split('\n')[1:-1]]
        c(all(good.match(l) for l in lines) and all(t.startswith('utc,source,kind,text\n') and t.count('utc,') == 1 for t in text if t), f'whole lines, limit {most}', [l for l in lines if not good.match(l)][:3])
        if most: c(text[0] and 9000 < len(text[0]) < 9400 and len(text[1]) < 9400, 'renamed when it is long', [len(t) for t in text])
        else: c(len(lines) == 5 * 4 * each and not text[0], f'all {20 * each} lines are there', len(lines))

def g_unit():
    b = Box('unit')
    if not UNIT: return
    r = subprocess.run([UNIT, b.path(fwd(b.data))], env=b.env, capture_output=True, timeout=110)
    b.check(r.returncode == 0, 'events-test', r.stdout.decode('utf-8', 'replace') + r.stderr.decode('utf-8', 'replace'))
    print('      ' + r.stdout.decode().strip().split('\n')[-1])

t0 = time.time()
os.makedirs(WORK, exist_ok=True)
groups = [g_serve, g_report, g_watch, g_unit, g_events, g_refused, g_writers]
only = os.environ.get('AREA_C_ONLY')
def guarded(g):
    try: g()
    except Exception as x: check(g.__name__, False, f'stopped: {type(x).__name__}: {x}', __import__('traceback').format_exc())
with ThreadPoolExecutor(6) as ex: list(ex.map(guarded, [g for g in groups if not only or g.__name__[2:] in only.split(',')]))
print(f'{"FAIL" if bad else "PASS"}: {count[0]} checks, {len(bad)} failed, {time.time() - t0:.0f} s')
sys.exit(1 if bad else 0)
