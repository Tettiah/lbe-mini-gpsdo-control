/*
 * charts-history-draw.c - the History graph and the line, band and label helpers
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
static void draw_line(gfx_t *cv, int x0, int y0, int x1, int y1, gfx_color_t c)
{
    gfx_pen(cv, GFX_SOLID, S(2), c);
    gfx_move_to(cv, x0, y0);
    gfx_line_to(cv, x1, y1);
}

/* A chart line of many segments, drawn as few polylines with one pen: a pen and a call per
   segment cost a lot of CPU with thousands of samples redrawn every second. */
typedef struct { gfx_t *cv; gfx_color_t c; int n; gfx_point_t p[VIEW_MAX + 16]; } trace_t;   /* room for a whole view */

static void trace_flush(trace_t *t)
{
    if (t->n > 1) {
        gfx_pen(t->cv, GFX_SOLID, S(2), t->c);
        gfx_polyline(t->cv, t->p, t->n);
    }
    t->n = 0;
}

/* One segment: it carries on the line when it starts where the last one ended. */
static void trace_seg(trace_t *t, int x0, int y0, int x1, int y1)
{
    if (t->n && (t->p[t->n - 1].x != x0 || t->p[t->n - 1].y != y0)) trace_flush(t);
    if (t->n == (int)(sizeof t->p / sizeof t->p[0])) {          /* full: go on from its last point */
        gfx_point_t last = t->p[t->n - 1];
        trace_flush(t);
        t->p[t->n++] = last;
    }
    if (!t->n) { t->p[0].x = x0; t->p[0].y = y0; t->n = 1; }
    t->p[t->n].x = x1; t->p[t->n].y = y1; t->n++;
}

static void fill(gfx_t *cv, int l, int t, int r, int b, gfx_color_t c)
{
    gfx_fill_rect(cv, l, t, r, b, c);
}

/* A strip of coloured spans, such as the GPS and PLL bars, filled once per run of one colour. */
typedef struct { gfx_t *cv; int top, bottom, x0, x1; gfx_color_t c; } band_t;

static void band_flush(band_t *b)
{
    if (b->x1 > b->x0) fill(b->cv, b->x0, b->top, b->x1, b->bottom, b->c);
    b->x0 = b->x1 = 0;
}

static void band_add(band_t *b, int x0, int x1, gfx_color_t c)
{
    if (b->x1 > b->x0 && (c != b->c || x0 > b->x1)) band_flush(b);
    if (b->x1 <= b->x0) { b->x0 = x0; b->c = c; }
    if (x1 > b->x1) b->x1 = x1;
}

static void label(gfx_t *cv, int l, int t, int r, const char *s, unsigned align, gfx_color_t c)
{
    gfx_rect_t rc = { l, t, r, t + S(14) };
    gfx_text_color(cv, c);
    gfx_text_box(cv, rc, s, align | GFX_VCENTER | GFX_SINGLE | GFX_NOCLIP);
}

/* GPS and PLL bars, C/N0 lines and receiver clock drift against time. */
static void draw_history(gfx_t *cv, gfx_rect_t rc)
{
    const gfx_color_t good = TC(GFX_RGB(46, 160, 67), GFX_RGB(63, 185, 80)), bad = TC(GFX_RGB(205, 50, 60), GFX_RGB(235, 85, 95)),
                   blue = TC(GFX_RGB(40, 110, 200), GFX_RGB(90, 165, 245)), amber = TC(GFX_RGB(200, 120, 20), GFX_RGB(232, 150, 45)),
                   grey = TC(GFX_RGB(117, 117, 117), GFX_RGB(160, 160, 160)), rule = TC(GFX_RGB(230, 230, 230), GFX_RGB(66, 66, 66)),
                   back = TC(GFX_RGB(255, 255, 255), GFX_RGB(40, 40, 40));
    const hview_t *v = hv();
    int left = S(44), right = rc.right - S(10);
    double span = v->span;

    char t[96];
    snprintf(t, sizeof t, "History, last %s", ranges[g_range].name);
    gfx_font(cv, GFX_FONT_BOLD);
    gfx_text_color(cv, TC(GFX_RGB(40, 40, 40), D_TEXT));
    gfx_text(cv, S(8), S(6), t, (int)strlen(t));
    gfx_font(cv, GFX_FONT_SMALL);
    int lr = rc.right - g_inset;
    label(cv, lr - S(250), S(7), lr - S(180), "best C/N0", GFX_RIGHT, gfx_readable(good, back));
    label(cv, lr - S(170), S(7), lr - S(80), "average used", GFX_RIGHT, gfx_readable(blue, back));
    label(cv, lr - S(70), S(7), lr - S(10), "drift ns/s", GFX_RIGHT, gfx_readable(amber, back));

    int gps_y = S(28), pll_y = S(39);
    label(cv, 0, gps_y - S(3), left - S(6), "GPS", GFX_RIGHT, grey);
    label(cv, 0, pll_y - S(2), left - S(6), "PLL", GFX_RIGHT, grey);

    int top1 = S(58), bottom = rc.bottom - S(18), mid = top1 + (bottom - top1) / 2;
    int b1 = mid - S(6), top2 = mid + S(8);
    int zero = (top2 + bottom) / 2, half = (bottom - top2) / 2;
    long dmax = 10;
    for (int i = 0; i < v->n; i++) {
        const sample_t *s = &v->s[i];
        if (s->have_drift && labs(lroundf(s->drift)) > dmax) dmax = labs(lroundf(s->drift));
    }
    for (int val = 0; val <= 50; val += 25) {                 /* C/N0 scale */
        int y = b1 - val * (b1 - top1) / 50;
        fill(cv, left, y, right, y + 1, rule);
        snprintf(t, sizeof t, "%d", val);
        label(cv, 0, y - S(7), left - S(6), t, GFX_RIGHT, grey);
    }
    for (int k = -1; k <= 1; k++) {                           /* drift scale, zero in the middle */
        int y = zero - k * half;
        fill(cv, left, y, right, y + 1, rule);
        snprintf(t, sizeof t, "%ld", k * dmax);
        label(cv, 0, y - S(7), left - S(6), t, GFX_RIGHT, gfx_readable(amber, back));
    }
    time_axis(cv, left, right, bottom, span, grey);

    if (!v->n) {
        label(cv, left, mid - S(7), right, "No history yet", GFX_CENTER, grey);
        return;
    }
    const sample_t *prev = NULL;
    int px = 0;
    static trace_t tb, ta, td;
    tb.cv = ta.cv = td.cv = cv;
    tb.c = good; ta.c = blue; td.c = amber;
    tb.n = ta.n = td.n = 0;
    band_t gb = { cv, gps_y, gps_y + S(8), 0, 0, 0 }, pb = { cv, pll_y, pll_y + S(8), 0, 0, 0 };
    for (int i = 0; i < v->n; i++) {
        const sample_t *s = &v->s[i];
        double age = (double)(v->end - (long long)s->utc);
        if (age > span) continue;
        if (age < 0) age = 0;
        int x = right - (int)(age / span * (right - left));
        int joined = prev && (long long)s->utc - (long long)prev->utc <= 3LL * v->step;
        int x0 = joined ? px : x - 1;
        gfx_color_t gc = s->holdover_s ? amber : s->gps_lost_s ? bad : good, pc = s->pll_unlocked_s ? bad : good;
        band_add(&gb, x0, x + 1, gc);
        band_add(&pb, x0, x + 1, pc);
        if (gc != good) { band_flush(&gb); fill(cv, x - S(2), gps_y, x + S(2), gps_y + S(8), gc); }  /* a short fault must still show */
        if (pc != good) { band_flush(&pb); fill(cv, x - S(2), pll_y, x + S(2), pll_y + S(8), pc); }
        if (joined) {
#define CY(q) (b1 - (int)((q) > 50 ? 50 : (q)) * (b1 - top1) / 50)
#define DY(q) (zero - (int)((double)(q) / dmax * half))
            if (s->best >= 0 && prev->best >= 0) trace_seg(&tb, px, CY(prev->best), x, CY(s->best));
            if (s->avg >= 0 && prev->avg >= 0) trace_seg(&ta, px, CY(prev->avg), x, CY(s->avg));
            if (s->have_drift && prev->have_drift) trace_seg(&td, px, DY(prev->drift), x, DY(s->drift));
#undef CY
#undef DY
        }
        prev = s;
        px = x;
    }
    band_flush(&gb);
    band_flush(&pb);
    trace_flush(&tb);
    trace_flush(&ta);
    trace_flush(&td);
}
