#!/usr/bin/env bash
# deb-test.sh [--yes] [--gtk] [--keep-build] - phase 5's exit criteria on the Raspberry Pi 5 (Debian 13 "Trixie").
# NOT YET RUN (2026-12-22): there was no Linux computer. The simulator only: it refuses to run with an LBE-Mini plugged
# in, and when the package or data of the service is already there, because it removes and purges what it installs.
#
#   --yes         do not wait for Enter after the plan
#   --gtk         also install, run (--version, --help) and remove the desktop app's package; brings in GTK 4
#   --keep-build  use the packages in build/deb-test from the last run
#
# The build always makes the desktop app's package too, so it needs libgtk-4-dev; a third build is without it (NO_GTK=1).
# If it is cut off (power, kill -9): see "After an interrupted run" in readme.md before you plug the device in.
#
# Prints a line for each check; exit code 1 if one fails, 2 if it cannot start. Output of the tools: build/deb-test/*.txt
set -u
P=lbe-mini-gpsdo-control; CLI=$P-cli; UNIT=$P.service
stop() { echo "deb-test: $*" >&2; exit 2; }
[ "$(uname -s)" = Linux ] || stop "only for Linux (the Raspberry Pi)"
[ "$(id -u)" != 0 ] || stop "run it as your normal user; it calls sudo where needed"
YES=; GTK=; KEEP=
for a; do case $a in --yes) YES=1;; --gtk) GTK=1;; --keep-build) KEEP=1;; *) stop "unknown option $a";; esac; done
for c in dpkg-deb dpkg-query apt-get sudo systemctl; do command -v $c > /dev/null || stop "$c is missing"; done
[ -d /run/systemd/system ] || stop "systemd is not running"
ROOT=$(cd "$(dirname "$0")/../../.." && pwd) || exit 2
W=$ROOT/build/deb-test; mkdir -p "$W" && cd "$W" || exit 2

# ---- nothing of anybody's may be lost ----
grep -qis '1DD2.*2211' /sys/class/hidraw/hidraw*/device/uevent && stop "an LBE-Mini is plugged in: unplug it first"
state() { dpkg-query -W -f '${db:Status-Status}' "$1" 2> /dev/null; }
for p in $P $P-gtk; do case $(state $p) in ''|not-installed) ;; *) stop "$p is installed or was removed without purge";; esac; done
for f in /etc/$P.conf /var/lib/$P /run/$P /etc/systemd/system/$UNIT /etc/systemd/system/$UNIT.d /etc/udev/rules.d/70-lbe-mini.rules \
         /usr/local/bin/$CLI /usr/local/bin/$P-gtk; do
    [ ! -e "$f" ] && [ ! -L "$f" ] || stop "$f exists: from an earlier 'make install' or yours. Move it away first"
done
DROP=/run/systemd/system/$UNIT.d

cat <<T
This test will do the following on $(hostname):
  as you:     build two versions of the packages, and one without the desktop app, in $ROOT/build, look into them,
              run $CLI --sim
  with sudo:  install them with apt-get (only these packages; without chrony$([ -n "$GTK" ] && echo ", with GTK 4 if it is missing"));
              write $DROP/sim.conf (GPSDO_SIM=1, so the service uses the simulator; gone after a restart);
              start, stop, enable and disable $UNIT;
              put a copy of our own udev rule in /etc/udev/rules.d for one check and take it away again;
              remove and purge the packages;
              install once more beside a made-up earlier install (its unit in /etc/systemd/system, /etc/$P.conf,
              /var/lib/$P), purge again and delete the made-up files.
It ends with nothing of our packages on the system but the account lbe-mini. Libraries$([ -n "$GTK" ] && echo " and GTK 4") that apt brought in stay
("sudo apt autoremove" lists them and asks). No device is used, nothing is sent anywhere.
T
[ -n "$YES" ] || read -r -p "Enter to start, Ctrl+C to leave: " _ || exit 2

BAD=0; INST=; FAKE=; OLD=
check() { if eval "$2"; then echo "ok    $1"; else echo "FAIL  $1"; BAD=1; fi; }
part() { echo; echo "== $1"; }
old_away() { sudo rm -f /etc/systemd/system/$UNIT /etc/$P.conf; sudo rm -rf "/var/lib/${P:?}"; OLD=; }     # only what this test made up
cleanup() {
    [ -z "$FAKE" ] || sudo rm -f /etc/udev/rules.d/70-lbe-mini.rules
    [ -z "$INST" ] || { echo "taking the packages away again"; sudo systemctl disable --now $UNIT 2> /dev/null; sudo dpkg --purge $P-gtk $P > /dev/null 2>&1; }
    [ -z "$OLD" ] || old_away
    sudo -n true 2> /dev/null && { sudo rm -f "$DROP/sim.conf"; sudo rmdir "$DROP" 2> /dev/null; sudo systemctl daemon-reload; }
}
trap cleanup EXIT
trap 'exit 130' INT TERM HUP

part "build (test versions, one newer than the other)"
if [ -z "$KEEP" ]; then
    for s in 20200101.1 20200101.2; do
        (cd "$ROOT" && env -u GPSDO_SIM DEB_OUT="$W/$s" STAMP=$s sh tools/build-deb.sh) > build-$s.txt 2>&1 || { tail -20 build-$s.txt; stop "the build failed: $W/build-$s.txt"; }
    done
    (cd "$ROOT" && env -u GPSDO_SIM DEB_OUT="$W/nogtk" STAMP=20200101.3 NO_GTK=1 sh tools/build-deb.sh) > build-nogtk.txt 2>&1; RC=$?
    check "NO_GTK=1 builds the first package only (rc $RC)" "[ $RC = 0 ] && [ \$(ls nogtk/*.deb | wc -l) = 1 ] && [ -e nogtk/${P}_*.deb ]"
    check "no compiler warning" "! grep -E 'warning: .*\[-W' build-*.txt"
    check "the simulator test ran in the build" "grep -q 'test: PASS' build-20200101.1.txt"
fi
A=$(ls "$W"/20200101.1/${P}_*.deb) && B=$(ls "$W"/20200101.2/${P}_*.deb) || stop "no packages in $W"
[ "$(printf '%s\n' "$A" "$B" | wc -l)" = 2 ] || stop "more than one build in $W/20200101.*: run it without --keep-build"
AG=${A/${P}_/$P-gtk_}; BG=${B/${P}_/$P-gtk_}
VA=$(dpkg-deb -f "$A" Version); VB=$(dpkg-deb -f "$B" Version); APP=${VA%%+*}
check "$APP < $VA < $VB < 1.1.0 < 1.4.0" "dpkg --compare-versions $APP lt $VA && dpkg --compare-versions $VA lt $VB && dpkg --compare-versions $VB lt 1.1.0"
if command -v lintian > /dev/null; then lintian --no-tag-display-limit "$A" "$AG" > lintian.txt 2>&1; cat lintian.txt; check "lintian: no errors" "! grep -q '^E:' lintian.txt"
else echo "skip  lintian (sudo apt install lintian)"; fi

part "contents"
dpkg-deb -c "$A" | tee contents.txt | awk '{print $6}' | grep -v '/$' | sed 's/^\.//' | sort > files.txt
dpkg-deb -c "$AG" > contents-gtk.txt
for f in /usr/bin/$CLI /usr/lib/udev/rules.d/70-lbe-mini.rules /usr/lib/systemd/system/$UNIT /etc/$P.conf /usr/lib/sysusers.d/$P.conf \
         /usr/share/doc/$P/examples/chrony-lbe-mini.conf /usr/share/doc/$P/examples/chrony-pps.conf /usr/share/doc/$P/examples/$P.conf /usr/share/doc/$P/license.txt /usr/share/doc/$P/pi5-pps.md \
         /usr/share/doc/$P/copyright /usr/share/man/man1/$CLI.1.gz; do check "$f" "grep -qxF $f files.txt"; done
check "nothing of GTK in the headless package" "! grep -Eq 'gtk|/applications/' files.txt && ! dpkg-deb -f '$A' Depends Recommends | grep -q libgtk"
check "the help guide is not compressed (the app opens it)" "grep -q '/usr/share/doc/$P/$P-help.pdf\$' contents-gtk.txt"
check "all files belong to root" "! awk '{print \$2}' contents.txt contents-gtk.txt | grep -qv '^root/root\$'"
rm -rf "${W:?}/ctl" && dpkg-deb -e "$A" ctl && cat ctl/postinst ctl/prerm ctl/postrm > scripts.txt
check "the configuration is a conffile, and the only one" "[ \"\$(cat ctl/conffiles)\" = /etc/$P.conf ]"
check "generated: the account" "grep -q 'systemd-sysusers.* $P.conf' ctl/postinst"
check "generated: try-restart on an upgrade" "grep -Eq 'deb-systemd-invoke try-restart .*$P' ctl/postinst"
check "generated: no start and no first enable" "! grep -Eq 'deb-systemd-invoke (start|restart)|_dh_action=' scripts.txt && grep -q 'debian-installed' ctl/postinst"
check "stop on remove, purge of the links" "grep -q 'deb-systemd-invoke stop' ctl/prerm && grep -q 'deb-systemd-helper purge' ctl/postrm"
check "hardening: PIE, full RELRO" "dpkg-deb --fsys-tarfile '$A' | tar -xO ./usr/bin/$CLI > cli.bin; readelf -h cli.bin | grep -q 'DYN' && readelf -d cli.bin | grep -q 'BIND_NOW\|FLAGS.*NOW'"

part "install"
APT="sudo env DEBIAN_FRONTEND=noninteractive apt-get -y --no-install-recommends --allow-downgrades"
apt-get -s --no-install-recommends install "$A" > plan.txt 2>&1 || { cat plan.txt; stop "apt cannot install it"; }
check "apt would remove nothing and bring in no GTK" "! grep -Eq '^Remv ' plan.txt && ! grep -Eq '^Inst libgtk' plan.txt"
! grep -Eq '^Remv ' plan.txt || stop "stopped before anything was installed: see $W/plan.txt"
sudo mkdir -p "$DROP" && printf '[Service]\nEnvironment=GPSDO_SIM=1\n' | sudo tee "$DROP/sim.conf" > /dev/null || stop "sudo failed"
# our own rule, as an earlier "make install" leaves it
FAKE=1; sudo install -m 644 "$ROOT/plat/70-lbe-mini.rules" /etc/udev/rules.d/70-lbe-mini.rules
INST=1; $APT install "$A" > install.txt 2>&1; RC=$?
check "apt-get install (rc $RC)" "[ $RC = 0 ]"
check "it warns about /etc/udev/rules.d/70-lbe-mini.rules and leaves it" "grep -q 'WARNING' install.txt && grep -q '/etc/udev/rules.d/70-lbe-mini.rules' install.txt && [ -e /etc/udev/rules.d/70-lbe-mini.rules ]"
sudo rm -f /etc/udev/rules.d/70-lbe-mini.rules; FAKE=; sudo udevadm control --reload-rules
check "the service is neither enabled nor started" "[ \"\$(systemctl is-enabled $UNIT)\" = disabled ] && ! systemctl is-active -q $UNIT"
check "the account lbe-mini: no login, a group of its own" "getent passwd lbe-mini | grep -q nologin && getent group lbe-mini > /dev/null"
check "systemd-analyze verify finds nothing in the unit" "[ -z \"\$(systemd-analyze verify $UNIT 2>&1 | grep $UNIT)\" ]"
check "udevadm verify accepts the rule" "udevadm verify /usr/lib/udev/rules.d/70-lbe-mini.rules > udev.txt 2>&1"
check "the manual page opens" "man -w $CLI > /dev/null && [ -z \"\$(man --warnings -l /usr/share/man/man1/$CLI.1.gz 2>&1 > /dev/null)\" ]"

part "commands as $(id -un), without sudo"
mkdir -p run && chmod 700 run
me() { env -u GPSDO_SIM XDG_RUNTIME_DIR= TMPDIR="$W/run" $CLI --sim "$@"; }
check "--version" "[ \"\$(command -v $CLI)\" = /usr/bin/$CLI ] && me --version | grep -q '^$CLI $APP '"
for c in info diag "status -t 2" "plan 10M" presets "set 28.8M -y"; do check "$c" "me $c > out.txt 2>&1"; done
check "log" "rm -f t.csv; me log -t 3 -o t.csv > out.txt 2>&1 && [ \$(wc -l < t.csv) -ge 3 ]"

part "the service with the simulator"
sudo systemctl daemon-reload; sudo systemctl start $UNIT; sleep 3
up() { systemctl is-active -q $UNIT; }; pid() { systemctl show -p MainPID --value $UNIT; }
check "it runs with the simulator" "up && systemctl show -p Environment $UNIT | grep -q GPSDO_SIM=1"
up || journalctl -u $UNIT -n 20 --no-pager
check "as lbe-mini, not root" "[ \"\$(ps -o user= -p \$(pid))\" = lbe-mini ]"
check "status server on 127.0.0.1:10111" "exec 7<>/dev/tcp/127.0.0.1/10111 && printf 'GET /status HTTP/1.0\r\nHost: localhost\r\n\r\n' >&7 && timeout 5 cat <&7 | grep -q '\"app\"'"
{ exec 7>&-; } 2> /dev/null      # in braces: "exec ... 2> /dev/null" alone would hide every later error message
# you in the group lbe-mini, for this command only; the usual way is usermod -aG and a new login
grp() { sudo setpriv --reuid="$(id -u)" --regid="$(getent group lbe-mini | cut -d: -f3)" --clear-groups env XDG_RUNTIME_DIR= TMPDIR="$W/run" $CLI --sim "$@"; }
check "a user in the group lbe-mini uses it" "grp info > out.txt 2>&1 && grp status -t 2 > out.txt 2>&1"
check "and is told that servers belong to the service (so the command went through it)" "! grp nmea -t 1 > out.txt 2>&1; grep -q 'does not run through the service' out.txt"

part "upgrade"
echo "# deb-test" | sudo tee -a /etc/$P.conf > /dev/null
p1=$(pid); $APT install "$B" > upgrade.txt 2>&1; RC=$?; sleep 3
check "to $VB while it runs: restarted" "[ $RC = 0 ] && up && [ \$(pid) != $p1 ] && [ \"\$(dpkg-query -W -f '\${Version}' $P)\" = $VB ]"
check "a changed configuration is kept without a question" "tail -1 /etc/$P.conf | grep -q deb-test"
check "still not enabled" "[ \"\$(systemctl is-enabled $UNIT)\" = disabled ]"
sudo systemctl stop $UNIT; $APT install --reinstall "$B" > reinstall.txt 2>&1
check "again while it is stopped: stays stopped" "! up"
sudo systemctl enable $UNIT 2> /dev/null; $APT install --reinstall "$B" > reinstall2.txt 2>&1
check "enabled but stopped: stays enabled and stopped" "! up && [ \"\$(systemctl is-enabled $UNIT)\" = enabled ]"
sudo systemctl disable $UNIT 2> /dev/null      # not longer than needed: the simulator's drop-in does not survive a restart

if [ -n "$GTK" ]; then
    part "the desktop app's package"
    apt-get -s --no-install-recommends install "$BG" > plan-gtk.txt 2>&1
    check "apt would remove nothing" "! grep -Eq '^Remv ' plan-gtk.txt"
    if ! grep -Eq '^Remv ' plan-gtk.txt; then
        $APT install "$BG" > install-gtk.txt 2>&1; RC=$?
        check "install (rc $RC)" "[ $RC = 0 ]"
        check "--version and --help" "$P-gtk --version | grep -q '^$P-gtk $APP ' && $P-gtk --help > /dev/null"
        ! command -v desktop-file-validate > /dev/null || check "menu entry" "desktop-file-validate /usr/share/applications/com.stratuo.$P.desktop"
        check "help guide and licence where the app looks" "[ -s /usr/share/doc/$P/$P-help.pdf ] && [ -s /usr/share/doc/$P/license.txt ]"
        sudo dpkg --purge $P-gtk > purge-gtk.txt 2>&1
        check "purged; the headless package stays" "[ ! -e /usr/bin/$P-gtk ] && [ -x /usr/bin/$CLI ]"
    fi
fi

part "remove"
sudo systemctl start $UNIT; sleep 2; check "the service runs" up
echo test | sudo tee /var/lib/$P/history.bin > /dev/null
sudo systemctl enable $UNIT 2> /dev/null       # purge must take the link away
sudo dpkg --remove $P > remove.txt 2>&1; RC=$?
check "removed, the service is stopped" "[ $RC = 0 ] && ! up && ! pgrep -u lbe-mini > /dev/null"
check "configuration and history are kept, everything else is gone" "[ -e /etc/$P.conf ] && sudo test -e /var/lib/$P/history.bin && ! xargs -a files.txt ls -d 2> /dev/null | grep -v '^/etc/$P.conf\$'"
part "purge"
sudo dpkg --purge $P > purge.txt 2>&1; RC=$?; [ $RC != 0 ] || INST=
check "purged" "[ $RC = 0 ] && [ -z \"\$(state $P | grep -v not-installed)\" ]"
check "configuration, history and the link of 'enable' are gone" "[ ! -e /etc/$P.conf ] && ! sudo test -e /var/lib/$P && [ ! -L /etc/systemd/system/multi-user.target.wants/$UNIT ]"

part "beside an earlier make install-service (made up; its service is not started)"
OLD=1; dpkg-deb --fsys-tarfile "$B" | tar -xO ./usr/lib/systemd/system/$UNIT > old.service
sudo install -m 644 old.service /etc/systemd/system/$UNIT
{ cat "$ROOT/plat/$P.conf"; echo "# deb-test: old"; } | sudo tee /etc/$P.conf > /dev/null
sudo mkdir -p /var/lib/$P; echo old | sudo tee /var/lib/$P/history.bin > /dev/null
INST=1; $APT -o Dpkg::Options::=--force-confold install "$B" > old.txt 2>&1; RC=$?
check "installed, the old unit is named, nothing started (rc $RC)" "[ $RC = 0 ] && grep -q '^    /etc/systemd/system/$UNIT' old.txt && ! up"
check "its configuration is kept (--force-confold)" "tail -1 /etc/$P.conf | grep -q 'deb-test: old'"
sudo dpkg --purge $P > old-purge.txt 2>&1; RC=$?; [ $RC != 0 ] || INST=
check "purge keeps its history and says so, and leaves its unit" "[ $RC = 0 ] && sudo test -e /var/lib/$P/history.bin && grep -q 'is kept' old-purge.txt && [ -e /etc/systemd/system/$UNIT ]"
old_away

part "what is left"
sudo rm -f "$DROP/sim.conf"; sudo rmdir "$DROP"; sudo systemctl daemon-reload
sudo find /etc /usr /var/lib /var/log /run -xdev \( -name '*lbe-mini*' -o -name '*lbe_mini*' \) ! -path "$ROOT/*" ! -path '/var/lib/apt/*' ! -path '/run/systemd/units/*' ! -path '/var/log/journal/*' 2> /dev/null > left.txt
cat left.txt; check "nothing is left in /etc, /usr, /var/lib, /var/log and /run" "[ ! -s left.txt ]"
check "the account lbe-mini stays (sudo userdel lbe-mini)" "getent passwd lbe-mini > /dev/null"
rm -rf "${W:?}/run" "${W:?}/ctl"
echo; [ $BAD = 0 ] && echo "deb-test: PASS ($VA)" || echo "deb-test: FAILED, details in $W/*.txt"
exit $BAD
