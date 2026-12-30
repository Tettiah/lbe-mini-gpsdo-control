#!/usr/bin/env python3
"""device-edge-test.py CLI WORKDIR - several devices on one computer, the awkward moments: commands on their way during a change, a
chosen device that cannot be opened, whose the saved history is, reports and logs of each. Simulator only, 127.0.0.1 only, ports 18543
to 18545. WORKDIR must be new."""
import http.client, json, os, pathlib, shutil, socket, subprocess, sys, threading, time
cli, work = os.path.abspath(sys.argv[1]), pathlib.Path(sys.argv[2]).resolve()
work.mkdir(parents=True)
data, hist, gone = work / 'data', work / 'hist', work / 'gone.txt'
busy = work / 'busy.txt'
data.mkdir(); (data / 'profiles').mkdir()
env = dict(os.environ, GPSDO_SIM='1', GPSDO_SIM_CHANNEL='dee%d' % os.getpid(), GPSDO_SIM_DEVICES='2', GPSDO_SIM_UNPLUGGED=str(gone), GPSDO_SIM_BUSY=str(busy),
           GPSDO_DATA_DIR=str(data), TMP=str(work), TEMP=str(work), TMPDIR=str(work))
PORT, NMEA, HTTP = 18543, 18544, 18545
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
    (work / 'service.conf').write_text('web=%d\nhttp=off\nnmea=off\nhistory=%s\n' % (PORT, 'off' if 'history=off' in conf else str(hist)) + conf.replace('history=off\n', ''))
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
def later(wait, f, box):
    time.sleep(wait)
    try: box.append(f())
    except (OSError, http.client.HTTPException) as e: box.append((0, str(e)))        # the web app is off for a moment: refused as well
try:
    # ---- a web command that comes while the service changes over
    start()
    wrong, told, done = [], 0, 0
    for i in range(16):
        a, b = ('SIM0001', 'SIM0002') if i % 2 == 0 else ('SIM0002', 'SIM0001')
        other, box = sim(2 if b == 'SIM0002' else 1), []
        t = threading.Thread(target=later, args=(i * .02, lambda: post('run', {'command': 'set %dM' % (6 + i), 'yes': True}, X_LBE_Device=a), box)); 
        post('device', {'serial': b}); t.start(); t.join(); until(lambda: now() == b); time.sleep(1.2)
        s, j = box[0]
        if s in (0, 409): told += 1
        if sim(2 if b == 'SIM0002' else 1) != other: wrong.append((i, s, j))
        if s == 200:
            q = until(lambda: [x for x in get('jobs')['jobs'] if x['id'] == j['job'] and not x['running']]) if 'job' in j else None
            done += 1
    print('      (16 commands during a change: %d refused, %d accepted)' % (told, done))
    ok('no web command reached the device it was not meant for', not wrong, wrong)
    ok('the commands were refused while the service changes over', told > 0)
    # ---- a command of the command line: greeted by the one, it never goes to the other. One that comes when the first has gone
    #      already means whatever the service has, as always; -s names the device
    wrong, words = [], []
    for i in range(16):
        if now() != 'SIM0001': to('SIM0001')
        cmd('output', 'on', '-y') if i == 0 else None
        two, box = sim(2), []
        t = threading.Thread(target=later, args=(i * .03, lambda: cmd('drive', '16' if i % 2 else '24', '-y', *(['-s', 'SIM0001'] if i > 3 else [])), box))
        post('device', {'serial': 'SIM0002'}); t.start(); t.join(); until(lambda: now() == 'SIM0002')
        r = box[0]; words.append((r.returncode, (r.stdout + r.stderr).strip()[-120:]))
        if sim(2) != two: wrong.append((i, words[-1]))
    print('      (16 commands of the command line: %d ended with an error, %d done)' % (sum(w[0] != 0 for w in words), sum(w[0] == 0 for w in words)))
    ok('at least one of them is told so', any('another device now' in w[1] for w in words), words[:4])
    ok('a command during a change is not carried out on the other device', not wrong, wrong)
    stop()
    # ---- the chosen one is back, but cannot be opened
    ok('SIM0002 is chosen', 'device=SIM0002' in (data / 'web-device.conf').read_text())
    gone.write_text('SIM0002'); start('nmea=%d\n' % NMEA)
    ok('SIM0001 stands in', now() == 'SIM0001')
    busy.write_text('SIM0002'); gone.unlink()
    c = socket.create_connection(('127.0.0.1', NMEA), 3); c.settimeout(5); end, lost = time.time() + 14, False
    while time.time() < end and not lost:
        try: lost = c.recv(4000) == b''
        except OSError: lost = True
    c.close()
    ok('another program has it: the service goes on undisturbed', not lost and now() == 'SIM0001' and get('devices')['missing'] == 'SIM0002')
    ok('without a word every few seconds', events().count('cannot be opened') == 0, events())
    busy.unlink()
    ok('once it is free: over to it', until(lambda: now() == 'SIM0002', 25))
    # ---- the stand-in is kept
    stop(); gone.write_text('SIM0002'); start()
    ok('SIM0001 stands in again', get('devices')['missing'] == 'SIM0002')
    ok('a profile needs a serial number then', get('devices')['several'] is True and get('devices')['kept'] is True)
    s, j = post('device', {'serial': 'SIM0001'})
    ok('it can be made the chosen one', s == 200 and until(lambda: now() == 'SIM0001' and get('devices')['missing'] == ''), (s, j))
    ok('that is kept', 'device=SIM0001' in (data / 'web-device.conf').read_text())
    gone.unlink(); time.sleep(7)
    ok('and SIM0002 is not taken when it is back', now() == 'SIM0001')
    # ---- clear history while the history is off
    to('SIM0002'); time.sleep(3); to('SIM0001'); time.sleep(3)
    a, b = hist / 'history.bin', hist / 'device-SIM0002' / 'history.bin'
    ok('both have a file', until(lambda: a.exists() and b.exists()))
    ok('the history off', post('settings', {'history': 'off'})[0] == 200); time.sleep(2)
    to('SIM0002'); s, j = post('history-clear', {'sure': True})
    ok('clear with SIM0002 in use: only its file is gone', s == 200 and a.exists() and not b.exists(), (s, j, a.exists(), b.exists()))
    ok('again: there is none', 'no saved history' in str(post('history-clear', {'sure': True})[1]))
    to('SIM0001'); s, j = post('history-clear', {'sure': True})
    ok('clear with SIM0001: its own', s == 200 and not a.exists(), (s, j))
    stop()
    # ---- a folder that is not there at the start
    (data / 'web-settings.conf').unlink(missing_ok=True); shutil.rmtree(hist); hist.write_text('a file is in the way')
    start(); ok('without its folder the service starts', now() == 'SIM0001'); to('SIM0002'); time.sleep(1)
    hist.unlink(); hist.mkdir(); (hist / 'history-device.txt').write_text('SIM0001\n')
    to('SIM0001'); to('SIM0002'); time.sleep(3); to('SIM0001')
    ok('SIM0002 has not written into the folder of SIM0001', (hist / 'device-SIM0002' / 'history.bin').exists() and (hist / 'history-device.txt').read_text().strip() == 'SIM0001', os.listdir(hist))
    stop(); (hist / 'history-device.txt').write_text(''); size = (hist / 'history.bin').stat().st_size, (hist / 'history.bin').stat().st_mtime
    start(); time.sleep(4); to('SIM0002'); to('SIM0001'); stop()
    ok('not known whose it is: nothing is written', ((hist / 'history.bin').stat().st_size, (hist / 'history.bin').stat().st_mtime) == size)
    # ---- a history from before there were notes
    (hist / 'history-device.txt').unlink(); (data / 'web-device.conf').unlink(missing_ok=True); shutil.rmtree(hist / 'device-SIM0002')
    start(); time.sleep(3); to('SIM0002'); stop()
    ok('an old history is given to nobody while there are two', (hist / 'device-SIM0001').is_dir() and (hist / 'history-device.txt').read_text().strip() == '?' and (hist / 'history.bin').stat().st_size == size[0], os.listdir(hist))
    r = cmd('report', '--period', 'week', '--history', str(hist), '-s', 'SIM0002')
    ok('a report does not take it for that of a device', r.returncode == 1 and 'device-SIM0002' in r.stderr, r.stdout[:200] + r.stderr)
    (data / 'web-device.conf').unlink(); gone.write_text('SIM0002'); start(); time.sleep(3); stop(); gone.unlink()
    ok('nor does one that is alone later get it', (hist / 'history-device.txt').read_text().strip() == '?' and (hist / 'history.bin').stat().st_size == size[0], os.listdir(hist))
    (hist / 'history-device.txt').unlink()
    shutil.rmtree(hist / 'device-SIM0001'); (data / 'web-device.conf').unlink(missing_ok=True); start('serial=SIM0001\n'); time.sleep(3); stop()
    ok('but to the one that is named', (hist / 'history-device.txt').read_text().strip() == 'SIM0001')
    # ---- reports and the log
    (data / 'web-device.conf').unlink(missing_ok=True)
    start('log=%s\ninterval=1\n' % (work / 'gpsdo.csv')); time.sleep(3)
    s, j, right = to('SIM0002'); ok('over with a log', right); time.sleep(4)
    one, two = work / 'gpsdo.csv', work / 'gpsdo-SIM0002.csv'
    ok('the log of SIM0002 has a file of its own', until(two.exists) and one.exists(), os.listdir(work))
    rows = one.stat().st_size; time.sleep(3); ok('and the first one does not grow', one.stat().st_size == rows)
    to('SIM0001'); to('SIM0002'); stop()             # a change writes the history, the end of a killed service does not
    r = cmd('report', '--period', 'week', '--history', str(hist), '-s', 'SIM0002')
    ok('report -s: of that device', 'Device          SIM0002' in r.stdout, r.stdout[:300] + r.stderr)
    r = cmd('report', '--period', 'week', '--history', str(hist), '-s', 'SIM0001')
    ok('and of the other', 'Device          SIM0001' in r.stdout, r.stdout[:300] + r.stderr)
    r = cmd('report', '--period', 'week', '--history', str(hist))
    ok('without -s: the chosen one', 'Device          SIM0002' in r.stdout, r.stdout[:300] + r.stderr)
    r = cmd('report', '--period', 'week', '--history', str(hist), '-s', 'SIM0003')
    ok('one without a history', r.returncode == 1 and not (hist / 'device-SIM0003').exists(), r.stdout[:200] + r.stderr)
    ok('the letter case of the serial number does not matter', 'Device          SIM0002' in cmd('report', '--period', 'week', '--history', str(hist), '-s', 'sim0002').stdout)
    note = (hist / 'history-device.txt').read_text(); (hist / 'history-device.txt').write_text('')
    r = cmd('report', '--period', 'week', '--history', str(hist), '-s', 'SIM0002')
    ok('not known whose the history is: no report', r.returncode == 1 and 'not known' in r.stderr, r.stdout[:200] + r.stderr)
    (hist / 'history-device.txt').write_text('PI12345\n'); gone.write_text('SIM0002'); (data / 'web-device.conf').rename(data / 'kept.conf')
    r = cmd('report', '--period', 'week', '--history', str(hist))
    ok('a folder from another computer is read', 'Device          PI12345' in r.stdout, r.stdout[:200] + r.stderr)
    (data / 'kept.conf').rename(data / 'web-device.conf'); gone.unlink(); (hist / 'history-device.txt').write_text(note)
    # ---- serial= after a choice: the log goes on in the file of that device
    a, b = one.stat().st_size, two.stat().st_size
    start('log=%s\ninterval=1\nserial=SIM0002\n' % one); time.sleep(4); stop()
    ok('serial=: the log goes on in the right file', one.stat().st_size == a and two.stat().st_size > b, (a, one.stat().st_size, b, two.stat().st_size))
    ok('and the choice is still in the file', 'device=SIM0002' in (data / 'web-device.conf').read_text())
    # ---- a log that cannot be written does not take the web app away
    two.unlink(); two.mkdir(); (data / 'web-device.conf').write_text('device=SIM0001\nfirst=SIM0001\n')
    start('log=%s\ninterval=1\n' % one); s, j, right = to('SIM0002'); time.sleep(4)
    ok('the log of the other one cannot be written: the service goes on', right and svc.poll() is None and now() == 'SIM0002')
    ok('and says so', 'no log is written' in events(), events())
    ok('and one can go back', to('SIM0001')[2]); two.rmdir()
    # ---- profiles without a serial number: never into the one that happens to be there
    (data / 'profiles/seven.ini').write_text('# test\noutput=on\ndrive=8\nfrequency=7000000\n')
    stop(); (data / 'web-device.conf').unlink(); start('auto_connect=seven\n'); time.sleep(3); stop(); two_ = sim(2)
    gone.write_text('SIM0001'); start('auto_connect=seven\n'); time.sleep(4)
    ok('SIM0002 alone after a start with both: no profile for it', now() == 'SIM0002' and sim(2) == two_ and get('devices')['several'] is True, events())
    stop(); (data / 'web-device.conf').write_text('device=SIM0001\nfirst=SIM0001\n')
    at = time.strftime('%H:%M', time.localtime(time.time() + 75)); start('auto_time=%s\nauto_time_profile=seven\n' % at)
    post('device', {'serial': 'SIM0002'}); until(lambda: get('devices')['missing'] == ''); several = get('devices')['several']; time.sleep(85)
    ok('nor with the daily profile once it is kept', several is True and sim(2) == two_ and 'no serial number is given' in events(), (several, events()))
    # ---- which one was first is written down while it is known
    stop(); gone.unlink(); (data / 'web-device.conf').unlink(); (hist / 'history-device.txt').write_text('SIM0002\n')
    start('log=%s\ninterval=1\n' % one); ok('first as in the note of the history', now() == 'SIM0001' and 'first=SIM0002' in (data / 'web-device.conf').read_text()); stop()
    if os.name != 'nt' and os.getuid():
        (data / 'web-device.conf').write_text('device=SIM0002\nfirst=SIM0001\n'); os.chmod(data / 'web-device.conf', 0); start('history=off\n'); stop()
        os.chmod(data / 'web-device.conf', 0o600); ok('a choice that cannot be read once is not lost', 'device=SIM0002' in (data / 'web-device.conf').read_text())
    # ---- the chosen one is busy at the start
    busy.write_text('SIM0002'); (data / 'web-device.conf').write_text('device=SIM0002\nfirst=SIM0001\n'); start()
    ok('the chosen one is with another program at the start: the other one stands in', now() == 'SIM0001' and get('devices')['missing'] == 'SIM0002')
    busy.unlink(); ok('and is taken once it is free', until(lambda: now() == 'SIM0002', 20))
finally:
    try: stop()
    except Exception: pass
t = (work / 'service.log').read_text(errors='replace')
ok('nothing went wrong in the log', not any(q in t for q in ('Read error', 'has ended', 'ERROR: ')), t[-900:])
print('%d checks, %d bad' % (n, bad)); sys.exit(bool(bad))
