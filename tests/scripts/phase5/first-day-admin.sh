#!/usr/bin/env bash
# first-day-admin.sh - the first installation on a Raspberry Pi, the steps that need sudo in one go: 6 (package test), 7 (install, the service
# with the simulator), 10 (chrony, only watching, taken out again) and 11 (udev rule). Run it as your normal user; it asks for the
# password once. Before it, without sudo: "make -f makefile.linux deb", and deb-test.sh up to its first use of sudo (its packages
# are used again). Simulator only: it refuses to run with an LBE-Mini plugged in. Output also in ~/first-day-admin.txt.
set -u
cd "$(dirname "$0")/../../.." || exit 2
[ "$(id -u)" != 0 ] || { echo "run it as your normal user, without sudo"; exit 2; }
LOG=$HOME/first-day-admin.txt; P=lbe-mini-gpsdo-control; U=$P.service; BAD=0
grep -qis '1DD2.*2211' /sys/class/hidraw/hidraw*/device/uevent && { echo "an LBE-Mini is plugged in: unplug it first"; exit 2; }
sudo -v || exit 2
( while kill -0 $$ 2> /dev/null; do sudo -n -v 2> /dev/null; sleep 50; done ) > /dev/null 2>&1 & K=$!
ok() { if eval "$2"; then echo "ok    $1"; else echo "FAIL  $1"; BAD=1; fi; }
finish() { kill $K 2> /dev/null; echo; echo "first-day-admin: $1"; exit "$2"; }

main() {
echo "== 6. package test (some minutes)"
bash tests/scripts/phase5/deb-test.sh --gtk --yes --keep-build > deb-test.txt 2>&1; RC=$?
grep -E '^(FAIL|deb-test:)' deb-test.txt; ok "package test" "[ $RC = 0 ]"
[ $RC = 0 ] || finish "stopped: nothing was installed. Details in deb-test.txt and build/deb-test" 1

echo "== 7. install, the service with the simulator"
B=$(ls -t build/deb/${P}_*_arm64.deb | head -1); G=$(ls -t build/deb/${P}-gtk_*_arm64.deb | head -1)
sudo mkdir -p /etc/systemd/system/$U.d
printf '[Service]\nEnvironment=GPSDO_SIM=1\n' | sudo tee /etc/systemd/system/$U.d/sim.conf > /dev/null
sudo env DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends "./$B" "./$G" > apt.txt 2>&1; ok "packages installed" "[ $? = 0 ]"
sudo usermod -aG lbe-mini "$USER"
sudo systemctl daemon-reload
systemctl show -p Environment $U | grep -q GPSDO_SIM=1 || finish "stopped: the service would not use the simulator; it was not started" 1
sudo systemctl enable --now $U; sleep 4
ok "the service runs" "systemctl is-active -q $U"
sudo journalctl -u $U -n 20 --no-pager
sudo ls -la /run/$P
ok "it answers on the web page" "curl -s http://127.0.0.1:10111/status | grep -q '\"'"
systemd-analyze security $U --no-pager | tail -1

echo "== 11. udev rule"
udevadm verify /usr/lib/udev/rules.d/70-lbe-mini.rules; ok "udev rule" "[ $? = 0 ]"
ls -l /dev/hidraw* 2> /dev/null

echo "== 10. chrony, only watching (noselect)"
C1=/etc/chrony/conf.d/lbe-mini.conf; C2=/etc/systemd/system/chrony.service.d/lbe-mini.conf; S=/run/chrony.lbe-mini.sock
undo() { sudo rm -f $C1 $C2; sudo rmdir /etc/systemd/system/chrony.service.d 2> /dev/null; sudo sed -i '/^chrony=/d' /etc/$P.conf; sudo systemctl daemon-reload
    sudo systemctl restart chrony $U; sudo rm -f $S; }
sudo env DEBIAN_FRONTEND=noninteractive apt-get install -y chrony > apt-chrony.txt 2>&1; ok "chrony installed" "[ $? = 0 ]"
if [ -d /etc/chrony/conf.d ]; then
    trap 'undo' EXIT; trap 'exit 130' INT TERM HUP
    echo "refclock SOCK $S refid GPS precision 1e-3 poll 4 filter 16 noselect" | sudo tee $C1 > /dev/null
    sudo mkdir -p "$(dirname $C2)"; printf '[Service]\nExecStartPost=-+/bin/chown lbe-mini %s\n' $S | sudo tee $C2 > /dev/null
    echo "chrony=$S" | sudo tee -a /etc/$P.conf > /dev/null
    sudo systemctl daemon-reload; sudo systemctl restart chrony $U; echo "waiting 90 s for samples"; sleep 90
    ls -l $S; chronyc -n sources; sudo chronyc -n selectdata
    ok "chrony gets samples" "chronyc -c -n sources | awk -F, '\$3 == \"GPS\" && \$6 != 0 { f = 1 } END { exit !f }'"
    ok "chrony does not follow the simulator" "! chronyc -c -n sources | grep -Eq '^#,[*+],GPS'"
    sudo env GPSDO_SIM=1 $P-cli --sim chrony-status; echo "chrony-status: exit code $? (3 expected)"
    sudo journalctl -u $U -n 8 --no-pager
    trap - EXIT INT TERM HUP; undo; sleep 5
    ok "GPS is out of chrony again" "! chronyc -c -n sources | grep -q ',GPS,'"
    ok "both services run" "systemctl is-active -q $U && systemctl is-active -q chrony"
fi
[ $BAD = 0 ] && finish PASS 0; finish "FAIL, see above" 1
}
main 2>&1 | tee "$LOG"; exit "${PIPESTATUS[0]}"
