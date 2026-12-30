#!/usr/bin/env bash
# clock.sh CLI WORKDIR - the history's dates when the computer's clock is wrong: clock-test.c (and that the old rule fails it),
# then "serve --history" with GPSDO_SIM_CLOCK. Simulator only. Linux, or MSYS2's POSIX shell. About three minutes.
set -u
HERE=$(cd "$(dirname "$0")" && pwd); R=$(cd "$HERE/../../.." && pwd); CLI=$(realpath "$1"); mkdir -p "$2"; cd "$2" || exit 2; bad=0
export GPSDO_SIM=1 GPSDO_SIM_CHANNEL=clock$$ TMPDIR=$PWD XDG_RUNTIME_DIR=$PWD
check() { if eval "$2"; then echo "ok    $1"; else echo "FAIL  $1"; bad=1; fi; }
if [ "$(uname -s)" = Linux ]; then L="$(pkg-config --cflags --libs hidapi-hidraw libcurl) -lm -lpthread"; X=""
else L="-lm -lpthread"; X="-DLBE_NO_HID -DLBE_NO_CURL"; fi
B="gcc -O2 -Wall -Wextra -Werror -Wno-unused-function $X -Dsyslog=lbe_test_syslog -Dopenlog=lbe_test_openlog"
S="$HERE/clock-test.c $R/plat/plat-linux.c $R/tests/scripts/phase2/stub/syslog-stub.c"
$B -o clock-test $S $L && $B -DOLD_RULE -o clock-old $S $L; check "clock-test built" "[ -x clock-test ] && [ -x clock-old ]"
check "unit tests: $(./clock-test | tail -3 | tr '\n' ' ')" "./clock-test > /dev/null"
check "the rule from before fails them ($(./clock-old | grep -c '^FAIL line') checks)" "[ -x clock-old ] && ! ./clock-old > /dev/null"
# times FILE T0 T1 [MIN]: the one-second samples lie in T0..T1, in order, at least MIN
times() { python3 - "$@" <<'P'
import struct, sys
b = open(sys.argv[1], 'rb').read(); n = struct.unpack('<I', b[24:28])[0]
u = [struct.unpack('<I', b[280 + 96 * i:284 + 96 * i])[0] for i in range(n)]; lo, hi, least = (int(x) for x in sys.argv[2:5])
print('%d samples, first %+d s, last %+d s from the end' % (n, u[0] - lo if u else 0, u[-1] - hi if u else 0))
sys.exit(0 if n >= least and all(lo - 2 <= x <= hi + 2 for x in u) and all(x < y for x, y in zip(u, u[1:])) else 1)
P
}
run() { rm -rf "$1"; mkdir "$1"; t0=$(date +%s); GPSDO_SIM_CHANNEL=clock$$$1 GPSDO_SIM_CLOCK=$2 "$CLI" --sim serve --history "$PWD/$1" -t "$3" > "$1.out" 2> "$1.err" < /dev/null; echo "$t0 $(date +%s)" > "$1.t"; }
run a -8500:8 20 & run b -8500:0 140 & run c 86400:8 20 & run d 0:8 20 & wait
for k in "a 14 two hours slow for 8 s" "b 120 slow for good" "c 14 a day fast for 8 s" "d 14 right, but not yet called so"; do
    set -- $k; n=$1; least=$2; shift 2
    check "$*: $(times $n/history.bin $(cat $n.t) $least)" "times $n/history.bin $(cat $n.t) $least > /dev/null"
done
check "the wrong clock is named once, after two minutes: $(grep -h 'clock is' b.out)" "[ $(grep -c 'clock is 8[45][0-9][0-9] s slow' b.out) = 1 ] && ! grep -q 'clock is' a.out c.out d.out"
[ $bad = 0 ] && echo "RESULT: PASS" || echo "RESULT: FAIL"; exit $bad
