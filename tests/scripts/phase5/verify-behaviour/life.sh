#!/bin/bash
# life.sh ROOT WORKDIR - reviewer's model of the package's life (own stubs; nothing outside WORKDIR is touched).
# The debhelper parts are those of 13.24.2, the helper's rules those of init-system-helpers 1.69, read on sources.debian.org.
set -u
export PATH=/usr/bin:/bin
R=$1; mkdir -p "$2"; W=$(cd "$2" && pwd); F=${W:?}/fs; P=lbe-mini-gpsdo-control; U=$P.service
B=$W/bin; mkdir -p "$B" "$W/s"
# state: files active, and links (plain files here) in etc/systemd/system/multi-user.target.wants
cat > "$B/systemctl" <<S
#!/bin/sh
F=$F; WL=\$F/etc/systemd/system/multi-user.target.wants/$U
echo "systemctl \$*" >> $W/log
[ "\$1" = --system ] && shift
unit() { [ -e "\$F/etc/systemd/system/$U" ] && echo etc || { [ -e "\$F/usr/lib/systemd/system/$U" ] && echo usr; }; }
case "\$1 \${2-}" in
 "disable --now") rm -f "\$WL" "\$F/active" ;;
 "enable --now") mkdir -p "\${WL%/*}"; : > "\$WL"; unit > "\$F/active" ;;
 "stop "*) rm -f "\$F/active" ;;
 "try-restart "*) [ ! -e "\$F/active" ] || { unit > "\$F/active"; echo RESTARTED >> $W/log; } ;;
esac
exit 0
S
cat > "$B/deb-systemd-invoke" <<'S'
#!/bin/sh
exec systemctl "$@"
S
cat > "$B/deb-systemd-helper" <<S
#!/bin/sh
F=$F; WL=\$F/etc/systemd/system/multi-user.target.wants/$U; ST=\$F/var/lib/systemd/dsh
[ "\$1" = --quiet ] && shift
case \$1 in debian-installed) [ -e "\$ST" ];; was-enabled) [ -e "\$WL" ];; update-state) mkdir -p "\${ST%/*}"; echo l > "\$ST";;
 purge) [ ! -e "\$ST" ] || rm -f "\$WL" "\$ST";; esac
S
for c in udevadm systemd-sysusers; do printf '#!/bin/sh\necho "%s $*" >> %s/log\n' $c "$W" > "$B/$c"; done; chmod +x "$B"/*
cat > "$W/g.postinst" <<'S'
systemd-sysusers lbe-mini-gpsdo-control.conf
if deb-systemd-helper debian-installed 'lbe-mini-gpsdo-control.service'; then
  deb-systemd-helper unmask 'lbe-mini-gpsdo-control.service' >/dev/null || true
  if deb-systemd-helper --quiet was-enabled 'lbe-mini-gpsdo-control.service'; then deb-systemd-helper enable 'lbe-mini-gpsdo-control.service' >/dev/null || true; fi
fi
deb-systemd-helper update-state 'lbe-mini-gpsdo-control.service' >/dev/null || true
if [ -z "$DPKG_ROOT" ] && [ -d /run/systemd/system ]; then
  systemctl --system daemon-reload >/dev/null || true
  if [ -n "$2" ]; then deb-systemd-invoke try-restart 'lbe-mini-gpsdo-control.service' >/dev/null || true; fi
fi
S
: > "$W/g.prerm"
cat > "$W/g.postrm" <<'S'
if [ "$1" = remove ] && [ -d /run/systemd/system ] ; then systemctl --system daemon-reload >/dev/null || true; fi
if [ "$1" = "purge" ]; then deb-systemd-helper purge 'lbe-mini-gpsdo-control.service' >/dev/null || true; fi
S
for m in postinst prerm postrm; do sed -e "/^#DEBHELPER#\$/{r $W/g.$m
d}" "$R/debian/$P.$m" | sed "s#/run/systemd/system#$F&#g;s#/etc/udev/#$F&#g;s#/etc/systemd/#$F&#g;s#/usr/local/#$F&#g;s#/var/lib/#$F&#g" > "$W/s/$m"; done
s() { : > "$W/log"; n=$1; shift; PATH="$B:$PATH" DPKG_ROOT= dash "$W/s/$n" "$@" > "$W/out" 2>&1; echo "      $n $* -> rc $?; $(grep -c WARNING "$W/out") warning, restarted: $(grep -c RESTARTED "$W/log")"; }
files() { mkdir -p "$F/usr/lib/systemd/system" "$F/usr/bin" "$F/etc"; echo u > "$F/usr/lib/systemd/system/$U"; echo c > "$F/usr/bin/$P-cli"; [ -e "$F/etc/$P.conf" ] || echo pkg > "$F/etc/$P.conf"; }
gone() { rm -f "$F/usr/lib/systemd/system/$U" "$F/usr/bin/$P-cli"; }
fresh() { rm -rf "${F:?}"; mkdir -p "$F/run/systemd/system"; }
old() { mkdir -p "$F/etc/systemd/system" "$F/etc/udev/rules.d" "$F/usr/local/bin" "$F/var/lib/$P"; echo o > "$F/etc/systemd/system/$U"; echo r > "$F/etc/udev/rules.d/70-lbe-mini.rules"; echo b > "$F/usr/local/bin/$P-cli"; echo mine > "$F/etc/$P.conf"; echo h > "$F/var/lib/$P/history.bin"; PATH="$B:$PATH" systemctl enable --now $U; }
st() { local a=stopped e=disabled; [ -e "$F/active" ] && a="running ($(cat "$F/active") unit)"; [ -e "$F/etc/systemd/system/multi-user.target.wants/$U" ] && e=enabled
  echo "  $1: $a, $e, conf $(cat "$F/etc/$P.conf" 2>/dev/null || echo none), history $([ -e "$F/var/lib/$P/history.bin" ] && echo kept || echo GONE), old unit $([ -e "$F/etc/systemd/system/$U" ] && echo there || echo no)"; }

echo "A. make install running and enabled, then the package, then README.Debian's uninstall-service"
fresh; old; st before; files; s postinst configure ""; st "package installed"
: > "$W/log"; PATH="$B:$PATH" systemctl disable --now $P; rm -f "$F/etc/systemd/system/$U" "$F/usr/local/bin/$P-cli" "$F/etc/udev/rules.d/70-lbe-mini.rules"; st "after uninstall-service uninstall"
echo "B. as A, but the files removed by hand as the WARNING says"
fresh; old; files; s postinst configure ""; rm -f "$F/etc/systemd/system/$U" "$F/usr/local/bin/$P-cli"; st "files removed, daemon-reload (the old process goes on)"
echo "C. as A, but the user goes back: the package is purged, make install stays"
fresh; old; files; s postinst configure ""; s prerm remove; gone; s postrm remove; st removed; rm -f "$F/etc/$P.conf"; s postrm purge; st purged
echo "D. enabled and running, remove, reinstall (dpkg gives the old version as \$2)"
fresh; files; s postinst configure ""; mkdir -p "$F/var/lib/$P"; echo h > "$F/var/lib/$P/history.bin"; PATH="$B:$PATH" systemctl enable --now $U; st "in use"
s prerm remove; gone; s postrm remove; st removed; files; s postinst configure 1.0.3; st reinstalled
echo "E. upgrade: running+enabled, running+disabled, stopped+enabled, stopped+disabled"
for a in 1 0; do for e in 1 0; do fresh; files; s postinst configure "" > /dev/null; PATH="$B:$PATH" systemctl enable --now $U; [ $a = 1 ] || rm -f "$F/active"; [ $e = 1 ] || rm -f "$F/etc/systemd/system/multi-user.target.wants/$U"
 s prerm upgrade 2; s postrm upgrade 2; s postinst configure 1; st "active=$a enabled=$e"; done; done
echo "F. purge after enabling, no make install"; fresh; files; s postinst configure ""; PATH="$B:$PATH" systemctl enable --now $U; s prerm remove; gone; s postrm remove; rm -f "$F/etc/$P.conf"; s postrm purge; st purged; find "$F" -name '*lbe*'
