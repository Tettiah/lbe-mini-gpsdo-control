#!/usr/bin/env python3
"""area-b.py CLI WORKDIR PORT CHANNEL - time and state: accuracy, ready, clock, leap second, hidden position, chrony,
USB delay. Simulator only (--sim and GPSDO_SIM=1, always); the time servers and chronyc are made here, on 127.0.0.1.
Uses PORT to PORT+19. CHANNEL: letters and digits; the parts add a digit. MSYS2 python3; works for the Windows program
and for the one of phase2/posix-build.sh (which also gets the test of chrony's socket)."""
import sys
sys.dont_write_bytecode = True
import json, os, re, shutil, socket, struct, subprocess, tempfile, threading, time, urllib.request
CLI, WORK, PORT, CHAN = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), int(sys.argv[3]), sys.argv[4]
WIN = 'posix' not in os.path.basename(CLI)
bad, lock = [], threading.Lock()
SHORT = tempfile.mkdtemp(prefix='ab', dir='/tmp')
def check(ok, what, detail=''):
    with lock:
        print(('ok    ' if ok else 'FAIL  ') + what + ('' if ok else '\n      ' + str(detail).replace('\n', '\n      ')), flush=True)
        if not ok: bad.append(what)
def native(p):
    m = re.match(r'/([a-z])/(.*)', p)
    return f'{m[1].upper()}:/{m[2]}' if WIN and m else p
class Part:
    """A folder, a control channel and an environment of its own."""
    def __init__(self, n, **env):
        self.dir = f'{WORK}/p{n}'
        shutil.rmtree(self.dir, ignore_errors=True)
        os.makedirs(self.dir + '/data')
        self.short = f'{SHORT}/{n}'                   # a socket's name has at most 107 characters
        os.mkdir(self.short, 0o700)
        e = {k: v for k, v in os.environ.items() if not k.startswith('GPSDO_') and k.upper() not in ('TMP', 'TEMP')}
        e.update(GPSDO_SIM='1', GPSDO_SIM_CHANNEL=f'{CHAN}{n}', GPSDO_DATA_DIR=native(self.dir + '/data'), TMP=native(self.dir),
                 TEMP=native(self.dir), TMPDIR=self.dir, XDG_RUNTIME_DIR=self.short)
        e.update(env)
        self.env = e
    def start(self, *a, **env):
        return subprocess.Popen([CLI, '--sim', *a], cwd=self.dir, env={**self.env, **env}, stdin=subprocess.DEVNULL,
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    def end(self, p, timeout=90):
        try: o, e = p.communicate(timeout=timeout)
        except subprocess.TimeoutExpired: p.kill(); o, e = p.communicate(); o += b'\nTIMEOUT'
        return p.returncode, o.decode().replace('\r', ''), e.decode().replace('\r', '')
    def run(self, *a, **env): return self.end(self.start(*a, **env))

class Server(threading.Thread):
    """An NTP server whose time is shift seconds ahead of this computer's."""
    def __init__(self, port, shift=0.0, li=0, stratum=2, wait=0.0):
        super().__init__(daemon=True)
        self.s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.s.bind(('127.0.0.1', port))
        self.shift, self.li, self.stratum, self.wait, self.asked = shift, li, stratum, wait, []
        self.start()
    def run(self):
        while True:
            q, a = self.s.recvfrom(200)
            t = time.time()
            self.asked.append((t, q))
            time.sleep(self.wait)
            st = lambda x: struct.pack('>Q', int((x + 2208988800) * 2**32))
            r = bytes([self.li << 6 | 4 << 3 | 4, self.stratum, 6, 0xEC]) + bytes(8) + b'TEST' + st(t) + q[40:48] + st(t + self.shift)
            self.s.sendto(r + st(time.time() + self.shift), a)

def ntp(port):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.settimeout(3)
    s.sendto(bytes([0x23]) + bytes(47), ('127.0.0.1', port))
    return s.recv(200)
def get(port, path): return urllib.request.urlopen(f'http://127.0.0.1:{port}{path}', timeout=5).read().decode()
def day_left(): return 86400 - int(time.time()) % 86400

def part_status():
    p = Part(1)
    soon = min(600, max(20, day_left() // 2))
    a = p.start('status', '-t', '7', GPSDO_SIM_LEAP=f'{soon + 5},-1')
    rc, o, e = p.end(a)
    check(rc == 0 and 'tAcc 25 ns' in o and '51.47' in o, 'status shows the time accuracy, and the position as before', o + e)
    check(o.count('Leap second: one second is left out in') == 1, 'status names an announced leap second once', o)
    check('tAcc' not in o.split('\n')[0], 'no accuracy before there is one', o)
    rc, o, e = p.run('--hide-position', 'status', '-t', '7')
    check(rc == 0 and 'fix 3D' in o and '51.47' not in o and '-0.00' not in o, 'status without the position', o + e)
    check('Leap' not in o, 'no word of a leap second when none is announced', o)
    rc, o, e = p.run('log', '-t', '7', '-o', 'x.csv', '--hide-position')
    t = open(p.dir + '/x.csv').read()
    check(rc == 0 and ',3D,' in t and '51.47' not in t and {l.count(',') for l in t.split('\n') if l} == {15}, 'log without the position', t + e)
    rc, o, e = p.run('ubx', '-t', '1', '-p', str(PORT), '--hide-position')
    check(rc == 2 and 'its data contains it' in e, 'the UBX server refuses to start', f'{rc} {o}{e}')
    open(p.dir + '/s.conf', 'w').write(f'ubx={PORT}\nhide_position=yes\nready_after=3\n')
    rc, o, e = p.run('serve', '--config', 's.conf', '-t', '1')
    check(rc == 2 and 'its data contains it' in e, 'serve refuses it too, with 2 so that systemd does not try again', f'{rc} {o}{e}')
    rc, o, e = p.run('nmea', '-t', '7', '-p', str(PORT), '--print', '--hide-position')
    check('Position: left out' in o and '$GNGGA' in o and '5128' not in o, 'nmea without the position', o + e)
    for a, w in ((['ready', '--after', '0'], '1 to 1440'), (['ready', '--after', '1441'], '1 to 1440'), (['measure-delay', '-t', '29'], 'at least 30'),
                 (['serve', '--ready-after', 'x'], '1 to 1440'), (['status', '--wait'], 'does not apply'), (['clock', '--delay', '10001'], '-10000'),
                 (['measure-delay', '--server', 'a:b'], 'HOST:PORT'), (['measure-delay', '--server', '1.2.3.4:99999'], 'HOST:PORT'),
                 (['measure-delay'] + ['--server', 'x'] * 9, '8 times')):
        rc, o, e = p.run(*a)
        check(rc == 2 and w in e, 'refused: ' + ' '.join(a), f'{rc} {o}{e}')

def part_service():
    """A service with everything, its clients, and the delay measured beside it."""
    p = Part(2)
    leap = min(600, max(60, day_left() // 2)) if day_left() > 200 else 0
    s1, s2, s3 = Server(PORT + 1), Server(PORT + 2, 0.053, wait=0.02), Server(PORT + 3, li=3, stratum=16)
    s4 = Server(PORT + 4, stratum=0)
    svc = p.start('serve', '--http', str(PORT + 5), '--ntp', str(PORT + 6), '--nmea', str(PORT + 7), '--ready-after', '1', '--delay', '0', '-t', '80',
                  GPSDO_SIM_LEAP=str(leap or 200000))
    time.sleep(1.5)
    rc, o, e = p.run('ready')
    check(rc == 4 and 'Not ready: the PLL is not locked' in o and 'No service' not in o, 'ready through the service: not locked', f'{rc} {o}{e}')
    j = json.loads(get(PORT + 5, '/status'))
    check(j['ready'] == {'state': 'no', 'locked_s': 0, 'limit_s': 60} and j['time']['computer_offset_ms'] is None, '/status at the start', j)
    m = p.start('measure-delay', '-t', '60', *sum((['--server', f'127.0.0.1:{PORT + i}'] for i in (1, 2, 3, 4)), []))
    c = p.start('clock', '-t', '20')
    w = p.start('ready', '--wait', '-t', '75')
    time.sleep(10)
    rc, o, e = p.run('ready', '--after', '2')
    check(rc == 4 and re.search(r'locked for \d+ s; ready in', o) and 'at least' not in o, 'ready through the service: settling', f'{rc} {o}{e}')
    rc, o, e = p.run('--hide-position', 'status', '-t', '3')
    rc2, o2, e2 = p.run('status', '-t', '3')
    check('fix 3D' in o and '51.47' not in o and '51.47' in o2, 'a client that hides the position does so for itself only', o + o2)
    rc, o, e = p.end(c)
    d = re.search(r'minus GPS time: ([+-][\d.]+) ms', o)
    check(rc == 0 and d and abs(float(d[1])) < 400 and 'was not set' in o and 'measure-delay' in o, 'clock through the service', f'{rc} {o}{e}')
    clock = float(d[1]) if d else 0
    j = json.loads(get(PORT + 5, '/status'))
    check(j['time']['accuracy_ns'] == 25 and abs(j['time']['computer_offset_ms'] - clock) < 40, '/status: accuracy and clock', j)
    check(j['ready']['state'] == 'settling' and j['ready']['locked_s'] > 5, '/status: settling', j)
    check((j['time']['leap_second'] or {}).get('change') == 1, '/status: the leap second', j)
    t = get(PORT + 5, '/metrics')
    check('\ngpsdo_time_accuracy_ns 25\n' in t and '\ngpsdo_ready 0\n' in t, '/metrics', t)
    r = ntp(PORT + 6)
    check(r[0] >> 6 == (1 if leap else 0) and r[1] == 1, f'the NTP server announces it on the last day (leap indicator {r[0] >> 6})')
    rc, o, e = p.end(m)
    v = {k: [float(x) for x in re.findall(rf'127.0.0.1:{PORT + k} +(-?[\d.]+) ms   round', o)] for k in (1, 2)}
    check(rc == 0 and len(v[1]) >= 3 and len(v[2]) >= 3, 'measure-delay beside the service', f'{rc} {o}{e}')
    if v[1] and v[2]:
        a, b = (sorted(x)[len(x) // 2] for x in (v[1], v[2]))
        check(abs(b - a - 53) < 20, f'a server that is 53 ms ahead shows a delay 53 ms longer ({b - a:.1f})', o)
        check(abs(a - clock) < 40, f'a right server finds what clock finds ({a:.1f} and {clock:.1f} ms)', o)
    check(re.search(r'^delay=-?\d+$', o, re.M) and 'disagree' in o and 'Nothing was changed' in o, 'its result', o)
    check(e.count('no valid time itself') >= 3 and e.count('kiss-o') == 1 and len(s4.asked) == 1, 'a server without time is left out, one that refuses is asked no more', e)
    gaps = [b[0] - a[0] for s in (s1, s2, s3) for a, b in zip(s.asked, s.asked[1:])]
    check(gaps and min(gaps) > 15.5, f'no server is asked faster than every 16 s ({min(gaps or [0]):.1f})')
    check(len({q[40:48] for s in (s1, s2, s3, s4) for _, q in s.asked}) == sum(len(s.asked) for s in (s1, s2, s3, s4)) and
          all(q[:40] == b'\x23' + bytes(39) for s in (s1, s2) for _, q in s.asked), 'every question has a stamp of its own and tells nothing')
    rc, o, e = p.end(w)
    check(rc == 0 and 'Ready to use: the PLL has been locked for' in o, 'ready --wait ends when it is', f'{rc} {o}{e}')
    j = json.loads(get(PORT + 5, '/status'))
    check(j['ready']['state'] == 'ready' and '\ngpsdo_ready 1\n' in get(PORT + 5, '/metrics'), '/status and /metrics: ready', j)
    rc, o, e = p.end(svc)
    check(rc == 0 and not e, 'the service ends without an error', f'{rc} {e}')

def part_alone():
    p = Part(3)
    s = Server(PORT + 8, 0.2)
    r, c = p.start('ready', '--after', '1', '-t', '9'), None
    rc, o, e = p.end(r)
    check(rc == 4 and 'asked no service' in o and 'not a measurement' in o, 'ready without a service', f'{rc} {o}{e}')
    rc, o, e = p.run('clock', '-t', '5')
    check(rc == 1 and 'No valid GPS time' in e, 'clock: too short', f'{rc} {o}{e}')
    a, b = Part(4), Part(5)
    a, b = (a, a.start('clock', '-t', '18')), (b, b.start('measure-delay', '-t', '30', '--server', f'127.0.0.1:{PORT + 8}'))
    c = p.start('clock', '-t', '18', '--delay', '1000')
    (_, o, e), (_, o2, e2) = a[0].end(a[1]), p.end(c)
    x, y = (re.search(r'time: ([+-][\d.]+) ms', t) for t in (o, o2))
    check(x and y and abs(float(x[1]) - float(y[1]) - 1000) < 60 and 'Corrected' in o2, 'clock --delay takes the delay out', o + e + o2 + e2)
    rc, o, e = b[0].end(b[1])
    m = re.search(r'^delay=(\d+)$', o, re.M)
    check(rc == 0 and m and x and abs(int(m[1]) - float(x[1]) - 200) < 60 and 'few samples' in o, 'measure-delay with the device to itself', o + e)
    rc, o, e = p.run('ready', '--after', '1', GPSDO_SIM_FAULT='0,99')
    check(rc == 4 and 'not locked' in o, 'ready without lock', o + e)

def part_hidden_service():
    """hide_position=yes for a service: its log, its NMEA server and its clients; and a leap second that is days away."""
    p = Part(6)
    open(p.dir + '/s.conf', 'w').write(f'nmea={PORT + 9}\nntp={PORT + 10}\nlog=svc.csv\ninterval=1\nhide_position=yes\nready_after=3\nlan=no\n')
    svc = p.start('serve', '--config', 's.conf', '-t', '32', GPSDO_SIM_LEAP='400000')
    time.sleep(8)
    n = socket.create_connection(('127.0.0.1', PORT + 9), 3); n.settimeout(3)
    got = b''
    while got.count(b'GGA') < 3: got += n.recv(4000)
    check(b'5128' not in got, 'the NMEA server of the service sends no position', got)
    rc, o, e = p.run('status', '-t', '3')
    check('fix 3D' in o and '51.47' not in o and re.search(r'one second is added in 4\.\d days', o), 'its clients get none either', o + e)
    rc, o, e = p.run('log', '-t', '4', '-o', 'c.csv')
    check('51.47' not in open(p.dir + '/c.csv').read(), 'nor does a client\'s log', o + e)
    rc, o, e = p.run('ready')
    check(rc == 4 and 'ready in 2.' in o, 'ready_after= of the configuration counts', f'{rc} {o}{e}')
    time.sleep(5)
    r = ntp(PORT + 10)
    check(r[0] >> 6 == 0 and r[1] == 1, f'days before the leap second the NTP server does not announce it (indicator {r[0] >> 6})')
    n.close()
    p.end(svc)
    t = open(p.dir + '/svc.csv').read()
    check(',3D,' in t and '51.47' not in t, 'the log of the service has no position', t[-300:])
    open(p.dir + '/no.conf', 'w').write('hide_position=perhaps\n')
    rc, o, e = p.run('serve', '--config', 'no.conf', '-t', '1')
    check(rc == 2 and 'line 1 is not understood' in e, 'hide_position takes yes or no', f'{rc} {o}{e}')

TRACK = '47505300,GPS,1,1766440000.123456789,0.000012345,-0.000000500,0.000010000,-12.345,0.001,0.050,0.000000001,0.000500000,16.0,Normal\n'
NET = 'C0000201,192.0.2.1,3,1766440000.123456789,-0.000200000,-0.000000500,0.000300000,-12.345,0.001,0.050,0.010000000,0.002000000,64.2,Insert second\n'
NONE = '00000000,,0,0.000000000,0.000000000,0.000000000,0.000000000,0.000,0.000,0.000,1.000000000,1.000000000,0.0,Not synchronised\n'
def sources(st, reach='377', off='0.053210000'):
    return f'^,*,192.0.2.1,2,6,377,33,-0.000200000,-0.000210000,0.012000000\n#,{st},GPS,0,4,{reach},7,{off},{off},0.001000000\n'
STATS = '192.0.2.1,10,5,640,-0.01,0.05,0.000001000,0.000200000\nGPS,16,8,240,-0.012,0.123,0.000001000,0.000900000\n'
SEL = 'N,GPS,N,N,-,-,-,-,-,-,-,-,-,7,1.0,-0.001,0.001,?\n'
CLIENTS = ('127.0.0.1,0,0,127,127,4294967295,12,0,3,127,2\n192.0.2.77,1234,2,6,127,17,0,0,127,127,4294967295\n'
           '2001:db8::5,1,0,127,127,300,0,0,127,127,4294967295\n')
def part_chrony():
    """chrony-status and measure-delay with a made-up chronyc, whose answers are files."""
    p = Part(7)
    def fake(name, **f):
        d = f'{p.dir}/{name}'; os.makedirs(d)
        for k, v in f.items(): open(f'{d}/{k}.txt', 'w').write(v)
        if WIN:
            open(d + '/chronyc.cmd', 'w').write('@if not exist "%~dp0%3.txt" exit /b 1\r\n@type "%~dp0%3.txt"\r\n@if exist "%~dp0%3-rc.txt" exit /b 1\r\n')
            return native(d) + '/chronyc.cmd'
        open(d + '/chronyc', 'w').write(f'#!/bin/sh\n[ "$1$2" = -n-c ] || exit 9\n[ -e "{d}/$3.txt" ] || exit 1\ncat "{d}/$3.txt"\n[ ! -e "{d}/$3-rc.txt" ]\n')
        os.chmod(d + '/chronyc', 0o755)
        return d + '/chronyc'
    def st(name, want, *words, args=(), **f):
        rc, o, e = p.run('chrony-status', *args, GPSDO_CHRONYC=fake(name, **f))
        t = o + e
        check(rc == want and all(w in t for w in words), f'chrony-status: {name}', f'rc {rc}\n{t}')
        return t
    st('used', 0, 'follows this device (GPS) (stratum 1)', 'time: -0.012 ms', 'it is the selected source', '+53.210 ms, last sample 7 s ago; spread 0.900 ms over 16 samples',
       tracking=TRACK, sources=sources('*'), sourcestats=STATS)
    st('together', 0, 'together with others', tracking=NET, sources=sources('+'), sourcestats=STATS)
    st('net', 3, 'follows 192.0.2.1 (stratum 3)', 'time: +0.200 ms', 'good to 7.2 ms', 'one second is added', 'other sources are better', tracking=NET, sources=sources('-'), sourcestats=STATS)
    st('false', 3, 'false ticker', 'measure-delay', tracking=NET, sources=sources('x'), sourcestats=STATS)
    st('jitter', 3, 'vary too much', tracking=NET, sources=sources('~'), sourcestats=STATS)
    st('noselect', 3, 'only watches', tracking=NET, sources=sources('?'), sourcestats=STATS, selectdata=SEL)
    st('few', 3, 'too few samples, or none', tracking=NET, sources=sources('?', '1'), sourcestats=STATS, selectdata=SEL.replace('N,GPS', 'M,GPS', 1))
    st('oldchrony', 3, 'has the option noselect, or', tracking=NET, sources=sources('?', '1'), sourcestats=STATS)
    st('unreached', 3, 'none of its last samples', 'chrony=', tracking=NET, sources=sources('?', '0'), sourcestats=STATS)
    st('unlisted', 3, 'does not know this device', 'none of its 1 source is', tracking=NET, sources=sources('?').split('\n')[0] + '\n', sourcestats=STATS)
    st('nosync', 3, 'not synchronised', tracking=NONE, sources=sources('?', '1'), sourcestats=STATS)
    st('stopped', 1, 'chrony is not running', tracking='506 Cannot talk to daemon\n', **{'tracking-rc': ''})
    st('stopped2', 1, 'chrony is not running', tracking='506 Cannot talk to daemon\n')
    st('junk', 3, 'does not know this device', tracking=TRACK, sources='#\n#,,\n,,,,,,,,,,,,,,,,,,,,,,,\n' + 'x' * 70000)
    t = st('clients', 0, '2 computers have asked', '192.0.2.77', '1234 requests', '17 s ago, 2 not answered', '2001:db8::5', '1 request,', args=('--clients',),
       tracking=TRACK, sources=sources('*'), sourcestats=STATS, clients=CLIENTS)
    check('127.0.0.1' not in t, 'chrony-status: a computer that has only asked with chronyc is left out', t)
    st('noclients', 0, 'No computer has asked', 'allow', args=('--clients',), tracking=TRACK, sources=sources('*'), sourcestats=STATS, clients='')
    st('notroot', 1, 'sudo lbe-mini-gpsdo-control-cli chrony-status --clients', args=('--clients',), tracking=TRACK, sources=sources('*'), sourcestats=STATS,
       clients='501 Not authorised\n', **{'clients-rc': ''})
    st('many', 0, '40 computers have asked', 'and 8 more', args=('--clients',), tracking=TRACK, sources=sources('*'), sourcestats=STATS,
       clients=''.join(f'192.0.2.{i},{i + 1},0,6,127,17,0,0,127,127,4294967295\n' for i in range(40)))
    rc, o, e = p.run('chrony-status', GPSDO_CHRONYC='/no/such/chronyc')
    check(rc == 1 and 'apt install chrony' in e, 'chrony-status: not installed', f'{rc} {o}{e}')
    if WIN:
        rc, o, e = p.run('chrony-status'); check(rc == 2 and 'is for Linux' in e, 'chrony-status on Windows', f'{rc} {o}{e}')
        rc, o, e = p.run('measure-delay'); check(rc == 2 and '--server HOST' in e, 'measure-delay on Windows asks for a server', f'{rc} {o}{e}')
    rc, o, e = p.run('measure-delay', '-t', '30', GPSDO_CHRONYC=fake('md1', tracking=TRACK, sources=sources('*'), sourcestats=STATS))
    check(rc == 1 and 'cannot check it' in e, 'measure-delay: chrony that follows the device cannot check it', f'{rc} {o}{e}')
    rc, o, e = p.run('measure-delay', '-t', '30', GPSDO_CHRONYC=fake('md2', tracking=NET, sources=sources('?'), sourcestats=STATS, selectdata=SEL))
    check(rc == 0 and '\ndelay=53\n' in o and 'add it to that one' in o and '2 of 2' in o, 'measure-delay with chrony\'s estimate', f'{rc} {o}{e}')

def part_socket():
    """The service's samples for chrony, on a socket as chronyd makes it: 40 bytes, and the leap second in them."""
    if WIN:
        rc, o, e = Part(8).run('serve', '--chrony', 'x'); check(rc == 2 and 'is for Linux' in e, '--chrony is for Linux', o + e); return
    for n, (leap, want) in enumerate(((f'{min(600, day_left() // 2)}', 1), (f'{min(600, day_left() // 2)},-1', 2), ('400000', 0))):
        p = Part(f'8{n}', GPSDO_SIM_LEAP=leap)
        s = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM); s.settimeout(25); s.bind(p.short + '/c.sock')
        svc = p.start('serve', '--chrony', p.short + '/c.sock', '-t', '19')
        try: b = s.recv(200)
        except socket.timeout: b = b''
        rc, o, e = p.end(svc)
        ok = len(b) == 40
        if ok:
            sec, us, off, pulse, li, pad, magic = struct.unpack('<qqdiiii', b)
            ok = abs(sec - time.time()) < 30 and 0 <= us < 1000000 and abs(off) < 0.5 and (pulse, li, pad, magic) == (0, want, 0, 0x534f434b)
        check(ok, f'chrony gets leap {want} for a leap second in {leap} s', f'{b} {o}{e}')

parts = [part_service, part_hidden_service, part_alone, part_status, part_chrony, part_socket]
def guarded(f):
    try: f()
    except Exception as x: check(False, f.__name__, repr(x))
t0, th = time.time(), [threading.Thread(target=guarded, args=(f,)) for f in parts]
for t in th: t.start()
for t in th: t.join()
shutil.rmtree(SHORT, ignore_errors=True)
print(f'{time.time() - t0:.0f} s; ' + ('PASS' if not bad else f'{len(bad)} FAILED: ' + '; '.join(bad)))
sys.exit(bool(bad))
