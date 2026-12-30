#!/usr/bin/env bash
# app-clock.sh [DIR] - the Pi desktop app with a wrong computer clock (GPSDO_SIM_CLOCK), simulator only, on a screen that nobody sees
# (labwc, headless): the dates in its history.bin, and a picture of the page History, which has to show the graph at its right end.
# Linux only, after "make -f makefile.linux gui". About 80 seconds. DIR (default /tmp/lbe-gclk) gets res.txt and pic*.png.
set -u; export R=$(cd "$(dirname "$0")/../../.." && pwd) D=${1:-/tmp/lbe-gclk} XDG_RUNTIME_DIR=/tmp/lbe-rt; mkdir -p -m 700 $XDG_RUNTIME_DIR; mkdir -p "$D/home" "$D/cfg"
cat > $D/look.py <<'P'
import struct, sys
b = open(sys.argv[1], 'rb').read(); n = struct.unpack('<I', b[24:28])[0]; u = [struct.unpack('<I', b[280 + 96*i:284 + 96*i])[0] for i in range(n)]
a, z = int(sys.argv[2]), int(sys.argv[3]); ok = n >= 12 and all(a - 2 <= x <= z + 2 for x in u) and all(x < y for x, y in zip(u, u[1:]))
print('%s  %s: %d samples, first %+d s after the start, last %+d s from the end' % ('ok   ' if ok else 'FAIL ', sys.argv[4], n, u[0] - a if u else 0, u[-1] - z if u else 0))
P
cat > $D/run.sh <<'S'
export HOME=$D/home XDG_CONFIG_HOME=$D/home/c XDG_DATA_HOME=$D/home/d GPSDO_SIM=1 GTK_A11Y=none; wlr-randr --output HEADLESS-1 --custom-mode 1280x720
for c in -8500:8 -8500:0 86400:8; do
  h=$D/h$(date +%s%N); mkdir -p $h; t0=$(date +%s)
  GPSDO_SIM_CHANNEL=g$$ GPSDO_SIM_CLOCK=$c timeout -s TERM 25 $R/build/linux/lbe-mini-gpsdo-control-gtk --sim --page history --range 5m --history-dir $h > $D/o.txt 2>&1 & q=$!
  sleep 20; grim $D/pic$c.png; wait $q; python3 $D/look.py $h/history.bin $t0 $(date +%s) "clock $c" >> $D/res.txt 2>&1; done; touch $D/done
S
rm -f $D/res.txt $D/done
WLR_RENDERER=pixman WLR_BACKENDS=headless WLR_LIBINPUT_NO_DEVICES=1 timeout 150 dbus-run-session labwc -C $D/cfg -s "bash $D/run.sh" > $D/labwc.log 2>&1 & L=$!
for i in $(seq 120); do sleep 1; [ -e $D/done ] && break; done; kill $(pgrep -u $USER -f "^labwc -C $D/cfg"); wait $L; cat $D/res.txt; grep -q "^FAIL" $D/res.txt || [ "$(grep -c "^ok" $D/res.txt)" != 3 ] && { echo "RESULT: FAIL"; exit 1; }; echo "RESULT: PASS"
