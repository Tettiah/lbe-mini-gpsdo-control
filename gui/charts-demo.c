/*
 * charts-demo.c - made-up history for the simulator (--demo-history) and the time range keys
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../license.txt)
 *
 * Shared chart code, #included (not compiled on its own) by both front ends at the same place in their
 * code: lbe-mini-gpsdo-control.c (Windows, GDI) and gtk/lbe-mini-gpsdo-control-gtk.c (GTK 4, cairo).
 * Moved here unchanged from lbe-mini-gpsdo-control.c in phase 7. It draws only through draw.h and uses
 * the front end's S(), TC(), dk(), D_TEXT, g_dark/g_blue/g_black, g_ui and the few Windows names that
 * the GTK front end supplies on Linux (see gtk/w32-names.h).
 */
/* Made-up history for the simulator (--demo-history YEARS), so long time ranges can be tried at once. */
static float demo_noise(unsigned x)
{
    x *= 2654435761u; x ^= x >> 15; x *= 2246822519u; x ^= x >> 13;
    return (float)(x & 0xFFFF) / 32768.0f - 1.0f;
}

static void demo_sample(sample_t *s, unsigned utc, unsigned step)
{
    double d = (utc % 86400) / 86400.0, y = utc / 31557600.0, tau = 6.283185307;
    float n1 = demo_noise(utc), n2 = demo_noise(utc ^ 0x9e3779b9u), n3 = demo_noise(utc * 7u + 3u);
    memset(s, 0, sizeof *s);
    s->utc = utc;
    s->n = step;
    double seen = 24 + 5 * sin(tau * (d * 2 + y * 3)) + 1.5 * sin(tau * y * 11) + 1.2 * n1;
    s->seen = (float)seen;
    s->used = (float)(seen - 4.5 - 1.5 * fabs(n2));
    s->best = (float)(45 + 2.5 * sin(tau * (d + y * 5)) + n1);
    s->avg = (float)(36 + 2 * sin(tau * (d * 3 + y * 2)) + 0.8 * n2);
    s->sys_cno[0] = (float)(38 + 4 * sin(tau * (d + y)) + 2 * n1);
    s->sys_cno[1] = (float)(33 + 3 * sin(tau * (d * 2 + y * 4)) + 2 * n2);
    s->sys_cno[2] = (float)(41 + 3 * sin(tau * (d * 3 + y * 6)) + 1.5 * n3);
    s->have_drift = 1;
    s->drift = (float)(400 * sin(tau * utc / 259200.0) + 80 * n3);
    s->have_pos = 1;
    s->lat = 51.4779 + 3e-6 * n1;
    s->lon = -0.0015 + 3e-6 * n2;
    s->alt = (float)(46 + 1.2 * n3);
    long long w0 = (long long)(utc / 800000u) * 800000 + 40000, w1 = w0 + 1500;      /* a 25 minute outage every 9 days */
    long long a = utc > w0 ? utc : w0, b = (long long)utc + step < w1 ? (long long)utc + step : w1;
    unsigned ov = b > a ? (unsigned)(b - a) : 0;
    s->edge = EDGE_KNOWN;
    if (ov) {
        s->gps_lost_s = ov;
        s->pll_unlocked_s = ov;
        s->holdover_s = ov;
        s->startup = 4 | 8;
        s->gps_losses = s->pll_losses = 1;
        if (a == utc) s->edge |= EDGE_GPS_FIRST | EDGE_PLL_FIRST;
        if (b == (long long)utc + step) s->edge |= EDGE_GPS_LAST | EDGE_PLL_LAST;
        if (ov >= step) { s->seen = s->used = s->best = s->avg = -1; memset(s->sys_cno, 0, sizeof s->sys_cno); }
    }
}

static void hist_demo(double years)
{
    long long now = hist_utc();
    hist_reset();
    for (int t = 0; t < TIERS; t++) {
        unsigned step = tier_def[t].step;
        long long span = (long long)(years * 31557600.0), cap_span = (long long)step * tier_def[t].cap;
        if (span > cap_span) span = cap_span;
        long long last = now / step * step - step;
        for (long long u = last - span + step; u <= last; u += step) {
            sample_t s;
            demo_sample(&s, (unsigned)u, step);
            ring_push(t, &s);
        }
    }
    g_hist_ver++;
}

static int range_find(const char *key)
{
    for (int i = 0; i < RANGE_COUNT; i++)
        if (!_stricmp(ranges[i].key, key)) return i;
    return -1;
}
