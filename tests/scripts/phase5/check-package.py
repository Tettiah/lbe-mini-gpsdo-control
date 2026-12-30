#!/usr/bin/env python3
"""check-package.py ROOT DESTDIR - debian/ without dpkg or debhelper: fields, dependencies, the lists of files against a
DESTDIR install (nothing missing, nothing left over), line ends, version. ROOT is the staged copy of tools/build-deb.sh."""
import os, re, sys
root, dest = sys.argv[1], sys.argv[2]
D = f'{root}/debian/'
bad = 0
rd = lambda p: open(p, 'rb').read().decode('utf-8')
def check(ok, what, detail=''):
    global bad
    print(('ok    ' if ok else 'FAIL  ') + what + (f': {detail}' if detail and not ok else ''))
    bad |= not ok
def stanzas(text, name):
    out = []
    for block in re.split(r'\n[ \t]*\n', text.strip('\n')):
        f, last = {}, None
        for l in block.split('\n'):
            if l.startswith('#'): continue
            if l[:1] in ' \t':
                check(last is not None and l.strip() != '', f'{name}: continuation line belongs to a field') if last is None or not l.strip() else None
                f[last] += '\n' + l
            else:
                m = re.fullmatch(r'([!-9;-~]+):(?: (.*)|)', l)
                if not m: check(False, f'{name}: line is a field', l); continue
                if m[1] in f: check(False, f'{name}: field given twice', m[1])
                last = m[1]; f[last] = m[2] or ''
        out.append(f)
    return out

PK, GTK = 'lbe-mini-gpsdo-control', 'lbe-mini-gpsdo-control-gtk'
src, *pkgs = stanzas(rd(D + 'control'), 'control')
check({'Source', 'Maintainer', 'Build-Depends', 'Standards-Version', 'Section', 'Priority'} <= set(src), 'control: source fields')
check([p['Package'] for p in pkgs] == [PK, GTK] and src['Source'] == PK, 'control: the two packages')
known = {'Package', 'Architecture', 'Depends', 'Recommends', 'Suggests', 'Description', 'Build-Profiles'}
for p in pkgs:
    n = p['Package']
    check({'Package', 'Architecture', 'Depends', 'Description'} <= set(p) <= known, f'{n}: fields', set(p) ^ known)
    syn, *long = p['Description'].split('\n')
    check(0 < len(syn) < 80 and not syn.endswith('.') and not re.match(r'(an?|the) ', syn, re.I), f'{n}: synopsis', syn)
    check(long and all(l.startswith(' ') and len(l) <= 80 for l in long), f'{n}: long description')
    check(p['Architecture'] in ('any', 'linux-any'), f'{n}: built for each processor')
rel = r'(?:\$\{[\w:-]+\}|[a-z0-9][a-z0-9+.-]+)(?: \((?:=|>=|<=|>>|<<) [^)]+\))?(?: \[[^]]+\])?(?: <!?[\w.+-]+>)?'
for f, v in [('Build-Depends', src['Build-Depends'])] + [(k, p[k]) for p in pkgs for k in ('Depends', 'Recommends', 'Suggests') if k in p]:
    for item in v.replace('\n', ' ').split(','):
        check(all(re.fullmatch(rel, a.strip()) for a in item.split('|')), f'{f}: "{item.strip()}"')
check('debhelper-compat (= 13)' in src['Build-Depends'] and not os.path.exists(D + 'compat'), 'debhelper compat 13, given once')
base, gtk = pkgs
check('gtk' not in base['Depends'] + base.get('Recommends', ''), 'the headless package does not ask for GTK')
check('chrony' not in base['Depends'] and base.get('Recommends') == 'chrony', 'chrony is only recommended')
check(f'{PK} (= ${{binary:Version}})' in gtk['Depends'], 'the app needs the same version of the first package')
check('librsvg2-common' in gtk['Depends'], 'the app can load its SVG logo (GTK 4.18 only recommends the loader)')
mail = re.fullmatch(r'([^<>]+) <([^<>@\s]+@[^<>@\s]+)>', src['Maintainer'])
check(mail is not None and mail[1] == 'Stratuo', 'Maintainer: Stratuo, with an address')
if mail and mail[2].endswith('.invalid'): print('note  the Maintainer address is still the placeholder')
check(rd(D + 'source/format') == '3.0 (native)\n', 'source format')

c = stanzas(rd(D + 'copyright'), 'copyright')
check(c[0].get('Format') == 'https://www.debian.org/doc/packaging-manuals/copyright-format/1.0/', 'copyright: format line')
files = [s for s in c if 'Files' in s]
lic = {s['License'].split('\n')[0] for s in c if 'License' in s and 'Files' not in s}
check(all({'Copyright', 'License'} <= set(s) for s in files) and {s['License'] for s in files} <= lic, 'copyright: every licence has its text')
norm = lambda t: ' '.join(t.split())
body = '\n'.join('' if l.strip() == '.' else l for l in c[-1]['License'].split('\n')[1:])
own = rd(root + '/license.txt').replace('\r', '')
check(norm(body) == norm(own[own.index('Redistribution'):]), 'copyright: the text is that of license.txt')
check(norm(files[0]['Copyright']).replace(' ', ', ', 1) in norm(own), 'copyright: holder as in license.txt')

app = re.search(r'^#define MINIGPS_VERSION "(.*)"', rd(root + '/core/lbe-mini-gpsdo-control-core.h'), re.M)[1]
log = rd(D + 'changelog')
top = re.match(rf'{PK} \(([0-9][0-9A-Za-z.+~]*)\) (\S+); urgency=(low|medium|high)\n\n(  .*\n|\n)+ -- (.+ <.+>)  '
               r'(Mon|Tue|Wed|Thu|Fri|Sat|Sun), \d\d [A-Z][a-z][a-z] \d{4} \d\d:\d\d:\d\d [+-]\d{4}\n', log)
check(top is not None, 'changelog: syntax of the top entry')
check(top and top[5] == src['Maintainer'], 'changelog: same maintainer as control')
if top:
    import datetime, email.utils
    when = log[top.start(6):].split('\n')[0]
    check(email.utils.parsedate_to_datetime(when).strftime('%a') == top[6], 'changelog: the weekday goes with the date', when)

def order(s):                                       # deb-version(7): ~ before the end, letters before the rest
    return [(-1 if ch == '~' else ord(ch) if ch.isalpha() else ord(ch) + 256) for ch in s] + [0]
def cmpv(a, b):
    pa, pb = re.findall(r'(\D*)(\d*)', a), re.findall(r'(\D*)(\d*)', b)
    for i in range(max(len(pa), len(pb))):
        x, y = (p[i] if i < len(p) else ('', '') for p in (pa, pb))
        kx, ky = (order(x[0]), int(x[1] or 0)), (order(y[0]), int(y[1] or 0))
        if kx != ky: return -1 if kx < ky else 1
    return 0
check([cmpv('1.0~rc1', '1.0'), cmpv('1.0', '1.0+x'), cmpv('1.9', '1.10'), cmpv('1.0a', '1.0+'), cmpv('1.0', '1.0')] == [-1, -1, -1, -1, 0],
      'the comparison used here follows the rules of deb-version(7)')
v = top[1] if top else ''
check(v.split('+')[0] == app, f'changelog: version {v} is for MINIGPS_VERSION {app}')
if '+' in v:
    a, b, c = map(int, app.split('.')); nxt = [f'{a}.{b}.{c + 1}', f'{a}.{b + 1}.0', f'{a + 1}.0.0']
    check(cmpv(app, v) < 0 and all(cmpv(v, n) < 0 for n in nxt), f'{app} < {v} < {", ".join(nxt)}')
    check(cmpv(v, app + '+dev20991231.2359') < 0, 'a later test build is newer')

inst = {f'{dp[len(dest):]}/{f}'.replace('\\', '/').lstrip('/') for dp, _, fs in os.walk(dest) for f in fs}
inst = {f.removesuffix('.exe') for f in inst}        # Cygwin's gcc and install add it
seen = {}
for n in (PK, GTK):
    for l in rd(f'{D}{n}.install').split('\n'):
        if not l or l[0] == '#': continue
        hit = {f for f in inst if f == l or f.startswith(l + '/')}
        check(bool(hit), f'{n}: {l} is made by the makefile')
        for f in hit:
            check(f not in seen, f'{f} is in one package only') if f in seen else None
            seen[f] = n
check(inst == set(seen), 'every installed file is in a package', inst - set(seen))
check(not any('gtk' in f or 'applications' in f for f, n in seen.items() if n == PK), 'nothing of the app in the headless package')
check(all(f == f.lower() for f in inst), 'installed names are lowercase')
check(not any(f.startswith(('usr/local', 'etc/systemd', 'etc/udev', 'lib/')) for f in inst), 'nothing in /usr/local, /etc/systemd, /etc/udev or /lib')
unit = rd(f'{dest}/usr/lib/systemd/system/{PK}.service')
check(f'ExecStart=/usr/bin/{PK}-cli serve --system --config /etc/{PK}.conf' in unit, 'the unit starts the packaged program')
check({'AF_UNIX', 'AF_INET', 'AF_INET6', 'AF_NETLINK'} == set(re.search(r'^RestrictAddressFamilies=(.*)$', unit, re.M)[1].split()), 'the unit lets a webhook use IPv6')
acc = [l for l in rd(D + PK + '.sysusers').split('\n') if l and l[0] != '#']
check(len(acc) == 1 and re.fullmatch(r'u!? lbe-mini - "[^":]+"( \S+){0,2}', acc[0]) is not None and 'User=lbe-mini\nGroup=lbe-mini\n' in unit,
      'sysusers: the account of the unit', acc)
post = rd(f'{D}{PK}.postrm')
check('/var/lib/' + re.search(r'^StateDirectory=(.*)$', unit, re.M)[1] + '"' in post, 'purge removes the StateDirectory of the unit')
check('/home' not in post and '~/' not in post.replace("~/.", ''), 'purge does not touch home folders')
for m in ('postinst', 'prerm', 'postrm'):
    s = rd(f'{D}{PK}.{m}')
    check(s.startswith('#!/bin/sh\n') and '\nset -e\n' in s and s.count('\n#DEBHELPER#\n') == 1, f'{m}: /bin/sh, set -e, #DEBHELPER#')
    check(not re.search(r'systemctl +(enable|start)|deb-systemd-invoke +(start|restart)', re.sub(r'#.*|echo .*', '', s)), f'{m}: enables and starts nothing')
rules = rd(D + 'rules')
check(rules.startswith('#!/usr/bin/make -f\n') and '--no-enable --no-start --restart-after-upgrade' in rules, 'rules: first line, dh_installsystemd options')
for dp, _, fs in os.walk(root):
    for f in fs:
        if f'{root}/build' not in dp.replace('\\', '/') and not f.endswith('.pdf') and b'\r' in open(os.path.join(dp, f), 'rb').read(): check(False, 'Linux line ends', f)
for dp, _, fs in os.walk(dest):
    for f in fs:
        if f.endswith(('.pdf', '-cli', '-gtk', '.exe')): continue
        if b'\r' in open(os.path.join(dp, f), 'rb').read(): check(False, 'Linux line ends', f)
print('ok    line ends looked at')
frozen = [f for dp, _, fs in os.walk(root) for f in fs if re.search(r'-\d+\.\d+\.\d+\.\w+$', f)]
check(not frozen, 'no frozen versions in the copy', frozen)
sys.exit(bad)
