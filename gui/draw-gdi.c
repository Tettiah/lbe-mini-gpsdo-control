/*
 * draw-gdi.c - the GDI back end of draw.h (included by lbe-mini-gpsdo-control.c, after <windows.h>)
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../license.txt)
 *
 * Each call is the GDI call the painters made before draw.h existed, so the pictures stay the same pixel
 * for pixel. Pens and brushes are made once per paint and kept in a small table (the satellite trails
 * switch between five pens for every segment); gfx_gdi_end() puts back the pen and brush the DC had and
 * deletes them. The font and text colour stay as the painters left them, as before.
 */
#include "draw.h"

#define GFX_KEEP 24                       /* pens and brushes kept per paint; more are made and dropped */

struct gfx {
    HDC dc;
    HFONT font[GFX_FONTS];
    HGDIOBJ pen0, brush0;                 /* what the DC had at gfx_gdi_begin() */
    struct { int style, width; gfx_color_t c; HPEN h; } pen[GFX_KEEP];
    struct { gfx_color_t c; HBRUSH h; } brush[GFX_KEEP];
    int npen, nbrush;
    HPEN spare_pen;                       /* made when the table was full; deleted once deselected */
    HBRUSH spare_brush;
};

_Static_assert(sizeof(gfx_point_t) == sizeof(POINT) && sizeof(gfx_rect_t) == sizeof(RECT), "draw.h types match GDI's");
_Static_assert(GFX_SOLID == PS_SOLID && GFX_DASH == PS_DASH && GFX_DOT == PS_DOT && GFX_NO_PEN == PS_NULL &&
               GFX_INSIDE == PS_INSIDEFRAME, "pen styles are GDI's");
_Static_assert(GFX_CENTER == DT_CENTER && GFX_RIGHT == DT_RIGHT && GFX_VCENTER == DT_VCENTER && GFX_BOTTOM == DT_BOTTOM &&
               GFX_SINGLE == DT_SINGLELINE && GFX_NOCLIP == DT_NOCLIP, "text flags are GDI's");

/* fonts: GFX_FONT_UI, BOLD, SMALL, TITLE */
static void gfx_gdi_begin(gfx_t *g, HDC dc, const HFONT font[GFX_FONTS])
{
    memset(g, 0, sizeof *g);
    g->dc = dc;
    memcpy(g->font, font, sizeof g->font);
    g->pen0 = GetCurrentObject(dc, OBJ_PEN);
    g->brush0 = GetCurrentObject(dc, OBJ_BRUSH);
    SetBkMode(dc, TRANSPARENT);
}

static void gfx_gdi_end(gfx_t *g)
{
    SelectObject(g->dc, g->pen0);
    SelectObject(g->dc, g->brush0);
    for (int i = 0; i < g->npen; i++) DeleteObject(g->pen[i].h);
    for (int i = 0; i < g->nbrush; i++) DeleteObject(g->brush[i].h);
    if (g->spare_pen) DeleteObject(g->spare_pen);
    if (g->spare_brush) DeleteObject(g->spare_brush);
    g->npen = g->nbrush = 0;
}

static HDC gfx_gdi_dc(gfx_t *g) { return g->dc; }

static HBRUSH gfx_gdi_brush(gfx_t *g, gfx_color_t c, int *spare)
{
    *spare = 0;
    for (int i = 0; i < g->nbrush; i++)
        if (g->brush[i].c == c) return g->brush[i].h;
    HBRUSH h = CreateSolidBrush((COLORREF)c);
    if (g->nbrush < GFX_KEEP) { g->brush[g->nbrush].c = c; g->brush[g->nbrush++].h = h; }
    else *spare = 1;
    return h;
}

void gfx_pen(gfx_t *g, int style, int width, gfx_color_t c)
{
    HPEN h = NULL;
    int spare = 0;
    if (style == GFX_NO_PEN) h = (HPEN)GetStockObject(NULL_PEN);
    for (int i = 0; !h && i < g->npen; i++)
        if (g->pen[i].style == style && g->pen[i].width == width && g->pen[i].c == c) h = g->pen[i].h;
    if (!h) {
        h = CreatePen(style, width, (COLORREF)c);
        if (g->npen < GFX_KEEP) { g->pen[g->npen].style = style; g->pen[g->npen].width = width; g->pen[g->npen].c = c; g->pen[g->npen++].h = h; }
        else spare = 1;
    }
    SelectObject(g->dc, h);
    if (g->spare_pen) DeleteObject(g->spare_pen);
    g->spare_pen = spare ? h : NULL;
}

void gfx_no_pen(gfx_t *g) { gfx_pen(g, GFX_NO_PEN, 0, 0); }

void gfx_brush(gfx_t *g, gfx_color_t c)
{
    int spare;
    HBRUSH h = gfx_gdi_brush(g, c, &spare);
    SelectObject(g->dc, h);
    if (g->spare_brush) DeleteObject(g->spare_brush);
    g->spare_brush = spare ? h : NULL;
}

void gfx_no_brush(gfx_t *g)
{
    SelectObject(g->dc, GetStockObject(NULL_BRUSH));
    if (g->spare_brush) DeleteObject(g->spare_brush);
    g->spare_brush = NULL;
}

void gfx_move_to(gfx_t *g, int x, int y) { MoveToEx(g->dc, x, y, NULL); }
void gfx_line_to(gfx_t *g, int x, int y) { LineTo(g->dc, x, y); }
void gfx_polyline(gfx_t *g, const gfx_point_t *p, int n) { Polyline(g->dc, (const POINT *)p, n); }
void gfx_polygon(gfx_t *g, const gfx_point_t *p, int n) { Polygon(g->dc, (const POINT *)p, n); }
void gfx_ellipse(gfx_t *g, int l, int t, int r, int b) { Ellipse(g->dc, l, t, r, b); }
void gfx_round_rect(gfx_t *g, int l, int t, int r, int b, int cw, int ch) { RoundRect(g->dc, l, t, r, b, cw, ch); }

void gfx_fill_rect(gfx_t *g, int l, int t, int r, int b, gfx_color_t c)
{
    RECT rc = { l, t, r, b };
    int spare;
    HBRUSH h = gfx_gdi_brush(g, c, &spare);
    FillRect(g->dc, &rc, h);
    if (spare) DeleteObject(h);
}

void gfx_frame_rect(gfx_t *g, int l, int t, int r, int b, gfx_color_t c)
{
    RECT rc = { l, t, r, b };
    int spare;
    HBRUSH h = gfx_gdi_brush(g, c, &spare);
    FrameRect(g->dc, &rc, h);
    if (spare) DeleteObject(h);
}

void gfx_font(gfx_t *g, int font) { SelectObject(g->dc, g->font[font]); }
void gfx_text_color(gfx_t *g, gfx_color_t c) { SetTextColor(g->dc, (COLORREF)c); }
void gfx_text(gfx_t *g, int x, int y, const char *s, int len) { TextOutA(g->dc, x, y, s, len); }

void gfx_text_box(gfx_t *g, gfx_rect_t box, const char *s, unsigned flags)
{
    RECT rc = { box.left, box.top, box.right, box.bottom };
    DrawTextA(g->dc, s, -1, &rc, flags);
}

int gfx_text_size(gfx_t *g, const char *s, int len, int *w, int *h)
{
    SIZE sz = { 0, 0 };
    int ok = GetTextExtentPoint32A(g->dc, s, len, &sz) != 0;
    if (w) *w = sz.cx;
    if (h) *h = sz.cy;
    return ok;
}

void gfx_text_up(gfx_t *g, int x, int ymid, const char *s, int len)
{
    LOGFONTA lf;
    GetObjectA(GetCurrentObject(g->dc, OBJ_FONT), sizeof lf, &lf);
    lf.lfEscapement = lf.lfOrientation = 900;
    HFONT up = CreateFontIndirectA(&lf);
    HGDIOBJ was = SelectObject(g->dc, up);
    SIZE sz;
    GetTextExtentPoint32A(g->dc, s, len, &sz);
    TextOutA(g->dc, x, ymid + sz.cx / 2, s, len);
    SelectObject(g->dc, was);
    DeleteObject(up);
}

int gfx_save(gfx_t *g) { return SaveDC(g->dc); }
void gfx_restore(gfx_t *g, int saved) { RestoreDC(g->dc, saved); }
void gfx_clip(gfx_t *g, int l, int t, int r, int b) { IntersectClipRect(g->dc, l, t, r, b); }
