#!/usr/bin/env python3
"""output-pty.py <cli-posix> <new workdir> - the question before output and drive, in a pseudo terminal; tui --read-only.
Simulator only; run by output.sh with MSYS2's python3."""
import fcntl, os, select, struct, subprocess, sys, termios, time
CLI, W = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2])
for d in ('tmp', 'r', 'd'): os.makedirs(f'{W}/{d}', exist_ok=True)
os.chmod(f'{W}/r', 0o700)
if len(f'{W}/r/lbe-mini-gpsdo-control-sim-p.sock') > 107: sys.exit('FAIL   pty: the work folder has too long a name for a Unix socket')
ENV = dict(PATH='/usr/bin', GPSDO_SIM='1', GPSDO_SIM_CHANNEL='p', TMPDIR=W + '/tmp', XDG_RUNTIME_DIR=W + '/r', GPSDO_DATA_DIR=W + '/d',
           XDG_DATA_HOME=W + '/d', TERM='xterm', LANG='C.UTF-8')
def ok(what, good, detail=''): print(('ok     ' if good else 'FAIL   ') + 'pty: ' + what + ('' if good else f'  {detail!r}'), flush=True)
def term(args, steps, timeout=20):
    """steps: (text to wait for, keys to send); returns the output and the exit code."""
    m, s = os.openpty()
    fcntl.ioctl(m, termios.TIOCSWINSZ, struct.pack('HHHH', 30, 100, 0, 0))
    p = subprocess.Popen([CLI, '--sim'] + args, stdin=s, stdout=s, stderr=s, env=ENV, start_new_session=True)
    out, at, end, steps = b'', 0, time.time() + timeout, list(steps)
    while time.time() < end:
        if select.select([m], [], [], 0.1)[0]: out += os.read(m, 65536)
        elif p.poll() is not None: break
        if steps and steps[0][0] in out[at:]: at = len(out); time.sleep(0.2); os.write(m, steps.pop(0)[1])
    if p.poll() is None: p.kill(); out += b' TIMEOUT'
    p.wait(); os.close(s); os.close(m)
    return out, p.returncode
def info(): return subprocess.run([CLI, '--sim', 'info'], env=ENV, stdin=subprocess.DEVNULL, capture_output=True).stdout
def round_(where):
    o, rc = term(['output', 'off'], [(b'Turn the output OFF? [y/N]', b'n\n')]); ok(f'{where}: output asks, n', rc == 1 and b'Not changed.' in o and b'enabled' in info(), o)
    o, rc = term(['output', 'off'], [(b'[y/N]', b'\n')]); ok(f'{where}: Enter is no', rc == 1 and b'enabled' in info(), o)
    o, rc = term(['output', 'off'], [(b'[y/N]', b'y\n')]); ok(f'{where}: y', rc == 0 and o.count(b'[y/N]') == 1 and b'Output off, verified.' in o and b'disabled' in info(), o)
    o, rc = term(['output', 'on', '-y'], []); ok(f'{where}: -y is not asked', rc == 0 and b'[y/N]' not in o and b'enabled' in info(), o)
    o, rc = term(['drive', '8'], [(b'Set the drive to 8 mA (+6.4 dBm at 10 MHz)? [y/N]', b'y\n')]); ok(f'{where}: drive asks', rc == 0 and b'drive 8 mA' in info(), o)
    o, rc = term(['drive', '32', '-y'], []); ok(f'{where}: drive -y', rc == 0 and b'drive 32 mA' in info(), o)
    o, rc = term(['output', 'junk'], []); ok(f'{where}: a mistake is told before the question', rc == 2 and b'[y/N]' not in o, o)
    r = subprocess.run([CLI, '--sim', 'output', 'on'], env=ENV, stdin=subprocess.DEVNULL, capture_output=True); ok(f'{where}: no terminal, no question', r.returncode == 0 and b'[y/N]' not in r.stdout, r.stdout)
def serve(*a):
    p = subprocess.Popen([CLI, '--sim', 'serve', '--history', 'off', '-t', '40', *a], env=ENV, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    while True:
        l = p.stdout.readline()
        if b'Service ready' in l: return p
        if not l: sys.exit('FAIL   pty: the service does not start')
round_('direct')
p = serve(); round_('client'); p.terminate(); p.wait()
p = serve('--read-only')
o, rc = term(['output', 'off'], []); ok('a read-only service: refused without a question', rc == 1 and b'[y/N]' not in o and b'Read-only' in o, o)
p.terminate(); p.wait()
F2, F3, F10 = b'\x1bOQ', b'\x1bOR', b'\x1b[21~'
o, rc = term(['--read-only', 'tui'], [(b'F10', F2), (b'Read-only', b'output off\r'), (b'nothing was changed', b'set 28.8M\r'), (b'nothing was changed', F10)])
ok('tui --read-only: F2, output, set', rc == 0 and b'enabled' in info() and b'28800000' not in info(), o[-1500:])
o, rc = term(['tui'], [(b'32 mA', F2), (b'Turn the output OFF', b'y'), (b'verified', F3), (b'Set the drive to 8 mA', b'y'), (b'vendor', b'output on\r'), (b'Change the device', b'y'), (b'verified', F10)])
ok('tui: F2, F3 and a typed output, one question each', rc == 0 and b'enabled, drive 8 mA' in info() and b'Turn the output on?' not in o and b'(exit code' not in o, o[-1500:])
