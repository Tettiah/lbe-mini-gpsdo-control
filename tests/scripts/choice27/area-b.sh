#!/usr/bin/env bash
# area-b.sh WIN-CLI POSIX-CLI WORKDIR [PORT] - functions 5, 13, 14, 16, 17, 18, 21 and 45: the unit tests, then
# area-b.py for both programs side by side. Simulator only. WORKDIR is emptied. About 1.5 minutes. MSYS2 bash:
#   /c/msys64/usr/bin/bash tests/scripts/choice27/area-b.sh OUT/win/cli.exe OUT/posix/cli-posix.exe OUT/area-b
set -u
export PATH=/usr/bin:$PATH
HERE=$(cd "$(dirname "$0")" && pwd); ROOT=$(cd "$HERE/../../.." && pwd)
[ $# -ge 3 ] || { sed -n 2,4p "$0"; exit 2; }
WIN=$(realpath "$1"); PX=$(realpath "$2"); P=${4:-21100}
rm -rf "$3"/u "$3"/w "$3"/x; mkdir -p "$3"/u "$3"/w "$3"/x; W=$(realpath "$3"); cd "$W" || exit 1
rc=0
F="-O2 -Wall -Wextra -Werror"
gcc $F -funsigned-char -DLBE_NO_HID -DLBE_NO_CURL -Dsyslog=lbe_test_syslog -Dopenlog=lbe_test_openlog -o u/posix.exe \
    "$ROOT/tests/scripts/choice27/timing-test.c" "$ROOT/plat/plat-linux.c" "$ROOT/tests/scripts/phase2/stub/syslog-stub.c" -lm -lpthread || rc=1
( export PATH=/mingw64/bin:$PATH TMP=$(cygpath -m "$W/u") TEMP=$(cygpath -m "$W/u")
  gcc $F -m64 -o u/win.exe "$(cygpath -m "$ROOT")/tests/scripts/choice27/timing-test.c" "$(cygpath -m "$ROOT")/plat/plat-win.c" \
      -lhid -lsetupapi -lws2_32 -lwinhttp -static ) || rc=1
./u/posix.exe || rc=1
TMP=$(cygpath -m "$W/u") TEMP=$(cygpath -m "$W/u") ./u/win.exe || rc=1
python3 "$HERE/area-b.py" "$WIN" "$W/w" "$P" areabw > w.txt 2>&1 & a=$!
python3 "$HERE/area-b.py" "$PX" "$W/x" $((P + 20)) areabp > x.txt 2>&1 & b=$!
wait $a || rc=1; wait $b || rc=1
echo "== Windows"; grep -v '^ok' w.txt; echo "== POSIX"; grep -v '^ok' x.txt
echo "$(cat w.txt x.txt | grep -c '^ok') checks passed"
[ $rc = 0 ] && echo "area-b: PASS" || echo "area-b: FAILED"
exit $rc
