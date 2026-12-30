#!/usr/bin/env bash
# run-all.sh WIN-CLI POSIX-CLI OUTDIR [NAME]... - every test of the core on the simulator, in groups side by side, each with a control
# channel and folders of its own. OUTDIR must be short (socket paths) and is emptied per test. Without NAME all of them, about
# four minutes. Prints one line per test; the output is in OUTDIR/NAME.txt. Run with /c/msys64/usr/bin/bash.
export PATH=/usr/bin
[ $# -ge 3 ] || { sed -n 2,4p "$0"; exit 2; }
S=$(cd "$(dirname "$0")/.." && pwd); ROOT=$(cd "$S/../.." && pwd)
WIN=$(realpath "$1"); PX=$(realpath "$2"); mkdir -p "$3/tmp"; O=$(cd "$3" && pwd); shift 3
export GPSDO_SIM=1 TMP=$(cygpath -m "$O/tmp") TEMP=$(cygpath -m "$O/tmp") MSYS2_ARG_CONV_EXCL=
unset GPSDO_SIM_CHANNEL
PY=/c/msys64/ucrt64/bin/python.exe
LIBS="-lhid -lsetupapi -lws2_32 -lwinhttp -static"
tools() { bash "$S/phase2/posix-build.sh" "$O/b" && cd "$S/phase3" && gcc -O2 -Wall -Wextra -Werror -DLBE_NO_HID -DLBE_NO_CURL chan-tool.c -o "$O/b/tool-posix.exe" -lpthread &&
    PATH=/mingw64/bin:/usr/bin gcc -O2 -Wall -Wextra -Werror -o "$(cygpath -m "$O/b/tool-win.exe")" chan-tool.c $LIBS; }
[ -x "$O/b/tool-win.exe" ] || ( tools ) > "$O/build.txt" 2>&1 || { cat "$O/build.txt"; exit 1; }
[ -x "$O/b/events-test-win.exe" ] || bash "$S/choice27/events-test-build.sh" "$O/b" >> "$O/build.txt" 2>&1 || { cat "$O/build.txt"; exit 1; }
ch() { export GPSDO_SIM_CHANNEL=$1; mkdir -p "$O/x$1"; export TMP=$(cygpath -m "$O/x$1") TEMP=$(cygpath -m "$O/x$1"); }
t_output()  { ch ro; rm -rf "$O/o"; bash "$S/choice27/output.sh" "$ROOT" "$WIN" "$PX" "$O/o"; }
t_timing()  { ch rt; mkdir -p "$O/i"; bash "$S/choice27/area-b.sh" "$WIN" "$PX" "$O/i"; }
t_events()  { ch e; $PY "$S/choice27/area-c.py" "$(cygpath -m "$WIN")" "$(cygpath -m "$O/e")" "$(cygpath -m "$O/b/events-test-win.exe")"; }
t_eventsp() { ch f; python3 "$S/choice27/area-c.py" "$PX" "$O/f" "$O/b/events-test-posix.exe"; }
t_survey()  { ch rs; bash "$S/choice27/area-d.sh" "$WIN" "$O/d"; }
t_servicew() { ch rw; bash "$S/phase3/service-test.sh" "$WIN" "$O/b/tool-win.exe" "$O/w"; }
# a background job of a shell ignores Ctrl+C and passes that on; this test needs it
t_servicep() { python3 -c 'import os, signal, sys; signal.signal(signal.SIGINT, signal.SIG_DFL); os.execvp(sys.argv[1], sys.argv[1:])' bash "$S/phase3/service-test.sh" "$PX" "$O/b/tool-posix.exe" "$O/p"; }
t_tui()     { ch t; python3 "$S/phase4/tui-test.py" "$PX" "$O/u"; }
t_history() { ch rh; bash "$S/phase8b/history8b.sh" "$WIN" "$O/h"; }
t_package() { bash "$S/phase5/check-here.sh" "$O/k"; }
t_plat()    { "$O/b/plat-test.exe"; }
t_plan()    { ch rp; ( export PATH=/mingw64/bin:/usr/bin; cd "$ROOT/core" && gcc -O2 -Wall -Wextra -o "$(cygpath -m "$O/b/plan-test.exe")" ../tests/scripts/plan-rank/plan-test.c \
                  lbe-mini-gpsdo-control-core.c ../plat/plat-win.c $LIBS ) && "$O/b/plan-test.exe"; }
t_golden()  { ch rg; export PATH=/mingw64/bin:/usr/bin; rm -rf "$O/g"; bash "$S/phase1/golden.sh" "$WIN" "$O/g"; }
one() { local t0=$SECONDS; ( "t_$1" ) > "$O/$1.txt" 2>&1 < /dev/null; echo "$1: exit code $?, $(grep -c '^FAIL' "$O/$1.txt") failed, $((SECONDS - t0)) s"; }
[ $# -gt 0 ] || set -- output events servicew golden plan servicep  timing survey eventsp tui history package plat   # events and eventsp share ports
while [ $# -gt 0 ]; do for i in 1 2 3 4 5 6; do [ $# -gt 0 ] && { one "$1" & shift; }; done; wait; done
