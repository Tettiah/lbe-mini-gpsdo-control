/*
 * charts-bars.c - cards, bars and the satellite signal bar chart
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
/* A card: a rounded panel with a quiet border, which each chart sits on. */
static void card(gfx_t *cv, gfx_rect_t r)
{
    gfx_brush(cv, TC(GFX_RGB(255, 255, 255), GFX_RGB(40, 40, 40)));
    gfx_pen(cv, GFX_SOLID, 1, g_black ? GFX_RGB(58, 66, 80) /* blue-grey, as Stratum NTP */ :
                              g_dark && !g_blue ? GFX_RGB(58, 58, 60) : TC(GFX_RGB(218, 220, 224), GFX_RGB(64, 64, 64)));
    gfx_round_rect(cv, r.left, r.top, r.right, r.bottom, S(14), S(14));
}

/* A chart bar with a rounded top and a square foot on the axis. */
static void bar(gfx_t *cv, gfx_rect_t b, gfx_color_t c)
{
    if (b.bottom - b.top > S(6)) {
        gfx_brush(cv, c);
        gfx_pen(cv, GFX_SOLID, 1, c);
        gfx_round_rect(cv, b.left, b.top, b.right, b.bottom, S(8), S(8));
        b.top += S(4);
    }
    fill(cv, b.left, b.top, b.right, b.bottom, c);
}

/* The satellite signal bars. */
static void draw_bars(gfx_t *cv, gfx_rect_t rc)
{
    gfx_font(cv, GFX_FONT_BOLD);
    gfx_text_color(cv, TC(GFX_RGB(40, 40, 40), D_TEXT));
    gfx_text(cv, S(8), S(6), "Satellite signal strength, C/N0 dBHz", 36);
    gfx_font(cv, GFX_FONT_SMALL);
    const gfx_color_t back = TC(GFX_RGB(255, 255, 255), GFX_RGB(40, 40, 40)), mid = GFX_RGB(128, 132, 140);
    const gfx_color_t used = GFX_RGB(46, 160, 67), seen = TC(GFX_RGB(170, 180, 190), GFX_RGB(110, 120, 132));
    gfx_rect_t k = { rc.right - S(190) - g_inset, S(10), rc.right - S(180) - g_inset, S(20) };
    if (g_by_net) {                                    /* the key shows solid against pale, in no network's colour */
        fill(cv, k.left, k.top, k.right, k.bottom, mid);
    } else fill(cv, k.left, k.top, k.right, k.bottom, used);
    gfx_text(cv, k.right + S(4), S(7), "used in fix", 11);
    k.left += S(90); k.right += S(90);
    if (g_by_net) box(cv, k, blend(mid, back, 40), mid);
    else fill(cv, k.left, k.top, k.right, k.bottom, seen);
    gfx_text(cv, k.right + S(4), S(7), "tracked", 7);
    if (g_by_net && g_ui.connected && !g_paused) net_legend(cv, S(8), S(26), &g_ui.g);

    gfx_rect_t pl = { S(34), g_by_net ? S(54) : S(32), rc.right - S(10), rc.bottom - S(34) };
    int ph = pl.bottom - pl.top;
    gfx_pen(cv, GFX_SOLID, 1, TC(GFX_RGB(230, 230, 230), GFX_RGB(66, 66, 66)));
    gfx_text_color(cv, TC(GFX_RGB(117, 117, 117), GFX_RGB(160, 160, 160)));
    for (int v = 0; v <= 50; v += 10) {
        int y = pl.bottom - v * ph / 50;
        gfx_move_to(cv, pl.left, y);
        gfx_line_to(cv, pl.right, y);
        char n[8];
        snprintf(n, sizeof n, "%d", v);
        gfx_rect_t lr = { 0, y - S(7), pl.left - S(5), y + S(7) };
        gfx_text_box(cv, lr, n, GFX_RIGHT | GFX_VCENTER | GFX_SINGLE);
    }

    const gpsstate_t *g = &g_ui.g;
    if (!g_ui.connected || !g->nsat || g_paused) {
        gfx_text_box(cv, pl, !g_ui.connected ? no_device() : g_paused ? "Paused (see terminal)" : "Waiting for satellite data",
                     GFX_CENTER | GFX_VCENTER | GFX_SINGLE);
    } else {
        int slot = (pl.right - pl.left) / g->nsat;
        int bw = slot * 7 / 10;
        if (bw > S(26)) bw = S(26);
        /* "G14" on one line if every label fits its slot, otherwise the letter over the number */
        int stacked = 0;
        for (int i = 0; i < g->nsat; i++) {
            char n[8];
            int w = 0;
            int len = snprintf(n, sizeof n, "%c%d", g->sat_sys[i], g->sat_id[i]);
            if (gfx_text_size(cv, n, len, &w, NULL) && w + S(6) > slot) stacked = 1;   /* keep a gap between labels */
        }
        for (int i = 0; i < g->nsat; i++) {
            int cno = g->sat_cno[i] > 50 ? 50 : g->sat_cno[i];
            int x = pl.left + i * slot + (slot - bw) / 2;
            gfx_rect_t b = { x, pl.bottom - cno * ph / 50, x + bw, pl.bottom };
            if (!g_by_net) bar(cv, b, g->sat_used_flag[i] ? GFX_RGB(46, 160, 67) : TC(GFX_RGB(170, 180, 190), GFX_RGB(110, 120, 132)));
            else {
                gfx_color_t c = net_col(gnss_index(g->sat_sys[i]));
                if (g->sat_used_flag[i]) bar(cv, b, c);
                else if (b.bottom > b.top) box(cv, b, blend(c, back, 40), c);
            }
            char n[8];
            gfx_rect_t tr = { x - S(6), b.top - S(15), x + bw + S(6), b.top - S(1) };
            snprintf(n, sizeof n, "%d", g->sat_cno[i]);
            gfx_text_color(cv, TC(GFX_RGB(70, 70, 70), GFX_RGB(200, 200, 200)));
            gfx_text_box(cv, tr, n, GFX_CENTER | GFX_BOTTOM | GFX_SINGLE);
            gfx_rect_t ir = { x - S(6), pl.bottom + S(3), x + bw + S(6), rc.bottom };
            snprintf(n, sizeof n, stacked ? "%c\n%d" : "%c%d", g->sat_sys[i], g->sat_id[i]);
            gfx_text_color(cv, TC(GFX_RGB(40, 40, 40), D_TEXT));
            gfx_text_box(cv, ir, n, GFX_CENTER | GFX_TOP | GFX_NOCLIP);
        }
    }
}
