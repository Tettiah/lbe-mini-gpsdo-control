#!/usr/bin/env bash
# try-edges.sh - small runs behind the "Debian correctness" check: no program of the project is started.
# Run with /c/msys64/usr/bin/bash. Works only in %LOCALAPPDATA%/Temp/lbe-mini-tests/phase5/verify-debian.
set -u
export PATH=/usr/bin:/bin
ROOT=$(cd "$(dirname "$0")/../../../.." && pwd)
W=$(cygpath -F 28)/Temp/lbe-mini-tests/phase5/verify-debian; mkdir -p "$W/tmp"; W=$(cd "$W" && pwd)
export TMP=$W/tmp TEMP=$W/tmp TMPDIR=$W/tmp HOME=$W/tmp GPSDO_SIM=1
echo "== a folder named build beside a '%:' rule, as in debian/rules"
mkdir -p "$W/pat/build"; printf '%%:\n\t@echo ran dh $@\n' > "$W/pat/rules"
( cd "$W/pat"; make -f rules build; make -f rules binary )
echo "== leading space in DEB_BUILD_OPTIONS, split as Dpkg::BuildOptions does"
perl -e 'for (split(/\s+/, " noautodbgsym")) { print /^([a-z][a-z0-9_-]*)(?:=(\S*))?$/ ? "ok <$_>\n" : "invalid flag <$_>\n" }'
echo "== staged copy: every #include \"...\" of a staged file is there"
DEB_OUT=$W/deb STAMP=20261222.1530 sh "$ROOT/tools/build-deb.sh" --stage-only
cd "$W/deb/src"
grep -rnoE '^ *# *include +"[^"]+"' --include='*.c' --include='*.h' . | while IFS=: read -r f l t; do
    n=${t#*\"}; n=${n%\"}; [ -e "$(dirname "$f")/$n" ] || echo "not found: $f:$l $n"; done
head -8 debian/changelog; ls -l debian | awk '{print $1,$NF}'
echo "== make variables that reach the package build through the environment"
printf 'all:\n\t@env | grep -E "^(NO_HID|NO_CURL|CC|RELEASE)=" || echo none\n' > "$W/pat/env.mk"
make -s -f "$W/pat/env.mk" NO_HID=1 NO_CURL=1
echo "== two builds in one folder match the documented file pattern"
mkdir -p "$W/two"; touch "$W/two/lbe-mini-gpsdo-control_1.0.3+dev20261222.1530_arm64.deb" "$W/two/lbe-mini-gpsdo-control_1.0.3+dev20261223.0900_arm64.deb"
( cd "$W/two"; echo ./lbe-mini-gpsdo-control_*_arm64.deb )
