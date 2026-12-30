/*
 * lbe-mini-gpsdo-control-history.c - long-term history: the samples and their four tiers
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../license.txt)
 *
 * #included, not compiled on its own: by ../gui/charts-history.c (both apps, moved out of it unchanged) and
 * by lbe-mini-gpsdo-control-service.c (the service's own history). Each of them has rings of its own.
 * The file format and the channel's copy are in lbe-mini-gpsdo-control-histfile.c. Plain C, no system call.
 *
 * One-second samples are kept for an hour. Coarser copies, made by averaging, reach further back:
 * 10 s for a day, 5 min for 30 days and 1 h for 5 years.
 */

typedef struct {
    unsigned utc;                     /* seconds since 1970 at the start of the sample or bucket */
    unsigned n;                       /* seconds of data merged into it */
    unsigned gps_lost_s, pll_unlocked_s, holdover_s;       /* seconds of it with each fault */
    unsigned char have_drift, have_pos;
    unsigned char startup;            /* lost since connecting, never yet good: bit 0 GPS signal, bit 1 PLL lock */
    unsigned char edge;               /* in the padding, so the size is the same: EDGE_* bits */
    float best, avg;                  /* C/N0 dBHz, negative = no data */
    float drift;                      /* receiver clock drift, ns/s */
    float used, seen;                 /* satellites used, and with a signal; negative = no data */
    float sys_cno[7];                 /* average C/N0 per network, in gnss[] order; 0 = none */
    float alt;
    unsigned short gps_losses, pll_losses;   /* in the padding: real losses that start in it (EDGE_KNOWN) */
    double lat, lon;                  /* mean position of the fixes in it */
} sample_t;
_Static_assert(sizeof(sample_t) == 96, "sample_t is saved in history.bin: its size must not change");

/* Whether the first and the last second of a sample were a real loss (not start-up), so that a
   loss that runs on into the next bucket can be told from a new one, and with gps_losses and
   pll_losses every time range counts the same losses. EDGE_KNOWN is clear in history saved
   before 1.0.2, which is counted as before. */
enum { EDGE_GPS_FIRST = 1, EDGE_GPS_LAST = 2, EDGE_PLL_FIRST = 4, EDGE_PLL_LAST = 8, EDGE_KNOWN = 0x80 };

#define TIERS 4
static const struct { unsigned step, cap; } tier_def[TIERS] = { { 1, 3600 }, { 10, 8640 }, { 300, 8640 }, { 3600, 43830 } };

typedef struct { sample_t *a; unsigned n, next; } ring_t;
static ring_t g_ring[TIERS];
static unsigned g_hist_ver;           /* changes whenever the history does */
static unsigned g_hist_gen;           /* changes when it is cleared or replaced */

/* Running average of samples that fall in one bucket; also used to thin out a view. */
typedef struct {
    unsigned bucket, n;               /* bucket number = utc / step; n = seconds merged, 0 = empty */
    unsigned gps, pll, hold;
    unsigned startup;                 /* the samples' startup bits, together (fits the padding: the size is saved);
                                         bits 8-15: the bucket's EDGE_* bits; 16-23 and 24-31: its
                                         gps_losses and pll_losses, up to 255 */
    double best, avg, drift, used, seen, alt, lat, lon, cno[7];
    double wb, wa, wd, wu, ws, wp, wc[7];                  /* seconds that had each value */
} acc_t;
_Static_assert(sizeof(acc_t) == 248, "acc_t is saved in history.bin: its size must not change");
static acc_t g_acc[TIERS];

static void acc_add(acc_t *a, const sample_t *s)
{
    double w = s->n ? s->n : 1;
    /* edges, with the samples in time order: the first one's start, the latest one's end */
    unsigned was = (a->startup >> 8) & 0xFF, gl = (a->startup >> 16) & 0xFF, pl = a->startup >> 24;
    /* a loss that the sample before ended with and this one starts with is the same one */
    unsigned sg = s->gps_losses - (a->n && (was & EDGE_GPS_LAST) && (s->edge & EDGE_GPS_FIRST) && s->gps_losses);
    unsigned sp = s->pll_losses - (a->n && (was & EDGE_PLL_LAST) && (s->edge & EDGE_PLL_FIRST) && s->pll_losses);
    gl = a->n ? gl + sg : s->gps_losses;
    pl = a->n ? pl + sp : s->pll_losses;
    if (gl > 255) gl = 255;
    if (pl > 255) pl = 255;
    unsigned e = a->n ? was & (EDGE_GPS_FIRST | EDGE_PLL_FIRST | EDGE_KNOWN) & (s->edge | ~EDGE_KNOWN)
                      : s->edge & (EDGE_GPS_FIRST | EDGE_PLL_FIRST | EDGE_KNOWN);
    e |= s->edge & (EDGE_GPS_LAST | EDGE_PLL_LAST);      /* the samples come in time order */
    a->startup = (a->startup & 0xFF) | e << 8 | gl << 16 | pl << 24;
    a->n += (unsigned)w;
    a->gps += s->gps_lost_s; a->pll += s->pll_unlocked_s; a->hold += s->holdover_s;
    a->startup |= s->startup;
    /* bits 2 and 3: a real loss (not start-up) in the bucket, which must not be hidden by bits 0 and 1 */
    if (s->gps_lost_s && !(s->startup & 1)) a->startup |= 4;
    if (s->pll_unlocked_s && !(s->startup & 2)) a->startup |= 8;
    if (s->best >= 0) { a->best += s->best * w; a->wb += w; }
    if (s->avg >= 0) { a->avg += s->avg * w; a->wa += w; }
    if (s->have_drift) { a->drift += s->drift * w; a->wd += w; }
    if (s->used >= 0) { a->used += s->used * w; a->wu += w; }
    if (s->seen >= 0) { a->seen += s->seen * w; a->ws += w; }
    if (s->have_pos) { a->lat += s->lat * w; a->lon += s->lon * w; a->alt += s->alt * w; a->wp += w; }
    for (int k = 0; k < 7; k++)
        if (s->sys_cno[k] > 0) { a->cno[k] += s->sys_cno[k] * w; a->wc[k] += w; }
}

static void acc_finish(const acc_t *a, unsigned step, sample_t *o)
{
    memset(o, 0, sizeof *o);
    o->utc = a->bucket * step;
    o->n = a->n;
    o->gps_lost_s = a->gps; o->pll_unlocked_s = a->pll; o->holdover_s = a->hold;
    /* bits 0-1: start-up only, if no real loss; bits 2-3: a real loss, counted even when the state before is not known */
    o->startup = (unsigned char)((a->startup & ~(a->startup >> 2) & 3) | (a->startup & 12));
    o->edge = (unsigned char)(a->startup >> 8);
    o->gps_losses = (unsigned short)((a->startup >> 16) & 0xFF);
    o->pll_losses = (unsigned short)(a->startup >> 24);
    o->best = a->wb > 0 ? (float)(a->best / a->wb) : -1;
    o->avg = a->wa > 0 ? (float)(a->avg / a->wa) : -1;
    o->have_drift = a->wd > 0;
    o->drift = a->wd > 0 ? (float)(a->drift / a->wd) : 0;
    o->used = a->wu > 0 ? (float)(a->used / a->wu) : -1;
    o->seen = a->ws > 0 ? (float)(a->seen / a->ws) : -1;
    o->have_pos = a->wp > 0;
    if (a->wp > 0) { o->lat = a->lat / a->wp; o->lon = a->lon / a->wp; o->alt = (float)(a->alt / a->wp); }
    for (int k = 0; k < 7; k++) o->sys_cno[k] = a->wc[k] > 0 ? (float)(a->cno[k] / a->wc[k]) : 0;
}

static void ring_push(int t, const sample_t *s)
{
    ring_t *r = &g_ring[t];
    if (!r->a) return;
    r->a[r->next] = *s;
    r->next = (r->next + 1) % tier_def[t].cap;
    if (r->n < tier_def[t].cap) r->n++;
}

/* i = 0 is the oldest sample of tier t. */
static const sample_t *ring_at(int t, unsigned i)
{
    const ring_t *r = &g_ring[t];
    return &r->a[(r->next + tier_def[t].cap - r->n + i) % tier_def[t].cap];
}

static void hist_reset(void)
{
    for (int t = 0; t < TIERS; t++) g_ring[t].n = g_ring[t].next = 0;
    memset(g_acc, 0, sizeof g_acc);
    g_hist_ver++;
    g_hist_gen++;
}

/* A new one-second sample goes into the finest copy and into the running averages of the others. */
static void hist_feed(const sample_t *raw)
{
    ring_push(0, raw);
    for (int t = 1; t < TIERS; t++) {
        unsigned b = raw->utc / tier_def[t].step;
        if (g_acc[t].n && g_acc[t].bucket != b) {
            sample_t done;
            acc_finish(&g_acc[t], tier_def[t].step, &done);
            ring_push(t, &done);
            memset(&g_acc[t], 0, sizeof g_acc[t]);
        }
        g_acc[t].bucket = b;
        acc_add(&g_acc[t], raw);
    }
    g_hist_ver++;
}

/* Since when the PLL has been locked without a break, up to now; 0 = the history does not reach to now. Backwards through
   the samples, the finest first. *how: SINCE_EXACT or SINCE_ABOUT when the end of the last unlocked time was found,
   SINCE_AT_LEAST when the samples end before that, or have a hole in which nobody was looking, also one right after the
   unlocked time. */
#define LOCK_HOLE_S 60                    /* a restart of the program is shorter */
static long long hist_lock_start(long long now, int *how)
{
    long long at = now + 1;
    *how = SINCE_AT_LEAST;
    for (int t = 0; t < TIERS; t++) {
        long long step = tier_def[t].step;
        for (unsigned i = g_ring[t].a ? g_ring[t].n : 0; i-- > 0;) {
            const sample_t *s = ring_at(t, i);
            long long end = s->utc + step;
            if (s->utc >= at) continue;
            if (at - end > LOCK_HOLE_S) return at > now ? 0 : at;
            if (s->pll_unlocked_s) {
                if (at - end <= 2) *how = step >= 300 ? SINCE_ABOUT : SINCE_EXACT;
                return at > now ? 0 : at;
            }
            if (s->n + LOCK_HOLE_S < step) return at > now ? 0 : at;       /* a hole somewhere in it */
            at = s->utc;
        }
    }
    return at > now ? 0 : at;
}
