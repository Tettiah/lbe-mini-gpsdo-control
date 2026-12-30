#!/usr/bin/env python3
"""output-math.py <output-tool> [COUNT [SEED]] - the plans for fractions and periods against exact rational arithmetic.

Everything is worked out a second time here with Fraction, from the rules of the device and not from the program: the typed
text's value, each plan's frequency (gps_hz * N2 / N1), the dividers' limits, which GPS references have a plan at all and with
which lowest oscillator frequency, the order, and that no value on the typed grid between the asked and the chosen one has a
plan. Prints what fails and one line at the end; exit code 1 then."""
import os, random, subprocess, sys
from fractions import Fraction as F

TOOL, COUNT, SEED = sys.argv[1], int(sys.argv[2]) if len(sys.argv) > 2 else 400, int(sys.argv[3]) if len(sys.argv) > 3 else 1
random.seed(SEED)
sys.stdout.reconfigure(encoding='utf-8')
WIN = {1: (4850000000, 5670000000, 50000, 990000), 2: (4200000000, 6500000000, 20000, 2000000)}
LS, NMAX = 1 << 20, 11 << 20
bad = 0
def fail(s):
    global bad
    bad += 1
    if bad < 20: print('FAIL ', s)

def split(n): return any(n % h == 0 and n // h >= 2 and n // h % 2 == 0 and n // h <= LS for h in range(4, 12))
def factors(n):
    f, p = {}, 2
    while p * p <= n:
        while n % p == 0: f[p] = f.get(p, 0) + 1; n //= p
        p += 1 if p == 2 else 2
    if n > 1: f[n] = f.get(n, 0) + 1
    return f
def divisors(n):
    d = [1]
    for p, k in factors(n).items(): d = [x * p ** i for x in d for i in range(k + 1)]
    return d
def plans(f, w):
    """{gps_hz: lowest Fosc} of every plan for exactly f: Fosc = P * n, N1 = Q * n, and gps_hz * N2 = Fosc."""
    lo, hi, glo, ghi = WIN[w]
    P, Q, out = f.numerator, f.denominator, {}
    if P > hi or Q > NMAX: return out
    for n in range(-(-lo // P), hi // P + 1):
        if Q * n > NMAX: break
        if not split(Q * n): continue
        for n2 in divisors(P * n):
            g = P * n // n2
            if glo <= g <= ghi and g not in out and n2 <= NMAX and split(n2): out[g] = P * n
    return out
def in_range(f): return 365 <= f <= 812500000

UNIT = {'': 1, 'Hz': 1, 'k': 10**3, 'kHz': 10**3, 'M': 10**6, 'MHz': 10**6, 'mhz': 10**6, 'G': 10**9, 'GHz': 10**9}
PER = {'s': 0, 'ms': 3, 'us': 6, 'ns': 9, '\u00b5s': 6, '\u03bcs': 6}
cases = []                                   # (text, value, places of the grid or None, period step or None)
def digits(n): return ''.join(random.choice('0123456789') for _ in range(n))
while len(cases) < COUNT:
    if random.random() < 0.6:
        u = random.choice(list(UNIT)); places = random.randint(0, 9)
        hz = 10 ** random.uniform(6.3, 8.9)               # the check by divisors is slow below that
        if random.random() < 0.5: places = min(places, 3)
        whole = int(hz / UNIT[u]); dec = digits(places)
        if random.random() < 0.3 and places: dec = random.choice(['5', '25', '125', '2', '75', '375', '0625'])
        t = f'{whole}.{dec}' if dec else str(whole)
        v = F(t) * UNIT[u]
        if in_range(v): cases.append((t + u, v))
    else:
        u = random.choice(list(PER)); s = 10 ** random.uniform(-8.9, -6.3) * 10 ** PER[u]
        t = f'{s:.{random.randint(0, 9)}f}'
        if F(t) and in_range(10 ** PER[u] / F(t)): cases.append((t + u, 10 ** PER[u] / F(t)))
fixed = [('1000.5', F(2001, 2)), ('10M', F(10**7)), ('100us', F(10**4)), ('2.5ms', F(400)), ('40ns', F(25 * 10**6)), ('1e7', F(10**7)), ('.5M', F(500000)),
         ('5.M', F(5 * 10**6)), ('1e-3GHz', F(10**6)), ('1.0000000000000M', F(10**6)), ('28.8mhz', F(28800000)), ('rtlsdr', F(28800000)), ('LAB10', F(10**7)),
         ('1000.0625', F(16001, 16)), ('365', F(365)), ('812500000', F(812500000)), ('1e-7s', F(10**7)), ('0.001us', None), ('364.999999999', None),
         ('812500000.000000001', None), ('0', None), ('0us', None), ('-5', None), ('+5M', None), ('0x10', None), ('10m', None), ('10 M', None), ('inf', None), ('nan', None),
         ('1e400', None), ('1e', None), ('10MM', None), ('10Mus', None), ('junk', None), ('', None), ('.', None), ('1.2.3', None), ('1.0000000001M', None),
         ('99999999999999999999999999', None), ('99999999999999999999us', None), ('3ms', None), ('1s', None), ('1ns', None), ('100usec', None), ('1e30s', None), ('1e-30s', None),
         ('5' * 200, None)]
texts = [c[0] for c in cases] + [c[0] for c in fixed]
env = dict(os.environ, GPSDO_SIM='1')
out = subprocess.run([TOOL, 'find', '2000'], input='\n'.join(texts) + '\n', capture_output=True, encoding='utf-8', env=env).stdout.split('\n')
rows, i = [], 0
for l in out:
    if not l: continue
    if l[0] == '\t': rows[-1][1].append(tuple(int(x) for x in l[1:].split('\t')))
    else: rows.append((l.split('\t'), []))
if len(rows) != len(texts): sys.exit(f'FAIL  {len(rows)} answers to {len(texts)} questions')
exact = near = nplans = 0; slow = 0.0
for k, ((t, v), (r, ps)) in enumerate(zip(cases + fixed, rows)):
    if v is None:
        if r[1] == '0': fail(f'{t!r} is accepted as {r[2]}/{r[3]}')
        elif not r[10]: fail(f'{t!r} is refused without a reason')
        continue
    if r[1] != '0': fail(f'{t!r} is refused: {r[10]}'); continue
    if (int(r[2]), int(r[3])) != (v.numerator, v.denominator): fail(f'{t!r}: {r[2]}/{r[3]}, not {v}'); continue
    slow = max(slow, float(r[4]))
    if not ps: fail(f'{t!r}: no plan'); continue
    act = F(int(r[6]), int(r[7]))
    for text, value in ((r[8], v), (r[9], act)):          # the texts: 9 decimals at most, "about" when they are not the value
        about = text.startswith('about '); d = F(text.replace('about ', ''))
        if about != (d != value) or abs(d - value) * 2 > F(1, 10**9): fail(f'{t!r}: {value} is written {text!r}')
    seen = set(); keys = []
    for g, n31, h2, l2, h1, l1, l22, bw, w in ps:
        nplans += 1
        lo, hi, glo, ghi = WIN[w]
        if F(g * h2 * l2, h1 * l1) != act: fail(f'{t!r}: a plan makes {F(g * h2 * l2, h1 * l1)}, not {act}')
        if not (n31 == 1 and bw == 9 and l22 == l1 and glo <= g <= ghi and lo <= g * h2 * l2 <= hi and 4 <= h1 <= 11 and 4 <= h2 <= 11 and
                2 <= l1 <= LS and 2 <= l2 <= LS and l1 % 2 == l2 % 2 == 0): fail(f'{t!r}: a plan outside the limits: {ps}')
        if g in seen: fail(f'{t!r}: the GPS reference {g} twice')
        seen.add(g); keys.append((w, -g))
    if keys != sorted(keys): fail(f'{t!r}: not best first')
    if v < 1000000: continue
    if len(ps) < 2000:                                    # the whole list is there: compare it with an enumeration
        p1 = plans(act, 1); p2 = {g: x for g, x in plans(act, 2).items() if g not in p1}
        got1 = {p[0]: p[0] * p[2] * p[3] for p in ps if p[8] == 1}; got2 = {p[0]: p[0] * p[2] * p[3] for p in ps if p[8] == 2}
        if got1 != p1 or got2 != p2: fail(f'{t!r}: {len(got1)}+{len(got2)} plans, there are {len(p1)}+{len(p2)}')
    if act == v: exact += 1; continue
    near += 1
    if any(plans(v, w) for w in (1, 2)): fail(f'{t!r} has a plan but {act} was chosen')
    # the grid: the last decimal place of the value, or of the period
    period = k < len(cases) and t[-1] == 's'
    x, step = (1 / v if period else v), F(1)
    while x / step != int(x / step): step /= 10
    y = 1 / act if period else act
    if period and (y / step).denominator != 1:            # no period on the grid within 0.1 %: the closest frequency of 9 decimals
        for sign in (1, -1):
            n = 1
            while n < 3000 and abs(1 / (x + sign * n * step) - v) <= v / 1000:
                if any(plans(1 / (x + sign * n * step), w) for w in (1, 2)): fail(f'{t!r}: a coarser value has a plan'); break
                n += 1
        x, y, period = v, act, False
        if 10**9 % act.denominator: fail(f'{t!r}: {act} has more than 9 decimals')
        # its neighbours: every denominator that a plan can have and that divides 10^9
        for q in (q for q in (2**a * 5**b for a in range(10) for b in range(10)) if q * v <= 6500000001):
            for p in range(int((v - abs(act - v)) * q), int((v + abs(act - v)) * q) + 2):
                c = F(p, q)
                if abs(c - v) < abs(act - v) and in_range(c) and any(plans(c, w) for w in (1, 2)): fail(f'{t!r}: {c} is closer than {act}'); break
        continue
    if (y / step).denominator != 1: fail(f'{t!r}: {act} is not on the typed grid'); continue
    dist = abs(act - v); todo = 0
    for sign in (1, -1):
        n = 1
        while todo < 6000:
            z = x + sign * n * step
            if z <= 0: break
            c = 1 / z if period else z
            if abs(c - v) >= dist: break
            if in_range(c) and any(plans(c, w) for w in (1, 2)): fail(f'{t!r}: {c} is closer than {act}'); break
            n += 1; todo += 1
print(f'{exact} exact, {near} closest, {len(fixed)} fixed texts, {nplans} plans checked, slowest {slow:.0f} ms, {bad} wrong')
sys.exit(bad != 0)
