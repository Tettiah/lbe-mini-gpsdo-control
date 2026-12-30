#!/usr/bin/env python3
"""power-test.py CLI WORKDIR [--keep] - power loss, a cut off service and a low supply voltage in the event log. Simulator only, 127.0.0.1 only.
WORKDIR must be new. --keep: the last run serves the web app (password: test-password) until a file "stop" is in WORKDIR."""
import datetime, os, pathlib, subprocess, sys, time
cli, work = os.path.abspath(sys.argv[1]), pathlib.Path(sys.argv[2]).resolve()
data = work / 'data'; data.mkdir(parents=True); alive = data / 'alive.txt'; bad = n = 0
env = dict(os.environ, GPSDO_SIM='1', GPSDO_SIM_CHANNEL='power%d' % os.getpid(), GPSDO_DATA_DIR=str(data), TMP=str(work), TEMP=str(work), TMPDIR=str(work))
def ok(what, right, more=''):
    global bad, n
    n += 1; bad += not right
    print(('ok    ' if right else 'FAIL  ') + what + (' [%s]' % (more,) if not right else ''), flush=True)
def start(boot, *a, **more): return subprocess.Popen([cli, 'serve', '--web', '18115', *a], env=dict(env, GPSDO_SIM_BOOT=boot, **more), stdout=log, stderr=log)
def log_text(): return subprocess.run([cli, 'events', '-n', '200'], env=env, capture_output=True, text=True, timeout=30).stdout
def wait(what, secs=25):
    end = time.time() + secs
    while time.time() < end:
        t = log_text()
        if what in t: return t
        time.sleep(1)
    return log_text()
def until(there, secs=25):
    end = time.time() + secs
    while time.time() < end and alive.exists() != there: time.sleep(.3)
    return alive.exists() == there
def clock(ago): return datetime.datetime.fromtimestamp(time.time() - ago, datetime.timezone.utc).strftime('%Y-%m-%d %H:%M')
log = open(work / 'service.txt', 'w'); p = None
try:
    p = start('first 100 1'); ok('a running service says so in alive.txt', until(True))
    t = log_text(); ok('a first start is no power loss', 'power' not in t, t)
    p.kill(); p.wait(); ok('a killed one leaves it', alive.exists())

    alive.write_text('%d first\n' % (time.time() - 7200)); a, b = clock(7200), clock(600)
    p = start('second 600 1'); t = wait('power was off'); ok('off with the power, from when to when', 'power was off from about %s to ' % a in t and b[11:15] in t.split('power was off')[1], t)
    time.sleep(3); ok('said once', log_text().count('power was off') == 1); p.kill(); p.wait()

    p = start('second 700 1'); t = wait('was cut off'); ok('the same start of the computer: only the service was cut off', 'service was cut off at about' in t and t.count('power was off') == 1, t); until(True); p.kill(); p.wait()
    p = start('third 60 0'); t = wait('went off'); ok('a restart that the power did not cause', 'computer went off without a shutdown' in t, t); until(True); p.kill(); p.wait()
    alive.write_text(''); p = start('fourth 60 1'); t = wait('power was off until'); ok('an empty file: no time of the end', 'power was off until about' in t, t); until(True); p.kill(); p.wait()

    before = log_text().count('off'); p = start('fourth 80 1', '-t', '12')
    p.wait(40); ok('an orderly stop removes the file', not alive.exists()); cuts = log_text().count('off')
    p = start('fifth 60 1', GPSDO_SIM_SUPPLY_LOW='4'); t = wait('supply voltage normal'); ok('a restart after it is no power loss', t.count('off') == cuts, t)
    ok('low voltage, and its end', t.count('supply voltage too low') == 1 and t.count('supply voltage normal again after ') == 1, t)
    if '--keep' in sys.argv:
        subprocess.run([cli, 'web-password'], env=env, input='test-password\ntest-password\n', text=True, timeout=60); print('running on http://127.0.0.1:18115/', flush=True)
        while not (work / 'stop').exists(): time.sleep(1)
finally:
    if p and p.poll() is None: p.kill(); p.wait()
    log.close()
print('%d checks, %d failed\nRESULT: %s' % (n, bad, 'FAIL' if bad else 'PASS')); sys.exit(bad != 0)
