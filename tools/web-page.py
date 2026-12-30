#!/usr/bin/env python3
"""web-page.py [--check] - makes core/lbe-mini-gpsdo-control-webpage.h from web/app.html and the parts it includes; --check only compares the two."""
import pathlib, re, sys
root = pathlib.Path(__file__).resolve().parent.parent
page = (root / 'web/app.html').read_text(encoding='utf-8').replace('\r\n', '\n')
def part(m):                                          # a line @include NAME, in a comment of the language around it: web/NAME
    t = (root / 'web' / m.group(1)).read_text(encoding='utf-8').replace('\r\n', '\n')
    return t if t.endswith('\n') or not t else t + '\n'
page = re.sub(r'^[ \t]*(?:<!--|//|/\*)[ \t]*@include ([a-z0-9.-]+)[^\n]*\n', part, page, flags=re.M)
ids = re.findall(r'\bid="([^"]+)"', page)               # one id once, and none like a page: the address #NAME would scroll to it
bad = sorted({i for i in ids if ids.count(i) > 1} | set(ids) & set(re.findall(r'data-page="([^"]+)"', page)))
if bad: sys.exit('ids used twice, or like the name of a page: ' + ', '.join(bad))
page.encode('ascii')                                  # anything else is written as \u.... or &...; in the page
out = ['/* Made by tools/web-page.py from web/app.html and its parts beside it: change those, not this one. */', 'static const char web_app_page[] =']
for line in page.splitlines():
    t = line.replace('\\', '\\\\').replace('"', '\\"').replace('??', '?\\?')
    out.append('    "' + t + '\\n"')
text = '\n'.join(out) + ';\n'
head = root / 'core/lbe-mini-gpsdo-control-webpage.h'
if '--check' in sys.argv:
    same = head.exists() and head.read_text(encoding='ascii').replace('\r\n', '\n') == text
    print('the page in the program is web/app.html' if same else 'run tools/web-page.py: web/app.html has changed')
    sys.exit(0 if same else 1)
head.write_text(text, encoding='ascii', newline='\n')
print(head.name, len(page), 'bytes of page')
