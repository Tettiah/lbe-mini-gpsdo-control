#!/usr/bin/env bash
# wur.sh - compiles the staged sources (after try-edges.sh) with glibc's unused-result attributes. Compile only.
export PATH=/usr/bin:/bin
H=$(cd "$(dirname "$0")" && pwd)
W=$(cygpath -F 28)/Temp/lbe-mini-tests/phase5/verify-debian; export TMP=$W/tmp TEMP=$W/tmp TMPDIR=$W/tmp
cd "$W/deb/src" || exit 2
F="-g -O2 -funsigned-char -Wall -Wextra -Wformat -Werror=format-security -fstack-protector-strong -Wdate-time -DLBE_NO_HID -DLBE_NO_CURL"
for f in cli/*-cli.c core/*-core.c plat/plat-linux.c; do echo "-- $f"; gcc $F -include "$H/wur.h" -c "$f" -o "$W/tmp/x.o" 2>&1 | grep -E 'warning|error'; done
echo "-- self-test"; printf 'void f(void){ write(1,"",1); (void)ftruncate(1,0); }\n' > "$W/tmp/s.c"; gcc $F -include "$H/wur.h" -c "$W/tmp/s.c" -o "$W/tmp/x.o" 2>&1 | grep -c warning
find /usr/include /ucrt64/include -maxdepth 2 \( -name hidapi.h -o -name curl.h \) 2>/dev/null
