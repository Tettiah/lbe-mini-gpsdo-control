#!/usr/bin/env bash
# app-win1-build.sh <outdir> - the Windows app as gui-test.exe with app-win1-test.h, after build-win.sh has made
# <outdir>/gui-res.o. Run: /c/msys64/usr/bin/env MSYSTEM=MINGW64 /c/msys64/usr/bin/bash -lc '.../app-win1-build.sh OUT'
set -eu
export PATH=/mingw64/bin:/usr/bin
HERE=$(cd "$(dirname "$0")" && pwd); OUT=$(cd "${1:?outdir}" && pwd); cd "$HERE/../../../gui"
gcc -m64 -O2 -Wall -Wextra -Werror -mwindows -include "$HERE/app-win1-test.h" -o "$OUT/gui-test.exe" lbe-mini-gpsdo-control.c \
    ../core/lbe-mini-gpsdo-control-core.c ../plat/plat-win.c "$OUT/gui-res.o" -lhid -lsetupapi -lws2_32 -lwinhttp -lcomctl32 \
    -lcomdlg32 -lgdi32 -ldwmapi -luxtheme -lwinspool -static
