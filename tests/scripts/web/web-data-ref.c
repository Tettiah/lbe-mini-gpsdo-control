/*
 * web-data-ref.c - the apps' own figures, for web-data-test.py --apps: ref HISTORY-DIR SECONDS OUT.csv WITH-POSITION
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../../../license.txt)
 *
 * It includes the apps' chart code and calls what does the sums; nothing is drawn, there is no window and no device. Build it in
 * gui/ with MINGW64:  gcc -O2 -w -I. -o REF.exe ../tests/scripts/web/web-data-ref.c ../core/lbe-mini-gpsdo-control-core.c
 *                     ../plat/plat-win.c -lhid -lsetupapi -lws2_32 -lwinhttp -static
 */
#include "../../../core/compat.h"
#include "../../../plat/plat.h"
#include "../../../core/lbe-mini-gpsdo-control-core.h"
#include "../../../gui/draw.h"
#include <math.h>
#include <time.h>
#define S(x) (x)
#define TC(a, b) (a)
#define D_TEXT 0
static int g_dark, g_paused, g_inset, g_compact;
static struct { int connected; gpsstate_t g; } g_ui;
static const char *no_device(void) { return ""; }
#include "../../../gui/charts-history.c"
#include "../../../core/lbe-mini-gpsdo-control-histfile.c"
#include "../../../gui/charts-history-draw.c"
#include "../../../gui/charts-sky.c"
#include "../../../gui/charts-stab.c"

int main(int argc, char **argv)
{
    char note[3000];
    int n, used[40], rows, line[CELL_AZ];
    double tau0, tau[40], adev[40], open;
    if (argc != 5) return 2;
    unsigned secs = (unsigned)atoi(argv[2]);
    hist_alloc();
    hist_read(argv[1], 0, note, sizeof note);
    printf("{\"periods\":[");
    for (int i = 0; i < 5; i++) {
        report_t r;
        report_stats(&r, stab_periods[i].secs);
        unsigned seen = r.observed ? r.observed : 1;
        printf("%s[\"%s\",%d,%u,%.9g,%.9g,%u,%u,%u,%u,%.9g]", i ? "," : "", stab_periods[i].name, r.rows, r.observed,
               100.0 * (seen - (r.gps_s > seen ? seen : r.gps_s)) / seen, 100.0 * (seen - (r.pll_s > seen ? seen : r.pll_s)) / seen,
               r.gps_events, r.pll_events, r.longest, r.hold_s, fabs(r.dmax) > fabs(r.dmin) ? fabs(r.dmax) : fabs(r.dmin));
    }
    double *y = stab_series(secs, &n, &tau0);
    int k = allan(y, n, tau0, tau, adev, used, 40);
    printf("],\"allan\":[");
    for (int i = 0; i < k; i++) printf("%s[%.0f,%.9g,%d]", i ? "," : "", tau[i], adev[i], used[i]);
    export_csv(argv[3], atoi(argv[4]), secs, &rows);
    sky_read(argv[1]);
    int known = skyline_estimate((const cell_t (*)[CELL_EL])g_cell, line, &open);
    printf("],\"rows\":%d,\"sky\":%d,\"known\":%d,\"open\":%.9g,\"line\":[", rows, g_sky_file, known, 100 * open);
    for (int a = 0; a < CELL_AZ; a++) printf("%s%d", a ? "," : "", line[a]);
    int trails = 0;
    for (int i = 0; i < TRAIL_SATS; i++) trails += g_trail[i].n > 0;
    printf("],\"trails\":%d}\n", trails);
    return 0;
}
