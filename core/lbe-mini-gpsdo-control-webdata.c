/*
 * lbe-mini-gpsdo-control-webdata - the web app: statistics, the sky over time, fixes, exports
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../license.txt)
 *
 * Part of the core: lbe-mini-gpsdo-control-core.c includes this file after lbe-mini-gpsdo-control-web.c.
 * docs/web-api.md describes the API.
 *
 * The figures are the ones the apps show. Their rules are written again here, because the apps' code draws and has data
 * of its own: ../gui/charts-stab.c (the CSV export, reliability, Allan deviation, histogram), ../gui/charts-sky.c (trails,
 * map, skyline, fixes) and ../gui/pages-home.c (clock, leap second). A rule that changes there has to change here too.
 *
 * Everything runs on the thread of the part "web", but for the sky's file, which belongs to the part "history" (it holds
 * the right to write the folder), and chronyc, which has a thread for itself. The history is copied under its lock and
 * worked on afterwards.
 */

/* ---- An answer that grows ---- */

typedef struct { char *b; size_t n, room; int bad; } wd_text_t;

LBE_PRINTF(2, 3) static void wd_put(wd_text_t *o, const char *fmt, ...)
{
    for (int again = 0; !o->bad; again++) {
        va_list ap;
        va_start(ap, fmt);
        int k = vsnprintf(o->b ? o->b + o->n : NULL, o->room - o->n, fmt, ap);
        va_end(ap);
        if (k < 0 || again > 1) { o->bad = 1; return; }
        if (o->n + (size_t)k < o->room) { o->n += (size_t)k; return; }
        size_t room = (o->room ? o->room * 2 : 16384) + (size_t)k;
        char *b = realloc(o->b, room);
        if (!b) { o->bad = 1; return; }
        o->b = b;
        o->room = room;
    }
}

/* A number, or null when it is not known. */
static void wd_num(wd_text_t *o, const char *name, int have, double v)
{
    if (have && isfinite(v)) wd_put(o, "\"%s\":%.9g", name, v);
    else wd_put(o, "\"%s\":null", name);
}

static void wd_str(wd_text_t *o, const char *name, const char *s)
{
    size_t n = 6 * strlen(s) + 8;
    char *t = malloc(n);
    if (!t) { o->bad = 1; return; }
    json_escape(t, n, s);
    wd_put(o, "\"%s\":\"%s\"", name, t);
    free(t);
}

/* file: the name it is saved under, or NULL for an answer in JSON. */
static void wd_send(web_conn_t *c, wd_text_t *o, const char *file, int head)
{
    char more[200] = "";
    if (file) snprintf(more, sizeof more, "Content-Disposition: attachment; filename=\"%s\"\r\n", file);
    if (o->bad || !o->b) web_say(c, 500, "", "Not enough memory.");
    else web_reply(c, 200, file ? "text/csv; charset=utf-8" : "application/json", more, o->b, head);
    free(o->b);
}

/* The value of name= in what follows the "?". 1 = there, 0 = not, -1 = too long. */
static int wd_query(const char *q, const char *name, char *t, size_t n)
{
    size_t k = strlen(name);
    for (; q && *q; q = strchr(q, '&') ? strchr(q, '&') + 1 : NULL) {
        if (strncmp(q, name, k) || q[k] != '=') continue;
        size_t len = strcspn(q + k + 1, "&");
        if (len >= n) return -1;
        memcpy(t, q + k + 1, len);
        t[len] = 0;
        return 1;
    }
    return 0;
}

static int wd_span(web_conn_t *c, const char *query, int *secs)
{
    char t[24];
    int r = wd_query(query, "seconds", t, sizeof t);
    *secs = 3600;
    if (!r || (r > 0 && !int_arg(t, 60, 158000000, secs))) return 1;
    web_say(c, 400, "", "seconds is 60 to 158000000 (5 years).");
    return 0;
}

static void wd_iso(char *t, size_t n, long long utc)
{
    plat_tm_t d = { 0 };
    plat_100ns_to_tm((utc + 11644473600LL) * 10000000, &d);
    snprintf(t, n, "%04d-%02d-%02dT%02d:%02d:%02dZ", d.year, d.mon, d.day, d.hour, d.min, d.sec);
}

/* ---- The history: a copy of the finest tier that covers a time ---- */

typedef struct { sample_t *s; unsigned n, done, step; int tier; } wd_hist_t;     /* done: without the bucket still being averaged */

static int wd_tier(unsigned secs)
{
    int t = 0;
    while (t < TIERS - 1 && (unsigned long long)tier_def[t].step * tier_def[t].cap < secs) t++;
    return t;
}

/* Copies it, unless h has it already. 0 = no memory. h begins as { .tier = -1 }. */
static int wd_hist(wd_hist_t *h, unsigned secs)
{
    int t = wd_tier(secs);
    if (h->tier == t) return 1;
    free(h->s);
    memset(h, 0, sizeof *h);
    h->step = tier_def[t].step;
    if (!(h->s = malloc((tier_def[t].cap + 1) * sizeof *h->s))) { h->tier = -1; return 0; }
    h->tier = t;
    if (!FLAG_GET(&svc_hist.on)) return 1;
    plat_rwlock_read(&svc_hist.lock);
    if (g_ring[t].a) {
        unsigned n = g_ring[t].n, first = n ? (unsigned)(ring_at(t, 0) - g_ring[t].a) : 0, k = tier_def[t].cap - first;
        if (k > n) k = n;
        memcpy(h->s, g_ring[t].a + first, k * sizeof *h->s);
        memcpy(h->s + k, g_ring[t].a, (n - k) * sizeof *h->s);
        h->n = h->done = n;
        if (t > 0 && g_acc[t].n) acc_finish(&g_acc[t], h->step, &h->s[h->n++]);
    }
    plat_rwlock_read_done(&svc_hist.lock);
    /* history.bin has no checksum: a damaged value must not become a wrong index or a word that is not JSON */
    for (unsigned i = 0; i < h->n; i++) if (!isfinite(h->s[i].drift)) h->s[i].have_drift = 0;
    return 1;
}

/* ---- Stability ---- */

typedef struct { unsigned rows, observed, gps_s, pll_s, hold_s, gps_events, pll_events, longest; int have_drift; double dmin, dmax; } wd_report_t;

/* report_stats() of charts-stab.c, which explains what counts as a loss. */
static void wd_report(wd_report_t *r, const wd_hist_t *h, unsigned secs)
{
    int gps_on = -1, pll_on = -1;                      /* the state before: -1 not known */
    unsigned run = 0;
    const sample_t *prev = NULL;
    long long start = hist_now() - secs;
    memset(r, 0, sizeof *r);
    r->dmin = 1e9;
    r->dmax = -1e9;
    for (unsigned i = 0; i < h->n; i++) {
        const sample_t *s = &h->s[i];
        unsigned close_by = h->step > 1 ? h->step : 3;
        if (prev && (long long)s->utc > (long long)prev->utc + close_by) gps_on = pll_on = -1;
        if (s->startup & 1) gps_on = -1;
        if (s->startup & 2) pll_on = -1;
        if ((long long)s->utc < start) {               /* before the period: only its state matters */
            gps_on = s->gps_lost_s != 0; pll_on = s->pll_unlocked_s != 0; prev = s;
            continue;
        }
        r->rows++;
        r->observed += s->n ? s->n : 1;
        r->gps_s += s->gps_lost_s; r->pll_s += s->pll_unlocked_s; r->hold_s += s->holdover_s;
        int next = prev && (long long)s->utc <= (long long)prev->utc + close_by, edges = next && (prev->edge & s->edge & EDGE_KNOWN);
        int gps_full = next && prev->gps_lost_s >= (prev->n ? prev->n : 1u);
        int gps_cont = edges ? (prev->edge & EDGE_GPS_LAST) && (s->edge & EDGE_GPS_FIRST) : 1;
        int pll_cont = edges ? (prev->edge & EDGE_PLL_LAST) && (s->edge & EDGE_PLL_FIRST) : 1;
        int gps_new = !gps_on || ((s->startup & 4) && (gps_on < 0 || !(prev->startup & 4) || !gps_cont));
        int pll_new = !pll_on || ((s->startup & 8) && (pll_on < 0 || !(prev->startup & 8) || !pll_cont));
        if (s->edge & EDGE_KNOWN) r->gps_events += s->gps_losses - (edges && gps_cont && s->gps_losses);
        else if (s->gps_lost_s && gps_new) r->gps_events++;
        if (!s->gps_lost_s) run = 0;
        else if (gps_new) run = s->gps_lost_s;
        else if (run) run = (edges ? gps_cont : gps_full) ? run + s->gps_lost_s : s->gps_lost_s;
        if (run > r->longest) r->longest = run;
        prev = s;
        if (s->edge & EDGE_KNOWN) r->pll_events += s->pll_losses - (edges && pll_cont && s->pll_losses);
        else if (s->pll_unlocked_s && pll_new) r->pll_events++;
        gps_on = s->gps_lost_s != 0;
        pll_on = s->pll_unlocked_s != 0;
        if (!s->have_drift) continue;
        r->have_drift = 1;
        if (s->drift < r->dmin) r->dmin = s->drift;
        if (s->drift > r->dmax) r->dmax = s->drift;
    }
}

/* The fractional frequency of each step of the range, NAN where there is none, as stab_series(). */
static void wd_allan(wd_text_t *o, const wd_hist_t *h, unsigned secs)
{
    long long start = hist_now() - secs;
    int n = (int)(secs / h->step) + 1, k = 0, used[40];
    double tau[40], adev[40], *y = malloc((size_t)n * sizeof *y);
    if (!y) { o->bad = 1; return; }
    for (int i = 0; i < n; i++) y[i] = NAN;
    for (unsigned i = 0; i < h->n; i++) {
        const sample_t *s = &h->s[i];
        if ((long long)s->utc < start || !s->have_drift) continue;
        long long at = ((long long)s->utc - start) / h->step;
        if (at < n) y[at] = s->drift * 1e-9;           /* ns/s -> parts per 1 */
    }
    k = allan(y, n, h->step, tau, adev, used, 40);
    free(y);
    if (k < 0) o->bad = 1;
    wd_put(o, "\"allan\":{\"tau0_s\":%u,\"points\":[", h->step);
    for (int i = 0; i < k; i++) wd_put(o, "%s[%.0f,%.9g,%d]", i ? "," : "", tau[i], adev[i], used[i]);
    wd_put(o, "]}");
}

/* The share of the time in each band of drift, as stab_hist(): about 24 bands on a round step. */
static void wd_bands(wd_text_t *o, const wd_hist_t *h, unsigned secs)
{
    static const double nice[] = { 0.1, 0.2, 0.5, 1, 2, 5, 10, 20, 50, 100, 200, 500, 1000, 2000, 5000 };
    long long start = hist_now() - secs;
    double lo = 1e30, hi = -1e30, sum = 0, wsum = 0, sq = 0, step = 1, cnt[64] = { 0 };
    for (unsigned i = 0; i < h->done; i++) {
        const sample_t *s = &h->s[i];
        if ((long long)s->utc < start || !s->have_drift) continue;
        double w = s->n ? s->n : 1;
        if (s->drift < lo) lo = s->drift;
        if (s->drift > hi) hi = s->drift;
        sum += w * s->drift;
        wsum += w;
    }
    if (wsum <= 0) {
        wd_put(o, "\"histogram\":{\"from\":0,\"step\":1,\"counts\":[],\"mean\":null,\"deviation\":null,\"lowest\":null,\"highest\":null,\"n\":0}");
        return;
    }
    for (int i = 0; i < 15; i++) { step = nice[i]; if ((hi - lo) / nice[i] <= 24) break; }
    double b0 = floor(lo / step) * step, mean = sum / wsum, bands = floor((hi - b0) / step) + 1;
    int nb = bands < 1 ? 1 : bands > 64 ? 64 : (int)bands;
    for (unsigned i = 0; i < h->done; i++) {
        const sample_t *s = &h->s[i];
        if ((long long)s->utc < start || !s->have_drift) continue;
        double w = s->n ? s->n : 1, at = floor((s->drift - b0) / step);
        cnt[at < 0 ? 0 : at >= nb ? nb - 1 : (int)at] += w;
        sq += w * (s->drift - mean) * (s->drift - mean);
    }
    wd_put(o, "\"histogram\":{\"from\":%.9g,\"step\":%.9g,\"counts\":[", b0, step);
    for (int i = 0; i < nb; i++) wd_put(o, "%s%.0f", i ? "," : "", cnt[i]);
    wd_put(o, "],\"mean\":%.9g,\"deviation\":%.9g,\"lowest\":%.9g,\"highest\":%.9g,\"n\":%.0f}", mean, sqrt(sq / wsum), lo, hi, wsum);
}

static void wd_stability(web_conn_t *c, unsigned secs, int head)
{
    static const struct { const char *name; unsigned secs; } periods[] = {
        { "24 hours", 86400 }, { "7 days", 604800 }, { "30 days", 2592000 }, { "1 year", 31536000 }, { "5 years", 157680000 } };
    wd_text_t o = { 0 };
    wd_hist_t h = { .tier = -1 };
    wd_put(&o, "{\"seconds\":%u,\"periods\":[", secs);
    for (int i = 0; i < 5; i++) {
        wd_report_t r;
        if (!wd_hist(&h, periods[i].secs)) { o.bad = 1; break; }
        wd_report(&r, &h, periods[i].secs);
        double seen = r.observed ? r.observed : 1;
        wd_put(&o, "%s{\"name\":\"%s\",\"seconds\":%u,\"rows\":%u,\"recorded_s\":%u,", i ? ",\n" : "", periods[i].name, periods[i].secs, r.rows, r.observed);
        wd_num(&o, "gps_pct", r.rows != 0, 100.0 * (seen - (r.gps_s > seen ? seen : r.gps_s)) / seen);
        wd_put(&o, ",");
        wd_num(&o, "pll_pct", r.rows != 0, 100.0 * (seen - (r.pll_s > seen ? seen : r.pll_s)) / seen);
        wd_put(&o, ",\"losses\":%u,\"unlocks\":%u,\"longest_loss_s\":%u,\"holdover_s\":%u,", r.gps_events, r.pll_events, r.longest, r.hold_s);
        wd_num(&o, "largest_drift_ns_s", r.have_drift, fabs(r.dmax) > fabs(r.dmin) ? fabs(r.dmax) : fabs(r.dmin));
        wd_put(&o, "}");
    }
    wd_put(&o, "],\n");
    if (!o.bad && wd_hist(&h, secs)) {
        wd_allan(&o, &h, secs);
        wd_put(&o, ",\n");
        wd_bands(&o, &h, secs);
    } else o.bad = 1;
    wd_put(&o, "}\n");
    free(h.s);
    wd_send(c, &o, NULL, head);
}

/* ---- The history as CSV: export_csv() ---- */

static void wd_csv_num(wd_text_t *o, int have, double v, int decimals)
{
    if (have) wd_put(o, ",%.*f", decimals, v);
    else wd_put(o, ",");
}

static void wd_history_csv(web_conn_t *c, unsigned secs, int with_pos, int head)
{
    static const struct { const char *key; unsigned secs; } ranges[] = { { "5m", 300 }, { "15m", 900 }, { "1h", 3600 }, { "6h", 21600 }, { "24h", 86400 },
        { "7d", 604800 }, { "30d", 2592000 }, { "90d", 7776000 }, { "1y", 31536000 }, { "5y", 157680000 } };
    wd_text_t o = { 0 };
    wd_hist_t h = { .tier = -1 };
    char key[24], name[100];
    plat_tm_t now;
    long long start = hist_now() - secs;
    if (hide_pos()) with_pos = 0;
    wd_put(&o, "utc,resolution_s,gps_lost_s,pll_unlocked_s,holdover_s,best_cno_dbhz,avg_used_cno_dbhz,sats_seen,sats_used,"
               "cno_gps,cno_glonass,cno_galileo,cno_beidou,cno_sbas,cno_qzss,cno_other,clock_drift_ns_s%s\n", with_pos ? ",latitude,longitude,altitude_m" : "");
    if (!wd_hist(&h, secs)) o.bad = 1;
    int dec = h.step == 1 ? 0 : 1;
    for (unsigned i = 0; i < h.n && !o.bad; i++) {
        const sample_t *s = &h.s[i];
        if ((long long)s->utc < start) continue;
        char when[48];
        wd_iso(when, sizeof when, s->utc);
        wd_put(&o, "%s,%u,%u,%u,%u", when, h.step, s->gps_lost_s, s->pll_unlocked_s, s->holdover_s);
        wd_csv_num(&o, s->best >= 0, s->best, dec);
        wd_csv_num(&o, s->avg >= 0, s->avg, dec);
        wd_csv_num(&o, s->seen >= 0, s->seen, dec);
        wd_csv_num(&o, s->used >= 0, s->used, dec);
        for (int k = 0; k < 7; k++) wd_csv_num(&o, s->sys_cno[k] > 0, s->sys_cno[k], dec);
        wd_csv_num(&o, s->have_drift, s->drift, dec);
        if (with_pos) {
            wd_csv_num(&o, s->have_pos, s->lat, 7);
            wd_csv_num(&o, s->have_pos, s->lon, 7);
            wd_csv_num(&o, s->have_pos, s->alt, 1);
        }
        wd_put(&o, "\n");
    }
    free(h.s);
    snprintf(key, sizeof key, "%us", secs);
    for (size_t i = 0; i < sizeof ranges / sizeof ranges[0]; i++) if (ranges[i].secs == secs) snprintf(key, sizeof key, "%s", ranges[i].key);
    plat_local_tm(&now);
    snprintf(name, sizeof name, "lbe-mini-gpsdo-control-history-%s-%04d%02d%02d.csv", key, now.year, now.mon, now.day);
    wd_send(c, &o, name, head);
}

/* "Clear saved history...": the part "history" does it, as it has the file and samples that still wait for their time. */
static void wd_history_clear(web_conn_t *c)
{
    char dir[1100] = "", path[1200];
    const char *text = "The saved history is deleted and the graphs are cleared.";
    if (FLAG_GET(&svc_hist.on) && FLAG_GET(&svc_hist.writer)) {
        FLAG_SET(&svc_hist.cleared, 0);
        __atomic_fetch_or(&svc_hist.clear, 1, __ATOMIC_ACQ_REL);
        for (int i = 0; i < 100 && !FLAG_GET(&svc_hist.cleared); i++) plat_sleep_ms(20);
        if (!svc_hist.cleared) text = "The history is being deleted.";
        else if (svc_hist.cleared == 2) text = "The graphs are cleared. Another program has the history's folder, so no file was deleted.";
        else if (svc_hist.cleared < 0) { web_say(c, 500, "", "The graphs are cleared, but the history file cannot be deleted."); return; }
    } else {
        if (FLAG_GET(&svc_hist.on)) {
            plat_rwlock_write(&svc_hist.lock);
            hist_reset();
            plat_rwlock_write_done(&svc_hist.lock);
            text = "The graphs are cleared. No history is saved at the moment, so no file was deleted.";
        } else {                                       /* kept no longer: what an earlier time has left */
            void *lock = NULL;
            snprintf(dir, sizeof dir, "%s", svc_hist.base);
            if (!dir[0] && !history_dir(dir, sizeof dir, g_sim, svc_system)) dir[0] = 0;
            if (dir[0] && !history_of(dir, sizeof dir, svc.dev.info.serial, 0)) { web_say(c, 500, "", "It is not known which device the saved history belongs to: history-device.txt cannot be read. Nothing was deleted."); return; }
            hist_path(path, sizeof path, dir, "history.bin");
            if (!dir[0] || !plat_file_there(path)) { web_say(c, 200, "", "There is no saved history."); return; }
            if (plat_dir_lock(dir, &lock) != 1) { web_say(c, 500, "", "Another program writes the history. Clear it there."); return; }
            int bad = plat_file_remove(path);
            plat_dir_unlock(lock);
            if (bad) { web_say(c, 500, "", "The history file cannot be deleted."); return; }
            text = "The saved history is deleted.";
        }
    }
    event_add("clear", "saved history cleared");
    web_say(c, 200, "", text);
}

/* ---- The sky: trails and signal map, as in charts-sky.c ---- */

#define WSKY_SATS   128
#define WSKY_POINTS 360                                /* per satellite; one per degree moved, or per minute */
#define WSKY_GAP    120000u                            /* unseen for longer than this: the two ends are not joined */
#define WSKY_KEEP   (3 * 3600000u)                     /* older points are not shown */
#define WSKY_AZ     36                                 /* 10 degrees each */
#define WSKY_EL     18                                 /* 5 degrees each */
#define WSKY_SECTOR 3                                  /* observed cells before a direction gets a skyline */
#define WSKY_KNOWN  18                                 /* directions needed before a figure is given */
#define WSKY_HEAD   24
#define WSKY_SIZE   (WSKY_HEAD + WSKY_AZ * WSKY_EL * 16 + 4 + WSKY_SATS * (17 + WSKY_POINTS * 13))

typedef struct { ULONGLONG t; short az; signed char el; unsigned char cno, brk; } wsky_point_t;       /* t: wsky_now() */
typedef struct { char sys; int id, n, head, sum, cnt; ULONGLONG seen; wsky_point_t p[WSKY_POINTS]; } wsky_trail_t;
typedef struct { unsigned n, clear; double cno; } wsky_cell_t;

/* The clock of the trails. Three hours are added, or points from before a restart of this computer would have a time below 0. */
static ULONGLONG wsky_now(void) { return plat_tick64_ms() + WSKY_KEEP; }

enum { WSKY_UNREAD, WSKY_READ, WSKY_BROKEN, WSKY_LOCKED };        /* BROKEN: to be renamed before a save; LOCKED: cannot be read */
static struct {
    plat_rwlock_t lock;                                /* the part "web" gathers, the part "history" loads and saves */
    wsky_trail_t trail[WSKY_SATS];
    wsky_cell_t cell[WSKY_AZ][WSKY_EL];
    int forget;                                        /* cleared while nothing is saved: a map in a file must not come back later */
    int file;                                          /* only for the part "history", like dir */
    char dir[1100];
} wsky = { .lock = PLAT_RWLOCK_INIT };

static void wsky_reset(void)                           /* the caller has the lock */
{
    memset(wsky.trail, 0, sizeof wsky.trail);
    memset(wsky.cell, 0, sizeof wsky.cell);
}

/* From open sky? Satellites near the horizon are weaker with nothing in the way too: 20 dBHz there, 30 from 45 degrees up. */
static int wsky_clear(int el, int cno) { return cno >= 20 + 10.0 * (el < 45 ? el : 45) / 45; }

/* The satellite's trail, or a free one, or else the one not heard from for longest. */
static wsky_trail_t *wsky_find(char sys, int id)
{
    wsky_trail_t *spare = &wsky.trail[0];
    for (int i = 0; i < WSKY_SATS; i++) {
        wsky_trail_t *t = &wsky.trail[i];
        if (t->n && t->sys == sys && t->id == id) return t;
        if (spare->n && (!t->n || t->seen < spare->seen)) spare = t;
    }
    memset(spare, 0, sizeof *spare);
    spare->sys = sys;
    spare->id = id;
    return spare;
}

static void wsky_push(wsky_trail_t *t, wsky_point_t q)
{
    t->p[t->head] = q;
    t->head = (t->head + 1) % WSKY_POINTS;
    if (t->n < WSKY_POINTS) t->n++;
}

/* Once per satellite message. */
static void wsky_collect(const gpsstate_t *g)
{
    static DWORD last_tick;
    if (!g->nsky || g->sat_tick == last_tick) return;
    last_tick = g->sat_tick;
    ULONGLONG now = wsky_now();
    plat_rwlock_write(&wsky.lock);
    if (g->have_pvt && (g->fix == 3 || g->fix == 4))   /* before a fix, silence means searching */
        for (int i = 0; i < g->nsky; i++) {
            int el = g->sky[i].el, az = g->sky[i].az, e = el / 5;
            if (el < 0 || az < 0) continue;
            wsky_cell_t *q = &wsky.cell[(az % 360) / 10][e < WSKY_EL ? e : WSKY_EL - 1];
            q->n++;
            q->cno += g->sky[i].cno;
            q->clear += (unsigned)wsky_clear(el, g->sky[i].cno);
        }
    for (int i = 0; i < g->nsky; i++) {
        wsky_trail_t *t = wsky_find(g->sky[i].sys, g->sky[i].id);
        const wsky_point_t *last = t->n ? &t->p[(t->head + WSKY_POINTS - 1) % WSKY_POINTS] : NULL;
        int brk = !last || now - t->seen > WSKY_GAP;
        if (brk) t->sum = t->cnt = 0;
        t->seen = now;
        t->sum += g->sky[i].cno;
        t->cnt++;
        if (!brk && last->el == g->sky[i].el && last->az == g->sky[i].az && now - last->t < 60000) continue;
        /* the signal: average since the previous point */
        wsky_push(t, (wsky_point_t){ now, (short)g->sky[i].az, (signed char)g->sky[i].el, (unsigned char)(t->sum / t->cnt), (unsigned char)brk });
        t->sum = t->cnt = 0;
    }
    plat_rwlock_write_done(&wsky.lock);
}

/* The elevation in each direction, in steps of 5 degrees, that disagrees with the fewest cells: clear ones below it, blocked
   ones above. -1 = too little seen. Returns the directions that have one; *open: the share of the sky above it, by area. */
static int wsky_line(int line[WSKY_AZ], double *open)
{
    int known = 0;
    double sum = 0;
    for (int a = 0; a < WSKY_AZ; a++) {
        const wsky_cell_t *q = wsky.cell[a];
        int seen = 0, wrong = 0, at = 0;
        for (int e = 0; e < WSKY_EL; e++) if (q[e].n) { seen++; wrong += 2ull * q[e].clear < q[e].n; }
        line[a] = -1;
        if (seen < WSKY_SECTOR) continue;
        int best = wrong;
        for (int e = 0; e < WSKY_EL; e++) {            /* raise it over one band at a time */
            if (q[e].n) wrong += 2ull * q[e].clear >= q[e].n ? 1 : -1;
            if (wrong < best) { best = wrong; at = e + 1; }
        }
        line[a] = 5 * at;
        known++;
        sum += 1 - sin(line[a] * 3.14159265358979 / 180);
    }
    *open = known ? sum / known : 0;
    return known;
}

static void wd_skymap(web_conn_t *c, int head)
{
    wd_text_t o = { 0 };
    ULONGLONG now = wsky_now();
    int line[WSKY_AZ], any = 0;
    double open;
    /* only this thread and a load at the start write it: reading holds up nobody but a save */
    plat_rwlock_read(&wsky.lock);
    wd_put(&o, "{\"trails\":[");
    for (int i = 0; i < WSKY_SATS; i++) {
        const wsky_trail_t *t = &wsky.trail[i];
        int n = 0;
        if (!t->n || now - t->seen > WSKY_KEEP) continue;
        for (int k = 0; k < t->n; k++) {
            const wsky_point_t *q = &t->p[(t->head + WSKY_POINTS - t->n + k) % WSKY_POINTS];
            if (now - q->t > WSKY_KEEP) continue;
            if (!n) wd_put(&o, "%s{\"system\":\"%c\",\"id\":%d,\"points\":[", any++ ? "},\n" : "", t->sys, t->id);
            wd_put(&o, "%s[%d,%d,%d,%d]", n ? "," : "", q->az, q->el, q->cno, q->brk || !n);
            n++;
        }
        if (n) wd_put(&o, "]");
    }
    wd_put(&o, "%s],\n\"cells\":{\"az_step\":10,\"el_step\":5,\"mean\":[", any ? "}" : "");
    for (int a = 0; a < WSKY_AZ; a++) {
        wd_put(&o, "%s[", a ? "," : "");
        for (int e = 0; e < WSKY_EL; e++) {
            const wsky_cell_t *q = &wsky.cell[a][e];
            if (q->n) wd_put(&o, "%s%.1f", e ? "," : "", q->cno / q->n);
            else wd_put(&o, "%snull", e ? "," : "");
        }
        wd_put(&o, "]");
    }
    int known = wsky_line(line, &open);
    plat_rwlock_read_done(&wsky.lock);
    wd_put(&o, "]},\n\"skyline\":[");
    for (int a = 0; a < WSKY_AZ; a++) wd_put(&o, "%s%d", a ? "," : "", line[a]);
    wd_put(&o, "],\"directions\":%d,", known);
    wd_num(&o, "open_pct", known >= WSKY_KNOWN, 100 * open);
    wd_put(&o, "}\n");
    wd_send(c, &o, NULL, head);
}

/* sky.bin beside history.bin, in the apps' format (charts-sky.c describes it), so the GTK app and a service that take turns
   with a folder go on with the same map. */
static uint32_t wsky_crc(const BYTE *p, size_t n)
{
    uint32_t c = ~0u;
    while (n--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++) c = c >> 1 ^ (c & 1 ? 0xEDB88320u : 0);
    }
    return ~c;
}

static size_t wsky_pack(BYTE *b)
{
    ULONGLONG now = wsky_now();
    long long utc = hist_now();
    BYTE *p = b + WSKY_HEAD;
    for (int a = 0; a < WSKY_AZ; a++)
        for (int e = 0; e < WSKY_EL; e++) {
            const wsky_cell_t *q = &wsky.cell[a][e];
            uint64_t bits;
            memcpy(&bits, &q->cno, 8);
            p = put_le(put_le(put_le(p, q->n, 4), q->clear, 4), bits, 8);
        }
    BYTE *count = p;
    unsigned trails = 0;
    p += 4;
    for (int i = 0; i < WSKY_SATS; i++) {
        const wsky_trail_t *t = &wsky.trail[i];
        if (!t->n || now - t->seen > WSKY_KEEP) continue;
        *p++ = (BYTE)t->sys;
        p = put_le(put_le(p, (uint32_t)t->id, 4), (uint64_t)(utc - (long long)((now - t->seen) / 1000)), 8);
        BYTE *points = p;
        unsigned n = 0;
        p += 4;
        for (int k = 0; k < t->n; k++) {
            const wsky_point_t *q = &t->p[(t->head + WSKY_POINTS - t->n + k) % WSKY_POINTS];
            if (now - q->t > WSKY_KEEP) continue;
            p = put_le(put_le(p, (uint64_t)(utc - (long long)((now - q->t) / 1000)), 8), (uint16_t)q->az, 2);
            *p++ = (BYTE)q->el;
            *p++ = q->cno;
            *p++ = q->brk || !n;
            n++;
        }
        put_le(points, n, 4);
        trails++;
    }
    put_le(count, trails, 4);
    memcpy(b, "LBESKY1", 8);
    BYTE *h = put_le(put_le(put_le(put_le(b + 8, WSKY_AZ, 2), WSKY_EL, 2), WSKY_SATS, 2), WSKY_POINTS, 2);
    put_le(put_le(h, (uint64_t)(p - b - WSKY_HEAD), 4), wsky_crc(b + WSKY_HEAD, (size_t)(p - b - WSKY_HEAD)), 4);
    return (size_t)(p - b);
}

/* add = 0 only checks the bytes, 1 adds them to what this run has: cells are added up, and a trail comes in front of what
   this run has of that satellite. 1 = every value is possible. */
static int wsky_unpack(const BYTE *b, size_t size, int add)
{
    const BYTE *p = b + WSKY_HEAD, *end = b + size;
    ULONGLONG now = wsky_now();
    long long utc = hist_now();
    if (size < WSKY_HEAD + WSKY_AZ * WSKY_EL * 16 + 4 || memcmp(b, "LBESKY1", 8) || get_le(b + 8, 2) != WSKY_AZ || get_le(b + 10, 2) != WSKY_EL ||
        get_le(b + 12, 2) != WSKY_SATS || get_le(b + 14, 2) != WSKY_POINTS || get_le(b + 16, 4) != size - WSKY_HEAD ||
        get_le(b + 20, 4) != wsky_crc(p, size - WSKY_HEAD)) return 0;
    for (int a = 0; a < WSKY_AZ; a++)
        for (int e = 0; e < WSKY_EL; e++, p += 16) {
            wsky_cell_t q = { (unsigned)get_le(p, 4), (unsigned)get_le(p + 4, 4), 0 }, *mine = &wsky.cell[a][e];
            uint64_t bits = get_le(p + 8, 8);
            memcpy(&q.cno, &bits, 8);
            if (q.clear > q.n || !(q.cno >= 0 && q.cno <= 255.0 * q.n)) return 0;
            if (add && mine->n + q.n >= q.n) { mine->n += q.n; mine->clear += q.clear; mine->cno += q.cno; }
        }
    unsigned trails = (unsigned)get_le(p, 4);
    p += 4;
    if (trails > WSKY_SATS) return 0;
    while (trails--) {
        if (end - p < 17) return 0;
        char sys = (char)*p;
        int id = (int)(int32_t)get_le(p + 1, 4), use;
        long long seen = (long long)((uint64_t)utc - get_le(p + 5, 8));        /* seconds ago; from the future = a clock that was set back: no trail */
        unsigned n = (unsigned)get_le(p + 13, 4);
        p += 17;
        if (n > WSKY_POINTS || (size_t)(end - p) < n * 13u || sys <= 32 || sys > 126 || strchr("\"\\", sys)) return 0;
        use = add && seen >= 0 && seen <= WSKY_KEEP / 1000;
        wsky_trail_t *t = NULL, mine = { 0 };
        for (int i = 0; use && !t && i < WSKY_SATS; i++) if (wsky.trail[i].n && wsky.trail[i].sys == sys && wsky.trail[i].id == id) t = &wsky.trail[i];
        for (int i = 0; use && !t && i < WSKY_SATS; i++) if (!wsky.trail[i].n) t = &wsky.trail[i];
        if (t) {
            mine = *t;
            memset(t, 0, sizeof *t);
            t->sys = sys;
            t->id = id;
            t->seen = now - (ULONGLONG)seen * 1000;
        }
        for (unsigned k = 0; k < n; k++, p += 13) {
            long long ago = (long long)((uint64_t)utc - get_le(p, 8));
            unsigned az = (unsigned)get_le(p + 8, 2);
            wsky_point_t q = { 0, (short)az, (signed char)p[10], p[11], p[12] };
            if (az > 360 || p[10] > 90 || q.brk > 1) return 0;
            if (!t || ago < 0 || ago > WSKY_KEEP / 1000) continue;
            q.t = now - (ULONGLONG)ago * 1000;
            if (!t->n) q.brk = 1;
            wsky_push(t, q);
        }
        if (!t || !mine.n) continue;
        for (int k = 0; k < mine.n; k++) {
            wsky_point_t q = mine.p[(mine.head + WSKY_POINTS - mine.n + k) % WSKY_POINTS];
            if (!k) q.brk = !t->n || q.t > t->seen + WSKY_GAP;
            wsky_push(t, q);
        }
        t->seen = mine.seen; t->sum = mine.sum; t->cnt = mine.cnt;
    }
    return p == end;
}

/* These three are for the part "history", while it holds the folder's lock. */
static void websky_load(const char *dir)
{
    char path[1200];
    if (wsky.file != WSKY_UNREAD && !strcmp(wsky.dir, dir)) return;
    snprintf(wsky.dir, sizeof wsky.dir, "%s", dir);
    wsky.file = WSKY_READ;
    hist_path(path, sizeof path, dir, "sky.bin");
    errno = 0;
    FILE *f = plat_fopen(path, "rb");
    if (!f) { if (errno != ENOENT) wsky.file = WSKY_LOCKED; }
    else {
        BYTE *b = malloc(WSKY_SIZE + 1);
        size_t n = b ? fread(b, 1, WSKY_SIZE + 1, f) : 0;
        int bad = !b || ferror(f);
        fclose(f);
        plat_rwlock_write(&wsky.lock);
        if (bad) wsky.file = WSKY_LOCKED;
        else if (n > WSKY_SIZE || !wsky_unpack(b, n, 0)) wsky.file = WSKY_BROKEN;
        else if (!wsky.forget) wsky_unpack(b, n, 1);
        wsky.forget = 0;
        plat_rwlock_write_done(&wsky.lock);
        free(b);
    }
    if (wsky.file == WSKY_LOCKED) io_eprintf("The file %s cannot be read. It is left as it is, and the sky plot's map is not saved.\n", path);
    if (wsky.file == WSKY_BROKEN) io_eprintf("The file %s is damaged: the sky plot's map starts empty. The old file is kept as sky.bin.bad.\n", path);
}

static void websky_save(const char *dir)
{
    static int told;
    char path[1200], bad[1200];
    websky_load(dir);
    if (wsky.file == WSKY_LOCKED) return;
    if (wsky.file == WSKY_BROKEN) {
        hist_path(path, sizeof path, dir, "sky.bin");
        hist_path(bad, sizeof bad, dir, "sky.bin.bad");
        if (plat_file_replace(path, bad)) return;
        wsky.file = WSKY_READ;
    }
    BYTE *b = malloc(WSKY_SIZE);
    if (!b) return;
    plat_rwlock_read(&wsky.lock);
    size_t n = wsky_pack(b);
    plat_rwlock_read_done(&wsky.lock);
    int failed = hist_write_as(dir, "sky.bin", b, n);
    free(b);
    if (failed && !told) io_eprintf("Cannot write the sky plot's map in %s (error %lu). It is tried again.\n", dir, plat_last_error());
    told = failed;
}

static void websky_forget(const char *dir)
{
    char path[1200];
    plat_rwlock_write(&wsky.lock);
    wsky_reset();
    plat_rwlock_write_done(&wsky.lock);
    if (wsky.file == WSKY_LOCKED) return;
    hist_path(path, sizeof path, dir, "sky.bin");
    if (plat_file_there(path) && plat_file_remove(path)) return;       /* the next save replaces it */
    wsky.file = WSKY_READ;
}

static void wd_skymap_clear(web_conn_t *c)
{
    plat_rwlock_write(&wsky.lock);
    wsky_reset();
    if (!FLAG_GET(&svc_hist.writer)) wsky.forget = 1;
    plat_rwlock_write_done(&wsky.lock);
    if (FLAG_GET(&svc_hist.writer)) __atomic_fetch_or(&svc_hist.clear, 2, __ATOMIC_ACQ_REL);
    event_add("clear", "trails and signal map of the sky plot cleared");
    web_say(c, 200, "", "The trails and the signal map are cleared.");
}

/* ---- Fixes: the last hour, one a second ---- */

#define WD_FIXES 3600
static struct { long long utc; double lat, lon, alt; } wd_fix[WD_FIXES];
static int wd_fix_n, wd_fix_next;

static void wd_fix_collect(const gpsstate_t *g)
{
    static DWORD last_tick;
    if (!g->have_pvt || g->pvt_tick == last_tick) return;
    last_tick = g->pvt_tick;
    if (g->fix != 3 && g->fix != 4) return;
    wd_fix[wd_fix_next].utc = hist_now();
    wd_fix[wd_fix_next].lat = g->lat;
    wd_fix[wd_fix_next].lon = g->lon;
    wd_fix[wd_fix_next].alt = g->alt;
    wd_fix_next = (wd_fix_next + 1) % WD_FIXES;
    if (wd_fix_n < WD_FIXES) wd_fix_n++;
}

static void wd_fixes(web_conn_t *c, int head)
{
    wd_text_t o = { 0 };
    wd_put(&o, "{\"fixes\":[");
    for (int i = 0; i < wd_fix_n && !hide_pos(); i++) {
        int k = (wd_fix_next + WD_FIXES - wd_fix_n + i) % WD_FIXES;
        wd_put(&o, "%s[%lld,%.7f,%.7f,%.3f]", i ? "," : "", wd_fix[k].utc, wd_fix[k].lat, wd_fix[k].lon, wd_fix[k].alt);
    }
    wd_put(&o, "],\"position_hidden\":%s}\n", hide_pos() ? "true" : "false");
    wd_send(c, &o, NULL, head);
}

/* ---- This computer's clock, a leap second, chrony ---- */

static clock_check_t wd_clock;

static struct {
    plat_rwlock_t lock;
    int busy, have;
    ULONGLONG at;
    chrony_state_t s;
} wd_chrony = { .lock = PLAT_RWLOCK_INIT };

PLAT_THREAD_FN(wd_chrony_thread)                       /* chronyc may take seconds */
{
    static chrony_state_t s;                           /* there is one such thread at most */
    (void)arg;
    chrony_read(&s, 1);
    plat_rwlock_write(&wd_chrony.lock);
    wd_chrony.s = s;
    wd_chrony.have = 1;
    wd_chrony.busy = 0;
    wd_chrony.at = plat_tick64_ms();
    plat_rwlock_write_done(&wd_chrony.lock);
    return 0;
}

static void wd_chrony_json(wd_text_t *o)
{
    static chrony_state_t s;
    char t[2400], mini[2] = "";
    plat_rwlock_write(&wd_chrony.lock);
    ULONGLONG age = plat_tick64_ms() - wd_chrony.at;
    int have = wd_chrony.have, start = !wd_chrony.busy && (!have || age >= 5000);
    if (start) wd_chrony.busy = 1;
    if (have) s = wd_chrony.s;
    plat_rwlock_write_done(&wd_chrony.lock);
    if (start) {
        plat_thread_t th;
        if (!plat_thread_start(&th, wd_chrony_thread, NULL)) plat_thread_detach(th);
        else {
            plat_rwlock_write(&wd_chrony.lock);
            wd_chrony.busy = 0;
            plat_rwlock_write_done(&wd_chrony.lock);
        }
    }
    if (!have) { wd_put(o, "null"); return; }
    mini[0] = s.mini;
    chrony_text(&s, t, sizeof t);
    wd_put(o, "{\"age_s\":%llu,\"running\":%d,", (unsigned long long)(age / 1000), s.running);
    wd_str(o, "ref", s.ref);
    wd_put(o, ",\"stratum\":%d,\"leap\":%d,", s.stratum, s.leap);
    wd_num(o, "system_ms", 1, s.system_ms); wd_put(o, ",");
    wd_num(o, "rms_ms", 1, s.rms_ms); wd_put(o, ",");
    wd_num(o, "error_ms", 1, s.error_ms);
    wd_put(o, ",\"sources\":%d,", s.sources);
    wd_str(o, "mini", mini);
    wd_put(o, ",\"mini_reach\":%d,\"mini_noselect\":%d,\"mini_last_s\":%ld,", s.mini_reach, s.mini_noselect, s.mini_last_s);
    wd_num(o, "mini_offset_ms", 1, s.mini_offset_ms);
    wd_put(o, ",\"mini_samples\":%d,", s.mini_samples);
    wd_num(o, "mini_spread_ms", 1, s.mini_spread_ms);
    wd_put(o, ",\"have_clients\":%d,\"clients\":%d,\"client\":[", s.have_clients, s.clients);
    for (int i = 0; i < s.listed; i++) {
        wd_put(o, "%s{", i ? "," : "");
        wd_str(o, "name", s.client[i].name);
        wd_put(o, ",\"requests\":%lu,\"dropped\":%lu,\"last_s\":%ld}", s.client[i].requests, s.client[i].dropped, s.client[i].last_s);
    }
    wd_put(o, "],");
    wd_str(o, "text", t);
    wd_put(o, "}");
}

static void wd_clock_get(web_conn_t *c, int chrony, int head)
{
    wd_text_t o = { 0 };
    double off = 0, spread = 0;
    char leap[200] = "";
    leap_t l;
    int known = clock_check_get(&wd_clock, &off, &spread);
    if (leap_state(&web.g, &l)) {
        char full[200];
        leap_text(&l, full, sizeof full);
        const char *p = strchr(full, ':');             /* "Leap second: one second is ...": the row has that name already */
        p = p ? p + 1 + strspn(p + 1, " ") : full;
        snprintf(leap, sizeof leap, "%c%s", toupper((unsigned char)*p), *p ? p + 1 : "");
    }
    wd_put(&o, "{");
    wd_num(&o, "offset_ms", known, off);
    wd_put(&o, ",");
    wd_num(&o, "spread_ms", known, spread);
    wd_put(&o, ",\"correction_ms\":%ld,", (long)wd_clock.t.delay_ms);
    wd_str(&o, "leap", leap);
    wd_put(&o, ",\"chrony\":");
    if (chrony) wd_chrony_json(&o);
    else wd_put(&o, "null");
    wd_put(&o, "}\n");
    wd_send(c, &o, NULL, head);
}

/* ---- Events and diagnostics ---- */

static void wd_events_csv(web_conn_t *c, int head)
{
    event_t *e = NULL;
    wd_text_t o = { 0 };
    int n = events_read(&e, 0, 0, svc_system);
    if (n < 0) { web_say(c, 500, "", n == -2 ? "The event log cannot be read. May this user read its folder?" : "Not enough memory for the event log."); return; }
    wd_put(&o, "%s", EVENTS_HEAD);
    for (int i = 0; i < n; i++) {
        char line[EVENT_CSV_MAX];
        event_csv(line, sizeof line, &e[i]);
        wd_put(&o, "%s", line);
    }
    free(e);
    wd_send(c, &o, "lbe-mini-gpsdo-control-events.csv", head);
}

static void wd_event_list(web_conn_t *c, const char *query, int head)
{
    char t[16];
    int n = 500, r = wd_query(query, "n", t, sizeof t), size;
    if (r && (r < 0 || int_arg(t, 1, 500, &n))) { web_say(c, 400, "", "n is 1 to 500."); return; }
    char *o = malloc((size_t)(size = n * 1400 + 4096));        /* every character of a text can take six */
    if (!o) { web_say(c, 500, "", "Not enough memory."); return; }
    web_events(o, size, n);
    web_reply(c, 200, "application/json", "", o, head);
    free(o);
}

/* What "Copy diagnostics" of the apps gives, with the service's own lines. */
static void wd_diagnostics(web_conn_t *c, int head)
{
    static char t[8192];
    alert_opts_t al;
    wd_text_t o = { 0 };
    svc_al_get(&al);
    int k = diag_system(t, sizeof t), n = sizeof t;
#define D(...) do { if (k < n) k += snprintf(t + k, (size_t)(n - k), __VA_ARGS__); } while (0)
    k += diag_state(&web.st, t + k, (size_t)(n - k));
    D("Servers:");
    for (int i = 0; i < SVC_PARTS; i++) D("%s %s %s", i ? "," : "", svc_parts[i].what, FLAG_GET(&svc_parts[i].on) > 0 ? "on" : "off");
    D("\nAlert actions: Event Log %s, command %s, webhook %s\n", al.act.event_log ? "on" : "off", al.act.command[0] ? "set" : "none",
      al.act.webhook[0] ? "set" : "none");
    if (!FLAG_GET(&svc_hist.on)) D("History: off\n");
    else {
        plat_rwlock_read(&svc_hist.lock);
        unsigned any = g_ring[0].n ? 1u : 0u;
        plat_rwlock_read_done(&svc_hist.lock);
        D("History: %u samples a second, kept %s\n", any, FLAG_GET(&svc_hist.writer) == 2 ? "on this computer" : "for this run only");
    }
    plat_rwlock_read(&web_last.lock);
    D("Recent alerts:%s\n", web_last.n ? "" : " none");
    for (int i = 0; i < web_last.n; i++) D("  %s\n", web_last.a[i].line);
    plat_rwlock_read_done(&web_last.lock);
#undef D
    wd_put(&o, "{");
    wd_str(&o, "text", t);
    wd_put(&o, "}\n");
    wd_send(c, &o, NULL, head);
}

/* ---- For -web.c ---- */

static int webdata_request(web_conn_t *c, const char *what, const char *query, const char *body, int head)
{
    char t[24];
    int secs, r;
    if (body) {
        if (!strcmp(what, "skymap-clear")) wd_skymap_clear(c);
        else if (!strcmp(what, "fixes-clear")) { wd_fix_n = wd_fix_next = 0; web_say(c, 200, "", "The points are cleared."); }
        else if (!strcmp(what, "history-clear")) {
            if (json_field(body, "sure", t, sizeof t) && !strcmp(t, "true")) wd_history_clear(c);
            else web_say(c, 400, "", "This cannot be undone. Give sure: true");
        } else return 0;
        return 1;
    }
    if (!strcmp(what, "stability")) { if (wd_span(c, query, &secs)) wd_stability(c, (unsigned)secs, head); }
    else if (!strcmp(what, "history.csv")) {
        r = wd_query(query, "position", t, sizeof t);
        if (r && (r < 0 || (strcmp(t, "0") && strcmp(t, "1")))) web_say(c, 400, "", "position is 0 or 1.");
        else if (wd_span(c, query, &secs)) wd_history_csv(c, (unsigned)secs, r && *t == '1', head);
    } else if (!strcmp(what, "clock")) {
        r = wd_query(query, "chrony", t, sizeof t);
        if (r && (r < 0 || (strcmp(t, "0") && strcmp(t, "1")))) web_say(c, 400, "", "chrony is 0 or 1.");
        else wd_clock_get(c, r && *t == '1', head);
    } else if (!strcmp(what, "skymap")) wd_skymap(c, head);
    else if (!strcmp(what, "fixes")) wd_fixes(c, head);
    else if (!strcmp(what, "events.csv")) wd_events_csv(c, head);
    else if (!strcmp(what, "eventlist")) wd_event_list(c, query, head);
    else if (!strcmp(what, "diagnostics")) wd_diagnostics(c, head);
    else return 0;
    return 1;
}

/* This computer's clock minus GPS time, for "live". 1 = known. */
/* Another device comes: none of this is about it. No part runs. */
static void webdata_forget(void)
{
    plat_rwlock_write(&wsky.lock);
    wsky_reset();
    wsky.forget = 0;
    wsky.file = WSKY_UNREAD;
    wsky.dir[0] = 0;
    plat_rwlock_write_done(&wsky.lock);
    wd_fix_n = wd_fix_next = 0;
    memset(&wd_clock, 0, sizeof wd_clock);
    web_alerts_forget();
}

static int webdata_offset(double *ms) { return clock_check_get(&wd_clock, ms, NULL); }

/* After every report, also while nobody looks and while the web app is closed: then with the messages the history has on. */
static void webdata_feed(dev_t_ *d, const gpsstate_t *g, int flags)
{
    (void)flags;
    if (!g_ses->rate[LEAP_MSG] != !web.up) ubx_enable(d, LEAP_MSG, web.up ? LEAP_RATE : 0);    /* off at the end of the part: ses_tidy() */
    if (!wd_clock.t.up) clock_check_start(&wd_clock, g_clock_delay_ms);
    wd_clock.t.delay_ms = g_clock_delay_ms;
    clock_check_feed(&wd_clock, g);
    wsky_collect(g);
    wd_fix_collect(g);
}
