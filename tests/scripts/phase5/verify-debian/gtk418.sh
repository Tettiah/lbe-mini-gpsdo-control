#!/usr/bin/env bash
# gtk418.sh - does the staged GTK app use anything newer than Debian 13's GTK 4.18 / GLib 2.84? Compile only (after try-edges.sh).
export PATH=/ucrt64/bin:/usr/bin:/bin
W=$(cygpath -F 28)/Temp/lbe-mini-tests/phase5/verify-debian; mkdir -p "$W/zlib"; export TMP=$W/tmp TEMP=$W/tmp TMPDIR=$W/tmp
[ -e /ucrt64/bin/libz-1.dll ] || cp -u /ucrt64/bin/zlib1.dll "$W/zlib/libz-1.dll"; export PATH=$PATH:$W/zlib
cd "$W/deb/src" || exit 2
echo "here: gtk4 $(pkg-config --modversion gtk4), glib $(pkg-config --modversion glib-2.0), pango $(pkg-config --modversion pango), cairo $(pkg-config --modversion cairo)"
A="-DGDK_VERSION_MIN_REQUIRED=GDK_VERSION_4_18 -DGLIB_VERSION_MIN_REQUIRED=GLIB_VERSION_2_84 -DGDK_VERSION_MAX_ALLOWED=GDK_VERSION_4_18 -DGLIB_VERSION_MAX_ALLOWED=GLIB_VERSION_2_84"
gcc -fsyntax-only -O2 -Wall -Wextra $A $(pkg-config --cflags gtk4) gui/gtk/lbe-mini-gpsdo-control-gtk.c 2>&1 | grep -E 'warning|error' | head -20; echo "rc ${PIPESTATUS[0]}"
echo "-- self-test: with the limit at 4.0 newer calls must be named"
gcc -fsyntax-only $(pkg-config --cflags gtk4) -DGDK_VERSION_MIN_REQUIRED=GDK_VERSION_4_0 -DGDK_VERSION_MAX_ALLOWED=GDK_VERSION_4_0 gui/gtk/lbe-mini-gpsdo-control-gtk.c 2>&1 | grep -c 'warning'
echo "-- the Linux branches (LBE_STRICT), really compiled with Debian's flags: warnings of the optimiser too"
gcc -c -DLBE_STRICT -g -O2 -funsigned-char -Wall -Wextra -Wformat -Werror=format-security -fstack-protector-strong -Wdate-time -D_FORTIFY_SOURCE=2 \
  $A $(pkg-config --cflags gtk4) gui/gtk/lbe-mini-gpsdo-control-gtk.c -o "$W/tmp/gtk.o" > "$W/tmp/gtk.txt" 2>&1; echo "rc $?"
grep -E 'warning|error' "$W/tmp/gtk.txt" | head -20
