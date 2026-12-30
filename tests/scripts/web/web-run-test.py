#!/usr/bin/env python3
"""web-run-test.py CLI WORKDIR - the web app's commands, files, profiles, antenna tests and surveys (-webrun.c). Simulator only,
127.0.0.1 only, ports 18510 to 18514 (and UDP 18519 for a made-up time server). WORKDIR must be new. About 5 minutes."""
import http.client, json, os, pathlib, re, socket, struct, subprocess, sys, threading, time
from urllib.parse import quote
cli, work = os.path.abspath(sys.argv[1]), pathlib.Path(sys.argv[2]).resolve()
work.mkdir(parents=True)
PW, bad, n = 'test-password', 0, 0
services = []
def ok(what, right, more=''):
    global bad, n
    n += 1
    if not right: bad += 1
    print(('ok    ' if right else 'FAIL  ') + what + (' [%s]' % (str(more)[:700],) if not right else ''), flush=True)

class Service:
    """One simulated service with its own channel, folders and port."""
    def __init__(self, name, port, *args, before=None, **more):
        self.port, self.dir = port, work / name
        (self.dir / 'data').mkdir(parents=True)
        (self.dir / 'cwd').mkdir()
        self.env = dict(os.environ, GPSDO_SIM='1', GPSDO_SIM_CHANNEL='r%s%d' % (name[:4], os.getpid() % 100000), GPSDO_DATA_DIR=str(self.dir / 'data'), GPSDO_SIM_RELOCK='3',
                        TMP=str(self.dir), TEMP=str(self.dir), TMPDIR=str(self.dir), **more)
        if before: before(self.dir / 'data')
        assert self.cmd('web-password', text=PW + '\n' + PW + '\n').returncode == 0
        self.log = open(self.dir / 'service.txt', 'w')
        self.p = subprocess.Popen([cli, 'serve', '--web', str(port), *args], env=self.env, cwd=self.dir / 'cwd', stdout=self.log, stderr=self.log)
        self.me = None; services.append(self)
        self.login()
    def login(self):
        for _ in range(80):
            try: socket.create_connection(('127.0.0.1', self.port), 1).close(); break
            except OSError: time.sleep(0.2)
        r = self.ask('POST', 'login', {'password': PW})[2]
        self.me = (r.getheader('Set-Cookie') or '').split(';')[0]
    def cmd(self, *a, text=''): return subprocess.run([cli, *a], env=self.env, cwd=self.dir / 'cwd', input=text, capture_output=True, text=True, timeout=90)
    def raw(self, method, what, body=None, cookie=True):
        c = http.client.HTTPConnection('127.0.0.1', self.port, timeout=20)
        h = {'Content-Type': 'application/json'} if body is not None else {}
        if cookie and self.me: h['Cookie'] = self.me
        c.request(method, '/api/v1/' + what, body if body is None or isinstance(body, (str, bytes)) else json.dumps(body), h)
        r = c.getresponse(); t = r.read(); c.close()
        return r.status, t, r
    def ask(self, method, what, body=None, cookie=True):
        s, t, r = self.raw(method, what, body, cookie)
        try: return s, json.loads(t.decode()), r
        except ValueError: return s, t.decode(errors='replace'), r
    def get(self, what): return self.ask('GET', what)[1]
    def post(self, what, body): return self.ask('POST', what, body)[1]
    def start(self, command, **more):
        j = self.post('run', dict(more, command=command))
        return j.get('job') or ok('started: ' + command, False, j)
    def wait(self, job, secs=40):
        """The whole output, read in pieces as the page does, and the last answer."""
        text, at, end = '', 0, time.time() + secs
        while True:
            j = self.get('job?id=%s&from=%d' % (job, at))
            if 'next' not in j: return text, j
            text, at = text + j['text'], j['next']
            if not j['running'] and not j['text']: return text, j
            if time.time() > end: return text, j
            if not j['text']: time.sleep(0.15)
    def run(self, command, secs=40, **more): return self.wait(self.start(command, **more), secs)
    def until(self, job, what, secs=20):
        for _ in range(secs * 5):
            j = self.get('job?id=%d&from=0' % job)
            if what in j['text'] or not j['running']: return j
            time.sleep(0.2)
        return j
    def output(self): time.sleep(1.3); return self.get('live')['status']['output']
    def close(self):
        t0 = time.time(); self.p.terminate()
        try: self.p.wait(20)
        except subprocess.TimeoutExpired: self.p.kill(); self.p.wait(10); ok('the service ended in time', False)
        self.log.close()
        return time.time() - t0

PROFILE = '# by hand\noutput=on\ndrive=16\nfrequency=24.576M\n'
CALLS = [('GET', 'job?id=1', None), ('GET', 'jobs', None), ('GET', 'jobfile?id=1', None), ('GET', 'profiles', None), ('GET', 'profile?name=a', None), ('GET', 'antenna', None), ('GET', 'surveys', None),
         ('POST', 'run', {'command': 'info'}), ('POST', 'stop', {'job': 1}), ('POST', 'profile', {'name': 'a', 'text': PROFILE}), ('POST', 'profile-save', {'name': 'a'}),
         ('POST', 'profile-delete', {'name': 'a'}), ('POST', 'antenna-delete', {'number': 1, 'utc': 'x'})]
COORD = re.compile(r'\b\d{1,3}\.\d{5,7},\s?-?\d{1,3}\.\d{5,7}')

def serve(*a, **k): return Service(*a, **k)

def ntp_server(stop):
    """Answers like a time server that is 5 ms away and right."""
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.bind(('127.0.0.1', 18519)); s.settimeout(0.3)
    while not stop.is_set():
        try: q, who = s.recvfrom(100)
        except OSError: continue
        t = time.time() + 2208988800; b = struct.pack('>II', int(t), int(t % 1 * 2 ** 32))
        s.sendto(bytes([0x24, 1, 6, 0xEC]) + bytes(20) + q[40:48] + b + b, who)
    s.close()

try:
    a = serve('main', 18510, '--history', str(work / 'hist'))
    for m, u, b in CALLS: ok('without a login: %s %s' % (m, u), a.ask(m, u, b, cookie=False)[0] == 401)
    for u in ['run', 'stop', 'profile-save', 'profile-delete', 'antenna-delete']: ok('no GET for ' + u, a.ask('GET', u)[0] == 404)
    for u in ['job', 'jobs', 'jobfile', 'profiles', 'antenna', 'surveys']: ok('no POST for ' + u, a.ask('POST', u, {})[0] == 404)
    s = socket.create_connection(('127.0.0.1', a.port), 5); s.sendall(b'POST /api/v1/run HTTP/1.1\r\nHost: 127.0.0.1\r\nCookie: ' + a.me.encode() + b'\r\nContent-Type: application/json\r\nOrigin: http://evil.example\r\nContent-Length: 18\r\n\r\n{"command":"info"}')
    ok('another site cannot run anything', b' 403 ' in s.recv(100)); s.close()
    ok('nothing has run yet', a.get('jobs') == {'jobs': []}, a.get('jobs'))

    # ---- commands and their output ----
    t, j = a.run('info'); ok('info', j['exit_code'] == 0 and 'SIM0001' in t and 'Frequency plan' in t and not j['running'] and j['file'] is None, (t, j))
    t, j = a.run('  lbe-mini-gpsdo-control-cli\tinfo '); ok('with the program name in front', j['exit_code'] == 0 and 'SIM0001' in t, (t, j))
    t, j = a.run('minigps'); ok('the name alone lists the commands', j['exit_code'] == 0 and 'usage:' in t, (t, j))
    t, j = a.run('help'); ok('help is whole', j['exit_code'] == 0 and 'usage:' in t and t.rstrip().endswith('(expert use)') and len(t) > 6000, (len(t), t[-200:]))
    ok('and is what the command line prints', t.split() == a.cmd('help').stdout.split())
    t, j = a.run('--version'); ok('--version', j['exit_code'] == 0 and 'lbe-mini-gpsdo-control-cli' in t, t)
    for c, want, code in [('list', 'SIM0001', 0), ('presets', 'rtlsdr', 0), ('plan 28.8M', '28800000', 0), ('plans 10M -n 3', "'set 10M --plan N'", 0), ('events -n 5', 'service started', 0),
                          ('report --period week', 'eek', 0), ('blink on', 'LED blinking', 0), ('blink off', 'normal', 0), ('sky -t 2', 'used in the fix', 0), ('ready', '', None), ('clock -t 12', '', None),
                          ('chrony-status', 'chrony', None), ('measure-delay', '', None), ('watch -t 2', 'Watching', None), ('antenna --list', 'No antenna test is saved', 0), ('diag', 'Connected', 0)]:
        t, j = a.run(c); ok(c, want.lower() in t.lower() and t and not j['running'] and (j['exit_code'] == code if code is not None else isinstance(j['exit_code'], int)), (t, j))
    ok('the history is still there after report', len(a.get('history?seconds=900')['rows']) > 5)
    for c in ['nonsense', 'chrony /tmp/x 0', 'history ' + str(work / 'evil'), 'alerts', 'reports', 'web 80 1', '--nonsense', 'status --nonsense', 'status -t', 'set', 'plan 1 2']:
        t, j = a.run(c); ok('an error from the command line: ' + c, j['exit_code'] == 2 and t, (t, j))
    ok('none of the names of the service\'s parts did anything', a.p.poll() is None and not (work / 'evil').exists() and a.get('history?seconds=900')['rows'])
    job = a.start('status -t 4'); time.sleep(1.8); j = a.get('job?id=%d&from=0' % job)
    ok('output comes while it runs', j['running'] and j['exit_code'] is None and 'GPS' in j['text'] and j['next'] == len(j['text'].encode()), j)
    t, j = a.wait(job); ok('the whole of it, and the position', t.count('GPS ') >= 3 and COORD.search(t) and j['exit_code'] == 0, (t, j))
    e = a.get('job?id=%d&from=%d' % (job, j['next'])); ok('nothing more comes', e['text'] == '' and e['next'] == j['next'] and not e['lost'])
    e = a.get('job?id=%d&from=999999' % job); ok('from behind the end', e['text'] == '' and e['next'] == j['next'], e)
    e = a.get('job?id=%d' % job); ok('without from it begins at the start', e['from'] == 0 and e['text'] == t, e)
    for q in ['', '?id=x', '?id=', '?from=0', '?id=%d&from=-1' % job, '?id=%d&from=1x' % job, '?id=%d&from=99999999999999999999' % job, '?id=1&id=2', '?id=%%', '?id=1%00']:
        ok('wrong: job' + q, a.ask('GET', 'job' + q)[0] in (400, 404) and a.ask('GET', 'job' + q)[0] == (400 if q != '?id=x' and q != '?id=' else a.ask('GET', 'job' + q)[0]), a.ask('GET', 'job' + q)[:2])
    ok('an unknown job', a.ask('GET', 'job?id=9999')[0] == 404 and a.ask('POST', 'stop', {'job': 9999})[0] == 404 and a.ask('GET', 'jobfile?id=9999')[0] == 404)
    ok('a command without a file', a.ask('GET', 'jobfile?id=%d' % job)[0] == 404)
    ok('HEAD', a.raw('HEAD', 'jobs')[1] == b'')

    # ---- what is refused ----
    for c in ['watch --run "touch x"', 'log --run x', 'watch --webhook http://127.0.0.1:1/', 'log --webhook-format json', 'watch --event-log', 'watch --syslog', 'info --direct', '--direct info', '--sim info', 'info --sim',
              '-s SIM0001 info', 'info -s OTHER', 'serve', 'serve --config /etc/passwd', 'tui', 'tui-feed', 'app-feed', 'web-password', 'web-password off', 'nmea -p 18517', 'http', 'ubx', 'ntp', 'events --system',
              'events -o x.csv', 'report x.csv', 'report --period week x.csv', 'report --period week --history ' + str(work), 'report --system --period week', '--read-only serve', 'minigps serve']:
        s, j, r = a.ask('POST', 'run', {'command': c, 'yes': True}); ok('refused: ' + c, s == 400 and j['ok'] is False and len(j['text']) > 20 and 'job' not in j, (s, j))
    for b in ['', '{', '[]', '{}', '{"command":{"a":1}}', '{"command":"info","command":"info"}', {'command': ''}, {'command': '   '}, {'command': 'info\n'}, {'command': 'info \x1b[31m'}, {'command': 'x' * 501},
              {'command': 'antenna --name ' + 'a ' * 60}, b'{"command":"info \xff"}', {'command': 'x' * 9000}]:
        s, j, r = a.ask('POST', 'run', b); ok('wrong input: ' + str(b)[:50], s == 400 and j['ok'] is False, (s, j))
    for b in ['{}', '', {'job': 'x'}, {'job': -1}]: ok('wrong stop: %s' % (b,), a.ask('POST', 'stop', b)[0] in (400, 404))
    ok('the password is still there', (a.dir / 'data/web.txt').exists() and a.p.poll() is None)

    # ---- changes ask first ----
    a.run('set 10M', yes=True); a.run('drive 8', yes=True); a.run('output on', yes=True); first = a.output(); last = a.get('jobs')['jobs'][0]['id']
    ok('with yes they run', first == {**first, 'frequency_hz': 1e7, 'drive_ma': 8, 'enabled': True}, first)
    for c, q in [('set 28.8M', 'Write 28.8 MHz to the device?'), ('set rtlsdr --plan 2', 'Write plan 2 for 28.8 MHz to the device?'), ('--hide-position set 1M --no-wait', 'Write 1 MHz to the device?'), ('output off', 'Turn the output OFF?'),
                 ('drive 32', 'Set the drive to 32 mA (+10.3 dBm at 10 MHz)?'), ('reg 0 20 --force', 'register 0'), ('set 380', 'published range'), ('set 123456789.123457', 'is not available')]:
        s, j, r = a.ask('POST', 'run', {'command': c}); ok('asks: ' + c, s == 200 and j['ok'] is False and q in j.get('confirm', '') and 'job' not in j, (s, j))
    s, j, r = a.ask('POST', 'run', {'command': 'load x', 'file': PROFILE}); ok('asks: load', s == 200 and j.get('confirm') == 'Apply 24.576 MHz, 16 mA, output on to the device?', j)
    ok('nothing ran and nothing changed', a.output() == first and a.get('jobs')['jobs'][0]['id'] == last)
    for c, code in [('set 9G', 2), ('set 10M 20M', 2), ('output maybe', 2), ('drive 9', 2), ('drive', 2), ('reg 0 20', 2), ('reg 0 300 --force', 2), ('set 10M --plan 99', 2), ('output off --nonsense', 2), ('set 1M --read-only', 1)]:
        t, j = a.run(c); ok('wrong or read-only: an error and no question: ' + c, j['exit_code'] == code and t, (t, j))
    ok('still nothing changed', a.output() == first)
    t, j = a.run('set 28.8M -y'); ok('-y is a yes', j['exit_code'] == 0 and 'Written and verified' in t and 'locked' in t, (t, j))
    t, j = a.run('drive 24 -y'); t, j = a.run('output off', yes=True); o = a.output(); ok('changed', o['frequency_hz'] == 28.8e6 and o['drive_ma'] == 24 and o['enabled'] is False, o)
    t, j = a.run('reg 0 20 --force', yes=True); ok('reg', j['exit_code'] == 0 and 'Register 0' in t, (t, j))
    t = a.cmd('events').stdout; ok('changes are in the event log', 'frequency set to 28.8 MHz' in t and 'register 0' in t, t)

    # ---- files ----
    t, j = a.run('save "../../My profile.ini"'); name = j['file'] and j['file']['name']
    ok('save makes a file to download', j['exit_code'] == 0 and name == 'My profile.ini', (t, j))
    s, f, r = a.raw('GET', 'jobfile?id=%d' % j['id']); saved = f.decode()
    ok('its text', s == 200 and 'n31=' in saved and 'drive=24' in saved and 'attachment; filename="' in r.getheader('Content-Disposition') and len(f) == j['file']['bytes'], (s, f))
    t, j = a.run('load it', yes=True, file=PROFILE); o = a.output(); ok('load with a file', j['exit_code'] == 0 and o['frequency_hz'] == 24576000 and o['drive_ma'] == 16 and o['enabled'] is True, (t, o))
    t, j = a.run('load', yes=True, file=saved); o = a.output(); ok('load without a name, what save made', j['exit_code'] == 0 and o['frequency_hz'] == 28.8e6 and o['drive_ma'] == 24, (t, o))
    for f in ['x=1\n', 'output=on\n', 'output=on\ndrive=8\n', 'output=on\ndrive=8\nfrequency=9G\n', '#' * 5000, '\x00', 'null', '']:
        s, j, r = a.ask('POST', 'run', {'command': 'load x', 'yes': True, 'file': f}); ok('refused as a profile: %r' % f[:20], s == 400 and j['text'], (s, j))
    for c in ['load', 'load nowhere', 'load /etc/passwd', 'load ../web.txt']: s, j, r = a.ask('POST', 'run', {'command': c, 'yes': True}); ok('no file has come: ' + c, s == 400 and 'profile' in j['text'], (s, j))
    job = a.start('log -o ' + str(a.dir / 'cwd' / 'evil.csv').replace('\\', '/')); time.sleep(4.3); j = a.get('job?id=%d' % job)
    ok('a log grows while it runs', j['running'] and j['file'] and j['file']['bytes'] > 100, j)
    a.post('stop', {'job': job}); t, j = a.wait(job, 5); f = a.raw('GET', 'jobfile?id=%d' % job)
    ok('stop ends it in good order', not j['running'] and j['exit_code'] == 0 and 'rows written to' in t, (t, j))
    rows = f[1].decode().splitlines(); ok('the file: header, rows, type, name', rows[0].startswith('utc,') or 'pll' in rows[0], rows[:2]); ok('as many rows as it says', int(re.search(r'(\d+) rows', t)[1]) == len(rows) - 1, (t, rows))
    ok('as a CSV with the last part of the name', f[2].getheader('Content-Type').startswith('text/csv') and 'filename="evil.csv"' in f[2].getheader('Content-Disposition'), f[2].getheader('Content-Disposition'))
    t, j = a.run('log -t 2'); ok('log without a name', re.fullmatch(r'lbe-mini-gpsdo-control-log-\d{8}-\d{6}\.csv', j['file']['name'] if j['file'] else ''), j)
    t, j = a.run('selftest -t 5 -o "../a\u00e4b.txt"'); f = a.raw('GET', 'jobfile?id=%d' % j['id'])
    ok('selftest with a report', j['file'] and j['file']['name'] == 'a_b.txt' and b'Result:' in f[1], (t, j))
    ok('nothing was written where the service runs', not [x for x in (a.dir / 'cwd').iterdir() if x.name[0] != 'C'] and   # C: is what the POSIX build makes of this PC's paths
       not list((a.dir / 'data').glob('*evil*')), list((a.dir / 'cwd').iterdir()))
    ok('stopping an ended one', a.post('stop', {'job': job})['ok'])

    # ---- profiles ----
    ok('no profiles at first', a.get('profiles') == {'profiles': []})
    j = a.post('profile', {'name': '  Roof East.ini ', 'text': PROFILE}); ok('one is kept', j['ok'] and j['name'] == 'roof east', j)
    ok('as a file of its own', (a.dir / 'data/profiles/roof east.ini').read_bytes().decode() == PROFILE)
    if os.name != 'nt' and 'posix' not in cli.lower(): ok('for the service only', (a.dir / 'data/profiles/roof east.ini').stat().st_mode & 0o777 == 0o600)
    s, j, r = a.ask('POST', 'profile', {'name': 'roof east', 'text': PROFILE.replace('16', '32')}); ok('not over an old one', s == 200 and not j['ok'] and j['exists'] is True, j)
    ok('the old one is as it was', b'drive=16' in a.raw('GET', 'profile?name=roof%20east')[1])
    j = a.post('profile', {'name': 'roof east', 'text': PROFILE.replace('16', '32'), 'replace': True}); ok('with replace', j['ok'] and b'drive=32' in a.raw('GET', 'profile?name=Roof+East')[1], j)
    j = a.post('profile-save', {'name': 'Now'}); ok('the device\'s settings', j['ok'] and '28.8 MHz, 24 mA, output' in j['text'], j)
    ok('not twice', a.post('profile-save', {'name': 'now'}).get('exists') is True and a.post('profile-save', {'name': 'now', 'replace': True})['ok'])
    p = a.get('profiles')['profiles']; ok('the list', [x['name'] for x in p] == ['now', 'roof east'] and p[1]['frequency_hz'] == 24576000 and p[1]['drive_ma'] == 32 and p[1]['output'] is True and p[0]['frequency_hz'] == 28.8e6
                                          and abs(p[0]['saved_utc'] - time.time()) < 100 and p[1]['text'] == '24.576 MHz, 32 mA, output on', p)
    s, f, r = a.raw('GET', 'profile?name=now'); ok('download', s == 200 and 'filename="now.ini"' in r.getheader('Content-Disposition') and b'nc2_ls=' in f, f)
    s, j, r = a.ask('POST', 'run', {'command': 'load', 'profile': 'Roof East'}); ok('load asks about a kept one', 'Apply 24.576 MHz, 32 mA' in j.get('confirm', ''), j)
    t, j = a.run('load', yes=True, profile='roof east'); ok('and loads it', j['exit_code'] == 0 and a.output()['drive_ma'] == 32, (t, j))
    t, j = a.run('load now -y'); ok('by the name in the command too', j['exit_code'] == 0 and a.output()['drive_ma'] == 24, (t, j))
    a.post('profile', {'name': '-y', 'text': PROFILE}); s, j, r = a.ask('POST', 'run', {'command': 'load', 'profile': '-y'})
    ok('a profile named like an option is no option', j['ok'] is False and 'Apply 24.576 MHz' in j.get('confirm', '') and a.post('profile-delete', {'name': '-y'})['ok'], j)
    ok('one that is not there', a.ask('POST', 'run', {'command': 'load', 'profile': 'nowhere', 'yes': True})[0] == 400)
    for x in ['', ' ', '.hidden', '..', '../web', 'a/b', 'a\\b', 'c:x', 'a' * 41, 'na\u00efve', 'a\nb', 'a*', 'nul', 'NUL.x', 'com1', '.ini', '-' * 41]:
        ok('no name for a profile: %r' % x[:12], a.ask('POST', 'profile', {'name': x, 'text': PROFILE})[0] == 400 and a.ask('POST', 'profile-save', {'name': x})[0] == 400 and a.ask('POST', 'profile-delete', {'name': x})[0] == 400
           and a.ask('GET', 'profile?name=' + quote(x))[0] == 400)
    for x in ['', 'hello', 'output=on\ndrive=9\nfrequency=1M\n', 'output=on\ndrive=8\nfrequency=1234567.8912345\n', PROFILE + '#' * 5000, PROFILE + 'x=\n']: s, j, r = a.ask('POST', 'profile', {'name': 'x', 'text': x}); ok('not a profile: %r' % x[:30], s == 400 and j['text'], (s, j))
    ok('without a text', a.ask('POST', 'profile', {'name': 'x'})[0] == 400 and a.ask('POST', 'profile', {'text': PROFILE})[0] == 400)
    (a.dir / 'data/profiles/broken.ini').write_text('output=on\nrubbish\n'); (a.dir / 'data/profiles/notes.txt').write_text('x'); (a.dir / 'data/profiles/folder.ini').mkdir(); (a.dir / 'data/profiles/huge.ini').write_text('#' * 9000)
    p = {x['name']: x for x in a.get('profiles')['profiles']}; ok('damaged files are listed as such, others are not', set(p) == {'broken', 'huge', 'now', 'roof east'} and p['broken']['frequency_hz'] is None and 'line 2' in p['broken']['text'] and p['huge']['output'] is None, p)
    ok('delete', all(a.post('profile-delete', {'name': x})['ok'] for x in ['broken', 'huge', 'NOW']) and a.ask('POST', 'profile-delete', {'name': 'now'})[0] == 404 and a.ask('GET', 'profile?name=now')[0] == 404)
    r = [a.post('profile', {'name': 'p%d' % i, 'text': PROFILE})['ok'] for i in range(51)]; ok('50 at most', r.count(True) == 49 and not r[-1], r.count(True))
    ok('replacing still goes', a.post('profile', {'name': 'p1', 'text': PROFILE, 'replace': True})['ok'])
    t0 = time.time(); a.get('profiles'); ok('the list of 50 is quick (%.2f s)' % (time.time() - t0), time.time() - t0 < 1)
    t = a.cmd('events').stdout; ok('profiles are in the event log', 'profile roof east saved: 24.576 MHz' in t or 'profile p1 saved' in t, t[-300:])

    # ---- antenna tests, several at once, survey ----
    survey = a.start('survey -t 60')
    jobs = [a.start('antenna -t 7 --name "%s"' % x) for x in ['Roof, west', 'Roof east \u00e9', 'Attic']]
    j = a.post('run', {'command': 'info'}); ok('a fifth has to wait', j['ok'] is False and '4 commands' in j['text'], j)
    ok('the page and other programs go on meanwhile', a.ask('GET', 'live')[0] == 200 and a.cmd('info').returncode == 0)
    r = [a.wait(x) for x in jobs]; ok('three tests at once are saved', all(x[1]['exit_code'] == 0 and 'Saved.' in x[0] for x in r), r)
    p = a.get('antenna')['tests']; ok('the list, best first', len(p) == 3 and [x['four'] for x in p] == sorted([x['four'] for x in p], reverse=True) and {x['number'] for x in p} == {1, 2, 3} and all(x['seconds'] >= 6 and x['four'] > 10 for x in p), p)
    ok('names with commas and accents', {'Roof, west', 'Roof east \u00e9'} <= {x['name'] for x in p}, p)
    t, j = a.run('antenna --list'); ok('antenna --list shows the service\'s', 'Attic' in t and t.count('dBHz') and j['exit_code'] == 0, t)
    x = next(x for x in p if x['name'] == 'Attic')
    j = a.post('antenna-delete', {'number': x['number'], 'utc': '2020-01-01T00:00:00Z'}); ok('not when the list has changed', j['ok'] is False and 'changed' in j['text'], j)
    j = a.post('antenna-delete', {'number': x['number'], 'utc': x['utc']}); ok('delete', j['ok'] and 'Attic' in j['text'] and len(a.get('antenna')['tests']) == 2, j)
    for b in [{}, {'number': 1}, {'number': 0, 'utc': 'x'}, {'number': 'x', 'utc': 'x'}, {'number': 1, 'utc': ''}]: ok('wrong: antenna-delete %s' % b, a.ask('POST', 'antenna-delete', b)[0] == 400)
    t, j = a.run('antenna --delete 1'); ok('and as a command', j['exit_code'] == 0 and len(a.get('antenna')['tests']) == 1, t)
    ok('a test that is not there', a.post('antenna-delete', {'number': 9, 'utc': 'x'})['ok'] is False)
    t, j = a.run('antenna -t 1 --name ""'); ok('an empty name', j['exit_code'] == 2, (t, j))
    ok('no survey yet', a.get('surveys') == {'surveys': []})
    t, j = a.wait(survey, 70); p = a.get('surveys')['surveys']
    ok('a survey is saved by the service', j['exit_code'] == 0 and len(p) == 1 and p[0]['seconds'] in (59, 60, 61) and p[0]['fixes'] >= 10 and '%.7f, %.7f' % (p[0]['latitude'], p[0]['longitude']) in t, (t, p))
    r = a.cmd('antenna', '-t', '6', '--name', 'client'); ok('a client\'s test is still written by the client', r.returncode == 0 and 'Saved.' in r.stdout and r.stdout.count('Saved.') == 1 and [x['name'] for x in a.get('antenna')['tests']].count('client') == 1, r.stdout + r.stderr)

    # ---- the delay, with a time server of our own, twice at once ----
    stop = threading.Event(); th = threading.Thread(target=ntp_server, args=(stop,)); th.start()
    m = [a.start('measure-delay -t 30 --server 127.0.0.1:18519') for _ in range(2)]; r = [a.wait(x, 45) for x in m]; stop.set(); th.join()
    ok('measure-delay, two at once', all(x[1]['exit_code'] == 0 and 'delay=' in x[0] for x in r), r)

    # ---- how many are kept ----
    ids = [a.start('presets') for _ in range(1)]
    for _ in range(14): a.wait(ids[-1]); ids.append(a.start('presets'))
    a.wait(ids[-1]); p = a.get('jobs')['jobs']
    ok('the last 12 stay, the newest first', len(p) == 12 and [x['id'] for x in p] == ids[-1:-13:-1] and a.ask('GET', 'job?id=%d' % ids[0])[0] == 404, [x['id'] for x in p])
    ok('with what they were', p[0]['command'] == 'presets' and p[0]['exit_code'] == 0 and p[0]['running'] is False and abs(p[0]['started_utc'] - time.time()) < 60 and p[0]['file'] is None, p[0])

    # ---- without a password nobody could stop them ----
    job = a.start('status -t 0'); ok('one that runs for ever', a.until(job, 'GPS')['running'])
    a.cmd('web-password', 'off'); time.sleep(19); a.cmd('web-password', text=PW + '\n' + PW + '\n'); time.sleep(5.5); a.login()
    j = a.get('job?id=%d' % job); ok('it ends when the web app was switched off', j['running'] is False, j)
    a.close()
    e = serve('ends', 18514, '-t', '12', '--history', 'off')
    j = [e.start(x) for x in ['status -t 0', 'log', 'survey', 'antenna']]; ok('four run when the service ends', all(x['running'] for x in e.get('jobs')['jobs']))
    t0 = time.time()
    try: r = e.p.wait(30)
    except subprocess.TimeoutExpired: r = None
    e.log.flush(); t = (e.dir / 'service.txt').read_text(errors='replace'); ok('it ends in good order all the same (%.1f s)' % (time.time() - t0), r == 0 and 'Service stopped' in t, (r, t))

    # ---- read-only ----
    b = serve('read', 18511, '--read-only', '--history', 'off')
    o = b.output()
    for c in ['set 1M', 'output off -y', 'drive 32', 'reg 0 1 --force', 'load x']:
        s, j, r = b.ask('POST', 'run', {'command': c, 'yes': True, 'file': PROFILE}); ok('read-only: ' + c, s == 200 and j['ok'] is False and j['text'].startswith('Read-only') and 'job' not in j, (s, j))
    ok('nothing changed', b.output() == o)
    t, j = b.run('blink on'); ok('what does not change it still runs', j['exit_code'] == 0 and b.run('info')[1]['exit_code'] == 0)
    t, j = b.run('report --period week'); ok('report without a history says so', j['exit_code'] == 1 and 'no history' in t, t)
    b.close()

    # ---- hidden position ----
    def old(d): (d / 'survey.csv').write_text('utc,seconds,fixes,latitude,longitude,altitude_m,height_ellipsoid_m,spread_east_m,spread_north_m,spread_vertical_m\n2026-12-01T00:00:00Z,86400,86000,51.4778000,-0.0014000,45.00,90.00,3.00,4.00,2.00\nrubbish\n'
                                                      '2026-12-02T00:00:00Z,86400,86000,51.4778000,-0.0014000,45.00,90.00,1.7e308,1.7e308,2.00\n2026-12-03T00:00:00Z,86400,86000,nan,-0.0014000,45.00,90.00,3.00,4.00,2.00\n')
    h = serve('hide', 18512, '--hide-position', '--history', 'off', before=old)
    ok('hidden: no surveys', h.get('surveys') == {'surveys': []})
    for c in ['status -t 3', 'log -t 3', 'survey -t 60']:
        t, j = h.run(c, 75); f = h.raw('GET', 'jobfile?id=%d' % j['id'])[1].decode() if j['file'] else ''
        ok('hidden: no position from ' + c, t and not COORD.search(t + f) and not re.search(r'5\d\.\d{5}', t + f), t + f)
    ok('hidden: a survey is not saved', (h.dir / 'data/survey.csv').read_text().count('\n') == 5)
    h.close()

    # ---- hidden and shown while commands run ----
    h = serve('turn', 18512, '--history', 'off')
    job, log = h.start('status -t 0'), h.start('log'); h.until(job, '3D'); time.sleep(3)
    ok('position: there while it is shown', COORD.search(h.get('job?id=%d' % job)['text']) and COORD.search(h.raw('GET', 'jobfile?id=%d' % log)[1].decode()))
    ok('position: hidden from now on', h.post('settings', {'hide_position': 'yes'})['ok']); time.sleep(3)
    j = h.get('job?id=%d&from=0' % job); ok('position: one sentence for the output from before', j['lost'] and 'hidden' in j['text'] and j['next'] > 0 and not COORD.search(j['text']), j)
    e = h.get('job?id=%d&from=%d' % (job, j['next'])); ok('position: and it goes on without it', 'GPS' in e['text'] and e['from'] == j['next'] and not e['lost'] and not COORD.search(e['text']), e)
    ok('position: the file from before cannot be had', h.ask('GET', 'jobfile?id=%d' % log)[0] == 404 and [x['file'] for x in h.get('jobs')['jobs']] == [None, None], h.get('jobs'))
    late, llog = h.start('status -t 0'), h.start('log'); h.until(late, '3D'); time.sleep(2)
    ok('position: a log begun now can', not COORD.search(h.raw('GET', 'jobfile?id=%d' % llog)[1].decode()) and h.raw('GET', 'jobfile?id=%d' % llog)[0] == 200)
    h.post('settings', {'hide_position': 'no'}); time.sleep(3); j = h.get('job?id=%d' % late); ok('position: shown again', COORD.search(j['text']) and not j['lost'], j)
    h.post('settings', {'hide_position': 'yes'}); time.sleep(1); j = h.get('job?id=%d' % late)
    ok('position: hidden again, also for what began hidden', not COORD.search(j['text']) and h.ask('GET', 'jobfile?id=%d' % llog)[0] == 404, j)
    h.close()

    # ---- much output, a small file, damaged lists ----
    def big(d):
        old(d)
        with open(d / 'events.csv', 'w', newline='') as f:
            f.write('utc,source,kind,text\n')
            for i in range(9000): f.write('2026-01-%02dT%02d:%02d:00Z,service,setting,number %d \u00e4\u20ac and a longer text so that it gets large\n' % (i // 1440 + 1, i // 60 % 24, i % 60, i))
            f.write('2026-02-01T00:00:00Z,service,setting,odd \x80\xff bytes\n')
        b = (d / 'events.csv').read_bytes(); (d / 'events.csv').write_bytes(b.replace('\x80\xff'.encode(), b'\x80\xff'))
        (d / 'antenna.csv').write_text('something,else\n1,2\n')
    def odd(d): (d / 'antenna.csv').write_text('utc,name,seconds,strongest_four_dbhz,satellites_used,satellites_received\n2026-12-01T00:00:00Z"x,"a ""b""",60,40.0,9.0,12.0\n2026-12-02T00:00:00Z,c,60,nan,9.0,12.0\n')
    q = serve('odd', 18513, '--history', 'off', before=odd)
    p = q.get('antenna'); ok('an odd time in the list is still JSON, and can be deleted', isinstance(p, dict) and len(p['tests']) == 1 and p['tests'][0]['name'] == 'a "b"' and q.post('antenna-delete', {'number': 1, 'utc': p['tests'][0]['utc']})['ok'], p)
    q.close()
    g = serve('big', 18513, '--history', 'off', before=big, GPSDO_SIM_WEB_FILE='1700')
    p = g.get('surveys')['surveys']; ok('a survey from before', len(p) == 1 and p[0]['spread_horizontal_m'] == 5 and p[0]['latitude'] == 51.4778, p)
    s, j, r = g.ask('GET', 'antenna'); ok('a damaged list says so', j.get('ok') is False and 'different columns' in j['text'], j)
    job = g.start('events -n 9001'); g.until(job, 'nothing', 3)
    for _ in range(50):
        if not g.get('jobs')['jobs'][0]['running']: break
        time.sleep(0.1)
    j = g.get('job?id=%d&from=0' % job); ok('the oldest output goes, and that is said', j['lost'] and j['from'] > 0 and len(j['text'].encode()) <= 32768, (j['from'], j['next']))
    at, t, k = j['next'], j['text'], 0
    while True:
        e = g.get('job?id=%d&from=%d' % (job, at)); k += 1
        if not e['text']: break
        ok('piece %d follows' % k, e['from'] == at and not e['lost'] and len(e['text'].encode()) <= 32768); t += e['text']; at = e['next']
    nums = [int(x) for x in re.findall(r'number (\d+) \u00e4\u20ac and a longer text so that it gets large', t)]
    ok('the end is whole, in characters too', nums[-1] == 8999 and nums == list(range(nums[0], 9000)) and 200000 < len(t.encode()) <= 262144 + 4 and '\ufffd' not in t and 'odd ?? bytes' in t, (nums[:2], nums[-1:], len(t.encode()), t[-100:]))
    t, j = g.run('log', 60); ok('a full file stops the command', j['exit_code'] == 0 and 'has reached the most' in t and j['file']['bytes'] <= 1700, (t, j))
    f = g.raw('GET', 'jobfile?id=%d' % j['id'])[1].decode(); ok('and it is whole', f.endswith('\n') and int(re.search(r'(\d+) row', t)[1]) == f.count('\n') - 1, (t, f))
    g.close()
finally:
    for s in services:
        if s.p.poll() is None: s.p.kill(); s.p.wait(10)
for s in services:
    t = (s.dir / 'service.txt').read_text(errors='replace'); ok('the output of the service %s is clean' % s.dir.name, 'Service ready' in t and PW not in t and 'has ended' not in t, t)
print('%d checks, %d failed\nRESULT: %s' % (n, bad, 'FAIL' if bad else 'PASS')); sys.exit(bad != 0)
