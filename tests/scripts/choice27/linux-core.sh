#!/usr/bin/env bash
# linux-core.sh [NAME]... - the core tests of run-all.sh on real Linux (Raspberry Pi), simulator only, in groups side by side: about three
# minutes. After "make -f makefile.linux" in the project folder; output in /tmp/lc/NAME.txt. First run 2026-12-24 on a Pi 5, Debian 13.
set -u; R=$(cd "$(dirname "$0")/../../.." && pwd); cd "$R"; S=$R/tests/scripts; O=/tmp/lc; rm -rf $O; mkdir -p $O/b; export GPSDO_SIM=1; unset GPSDO_SIM_CHANNEL
cp build/linux/lbe-mini-gpsdo-control-cli $O/b/cli-posix.exe; PX=$O/b/cli-posix.exe
F="-O2 -Wall -Wextra -Werror"; L="$(pkg-config --cflags --libs hidapi-hidraw libcurl) -lm -lpthread"
gcc $F -Wno-unused-function -o $O/b/tool-posix.exe $S/phase3/chan-tool.c $L || echo "tool not built"
gcc $F -Wno-unused-function -Dsyslog=lbe_test_syslog -Dopenlog=lbe_test_openlog -o $O/b/events-test-posix.exe $S/choice27/events-test.c plat/plat-linux.c $S/phase2/stub/syslog-stub.c $L || echo "events-test not built"
gcc $F -Dsyslog=lbe_test_syslog -Dopenlog=lbe_test_openlog -o $O/b/timing-test $S/choice27/timing-test.c plat/plat-linux.c $S/phase2/stub/syslog-stub.c $L || echo "timing-test not built"
gcc $F -Wno-format-truncation -o $O/b/area-d-core $S/choice27/area-d-core.c plat/plat-linux.c $L || echo "area-d-core not built"
gcc $F -o $O/b/output-tool $S/choice27/output-tool.c core/lbe-mini-gpsdo-control-core.c plat/plat-linux.c -Icore $L || echo "output-tool not built"
sed -e 's#^win() .*#win() { echo "$1"; }#' -e "s#^/c/msys64/usr/bin/env MSYSTEM.*#cp $O/b/output-tool \"\$TOOL\" || exit 1#" -e '/^    gcc -O2 .*output-tool/d' \
  -e 's#/c/msys64/ucrt64/bin/python.exe#python3#; s#/c/msys64/usr/bin/env -i PATH=/usr/bin HOME=/tmp /c/msys64/usr/bin/bash#env -i PATH=/usr/bin:/bin HOME=/tmp bash#' -e 's#^HERE=.*tests/scripts/choice27;#HERE=$ROOT/tests/scripts/choice27;#' $S/choice27/output.sh > $O/b/output-linux.sh
ch() { export GPSDO_SIM_CHANNEL=$1; mkdir -p $O/x$1; export TMP=$O/x$1 TEMP=$O/x$1 TMPDIR=$O/x$1; }
t_service() { python3 -c 'import os, signal, sys; signal.signal(signal.SIGINT, signal.SIG_DFL); os.execvp(sys.argv[1], sys.argv[1:])' bash $S/phase3/service-test.sh $PX $O/b/tool-posix.exe $O/p; }
t_events() { ch f; python3 $S/choice27/area-c.py $PX $O/f $O/b/events-test-posix.exe; }
t_tui() { ch t; python3 $S/phase4/tui-test.py $PX $O/u; }
t_history() { ch rh; bash $S/phase8b/history8b.sh $PX $O/h; }
t_timing() { ch rt; $O/b/timing-test; mkdir -p $O/i; python3 $S/choice27/area-b.py $PX $O/i 21100 areabx; }
t_survey() { ch rs; mkdir -p $O/d/unit $O/d/py; GPSDO_DATA_DIR=$O/d/unit $O/b/area-d-core unit; python3 $S/choice27/area-d.py $PX $O/b/area-d-core $O/d/py; }
t_output() { bash $O/b/output-linux.sh $R $PX $PX $O/o; }
t_scripts() { bash $S/phase5/scripts-test.sh $R $O/s; }
one() { local t0=$SECONDS; ( "t_$1" ) > $O/$1.txt 2>&1 < /dev/null; echo "$1: exit code $?, $(grep -c '^FAIL' $O/$1.txt) failed, $((SECONDS-t0)) s"; }
for t in ${*:-service tui history events timing survey output scripts}; do one $t & [ $(jobs -r | wc -l) -lt 4 ] || wait -n; done; wait
grep -A3 '^FAIL' $O/*.txt | cut -c1-260 | head -70
