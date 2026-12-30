#!/usr/bin/env python3
"""check-man.py ROOT CLI-HELP.txt - the two manual pages against the program: nothing missing, nothing made up.

CLI-HELP.txt is the output of "lbe-mini-gpsdo-control-cli --help". Options, commands and configuration keys also come
from the tables in the core; the GTK app's from its usage() text, its option parser and its table of settings.
Also a small check of the man macros, as there is no man or groff on the PC."""
import re, sys
root, helpfile = sys.argv[1], sys.argv[2]
rd = lambda p: open(p, encoding='utf-8', newline='').read()
bad = 0
def check(ok, what, detail=''):
    global bad
    print(('ok    ' if ok else 'FAIL  ') + what + (f': {detail}' if detail and not ok else ''))
    bad |= not ok
def same(what, page, prog):
    check(page == prog, what, f'missing in the page {sorted(prog - page)}, not in the program {sorted(page - prog)}')
OPT = r'(?<![\w-])--?[a-zA-Z][\w-]*'

def plain(page):
    """The text of a page: comments and macros off, escapes resolved. Quotes in macro lines only separate arguments."""
    out = []
    for l in page.split('\n'):
        if l.startswith('.\\"'): continue
        m = re.match(r'\.(B|I|BR|RB|BI|IR|RI|SH|SS|TH)\s+(.*)', l)
        if m:
            args = [x[1:-1] if x[:1] == '"' else x for x in re.findall(r'"[^"]*"|\S+', m[2])]
            l = (' ' if m[1] in ('B', 'I') else '').join(args)
        elif l.startswith('.'): l = ''
        out.append(re.sub(r'\\f[RBIP]', '', l).replace('\\-', '-').replace('\\&', ''))
    return '\n'.join(out)
def section(page, name):
    m = re.search(r'^\.SH "?' + re.escape(name) + r'"?\n(.*?)(?=^\.SH |\Z)', page, re.S | re.M)
    return m[1] if m else ''
def macros(name, s):
    known = {'TH','SH','SS','TP','PP','B','I','BR','RB','BI','IR','RI','br','RS','RE','nf','fi'}
    used = set(re.findall(r'^\.([A-Za-z]+)', s, re.M))
    check(used <= known, f'{name}: only common man macros', used - known)
    check(s.count('\n.nf') == s.count('\n.fi') and s.count('\n.RS') == s.count('\n.RE'), f'{name}: .nf/.fi and .RS/.RE in pairs')
    check(all(l.count('"') % 2 == 0 for l in s.split('\n') if l.startswith('.') and not l.startswith('.\\"')), f'{name}: quotes in pairs')
    check(not re.search(r"^'", s, re.M) and not re.search(r'^\s*$', s.rstrip('\n'), re.M), f'{name}: no stray control lines or empty lines')
    check(set(re.findall(r'\\(.)', s)) <= set('-f"&'), f'{name}: only known escapes', set(re.findall(r'\\(.)', s)))
    check(s.isascii(), f'{name}: ASCII only')
    heads = re.findall(r'^\.SH "?([^"\n]+)', s, re.M)
    check(heads[:3] == ['NAME', 'SYNOPSIS', 'DESCRIPTION'] and {'EXIT STATUS', 'ENVIRONMENT', 'FILES', 'EXAMPLES'} <= set(heads), f'{name}: sections', heads)
    check(re.search(r'^\.SH NAME\n' + re.escape(name) + r' \\- \S', s, re.M) is not None, f'{name}: NAME line for whatis')
    check('@VERSION@' in s.split('.SH NAME')[0], f'{name}: version comes from the makefile')

# ---- the command line program ----
core = rd(f'{root}/core/lbe-mini-gpsdo-control-core.c')
serv = rd(f'{root}/core/lbe-mini-gpsdo-control-service.c')
raw = rd(f'{root}/docs/man/lbe-mini-gpsdo-control-cli.1')
macros('lbe-mini-gpsdo-control-cli', raw)
page = plain(raw)
helptext = rd(helpfile).replace('\r', '')
tab = re.search(r'\} o\[\] = \{(.*?)\};', core, re.S)[1]
code = set(re.findall(r'"(--?[\w-]+)"', tab)) | {'--sim', '--direct', '-s', '--version', '-h', '--help'}
inhelp = set(re.findall(OPT, helptext))
check(inhelp <= code, 'the help text names only options the parser knows', inhelp - code)
mine = set(re.findall(OPT, page)) - {'-aG', '--now'}                # of usermod and systemctl, in NOTES
same('command line page: options', mine, code)
hidden = {'tui-feed', 'app-feed'}
cmds = set(re.findall(r'\{ "([\w-]+)", "[^"]*", \d', core)) - hidden
helpcmds = set(re.findall(r'^  ([a-z][a-z-]*)\b', helptext, re.M))
check(helpcmds == cmds - {'help'}, 'the help text names every public command', helpcmds ^ (cmds - {'help'}))
sec = section(raw, 'COMMANDS')
heads = set()
for h in re.findall(r'^\.TP\n(.*)$', sec, re.M):
    w = plain(h).split()
    if w and not w[0].startswith('-'): heads.add(w[0])
same('command line page: commands', heads, cmds)
check(not any(h in page for h in hidden), 'the hidden commands are not in the page')
ktab = re.search(r'\} keys\[\] = \{(.*?)\n    \};', serv, re.S)[1]
keys = set(re.findall(r'\{ "(\w+)", "-', ktab))
conf = set()
for h in re.findall(r'^\.TP\n(.*)$', section(raw, 'CONFIGURATION FILE'), re.M):
    conf |= set(re.findall(r'\w+', plain(h)))
same('command line page: configuration keys', conf, keys)
confex = set(re.findall(r'^#?(\w+)=', rd(f'{root}/plat/lbe-mini-gpsdo-control.conf'), re.M))
check(confex <= keys, 'the example configuration has only known keys', confex - keys)
lim = dict(re.findall(r'!strcmp\(a, "(--?[\w-]+)"\) && int_arg\(argv\[\+\+i\], (-?\d+, \d+),',
                      core.replace('NTP_DELAY_MAX', re.search(r'NTP_DELAY_MAX\s*=?\s*(\d+)', core + rd(f'{root}/core/lbe-mini-gpsdo-control-core.h'))[1])))
for o in ('-i', '--hold', '-p', '--delay', '--after', '--ready-after'):
    lo, hi = lim[o].split(', ') if o in lim else ('?', '?')
    check(f'{lo} to {hi}' in page, f'command line page: the range of {o}', f'{lo} to {hi}')
check('version' in page.split() and '"version"' in core, 'command line page: the word version')
exits = set(re.findall(r'^\.TP\n\.B (\d)$', section(raw, 'EXIT STATUS'), re.M))
check(exits >= {'0', '1', '2', '3', '4'}, 'exit codes 0 to 4', exits)
sources = core + serv + rd(f'{root}/core/lbe-mini-gpsdo-control-tui.c') + rd(f'{root}/core/lbe-mini-gpsdo-control-timing.c') + rd(f'{root}/plat/plat-linux.c')
def env_ok(p, s, name):
    for v in sorted(set(re.findall(r'\b(?:GPSDO|XDG|LC)_\w+|\bNO_COLOR|\bLANG|\bTMPDIR', plain(section(p, 'ENVIRONMENT'))))):
        check(f'"{v}' in s or v + '=' in s, f'{name}: {v} is read or set by the program')
env_ok(raw, sources, 'command line page')

# ---- the GTK app ----
gtk = rd(f'{root}/gui/gtk/lbe-mini-gpsdo-control-gtk.c')
raw = rd(f'{root}/docs/man/lbe-mini-gpsdo-control-gtk.1')
macros('lbe-mini-gpsdo-control-gtk', raw)
page = plain(raw)
usage = re.search(r'static void usage\(void\)\n\{\n    printf\((.*?)", g_conf_path\)', gtk, re.S)[1]
usage = ''.join(re.findall(r'"((?:[^"\\]|\\.)*)"', usage + '"')).replace('\\n', '\n').replace('\\"', '"')
main = gtk[gtk.index('static int is_port'):]
code = set(re.findall(r'!strcmp\(a, "(--?[\w-]+)"\)', main)) - {'--tray', '--collapsed'}   # these two are refused
check(set(re.findall(OPT, usage)) <= code, 'GTK: the help text names only options the parser knows', set(re.findall(OPT, usage)) - code)
same('GTK page: options', set(re.findall(OPT, page)), code)
names = set(re.search(r'pages: (.*?)\n--set', usage, re.S)[1].replace('\n', ' ').replace(' ', '').split(','))
i = raw.index('.BI \\-\\-page'); body = raw[i:raw.index('.TP', i)]
same('GTK page: pages', set(re.findall(r'\w+', ' '.join(plain(body).split('\n')[2:]))) - {'or'}, names)
ktab = re.search(r'conf_keys\[\] = \{(.*?)\};', gtk, re.S)[1]
keys = set(re.findall(r'\{ "([\w-]+)", CK_', ktab))
got = set()
for h in re.findall(r'^\.TP\n(.*)$', section(raw, 'SETTINGS'), re.M):
    got |= set(re.findall(r'[a-z][\w-]+', re.sub(r'\([^)]*\)', '', plain(h))))
same('GTK page: settings', got, keys)
sets = set(re.findall(r'[a-z][\w-]+', re.sub(r'\([^)]*\)|=[^\s,]+', '', usage[usage.index('--set saves'):].split('for example', 1)[1].split('settings file')[0])))
check(sets == keys, 'GTK: the help text names every setting', sets ^ keys)
env_ok(raw, gtk + 'XDG_CONFIG_HOME= XDG_DATA_HOME=', 'GTK page')     # the two XDG ones are read by GLib
sys.exit(bad)
