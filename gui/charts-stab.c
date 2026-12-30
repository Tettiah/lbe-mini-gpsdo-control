/*
 * charts-stab.c - the history's CSV export, the report figures and the Stability page's painters
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../license.txt)
 *
 * Shared chart code, #included (not compiled on its own) by both front ends at the same place in their
 * code: lbe-mini-gpsdo-control.c (Windows, GDI) and gtk/lbe-mini-gpsdo-control-gtk.c (GTK 4, cairo).
 * Moved here unchanged from lbe-mini-gpsdo-control.c in phase 8: export_csv(), report_stats() and
 * report_lines() (the PDF report's figures, the status server's last 24 hours), and draw_stab() with its
 * table, Allan deviation and drift histogram. It draws only through draw.h and uses the front end's S(),
 * TC(), D_TEXT, g_dark/g_blue/g_black and the history of charts-history.c.
 */
static void iso_utc(char *t, size_t n, unsigned utc)
{
    time_t at = (time_t)utc;
    const struct tm *g = gmtime(&at);
    if (!g) { t[0] = 0; return; }
    snprintf(t, n, "%04d-%02d-%02dT%02d:%02d:%02dZ", g->tm_year + 1900, g->tm_mon + 1, g->tm_mday, g->tm_hour, g->tm_min, g->tm_sec);
}

static void csv_num(FILE *f, int ok, double v, int decimals)
{
    if (ok) fprintf(f, ",%.*f", decimals, v);
    else fputc(',', f);
}

/* Writes the finest copy of the history that covers the range, one row per sample. 0 = success. */
static int export_csv(const char *path, int with_pos, unsigned secs, int *rows)
{
    FILE *f = fopen(path, "w");
    if (!f) return 1;
    int t = tier_for(secs);
    unsigned step = tier_def[t].step;
    long long start = hist_utc() + g_hist_shift - secs;
    fprintf(f, "utc,resolution_s,gps_lost_s,pll_unlocked_s,holdover_s,best_cno_dbhz,avg_used_cno_dbhz,sats_seen,sats_used,"
               "cno_gps,cno_glonass,cno_galileo,cno_beidou,cno_sbas,cno_qzss,cno_other,clock_drift_ns_s%s\n",
            with_pos ? ",latitude,longitude,altitude_m" : "");
    int count = 0, dec = step == 1 ? 0 : 1;
    sample_t cur;                                   /* the bucket still being averaged is the last row */
    int have_cur = t > 0 && g_acc[t].n;
    if (have_cur) acc_finish(&g_acc[t], step, &cur);
    unsigned total = g_ring[t].a ? g_ring[t].n : 0;
    for (unsigned i = 0; i < total + (unsigned)have_cur; i++) {
        const sample_t *s = i < total ? ring_at(t, i) : &cur;
        if ((long long)s->utc < start) continue;
        char when[48];
        iso_utc(when, sizeof when, s->utc);
        fprintf(f, "%s,%u,%u,%u,%u", when, step, s->gps_lost_s, s->pll_unlocked_s, s->holdover_s);
        csv_num(f, s->best >= 0, s->best, dec);
        csv_num(f, s->avg >= 0, s->avg, dec);
        csv_num(f, s->seen >= 0, s->seen, dec);
        csv_num(f, s->used >= 0, s->used, dec);
        for (int k = 0; k < 7; k++) csv_num(f, s->sys_cno[k] > 0, s->sys_cno[k], dec);
        csv_num(f, s->have_drift, s->drift, dec);
        if (with_pos) {
            csv_num(f, s->have_pos, s->lat, 7);
            csv_num(f, s->have_pos, s->lon, 7);
            csv_num(f, s->have_pos, s->alt, 1);
        }
        fputc('\n', f);
        count++;
    }
    int bad = ferror(f) != 0;
    if (fclose(f)) bad = 1;
    if (rows) *rows = count;
    return bad;
}

/* The figures at the top of the PDF report. */
typedef struct {
    unsigned observed, gps_s, pll_s, hold_s, gps_events, pll_events, step;
    unsigned longest;                 /* longest GPS loss, seconds (to the step of the averages) */
    int rows;
    acc_t acc;
    float bmin, bmax, smin, smax, umin, umax, dmin, dmax;
} report_t;

static void report_stats(report_t *r, unsigned secs)
{
    memset(r, 0, sizeof *r);
    int t = tier_for(secs), gps_on = -1, pll_on = -1;      /* the state before: -1 not known */
    unsigned run = 0;
    const sample_t *prev = NULL;
    r->step = tier_def[t].step;
    long long start = hist_utc() + g_hist_shift - secs;
    r->bmin = r->smin = r->umin = r->dmin = 1e9f;
    r->bmax = r->smax = r->umax = r->dmax = -1e9f;
    /* The bucket still being averaged counts too, or 7 days and longer would leave out up to the
       last hour and show less than 24 hours. */
    sample_t cur;
    int have_cur = t > 0 && g_acc[t].n;
    if (have_cur) acc_finish(&g_acc[t], r->step, &cur);
    unsigned total = g_ring[t].a ? g_ring[t].n : 0;
    for (unsigned i = 0; i < total + (unsigned)have_cur; i++) {
        const sample_t *s = i < total ? ring_at(t, i) : &cur;
        unsigned close_by = r->step > 1 ? r->step : 3;  /* the next sample, or a gap */
        /* As in the CLI report, only a loss after signal (or lock) counts, though the time without it
           does: starting without it, after connecting, is acquiring. Samples say so themselves; for
           older ones, after a gap (the app closed, the device unplugged) the state before is not known.
           One-second samples can skip a second. */
        if (prev && (long long)s->utc > (long long)prev->utc + close_by) gps_on = pll_on = -1;
        if (s->startup & 1) gps_on = -1;
        if (s->startup & 2) pll_on = -1;
        if ((long long)s->utc < start) {           /* before the period: only its state matters */
            gps_on = s->gps_lost_s != 0; pll_on = s->pll_unlocked_s != 0; prev = s;
            continue;
        }
        r->rows++;
        acc_add(&r->acc, s);
        r->observed += s->n ? s->n : 1;
        r->gps_s += s->gps_lost_s; r->pll_s += s->pll_unlocked_s; r->hold_s += s->holdover_s;
        /* bit 2 (3 for the PLL): a real loss in the bucket. It is new if the state before is not known
           or the loss before was start-up only. After a real loss it is the same one going on only if
           the bucket just before ended with it; else signal came back in between, and two losses in
           neighbouring buckets are two. Older history does not say how a bucket ended: a loss there
           is taken to go on, as before, and its length only from a bucket lost to its end. */
        int next = prev && (long long)s->utc <= (long long)prev->utc + close_by, edges = next && (prev->edge & s->edge & EDGE_KNOWN);
        int gps_full = next && prev->gps_lost_s >= (prev->n ? prev->n : 1u);
        int gps_cont = edges ? (prev->edge & EDGE_GPS_LAST) && (s->edge & EDGE_GPS_FIRST) : 1;
        int pll_cont = edges ? (prev->edge & EDGE_PLL_LAST) && (s->edge & EDGE_PLL_FIRST) : 1;
        int gps_new = !gps_on || ((s->startup & 4) && (gps_on < 0 || !(prev->startup & 4) || !gps_cont));
        int pll_new = !pll_on || ((s->startup & 8) && (pll_on < 0 || !(prev->startup & 8) || !pll_cont));
        /* Newer samples count their losses themselves, also two in one bucket; one that the
           sample before ended with goes on. */
        if (s->edge & EDGE_KNOWN) r->gps_events += s->gps_losses - (edges && gps_cont && s->gps_losses);
        else if (s->gps_lost_s && gps_new) r->gps_events++;
        if (!s->gps_lost_s) run = 0;
        else if (gps_new) run = s->gps_lost_s;     /* a loss after signal */
        else if (run)                              /* it carries on only from the bucket just before, ending lost */
            run = (edges ? gps_cont : gps_full) ? run + s->gps_lost_s : s->gps_lost_s;
                                                   /* else lost since the start: acquiring */
        if (run > r->longest) r->longest = run;
        prev = s;
        if (s->edge & EDGE_KNOWN) r->pll_events += s->pll_losses - (edges && pll_cont && s->pll_losses);
        else if (s->pll_unlocked_s && pll_new) r->pll_events++;
        gps_on = s->gps_lost_s != 0;
        pll_on = s->pll_unlocked_s != 0;
#define MINMAX(v, lo, hi, ok) if (ok) { if ((v) < r->lo) r->lo = (v); if ((v) > r->hi) r->hi = (v); }
        MINMAX(s->best, bmin, bmax, s->best >= 0)
        MINMAX(s->seen, smin, smax, s->seen >= 0)
        MINMAX(s->used, umin, umax, s->used >= 0)
        MINMAX(s->drift, dmin, dmax, s->have_drift)
#undef MINMAX
    }
}

static void fmt_dur(char *t, size_t n, unsigned s)
{
    if (s < 120) snprintf(t, n, "%u s", s);
    else if (s < 7200) snprintf(t, n, "%u min", (s + 30) / 60);
    else if (s < 2 * 86400) snprintf(t, n, "%.1f h", s / 3600.0);
    else snprintf(t, n, "%.1f days", s / 86400.0);
}

/* The summary lines of the PDF. Returns how many. */
static int report_lines(const report_t *r, unsigned secs, char out[][220])
{
    char a[48], b[48], c[48], d[48], e[48], stp[48];
    int n = 0;
    fmt_dur(stp, sizeof stp, r->step);
    long long end = hist_utc() + g_hist_shift, start = end - secs;
    time_t t0 = (time_t)start, t1 = (time_t)end;
    char p0[40], p1[40];
    strftime(p0, sizeof p0, "%d %b %Y %H:%M", gmtime(&t0));
    strftime(p1, sizeof p1, "%d %b %Y %H:%M", gmtime(&t1));
    snprintf(out[n++], 220, "Period: %s to %s UTC (last %s)", p0, p1, ranges[g_range].name);
    fmt_dur(a, sizeof a, r->step);
    fmt_dur(b, sizeof b, r->observed);
    snprintf(out[n++], 220, "Data: %s averages, %d of them; %s recorded, %.1f %% of the period", a, r->rows, b,
             100.0 * r->observed / secs > 100 ? 100.0 : 100.0 * r->observed / secs);
    if (!r->rows) return n;
    fmt_dur(a, sizeof a, r->gps_s); fmt_dur(b, sizeof b, r->pll_s); fmt_dur(c, sizeof c, r->hold_s);
    snprintf(out[n++], 220, "GPS signal lost: %u time%s, %s in all. PLL unlocked: %u time%s, %s. Holdover: %s.",
             r->gps_events, r->gps_events == 1 ? "" : "s", a, r->pll_events, r->pll_events == 1 ? "" : "s", b, c);
    const acc_t *q = &r->acc;
    if (q->wb > 0) snprintf(out[n++], 220, "Best signal: mean %.1f dBHz (%s averages ranged %.1f to %.1f). Average signal in use: mean %.1f dBHz.",
                            q->best / q->wb, stp, r->bmin, r->bmax, q->wa > 0 ? q->avg / q->wa : 0.0);
    if (q->ws > 0) snprintf(out[n++], 220, "Satellites seen: mean %.1f (averages %.1f to %.1f). Used in the fix: mean %.1f (%.1f to %.1f).",
                            q->seen / q->ws, r->smin, r->smax, q->wu > 0 ? q->used / q->wu : 0.0, r->umin, r->umax);
    if (q->wd > 0) {
#define NO_MINUS_0(v) (fabs(v) < 0.5 ? 0.0 : (double)(v))              /* "-0" for a value just under 0 */
        snprintf(d, sizeof d, "%.0f", NO_MINUS_0(q->drift / q->wd));
        snprintf(e, sizeof e, "%.0f to %.0f", NO_MINUS_0(r->dmin), NO_MINUS_0(r->dmax));
#undef NO_MINUS_0
        snprintf(out[n++], 220, "Receiver clock drift: mean %s ns/s (averages %s ns/s).", d, e);
    }
    return n;
}

/* ---- Stability: reliability over five periods, Allan deviation and a drift histogram ---- */

static const struct { const char *name; unsigned secs; } stab_periods[] = {
    { "24 hours", 86400 }, { "7 days", 604800 }, { "30 days", 2592000 }, { "1 year", 31536000 }, { "5 years", 157680000 } };

/* Fractional frequency of each slot of the range, NAN where there is no drift value. Caller frees. */
static double *stab_series(unsigned secs, int *count, double *tau0)
{
    int t = tier_for(secs);
    unsigned step = tier_def[t].step;
    long long end = hist_utc() + g_hist_shift, start = end - secs;
    int n = (int)(secs / step) + 1;
    double *y = malloc(n * sizeof *y);
    if (!y) return NULL;
    for (int i = 0; i < n; i++) y[i] = NAN;
    sample_t cur;                                                 /* and the bucket still being averaged */
    int have_cur = t > 0 && g_acc[t].n;
    if (have_cur) acc_finish(&g_acc[t], step, &cur);
    unsigned total = g_ring[t].a ? g_ring[t].n : 0;
    for (unsigned i = 0; i < total + (unsigned)have_cur; i++) {
        const sample_t *s = i < total ? ring_at(t, i) : &cur;
        if ((long long)s->utc < start || !s->have_drift) continue;
        long long at = ((long long)s->utc - start) / step;
        if (at >= 0 && at < n) y[at] = s->drift * 1e-9;           /* ns/s -> parts per 1 */
    }
    *count = n;
    *tau0 = step;
    return y;
}

static void stab_table(gfx_t *cv, gfx_rect_t rc, int top)
{
    const gfx_color_t text = TC(GFX_RGB(40, 40, 40), D_TEXT), grey = TC(GFX_RGB(110, 110, 110), GFX_RGB(165, 165, 165)),
                   rule = TC(GFX_RGB(228, 228, 228), GFX_RGB(68, 68, 68));
    static const char *const head[] = { "Period", "Recorded", "GPS signal", "Losses", "Longest loss", "Holdover",
                                        "PLL locked", "Unlocks", "Largest drift" };
    static const int at[] = { 0, 86, 180, 268, 334, 430, 520, 608, 676 };       /* columns, of 780 */
    int w = rc.right - rc.left - S(16), x0 = rc.left + S(8), rowh = S(19);
    if (w > S(900)) w = S(900);
#define CX(i) (x0 + at[i] * w / 780)
    gfx_font(cv, GFX_FONT_SMALL);
    for (int i = 0; i < 9; i++) label(cv, CX(i), top, i < 8 ? CX(i + 1) : x0 + w, head[i], GFX_LEFT, grey);
    fill(cv, x0, top + rowh - S(2), x0 + w, top + rowh - S(1), rule);
    for (int p = 0; p < 5; p++) {
        report_t r;
        report_stats(&r, stab_periods[p].secs);
        int y = top + (p + 1) * rowh;
        char c[9][48];
        snprintf(c[0], 48, "%s", stab_periods[p].name);
        if (!r.rows) {
            label(cv, CX(0), y, CX(1), c[0], GFX_LEFT, text);
            label(cv, CX(1), y, x0 + w, "no history", GFX_LEFT, grey);
            continue;
        }
        fmt_dur(c[1], 48, r.observed);
        unsigned seen = r.observed ? r.observed : 1;
        snprintf(c[2], 48, "%.2f %%", 100.0 * (seen - (r.gps_s > seen ? seen : r.gps_s)) / seen);
        snprintf(c[3], 48, "%u", r.gps_events);
        if (r.longest) fmt_dur(c[4], 48, r.longest); else snprintf(c[4], 48, "none");
        if (r.hold_s) fmt_dur(c[5], 48, r.hold_s); else snprintf(c[5], 48, "none");
        snprintf(c[6], 48, "%.2f %%", 100.0 * (seen - (r.pll_s > seen ? seen : r.pll_s)) / seen);
        snprintf(c[7], 48, "%u", r.pll_events);
        if (r.acc.wd > 0) snprintf(c[8], 48, "%.0f ns/s", fabs(r.dmax) > fabs(r.dmin) ? fabs(r.dmax) : fabs(r.dmin));
        else snprintf(c[8], 48, "-");
        for (int i = 0; i < 9; i++) label(cv, CX(i), y, i < 8 ? CX(i + 1) : x0 + w, c[i], GFX_LEFT, text);
    }
#undef CX
}

static void tau_text(char *t, size_t n, double tau)
{
    if (tau < 60) snprintf(t, n, "%.0f s", tau);
    else if (tau < 3600) snprintf(t, n, "%.0f min", tau / 60);
    else if (tau < 86400) snprintf(t, n, "%.0f h", tau / 3600);
    else snprintf(t, n, "%.0f d", tau / 86400);
}

static void stab_allan(gfx_t *cv, gfx_rect_t rc)
{
    const gfx_color_t text = TC(GFX_RGB(40, 40, 40), D_TEXT), grey = TC(GFX_RGB(117, 117, 117), GFX_RGB(160, 160, 160)),
                   rule = TC(GFX_RGB(230, 230, 230), GFX_RGB(66, 66, 66)), blue = TC(GFX_RGB(40, 110, 200), GFX_RGB(90, 165, 245));
    char t[96];
    gfx_font(cv, GFX_FONT_BOLD);
    gfx_text_color(cv, text);
    snprintf(t, sizeof t, "Allan deviation, last %s", ranges[g_range].name);
    gfx_text(cv, rc.left + S(8), rc.top + S(6), t, (int)strlen(t));
    int title = 0;
    gfx_text_size(cv, t, (int)strlen(t), &title, NULL);
    gfx_font(cv, GFX_FONT_SMALL);
    int L = rc.left + S(52), R = rc.right - S(14), T = rc.top + S(32), B = rc.bottom - S(34);
    int n = 0;
    double tau0 = 1, tau[40], adev[40];
    int used[40], k = 0;
    double *y = stab_series(ranges[g_range].secs, &n, &tau0);
    if (y) k = allan(y, n, tau0, tau, adev, used, 40);
    free(y);
    if (k < 2 || B - T < S(40)) {
        label(cv, L, (T + B) / 2 - S(7), R, "Not enough drift values in a row yet", GFX_CENTER, grey);
        return;
    }
    double lo = 1e9, hi = -1e9;
    for (int i = 0; i < k; i++) {
        double v = log10(adev[i] > 1e-15 ? adev[i] : 1e-15);
        if (v < lo) lo = v;
        if (v > hi) hi = v;
    }
    lo = floor(lo); hi = ceil(hi);
    if (hi - lo < 1) hi = lo + 1;
    double xl = log10(tau[0]), xh = log10(tau[k - 1]);
    if (xh - xl < 1e-9) xh = xl + 1;
#define AX(v) (L + (int)lround((log10(v) - xl) / (xh - xl) * (R - L)))
#define AY(v) (B - (int)lround((log10((v) > 1e-15 ? (v) : 1e-15) - lo) / (hi - lo) * (B - T)))
    for (int e = (int)lo; e <= (int)hi; e++) {
        int yy = B - (int)lround((e - lo) / (hi - lo) * (B - T));
        fill(cv, L, yy, R, yy + 1, rule);
        snprintf(t, sizeof t, "1e%d", e);
        label(cv, rc.left, yy - S(7), L - S(5), t, GFX_RIGHT, grey);
    }
    int lastx = -1000;
    for (int i = 0; i < k; i++) {
        int x = AX(tau[i]);
        if (x - lastx < S(44) && i != k - 1) continue;
        if (i == k - 1 && x - lastx < S(44)) continue;
        tau_text(t, sizeof t, tau[i]);
        label(cv, x - S(30), B + S(4), x + S(30), t, GFX_CENTER, grey);
        lastx = x;
    }
    label(cv, L, B + S(18), R, "averaging time (tau)", GFX_CENTER, grey);
    for (int i = 1; i < k; i++) draw_line(cv, AX(tau[i - 1]), AY(adev[i - 1]), AX(tau[i]), AY(adev[i]), blue);
    for (int i = 0; i < k; i++) pos_dot(cv, AX(tau[i]), AY(adev[i]), S(3), blue);
    if (adev[0] < 1e-15) snprintf(t, sizeof t, "below 1e-15 at ");
    else snprintf(t, sizeof t, "%.1e at ", adev[0]);
    tau_text(t + strlen(t), sizeof t - strlen(t), tau[0]);
    label(cv, rc.left + S(8) + title + S(12), rc.top + S(8), R, t, GFX_LEFT, grey);
#undef AX
#undef AY
}

static void stab_hist(gfx_t *cv, gfx_rect_t rc)
{
    const gfx_color_t text = TC(GFX_RGB(40, 40, 40), D_TEXT), grey = TC(GFX_RGB(117, 117, 117), GFX_RGB(160, 160, 160)),
                   rule = TC(GFX_RGB(230, 230, 230), GFX_RGB(66, 66, 66)), blue = TC(GFX_RGB(40, 110, 200), GFX_RGB(90, 165, 245));
    char t[96];
    gfx_font(cv, GFX_FONT_BOLD);
    gfx_text_color(cv, text);
    snprintf(t, sizeof t, "Receiver clock drift, last %s", ranges[g_range].name);
    gfx_text(cv, rc.left + S(8), rc.top + S(6), t, (int)strlen(t));
    int title = 0;
    gfx_text_size(cv, t, (int)strlen(t), &title, NULL);
    gfx_font(cv, GFX_FONT_SMALL);
    int L = rc.left + S(46), R = rc.right - S(14), T = rc.top + S(32), B = rc.bottom - S(34);
    unsigned secs = ranges[g_range].secs;
    int tr = tier_for(secs);
    long long start = hist_utc() + g_hist_shift - secs;
    double lo = 1e30, hi = -1e30, sum = 0, wsum = 0;
    for (unsigned i = 0; g_ring[tr].a && i < g_ring[tr].n; i++) {
        const sample_t *s = ring_at(tr, i);
        if ((long long)s->utc < start || !s->have_drift) continue;
        if (s->drift < lo) lo = s->drift;
        if (s->drift > hi) hi = s->drift;
        double w = s->n ? s->n : 1;
        sum += w * s->drift; wsum += w;
    }
    if (wsum <= 0 || B - T < S(40)) {
        label(cv, L, (T + B) / 2 - S(7), R, "No drift values yet", GFX_CENTER, grey);
        return;
    }
    /* about 24 bins on a round step */
    double span = hi - lo, step = 1;
    static const double nice[] = { 0.1, 0.2, 0.5, 1, 2, 5, 10, 20, 50, 100, 200, 500, 1000, 2000, 5000 };
    for (int i = 0; i < 15; i++) { step = nice[i]; if (span / nice[i] <= 24) break; }
    double b0 = floor(lo / step) * step;
    int nb = (int)floor((hi - b0) / step) + 1;
    if (nb < 1) nb = 1;
    if (nb > 64) nb = 64;
    double cnt[64] = { 0 }, top = 0;
    for (unsigned i = 0; g_ring[tr].a && i < g_ring[tr].n; i++) {
        const sample_t *s = ring_at(tr, i);
        if ((long long)s->utc < start || !s->have_drift) continue;
        int b = (int)floor((s->drift - b0) / step);
        if (b < 0) b = 0;
        if (b >= nb) b = nb - 1;
        cnt[b] += s->n ? s->n : 1;
    }
    for (int b = 0; b < nb; b++) if (cnt[b] > top) top = cnt[b];
    for (int q = 0; q <= 4; q++) {
        int yy = B - q * (B - T) / 4;
        fill(cv, L, yy, R, yy + 1, rule);
        snprintf(t, sizeof t, "%.0f%%", 100.0 * top / wsum * q / 4);
        label(cv, rc.left, yy - S(7), L - S(5), t, GFX_RIGHT, grey);
    }
    int bw = (R - L) / nb, gap = bw > S(6) ? S(2) : bw > S(2) ? 1 : 0;
    for (int b = 0; b < nb; b++) {
        int x = L + b * (R - L) / nb, h = (int)lround(cnt[b] / top * (B - T));
        if (h > 0) fill(cv, x + gap / 2, B - h, x + bw - (gap + 1) / 2, B, blue);
    }
    int lastx = -1000;
    for (int b = 0; b <= nb; b++) {
        int x = L + b * (R - L) / nb;
        if (x - lastx < S(46)) continue;
        snprintf(t, sizeof t, step < 1 ? "%.1f" : "%.0f", b0 + b * step);
        label(cv, x - S(30), B + S(4), x + S(30), t, GFX_CENTER, grey);
        lastx = x;
    }
    label(cv, L, B + S(18), R, "ns/s (share of the time in each band)", GFX_CENTER, grey);
    snprintf(t, sizeof t, "mean %.1f ns/s, from %.0f to %.0f", sum / wsum, lo, hi);
    label(cv, rc.left + S(8) + title + S(12), rc.top + S(8), R, t, GFX_LEFT, grey);
}

/* The Stability view: the table across the top, then the two charts side by side, or stacked when narrow. */
static void draw_stab(gfx_t *cv, gfx_rect_t rc)
{
    const gfx_color_t text = TC(GFX_RGB(40, 40, 40), D_TEXT), grey = TC(GFX_RGB(110, 110, 110), GFX_RGB(165, 165, 165));
    gfx_font(cv, GFX_FONT_BOLD);
    gfx_text_color(cv, text);
    const char *t = "Reliability";
    gfx_text(cv, rc.left + S(8), rc.top + S(6), t, (int)strlen(t));
    stab_table(cv, rc, rc.top + S(28));
    int y = rc.top + S(28) + 6 * S(19) + S(6);
    gfx_font(cv, GFX_FONT_SMALL);
    label(cv, rc.left + S(8), y, rc.right - S(8), "Drift and stability are the receiver's own oscillator measured "
          "against GPS, not the output signal.", GFX_LEFT, grey);
    label(cv, rc.left + S(8), y + S(15), rc.right - S(8), "Short averaging times mostly show measurement noise.", GFX_LEFT, grey);
    y += S(38);
    gfx_rect_t a = rc, h = rc;
    a.top = h.top = y;
    if (rc.right - rc.left >= S(760)) {
        a.right = rc.left + (rc.right - rc.left) / 2 - S(4);
        h.left = a.right + S(8);
    } else {
        a.bottom = y + (rc.bottom - y) / 2 - S(4);
        h.top = a.bottom + S(8);
    }
    stab_allan(cv, a);
    stab_hist(cv, h);
}
