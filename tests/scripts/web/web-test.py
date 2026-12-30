#!/usr/bin/env python3
"""web-test.py CLI WORKDIR [--keep] - the web app's server: password, logins, the API, bad requests. Simulator only, 127.0.0.1 only.
WORKDIR must be new. --keep leaves the service running (password: test-password) until Enter."""
import re, http.client, json, os, pathlib, socket, subprocess, sys, time
cli, work = os.path.abspath(sys.argv[1]), pathlib.Path(sys.argv[2]).resolve()
work.mkdir(parents=True)
env = dict(os.environ, GPSDO_SIM='1', GPSDO_SIM_CHANNEL='web%d' % os.getpid(), GPSDO_DATA_DIR=str(work / 'data'), GPSDO_SIM_RELOCK='6', TMP=str(work), TEMP=str(work), TMPDIR=str(work))   # the simulator keeps its settings there
PORT, PW, bad, n = int(os.environ.get('WEB_TEST_PORT', 18114)), 'test-password', 0, 0
def ok(what, right, more=''):
    global bad, n
    n += 1
    if not right: bad += 1
    print(('ok    ' if right else 'FAIL  ') + what + (' [%s]' % (more,) if not right else ''), flush=True)
def cmd(*a, text=''): return subprocess.run([cli, *a], env=env, input=text, capture_output=True, text=True, timeout=60)
def ask(method, path, body=None, head=None, cookie=None):
    h = dict(head or {})
    if cookie: h['Cookie'] = cookie
    if body is not None and 'Content-Type' not in h: h['Content-Type'] = 'application/json'
    c = http.client.HTTPConnection('127.0.0.1', PORT, timeout=15)
    c.request(method, path, body if body is None or isinstance(body, (str, bytes)) else json.dumps(body), h)
    r = c.getresponse(); t = r.read().decode(); c.close()
    try: j = json.loads(t)
    except ValueError: j = t
    return r.status, j, r
def raw(data):
    s = socket.create_connection(('127.0.0.1', PORT), 10); s.settimeout(10); s.sendall(data)
    t = b''
    try:
        while (b := s.recv(65536)): t += b
    except OSError: pass
    s.close(); return t.decode(errors='replace')
def free(what):
    try: r = subprocess.run([cli, 'info'], env=env, capture_output=True, timeout=12).returncode
    except subprocess.TimeoutExpired: r = 'hangs'
    ok('after %s the service serves the others' % what, r == 0, r)
def there(secs=12):
    for _ in range(secs * 5):
        try: socket.create_connection(('127.0.0.1', PORT), 1).close(); return True
        except OSError: time.sleep(0.2)
    return False
log = open(work / 'service.txt', 'w')
svc = subprocess.Popen([cli, 'serve', '--web', str(PORT), '--web-host', 'gpsdo.example', '--history', str(work / 'hist')], env=env, stdout=log, stderr=log)
try:
    time.sleep(3)
    ok('no password: the port is closed', not there(1))
    ok('a short password is refused', cmd('web-password', text='short\nshort\n').returncode == 2)
    ok('two different ones are refused', cmd('web-password', text=PW + '\nother-password\n').returncode == 2)
    r = cmd('web-password', text=PW + '\n' + PW + '\n')
    ok('a password is set', r.returncode == 0 and 'http://127.0.0.1' in r.stdout, r.stdout + r.stderr)
    f = (work / 'data/web.txt').read_text()
    ok('the file does not hold the password', PW not in f and f.startswith('lbe-web 1 here '), f)
    import hashlib
    p = f.split()
    ok('its key is PBKDF2-HMAC-SHA256', hashlib.pbkdf2_hmac('sha256', PW.encode(), bytes.fromhex(p[4]), int(p[3])).hex() == p[5])
    if os.name != 'nt': ok('it is for its owner only', (work / 'data/web.txt').stat().st_mode & 0o777 == 0o600)
    ok('the running service opens it', there())
    s, page, r = ask('GET', '/')
    ok('the page', s == 200 and '<title>LBE-Mini GPSDO Control' in page and "default-src 'none'" in r.getheader('Content-Security-Policy'))
    ok('the page holds nothing of the device', 'SIM0001' not in page)
    look = dict(re.findall(r'data-theme=(\w+)\] \{[^}]*?--bg: (#\w+)', page))
    ok('the menu: an icon for every page, and log out', set(re.findall(r'data-page="(\w+)"', page)) | {'logout', 'menu'} <= set(re.findall(r"(\w+): 'M", page)))
    ok('every appearance has colours of its own', set(re.findall(r'<option value="(light|dark|blue|black)"', page)) - {'light'} == set(look) and len(set(look.values())) == 3, str(look))
    for m, u, b in [('GET', 'live', None), ('GET', 'history', None), ('GET', 'events', None), ('GET', 'presets', None), ('POST', 'output', {'on': False}),
                    ('POST', 'frequency', {'frequency': '1M'}), ('POST', 'drive', {'ma': 8}), ('POST', 'blink', {'on': True}), ('POST', 'plan', {'frequency': '1M'}), ('POST', 'logout', {})]:
        ok('without a login: %s %s' % (m, u), ask(m, '/api/v1/' + u, b)[0] == 401)
    for c in ['lbe_web=', 'lbe_web=' + '0' * 64, 'lbe_web=' + '0' * 63, 'x=1; lbe_web=' + 'a' * 64]: ok('a made-up login ' + c[:14], ask('GET', '/api/v1/live', cookie=c)[0] == 401)
    ok('a wrong password', ask('POST', '/api/v1/login', {'password': 'wrong-password'})[0] == 401)
    ok('an empty one', ask('POST', '/api/v1/login', {'password': ''})[0] == 401)
    ok('a form cannot log in', ask('POST', '/api/v1/login', 'password=' + PW, {'Content-Type': 'application/x-www-form-urlencoded'})[0] == 415)
    ok('plain text cannot', ask('POST', '/api/v1/login', json.dumps({'password': PW}), {'Content-Type': 'text/plain'})[0] == 415)
    ok('another site cannot', ask('POST', '/api/v1/login', {'password': PW}, {'Origin': 'http://evil.example'})[0] == 403)
    ok('another name for this address cannot', ask('GET', '/', head={'Host': 'evil.example'})[0] == 403)
    t0 = time.time(); s, j, r = ask('POST', '/api/v1/login', {'password': PW}, {'Origin': 'http://127.0.0.1:%d' % PORT}); took = time.time() - t0
    ck = r.getheader('Set-Cookie') or ''
    ok('the right one, in %.2f s' % took, s == 200 and j == {'ok': True}, j)
    ok('its cookie is HttpOnly and SameSite', 'HttpOnly' in ck and 'SameSite=Strict' in ck, ck)
    me = ck.split(';')[0]
    ok('behind an HTTPS proxy it is Secure too', 'Secure' in ask('POST', '/api/v1/login', {'password': PW}, {'X-Forwarded-Proto': 'https'})[2].getheader('Set-Cookie'))
    s, j, r = ask('POST', '/api/v1/login', {'password': PW, 'token': True})
    ok('a token for a program', ask('GET', '/api/v1/live', head={'Authorization': 'Bearer ' + j['token']})[0] == 200)
    for _ in range(40):
        s, j, r = ask('GET', '/api/v1/live', cookie=me)
        if j['status']['output'] and j['sky'] and j['position'] and j['status']['pll']['locked']: break
        time.sleep(1)
    ok('live: status, sky, position', s == 200 and j['simulator'] and j['sky'] and abs(j['position']['latitude']) > 0 and j['status']['device']['serial'] == 'SIM0001', j)
    ok('no login in an address is asked for', 'token' not in r.getheader('Content-Type'))
    s, j, r = ask('POST', '/api/v1/plan', {'frequency': '28.8M'}, cookie=me)
    ok('plan calculates', s == 200 and j['ok'] and '28800000' in j['text'].replace('.', '').replace(' ', ''), j)
    s, j, r = ask('POST', '/api/v1/frequency', {'frequency': '1M'}, cookie=me); ok('frequency writes', s == 200 and j['ok'], j); free('frequency')
    s, j, r = ask('POST', '/api/v1/drive', {'ma': 8}, cookie=me); ok('drive', j['ok'], j); free('drive')
    s, j, r = ask('POST', '/api/v1/output', {'on': False}, cookie=me); ok('output off', j['ok'], j); free('output')
    s, j, r = ask('POST', '/api/v1/blink', {'on': True}, cookie=me); ok('blink', j['ok'], j); free('blink')
    time.sleep(2.5); s, j, r = ask('GET', '/api/v1/live', cookie=me); o = j['status']['output']
    ok('live shows all of it', o['frequency_hz'] == 1e6 and o['drive_ma'] == 8 and o['enabled'] is False and j['led_blinks'], o)
    got = []
    for ma in (24, 8, 24, 8):
        ask('POST', '/api/v1/drive', {'ma': ma}, cookie=me); time.sleep(0.4); got.append(ask('GET', '/api/v1/live', cookie=me)[1]['status']['output']['drive_ma'])
    ok('quick changes show at once', got == [24, 8, 24, 8], got)
    for _ in range(20):
        a = ask('GET', '/api/v1/live', cookie=me)[1]['status']['last_alerts']
        if a: break
        time.sleep(1)
    ok('alerts are listed without the part http', a, a)
    ask('POST', '/api/v1/output', {'on': True}, cookie=me); ask('POST', '/api/v1/blink', {'on': False}, cookie=me); ask('POST', '/api/v1/frequency', {'frequency': '10M'}, cookie=me)
    for u, b in [('frequency', {'frequency': '--plan'}), ('frequency', {'frequency': '-y'}), ('frequency', {'frequency': ''}), ('frequency', {}), ('frequency', {'frequency': '9G'}),
                 ('drive', {'ma': 9}), ('drive', {'ma': '8 --x'}), ('output', {'on': 'maybe'}), ('output', '{"on":true'), ('output', '[1]'), ('output', '{"on":true,"on":false}'), ('output', ''), ('blink', '{"on":{"a":true}}')]:
        s, j, r = ask('POST', '/api/v1/' + u, b, cookie=me); ok('refused: %s %s' % (u, b), s == 400 and not j['ok'], (s, j))
    for u in ['reg', 'login/', 'live/..', '../live', 'save', 'load', 'diag', '%6cive']: ok('no such thing: ' + u, ask('POST', '/api/v1/' + u, {}, cookie=me)[0] == 404 and ask('GET', '/api/v1/' + u, cookie=me)[0] == 404)
    s, j, r = ask('GET', '/api/v1/history?seconds=900', cookie=me)
    ok('history', s == 200 and j['step_s'] >= 1 and len(j['rows']) > 5 and len(j['rows'][0]) == len(j['columns']), str(j)[:300])
    for q in ['59', '-1', 'x', '158000001', '99999999999999999999']: ok('history of %s s' % q, ask('GET', '/api/v1/history?seconds=' + q, cookie=me)[0] == 400)
    ok('five years', ask('GET', '/api/v1/history?seconds=157680000', cookie=me)[0] == 200)
    s, j, r = ask('GET', '/api/v1/events', cookie=me); t = ' | '.join(e['text'] for e in j['events'])
    ok('events, with the login and the changes', 'login from 127.0.0.1' in t and 'output switched off' in t and 'frequency set to 1' in t, t)
    ok('HEAD has no body', ask('HEAD', '/')[1] == '')
    ok('PUT is refused', ask('PUT', '/api/v1/output', {'on': True}, cookie=me)[0] == 405)
    L = 'Host: 127.0.0.1\r\n'
    for what, d, want in [('no Host', 'GET / HTTP/1.1\r\n\r\n', '400'), ('two Hosts', 'GET / HTTP/1.1\r\n' + L + L + '\r\n', '400'), ('rubbish', '\x00\x01\x02\r\n\r\n', '400'),
                          ('chunked', 'POST /api/v1/login HTTP/1.1\r\n' + L + 'Transfer-Encoding: chunked\r\n\r\n0\r\n\r\n', '400'), ('two lengths', 'POST / HTTP/1.1\r\n' + L + 'Content-Length: 1\r\nContent-Length: 2\r\n\r\nab', '400'),
                          ('length -1', 'POST / HTTP/1.1\r\n' + L + 'Content-Length: -1\r\n\r\n', '400'), ('too long a body', 'POST /api/v1/login HTTP/1.1\r\n' + L + 'Content-Length: 99999\r\n\r\n', '413'),
                          ('endless header', 'GET / HTTP/1.1\r\n' + L + 'X: ' + 'a' * 17000, '431'), ('a NUL in it', 'GET /\x00 HTTP/1.1\r\n' + L + '\r\n', '400')]:
        t = raw(d.encode('latin-1')); ok('raw: ' + what, t.startswith('HTTP/1.1 ' + want), t[:60])
    idle = [socket.create_connection(('127.0.0.1', PORT), 5) for _ in range(40)]; time.sleep(0.6)
    ok('40 silent connections do not block it', ask('GET', '/api/v1/live', cookie=me)[0] == 200)
    for c in idle: c.close()
    slow = socket.create_connection(('127.0.0.1', PORT), 5); slow.sendall(b'GET / HT'); time.sleep(6); slow.settimeout(3)
    try: gone = slow.recv(10) == b''
    except socket.timeout: gone = False
    except OSError: gone = True
    ok('half a request is dropped after 5 s', gone)
    ok('the service still runs', svc.poll() is None)
    ok('logout', ask('POST', '/api/v1/logout', {}, cookie=me)[0] == 200 and ask('GET', '/api/v1/live', cookie=me)[0] == 401)
    codes = [ask('POST', '/api/v1/login', {'password': 'wrong%d-password' % i})[0] for i in range(7)]
    ok('after 5 wrong ones it waits', codes == [401] * 5 + [429] * 2, codes)
    ok('even for the right one', ask('POST', '/api/v1/login', {'password': PW})[0] == 429)
    def log_in(who, pw=PW): return ask('POST', '/api/v1/login', {'password': pw}, {'X-Forwarded-For': who})[0]
    ok('another visitor of the proxy is not locked', log_in('203.0.113.7') == 200)
    ok('only the last address counts', log_in('198.51.100.1, 127.0.0.1') == 429)
    s, j, r = ask('POST', '/api/v1/login', {'password': PW, 'token': True}, {'Host': 'gpsdo.example', 'Origin': 'https://gpsdo.example', 'X-Forwarded-Proto': 'https', 'X-Forwarded-For': '203.0.113.7'})
    ok('the name of web_host works, as behind a proxy', s == 200, j)
    ok('a name that only begins like it does not', ask('GET', '/', head={'Host': 'gpsdo.example.evil.example'})[0] == 403)
    many = [log_in('10.1.%d.%d' % (i // 200, i % 200 + 1), 'guess-%d-password' % i) for i in range(60)]
    ok('many addresses do not get around the limit', many[-1] == 429 and many.count(401) <= 42, (many.count(401), many[-1]))
    ok('who logged in before still can', log_in('203.0.113.7') == 200)
    ok('and the first is still locked', ask('POST', '/api/v1/login', {'password': PW})[0] == 429)
    t = cmd('events').stdout; ok('it is an event', t.count('many wrong passwords') == 1 and '5 wrong passwords from 127.0.0.1' in t, t[-600:])
    r = cmd('web-password', text='another-one\nanother-one\n'); time.sleep(6.5)
    ok('a new password ends every login', ask('GET', '/api/v1/live', cookie=me)[0] == 401)
    odd = "Tom&Jerry's \u00e9 \U0001f600 \\ pw"
    subprocess.run([cli, 'web-password'], env=env, input=(odd + '\n' + odd + '\n').encode(), timeout=60); time.sleep(6.5)
    s, j, r = ask('POST', '/api/v1/login', {'password': odd}, {'X-Forwarded-For': '203.0.113.7'}); ok('a password with escapes in JSON', s == 200, (s, j))
    s = ask('POST', '/api/v1/login', json.dumps({'password': odd}, ensure_ascii=False).encode(), {'X-Forwarded-For': '203.0.113.7'})[0]; ok('and without', s == 200, s)
    for e in ['\\u0000', '\\ud83d', '\\udc00', '\\u12', '\\x', '\\']: ok('refused: %s in JSON' % e, ask('POST', '/api/v1/login', '{"password":"%s"}' % e, {'X-Forwarded-For': '203.0.113.7'})[0] == 400)
    if '--lan' in sys.argv:                            # only where the network is this computer's own (no-device.sh)
        r = cmd('web-password', '--lan', text=PW + '\n' + PW + '\n'); ok('with --lan', r.returncode == 0 and 'http://' in r.stdout, r.stdout); time.sleep(6.5); there()
        for h, want in [('192.0.2.10:10114', 200), ('raspberrypi.local', 200), ('gpsdo-pi', 200), ('gpsdo.lan:10114', 200), ('[fd00::1]:10114', 200), ('gpsdo.example', 200),
                        ('evil.example', 403), ('192.0.2.10.evil.example', 403), ('999.0.2.10', 403), ('local', 200), ('evil.local.example', 403), ('.local', 403)]:
            s = ask('GET', '/', head={'Host': h})[0]; ok('with --lan: Host %s: %d' % (h, want), s == want, s)
    if '--keep' in sys.argv:
        cmd('web-password', text=PW + '\n' + PW + '\n'); print('running on http://127.0.0.1:%d/, password %s' % (PORT, PW), flush=True)
        while not (work / 'stop').exists(): time.sleep(1)
    r = cmd('web-password', 'off'); ok('off', r.returncode == 0); time.sleep(6)
    ok('the port is closed again', not there(1))
finally:
    svc.terminate(); svc.wait(20); log.close()
t = (work / 'service.txt').read_text(); ok('the password is nowhere in the output', PW not in t and 'another-one' not in t)
print(t); print('%d checks, %d failed\nRESULT: %s' % (n, bad, 'FAIL' if bad else 'PASS')); sys.exit(bad != 0)
