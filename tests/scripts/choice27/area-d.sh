#!/usr/bin/env bash
# area-d.sh CLI.EXE OUTDIR - functions 36, 37, 40, 42 and 44 (saved antenna tests, sky map, self-test, survey, web page) on the
# simulator only. Builds area-d-core.c (MINGW64) and area-d-sky.c (UCRT64, GTK) into OUTDIR, runs them and area-d.py side by side.
# About 70 s. Prints PASS or what failed. Run with Git Bash or MSYS2 bash; needs MSYS2 in /c/msys64.
set -u
[ $# -eq 2 ] || { echo "usage: area-d.sh CLI.EXE OUTDIR" >&2; exit 2; }
HERE=$(cd "$(dirname "$0")" && pwd); ROOT=$(cd "$HERE/../../.." && pwd)
CLI=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
mkdir -p "$2"; O=$(cd "$2" && pwd)/run$$; mkdir -p "$O/tmp" "$O/unit" "$O/sky"
W=$(cygpath -m "$O"); export GPSDO_SIM=1 GPSDO_SIM_CHANNEL=aread TMP=$W/tmp TEMP=$W/tmp GPSDO_DATA_DIR=$W/unit
M=/c/msys64
"$M/usr/bin/env" MSYSTEM=MINGW64 "$M/usr/bin/bash" -lc "export TMP=$W/tmp TEMP=$W/tmp; cd '$HERE' && gcc -O2 -Wall -Wextra -Werror -Wno-format-truncation -o $W/core.exe area-d-core.c ../../../plat/plat-win.c \
    -lhid -lsetupapi -lws2_32 -lwinhttp -static" &
"$M/usr/bin/env" MSYSTEM=UCRT64 "$M/usr/bin/bash" -lc "export TMP=$W/tmp TEMP=$W/tmp; [ -e /ucrt64/bin/libz-1.dll ] || { mkdir -p $O/z; cp /ucrt64/bin/zlib1.dll $O/z/libz-1.dll; PATH=\$PATH:$O/z; }
    cd '$HERE' && gcc -O1 -Wall -Wextra -Werror -Wno-format-truncation -Wno-unused-function -o $W/sky.exe area-d-sky.c ../../../core/lbe-mini-gpsdo-control-core.c ../../../plat/plat-win.c \
    \$(pkg-config --cflags --libs gtk4) -lhid -lsetupapi -lws2_32 -lwinhttp -lm" &
wait
[ -e "$O/core.exe" ] && [ -e "$O/sky.exe" ] || { echo "FAIL: a test program was not built"; exit 1; }
rc=0
"$O/core.exe" unit || rc=1
"$M/ucrt64/bin/python.exe" -c "import json,sys; d=json.load(open(sys.argv[1])); assert len(d['satellites'])==64" "$W/unit/status64.json" || rc=1
PATH=$O/z:$M/ucrt64/bin:$PATH "$O/sky.exe" "$W/sky" || rc=1
"$M/ucrt64/bin/python.exe" "$HERE/area-d.py" "$(cygpath -m "$CLI")" "$W/core.exe" "$W/py" || rc=1
[ $rc = 0 ] && echo "PASS ($O)" || echo "FAIL ($O)"
exit $rc
