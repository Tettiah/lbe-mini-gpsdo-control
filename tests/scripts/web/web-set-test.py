#!/usr/bin/env python3
"""web-set-test.py CLI WORKDIR - the web app's settings, servers, automatic profiles and preferences. Simulator only, 127.0.0.1 only,
ports 18530 to 18537. WORKDIR must be new. It never lets a server listen on the network."""
import http.client, http.server, json, os, pathlib, socket, struct, subprocess, sys, threading, time
cli, work = os.path.abspath(sys.argv[1]), pathlib.Path(sys.argv[2]).resolve()
work.mkdir(parents=True)
data = work / 'data'; data.mkdir(); (data / 'profiles').mkdir(); saved = data / 'web-settings.conf'; prefs = data / 'web-prefs.conf'
env = dict(os.environ, GPSDO_SIM='1', GPSDO_SIM_CHANNEL='wset%d' % os.getpid(), GPSDO_DATA_DIR=str(data), TMP=str(work), TEMP=str(work), TMPDIR=str(work))
PORT, NMEA, HTTP, UBX, NTP, HOOK, TAKEN, NMEA2 = range(18530, 18538)
PW, bad, n, me, svc = 'test-password', 0, 0, None, None
posix = 'posix' in pathlib.Path(cli).name                  # the POSIX build of the PC: no webhooks, and Python cannot see its file rights
def ok(what, right, more=''):
    global bad, n
    n += 1
    if not right: bad += 1
    print(('ok    ' if right else 'FAIL  ') + what + (' [%s]' % (more,) if not right else ''), flush=True)
def cmd(*a, text=''): return subprocess.run([cli, *a], env=env, input=text, capture_output=True, text=True, timeout=60)
def ask(method, what, body=None, head=None, cookie=None):
    h = dict(head or {})
    if cookie: h['Cookie'] = cookie
    if body is not None and 'Content-Type' not in h: h['Content-Type'] = 'application/json'
    c = http.client.HTTPConnection('127.0.0.1', PORT, timeout=20)
    c.request(method, '/api/v1/' + what, body if body is None or isinstance(body, (str, bytes)) else json.dumps(body), h)
    r = c.getresponse(); t = r.read().decode(); c.close()
    try: j = json.loads(t)
    except ValueError: j = t
    return r.status, j, r
def get(what): return ask('GET', what, cookie=me)[1]
def post(what, body): s, j, r = ask('POST', what, body, cookie=me); return s, j
def put(**kv): return post('settings', kv)
def val(k): return get('settings')['settings'][k]
def until(f, secs=15):
    end = time.time() + secs
    while time.time() < end:
        try:
            r = f()
            if r: return r
        except (OSError, http.client.HTTPException): pass
        time.sleep(.2)
    return f()
def open_(port):
    try: socket.create_connection(('127.0.0.1', port), 1).close(); return True
    except OSError: return False
def lines(s, secs, want=lambda t: False):
    t = b''; s.settimeout(1); end = time.time() + secs
    while time.time() < end and not want(t):
        try: b = s.recv(4096)
        except socket.timeout: continue
        except OSError: break
        if not b: break
        t += b
    return t
def closed(s, secs=4):
    s.settimeout(secs)
    try:
        while s.recv(4096): pass
        return True
    except socket.timeout: return False
    except OSError: return True
def events(): return ' | '.join(e['text'] for e in get('events')['events'])
def start(conf, *a, wait=True):
    global svc, me
    (work / 'service.conf').write_text(conf)
    svc = subprocess.Popen([cli, 'serve', '--config', str(work / 'service.conf'), *a], env=env, stdout=log, stderr=log)
    if not wait: return
    until(lambda: open_(PORT) or svc.poll() is not None, 20)
    me = ask('POST', 'login', {'password': PW})[2].getheader('Set-Cookie').split(';')[0]
def stop():
    svc.kill(); svc.wait(20); time.sleep(.5)
class Hook(http.server.BaseHTTPRequestHandler):
    got = []; code = 200
    def do_POST(self): Hook.got.append(self.rfile.read(int(self.headers['Content-Length'])).decode()); self.send_response(Hook.code); self.send_header('Content-Length', '0'); self.end_headers()
    def log_message(self, *a): pass
hook = http.server.ThreadingHTTPServer(('127.0.0.1', HOOK), Hook); threading.Thread(target=hook.serve_forever, daemon=True).start()
PROFILE = '# test\noutput=%s\ndrive=%d\nfrequency=%s\n'
(data / 'profiles/bench.ini').write_text(PROFILE % ('on', 8, '1000000')); (data / 'profiles/field 2.ini').write_text(PROFILE % ('on', 16, '5000000'))
(data / 'profiles/broken.ini').write_text('output=on\nthis is no profile\n')
BASE = 'web=%d\nnmea=%d\nhistory=%s\nhold=4\n' % (PORT, NMEA, work / 'hist')
CALLS = [('GET', 'settings', None), ('POST', 'settings', {'nmea': 'off'}), ('GET', 'servers', None), ('POST', 'kick', {'id': 1}), ('POST', 'webhook-test', {}), ('GET', 'prefs', None), ('POST', 'prefs', {'mask': '10'})]
log = open(work / 'service.txt', 'w')
taken = None
try:
    cmd('web-password', text=PW + '\n' + PW + '\n')
    for a in (('set', '10M'), ('drive', '32'), ('output', 'on')): cmd(*a, '-y')         # the POSIX build keeps the simulated device in XDG_RUNTIME_DIR: as an earlier run left it
    start(BASE); pid = svc.pid
    for m, u, b in CALLS: ok('without a login: %s %s' % (m, u), ask(m, u, b)[0] == 401)
    ok('from another site', ask('POST', 'settings', {'nmea': 'off'}, {'Origin': 'http://evil.example'}, me)[0] == 403)
    ok('not as JSON', ask('POST', 'settings', 'nmea=off', {'Content-Type': 'text/plain'}, me)[0] == 415)
    ok('none of it did anything', val('nmea') == str(NMEA) and not saved.exists() and not prefs.exists())

    j = get('settings'); s = j['settings']
    ok('settings: what is in force', j['editable'] and j['why'] == '' and j['changed'] == [] and j['locked'] == [] and j['run'] == '', j)
    ok('its values', (s['nmea'], s['nmea_lan'], s['http'], s['history'], s['hold'], s['ready_after'], s['output_off_after'], s['sentences'], s['talker'], s['position'], s['delay'], s['readonly'], s['alerts'], s['heartbeat'], s['report'], s['webhook_format'], s['auto_connect'])
       == (str(NMEA), 'no', 'off', 'on', '4', '15', 'off', 'RMC,GGA,ZDA,GSA,GSV', 'auto', 'exact', '0', 'no', 'no', 'off', 'off', 'auto', ''), s)
    ok('every value is a text', all(isinstance(v, str) for v in s.values()) and len(s) == 32, len(s))
    ok('HEAD has no body', ask('HEAD', 'settings', cookie=me)[1] == '')

    for b, word in [({'run': 'calc.exe'}, 'run'), ({'web': 'off'}, 'web'), ({'web_host': 'evil.example'}, 'web_host'), ({'web_settings': 'yes'}, 'web_settings'), ({'lan': 'yes'}, 'lan'), ({'system': 'yes'}, 'system'),
                    ({'serial': 'X'}, 'serial'), ({'log': 'C:/x.csv'}, 'log'), ({'interval': 5}, 'interval'), ({'chrony': '/x'}, 'chrony'), ({'nonsense': 1}, 'nonsense'), ({'': 1}, 'JSON'), ({'history': str(work)}, 'history'), ({'history': '../x'}, 'history'),
                    ({'nmea': 0}, 'nmea'), ({'nmea': 65536}, 'nmea'), ({'nmea': '12a'}, 'nmea'), ({'nmea': '--lan'}, 'nmea'), ({'nmea_lan': 'maybe'}, 'nmea_lan'), ({'sentences': 'RMC,XYZ'}, 'sentences'), ({'talker': 'zz'}, 'talker'), ({'position': 'secret'}, 'position'),
                    ({'delay': 99999}, 'delay'), ({'hold': -1}, 'hold'), ({'ready_after': 0}, 'ready_after'), ({'output_off_after': 1441}, 'output_off_after'), ({'min_sats': 51}, 'min_sats'), ({'min_signal': 'x'}, 'min_signal'), ({'max_holdover': 10081}, 'max_holdover'),
                    ({'webhook': 'file:///etc/passwd'}, 'webhook'), ({'webhook': 'http://' + 'a' * 600}, 'webhook'), ({'webhook': 'http://127.0.0.1/\nrun=calc'}, 'webhook'), ({'webhook_format': 'xml'}, 'webhook_format'), ({'heartbeat': 169}, 'heartbeat'), ({'report': 'year'}, 'report'),
                    ({'report_send': True}, 'report_send'), ({'readonly': 'perhaps'}, 'readonly'), ({'auto_connect': 'nobody'}, 'auto_connect'), ({'auto_connect': '../bench'}, 'auto_connect'), ({'auto_connect': '.bench'}, 'auto_connect'), ({'auto_time_profile': 'nobody'}, 'auto_time_profile'),
                    ({'auto_time': '25:00'}, 'auto_time'), ({'auto_time': '6'}, 'auto_time'), ({'auto_time': '06:00x'}, 'auto_time'), ({'ubx': UBX, 'hide_position': True}, 'UBX'), ({'history': 'off', 'report': 'week'}, 'history')]:
        c, j = post('settings', b); ok('refused: %s' % (str(b)[:60],), c == 400 and not j['ok'] and word in j['text'], (c, j))
    for b in ['', '[]', '{', '{"nmea":"off"', '{"nmea":"off",}', '{"nmea":{"a":1}}', '{"nmea":"off","nmea":"on"}', '{"nmea":"off"}x', '{"nmea":"off"{"http":"on"}', 'null', '{}', '{"nmea":}', b'{"auto_connect_serial":"\xff"}', b'{"auto_connect_serial":"\xed\xa0\x80"}', b'{"\xe9":1}']:
        c, j = post('settings', b); ok('refused: %s' % b, c == 400 and not j['ok'], (c, j))
    c, j = post('settings', {'\u00e9' * 17: 1}); ok('an unknown name is not cut in the middle of a character', c == 400 and '\u00e9' * 17 + '.' in j['text'], j)
    c, j = put(nmea='off', hold='x'); ok('all or nothing', c == 400 and val('nmea') == str(NMEA) and open_(NMEA), j)
    ok('nothing is saved by that', not saved.exists())

    # --- the NMEA server and its programs
    a = socket.create_connection(('127.0.0.1', NMEA), 5); b = socket.create_connection(('127.0.0.1', NMEA), 5)
    j = until(lambda: (lambda x: x if len(x['nmea']['clients']) == 2 else None)(get('servers')))
    ok('servers: the programs', j and j['nmea']['on'] and j['nmea']['port'] == NMEA and not j['nmea']['lan'] and '2 programs connected' in j['nmea']['state'], j)
    ids = {c['address']: c for c in j['nmea']['clients']}; ka = '127.0.0.1:%d' % a.getsockname()[1]
    ok('with address and time', ka in ids and abs(ids[ka]['since_utc'] - time.time()) < 60, ids)
    ok('the others are off', all(j[k]['on'] is False and j[k]['state'] == 'Off' for k in ('http', 'ubx', 'ntp')) and j['alerts']['state'] == 'Off' and j['reports']['last'] == '' and j['auto']['state'] == '', j)
    ok('NMEA lines', b'$G' in lines(a, 8, lambda t: b'GGA' in t))
    ok('disconnect one', post('kick', {'id': ids[ka]['id']})[1]['ok'] and closed(a))
    j = get('servers')['nmea']; t = lines(b, 8, lambda t: b'$G' in t); ok('the other stays', len(j['clients']) == 1 and b'$G' in t, (j, t[:200]))
    for x in [{'id': ids[ka]['id']}, {'id': 0}, {'id': -1}, {'id': 'x'}, {}, {'id': 99999999999}]: c, j = post('kick', x); ok('kick %s' % x, c == 400 and not j['ok'], j)

    before = len(get('history?seconds=600')['rows']); t0 = time.time()
    c, j = put(nmea=NMEA2, sentences='RMC', talker='gn'); ok('another port, at once', c == 200 and j['ok'], j)
    ok('the old one is closed, the new one open', closed(b) and until(lambda: open_(NMEA2)) and not open_(NMEA), time.time() - t0); print('      %.1f s' % (time.time() - t0))
    a = socket.create_connection(('127.0.0.1', NMEA2), 5); t = lines(a, 4); ok('its sentences', b'$GNRMC' in t and b'GGA' not in t and b'$GP' not in t, t[:200])
    j = get('settings'); ok('changed says so', sorted(j['changed']) == ['nmea', 'sentences', 'talker'] and j['settings']['nmea'] == str(NMEA2), j)
    t = saved.read_text(); ok('it is saved', 'nmea=%d\n' % NMEA2 in t and 'talker=gn' in t, t)
    c, j = put(hold=5); time.sleep(1); ok('another setting does not disturb it', c == 200 and b'$GNRMC' in lines(a, 4, lambda t: b'\n' in t))
    c, j = put(nmea_lan='yes', nmea='off'); ok('for the network, while it is off', c == 200 and val('nmea_lan') == 'yes' and get('servers')['nmea']['lan'] is True and closed(a), j); a.close()
    c, j = put(nmea=None, nmea_lan=None, sentences='', talker=None, hold=None); ok('back to the file', c == 200 and get('settings')['changed'] == [] and val('nmea') == str(NMEA) and val('hold') == '4' and until(lambda: open_(NMEA)), j)
    ok('the same service, the same login', svc.poll() is None and svc.pid == pid and get('live')['simulator'])
    ok('the history went on', len(get('history?seconds=600')['rows']) >= before)

    # --- the others
    c, j = put(http=HTTP, ubx=UBX, ntp=NTP, delay=-5); ok('three more', c == 200, j)
    j = until(lambda: (lambda x: x if all(x[k]['state'].startswith('On') for k in ('http', 'ubx', 'ntp')) else None)(get('servers'))); ok('they are on', j, get('servers'))
    c = http.client.HTTPConnection('127.0.0.1', HTTP, timeout=5); c.request('GET', '/status'); ok('the status server', 'pll' in json.loads(c.getresponse().read())); c.close()
    ok('it counts', until(lambda: get('servers')['http']['requests'] >= 1))
    u = socket.create_connection(('127.0.0.1', UBX), 5); ok('UBX', b'\xb5\x62' in lines(u, 6, lambda t: b'\xb5\x62' in t)); ok('with its program', until(lambda: len(get('servers')['ubx']['clients']) == 1))
    q = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); q.settimeout(5); q.sendto(b'\x1b' + bytes(47), ('127.0.0.1', NTP)); ok('NTP', len(q.recvfrom(200)[0]) == 48)
    j = get('servers')['ntp']; ok('it counts, with its delay', until(lambda: get('servers')['ntp']['requests'] == 1) and j['delay_ms'] == -5, j)

    # --- hide the position
    c, j = post('prefs', {'reference': '51.4779, -0.0015'}); ok('a reference position', c == 200 and get('prefs')['reference'] == '51.4779, -0.0015', j)
    c, j = put(hide_position='yes'); ok('hidden: not beside UBX', c == 400 and 'UBX' in j['text'] and val('hide_position') == 'no', j)
    ok('there is one to hide', until(lambda: get('live')['position'], 40))
    a = socket.create_connection(('127.0.0.1', NMEA), 5); lines(a, 3)
    c, j = put(ubx='off', hide_position=True); ok('with UBX off it is', c == 200 and j['ok'], j)
    j = get('live'); ok('hidden with the answer', j['position'] is None and j['position_hidden'], j['position']); ok('UBX is closed', closed(u))
    a.settimeout(1); t = lines(a, 2); t = lines(a, 4); gga = [l.split(b',') for l in t.split(b'\r\n') if b'GGA' in l[:7] and l.count(b',') > 5]
    ok('NMEA goes on without it', gga and all(g[2] == b'' and g[4] == b'' for g in gga), t[:300])
    ok('no position in any answer', not any('51.4' in json.dumps(get(x)) for x in ('settings', 'servers', 'prefs', 'live', 'history?seconds=600')) and get('prefs')['reference'] is None)
    ok('the reference is not changed meanwhile', post('prefs', {'reference': ''})[0] == 400 and post('prefs', {'reference': '1,1'})[0] == 400)
    c, j = put(ubx=UBX); ok('and UBX not switched on', c == 400 and 'UBX' in j['text'], j); ok('it says why it is off', 'hidden' in get('servers')['ubx']['state'])
    c, j = put(hide_position=None, ubx=None); ok('shown again', c == 200 and until(lambda: get('live')['position']) and get('prefs')['reference'] == '51.4779, -0.0015', j)
    ok('in NMEA too, on the same connection', until(lambda: any(g[2] for g in [l.split(b',') for l in lines(a, 3).split(b'\r\n') if b'GGA' in l[:7] and l.count(b',') > 5]))); a.close()

    # --- a port that is taken
    taken = socket.socket(); 
    if hasattr(socket, 'SO_EXCLUSIVEADDRUSE'): taken.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
    taken.bind(('127.0.0.1', TAKEN)); taken.listen()
    c, j = put(http=TAKEN, ntp=None, delay=None); ok('a port that is taken', c == 200, j)
    j = until(lambda: (lambda x: x if x['error'] else None)(get('servers')['http'])); ok('its error is shown', j and str(TAKEN) in j['error'] and 'tried again' in j['state'], j)
    time.sleep(12); ok('it does not end the service', svc.poll() is None and get('servers')['http']['error'] != ''); taken.close(); taken = None
    ok('and starts once the port is free', until(lambda: get('servers')['http']['state'].startswith('On'), 25), get('servers')['http']); ok('without an error then', get('servers')['http']['error'] == '')
    log.flush(); t = (work / 'service.txt').read_text(); ok('the journal has it once', t.count('Cannot listen on port %d' % TAKEN) == 1, t.count('Cannot listen'))
    c, j = put(http=PORT); ok('the port of the web app itself is refused', c == 400 and 'web app' in j['text'] and str(PORT) in j['text'] and val('http') == str(TAKEN), j)
    c, j = put(http=NMEA); ok('and that of another server', c == 400 and 'nmea and http' in j['text'], j); put(http=None)
    c, j = put(nmea=NMEA2, http=HTTP); up = lambda: (lambda x: x['nmea']['state'].startswith('On') and x['http']['state'].startswith('On'))(get('servers')); until(up); t0 = time.time()
    c, j = put(nmea=HTTP, http=NMEA2); time.sleep(.3); ok('two servers change places', c == 200 and until(up, 6) and val('nmea') == str(HTTP), get('servers')); print('      %.1f s' % (time.time() - t0)); put(nmea=None, http=None)
    until(lambda: open_(NMEA)); c, j = put(sentences='RMC,' * 28 + 'RMC'); ok('a long list of sentences', c == 200, j); until(lambda: open_(NMEA)); time.sleep(1); c, j = put(sentences='RMC,' * 28 + 'GGA'); time.sleep(1); until(lambda: open_(NMEA))
    a = socket.create_connection(('127.0.0.1', NMEA), 5); ok('it counts to its end', c == 200 and b'GGA' in lines(a, 6, lambda t: b'GGA' in t)); a.close(); put(sentences=None)
    many = dict(ready_after=77, output_off_after=88, hold=99, min_sats=11, min_signal=22, max_holdover=333, heartbeat=44, talker='gp', position='rounded', nmea_lan='no', http_lan='no', ubx_lan='no', delay=-1234, auto_time='05:06', webhook_format='ntfy')
    c, j = put(readonly='yes', **many); t = events(); ok('every one of many changes is in the event log', c == 200 and all('%s=%s' % (k, many[k]) in t for k in many if k[-3:] != 'lan') and 'readonly=yes' in t, t[:600]); put(readonly=None, **dict.fromkeys(many))

    # --- read-only
    c, j = put(readonly='yes'); ok('read-only', c == 200 and get('live')['read_only'], j)
    c, j = post('drive', {'ma': 8}); ok('it refuses changes, and says where to switch it off', not j['ok'] and 'web app' in j['text'], j)
    ok('for other programs too', cmd('drive', '8', '-y').returncode == 1); ok('settings still can be changed', get('settings')['editable'])
    # --- automatic profiles
    c, j = put(auto_connect='bench'); ok('a profile when the device connects, read-only', c == 200 and until(lambda: 'read-only' in get('servers')['auto']['state']), get('servers')['auto'])
    c, j = put(readonly=None, auto_connect=None); ok('both off', c == 200 and not get('live')['read_only'], j)
    ok('nothing was written', get('live')['status']['output']['frequency_hz'] == 1e7)
    c, j = put(auto_connect='BENCH', auto_connect_serial='OTHER1'); time.sleep(1.5); ok('another device: nothing', c == 200 and get('live')['status']['output']['frequency_hz'] == 1e7, j)
    c, j = put(auto_connect=''); c, j = put(auto_connect='Bench', auto_connect_serial=' sim0001 '); ok('switched on for this one it is applied at once', c == 200 and until(lambda: get('live')['status']['output']['frequency_hz'] == 1e6), get('servers')['auto'])
    j = until(lambda: (lambda x: x if 'loaded' in x else None)(get('servers')['auto']['state'])); ok('and says so', j and 'Device connected: profile bench loaded' in j and '8 mA' in j, j); ok('kept in lower case', val('auto_connect') == 'bench')
    ok('it is an event', 'profile bench loaded' in events(), events())
    writes = events().count('frequency set to'); c, j = put(auto_connect=None); c, j = put(auto_connect='bench'); j = until(lambda: (lambda x: x if 'already' in x else None)(get('servers')['auto']['state'])); ok('the same settings are not written again', j and events().count('frequency set to') == writes, j)
    c, j = put(auto_connect=None); c, j = put(auto_connect='broken'); ok('a broken profile', c == 200 and until(lambda: 'not loaded' in get('servers')['auto']['state'] and 'line 2' in get('servers')['auto']['state']), get('servers')['auto']); put(auto_connect=None)
    lt = time.localtime(time.time() + 60 + (5 if time.localtime().tm_sec > 55 else 0)); at = '%02d:%02d' % (lt.tm_hour, lt.tm_min)
    c, j = put(auto_time=at, auto_time_profile='Field 2'); ok('one for every day, at %s' % at, c == 200 and val('auto_time_profile') == 'field 2', j); time.sleep(2); early = get('live')['status']['output']['frequency_hz']
    ok('not before its time', early == 1e6 or time.localtime().tm_min == lt.tm_min, early); ok('at its time', until(lambda: get('live')['status']['output']['frequency_hz'] == 5e6, 75), get('servers')['auto'])
    ok('and says so', until(lambda: 'Daily profile: profile field 2 loaded' in get('servers')['auto']['state'], 5), get('servers')['auto'])
    post('frequency', {'frequency': '10M'}); time.sleep(4); ok('once a day', get('live')['status']['output']['frequency_hz'] == 1e7); put(auto_time=None, auto_time_profile=None, auto_connect_serial=None)

    # --- the history off and on
    rows = len(get('history?seconds=900')['rows']); c, j = put(history='off'); ok('no history', c == 200 and get('live')['history'] is False and get('history?seconds=900')['rows'] == [], j)
    ok('its file is saved', until(lambda: (work / 'hist/history.bin').exists())); time.sleep(3)
    c, j = put(history='on'); ok('on again, in the same folder', c == 200 and until(lambda: len(get('history?seconds=900')['rows']) >= rows, 10) and get('live')['history'], (rows, len(get('history?seconds=900')['rows'])))
    time.sleep(3); u = [r[0] for r in get('history?seconds=900')['rows']]; ok('every second once', len(u) == len(set(u)) and u == sorted(u))
    c, j = put(report='week'); ok('reports', c == 200, j); c, j = put(history='off'); ok('they need it', c == 400 and 'history' in j['text'], j); put(report=None, history=None)

    # --- alerts
    c, j = post('webhook-test', {}); ok('no address yet', c == 400 and 'address' in j['text'], j)
    c, j = put(webhook='http://127.0.0.1:%d/secret-topic' % HOOK, webhook_format='json'); ok('a webhook', c == 200, j)
    c, j = post('webhook-test', {}); ok('a test message', c == 200 and j['ok'], j)
    t = until(lambda: (lambda x: x if 'Test webhook' in x else None)(get('servers')['alerts']['state']))
    ok('how it went', t and ('failed' in t if posix else 'sent (answer 200)' in t and 'test message' in Hook.got[-1]), (t, Hook.got))
    if not posix:
        Hook.code = 500; post('webhook-test', {}); ok('refused by the other side', until(lambda: 'refused (answer 500)' in get('servers')['alerts']['state'])); Hook.code = 200
    k = len(Hook.got); c, j = put(alerts='yes', min_sats=50, hold=0); ok('alerts on', c == 200 and get('servers')['alerts']['state'].startswith('On'), j)
    if not posix:
        ok('they work at once', until(lambda: any('alerts are on' in t for t in Hook.got[k:]))); ok('with the limit', until(lambda: any('limit 50' in t for t in Hook.got[k:]), 40), Hook.got[k:])
    ok('the limit is an event', until(lambda: 'limit 50' in events(), 30))
    c, j = put(alerts='no'); k = len(Hook.got); time.sleep(3); ok('off again', c == 200 and len(Hook.got) == k and get('servers')['alerts']['state'].startswith('Off'), j)
    ok('no address in the event log', 'secret-topic' not in events() and 'webhook changed' in events() and '51.4' not in events(), events())
    c, j = put(webhook=None, webhook_format=None, min_sats=None, hold=None, alerts=None); ok('all of it back', get('settings')['changed'] == [], get('settings')['changed'])
    c, j = put(output_off_after='on', ready_after=1); ok('two more', val('output_off_after') == '30' and val('ready_after') == '1' and until(lambda: get('live')['status']['ready']['needed_s'] == 60 if 'needed_s' in get('live')['status'].get('ready', {}) else True), get('live')['status'].get('ready'))

    # --- what the page keeps
    F = 'Lab|10M;Caf\u00e9|28.8M;Semi\\;colon|1000.5'
    c, j = post('prefs', {'favourites': F, 'mask': '10, 90-180:35, 300-20:25'}); p = get('prefs'); ok('favourites and mask', c == 200 and p == {'favourites': F, 'mask': '10, 90-180:35, 300-20:25', 'reference': '51.4779, -0.0015'}, (j, p))
    for b in [{'favourites': 'Lab|9G'}, {'favourites': 'Lab'}, {'favourites': '|10M'}, {'favourites': ';'.join('F%d|10M' % i for i in range(7))}, {'favourites': 'x' * 30 + '|10M'}, {'mask': '95'}, {'mask': '10-20'}, {'mask': '400-10:5'}, {'mask': 'x'}, {'mask': '1' * 1001},
              {'reference': '91, 0'}, {'reference': '51.4'}, {'reference': 'nan, nan'}, {'reference': '1, 181'}, {'mask': 'a\nb'}, {'other': 'x'}, {'mask': {'a': 1}}, {}]:
        c, j = post('prefs', b); ok('refused: %s' % str(b)[:50], c == 400 and not j['ok'], (c, j))
    ok('they are as before', get('prefs') == p); c, j = post('prefs', {'mask': None, 'reference': ''}); ok('taken away', c == 200 and get('prefs') == {'favourites': F, 'mask': '', 'reference': ''})

    # --- many changes at once, from several browsers
    def rush(k):
        for i in range(15): put(**({'nmea': [NMEA, NMEA2, 'off'][i % 3]} if k else {'talker': ['gp', 'gn', 'auto'][i % 3], 'ubx': [UBX, 'off'][i % 2]}))
    ts = [threading.Thread(target=rush, args=(k,)) for k in (0, 1)]; [t.start() for t in ts]; [t.join(120) for t in ts]
    c, j = put(nmea=NMEA2, ubx=UBX, talker='gp'); ok('after a rush of changes the last one counts', c == 200 and until(lambda: open_(NMEA2) and open_(UBX) and not open_(NMEA) and get('servers')['nmea']['state'].startswith('On'), 20), get('servers'))
    ok('and the service serves the others', cmd('info').returncode == 0 and svc.poll() is None)
    ok('one setting, one line', len(saved.read_text().split('\n')) == len(set(saved.read_text().split('\n'))))

    # --- it is all there after a restart, and laid over what the file says then
    stop(); start(BASE); s = get('settings'); ok('kept over a restart', s['settings']['nmea'] == str(NMEA2) and s['settings']['talker'] == 'gp' and s['settings']['ready_after'] == '1' and until(lambda: open_(UBX)) and get('prefs')['favourites'] == F, s)
    stop(); start(BASE, '--talker', 'gn'); ok('also over options of the command line', val('talker') == 'gp'); put(talker=None); ok('and without one those count', val('talker') == 'gn')
    stop(); start(BASE + 'hide_position=yes\nrun=never-started\n'); s = get('settings'); ok('the file hides the position now: no UBX, but the service runs', s['settings']['ubx'] == 'off' and s['settings']['hide_position'] == 'yes' and not open_(UBX) and s['settings']['nmea'] == str(NMEA2), s)
    ok('that is locked', s['locked'] == ['hide_position'] and s['editable'] and s['run'] == 'never-started', s); c, j = put(hide_position='no'); ok('and stays', c == 400 and get('live')['position_hidden'], j); ok('null is no way round', put(hide_position=None)[0] == 200 and get('live')['position_hidden'])
    stop(); start(BASE + 'readonly=yes\n'); s = get('settings'); ok('read-only by the file', s['locked'] == ['readonly'] and s['editable'] is False and 'Read-only' in s['why'], s)
    for b in [{'readonly': 'no'}, {'nmea': 'off'}]: c, j = put(**b); ok('nothing can be changed: %s' % b, c == 403 and not j['ok'], j)
    ok('nor the preferences', post('prefs', {'mask': '5'})[0] == 403); ok('it still is', get('live')['read_only'])
    stop(); start(BASE + 'web_settings=no\n'); s = get('settings'); ok('web_settings=no', s['editable'] is False and 'web_settings' in s['why'] and put(nmea='off')[0] == 403 and s['settings']['nmea'] == str(NMEA2), s)
    stop(); saved.write_text('nmea=%d\nrun=calc.exe\nlan=yes\nhold=rubbish\nubx=%d\nhide_position=yes\nno sense\ntalker=gn\n' % (NMEA2, UBX)); start(BASE); s = get('settings')['settings']
    ok('a file written by somebody else: what is right of it counts', s['nmea'] == str(NMEA2) and s['hold'] == '4' and s['talker'] == 'gn' and get('settings')['run'] == '' and s['nmea_lan'] == 'no', s); ok('and the position stays hidden', s['hide_position'] == 'yes' and s['ubx'] == 'off', s)
    stop(); saved.write_bytes(b'auto_connect_serial=\xff\ntalker=gn\n'); start(BASE); s = get('settings')['settings']; ok('text that is not UTF-8 in it is left out', s['auto_connect_serial'] == '' and s['talker'] == 'gn', s)
    stop(); saved.write_bytes(bytes(range(256)) * 20); start(BASE); ok('rubbish in it', get('settings')['settings']['nmea'] == str(NMEA) and svc.poll() is None)
    # --- what must not keep the service from running, or show what was hidden
    stop(); saved.write_text('nmea=%d\ntalker=gn\n' % HTTP); start(BASE + 'http=%d\n' % HTTP); time.sleep(2); ok('the port of a server of the file: the service runs, the file wins', svc.poll() is None and val('nmea') == str(NMEA) and val('talker') == 'gn' and until(lambda: open_(HTTP)), get('settings'))
    c, j = put(ubx=HTTP); ok('it is refused in the web app', c == 400 and 'http and ubx' in j['text'], j)
    stop(); saved.write_text('http=%d\n' % PORT); start(BASE); time.sleep(2); ok('the port of the web app in it: the page is there', svc.poll() is None and get('settings')['settings']['http'] == 'off')
    stop(); saved.write_text('hide_position=yes\n'); start(BASE.replace('history=%s' % (work / 'hist'), 'history=on')); s = get('settings')
    ok('history=on where there is no folder: hidden stays hidden', get('live')['position_hidden'] and s['editable'] and s['settings']['history'] == 'off', s); c, j = put(talker='gp'); ok('and settings can be changed', c == 200 and val('talker') == 'gp', j)
    stop(); saved.unlink(); saved.mkdir(); start(BASE); s = get('settings'); ok('a file that cannot be read: hidden and read-only', get('live')['position_hidden'] and get('live')['read_only'] and s['editable'] and s['settings']['readonly'] == 'yes', s)
    saved.rmdir(); c, j = put(hide_position=None, readonly=None); ok('until it is changed in the web app', c == 200 and not get('live')['position_hidden'] and not get('live')['read_only'], j)
    # --- a mistake in the configuration itself is one as before
    stop(); saved.unlink(); start(BASE + 'nmea_lan=perhaps\n', wait=False); ok('a mistake in the file ends the start', svc.wait(20) == 2)
    b = socket.socket()
    if hasattr(socket, 'SO_EXCLUSIVEADDRUSE'): b.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
    b.bind(('127.0.0.1', NMEA)); b.listen(); start(BASE, wait=False); ok('a port of the file that is taken ends the service', svc.wait(20) == 1); b.close()
    start(BASE + 'auto_connect=bench\nnmea_lan=no\n'); ok('a profile named in the file, at the start', until(lambda: get('live')['status']['output']['frequency_hz'] == 1e6, 10), get('servers')['auto'])
    # --- a folder that cannot be written
    prefs.unlink(missing_ok=True); prefs.mkdir(); c, j = post('prefs', {'mask': '5'}); ok('what cannot be saved is an error', c == 500 and not j['ok'], (c, j)); prefs.rmdir()
    saved.mkdir(); c, j = put(nmea='off'); ok('and changes nothing', c == 500 and open_(NMEA) and val('nmea') == str(NMEA), (c, j)); saved.rmdir()
finally:
    if taken: taken.close()
    if svc and svc.poll() is None: svc.kill(); svc.wait(20)
    hook.shutdown(); log.close()
t = (work / 'service.txt').read_text(errors='replace')
if bad: print(t[-6000:])
print('%d checks, %d failed\nRESULT: %s' % (n, bad, 'FAIL' if bad else 'PASS')); sys.exit(bad != 0)
