#!/usr/bin/env python3
"""lock-test.py CLI WORKDIR - since when the PLL is locked: the service's status, also after it was started again. Simulator only.
WORKDIR must be new. Linux (the service is ended with SIGTERM, so it saves its history); on the Pi inside phase5/no-device.sh."""
import json, os, pathlib, signal, subprocess, sys, time, urllib.request
cli, work, bad = os.path.abspath(sys.argv[1]), pathlib.Path(sys.argv[2]).resolve(), 0
work.mkdir(parents=True)
PORT = 18131
base = dict(os.environ, GPSDO_SIM='1', GPSDO_SIM_CHANNEL='lock%d' % os.getpid(), GPSDO_DATA_DIR=str(work / 'data'), TMPDIR=str(work))
def ok(what, right, more=''):
    global bad
    bad += not right
    print(('ok    ' if right else 'FAIL  ') + what + ' [%s]' % (more,), flush=True)
def start(hist, **more):
    p = subprocess.Popen([cli, 'serve', '--http', str(PORT), '--history', str(work / hist)], env=dict(base, **more), stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)
    return p
def pll(secs=20, want=lambda j: j.get('locked')):
    for _ in range(secs * 2):
        try:
            j = json.load(urllib.request.urlopen('http://127.0.0.1:%d/status' % PORT, timeout=5))['pll']
            if want(j): return j
        except OSError: pass
        time.sleep(0.5)
    return {}
def stop(p): p.send_signal(signal.SIGTERM); p.wait(30)
t0 = time.time()
p = start('a'); first = pll(); t1 = time.time()
ok('the lock was seen: exact', first.get('since_is') == 'exact' and t0 - 1 <= first['locked_since_unix'] <= t1 + 1, first)
ok('date, epoch and duration agree', time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime(first['locked_since_unix'])) == first['locked_since'] and abs(time.time() - first['locked_since_unix'] - first['locked_for_s']) < 3)
time.sleep(8); again = pll()
ok('the start does not move', again.get('locked_since') == first['locked_since'], again)
m = urllib.request.urlopen('http://127.0.0.1:%d/metrics' % PORT, timeout=5).read().decode()
ok('it is in the metrics', 'gpsdo_pll_locked_since_seconds %d' % first['locked_since_unix'] in m)
stop(p)
p = start('a', GPSDO_SIM_AGE='60'); time.sleep(6); j = pll()
ok('after a restart, from the history: the same start', j.get('since_is') == 'exact' and abs(j['locked_since_unix'] - first['locked_since_unix']) <= 2, j)
stop(p); t2 = time.time()
p = start('b', GPSDO_SIM_AGE='60'); j = pll()
ok('without a history: at least since the program started', j.get('since_is') == 'at least' and t2 - 1 <= j['locked_since_unix'] <= time.time(), j)
stop(p)
p = start('c', GPSDO_SIM_FAULT='8,6'); a = pll(); u = pll(30, lambda j: j.get('locked') is False and j)
ok('while it is not locked there is no start', u == {'locked': False}, u)
b = pll(30); ok('a new lock has a new start', b.get('locked_since_unix', 0) >= a['locked_since_unix'] + 5, (a.get('locked_since'), b.get('locked_since')))
stop(p)
print('RESULT: %s' % ('FAIL' if bad else 'PASS')); sys.exit(bad != 0)
