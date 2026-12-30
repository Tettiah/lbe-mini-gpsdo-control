#!/usr/bin/env python3
"""device-test.py CLI WORKDIR - several devices on one computer: the choice in the web app, and what must not cross over from one to
the other. Simulator only (GPSDO_SIM_DEVICES=2), 127.0.0.1 only, ports 18540 to 18542. WORKDIR must be new."""
import http.client, json, os, pathlib, socket, subprocess, sys, time
cli, work = os.path.abspath(sys.argv[1]), pathlib.Path(sys.argv[2]).resolve()
work.mkdir(parents=True)
data, hist, gone = work / 'data', work / 'hist', work / 'gone.txt'
data.mkdir(); (data / 'profiles').mkdir()
env = dict(os.environ, GPSDO_SIM='1', GPSDO_SIM_CHANNEL='dev%d' % os.getpid(), GPSDO_SIM_DEVICES='2', GPSDO_SIM_UNPLUGGED=str(gone),
           GPSDO_DATA_DIR=str(data), TMP=str(work), TEMP=str(work), TMPDIR=str(work))
PORT, NMEA, HTTP = 18540, 18541, 18542
PW, bad, n, me, svc = 'test-password', 0, 0, None, None
log = open(work / 'service.log', 'w')
def ok(what, right, more=''):
    global bad, n
    n += 1
    if not right: bad += 1
    print(('ok    ' if right else 'FAIL  ') + what + (' [%s]' % (more,) if not right else ''), flush=True)
def cmd(*a, text=''): return subprocess.run([cli, *a], env=env, input=text, capture_output=True, text=True, timeout=60)
def ask(method, what, body=None, head=None, cookie=None):
    h = dict(head or {})
    if cookie: h['Cookie'] = cookie
    if body is not None: h['Content-Type'] = 'application/json'
    c = http.client.HTTPConnection('127.0.0.1', PORT, timeout=20)
    c.request(method, '/api/v1/' + what, body if body is None or isinstance(body, str) else json.dumps(body), h)
    r = c.getresponse(); t = r.read().decode(); c.close()
    try: return r.status, json.loads(t), r
    except ValueError: return r.status, t, r
def get(what): return ask('GET', what, cookie=me)[1]
def post(what, body, **head): return ask('POST', what, body, {k.replace('_', '-'): v for k, v in head.items()}, me)[:2]
def until(f, secs=20):
    end = time.time() + secs
    while time.time() < end:
        try:
            r = f()
            if r: return r
        except (OSError, http.client.HTTPException, KeyError, TypeError): pass
        time.sleep(.2)
    return None
def now():
    s, j, r = ask('GET', 'live', cookie=me)
    return j['status']['device']['serial'] if s == 200 else s
def to(serial): s, j = post('device', {'serial': serial}); return s, j, bool(until(lambda: now() == serial))
def events(): return ' | '.join(e['text'] for e in get('events')['events'])
def start(conf='', *a):
    global svc, me
    (work / 'service.conf').write_text('web=%d\nhttp=off\nnmea=off\nhistory=%s\n' % (PORT, str(hist)) + conf)
    svc = subprocess.Popen([cli, 'serve', '--config', str(work / 'service.conf'), *a], env=env, stdout=log, stderr=log)
    me = until(lambda: ask('POST', 'login', {'password': PW})[2].getheader('Set-Cookie').split(';')[0])
def stop(): svc.kill(); svc.wait(20); time.sleep(.5)
def sim(unit): p = work / ('lbe-mini-gpsdo-control-sim%s.dat' % (unit if unit > 1 else '')); return p.read_bytes() if p.exists() else b''
def plan(): return get('live')['plan']
def freq(): return get('live')['status']['output']['frequency_hz']
def first(port):
    s = socket.create_connection(('127.0.0.1', port), 3); s.settimeout(8)
    try: return s.recv(200)
    finally: s.close()

cmd('web-password', text=PW + '\n' + PW + '\n')
try:
    # ---- the list, and the first choice
    start('nmea=%d\n' % NMEA)
    ok('the service starts with two devices and none named', me is not None)
    d = get('devices')
    ok('both are listed, the first is in use', [(q['serial'], q['current']) for q in d['devices']] == [('SIM0001', True), ('SIM0002', False)], d)
    ok('with product and firmware', all(q['product'].startswith('mini GPS') and q['firmware'] == '1.17' for q in d['devices']), d)
    ok('the choice is open', d['changeable'] and d['why'] == '' and d['missing'] == '' and d['error'] == '', d)
    ok('without a login there is no list', ask('GET', 'devices')[0] == 401)
    ok('and no choice', ask('POST', 'device', {'serial': 'SIM0002'})[0] == 401)
    for body, why in (({}, 'no serial'), ({'serial': ''}, 'an empty one'), ({'serial': 'SIM0009'}, 'an unknown one'), ({'serial': 5}, 'a number'), ('nonsense', 'no JSON')):
        ok('refused: ' + why, post('device', body)[0] == 400)
    ok('GET device is not there', ask('GET', 'device', cookie=me)[0] == 404)
    ok('the one in use: nothing happens', post('device', {'serial': 'SIM0001'})[0] == 200 and now() == 'SIM0001')
    # ---- over to the other
    ok('a frequency for the first', post('frequency', {'frequency': '5M'}, X_LBE_Device='SIM0001')[0] == 200)
    one = until(lambda: abs(freq() - 5e6) < 1 and sim(1)); time.sleep(1); one = sim(1)
    until(lambda: get('live')['status']['gps']['best_cno_dbhz']); time.sleep(4)
    best1 = get('live')['status']['gps']['best_cno_dbhz']
    t = time.time(); s, j, right = to('SIM0002'); took = time.time() - t
    ok('over to SIM0002, with the same login', s == 200 and right, (s, j))
    ok('in less than 8 s', took < 8, took); print('      (%.1f s)' % took)
    ok('it has its own frequency', until(lambda: abs(freq() - 1e7) < 1), freq())
    ok('nothing was written to either', sim(1) == one and sim(2) == b'', (sim(1) == one, len(sim(2))))
    ok('the list follows', [q['current'] for q in get('devices')['devices']] == [False, True])
    ok('the event log says so', 'changed over to the device SIM0002' in events(), events())
    ok('the choice is saved', 'device=SIM0002' in (data / 'web-device.conf').read_text())
    until(lambda: get('live')['status']['gps']['best_cno_dbhz']); time.sleep(4)
    best2 = get('live')['status']['gps']['best_cno_dbhz']
    ok('the signal is the other one\'s', best2 == best1 - 5, (best1, best2))
    rows = get('history?seconds=60')['rows']
    ok('the history began anew', len(rows) < 25, len(rows))
    ok('fixes too', len(get('fixes').get('fixes', [])) < 25, len(get('fixes').get('fixes', [])))
    ok('the NMEA server serves it', first(NMEA)[:1] == b'$')
    # ---- what was meant for the one must not reach the other
    s, j = post('frequency', {'frequency': '7M'}, X_LBE_Device='SIM0001')
    ok('a change meant for SIM0001 is refused now', s == 409 and abs(freq() - 1e7) < 1, (s, j))
    ok('and one for SIM0002 is not', post('output', {'on': False}, X_LBE_Device='SIM0002')[0] == 200, '')
    ok('without the header it is as before', post('output', {'on': True})[0] == 200)
    ok('SIM0001 is as it was', sim(1) == one)
    # ---- history folders
    ok('the first device keeps the folder', until(lambda: (hist / 'history-device.txt').read_text().strip() == 'SIM0001'))
    ok('the second has its own', until(lambda: (hist / 'device-SIM0002').is_dir()))
    s, j, right = to('SIM0001')
    ok('and back', s == 200 and right)
    ok('with the frequency of before', until(lambda: abs(freq() - 5e6) < 1))
    ok('and its history', len(get('history?seconds=300')['rows']) >= 5 and (hist / 'history.bin').exists(), len(get('history?seconds=300')['rows']))
    ok('its file is in the other folder too', (hist / 'device-SIM0002' / 'history.bin').exists())
    for i in range(6): s, j, right = to('SIM000%d' % (2 - i % 2)); ok('to and fro %d' % (i + 1), s == 200 and right, (s, j))
    # ---- settings survive, a change of settings and of the device together
    ok('settings: the status server on', post('settings', {'http': str(HTTP)})[0] == 200)
    ok('it answers', until(lambda: socket.create_connection(('127.0.0.1', HTTP), 1)))
    s, j, right = to('SIM0002')
    ok('it is on after a change of device too', right and until(lambda: socket.create_connection(('127.0.0.1', HTTP), 1)))
    # ---- after a restart
    stop(); start('nmea=%d\n' % NMEA)
    ok('the choice holds after a restart', now() == 'SIM0002')
    # ---- the chosen one is missing
    stop(); gone.write_text('SIM0002'); start()
    ok('missing: the other one is used', now() == 'SIM0001')
    ok('and the list says which one is missing', get('devices')['missing'] == 'SIM0002', get('devices'))
    gone.unlink()
    ok('it comes back: over to it by itself', until(lambda: now() == 'SIM0002', 25))
    ok('nothing is missing then', get('devices')['missing'] == '')
    ok('nothing was written meanwhile', sim(1) == one)
    # ---- one that goes away while it is chosen
    get('devices'); s, j, right = to('SIM0001'); get('devices'); gone.write_text('SIM0002')
    s, j = post('device', {'serial': 'SIM0002'}); time.sleep(6)
    ok('one that has just been unplugged: back to the old one', until(lambda: now() == 'SIM0001') and (s == 400 or get('devices')['error']), (s, get('devices')))
    gone.unlink(); time.sleep(2.2)
    # ---- automatic profiles
    (data / 'profiles/seven.ini').write_text('# test\noutput=on\ndrive=8\nfrequency=7000000\n')
    stop(); (data / 'web-device.conf').unlink(); two = sim(2)
    start('auto_connect=seven\n'); time.sleep(4)
    ok('several devices, no serial for the profile: not loaded', 'no serial number is given' in json.dumps(get('servers')) or 'no serial number is given' in events(), events())
    s, j, right = to('SIM0002'); time.sleep(3)
    ok('nor into the other', right and sim(2) == two)
    stop(); start('auto_connect=seven\nauto_connect_serial=SIM0002\n')
    ok('named: loaded at the start', now() == 'SIM0002' and until(lambda: abs(freq() - 7e6) < 1), freq())
    post('frequency', {'frequency': '3M'}); until(lambda: abs(freq() - 3e6) < 1)
    ok('a change of device in the web app loads none', to('SIM0001')[2] and to('SIM0002')[2] and not until(lambda: abs(freq() - 7e6) < 1, 5) and abs(freq() - 3e6) < 1, freq())
    # ---- where there is no choice
    stop(); start('serial=SIM0001\n')
    d = get('devices')
    ok('serial= in the configuration wins', now() == 'SIM0001' and not d['changeable'] and 'serial=' in d['why'], d)
    ok('and the choice is refused', post('device', {'serial': 'SIM0002'})[0] == 403 and now() == 'SIM0001')
    stop(); start('web_settings=no\n')
    ok('web_settings=no: no choice', not get('devices')['changeable'] and post('device', {'serial': 'SIM0001'})[0] == 403, get('devices'))
    stop(); start('readonly=yes\n')
    ok('read-only: no choice', post('device', {'serial': 'SIM0001'})[0] == 403)
    stop(); (data / 'web-device.conf').write_text('device=' + 'x' * 5000 + '\n'); start()
    ok('a broken choice does not stop the service', now() == 'SIM0001', now())
finally:
    try: stop()
    except Exception: pass
t = (work / 'service.log').read_text(errors='replace')
ok('nothing went wrong in the log', not any(q in t for q in ('Read error', 'has ended', 'cannot be opened', 'ERROR: ')), t[-900:])
print('%d checks, %d bad' % (n, bad)); sys.exit(bool(bad))
