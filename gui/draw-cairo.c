/*
 * draw-cairo.c - the cairo/Pango back end of draw.h (included by gtk/lbe-mini-gpsdo-control-gtk.c)
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../license.txt)
 *
 * Follows the GDI model of draw.h (see draw-gdi.c): a current pen, brush, font and text colour; outlines
 * centred half a unit inside integer coordinates, so a 1-unit line covers the same row or column of
 * pixels as GDI's; GDI's dashed and dotted pens only for width 1 (wider ones are solid, as in GDI);
 * polygons filled even-odd (GDI's ALTERNATE). gfx_save() also keeps the pen, brush, font and text
 * colour, as SaveDC does. Anti-aliasing stays on, so edges are softer than GDI's.
 *
 * Scale and origin: the window code moves and scales the cairo context itself (gfx_cairo_place(), for a
 * dashboard tile), and the painters keep drawing in their own logical units.
 *
 * Also here, for the GTK front end: S(), dk(), TC(), D_TEXT and friends, the same as the Windows
 * app's but on gfx_color_t.
 */
#include "draw.h"
#include <cairo.h>
#include <pango/pangocairo.h>
#include <math.h>
#include <string.h>

/* ---- the front end's scaling and theme colours (the Windows app's S(), dk(), TC()) ---- */

static int g_dpi = 96;                    /* GTK scales for the screen itself: S() stays 1:1 */
#define S(x) ((int)(((long)(x) * g_dpi + 48) / 96))

static int g_dark, g_blue, g_black;       /* what is being shown now: dark, dark in blue, dark on black */

static int stratum_grey(int v)
{
    static const unsigned char from[] = { 0, 12, 16, 32, 40, 45, 56, 72, 90, 160, 232, 255 },
                               to[]   = { 0, 12, 18, 28, 44, 50, 58, 68, 84, 152, 245, 255 };
    int i = 1;
    while (i < (int)sizeof from - 1 && v > from[i]) i++;
    return to[i - 1] + (v - from[i - 1]) * (to[i] - to[i - 1]) / (from[i] - from[i - 1]);
}

#define GFX_MAX3(a, b, c) ((a) > (b) ? ((a) > (c) ? (a) : (c)) : ((b) > (c) ? (b) : (c)))
#define GFX_MIN3(a, b, c) ((a) < (b) ? ((a) < (c) ? (a) : (c)) : ((b) < (c) ? (b) : (c)))
#define GFX_MIN255(v) ((v) < 255 ? (v) : 255)

/* A dark-theme colour as shown now: the Windows app's dk(), step for step. */
static gfx_color_t dk(gfx_color_t c)
{
    int r = GFX_R(c), g = GFX_G(c), b = GFX_B(c);
    int hi = GFX_MAX3(r, g, b), lo = GFX_MIN3(r, g, b);
    if (!g_dark || hi - lo > 12) return c;
    int v = (r + g + b) / 3;
    if (g_black && v <= 45) {
        int w = v <= 32 ? 0 : 11 + (v - 40) * 4 / 5;
        return GFX_RGB(w, w, w);
    }
    if (g_blue) {
        if (v < 140) return GFX_RGB(v * 78 / 100, v * 88 / 100 + 2, GFX_MIN255(v * 104 / 100 + 13));
        return GFX_RGB(v * 96 / 100, v * 98 / 100, GFX_MIN255(v + 5));
    }
    int w = stratum_grey(v);
    return GFX_RGB(w, w, w ? GFX_MIN255(w + 2) : 0);
}
#define TC(light, dark) (g_dark ? dk(dark) : (light))
#define D_BG     dk(GFX_RGB(32, 32, 32))
#define D_EDIT   dk(GFX_RGB(45, 45, 45))
#define D_TEXT   dk(GFX_RGB(232, 232, 232))
#define D_HINT   dk(GFX_RGB(172, 172, 172))                        /* the words of an empty input box */
#define D_OFF    dk(g_black ? GFX_RGB(120, 120, 120) : GFX_RGB(134, 134, 134))  /* a control that cannot be used now */
#define D_BORDER (g_dark && !g_blue ? GFX_RGB(58, 58, 60) : dk(GFX_RGB(90, 90, 90)))
#define C_ACCENT (g_dark ? GFX_RGB(10, 132, 255) : GFX_RGB(0, 120, 212))
#define L_BG     GFX_RGB(240, 240, 240)   /* the Windows button face, behind the cards in light themes */
#define page_colour() (g_dark ? D_BG : L_BG)

/* ---- the surface ---- */

#define GFX_STACK 16

typedef struct { int pen_style, pen_width, has_pen, has_brush, font; gfx_color_t pen, brush, text; double px, py; } gfx_state_t;

struct gfx {
    cairo_t *cr;
    PangoLayout *layout;
    PangoFontDescription *font[GFX_FONTS];
    gfx_state_t st, stack[GFX_STACK];
    int depth;                            /* cairo_save()s made by gfx_save() */
};

/* fonts: GFX_FONT_UI, BOLD, SMALL, TITLE; owned by the caller and kept until gfx_cairo_end() */
static void gfx_cairo_begin(gfx_t *g, cairo_t *cr, PangoFontDescription *const font[GFX_FONTS])
{
    memset(g, 0, sizeof *g);
    g->cr = cr;
    g->layout = pango_cairo_create_layout(cr);
    memcpy(g->font, font, sizeof g->font);
    g->st.has_pen = g->st.has_brush = 1;  /* a DC starts with a black pen and a white brush */
    g->st.pen_width = 1;
    g->st.brush = GFX_RGB(255, 255, 255);
    pango_layout_set_font_description(g->layout, font[GFX_FONT_UI]);
    cairo_save(cr);
}

static void gfx_cairo_end(gfx_t *g)
{
    while (g->depth > 0) { cairo_restore(g->cr); g->depth--; }
    cairo_restore(g->cr);
    if (g->layout) g_object_unref(g->layout);
    g->layout = NULL;
}

/* Moves the origin to x, y (in the current units) and scales by k from there: a dashboard tile.
   Inside a gfx_save() / gfx_restore() pair. */
static void gfx_cairo_place(gfx_t *g, double x, double y, double k)
{
    cairo_translate(g->cr, x, y);
    cairo_scale(g->cr, k, k);
    pango_cairo_update_layout(g->cr, g->layout);
}

static void gfx_set_rgb(cairo_t *cr, gfx_color_t c)
{
    cairo_set_source_rgb(cr, GFX_R(c) / 255.0, GFX_G(c) / 255.0, GFX_B(c) / 255.0);
}

/* The current pen on the context; 0 when there is none. */
static int gfx_use_pen(gfx_t *g)
{
    cairo_t *cr = g->cr;
    if (!g->st.has_pen || g->st.pen_style == GFX_NO_PEN) return 0;
    int w = g->st.pen_width < 1 ? 1 : g->st.pen_width;
    gfx_set_rgb(cr, g->st.pen);
    cairo_set_line_width(cr, w);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_MITER);
    static const double dash[] = { 18, 6 }, dot[] = { 3, 3 };
    if (w == 1 && g->st.pen_style == GFX_DASH) cairo_set_dash(cr, dash, 2, 0);
    else if (w == 1 && g->st.pen_style == GFX_DOT) cairo_set_dash(cr, dot, 2, 0);
    else cairo_set_dash(cr, NULL, 0, 0);
    return 1;
}

/* Where a line of the current pen's width is centred: half a unit in for odd widths. */
static double gfx_half(gfx_t *g)
{
    int w = g->st.pen_width < 1 ? 1 : g->st.pen_width;
    return (w & 1) ? 0.5 : 0.0;
}

/* Fills the path with the brush (keeping it) and strokes it with the pen. */
static void gfx_fill_stroke(gfx_t *g)
{
    cairo_t *cr = g->cr;
    if (g->st.has_brush) {
        gfx_set_rgb(cr, g->st.brush);
        cairo_fill_preserve(cr);
    }
    if (gfx_use_pen(g)) cairo_stroke(cr);
    else cairo_new_path(cr);
}

void gfx_pen(gfx_t *g, int style, int width, gfx_color_t c)
{
    g->st.pen_style = style;
    g->st.pen_width = width;
    g->st.pen = c;
    g->st.has_pen = style != GFX_NO_PEN;
}

void gfx_no_pen(gfx_t *g) { g->st.has_pen = 0; }
void gfx_brush(gfx_t *g, gfx_color_t c) { g->st.brush = c; g->st.has_brush = 1; }
void gfx_no_brush(gfx_t *g) { g->st.has_brush = 0; }

void gfx_move_to(gfx_t *g, int x, int y) { g->st.px = x; g->st.py = y; }

void gfx_line_to(gfx_t *g, int x, int y)
{
    double h = gfx_half(g);
    if (gfx_use_pen(g)) {
        cairo_move_to(g->cr, g->st.px + h, g->st.py + h);
        cairo_line_to(g->cr, x + h, y + h);
        cairo_stroke(g->cr);
    }
    g->st.px = x; g->st.py = y;
}

void gfx_polyline(gfx_t *g, const gfx_point_t *p, int n)
{
    if (n < 2 || !gfx_use_pen(g)) return;
    double h = gfx_half(g);
    cairo_move_to(g->cr, p[0].x + h, p[0].y + h);
    for (int i = 1; i < n; i++) cairo_line_to(g->cr, p[i].x + h, p[i].y + h);
    cairo_stroke(g->cr);
}

void gfx_polygon(gfx_t *g, const gfx_point_t *p, int n)
{
    if (n < 2) return;
    double h = gfx_half(g);
    cairo_set_fill_rule(g->cr, CAIRO_FILL_RULE_EVEN_ODD);
    cairo_move_to(g->cr, p[0].x + h, p[0].y + h);
    for (int i = 1; i < n; i++) cairo_line_to(g->cr, p[i].x + h, p[i].y + h);
    cairo_close_path(g->cr);
    /* without an outline whole pixels only, as GDI: soft edges would show what is behind as a thin line between
       two shapes side by side (the cells of the sky's heat map) */
    if (!g->st.has_pen) cairo_set_antialias(g->cr, CAIRO_ANTIALIAS_NONE);
    gfx_fill_stroke(g);
    cairo_set_antialias(g->cr, CAIRO_ANTIALIAS_DEFAULT);
}

/* The outline of a shape in the box l, t, r, b runs half a pen inside it, as GDI's does. */
static void gfx_box_in(gfx_t *g, int l, int t, int r, int b, double *x0, double *y0, double *x1, double *y1)
{
    double in = g->st.has_pen && g->st.pen_style != GFX_NO_PEN ? (g->st.pen_width < 1 ? 1 : g->st.pen_width) / 2.0 : 0;
    *x0 = l + in; *y0 = t + in; *x1 = r - in; *y1 = b - in;
    if (*x1 < *x0) *x1 = *x0;
    if (*y1 < *y0) *y1 = *y0;
}

void gfx_ellipse(gfx_t *g, int l, int t, int r, int b)
{
    double x0, y0, x1, y1;
    gfx_box_in(g, l, t, r, b, &x0, &y0, &x1, &y1);
    double rx = (x1 - x0) / 2, ry = (y1 - y0) / 2;
    if (rx <= 0 || ry <= 0) return;
    cairo_new_path(g->cr);
    cairo_save(g->cr);
    cairo_translate(g->cr, x0 + rx, y0 + ry);
    cairo_scale(g->cr, rx, ry);
    cairo_arc(g->cr, 0, 0, 1, 0, 2 * M_PI);
    cairo_restore(g->cr);
    gfx_fill_stroke(g);
}

void gfx_round_rect(gfx_t *g, int l, int t, int r, int b, int cw, int ch)
{
    double x0, y0, x1, y1;
    gfx_box_in(g, l, t, r, b, &x0, &y0, &x1, &y1);
    double rx = cw / 2.0, ry = ch / 2.0;
    if (rx > (x1 - x0) / 2) rx = (x1 - x0) / 2;
    if (ry > (y1 - y0) / 2) ry = (y1 - y0) / 2;
    cairo_t *cr = g->cr;
    cairo_new_path(cr);
    if (rx <= 0 || ry <= 0) cairo_rectangle(cr, x0, y0, x1 - x0, y1 - y0);
    else {
        static const double q = M_PI / 2;
        double cx[4] = { x1 - rx, x1 - rx, x0 + rx, x0 + rx }, cy[4] = { y0 + ry, y1 - ry, y1 - ry, y0 + ry };
        cairo_new_sub_path(cr);
        for (int i = 0; i < 4; i++) {
            cairo_save(cr);
            cairo_translate(cr, cx[i], cy[i]);
            cairo_scale(cr, rx, ry);
            cairo_arc(cr, 0, 0, 1, (i - 1) * q, i * q);
            cairo_restore(cr);
        }
        cairo_close_path(cr);
    }
    gfx_fill_stroke(g);
}

void gfx_fill_rect(gfx_t *g, int l, int t, int r, int b, gfx_color_t c)
{
    if (r <= l || b <= t) return;
    gfx_set_rgb(g->cr, c);
    cairo_rectangle(g->cr, l, t, r - l, b - t);
    cairo_fill(g->cr);
}

void gfx_frame_rect(gfx_t *g, int l, int t, int r, int b, gfx_color_t c)
{
    if (r <= l || b <= t) return;
    gfx_set_rgb(g->cr, c);
    cairo_set_line_width(g->cr, 1);
    cairo_set_dash(g->cr, NULL, 0, 0);
    cairo_rectangle(g->cr, l + 0.5, t + 0.5, r - l - 1, b - t - 1);
    cairo_stroke(g->cr);
}

void gfx_font(gfx_t *g, int font)
{
    if (font < 0 || font >= GFX_FONTS) return;
    g->st.font = font;
    pango_layout_set_font_description(g->layout, g->font[font]);
}

void gfx_text_color(gfx_t *g, gfx_color_t c) { g->st.text = c; }

static void gfx_layout_text(gfx_t *g, const char *s, int len)
{
    if (len < 0) len = (int)strlen(s);
    pango_layout_set_width(g->layout, -1);
    pango_layout_set_alignment(g->layout, PANGO_ALIGN_LEFT);
    pango_layout_set_text(g->layout, s, len);
}

void gfx_text(gfx_t *g, int x, int y, const char *s, int len)
{
    gfx_layout_text(g, s, len);
    gfx_set_rgb(g->cr, g->st.text);
    cairo_move_to(g->cr, x, y);
    pango_cairo_show_layout(g->cr, g->layout);
    cairo_new_path(g->cr);                /* text leaves a current point: no shape may start from it */
}

void gfx_text_box(gfx_t *g, gfx_rect_t box, const char *s, unsigned flags)
{
    char one[512];
    if (flags & GFX_SINGLE) {             /* DrawText's single line: a line break is not a break */
        size_t n = 0;
        for (; s[n] && n < sizeof one - 1; n++) one[n] = s[n] == '\n' || s[n] == '\r' ? ' ' : s[n];
        one[n] = 0;
        s = one;
    }
    gfx_layout_text(g, s, -1);
    int w, h;
    pango_layout_get_pixel_size(g->layout, &w, &h);
    pango_layout_set_alignment(g->layout, flags & GFX_CENTER ? PANGO_ALIGN_CENTER : flags & GFX_RIGHT ? PANGO_ALIGN_RIGHT : PANGO_ALIGN_LEFT);
    double x = box.left, y = box.top;
    if (flags & GFX_CENTER) x = (box.left + box.right - w) / 2.0;
    else if (flags & GFX_RIGHT) x = box.right - w;
    if (flags & GFX_SINGLE) {
        if (flags & GFX_VCENTER) y = (box.top + box.bottom - h) / 2.0;
        else if (flags & GFX_BOTTOM) y = box.bottom - h;
    }
    cairo_save(g->cr);
    if (!(flags & GFX_NOCLIP)) {
        cairo_rectangle(g->cr, box.left, box.top, box.right - box.left, box.bottom - box.top);
        cairo_clip(g->cr);
    }
    gfx_set_rgb(g->cr, g->st.text);
    cairo_move_to(g->cr, floor(x), floor(y));
    pango_cairo_show_layout(g->cr, g->layout);
    cairo_new_path(g->cr);                /* text leaves a current point: no shape may start from it */
    cairo_restore(g->cr);
}

int gfx_text_size(gfx_t *g, const char *s, int len, int *w, int *h)
{
    int pw = 0, ph = 0;
    gfx_layout_text(g, s, len);
    pango_layout_get_pixel_size(g->layout, &pw, &ph);
    if (w) *w = pw;
    if (h) *h = ph;
    return 1;
}

void gfx_text_up(gfx_t *g, int x, int ymid, const char *s, int len)
{
    int w, h;
    gfx_layout_text(g, s, len);
    pango_layout_get_pixel_size(g->layout, &w, &h);
    cairo_save(g->cr);
    cairo_translate(g->cr, x, ymid + w / 2);
    cairo_rotate(g->cr, -M_PI / 2);
    pango_cairo_update_layout(g->cr, g->layout);
    gfx_set_rgb(g->cr, g->st.text);
    cairo_move_to(g->cr, 0, 0);
    pango_cairo_show_layout(g->cr, g->layout);
    cairo_new_path(g->cr);                /* text leaves a current point: no shape may start from it */
    cairo_restore(g->cr);
    pango_cairo_update_layout(g->cr, g->layout);
}

int gfx_save(gfx_t *g)
{
    if (g->depth >= GFX_STACK) return g->depth;
    g->stack[g->depth++] = g->st;
    cairo_save(g->cr);
    return g->depth;
}

void gfx_restore(gfx_t *g, int saved)
{
    while (g->depth >= saved && g->depth > 0) {
        cairo_restore(g->cr);
        g->st = g->stack[--g->depth];
    }
    pango_layout_set_font_description(g->layout, g->font[g->st.font]);
    pango_cairo_update_layout(g->cr, g->layout);
}

void gfx_clip(gfx_t *g, int l, int t, int r, int b)
{
    cairo_rectangle(g->cr, l, t, r > l ? r - l : 0, b > t ? b - t : 0);
    cairo_clip(g->cr);
}
