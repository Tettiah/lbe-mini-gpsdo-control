#!/usr/bin/env bash
# output.sh <root of the project> <cli.exe> <cli-posix.exe> <new workdir>
# Area A (setting the output): fractions, periods, several plans, the check after a write, read-only, the question, output
# off after a long loss of lock. Simulator only, own control channels, no network. Run with MSYS2 or Git Bash; about a
# minute. Needs gcc for output-tool.c (MSYS2 MINGW64) and MSYS2's python3 for the terminal part. Prints what fails and PASS.
[ $# -eq 4 ] || { echo "usage: output.sh <root> <cli.exe> <cli-posix.exe> <new workdir>" >&2; exit 2; }
mkdir -p "$4"; [ -z "$(ls -A "$4")" ] || { echo "$4 is not empty; give a new folder" >&2; exit 2; }
ROOT=$(cd "$1" && pwd); CLI=$(cd "$(dirname "$2")" && pwd)/$(basename "$2"); POSIX=$(cd "$(dirname "$3")" && pwd)/$(basename "$3")
HERE=$ROOT/tests/scripts/choice27; W=$(cd "$4" && pwd); TOOL=$W/output-tool.exe
export GPSDO_SIM=1; unset GPSDO_SIM_FAULT GPSDO_SIM_RELOCK GPSDO_SIM_STUCK GPSDO_SIM_MINUTE GPSDO_SIM_UNPLUGGED
win() { cygpath -m "$1"; }
/c/msys64/usr/bin/env MSYSTEM=MINGW64 /c/msys64/usr/bin/bash -lc "export TMP='$(win "$W")' TEMP='$(win "$W")'; cd '$ROOT/core' &&
    gcc -O2 -Wall -Wextra -Werror -o '$TOOL' ../tests/scripts/choice27/output-tool.c lbe-mini-gpsdo-control-core.c ../plat/plat-win.c -lhid -lsetupapi -lws2_32 -lwinhttp -static" || exit 1

begin() {                                              # begin NAME: an own folder, channel and simulator state
    N=$1; mkdir -p "$W/$N/d"; cd "$W/$N" || exit 1
    export GPSDO_SIM_CHANNEL=areaa$N TMP="$(win "$W/$N")" TEMP="$(win "$W/$N")" TMPDIR="$W/$N" XDG_RUNTIME_DIR="$W/$N" GPSDO_DATA_DIR="$(win "$W/$N/d")"
}
c() { "$CLI" --sim "$@" < /dev/null > out.txt 2> err.txt; RC=$?; tr -d '\r' < out.txt > o.txt; tr -d '\r' < err.txt > e.txt; }
ok() { if eval "$2"; then echo "ok     $N: $1"; else echo "FAIL   $N: $1 (rc $RC)"; head -5 o.txt e.txt; fi; }
has() { grep -qF -- "$1" o.txt; }
err() { grep -qF -- "$1" e.txt; }
serve() { "$CLI" --sim serve "$@" < /dev/null > serve.txt 2>&1 & SVC=$!; for _ in $(seq 60); do grep -q "Service ready" serve.txt && return; sleep 0.1; done; echo "FAIL   $N: the service does not start"; cat serve.txt; }

plans() {
    begin plans
    c plan 10M; ok "plan 10M" "[ $RC = 0 ] && has 'Exact plan for 10000000 Hz (in-spec VCO range):' && has '  Output         10000000.000 Hz'"
    cp o.txt first.txt
    c plan 10M --plan 1; ok "plan 1 is the plan" "[ \"\$(tail -n +2 o.txt)\" = \"\$(tail -n +2 first.txt)\" ] && has 'Exact plan 1 for'"
    c plan 1000.0625; ok "a fraction" "has 'Exact plan for 1000.0625 Hz' && has 'Output         1000.0625 Hz'"
    c plan 100us; ok "a period" "has 'Exact plan for 10000 Hz'"
    c plan 3ns; ok "a period without an end" "has 'about 333333333.333333333 Hz'"
    c plan 10000000.123456789; ok "the closest fraction" "has 'closest is 10000000.12 Hz, off by -0.003457 Hz (-0.3 ppb)'"
    c plan 365.000000001; ok "a tiny difference is not 0.0" "has 'off by -1e-09 Hz (-0.003 ppb)'"
    c plan 799999999; ok "whole hertz: the words as before" "[ $RC = 0 ] && { has 'Exact plan' || grep -Eq 'is not available; closest is [0-9]+ Hz, off by [+-][0-9]+ Hz \\([-0-9.]+ ppb\\):' o.txt; }"
    c plan 3ms; ok "a period that is too long" "[ $RC = 2 ] && err 'must be between about 1.231 ns and 2.739 ms'"
    c plan 1.0123456789M; ok "too many decimals" "[ $RC = 2 ] && err 'too many decimal places'"
    c plan 364; ok "too low" "[ $RC = 2 ] && err 'Frequency must be between 365 Hz and 812500000 Hz.'"
    c plan 364.9; ok "364.9 is not rounded up" "[ $RC = 2 ]"
    c plan 10M --plan 21; ok "--plan 21" "[ $RC = 2 ]"
    c plan 811000001 --plan 4; ok "fewer plans than asked for" "[ $RC = 2 ] && err 'plans'"
    c plans 10M; ok "plans: five" "[ $RC = 0 ] && [ \$(grep -c 'in-spec' o.txt) = 5 ] && has 'plan that is not in this list' && has 'GPS reference  97600 Hz'"
    c plans 10M -n 20; ok "plans -n 20" "[ \$(grep -c 'in-spec' o.txt) = 20 ]"
    c plans 10M -n 0; ok "-n 0" "[ $RC = 2 ]"
    c plans 10M -n 21; ok "-n 21" "[ $RC = 2 ]"
    c plans; ok "plans without a frequency" "[ $RC = 2 ]"
    c plans 10M -n 7; G=$(awk '$1 == 7 { print $2 }' o.txt)
    c set 10M --plan 7 -y --no-wait; ok "set --plan 7 writes number 7 of the list" "[ $RC = 0 ] && has 'GPS reference  $G Hz' && ! has Waiting"
    c plans 10M -n 7; ok "and the list marks it" "grep -q '^\\*  7 ' o.txt && has '* is the plan in the device.'"
    touch gone; export GPSDO_SIM_UNPLUGGED=gone; c plans 10M; ok "no device: no mark and no message" "[ $RC = 0 ] && ! has device && [ ! -s e.txt ]"; unset GPSDO_SIM_UNPLUGGED
    printf 'output=on\ndrive=8\nfrequency=1000.5\n' > prof; c load prof -y --no-wait; ok "a profile with a fraction" "[ $RC = 0 ] && has 'Applied and verified: 1000.500 Hz, 8 mA, output on.'"
    c set 3ns -y --no-wait; c save prof3 -y; ok "save a plan without a finite decimal" "grep -q '^frequency=333333333.333333333' prof3"
    c load prof3 -y; ok "and load it: it matches" "has 'already matches'"
    c set 10M -y --no-wait; c load prof3 -y --no-wait; ok "and load it again" "[ $RC = 0 ] && has 'about 333333333.333333333 Hz'"
    c output off; ok "a script is not asked (output)" "[ $RC = 0 ] && [ \"\$(cat o.txt)\" = 'Output off, verified.' ]"
    c drive 16; ok "a script is not asked (drive)" "[ $RC = 0 ] && [ \"\$(cat o.txt)\" = 'Drive 16 mA: +9.0 dBm at 10 MHz (vendor figure).' ]"
    c drive 8 -y; ok "drive -y" "[ $RC = 0 ]"
    c set 20M -y; ok "output off: the lock is not checked" "[ $RC = 0 ] && has 'The lock could not be checked: the output is off.'"
}

checks() {
    begin checks
    for f in gps_hz:'the GPS reference' n2_ls:N2_LS n2_hs:N2_HS n1_hs:N1_HS nc1_ls:NC1_LS nc2_ls:NC2_LS; do
        c set 12.3M -y --no-wait
        export GPSDO_SIM_STUCK=${f%%:*}; c load ../full -y; ok "read-back names ${f#*:}" "[ $RC = 1 ] && err 'does not match the profile: ${f#*:} is '"
        unset GPSDO_SIM_STUCK
    done
    printf 'output=on\ndrive=32\ngps_hz=97600\nn31=2\nn2_hs=10\nn2_ls=12500\nn1_hs=5\nnc1_ls=122\nnc2_ls=122\nbw=7\n' > prof
    for f in n31:N31 bw:BWSEL; do export GPSDO_SIM_STUCK=${f%%:*}; c load prof -y; ok "load: read-back names ${f#*:}" "[ $RC = 1 ] && err 'does not match the profile: ${f#*:} is ' && err 'only partly applied'"; unset GPSDO_SIM_STUCK; c set 10.7M -y --no-wait; done
    c set 1000 -y --no-wait; export GPSDO_SIM_STUCK=nc2_ls; c set 28.8M -y; ok "set: read-back names NC2_LS" "[ $RC = 1 ] && err 'does not match what was written: NC2_LS is ' && ! has 'Written and'"; unset GPSDO_SIM_STUCK
    c drive 32; export GPSDO_SIM_STUCK=drive; c drive 8; ok "drive is read back" "[ $RC = 1 ] && err 'Read-back shows the drive at 32 mA.' && ! has 'Drive 8'"
    export GPSDO_SIM_STUCK=output; c output off; ok "output is read back" "[ $RC = 1 ] && err 'still on'"; unset GPSDO_SIM_STUCK
    c set 28.8M -y; ok "waits for the lock" "[ $RC = 0 ] && grep -Eq 'PLL locked again after [67] s\\.' o.txt"
    c load prof -y; ok "load waits too" "[ $RC = 0 ] && has 'Applied and verified: ' && has 'PLL locked again after '"
}
nolock() {
    begin nolock
    export GPSDO_SIM_RELOCK=99; c set 28.8M -y; ok "no lock within 30 s" "[ $RC = 3 ] && has 'not locked yet' && err 'Written and verified, but the PLL has not locked within 30 s'"
}
nosignal() {
    begin nosignal
    export GPSDO_SIM_FAULT=0,60; c set 28.8M -y; ok "no GPS signal" "[ $RC = 0 ] && has 'The lock could not be checked: there is no GPS signal.'"
}
service() {
    begin service
    serve -t 26; c set 12M -y --no-wait
    sleep 5; "$CLI" --sim set 28.8M -y < /dev/null > slow.txt 2>&1 & s=$!
    sleep 1.5; T=$(date +%s%N); c info; T=$(( ($(date +%s%N) - T) / 1000000 ))
    ok "others can read during the wait ($T ms)" "[ $T -lt 1000 ] && has '28800000.000 Hz' && ! grep -q 'locked again' slow.txt"
    wait $s; RC=$?; ok "a client's set waits for the lock: 3 s" "[ $RC = 0 ] && grep -Eq 'locked again after [34] s' slow.txt"
    c output off -y; ok "a client's output -y" "[ $RC = 0 ] && has 'Output off, verified.'"
    c plans 28.8M; ok "plans marks the service's plan" "grep -q '^\\*  1 ' o.txt"
    c set 1000.5 -y --no-wait; ok "a fraction through the service" "[ $RC = 0 ] && has '1000.500 Hz'"
    c --read-only set 10M -y; ok "--read-only of the client" "[ $RC = 1 ] && err 'Read-only: nothing was changed. Leave out --read-only'"
    c set 10M -y --no-wait; ok "it held for that command only" "[ $RC = 0 ]"
    wait $SVC
}
readonly_() {
    begin readonly
    c save prof -y; c info; cp o.txt before.txt
    for a in "set 28.8M -y" "output off" "output off -y" "drive 8" "reg 1 2 --force" "load prof -y"; do
        c --read-only $a; ok "--read-only $a" "[ $RC = 1 ] && err 'Read-only: nothing was changed.' && [ ! -s o.txt ]"
        c $a --read-only; ok "$a --read-only" "[ $RC = 1 ] && err 'Read-only'"
    done
    c --read-only blink on; ok "blink stays" "[ $RC = 0 ]"
    c --read-only info; ok "reading stays, nothing has changed" "[ $RC = 0 ] && [ \"\$(cat o.txt)\" = \"\$(cat before.txt)\" ]"
    printf 'readonly=yes\noutput_off_after=off\nhistory=off\n' > ro.conf
    export GPSDO_SIM_COMMANDS=cmds.txt
    serve --config ro.conf -t 12; ok "the service says so" "grep -q '^Read-only: ' serve.txt"
    for a in "set 28.8M -y" "output off" "output off -y" "drive 8 -y" "reg 1 2 --force" "load prof -y"; do
        c $a; ok "a client is told: $a" "[ $RC = 1 ] && err 'Read-only: nothing was changed. The service was started so' && [ ! -s o.txt ]"
    done
    c blink on; ok "a client may blink" "[ $RC = 0 ]"
    c status -t 2; ok "and read" "[ $RC = 0 ]"
    c info; ok "nothing has changed" "[ \"\$(cat o.txt)\" = \"\$(cat before.txt)\" ]"
    ok "no such command reached the device" "! grep -Eq ' 0[1345] ' cmds.txt && grep -q ' 02 ' cmds.txt"
    wait $SVC; unset GPSDO_SIM_COMMANDS
    printf 'readonly=maybe\n' > bad.conf; c serve --config bad.conf -t 1; ok "readonly=maybe" "[ $RC = 2 ] && err 'line 1 is not understood'"
    printf 'readonly=no\nhistory=off\n' > rw.conf; serve --config rw.conf -t 3; c drive 8; ok "readonly=no" "[ $RC = 0 ]"; wait $SVC
}
lockoff() {                                            # a minute has 5 s here
    begin lockoff
    export GPSDO_SIM_MINUTE=5 GPSDO_SIM_FAULT=8,12
    serve --output-off-after 2 -t 24; ok "the service says so" "grep -q 'without lock for 2 min' serve.txt"
    sleep 5; c info; ok "still on before" "has 'Output     enabled'"; sleep 13
    c info; ok "off after two minutes without lock" "has 'Output     disabled'"
    sleep 4; c info; ok "it stays off once the lock is back" "has 'Output     disabled'"; wait $SVC
    ok "and it was said once" "[ \$(grep -c '^Output switched off: the PLL has been without lock for 2 min' serve.txt) = 1 ]"
}
lockoff2() {
    begin lockoff2
    export GPSDO_SIM_MINUTE=3 GPSDO_SIM_FAULT=7,8
    serve --read-only --output-off-after 1 -t 14; sleep 11; c info
    ok "read-only wins: the output stays on" "has 'Output     enabled'"; wait $SVC; ok "with a message" "[ \$(grep -c 'The output stays on: read-only' serve.txt) = 1 ]"
    printf 'output_off_after=off\n' > off.conf; serve --config off.conf -t 14; sleep 11; c info; ok "off: nothing happens" "has 'Output     enabled'"; wait $SVC; ok "and nothing is said" "! grep -q 'without lock' serve.txt"
    for v in 0x 1441 -1 maybe; do c serve --output-off-after $v -t 1; ok "--output-off-after $v" "[ $RC = 2 ] && err '1 to 1440'"; done
    c info --output-off-after 5; ok "it is for serve only" "[ $RC = 2 ]"
}
maths() {
    begin maths
    "$TOOL" unit | tr -d '\r'; "$TOOL" whole 1000 11 | tr -d '\r' > whole.txt; RC=${PIPESTATUS[0]}; ok "whole hertz as plan_search(): $(tail -1 whole.txt)" "[ $RC = 0 ]"
    /c/msys64/ucrt64/bin/python.exe "$(win "$HERE/output-math.py")" "$(win "$TOOL")" 800 5 | tr -d '\r' > math.txt; RC=${PIPESTATUS[0]}; ok "exact arithmetic: $(tail -1 math.txt)" "[ $RC = 0 ]"
}
pty() {
    N=pty; mkdir -p "$W/p"
    /c/msys64/usr/bin/env -i PATH=/usr/bin HOME=/tmp /c/msys64/usr/bin/bash -c 'exec python3 -u "$0" "$1" "$2"' "$HERE/output-pty.py" "$POSIX" "$W/p"
}
printf 'output=on\ndrive=16\ngps_hz=980000\nn31=1\nn2_hs=11\nn2_ls=500\nn1_hs=9\nnc1_ls=242\nnc2_ls=242\nbw=9\n' > "$W/full"
for t in plans checks nolock nosignal service readonly_ lockoff lockoff2 maths pty; do $t > "$W/$t.log" 2>&1 & while [ "$(jobs -r | wc -l)" -ge 6 ]; do sleep 0.2; done; done; wait
cat "$W"/*.log | grep -v '^ok'
n=$(cat "$W"/*.log | grep -c '^ok')
echo "$n checks passed"
if grep -q '^FAIL' "$W"/*.log || [ "$n" -lt 120 ]; then echo "FAIL"; exit 1; fi
echo "PASS"
