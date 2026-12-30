#!/usr/bin/env python3
"""web-shots.py CLI WORKDIR OUTDIR [PAGE...] - pictures of the web app for brochures and guides.
Starts the service with the simulator and a made-up history on 127.0.0.1 only, logs in with a test password in headless Edge
and saves PNGs. WORKDIR must be new. Give a few pages at a time (home, phone, ...): headless Edge can stop answering in a long run. Needs Microsoft Edge; no other packages."""
import base64, json, math, os, pathlib, random, socket, struct, subprocess, sys, time, urllib.request
cli, work, out = os.path.abspath(sys.argv[1]), pathlib.Path(sys.argv[2]).resolve(), pathlib.Path(sys.argv[3]).resolve()
work.mkdir(parents=True); out.mkdir(parents=True, exist_ok=True)
hist = work / 'hist'; hist.mkdir()
PORT, DBG, PW = 18641, 18642, 'test-password'
env = dict(os.environ, GPSDO_SIM='1', GPSDO_SIM_CHANNEL='shots%d' % os.getpid(), GPSDO_DATA_DIR=str(work / 'data'), GPSDO_SIM_ACQUIRE='4', TMP=str(work), TEMP=str(work))

rnd = random.Random(5); now = int(time.time())
def sample(t, step, lost):
    d = 2 * math.pi * t / 86400
    used, seen = 9 + 2 * math.sin(2 * d) + rnd.gauss(0, .2), 14 + 2.5 * math.sin(2 * d) + rnd.gauss(0, .2)
    gps, glo, gal = 38 + 2 * math.sin(d) + rnd.gauss(0, .3), 34 + 2 * math.sin(d + 1) + rnd.gauss(0, .3), 40 + 2 * math.sin(d + 2) + rnd.gauss(0, .3)
    drift = -40 + 25 * math.sin(d) + rnd.gauss(0, 1.5)
    # utc n gps_lost pll_lost holdover | have time startup edges | best avg drift | used seen | C/N0 of 7 systems | altitude, losses, position
    return struct.pack('<5I4B5f7ff2H2d', t, step, lost, lost, lost, 1, 1, 0, 0x80, 46 + rnd.gauss(0, .5), 37 + rnd.gauss(0, .4), drift, used, seen,
                       gps, glo, gal, 0, 0, 0, 0, 46 + rnd.gauss(0, .4), 1 if lost else 0, 1 if lost else 0, 51.4779 + rnd.gauss(0, 6e-6), -.00147 + rnd.gauss(0, 9e-6))
data = b'LBEHIST1' + struct.pack('<3I', 96, 248, 4)
for step, cap in ((1, 3600), (10, 8640), (300, 8640), (3600, 9000)):
    last = now // step * step - step
    if step == 300: losses = [last - step * (cap - 1 - i) for i in (3000, 6500)]                   # the same two losses in the averages of an hour
    rows = [sample(t, step, 45 if step == 300 and t in losses or step == 3600 and any(t <= x < t + 3600 for x in losses) else 0)
            for t in (last - step * (cap - 1 - i) for i in range(cap))]
    data += struct.pack('<3I', step, len(rows), 0) + bytes(248) + b''.join(rows)
(hist / 'history.bin').write_bytes(data)

subprocess.run([cli, 'web-password'], env=env, input=PW + '\n' + PW + '\n', capture_output=True, text=True, timeout=60)
serve = subprocess.Popen([cli, 'serve', '--web', str(PORT), '--history', str(hist), '--http', 'off', '--nmea', 'off'], env=env, stdin=subprocess.PIPE, stdout=open(work / 'serve.txt', 'w'), stderr=subprocess.STDOUT)
edge = next(p for p in (r'C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe', r'C:\Program Files\Microsoft\Edge\Application\msedge.exe') if os.path.exists(p))
view = subprocess.Popen([edge, '--headless=new', '--disable-gpu', '--no-first-run', '--remote-debugging-port=%d' % DBG, '--remote-allow-origins=*', '--user-data-dir=' + str(work / 'edge'), 'about:blank'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

class Page:                                    # the few pieces of WebSocket and DevTools that are needed
    def __init__(s):
        for _ in range(60):
            try: t = [x for x in json.load(urllib.request.urlopen('http://127.0.0.1:%d/json' % DBG)) if x['type'] == 'page'][0]; break
            except (OSError, IndexError): time.sleep(.5)
        s.k = socket.create_connection(('127.0.0.1', DBG), 60); s.n = 0
        s.k.sendall(('GET %s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n' % (t['webSocketDebuggerUrl'].split(str(DBG), 1)[1], DBG, base64.b64encode(os.urandom(16)).decode())).encode())
        h = b''
        while not h.endswith(b'\r\n\r\n'): h += s.k.recv(1)
    def get(s, n):
        b = b''
        while len(b) < n: b += s.k.recv(n - len(b))
        return b
    def do(s, m, **a):
        s.n += 1; b = json.dumps(dict(id=s.n, method=m, params=a)).encode(); mask = os.urandom(4)
        s.k.sendall(b'\x81' + (bytes([128 | len(b)]) if len(b) < 126 else b'\xfe' + struct.pack('>H', len(b))) + mask + bytes(c ^ mask[i & 3] for i, c in enumerate(b)))
        while True:
            t = b''
            while True:
                f, l = s.get(2); l &= 127
                l = struct.unpack('>H', s.get(2))[0] if l == 126 else struct.unpack('>Q', s.get(8))[0] if l == 127 else l
                t += s.get(l)
                if f & 128: break
            j = json.loads(t)
            if j.get('id') == s.n: return j.get('result', j)
    def js(s, code): return s.do('Runtime.evaluate', expression='(async()=>{%s})()' % code, awaitPromise=True, returnByValue=True).get('result', {}).get('value')
    def size(s, w, h, scale=2, phone=False): s.do('Emulation.setDeviceMetricsOverride', width=w, height=h, deviceScaleFactor=scale, mobile=phone)
    def shot(s, name): s.do('Page.bringToFront'); (out / (name + '.png')).write_bytes(base64.b64decode(s.do('Page.captureScreenshot', format='png')['data'])); print(name)
try:
    p = Page(); p.size(1240, 800); time.sleep(6)
    p.do('Page.navigate', url='http://127.0.0.1:%d/' % PORT); time.sleep(3); p.shot('web-login')
    print('login', p.js("return (await fetch('api/v1/login',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({password:'%s'})})).status" % PW))
    p.do('Page.reload'); time.sleep(8)
    want = sys.argv[4:]
    for name, h in (('home', 900), ('dashboard', 1180), ('stability', 1000), ('sats', 900), ('freq', 900), ('events', 700), ('settings', 900), ('sky', 900), ('history', 900),
                    ('position', 900), ('xy', 900), ('nmea', 900), ('automation', 1000), ('alerts', 1000), ('ntp', 1000), ('terminal', 900), ('help', 900), ('about', 900)):
        if want and name not in want: continue
        p.size(1240, h); p.js("location.hash='%s'" % (name)); time.sleep(5)
        p.js("const s=[...document.querySelectorAll('section:not([hidden]) select')].find(x=>[...x.options].some(o=>o.text==='24 hours')); if(s){s.value=[...s.options].find(o=>o.text==='24 hours').value;s.dispatchEvent(new Event('change'))}"); time.sleep(3)
        if name == 'freq': p.js("oufreq.value='28.8M';ouff.requestSubmit()"); time.sleep(3)
        if name == 'terminal':
            for c, w in (('plans 10M', 5), ('presets', 5)): p.js("ouin.value='%s';ouform.requestSubmit()" % c); time.sleep(w)
        if name == 'sky' and want: time.sleep(150)               # trails need time
        p.shot('web-' + name)
    if not want or 'phone' in want: p.size(390, 844, 2, True); p.js("location.hash='home'"); time.sleep(5); p.shot('web-phone')
finally:
    view.kill(); serve.kill()
