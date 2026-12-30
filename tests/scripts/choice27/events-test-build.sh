#!/usr/bin/env bash
# events-test-build.sh OUTDIR - builds events-test.c twice: events-test-win.exe (MINGW64) and events-test-posix.exe (MSYS2's POSIX gcc,
# which knows time zones by TZ). Warnings are errors, except unused functions. Run with any bash of MSYS2 or Git.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd); mkdir -p "$1"; OUT=$(cd "$1" && pwd)
SRC=$HERE/events-test.c; PLAT=$HERE/../../../plat
M() { cygpath -m "$1"; }
export MSYS2_ARG_CONV_EXCL='*'
W="-O2 -Wall -Wextra -Werror -Wno-unused-function"
/c/msys64/usr/bin/env MSYSTEM=MINGW64 /c/msys64/usr/bin/bash -lc "gcc -m64 $W -o '$(M "$OUT")/events-test-win.exe' '$(M "$SRC")' '$(M "$PLAT")/plat-win.c' -lhid -lsetupapi -lws2_32 -lwinhttp -static"
/c/msys64/usr/bin/bash -c "export PATH=/usr/bin; gcc $W -DLBE_NO_HID -DLBE_NO_CURL -Dsyslog=lbe_test_syslog -Dopenlog=lbe_test_openlog \
    -o '$OUT/events-test-posix.exe' '$SRC' '$PLAT/plat-linux.c' '$HERE/../phase2/stub/syslog-stub.c' -lm -lpthread"
echo "built $OUT/events-test-win.exe and events-test-posix.exe"
