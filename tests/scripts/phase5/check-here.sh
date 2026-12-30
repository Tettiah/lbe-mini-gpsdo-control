#!/usr/bin/env bash
# check-here.sh [workdir] - what can be checked of the Debian packages without Debian: on the Windows PC with MSYS2's
# POSIX tools (run with /c/msys64/usr/bin/bash), or on Linux. It builds no package. --sim only; no device, no network
# but 127.0.0.1. See readme.md. Exit code 1 if a check fails.
set -u
export PATH=/usr/bin:/bin
HERE=$(cd "$(dirname "$0")" && pwd); ROOT=$(cd "$HERE/../../.." && pwd)
if [ $# -gt 0 ]; then W=$1; elif command -v cygpath > /dev/null; then W=$(cygpath -F 28)/Temp/lbe-mini-tests/phase5/here     # 28: local application data
else W=${TMPDIR:-/tmp}/lbe-mini-tests/phase5/here; fi
mkdir -p "${W:?}/tmp" "$W/home"; W=$(cd "$W" && pwd)
export TMP=$W/tmp TEMP=$W/tmp TMPDIR=$W/tmp HOME=$W/home XDG_CONFIG_HOME=$W/home/c XDG_DATA_HOME=$W/home/d XDG_RUNTIME_DIR= GPSDO_SIM=1
command -v gcc > /dev/null && command -v make > /dev/null || { echo "no gcc or make; on Windows: /c/msys64/usr/bin/bash $0" >&2; exit 2; }
P=lbe-mini-gpsdo-control
BAD=0
part() { echo; echo "== $1"; }
check() { if eval "$2"; then echo "ok    $1"; else echo "FAIL  $1"; BAD=1; fi; }
PY=python3; command -v python3 > /dev/null || PY=/c/msys64/ucrt64/bin/python.exe

part "staged copy (tools/build-deb.sh --stage-only)"
check "a test build's copy" "DEB_OUT='$W/deb' STAMP=20261222.1530 sh '$ROOT/tools/build-deb.sh' --stage-only"
S=$W/deb/src
( cd "$S" && find . -type f | sort ) > "$W/staged.txt"; echo "      $(wc -l < "$W/staged.txt") files"
# a release needs its entry at the top of debian/changelog: with one the copy is made, without one it is refused
APPV=$(sed -n 's/^#define MINIGPS_VERSION "\(.*\)"/\1/p' "$ROOT/core/lbe-mini-gpsdo-control-core.h")
if head -n 1 "$ROOT/debian/changelog" | grep -qF "($APPV) " && ! head -n 1 "$ROOT/debian/changelog" | grep -q UNRELEASED; then NOT=; WHAT="is taken: the changelog has its entry"; else NOT='!'; WHAT="is refused: no changelog entry for the release yet"; fi
check "RELEASE=1 $WHAT" "$NOT DEB_OUT='$W/deb-rel' RELEASE=1 sh '$ROOT/tools/build-deb.sh' --stage-only 2> '$W/rel.err'"
cat "$W/rel.err"
check "a wrong STAMP is refused" "! DEB_OUT='$W/deb-rel' STAMP=x sh '$ROOT/tools/build-deb.sh' --stage-only 2> /dev/null"
[ "$(uname -s)" = Linux ] || check "without --stage-only it refuses to run here" "! DEB_OUT='$W/deb-rel' sh '$ROOT/tools/build-deb.sh' 2> /dev/null"

part "build in the copy with the flags of dpkg-buildflags (hardening=+all), -j4, twice"
# the flags Debian 13 uses, without those of one processor; -Werror on top of them. No hidapi and libcurl here.
CF="-g -O2 -Werror -funsigned-char -Wformat -Werror=format-security -fstack-protector-strong -fPIE"
CP="-Wdate-time -D_FORTIFY_SOURCE=2"
NOLIB="NO_HID=1 NO_CURL=1"
if [ "$(uname -s)" = Linux ]; then LF="-fPIE -pie -Wl,-z,relro -Wl,-z,now"; NOLIB=
else        # as tests/scripts/phase2/posix-build.sh: Cygwin's syslog() would write to the Windows Event Log
    CP="$CP -Dsyslog=lbe_test_syslog -Dopenlog=lbe_test_openlog"
    gcc -c "$ROOT/tests/scripts/phase2/stub/syslog-stub.c" -o "$W/syslog-stub.o"; LF="$W/syslog-stub.o"
fi
mk() { ( cd "$S" && env CFLAGS="$CF" CPPFLAGS="$CP" LDFLAGS="$LF" CC=gcc make -f makefile.linux $NOLIB "$@" ); }
check "make -j4: no warning" "mk -j4 all > '$W/build.txt' 2>&1 && ! grep -qi warning '$W/build.txt'"
grep -E 'rror:' "$W/build.txt" | head -5
check "the flags are used in every compile and in the link" "[ \$(grep -c -- '-D_FORTIFY_SOURCE=2 .*-fstack-protector-strong' '$W/build.txt') = 3 ] && grep -qF -- '$LF' '$W/build.txt'"
check "a second make builds nothing" "[ -z \"\$(mk all 2>&1 | grep -E '^(gcc|cc) ')\" ]"
check "make test (the simulator; what dh_auto_test runs)" "mk test > '$W/test.txt' 2>&1 && grep -q 'test: PASS' '$W/test.txt'"

part "the app's source in the copy, with the same warnings as errors (syntax only)"
if [ "$(uname -s)" = Linux ]; then GP=$PATH; else       # GTK for Windows; zlib: see ../phase7/build-gtk.sh
    GP=/ucrt64/bin:$PATH:$W/zlib
    [ -e /ucrt64/bin/libz-1.dll ] || [ ! -e /ucrt64/bin/zlib1.dll ] || { mkdir -p "$W/zlib"; cp -u /ucrt64/bin/zlib1.dll "$W/zlib/libz-1.dll"; }
fi
if (PATH=$GP; pkg-config --exists gtk4) 2> /dev/null; then
    check "GTK app: complete, no warning, format-security" "(PATH=$GP; cd '$S' && gcc -fsyntax-only -O2 -Wall -Wextra -Werror -Wformat -Werror=format-security \$(pkg-config --cflags gtk4) gui/gtk/$P-gtk.c)"
else echo "skip  no GTK 4 for a compiler here"; fi

part "tools/build-deb.sh to its end, with a made-up dpkg-buildpackage (make -f makefile.linux deb)"
mkdir -p "$W/fake"; F=$W/deb-fake; rm -rf "${W:?}/deb-fake" "${W:?}/rel"
printf '#!/bin/sh\necho Linux\n' > "$W/fake/uname"; printf '#!/bin/sh\necho arm64\n' > "$W/fake/dpkg"
cat > "$W/fake/dpkg-buildpackage" <<'T'
#!/bin/sh
env > ../env.txt
v=$(sed -n '1s/.*(\(.*\)).*/\1/p' debian/changelog)
for p in lbe-mini-gpsdo-control lbe-mini-gpsdo-control-gtk; do
    case "$p ${DEB_BUILD_PROFILES-}" in *-gtk*nogtk) continue;; esac
    echo x > "../${p}_${v}_arm64.deb"
done
echo x > "../lbe-mini-gpsdo-control_${v}_arm64.changes"; echo x > "../lbe-mini-gpsdo-control_${v}_arm64.buildinfo"
T
chmod +x "$W"/fake/*
fdeb() { ( cd "$ROOT" && env -u DEB_BUILD_OPTIONS -u DEB_BUILD_PROFILES PATH="$W/fake:$PATH" DEB_OUT="$F" "$@" make -f makefile.linux deb $DV ) > "$W/fake.txt" 2>&1; }
DV="STAMP=20261222.1530"; check "a first build" "fdeb"
DV="STAMP=20261223.0900 RELEASE_DIR=$W/rel"
check "after a second one $P""_*_arm64.deb is one file, the new one" "fdeb && [ \$(ls '$F'/${P}_*_arm64.deb | wc -l) = 1 ] && ls '$F' | grep -q '^${P}_.*dev20261223.0900_arm64.deb' && ! ls '$F' | grep -q dev20261222"
check "RELEASE_DIR gets both packages" "[ \$(ls '$W/rel' | wc -l) = 2 ]"
check "no space in front in DEB_BUILD_OPTIONS (dpkg warns about it)" "grep -qx 'DEB_BUILD_OPTIONS=noautodbgsym' '$F/env.txt'"
check "make's own variables do not reach the package build" "! grep -Eq '^(MAKEFLAGS|MFLAGS|MAKELEVEL|OUT|DESTDIR|PREFIX|NO_HID|NO_CURL)=' '$F/env.txt'"
DV="STAMP=20261223.1000 NO_GTK=1"
check "NO_GTK=1: the profile, the first package only, no old one of the app" "fdeb DEB_BUILD_OPTIONS=nocheck && grep -qx 'DEB_BUILD_PROFILES=pkg.$P.nogtk' '$F/env.txt' && [ \$(ls '$F'/*.deb | wc -l) = 1 ]"
check "options given are kept" "grep -qx 'DEB_BUILD_OPTIONS=nocheck noautodbgsym' '$F/env.txt'"
for v in NO_HID NO_CURL; do DV="$v=1"; check "$v=1 is refused: the package would lack a function" "! fdeb && grep -q 'leave out' '$W/fake.txt'"; done
DV=; check "also from the environment" "! fdeb NO_HID=1 && grep -q 'leave out' '$W/fake.txt'"

part "debian/rules beside a folder named build, with a made-up dh"
rm -rf "${W:?}/rules"; mkdir -p "$W/rules/build" "$W/rules/debian"
grep -v '^include ' "$S/debian/rules" > "$W/rules/debian/rules"
printf '#!/bin/sh\necho "ran dh $*"\n' > "$W/fake/dh"; printf '#!/bin/sh\necho %s %s-gtk\n' $P $P > "$W/fake/dh_listpackages"; chmod +x "$W"/fake/*
for t in clean build build-arch build-indep binary binary-arch binary-indep; do
    check "target $t runs dh" "[ \"\$(cd '$W/rules' && PATH='$W/fake':\$PATH make -f debian/rules $t 2> /dev/null | grep '^ran')\" = 'ran dh $t --buildsystem=makefile' ]"
done

part "install into DESTDIR, as debian/rules does"
D=$W/dest; rm -rf "${W:?}/dest"
DIRS="DESTDIR=$D PREFIX=/usr UDEVDIR=/usr/lib/udev/rules.d UNITDIR=/usr/lib/systemd/system CONFDIR=/etc"
check "install-package" "mk install-package $DIRS > '$W/install.txt' 2>&1"
check "it needs DESTDIR" "! mk -n install-package > /dev/null 2>&1"
check "it makes no account and calls neither systemctl nor udevadm (DESTDIR)" "[ \$(mk -n install-package $DIRS | grep -c 'if \[ -z \"$D\" \]') = 2 ] && ! grep -Eq 'useradd|systemctl: |udevadm: ' '$W/install.txt'"
# there is no GTK for this compiler: a stand-in takes the place of the app
[ -e "$S/build/linux/$P-gtk" ] || { printf '#!/bin/sh\n' > "$S/build/linux/$P-gtk"; chmod +x "$S/build/linux/$P-gtk"; }
check "install-package-gui (a stand-in for the app)" "mk install-package-gui $DIRS >> '$W/install.txt' 2>&1"
APP=$(sed -n 's/^.define MINIGPS_VERSION "\(.*\)"/\1/p' "$ROOT/core/$P-core.h")
check "the manual pages have the version $APP" "[ \$(grep -l 'LBE-Mini GPSDO Control $APP' '$D'/usr/share/man/man1/*.1 | wc -l) = 2 ]"
for v in 9.9.9 $APP; do     # the check in debian/rules, taken from there
    c=$(sed -n "/^override_dh_auto_configure:/,/^\$/p" "$S/debian/rules" | sed '1d;s/^\t@\{0,1\}//')
    dv='$(DEB_VERSION)'; av='$(APP_VERSION)'
    c=${c//'$$'/'$'}; c=${c//"$dv"/$v+dev1}; c=${c//"$av"/$APP}
    ( eval "$c" ) 2> /dev/null; rc=$?
    check "debian/rules: a changelog for $v $([ $v = "$APP" ] && echo "is accepted" || echo "stops the build")" "[ $rc = $([ $v = "$APP" ] && echo 0 || echo 1) ]"
done

part "debian/ (check-package.py)"
$PY "$HERE/check-package.py" "$S" "$D" || BAD=1
part "manual pages (check-man.py)"
"$S/build/linux/$P-cli" --sim --help > "$W/help.txt"
$PY "$HERE/check-man.py" "$ROOT" "$W/help.txt" || BAD=1
part "maintainer scripts (scripts-test.sh)"
SH=sh; command -v dash > /dev/null && SH=dash
$SH "$HERE/scripts-test.sh" "$S" "$W/scripts" || BAD=1
part "texts that must fit an installation by package"
check "the installed files do not say that make installed them" "! grep -rIn 'Installed by' '$D/usr' '$D/etc'"
check "the program does not tell users to put the udev rule in /etc" "! grep -n 'etc/udev' '$S'/core/*.c '$S'/plat/plat-linux.c"
"$S/build/linux/$P-cli" --sim serve --config "$W/none.conf" > "$W/none.txt" 2>&1; rc=$?
n=$(sed -n 's/^RestartPreventExitStatus=//p' "$D/usr/lib/systemd/system/$P.service")
check "a missing configuration file: the exit code ($rc) systemd does not retry ($n)" "[ $rc = 2 ] && [ '$n' = 2 ] && grep -q 'Cannot read' '$W/none.txt'"
R=$S/debian/$P.README.Debian
for t in $(sed -n '/make -f makefile.linux/,/^ *$/p' "$R" | sed '/Both/,$d' | tr -d '\\' | sed 's/.*makefile.linux//'); do
    check "README.Debian: the target $t is in the makefile" "grep -q '^$t:' '$S/makefile.linux'"; done
check "README.Debian: how to switch the service on again after uninstall-service, and dpkg's question" "[ \$(grep -c 'enable --now $P' '$R') = 2 ] && grep -q 'force-confold' '$R'"

part "shell scripts"
for f in "$ROOT/tools/build-deb.sh" "$HERE/scripts-test.sh"; do check "$(basename "$f"): sh syntax" "$SH -n '$f'"; done
for f in "$HERE"/*.sh; do check "$(basename "$f"): bash syntax" "bash -n '$f'"; done
check "no script hides its later error messages (exec ... 2> file, without a command)" "! grep -nE '^ *exec +[0-9<>&].*2>' '$HERE'/*.sh '$ROOT/tools/build-deb.sh'"
crs=$(find "$ROOT/debian" "$ROOT/docs/man" "$ROOT/tools/build-deb.sh" "$ROOT/makefile.linux" "$HERE" -type f -exec cat {} + | tr -cd '\r' | wc -c)
check "Linux line ends in the project's own files" "[ $crs = 0 ]"
[ "$(uname -s)" = Linux ] || check "deb-test.sh refuses to run here" "! bash '$HERE/deb-test.sh' > /dev/null 2>&1"
echo; [ $BAD = 0 ] && echo "check-here: PASS" || echo "check-here: FAILED"
exit $BAD
