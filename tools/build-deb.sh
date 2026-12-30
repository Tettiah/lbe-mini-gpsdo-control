#!/bin/sh
# tools/build-deb.sh - the Debian packages for this computer's processor (arm64 on the Raspberry Pi 5).
# Usual way in: make -f makefile.linux deb [RELEASE=1] [NO_GTK=1] [RELEASE_DIR=FOLDER]
# NOT YET RUN ON LINUX (2026-12-22).
#
#   sudo apt install build-essential debhelper pkgconf libhidapi-dev libcurl4-openssl-dev libgtk-4-dev
#   (NO_GTK=1: without libgtk-4-dev and without the package lbe-mini-gpsdo-control-gtk)
#
# It copies the sources it needs to build/deb/src, sets the version there and runs dpkg-buildpackage in the copy, so
# the source folder stays as it is. The packages end up in build/deb (or the folder in DEB_OUT), where those of an earlier
# build are deleted first: RELEASE_DIR=FOLDER keeps a copy. Nothing is signed, installed or uploaded.
#
# Version: MINIGPS_VERSION in core/lbe-mini-gpsdo-control-core.h is the only source.
#   test build (default)   1.0.3+dev20261222.1530: UTC date and time; newer than 1.0.3, older than 1.1.0 and 1.4.0
#   RELEASE=1              1.4.0: debian/changelog must have an entry for it that is not UNRELEASED
# STAMP=20261222.1530 gives the time for a test build. "--stage-only" stops before dpkg-buildpackage (works anywhere).
set -eu
NAME=lbe-mini-gpsdo-control
cd "$(dirname "$0")/.."
ROOT=$PWD
DEBS=${DEB_OUT:-$ROOT/build/deb}
fail() { echo "build-deb: $*" >&2; exit 1; }

stage_only=
case "${1-}" in
    --stage-only) stage_only=1 ;;
    '') ;;
    *) fail "unknown option $1" ;;
esac
# make hands its variables on, and the package would come out without USB or webhooks under its usual name
[ -z "${NO_HID+x}${NO_CURL+x}" ] || fail "packages are built with hidapi and libcurl: leave out NO_HID and NO_CURL"
if [ -z "$stage_only" ]; then
    [ "$(uname -s)" = Linux ] || fail "packages can only be built on Linux (Debian 13, Raspberry Pi OS)"
    command -v dpkg-buildpackage > /dev/null || fail "missing tools: sudo apt install build-essential debhelper"
fi

APP=$(sed -n 's/^.define MINIGPS_VERSION "\(.*\)"/\1/p' core/$NAME-core.h)
echo "$APP" | grep -Eq '^[0-9]+\.[0-9]+\.[0-9]+$' || fail "MINIGPS_VERSION not found in core/$NAME-core.h"

# ---- the sources, without frozen versions (names with -1.2.3) and Windows files ----
SRC=$DEBS/src
rm -rf "${DEBS:?}/src"
mkdir -p "$SRC"
copy() {
    for f; do
        [ -f "$f" ] || fail "missing $f"
        case "$f" in *-[0-9]*.[0-9]*.[0-9]*.*) continue ;; esac
        mkdir -p "$SRC/$(dirname "$f")"
        # text files get Linux line ends: license.txt has Windows ones
        case "$f" in *.pdf) cp "$f" "$SRC/$f" ;; *) tr -d '\r' < "$f" > "$SRC/$f" ;; esac
    done
}
copy makefile.linux license.txt cli/$NAME-cli.c core/*.c core/*.h plat/plat.h plat/plat-linux.c \
     plat/70-lbe-mini.rules plat/chrony-lbe-mini.conf plat/chrony-pps.conf plat/$NAME.conf plat/$NAME.service \
     plat/com.stratuo.$NAME.desktop plat/com.stratuo.$NAME.svg \
     gui/draw.h gui/draw-cairo.c gui/charts-*.c gui/gtk/*.c gui/gtk/*.h \
     docs/man/*.1 docs/$NAME-help.pdf docs/pi5-pps.md debian/source/format
for f in debian/*; do [ -d "$f" ] || copy "$f"; done
# debhelper runs files in debian/ that are executable; copies from Windows can be
find "$SRC" -type f -exec chmod 644 {} +
chmod 755 "$SRC/debian/rules"

# ---- the version ----
top=$(head -n 1 "$SRC/debian/changelog")
if [ -n "${RELEASE:-}" ]; then
    VER=$APP
    case "$top" in
        "$NAME ($APP) UNRELEASED;"*) fail "debian/changelog: the entry for $APP is still UNRELEASED" ;;
        "$NAME ($APP) "*) ;;
        *) fail "RELEASE=1 needs an entry for $APP at the top of debian/changelog; it has: $top" ;;
    esac
    ! grep -q '\.invalid>' "$SRC/debian/control" "$SRC/debian/changelog" ||
        fail "the Maintainer address in debian/control and debian/changelog is still the placeholder"
else
    STAMP=${STAMP:-$(date -u +%Y%m%d.%H%M)}
    echo "$STAMP" | grep -Eq '^[0-9]{8}(\.[0-9]+)?$' || fail "STAMP must look like 20261222.1530"
    VER=$APP+dev$STAMP
    now=$(LC_ALL=C date -u '+%a, %d %b %Y %H:%M:%S +0000')
    sed -e "1s/.*/$NAME ($VER) UNRELEASED; urgency=medium/" \
        -e "0,/^ -- /s/^\( -- .*>  \).*/\1$now/" "$SRC/debian/changelog" > "$DEBS/changelog.new"
    mv "$DEBS/changelog.new" "$SRC/debian/changelog"
fi
echo "build-deb: $NAME $VER, sources in $SRC"
[ -z "$stage_only" ] || exit 0

# ---- build ----
# only one build in the folder, so that lbe-mini-gpsdo-control_*_arm64.deb names one file
for p in $NAME $NAME-gtk; do rm -f "${DEBS:?}/${p}"_*.deb "${DEBS:?}/${p}"_*.changes "${DEBS:?}/${p}"_*.buildinfo; done
[ -z "${NO_GTK:-}" ] || export DEB_BUILD_PROFILES="${DEB_BUILD_PROFILES:+$DEB_BUILD_PROFILES }pkg.$NAME.nogtk"
export DEB_BUILD_OPTIONS="${DEB_BUILD_OPTIONS:+$DEB_BUILD_OPTIONS }noautodbgsym"      # dpkg warns about a space in front
# make's own variables (command line, job server) are not for the build in the copy: it would read NO_GTK=, OUT= ...
unset MAKEFLAGS MFLAGS MAKELEVEL MAKEOVERRIDES PLATFLAGS PKGS OUT DESTDIR PREFIX DATADIR MANDIR UDEVDIR UNITDIR CONFDIR
(cd "$SRC" && dpkg-buildpackage -us -uc -b) || fail "the build failed; missing packages are named above"

ARCH=$(dpkg --print-architecture)
for p in $NAME $NAME-gtk; do
    f=$DEBS/${p}_${VER}_$ARCH.deb
    if [ ! -f "$f" ]; then
        [ "$p" = $NAME-gtk ] && [ -n "${NO_GTK:-}" ] && continue
        fail "$f was not made"
    fi
    echo "built $f"
    if [ -n "${RELEASE_DIR:-}" ]; then mkdir -p "$RELEASE_DIR"; cp "$f" "$RELEASE_DIR/"; echo "copied to $RELEASE_DIR"; fi
done
