#!/usr/bin/env python3
"""web-data-test.py CLI WORKDIR [--apps REF] - the web app's statistics, sky map, fixes, exports, clock and diagnostics. Simulator only,
127.0.0.1 only, ports 18550 to 18552. WORKDIR must be new. --apps: the program of web-data-ref.c, whose figures (the apps' own code)
must be the same."""
import http.client, json, math, os, pathlib, random, re, struct, subprocess, sys, threading, time
cli, work = os.path.abspath(sys.argv[1]), pathlib.Path(sys.argv[2]).resolve()
ref = os.path.abspath(sys.argv[sys.argv.index('--apps') + 1]) if '--apps' in sys.argv else None
work.mkdir(parents=True); hist = work / 'hist'; hist.mkdir(); posix = os.name != 'nt' or 'posix' in cli
env = dict(os.environ, GPSDO_SIM='1', GPSDO_SIM_CHANNEL='data%d' % os.getpid(), GPSDO_DATA_DIR=str(work / 'data'), GPSDO_SIM_ORBIT='60', TMP=str(work), TEMP=str(work), TMPDIR=str(work))
PORT, PW, bad, n, me = 18550, 'test-password', 0, 0, None
def ok(what, right, more=''):
    global bad, n
    n += 1; bad += not right
    print(('ok    ' if right else 'FAIL  ') + what + (' [%s]' % str(more)[:700] if not right else ''), flush=True)
def ask(method, path, body=None, cookie=True, head=None):
    h = dict(head or {})
    if cookie and me: h['Cookie'] = me
    if body is not None and 'Content-Type' not in h: h['Content-Type'] = 'application/json'
    c = http.client.HTTPConnection('127.0.0.1', PORT, timeout=30)
    c.request(method, '/api/v1/' + path, body if body is None or isinstance(body, str) else json.dumps(body), h)
    r = c.getresponse(); t = r.read().decode(); c.close()
    try: j = json.loads(t)
    except ValueError: j = t
    return r.status, j, r
def get(path): return ask('GET', path)[1]
def start(*a, **more):
    global me
    me = None
    p = subprocess.Popen([cli, *a[:a.index('serve')], 'serve', '--web', str(PORT), *a[a.index('serve') + 1:]], env=dict(env, **more), stdout=log, stderr=log)
    for _ in range(150):
        try: s, j, r = ask('POST', 'login', {'password': PW}, cookie=False); break
        except OSError: time.sleep(.1)
    else: raise SystemExit('the web app does not open')
    me = r.getheader('Set-Cookie').split(';')[0]
    return p
def wait(what, secs=30):
    end = time.time() + secs
    while time.time() < end:
        r = what()
        if r: return r
        time.sleep(.5)
    return what()
def near(a, b): return a == b or (a is not None and b is not None and math.isclose(a, b, rel_tol=1e-6, abs_tol=1e-12))

# A history with everything in it: losses, start-up, gaps, older samples without counts. Its newest second lies 55 s ahead, so
# nothing is added to it for that long and the figures stand still.
rnd = random.Random(7)
def sample(utc, step):
    lost = rnd.random() < .02; unl = rnd.random() < .03; known = rnd.random() < .9; begin = rnd.random() < .3
    g = rnd.randint(1, step) if lost else 0; p = rnd.randint(1, step) if unl else 0
    startup = (1 if lost and begin else 4 if lost else 0) | (2 if unl and begin else 8 if unl else 0)
    edge = 0x80 | (1 if startup & 4 and rnd.random() < .5 else 0) | (2 if startup & 4 and rnd.random() < .5 else 0) | (4 if startup & 8 and rnd.random() < .5 else 0) | (8 if startup & 8 and rnd.random() < .5 else 0)
    drift = rnd.gauss(-3, 20); cno = [rnd.uniform(20, 45) if rnd.random() < .6 else 0 for _ in range(7)]
    return dict(utc=utc, n=rnd.randint(1, step), gps=g, pll=p, hold=g // 2, drift=struct.unpack('<f', struct.pack('<f', drift))[0], have=rnd.random() < .97 or None,
                raw=(startup, edge if known else 0, (1 if startup & 4 else 0) if known else 0, (1 if startup & 8 else 0) if known else 0, rnd.uniform(30, 48), rnd.uniform(25, 40), rnd.uniform(4, 11), rnd.uniform(8, 14), cno))
def packed(s):
    st, edge, gl, pl, best, avg, used, seen, cno = s['raw']
    return struct.pack('<5I4B5f7ff2H2d', s['utc'], s['n'], s['gps'], s['pll'], s['hold'], 1 if s['have'] else 0, 1, st, edge, best, avg, s['drift'], used, seen, *cno, 46.0, gl, pl, 51.4779, -.00147)
now = int(time.time()); tiers = []
for step, cap in ((1, 3600), (10, 8640), (300, 8640), (3600, 43830)):
    last = (now + 55) // step * step if step == 1 else now // step * step - step
    tiers.append((step, [sample(last - step * (cap - 1 - i), step) for i in range(cap) if step == 1 or i % 1000 < 990]))
out = b'LBEHIST1' + struct.pack('<3I', 96, 248, 4)
for step, a in tiers: out += struct.pack('<3I', step, len(a), 0) + bytes(248) + b''.join(packed(s) for s in a)
(hist / 'history.bin').write_bytes(out)

fake = work / 'chrony'; fake.mkdir()
(fake / 'tracking.txt').write_text('47505300,GPS,1,1766440000.123456789,0.000012345,-0.000000500,0.000010000,-12.345,0.001,0.050,0.000000001,0.000500000,16.0,Normal\n')
(fake / 'sources.txt').write_text('^,*,192.0.2.1,2,6,377,33,-0.000200000,-0.000210000,0.012000000\n#,*,GPS,0,4,377,7,0.053210000,0.053210000,0.001000000\n')
(fake / 'sourcestats.txt').write_text('GPS,16,8,240,-0.012,0.123,0.000001000,0.000900000\n')
(fake / 'clients.txt').write_text('192.0.2.77,1234,2,6,127,17,0,0,127,127,4294967295\n')
if posix:
    d = subprocess.run(['C:/msys64/usr/bin/cygpath.exe', '-u', str(fake)], capture_output=True, text=True).stdout.strip() if os.name == 'nt' else str(fake)
    (fake / 'chronyc').write_text('#!/bin/sh\nPATH=/usr/bin:/bin\nsleep 1\ncat "%s/$3.txt"\n' % d, newline='\n'); (fake / 'chronyc').chmod(0o755); chronyc = d + '/chronyc'
else:
    (fake / 'chronyc.cmd').write_text('@ping -n 2 127.0.0.1 >nul\n@type "%~dp0%3.txt"\n'); chronyc = str(fake / 'chronyc.cmd')
env.update(GPSDO_CHRONYC=chronyc, GPSDO_SIM_LEAP='400000')
GETS = ['stability', 'skymap', 'fixes', 'history.csv', 'events.csv', 'eventlist', 'clock', 'diagnostics']; POSTS = ['skymap-clear', 'fixes-clear', 'history-clear']
log = open(work / 'service.txt', 'w'); p = None
try:
    r = subprocess.run([cli, 'web-password'], env=env, input=PW + '\n' + PW + '\n', capture_output=True, text=True, timeout=60); ok('a password is set', r.returncode == 0, r.stdout + r.stderr)
    p = start('serve', '--history', str(hist), '--nmea', '18551', '--http', '18552', '-t', '75'); t0 = time.time()

    # ---- the history's figures ----
    def same_as_apps(secs, pos):
        for _ in range(4):                             # a second later the edge of a period may have passed a sample
            j, csv = get('stability?seconds=%d' % secs), ask('GET', 'history.csv?seconds=%d&position=%d' % (secs, pos))[1]
            r = json.loads(subprocess.run([ref, str(hist), str(secs), str(work / 'ref.csv'), str(pos)], capture_output=True, text=True, timeout=60).stdout)
            mine = [[q['name'], q['rows'], q['recorded_s'], q['gps_pct'], q['pll_pct'], q['losses'], q['unlocks'], q['longest_loss_s'], q['holdover_s'], q['largest_drift_ns_s']] for q in j['periods']]
            a = all(near(x, y) for m, t in zip(mine, r['periods']) for x, y in zip(m[1:], t[1:])) and [m[0] for m in mine] == [t[0] for t in r['periods']]
            b = len(j['allan']['points']) == len(r['allan']) > 2 and all(near(x, y) for m, t in zip(j['allan']['points'], r['allan']) for x, y in zip(m, t))
            c = csv == (work / 'ref.csv').read_text()
            if a and b and c: break
        ok('the figures of the apps: reliability, %d s' % secs, a, (mine, r['periods'])); ok('Allan deviation', b, (j['allan'], r['allan'])); ok('CSV, position %d' % pos, c, csv[:400])
    if ref:
        for secs, pos in ((900, 1), (3600, 0), (21600, 1), (604800, 0), (157680000, 1)): same_as_apps(secs, pos)
    wait(lambda: get('stability')['periods'][4]['rows'])
    s, j, r = ask('GET', 'stability?seconds=86400')
    ok('stability: five periods', s == 200 and [q['name'] for q in j['periods']] == ['24 hours', '7 days', '30 days', '1 year', '5 years'], j)
    five = [x for x in tiers[3][1] if x['utc'] >= time.time() - 157680000]; q = j['periods'][4]; total = sum(x['n'] for x in five)
    ok('5 years add up', abs(q['recorded_s'] - total) <= 3600 and abs(q['gps_pct'] - 100 * (total - sum(x['gps'] for x in five)) / total) < .02 and q['losses'] > 100 and q['unlocks'] > 100 and q['longest_loss_s'] > 0, q)
    h = j['histogram']; day = [(x['n'], x['drift']) for x in tiers[1][1] if x['have']]; w = sum(a for a, _ in day); m = sum(a * b for a, b in day) / w
    ok('histogram', abs(sum(h['counts']) - h['n']) < 1 and abs(h['n'] - w) < 60 and abs(h['mean'] - m) < .1 and 19 < h['deviation'] < 21 and 12 <= len(h['counts']) <= 26
       and h['from'] <= h['lowest'] < h['from'] + h['step'] and h['from'] + (len(h['counts']) - 1) * h['step'] <= h['highest'] <= h['from'] + len(h['counts']) * h['step'], (h, w, m))
    ok('Allan deviation falls as white noise does', j['allan']['tau0_s'] == 10 and j['allan']['points'][0][0] == 10 and 1.5e-8 < j['allan']['points'][0][1] < 2.5e-8 and j['allan']['points'][4][1] < j['allan']['points'][0][1] / 3, j['allan'])
    ok('without seconds: the last hour', get('stability')['seconds'] == 3600)
    for u in ('stability?seconds=', 'history.csv?seconds='):
        for v in ('59', '-1', '', 'x', '3600x', '158000001', '9' * 40): ok('refused: %s%s' % (u, v[:12]), ask('GET', u + v)[0] == 400)
    for u in ('history.csv?position=2', 'history.csv?position=', 'clock?chrony=yes', 'eventlist?n=0', 'eventlist?n=501', 'eventlist?n=x', 'eventlist?n='): ok('refused: ' + u, ask('GET', u)[0] == 400)
    s, t, r = ask('GET', 'history.csv?seconds=86400'); rows = t.splitlines()
    ok('history.csv is a file', s == 200 and r.getheader('Content-Type').startswith('text/csv') and re.fullmatch(r'attachment; filename="lbe-mini-gpsdo-control-history-24h-\d{8}\.csv"', r.getheader('Content-Disposition')), r.getheaders())
    ok('no position unless asked for', rows[0].endswith('clock_drift_ns_s') and '51.47' not in t and len(rows) > 8000 and all(x.count(',') == 16 for x in rows), rows[:2])
    t = get('history.csv?position=1&seconds=86400').splitlines(); ok('with it: three more columns', t[0].endswith(',latitude,longitude,altitude_m') and t[5].endswith(',51.4779000,-0.0014700,46.0'), t[:6])
    took = time.time(); t = get('history.csv?seconds=157680000&position=1'); took = time.time() - took; ok('five years: %d lines, %.1f MB in %.2f s' % (t.count('\n'), len(t) / 1e6, took), t.count('\n') > 43000 and took < 5)
    ok('HEAD has the length and no body', ask('HEAD', 'history.csv')[2].getheader('Content-Length') not in (None, '0') and ask('HEAD', 'skymap')[1] == '')
    j = get('history?seconds=86400'); ok('history: the signal of each network', j['columns'][13:] == ['cno_gps', 'cno_glonass', 'cno_galileo', 'cno_beidou', 'cno_sbas', 'cno_qzss', 'cno_other'] and all(len(x) == 20 for x in j['rows'])
        and any(x[13] for x in j['rows']) and j['columns'][12] == 'longitude' and any(x[12] for x in j['rows']), str(j)[:600])

    # ---- the sky and the fixes ----
    j = wait(lambda: (lambda j: j if len(j['trails']) >= 8 and any(len(t['points']) > 5 for t in j['trails']) else 0)(get('skymap')), 40)
    ok('trails', j and all(re.fullmatch('[GREBSJ?]', t['system']) and t['points'][0][3] == 1 and all(len(q) == 4 and 0 <= q[0] <= 360 and 0 <= q[1] <= 90 for q in t['points']) for t in j['trails']), j)
    ok('no gap in the middle', all(q[3] == 0 for t in j['trails'] for q in t['points'][1:]), j['trails'])
    mean = j['cells']['mean']; ok('cells', (j['cells']['az_step'], j['cells']['el_step'], len(mean), {len(a) for a in mean}) == (10, 5, 36, {18}) and sum(v is not None for a in mean for v in a) > 8 and all(v is None or 0 <= v < 60 for a in mean for v in a), mean)
    ok('skyline', len(j['skyline']) == 36 and all(v == -1 or 0 <= v <= 90 and v % 5 == 0 for v in j['skyline']) and j['directions'] == sum(v >= 0 for v in j['skyline']) and (j['open_pct'] is None) == (j['directions'] < 18), j['skyline'])
    f = wait(lambda: (lambda f: f if len(f) > 5 else 0)(get('fixes')['fixes'])); ok('fixes, one a second', all(abs(q[1] - 51.4779) < .001 and abs(q[2] + .00147) < .001 and 20 < q[3] < 80 for q in f) and 0 <= f[-1][0] - f[0][0] <= len(f) + 3 and abs(f[-1][0] - time.time()) < 5, f)
    s, j, r = ask('POST', 'fixes-clear', {}); ok('fixes-clear', s == 200 and j['ok'] and len(get('fixes')['fixes']) < 3, j)

    # ---- the clock ----
    j = wait(lambda: (lambda j: j if j['offset_ms'] is not None else 0)(get('clock')), 30)
    ok('this computer against GPS time', j and abs(j['offset_ms']) < 200 and 0 <= j['spread_ms'] < 1000 and j['correction_ms'] == 0 and j['chrony'] is None, j)
    ok('a leap second is announced', re.fullmatch(r'One second is added in 4\.\d days, at the end of a UTC day\.', j['leap']), j)
    t1 = time.time(); first = get('clock?chrony=1'); took = time.time() - t1; ok('chrony is asked in the background (%.2f s)' % took, first['chrony'] is None and took < .5, first)
    c = wait(lambda: get('clock?chrony=1')['chrony'], 40); ok('its answer', c and c['running'] == 1 and c['ref'] == 'GPS' and c['stratum'] == 1 and c['mini'] == '*' and near(c['mini_offset_ms'], 53.21) and 'chrony uses this device' in c['text'] and
        c['client'] == [{'name': '192.0.2.77', 'requests': 1234, 'dropped': 2, 'last_s': 17}], c)

    # ---- events and diagnostics ----
    d = get('diagnostics')['text']
    for w in ('LBE-Mini GPSDO Control ', 'Simulated device: yes', 'Connected: SIM0001', 'Servers: NMEA on, NTP off, status on, UBX off\n', 'Alert actions: Event Log off, command none, webhook none\n', 'kept on this computer\n', 'Recent alerts:'): ok('diagnostics: ' + w.strip(), w in d, d)
    ok('and no position', '51.47' not in d and PW not in d, d)
    j = get('eventlist'); ok('eventlist, newest first', j['readable'] and len(j['events']) >= 3 and j['events'][0]['utc'] >= j['events'][-1]['utc'] and set(j['events'][0]) == {'utc', 'source', 'kind', 'alert', 'text'}, j)
    ok('one event', len(get('eventlist?n=1')['events']) == 1)
    with open(work / 'data/events.csv', 'a', newline='') as f:
        for i in range(700): f.write('2026-01-02T03:04:05Z,test,note,"a ""quoted"" text, number %d"\n' % i)
    e, j = get('events'), get('eventlist?n=500'); ok('200 in events, 500 in eventlist', len(e['events']) == 200 and len(j['events']) == 500 and j['events'][0]['text'] == 'a "quoted" text, number 699', (len(e['events']), len(j['events']), j['events'][0]))
    s, t, r = ask('GET', 'events.csv'); ok('events.csv: the whole log', s == 200 and r.getheader('Content-Disposition') == 'attachment; filename="lbe-mini-gpsdo-control-events.csv"' and t == (work / 'data/events.csv').read_text(), t[:300])

    # ---- who may ask ----
    for u in GETS: ok('without a login: ' + u, ask('GET', u, cookie=False)[0] == 401)
    for u in POSTS:
        ok('without a login: ' + u, ask('POST', u, {'sure': True}, cookie=False)[0] == 401)
        ok('a form cannot: ' + u, ask('POST', u, 'sure=true', head={'Content-Type': 'application/x-www-form-urlencoded'})[0] == 415 and ask('POST', u, {'sure': True}, head={'Origin': 'http://evil.example'})[0] == 403)
    ok('GET changes nothing, POST reads nothing', [ask('GET', u)[0] for u in POSTS] + [ask('POST', u, {})[0] for u in GETS] == [404] * (len(POSTS) + len(GETS)))
    for b in ({}, {'sure': False}, {'sure': 1}, '{"sure":true', ''): ok('history-clear needs sure: %s' % b, ask('POST', 'history-clear', b)[0] == 400)
    ok('nothing was cleared', get('stability')['periods'][4]['rows'] > 43000 and get('skymap')['trails'])

    # ---- many at once ----
    fails = []
    def rush():
        for u in ('history.csv?seconds=157680000&position=1', 'stability?seconds=157680000', 'skymap', 'live', 'events.csv'):
            try:
                if ask('GET', u)[0] != 200: fails.append(u)
            except OSError as x: fails.append((u, x))
    th = [threading.Thread(target=rush) for _ in range(6)]; [x.start() for x in th]; [x.join() for x in th]; ok('six at once', not fails, fails)

    end = get('skymap'); p.wait(100); p = None
    ok('sky.bin is kept beside the history', (hist / 'sky.bin').read_bytes()[:8] == b'LBESKY1\0', os.listdir(hist))
    apps = json.loads(subprocess.run([ref, str(hist), '900', str(work / 'ref.csv'), '0'], capture_output=True, text=True, timeout=60).stdout) if ref else None
    p = start('--read-only', '--hide-position', 'serve', '--history', str(hist)); j = wait(lambda: (lambda j: j if len(j['trails']) >= len(end['trails']) else 0)(get('skymap')), 10)
    ok('the map is there again after a restart', len(j['trails']) >= len(end['trails']) and all(sum(v is not None for a in x['cells']['mean'] for v in a) > 8 for x in (j, end)) and all(t['points'][0][3] == 1 for t in j['trails']), (len(j['trails']), len(end['trails'])))
    if ref: ok('the apps read the file and see the same sky', apps['sky'] == 1 and apps['trails'] >= len(end['trails']) and apps['line'] == j['skyline'] and apps['known'] == j['directions'] and (j['open_pct'] is None or near(j['open_pct'], apps['open'])), (apps, j['skyline'], j['open_pct']))
    j = wait(lambda: (lambda j: j if j['status']['pll']['locked'] and j['sky'] else 0)(get('live'))); time.sleep(3)

    # ---- the position hidden, read-only ----
    ok('hidden: no fixes', get('fixes') == {'fixes': [], 'position_hidden': True}, get('fixes'))
    t = get('history.csv?seconds=157680000&position=1'); ok('hidden: no position in the CSV', '51.47' not in t and 'latitude' not in t and t.count('\n') > 43000, t[:300])
    ok('hidden: none in history', all(x[10:13] == [None] * 3 for x in get('history?seconds=86400')['rows']))
    ok('hidden: none in the rest', not any('51.47' in json.dumps(get(u)) for u in ('stability', 'skymap', 'clock', 'diagnostics', 'eventlist')))
    ok('no servers: diagnostics says so', 'Servers: NMEA off, NTP off, status off, UBX off\n' in get('diagnostics')['text'])
    s, j, r = ask('POST', 'output', {'on': False}); ok('read-only refuses the output', j['ok'] is False, j)
    s, j, r = ask('POST', 'skymap-clear', {}); k = get('skymap'); time.sleep(.5)
    ok('read-only is about the device: skymap-clear', s == 200 and j['ok'] and sum(len(t['points']) for t in k['trails']) < 30 and not (hist / 'sky.bin').exists(), (j, k['trails'], os.listdir(hist)))
    s, j, r = ask('POST', 'history-clear', {'sure': True}); k = get('stability')
    ok('history-clear: memory and file', s == 200 and j == {'ok': True, 'text': 'The saved history is deleted and the graphs are cleared.'} and k['periods'][4]['rows'] <= 1 and k['periods'][4]['recorded_s'] < 5 and not (hist / 'history.bin').exists(), (j, k, os.listdir(hist)))
    time.sleep(3); ok('and it goes on', get('stability')['periods'][0]['recorded_s'] >= 2)
    t = ' | '.join(e['text'] for e in get('eventlist')['events'] if e['kind'] == 'clear'); ok('both are events', t == 'saved history cleared | trails and signal map of the sky plot cleared', t)
    p.kill(); p.wait(); p = None

    # ---- a folder that another program writes; long answers without end ----
    other = subprocess.Popen([cli, 'serve', '--web', 'off', '--history', str(hist), '-t', '60'], env=dict(env, GPSDO_SIM_CHANNEL='other%d' % os.getpid(), GPSDO_DATA_DIR=str(work / 'data2')), stdout=log, stderr=log)
    try:
        time.sleep(3); (hist / 'history.bin').write_bytes(out); size = (work / 'data/events.csv').stat().st_size
        with open(work / 'data/events.csv', 'a', newline='') as f:
            for i in range((4000000 - size) // 60): f.write('2026-01-02T03:04:05Z,test,note,"a ""quoted"" text, no %06d"\n' % i)
        (work / 'data/events-1.csv').write_bytes((work / 'data/events.csv').read_bytes())
        p = start('serve', '--history', str(hist)); time.sleep(8); wait(lambda: get('fixes')['fixes'])
        s, j, r = ask('POST', 'history-clear', {'sure': True}); ok('another program has the folder: only the graphs', s == 200 and 'Another program' in j['text'] and (hist / 'history.bin').read_bytes() == out, j)
        ok('and diagnostics knows it', 'kept for this run only' in get('diagnostics')['text'])
        fails, slow, end = [], [], time.time() + 15
        def rush():
            while time.time() < end:
                try:
                    if ask('GET', 'events.csv')[0] != 200: fails.append('events.csv')
                except OSError as x: fails.append(x)
        th = [threading.Thread(target=rush) for _ in range(9)]; [x.start() for x in th]
        while time.time() < end: t = time.time(); get('live'); slow.append(time.time() - t); time.sleep(.2)
        [x.join() for x in th]; time.sleep(2); f = [q[0] for q in get('fixes')['fixes']]; gap = max(b - a for a, b in zip(f, f[1:]))
        ok('no report is lost to long answers: largest gap %d s, live at most %.1f s' % (gap, max(slow)), not fails and len(f) > 15 and gap <= 3, (fails[:3], f))
    finally: other.kill(); other.wait()
    if p: p.kill(); p.wait(); p = None

    # ---- a computer whose clock is wrong, as a Pi without a battery and a network: the history goes by GPS time ----
    size = lambda j: sum(len(t['points']) for t in j['trails'])
    p = start('serve', '--history', str(hist), '-t', '25'); time.sleep(20); end = get('skymap'); p.wait(40); p = None
    for off in (-3 * 86400, 5 * 86400):
        p = start('serve', '--history', str(hist), '-t', '20', GPSDO_SIM_CLOCK='%d:0' % off); time.sleep(12); j = get('stability?seconds=300'); q = get('history?seconds=300')
        ok('clock %d days off: the history of the last minutes' % (off // 86400), j['histogram']['n'] > 5 and 5 < sum(x[1] for x in q['rows']) <= 305 and abs(q['now'] - time.time()) < 5 and abs(q['rows'][-1][0] - time.time()) < 5 and get('history.csv?seconds=300').count('\n') < 310, (j['histogram'], q['now'], q['rows'][-2:]))
        ok('the fixes too', wait(lambda: get('fixes')['fixes']) and abs(get('fixes')['fixes'][-1][0] - time.time()) < 5, get('fixes')['fixes'][-2:])
        k = get('skymap'); ok('and the trails of before', size(end) > 8 and size(k) >= size(end), (size(k), size(end))); end = k; p.wait(40); p = None

    # ---- damaged numbers in history.bin, which has no checksum ----
    b = bytearray(out); nan = struct.pack('<f', math.nan); at = 20 + 12 + 248
    for i in (3590, 3580, 3570): b[at + 96 * i + 32:at + 96 * i + 36] = nan; b[at + 96 * i + 44:at + 96 * i + 48] = struct.pack('<f', math.inf)
    (hist / 'history.bin').write_bytes(b); p = start('serve', '--history', str(hist)); wait(lambda: get('stability')['periods'][0]['rows'])
    for u in ('stability?seconds=900', 'history?seconds=900'): t = json.dumps(get(u)); ok('damaged numbers: ' + u, t[0] == '{' and 'NaN' not in t and 'Infinity' not in t and p.poll() is None, t[:300])
    p.kill(); p.wait(); p = None

    # ---- a damaged map; then no history at all ----
    b = bytearray(100000); b[:8] = b'LBESKY1\0'; (hist / 'sky.bin').write_bytes(b)
    p = start('serve', '--history', str(hist), '-t', '12'); time.sleep(6); ok('a damaged sky.bin: the map starts empty', not any(len(t['points']) > 20 for t in get('skymap')['trails'])); p.wait(40); p = None
    ok('it is kept as sky.bin.bad, and a new one written', (hist / 'sky.bin.bad').read_bytes() == b and (hist / 'sky.bin').stat().st_size != len(b), os.listdir(hist))
    before = (hist / 'sky.bin').read_bytes()
    p = start('serve', GPSDO_SIM_LEAP='', GPSDO_CHRONYC='/no/such/chronyc'); time.sleep(6)
    j = get('stability'); ok('no history: empty figures', all(q['rows'] == 0 and q['gps_pct'] is None and q['largest_drift_ns_s'] is None for q in j['periods']) and j['allan']['points'] == [] and j['histogram']['counts'] == [] and j['histogram']['mean'] is None, j)
    ok('no history: only the head of the CSV', get('history.csv').count('\n') == 1)
    ok('no history: nothing to clear', ask('POST', 'history-clear', {'sure': True})[1] == {'ok': True, 'text': 'There is no saved history.'} and (hist / 'history.bin').exists())
    ok('no history: the sky is there all the same', wait(lambda: get('skymap')['trails']) and 'History: off' in get('diagnostics')['text'])
    get('clock?chrony=1'); c = wait(lambda: get('clock?chrony=1')); ok('no leap second', c['leap'] == '', c)
    c = wait(lambda: get('clock?chrony=1')['chrony']); ok('no chronyc: it says so', c and c['running'] < 0 and c['text'], c)
    os.replace(work / 'data/events.csv', work / 'events-away.csv'); (work / 'data/events.csv').mkdir()
    s, j, r = ask('GET', 'events.csv'); ok('an event log that cannot be read', s == 500 and not j['ok'] and 'cannot be read' in j['text'], (s, j)); ok('and in eventlist', get('eventlist')['readable'] is False)
    ok('the service still runs', p.poll() is None); ok('without a history sky.bin is left alone', (hist / 'sky.bin').read_bytes() == before)
finally:
    if p and p.poll() is None: p.kill(); p.wait()
    log.close()
t = (work / 'service.txt').read_text(); print(t); ok('the damaged map is said once', t.count('is damaged') == 1)
print('%d checks, %d failed\nRESULT: %s' % (n, bad, 'FAIL' if bad else 'PASS')); sys.exit(bad != 0)
