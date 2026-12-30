#!/usr/bin/env python3
"""area-d.py CLI.EXE CORE-TEST.EXE OUTDIR - the commands of area d on the simulator: antenna --name/--list/--delete, survey,
selftest and the web page, alone and through a service. The parts run side by side, each with a control channel, folders
and ports (21350 to 21359) of its own. Windows only (it ends programs with Ctrl+Break); run by area-d.sh."""
import json, os, signal, subprocess, sys, threading, time, urllib.request, urllib.error, re
sys.dont_write_bytecode = True
cli, core, out = (os.path.abspath(a) for a in sys.argv[1:4])
fails, lock = [], threading.Lock()
def ok(c, what, detail=''):
    if not c:
        with lock: fails.append(what); print('FAIL', what, '|', str(detail)[:1500])

class Part:
    def __init__(self, name, **env):
        self.dir = os.path.join(out, name)
        for d in ('tmp', 'data'): os.makedirs(os.path.join(self.dir, d), exist_ok=True)
        self.env = {k: v for k, v in os.environ.items() if not k.startswith('GPSDO')}
        self.env.update(GPSDO_SIM='1', GPSDO_SIM_CHANNEL='aread' + name, TMP=self.dir + '/tmp', TEMP=self.dir + '/tmp', GPSDO_DATA_DIR=self.dir + '/data', **env)
    def start(self, *a, exe=cli, **env):
        a = (['--sim'] if exe == cli else []) + list(a)
        return subprocess.Popen([exe] + a, cwd=self.dir, env={**self.env, **env}, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                stderr=subprocess.PIPE, creationflags=getattr(subprocess, 'CREATE_NEW_PROCESS_GROUP', 0))
    @staticmethod
    def end(p, stop=0):
        if stop: time.sleep(stop); p.send_signal(getattr(signal, 'CTRL_BREAK_EVENT', signal.SIGINT))
        o, e = p.communicate(timeout=100)
        return p.returncode, o.decode().replace('\r', ''), e.decode().replace('\r', '')
    def run(self, *a, stop=0, **k): return self.end(self.start(*a, **k), stop)
    def read(self, name, folder='data'):
        try: return open(os.path.join(self.dir, folder, name), encoding='utf-8', newline='').read()
        except FileNotFoundError: return None

def http(port, path='/', accept=None, method='GET'):
    r = urllib.request.Request('http://127.0.0.1:%d%s' % (port, path), method=method, headers={'Accept': accept} if accept else {})
    with urllib.request.urlopen(r, timeout=5) as a: return a.status, dict(a.headers), a.read().decode()

def antenna():
    p = Part('ant')
    r = p.run('antenna', '--list'); ok(r[0] == 0 and 'No antenna test' in r[1], 'empty list', r)
    r = p.run('antenna', '-t', '8'); ok(r[0] == 0 and p.read('antenna.csv') is None and 'Saved' not in r[1], 'antenna alone keeps nothing', r)
    r = p.run('antenna', '-t', '9', '--name', 'Fenster Süd, "oben"'); ok(r[0] == 0 and 'Saved.' in r[1], 'saved', r)
    r = p.run('antenna', '-t', '14', '--name', 'Roof'); ok(r[0] == 0, 'second', r)
    t = p.read('antenna.csv'); ok(t and t.count('\n') == 3 and '"Fenster Süd, ""oben"""' in t, 'antenna.csv', t)
    r = p.run('antenna', '--list'); l = r[1].split('\n')
    ok(r[0] == 0 and l[2].startswith('best     2') and 'newest' in l[2] and l[3].endswith('Fenster Süd, "oben"') and re.search(r' -\d+\.\d ', l[3]), 'list', r)
    r = p.run('antenna', '--delete', '3'); ok(r[0] == 1 and 'no test number 3' in r[2], 'delete a missing one', r)
    r = p.run('antenna', '--delete', '1'); ok(r[0] == 0 and 'Fenster' in r[1] and p.read('antenna.csv').count('\n') == 2, 'delete', r)
    for a in (['--name', ''], ['--name', 'x' * 41], ['--name'], ['--delete', '0'], ['--delete', 'x'], ['--list', '--delete', '1'], ['--list', '-t', '5'], ['--name', 'a', '--list']):
        r = p.run('antenna', *a); ok(r[0] == 2 and r[2].strip(), 'refused: %s' % a, r)
    r = p.run('status', '--name', 'x'); ok(r[0] == 2, 'other commands do not take --name', r)

def survey():
    p = Part('sur', GPSDO_SIM_PROGRESS='8')
    for a in ('59', '0', '-5'): r = p.run('survey', '-t', a); ok(r[0] == 2 and r[2].strip(), 'survey -t ' + a, r)
    r = p.run('survey', stop=3); ok(r[0] == 1 and 'Not enough' in r[1] and p.read('survey.csv') is None, 'ended before a fix', r)
    r = p.run('survey', stop=26)
    m = re.search(r'position page:\n  (-?\d+\.\d{7}), (-?\d+\.\d{7})\n', r[1], re.I)
    ok(r[0] == 0 and '2.0 days' in r[1] and m and abs(float(m[1]) - 51.4779) < 2e-5 and abs(float(m[2]) + 0.00147) < 2e-5, 'survey ended early', r)
    ok(len(re.findall(r'^  \d+ s: \d+ fixes', r[1], re.M)) == 3, 'progress lines', r)
    c = p.read('survey.csv'); ok(c and c.count('\n') == 2 and len(c.split('\n')[1].split(',')) == 10, 'survey.csv', c)

def survey_full():
    p = Part('full'); r = p.run('survey', '-t', '60')
    ok(r[0] == 0 and 'Result over 60 s' in r[1] and p.read('survey.csv'), 'survey -t 60', r)

def hidden():
    p = Part('hid', GPSDO_SIM_PROGRESS='20'); r = p.run('hide', exe=core)
    ok(r[0] == 0 and 'Horizontal spread' in r[1] and '51.4' not in r[1] and 'Latitude' not in r[1] and 'Altitude' not in r[1] and p.read('survey.csv') is None, 'hidden position', r)

def selftest():
    p = Part('self')
    good = p.start('selftest', '-t', '10', '-o', 'st.txt')
    lost = p.start('selftest', '-t', '10', GPSDO_SIM_FAULT='7,60')
    drop = p.start('selftest', '-t', '12', GPSDO_SIM_FAULT='7,2')
    dark = p.start('selftest', '-t', '9', GPSDO_SIM_MUTE='3', GPSDO_SIM_FAULT='0,0')
    r = p.end(good); ok(r[0] == 0 and 'Result: PASS' in r[1] and 'FAIL' not in r[1] and '51.4' not in r[1], 'self-test', r)
    f = p.read('st.txt', '.'); ok(f and f.startswith('LBE-Mini GPSDO Control self-test') and f.count('\nPASS') + f.count('\nSKIP') == 14, 'report', f)
    r = p.end(lost); ok(r[0] == 3 and 'FAIL  GPS signal' in r[1] and 'SKIP  PLL lock' in r[1] and 'FAIL  GPS fix' in r[1], 'no signal', r)
    r = p.end(drop); ok(r[0] == 0 and 'WARN  GPS signal' in r[1] and 'lost 1 time ' in r[1], 'a short loss', r)
    r = p.end(dark); ok(r[0] == 3 and 'missing: NAV-PVT, NAV-CLOCK, NAV-SAT' in r[1], 'no messages', r)
    p.run('output', 'off'); r = p.run('selftest', '-t', '5'); p.run('output', 'on')        # the simulator locks after 6 s
    ok(r[0] == 0 and 'SKIP  PLL lock             not locked: it cannot be judged while the output is off' in r[1], 'output off', r)
    r = p.run('selftest', '-t', '5'); ok(r[0] == 3 and 'FAIL  PLL lock' in r[1], 'not locked', r)
    open(p.dir + '/gone', 'w').close()
    r = p.run('selftest', GPSDO_SIM_UNPLUGGED=p.dir + '/gone'); ok(r[0] == 3 and 'FAIL  Device found' in r[1] and r[1].count('SKIP') == 11 and 'PASS  Data folder' in r[1], 'no device', r)
    open(p.dir + '/other.txt', 'w').write('mine')
    r = p.run('selftest', '-o', 'other.txt'); ok(r[0] == 2 and p.read('other.txt', '.') == 'mine', 'does not write over another file', r)
    r = p.run('selftest', '-t', '4'); ok(r[0] == 2, 'selftest -t 4', r)
    r = p.run('selftest', '-t', '5', GPSDO_DATA_DIR=p.dir + '/other.txt/x'); ok(r[0] == 3 and 'FAIL  Data folder' in r[1], 'folder that cannot be written', r)

def service():
    s, p = Part('svc'), Part('svcc')
    p.env['GPSDO_SIM_CHANNEL'] = s.env['GPSDO_SIM_CHANNEL']        # its client, with folders of its own
    v = s.start('serve', '--http', '21350', GPSDO_SIM_FAULT='13,5')
    time.sleep(7)
    a, t, u = p.start('antenna', '-t', '8', '--name', 'Through it'), p.start('selftest', '-t', '5', '-o', 'st.txt'), p.start('survey')
    r = p.end(t); ok(r[0] == 0 and "PASS  Service's folder" in r[1] and (p.read('st.txt', '.') or '').startswith('LBE-Mini') and r[1].count('PASS') > 12, 'self-test through the service', r)
    r = p.end(a); ok(r[0] == 0 and 'Saved.' in r[1] and 'Through it' in (p.read('antenna.csv') or ''), 'antenna through the service', r)
    r = p.end(u, 12); ok(r[0] == 0 and 'Result over' in r[1] and p.read('survey.csv'), 'survey through the service, ended early', r)
    ok(not os.path.exists(s.dir + '/data/antenna.csv') and not os.path.exists(s.dir + '/data/survey.csv'), 'the files are the client\'s')
    time.sleep(1); d = json.loads(http(21350, '/status')[2])
    ok(len(d['satellites']) == 12 and d['satellites'][0] == {'system': 'G', 'id': 2, 'cno': 44, 'used': True}, 'satellites', d)
    l = d['last_alerts']; ok(len(l) == 5 and l[-1]['raised'] and not l[0]['raised'] and 'ALERT' in l[-1]['text'], 'last alerts', l)
    ok('51.4' not in json.dumps(d), 'no position')
    s.end(v, 0.1)

def web():
    p = Part('web'); v = p.start('serve', '21351', '12', exe=core); time.sleep(1)
    s, h, b = http(21351, '/status'); d = json.loads(b)
    ok(len(d['satellites']) == 64 and len(d['last_alerts']) == 5 and d['last_alerts'][0]['text'][0] == '5', '64 satellites', b)
    print('largest /status over the network:', len(b), 'bytes')
    for a in (None, '*/*', 'text/plain'):
        s, h, b = http(21351, '/', a); ok(h['Content-Type'] == 'text/plain' and b.startswith('LBE-Mini GPSDO Control') and b.count('\n') == 4, 'plain text for %s' % a, b)
    s, h, b = http(21351, '/', 'text/html,application/xhtml+xml,*/*;q=0.8')
    ok(h['Content-Type'].startswith('text/html') and "default-src 'none'" in h['Content-Security-Policy'] and h['X-Content-Type-Options'] == 'nosniff' and h['Cache-Control'] == 'no-store', 'page headers', h)
    ok(b.startswith('<!DOCTYPE html>') and b.endswith('</html>\n') and len(b.encode()) == int(h['Content-Length']), 'the whole page', b[-100:])
    ok(not re.search(r'https?://|<form|<input|method:|cookie|\blat|longitude', b.replace('/status', '')), 'nothing from elsewhere, no form, no position')
    s, h, c = http(21351, '/', 'text/html', 'HEAD'); ok(c == '' and int(h['Content-Length']) == len(b.encode()), 'HEAD', h)
    try: http(21351, '/x', 'text/html'); ok(0, '404')
    except urllib.error.HTTPError as e: ok(e.code == 404, '404', e.code)
    p.end(v)


def guard(f):
    try: f()
    except Exception as e: ok(0, f.__name__ + ': ' + repr(e))
ts = [threading.Thread(target=guard, args=(f,)) for f in (antenna, survey, survey_full, hidden, selftest, service, web)]
for t in ts: t.start()
for t in ts: t.join()
print('FAIL: %d' % len(fails) if fails else 'PASS commands')
sys.exit(1 if fails else 0)
