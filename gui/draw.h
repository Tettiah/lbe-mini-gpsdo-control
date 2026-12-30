/*
 * draw.h - the small drawing interface the GUI's charts and plots paint through
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../license.txt)
 *
 * The chart painters (sky plot, position, X-Y plot, history, visibility, SNR, satellite bars, stability,
 * the cards they sit on) use only this interface, so a second back end can draw them elsewhere: today
 * draw-gdi.c (Windows GDI, included by the Windows app), later a cairo/Pango one for the GTK GUI
 * (roadmap phase 7). Double buffering, page layout, the dashboard's per-tile scaling and the PDF printer
 * stay in the window code of each front end.
 *
 * Model: like a GDI device context. A pen (outline of shapes, and lines) and a brush (inside of shapes)
 * are current until changed; set both before each shape that uses them. A font and a text colour are
 * current too, and stay set after the painter returns (the window code relies on that). Text is always
 * drawn without a background, and the gaps of dashed and dotted pens are not painted. Coordinates are
 * logical units of the surface; rectangles are left/top inclusive, right/bottom exclusive.
 */
#ifndef LBE_DRAW_H
#define LBE_DRAW_H

#include <math.h>

typedef struct gfx gfx_t;                 /* one surface being painted; defined by the back end */

typedef unsigned long gfx_color_t;        /* 0x00BBGGRR, the same bits as a Windows COLORREF */
#define GFX_RGB(r, g, b) ((gfx_color_t)(((unsigned)(r) & 255) | ((unsigned)(g) & 255) << 8 | ((unsigned)(b) & 255) << 16))
#define GFX_R(c) ((int)((c) & 255))
#define GFX_G(c) ((int)((c) >> 8 & 255))
#define GFX_B(c) ((int)((c) >> 16 & 255))

/* ---- How well a text can be read on what is behind it ---- */

/* The contrast of two colours as WCAG 2 has it: 1 (none) to 21. Text of normal size wants 4.5, greyed out controls about 3
   (tests/scripts/nopi/contrast.py measures both apps). */
static inline double gfx_contrast(gfx_color_t a, gfx_color_t b)
{
    double l[2] = { 0, 0 };
    for (int i = 0; i < 2; i++) {
        static const double part[3] = { 0.2126, 0.7152, 0.0722 };
        for (int k = 0; k < 3; k++) {
            double v = (double)((i ? b : a) >> 8 * k & 255) / 255;
            l[i] += part[k] * (v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4));
        }
    }
    return l[0] > l[1] ? (l[0] + 0.05) / (l[1] + 0.05) : (l[1] + 0.05) / (l[0] + 0.05);
}

/* Colour c for a text on back: c itself when it can be read there, else the nearest shade of it, darker or lighter, that can.
   Lines and bars keep c. */
static inline gfx_color_t gfx_readable(gfx_color_t c, gfx_color_t back)
{
    int to = gfx_contrast(back, 0) > gfx_contrast(back, 0xFFFFFF) ? 0 : 255;
    gfx_color_t t = c;
    for (int k = 95; k >= 0 && gfx_contrast(t, back) < 4.5; k -= 5)
        t = GFX_RGB((GFX_R(c) * k + to * (100 - k)) / 100, (GFX_G(c) * k + to * (100 - k)) / 100, (GFX_B(c) * k + to * (100 - k)) / 100);
    return t;
}

/* GPS and PLL state, behind white words: not known, good, lost, holdover, acquiring (led_state()). */
static const gfx_color_t gfx_state[5] = { GFX_RGB(116, 116, 116), GFX_RGB(28, 134, 58), GFX_RGB(205, 50, 60),
                                          GFX_RGB(168, 100, 16), GFX_RGB(60, 110, 175) };

typedef struct { long x, y; } gfx_point_t;
typedef struct { long left, top, right, bottom; } gfx_rect_t;

/* Pen styles (the values are GDI's, which the GDI back end passes through). */
enum { GFX_SOLID = 0, GFX_DASH = 1, GFX_DOT = 2, GFX_NO_PEN = 5, GFX_INSIDE = 6 /* solid, kept inside the shape */ };

/* Fonts of the front end. */
enum { GFX_FONT_UI, GFX_FONT_BOLD, GFX_FONT_SMALL, GFX_FONT_TITLE, GFX_FONTS };

/* Text placement in a box (the values are GDI's DrawText flags). */
enum {
    GFX_LEFT = 0, GFX_CENTER = 1, GFX_RIGHT = 2,                 /* across */
    GFX_TOP = 0, GFX_VCENTER = 4, GFX_BOTTOM = 8,                /* down, with GFX_SINGLE */
    GFX_SINGLE = 0x20,                                          /* one line; otherwise '\n' breaks */
    GFX_NOCLIP = 0x100                                          /* may run outside the box */
};

void gfx_pen(gfx_t *g, int style, int width, gfx_color_t c);      /* width in logical units; 1 = thinnest */
void gfx_no_pen(gfx_t *g);
void gfx_brush(gfx_t *g, gfx_color_t c);
void gfx_no_brush(gfx_t *g);

void gfx_move_to(gfx_t *g, int x, int y);
void gfx_line_to(gfx_t *g, int x, int y);                        /* the end point itself is not drawn */
void gfx_polyline(gfx_t *g, const gfx_point_t *p, int n);
void gfx_polygon(gfx_t *g, const gfx_point_t *p, int n);         /* pen and brush */
void gfx_ellipse(gfx_t *g, int l, int t, int r, int b);          /* pen and brush, in the box */
void gfx_round_rect(gfx_t *g, int l, int t, int r, int b, int cw, int ch);   /* pen and brush; corner w, h */
void gfx_fill_rect(gfx_t *g, int l, int t, int r, int b, gfx_color_t c);     /* no pen, current brush kept */
void gfx_frame_rect(gfx_t *g, int l, int t, int r, int b, gfx_color_t c);    /* 1-unit edge just inside */

void gfx_font(gfx_t *g, int font);
void gfx_text_color(gfx_t *g, gfx_color_t c);
void gfx_text(gfx_t *g, int x, int y, const char *s, int len);  /* top-left at x, y */
void gfx_text_box(gfx_t *g, gfx_rect_t box, const char *s, unsigned flags);
int  gfx_text_size(gfx_t *g, const char *s, int len, int *w, int *h);         /* 0 when it cannot measure */
void gfx_text_up(gfx_t *g, int x, int ymid, const char *s, int len);           /* reading upwards, centred on ymid */

int  gfx_save(gfx_t *g);                                         /* clip and drawing state */
void gfx_restore(gfx_t *g, int saved);
void gfx_clip(gfx_t *g, int l, int t, int r, int b);             /* narrows the clip until gfx_restore */

#endif
