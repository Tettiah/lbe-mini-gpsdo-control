/*
 * charts-history.c - long-term history: samples, the four tiers and the view a graph draws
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
/* ---- Long-term history ----
   One-second samples are kept for an hour. Coarser copies, made by averaging, reach further back:
   10 s for a day, 5 min for 30 days and 1 h for 5 years. A graph reads the finest copy that covers
   the time range chosen on its page. The copies are saved on this PC and loaded at the next start. */

#include "../core/lbe-mini-gpsdo-control-history.c"    /* sample_t, the rings, acc_add(), hist_feed() */

static int gnss_index(char sys);       /* with the gnss[] table, further down */
static void time_axis(gfx_t *cv, int left, int right, int bottom, double span, gfx_color_t grey);

/* The time ranges every graph on Satellites, History and X-Y plot can show. */
static const struct { const char *key, *name; unsigned secs; } ranges[] = {
    { "5m", "5 minutes", 300 },   { "15m", "15 minutes", 900 },  { "1h", "1 hour", 3600 },
    { "6h", "6 hours", 21600 },   { "24h", "24 hours", 86400 },  { "7d", "7 days", 604800 },
    { "30d", "30 days", 2592000 }, { "90d", "90 days", 7776000 }, { "1y", "1 year", 31536000 },
    { "5y", "5 years", 157680000 } };
#define RANGE_COUNT ((int)(sizeof ranges / sizeof ranges[0]))
static int g_range = 2;               /* index into ranges: 1 hour */

static long long hist_utc(void)
{
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return (long long)(((unsigned long long)ft.dwHighDateTime << 32 | ft.dwLowDateTime) / 10000000ULL) - 11644473600LL;
}

/* Seconds from the computer's clock to the time of the samples: not 0 where the front end dates them by GPS time and
   the clock is wrong (hist_dated(), only the GTK app). */
static long long g_hist_shift;

/* What a graph draws: the samples inside a time range, thinned to at most VIEW_MAX points. */
#define VIEW_MAX 1700
typedef struct { sample_t *s; int n; unsigned step; long long end; double span; int tier; } hview_t;

static int tier_for(unsigned secs)
{
    int t = 0;
    while (t < TIERS - 1 && (unsigned long long)tier_def[t].step * tier_def[t].cap < secs) t++;
    return t;
}

static void hview_build(hview_t *v, unsigned secs)
{
    long long end = hist_utc() + g_hist_shift, start = end - secs;
    int t = tier_for(secs);
    unsigned step = tier_def[t].step;
    unsigned out = (secs + VIEW_MAX - 1) / VIEW_MAX;
    out = (out + step - 1) / step * step;
    if (out < step) out = step;
    if (!v->s) v->s = malloc((VIEW_MAX + 8) * sizeof(sample_t));
    v->n = 0;
    v->step = out;
    v->end = end;
    v->span = secs;
    v->tier = t;
    if (!v->s || !g_ring[t].a) return;
    static acc_t a;
    memset(&a, 0, sizeof a);
    for (unsigned i = 0; i < g_ring[t].n; i++) {
        const sample_t *s = ring_at(t, i);
        if ((long long)s->utc < start || (long long)s->utc > end + 5) continue;
        unsigned b = s->utc / out;
        if (a.n && a.bucket != b && v->n < VIEW_MAX + 7) {
            acc_finish(&a, out, &v->s[v->n++]);
            memset(&a, 0, sizeof a);
        }
        a.bucket = b;
        acc_add(&a, s);
    }
    if (a.n && v->n < VIEW_MAX + 8) acc_finish(&a, out, &v->s[v->n++]);
}

static hview_t g_hv;
static const hview_t *g_hv_override;      /* the PDF export draws its own */

static const hview_t *hv(void)
{
    static unsigned ver = ~0u;
    static int range = -1;
    static long long at;
    if (g_hv_override) return g_hv_override;
    long long now = hist_utc() + g_hist_shift;
    if (ver != g_hist_ver || range != g_range || at != now) {
        hview_build(&g_hv, ranges[g_range].secs);
        ver = g_hist_ver; range = g_range; at = now;
    }
    return &g_hv;
}
