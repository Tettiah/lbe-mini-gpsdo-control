#!/usr/bin/env python3
"""late-answer-test.py CLI WORKDIR - commands beside a service whose question is answered after 7 s, and the clock in "live".
Simulator only. WORKDIR must be new. The part with output and drive needs a pseudo terminal (Linux, or Python of MSYS2)."""
import json, os, pathlib, subprocess, sys, time, urllib.request
cli, work = os.path.abspath(sys.argv[1]), pathlib.Path(sys.argv[2]).resolve(); work.mkdir(parents=True)
PORT, PW, bad = int(os.environ.get('WEB_TEST_PORT', '18671')), 'test-password', 0
env = dict(os.environ, GPSDO_SIM='1', GPSDO_SIM_CHANNEL='late%d' % os.getpid(), GPSDO_DATA_DIR=str(work / 'data'), GPSDO_SIM_ACQUIRE='2', TMP=str(work), TEMP=str(work))
def ok(what, good, more=''):
    global bad; bad += not good; print('ok  ' if good else 'FAIL', what, '' if good else more)
def run(*a, **k): return subprocess.run([cli, *a], env=env, cwd=work, capture_output=True, text=True, timeout=60, **k)
def info(): return run('info').stdout
def slow_pipe(*a, answer='y\n', wait=7):
    p = subprocess.Popen([cli, *a], env=env, cwd=work, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    time.sleep(wait); p.stdin.write(answer); p.stdin.close(); t = p.stdout.read(); return p.wait(30), t
def slow_tty(*a, answer=b'y\n', wait=7):
    import pty
    pid, fd = pty.fork()
    if not pid: os.chdir(work); os.execve(cli, [cli, *a], env)
    t = b''; time.sleep(wait); os.write(fd, answer)
    while True:
        try: b = os.read(fd, 4096)
        except OSError: break
        if not b: break
        t += b
    return os.waitstatus_to_exitcode(os.waitpid(pid, 0)[1]), t.decode(errors='replace')
run('web-password', input=PW + '\n' + PW + '\n')
serve = subprocess.Popen([cli, 'serve', '--web', str(PORT), '--http', 'off', '--nmea', 'off'], env=env, stdin=subprocess.PIPE, stdout=open(work / 'serve.txt', 'w'), stderr=subprocess.STDOUT)
try:
    time.sleep(4)
    if serve.poll() is not None: sys.exit('the service did not start: ' + (work / 'serve.txt').read_text())
    (work / 'a.ini').write_text('old\n')
    rc, t = slow_pipe('save', 'a.ini'); ok('save, yes after 7 s: saved', rc == 0 and 'frequency=' in (work / 'a.ini').read_text(), (rc, t)); ok('save: asked once', t.count('[y/N]') == 1, t)
    (work / 'a.ini').write_text('old\n')
    rc, t = slow_pipe('save', 'a.ini', answer='n\n'); ok('save, no after 7 s: file kept', rc == 1 and (work / 'a.ini').read_text() == 'old\n', (rc, t))
    rc, t = slow_pipe('save', 'a.ini', wait=22); ok('save, yes after 22 s: saved', rc == 0 and 'frequency=' in (work / 'a.ini').read_text(), (rc, t))
    try: import pty
    except ImportError: print('skip output and drive: no pseudo terminal here')
    else:
        run('drive', '32'); run('output', 'on')              # the simulator keeps its settings between runs
        rc, t = slow_tty('output', 'off'); ok('output off, yes after 7 s: off, asked once', rc == 0 and 'disabled' in info() and t.count('[y/N]') == 1, (rc, t))
        rc, t = slow_tty('drive', '16', answer=b'n\n'); ok('drive 16, no after 7 s: unchanged', rc == 1 and 'drive 32' in info(), (rc, t, info()))
        rc, t = slow_tty('drive', '16'); ok('drive 16, yes after 7 s: 16 mA', rc == 0 and 'drive 16' in info(), (rc, t, info()))
        rc, t = slow_tty('drive', '8', wait=.7); ok('drive 8, yes at once: 8 mA', rc == 0 and 'drive 8' in info(), (rc, t))
    def api(p, body=None, tok=None):
        h = {'Content-Type': 'application/json'}; h.update({'Authorization': 'Bearer ' + tok} if tok else {})
        return json.load(urllib.request.urlopen(urllib.request.Request('http://127.0.0.1:%d/api/v1/%s' % (PORT, p), json.dumps(body).encode() if body else None, h), timeout=20))
    tok, v = api('login', {'password': PW, 'token': True})['token'], None
    j = api('live', tok=tok); want = os.environ.get('WEB_TEST_BUILD', j['status']['version']); ok('live has the version of the package', j['build'] == want and j['platform'] and j['released'], (j['build'], want))
    for _ in range(25):
        v = api('live', tok=tok)['status']['time']['computer_offset_ms']
        if v is not None: break
        time.sleep(1)
    ok('live: time.computer_offset_ms is a number', isinstance(v, (int, float)), v)
finally:
    serve.kill(); serve.wait()
print('RESULT:', 'FAIL' if bad else 'PASS'); sys.exit(bool(bad))
