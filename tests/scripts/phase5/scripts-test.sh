#!/bin/sh
# scripts-test.sh ROOT WORKDIR - runs the maintainer scripts of debian/ with /bin/sh (dash) and made-up commands.
#
# The part debhelper would generate is written here after its templates of 13.24 (dh_installsystemd --no-enable
# --no-start --restart-after-upgrade, dh_installsysusers), read on sources.debian.org on 2026-12-22. deb-test.sh looks
# at the really generated scripts. Absolute paths are moved into WORKDIR/fs; nothing outside WORKDIR is touched.
set -u
ROOT=${1:?usage: scripts-test.sh ROOT WORKDIR}; W=${2:?usage: scripts-test.sh ROOT WORKDIR}
P=lbe-mini-gpsdo-control
mkdir -p "$W/bin" "$W/s"; W=$(cd "$W" && pwd)
F=${W:?}/fs; LOG=$W/calls.txt; BAD=0
rm -f "${W:?}/running" "${W:?}"/fail-*
check() { if eval "$2"; then echo "ok    $1"; else echo "FAIL  $1"; BAD=1; fi; }

for c in systemctl deb-systemd-invoke deb-systemd-helper udevadm systemd-sysusers; do
    cat > "$W/bin/$c" <<S
#!/bin/sh
echo "$c \$*" >> "$LOG"
[ ! -e "$W/fail-$c" ] || exit 1
# only a running service is restarted by try-restart; stop ends it
case "$c \$1" in
    "deb-systemd-invoke stop") rm -f "$W/running" ;;
    "deb-systemd-invoke try-restart") [ ! -e "$W/running" ] || echo restarted >> "$LOG" ;;
    "deb-systemd-invoke restart"|"deb-systemd-invoke start"|"systemctl start"|"systemctl enable") : > "$W/running"; echo STARTED >> "$LOG" ;;
esac
exit 0
S
    chmod +x "$W/bin/$c"
done

cat > "$W/gen.postinst" <<'S'
case "$1" in configure|abort-upgrade|abort-deconfigure|abort-remove)
    systemd-sysusers ${DPKG_ROOT:+--root="$DPKG_ROOT"} lbe-mini-gpsdo-control.conf ;;
esac
case "$1" in configure|abort-upgrade|abort-deconfigure|abort-remove)
    deb-systemd-helper update-state lbe-mini-gpsdo-control.service > /dev/null || true
    if [ -z "$DPKG_ROOT" ] && [ -d /run/systemd/system ]; then
        systemctl --system daemon-reload > /dev/null || true
        if [ -n "$2" ]; then deb-systemd-invoke try-restart lbe-mini-gpsdo-control.service > /dev/null || true; fi
    fi ;;
esac
S
: > "$W/gen.prerm"
cat > "$W/gen.postrm" <<'S'
if [ "$1" = purge ]; then deb-systemd-helper purge lbe-mini-gpsdo-control.service > /dev/null || true; fi
if [ "$1" = remove ] && [ -d /run/systemd/system ]; then systemctl --system daemon-reload > /dev/null || true; fi
S
for m in postinst prerm postrm; do
    sed -e "/^#DEBHELPER#\$/{r $W/gen.$m
d}" "$ROOT/debian/$P.$m" > "$W/s/raw.$m"
    # the folders of the scripts, moved below $F
    sed -e "s#/run/systemd/system#$F&#g;s#/etc/udev/#$F&#g;s#/etc/systemd/#$F&#g;s#/usr/local/#$F&#g;s#/var/lib/#$F&#g" \
        "$W/s/raw.$m" > "$W/s/$m"
    check "$m: syntax (sh -n), LF" "sh -n '$W/s/$m' && ! grep -q \"\$(printf '\\r')\" '$ROOT/debian/$P.$m'"
done
sed "/^#DEBHELPER#\$/d;s#/usr/local/#$F&#g" "$ROOT/debian/$P-gtk.postinst" > "$W/s/gtk.postinst"
check "gtk postinst: syntax" "sh -n '$W/s/gtk.postinst'"
grep -v '^ *#' "$W/s/postrm" | grep 'rm -' > "$W/rm.txt"
check "purge has one removal, at a fixed path (here below the test folder)" \
    "[ \$(wc -l < '$W/rm.txt') = 1 ] && grep -qF '\"\$DPKG_ROOT$F/var/lib/$P\"' '$W/rm.txt'"
[ $BAD = 0 ] || { echo "scripts-test: FAILED, the scripts were not run"; exit 1; }

fresh() {   # a system with systemd, the user's own files and the service's data
    rm -rf "${F:?}"
    rm -f "${W:?}/running" "${W:?}"/fail-*
    mkdir -p "$F/run/systemd/system" "$F/etc/udev/rules.d" "$F/etc/systemd/system" "$F/usr/local/bin" \
             "$F/var/lib/$P" "$F/var/lib/other" "$F/home/user/.config/$P" "$F/home/user/.local/share/$P"
    echo h > "$F/var/lib/$P/history.bin"; echo o > "$F/var/lib/other/keep"
    echo k > "$F/home/user/.config/$P/gtk.ini"; echo k > "$F/home/user/.local/share/$P/history.bin"
}
run() {     # run SCRIPT ARGS...: RC, calls in $LOG, output in $W/out.txt
    s=$1; shift; : > "$LOG"
    env -u DPKG_ROOT PATH="$W/bin:/usr/bin:/bin" sh "$W/s/$s" "$@" > "$W/out.txt" 2>&1; RC=$?
}
called() { grep -q "^$1" "$LOG"; }

fresh; run postinst configure ""
check "first install: rc 0, account made, rules read again, no warning" "[ $RC = 0 ] && called 'systemd-sysusers $P.conf' && called 'udevadm control --reload-rules' && [ ! -s '$W/out.txt' ]"
check "first install: nothing enabled, started or restarted" "[ ! -e '$W/running' ] && ! grep -Eq 'STARTED|restart|enable' '$LOG'"
run postinst configure ""; check "the same again (idempotent)" "[ $RC = 0 ] && [ ! -e '$W/running' ]"

: > "$W/running"; run prerm upgrade 2.0
check "upgrade, old prerm: the service is not stopped" "[ $RC = 0 ] && [ -e '$W/running' ] && [ ! -s '$LOG' ]"
run postrm upgrade 2.0
check "upgrade, old postrm: nothing removed" "[ $RC = 0 ] && [ -e '$F/var/lib/$P/history.bin' ] && [ ! -s '$LOG' ]"
run postinst configure 1.0
check "upgrade while it runs: restarted" "[ $RC = 0 ] && grep -q '^restarted' '$LOG' && [ -e '$W/running' ]"
rm -f "${W:?}/running"; run postinst configure 1.0
check "upgrade while it is stopped: stays stopped" "[ $RC = 0 ] && ! grep -Eq '^restarted|STARTED' '$LOG' && [ ! -e '$W/running' ]"

: > "$W/running"; run prerm remove
check "remove: the service is stopped" "[ $RC = 0 ] && called 'deb-systemd-invoke stop $P.service' && [ ! -e '$W/running' ]"
run prerm remove; check "remove when it is not running" "[ $RC = 0 ]"
run prerm remove in-favour other 1.0; check "remove in favour of another package" "[ $RC = 0 ] && called 'deb-systemd-invoke stop'"
: > "$W/fail-deb-systemd-invoke"; run prerm remove; check "remove goes on when stopping fails" "[ $RC = 0 ]"; rm -f "${W:?}"/fail-*
run postrm remove
check "remove keeps the history" "[ $RC = 0 ] && [ -e '$F/var/lib/$P/history.bin' ] && called 'udevadm control' && called 'systemctl --system daemon-reload'"
run postrm purge
check "purge removes the service's folder" "[ $RC = 0 ] && [ ! -e '$F/var/lib/$P' ]"
check "purge leaves other folders and the users' homes" "[ -e '$F/var/lib/other/keep' ] && [ -e '$F/home/user/.config/$P/gtk.ini' ] && [ -e '$F/home/user/.local/share/$P/history.bin' ]"
run postrm purge; check "purge twice" "[ $RC = 0 ]"

for a in "abort-upgrade 2.0" "abort-remove" "abort-remove in-favour other 1.0" "abort-deconfigure in-favour other 1.0 removing third 1.0"; do
    fresh; : > "$W/running"; run postinst $a
    check "postinst $a" "[ $RC = 0 ] && [ -e '$W/running' ] && ! grep -q STARTED '$LOG'"
done
for a in "failed-upgrade 1.0 2.0" "deconfigure in-favour other 1.0"; do
    fresh; : > "$W/running"; run prerm $a; check "prerm $a: not stopped" "[ $RC = 0 ] && [ -e '$W/running' ]"
done
for a in "failed-upgrade 1.0 2.0" "abort-install" "abort-install 1.0 2.0" "abort-upgrade 1.0 2.0" "disappear other 1.0"; do
    fresh; run postrm $a; check "postrm $a: nothing removed" "[ $RC = 0 ] && [ -e '$F/var/lib/$P/history.bin' ]"
done

fresh; echo r > "$F/etc/udev/rules.d/70-lbe-mini.rules"; echo u > "$F/etc/systemd/system/$P.service"; echo c > "$F/usr/local/bin/$P-cli"
mkdir -p "$F/usr/local/share/man/man1"; echo m > "$F/usr/local/share/man/man1/$P-cli.1"
run postinst configure ""
check "files of an earlier make install: all four named" "[ $RC = 0 ] && grep -q WARNING '$W/out.txt' && [ \$(grep -c '^    /' '$W/out.txt') = 4 ]"
check "with what to run then: the old program goes on until a restart" "grep -q 'systemctl try-restart $P' '$W/out.txt' && grep -q 'README.Debian' '$W/out.txt'"
check "and left as they are" "[ \"\$(cat '$F/etc/udev/rules.d/70-lbe-mini.rules' '$F/etc/systemd/system/$P.service' '$F/usr/local/bin/$P-cli' | tr -d '\n')\" = ruc ]"
run prerm remove; run postrm remove; run postrm purge
check "purge beside an earlier make install-service: its history and unit stay, and it says so" "[ $RC = 0 ] && [ -e '$F/var/lib/$P/history.bin' ] && [ -e '$F/etc/systemd/system/$P.service' ] && grep -q 'is kept' '$W/out.txt'"
fresh
if MSYS=winsymlinks:sys ln -s /dev/null "$F/etc/systemd/system/$P.service" 2> /dev/null && [ -L "$F/etc/systemd/system/$P.service" ]; then
    run postinst configure ""; check "a masked unit is not called an old file" "[ $RC = 0 ] && [ ! -s '$W/out.txt' ]"
    run postrm purge; check "and does not keep the history at a purge" "[ $RC = 0 ] && [ ! -e '$F/var/lib/$P' ]"
else echo "skip  a masked unit (no links here)"; fi

fresh; rmdir "$F/run/systemd/system"; run postinst configure 1.0
check "no systemd running (a container): no restart" "[ $RC = 0 ] && ! called 'deb-systemd-invoke'"
fresh; : > "$W/fail-udevadm"; run postinst configure ""; check "udevadm fails: the installation goes on" "[ $RC = 0 ]"
fresh; : > "$LOG"; mkdir -p "$W/root"
( export DPKG_ROOT="$W/root" PATH="$W/bin:/usr/bin:/bin"; sh "$W/s/postinst" configure ""; sh "$W/s/prerm" remove ) > "$W/out.txt" 2>&1; RC=$?
check "DPKG_ROOT (an image is made): this system is left alone" "[ $RC = 0 ] && ! called udevadm && ! called deb-systemd-invoke && called 'systemd-sysusers --root='"
fresh; echo c > "$F/usr/local/bin/$P-gtk"
for f in applications/com.stratuo.$P.desktop icons/hicolor/scalable/apps/com.stratuo.$P.svg man/man1/$P-gtk.1; do
    mkdir -p "$(dirname "$F/usr/local/share/$f")"; echo x > "$F/usr/local/share/$f"; done
run gtk.postinst configure ""; check "the app's package names each old file" "[ $RC = 0 ] && [ \$(grep -c WARNING '$W/out.txt') = 4 ]"
check "the app's package names an old /usr/local/bin/$P-gtk" "[ $RC = 0 ] && grep -q 'WARNING.*$P-gtk' '$W/out.txt' && [ -e '$F/usr/local/bin/$P-gtk' ]"
fresh; run gtk.postinst configure ""; check "and says nothing without one" "[ $RC = 0 ] && [ ! -s '$W/out.txt' ]"
[ $BAD = 0 ] && echo "scripts-test: PASS" || echo "scripts-test: FAILED"
exit $BAD
