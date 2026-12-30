/*
 * charts-sky.c - network colours, satellite trails, sky plot, position, X-Y plot, visibility and SNR graphs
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
#include <errno.h>

/* One colour per satellite network, for light and for dark backgrounds; the letters are the ones the
   sky table uses. */
static const struct { char sys; const char *name; gfx_color_t c, d; } gnss[] = {
    { 'G', "GPS",     GFX_RGB(22, 163, 74),   GFX_RGB(74, 222, 128)  },   /* green  */
    { 'R', "GLONASS", GFX_RGB(37, 99, 235),   GFX_RGB(56, 189, 248)  },   /* blue   */
    { 'E', "Galileo", GFX_RGB(147, 51, 234),  GFX_RGB(147, 51, 234)  },   /* purple */
    { 'B', "BeiDou",  GFX_RGB(219, 39, 119),  GFX_RGB(244, 114, 182) },   /* pink   */
    { 'S', "SBAS",    GFX_RGB(217, 119, 6),   GFX_RGB(202, 138, 4)   },   /* gold   */
    { 'J', "QZSS",    GFX_RGB(13, 148, 136),  GFX_RGB(45, 212, 191)  },   /* teal   */
    { '?', "other",   GFX_RGB(100, 116, 139), GFX_RGB(148, 163, 184) },
};
#define GNSS_COUNT ((int)(sizeof gnss / sizeof gnss[0]))

static int gnss_index(char sys)
{
    for (int i = 0; i < GNSS_COUNT - 1; i++)
        if (gnss[i].sys == sys) return i;
    return GNSS_COUNT - 1;
}

/* Network n's colour in the current theme. */
static gfx_color_t net_col(int n) { return g_dark ? gnss[n].d : gnss[n].c; }

/* White or near-black lettering, whichever reads better on a dot of colour c. */
static gfx_color_t on_colour(gfx_color_t c)
{
    const gfx_color_t dark = GFX_RGB(10, 14, 22), white = GFX_RGB(255, 255, 255);
    return gfx_contrast(dark, c) > gfx_contrast(white, c) ? dark : white;
}

static gfx_color_t blend(gfx_color_t a, gfx_color_t b, int percent_a)
{
    return GFX_RGB((GFX_R(a) * percent_a + GFX_R(b) * (100 - percent_a)) / 100,
               (GFX_G(a) * percent_a + GFX_G(b) * (100 - percent_a)) / 100,
               (GFX_B(a) * percent_a + GFX_B(b) * (100 - percent_a)) / 100);
}

enum { SAT_USED, SAT_TRACKED, SAT_SILENT };

/* The network picks the colour, the state picks the style: solid, tinted with a heavy edge, or thin outline. */
static void sat_marker(gfx_t *cv, int x, int y, int r, gfx_color_t net, int state, gfx_color_t back)
{
    gfx_color_t inside = state == SAT_USED ? net : state == SAT_TRACKED ? blend(net, back, 30) : back;
    gfx_brush(cv, inside);
    gfx_pen(cv, GFX_INSIDE, state == SAT_TRACKED ? S(2) : 1, net);
    gfx_ellipse(cv, x - r, y - r, x + r + 1, y + r + 1);
}

/* ------------------------------------------------------------------ */
/* Satellite trails and the horizon mask                                */
/* ------------------------------------------------------------------ */

#define TRAIL_SATS  128
#define TRAIL_MAX   360                 /* points per satellite; one per degree moved, or per minute */
#define TRAIL_GAP   (120 * 1000)        /* unseen for longer than this: do not join the two ends */
#define TRAIL_KEEP  (3 * 3600 * 1000)   /* older points are not drawn */

typedef struct { short az; signed char el; unsigned char cno, brk; DWORD t; } tpoint_t;
typedef struct { char sys; int id, n, head, sum, cnt; DWORD seen; tpoint_t p[TRAIL_MAX]; } trail_t;
static trail_t g_trail[TRAIL_SATS];
static int     g_show_trails = 1;

static void trails_clear(void);

/* ---- the sky in cells, for the heat map and the visibility estimate ---- */

#define CELL_AZ     36                  /* 10 degrees of azimuth each  */
#define CELL_EL     18                  /* 5 degrees of elevation each */
#define SECTOR_MIN  3                   /* observed cells before a direction gets a skyline */
#define EST_MIN     18                  /* directions needed before a figure is shown */

typedef struct { unsigned n, clear; double cno; } cell_t;
static cell_t g_cell[CELL_AZ][CELL_EL];
static int    g_sky_heat, g_sky_estimate;

/* Did the signal arrive as if from open sky? Satellites near the horizon are weaker even
   with nothing in the way, so the bar rises from 20 dB-Hz there to 30 at 45 degrees up. */
static int signal_clear(int el, int cno)
{
    return cno >= 20 + 10.0 * (el < 45 ? el : 45) / 45;
}

static void cell_add(int el, int az, int cno)
{
    int a = (az % 360) / 10, e = el / 5;
    if (el < 0 || az < 0) return;
    cell_t *c = &g_cell[a][e < CELL_EL ? e : CELL_EL - 1];
    c->n++;
    c->cno += cno;
    c->clear += signal_clear(el, cno);
}

/* The skyline in each direction: the elevation, in steps of 5 degrees, that disagrees with the
   fewest cells, counting clear cells below it and blocked cells above it. -1 where too little
   has been seen. Returns the number of directions with a skyline, and in *open the share of
   the sky above it, weighted by area. */
static int skyline_estimate(const cell_t cell[CELL_AZ][CELL_EL], int line[CELL_AZ], double *open)
{
    int known = 0;
    double sum = 0;
    for (int a = 0; a < CELL_AZ; a++) {
        int seen = 0, wrong = 0;
        for (int e = 0; e < CELL_EL; e++) {
            const cell_t *c = &cell[a][e];
            if (!c->n) continue;
            seen++;
            wrong += 2 * c->clear < c->n;          /* skyline at 0: every blocked cell disagrees */
        }
        line[a] = -1;
        if (seen < SECTOR_MIN) continue;
        int best = wrong, at = 0;
        for (int e = 0; e < CELL_EL; e++) {        /* raise the skyline over one band at a time */
            const cell_t *c = &cell[a][e];
            if (c->n) wrong += 2 * c->clear >= c->n ? 1 : -1;
            if (wrong < best) { best = wrong; at = e + 1; }
        }
        line[a] = 5 * at;
        known++;
        sum += 1 - sin(line[a] * 3.14159265358979 / 180);
    }
    *open = known ? sum / known : 0;
    return known;
}

static void trails_clear(void)
{
    memset(g_trail, 0, sizeof g_trail);
    memset(g_cell, 0, sizeof g_cell);
}

/* ---- sky.bin: the heat map and the trails between two runs ---- */

/* Low byte first: "LBESKY1" and 0; the numbers of directions, bands, trails and points per trail (16 bit each); the length of all
   that follows and its CRC-32. Then each cell: n, clear (32 bit), sum of the signals (double). Then the number of
   trails (32 bit), and each: network letter, number (32 bit), last heard (UTC, 64 bit), count of points (32 bit), and the
   points, oldest first: time (UTC, 64 bit), direction (16 bit), elevation, signal, 1 = does not go on from the last. */
#define SKY_HEAD  24
#define SKY_SIZE  (SKY_HEAD + CELL_AZ * CELL_EL * 16 + 4 + TRAIL_SATS * (17 + TRAIL_MAX * 13))
enum { SKY_UNREAD, SKY_READ, SKY_BROKEN, SKY_LOCKED };      /* BROKEN: to be renamed before a save; LOCKED: cannot be read */
static int g_sky_file;

static unsigned char *sky_put_le(unsigned char *p, uint64_t v, int bytes)
{
    while (bytes--) { *p++ = (unsigned char)v; v >>= 8; }
    return p;
}

static uint64_t sky_get(const unsigned char **p, int bytes)
{
    uint64_t v = 0;
    for (int i = bytes - 1; i >= 0; i--) v = v << 8 | (*p)[i];
    *p += bytes;
    return v;
}

static uint32_t sky_crc(const unsigned char *p, size_t n)
{
    uint32_t c = ~0u;
    while (n--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++) c = c >> 1 ^ (c & 1 ? 0xEDB88320u : 0);
    }
    return ~c;
}

static long long sky_utc(void) { return (long long)(plat_utc_100ns() / 10000000 - 11644473600LL); }

/* The map as the bytes of sky.bin in b (SKY_SIZE). Returns how many. Points too old to be drawn are left out. */
static size_t sky_pack(unsigned char *b)
{
    DWORD now = GetTickCount();
    long long utc = sky_utc();
    unsigned char *p = b + SKY_HEAD;
    for (int a = 0; a < CELL_AZ; a++)
        for (int e = 0; e < CELL_EL; e++) {
            const cell_t *c = &g_cell[a][e];
            uint64_t bits;
            memcpy(&bits, &c->cno, 8);
            p = sky_put_le(sky_put_le(sky_put_le(p, c->n, 4), c->clear, 4), bits, 8);
        }
    unsigned char *count = p;
    unsigned trails = 0;
    p += 4;
    for (int i = 0; i < TRAIL_SATS; i++) {
        const trail_t *t = &g_trail[i];
        if (!t->n || now - t->seen > TRAIL_KEEP) continue;
        *p++ = (unsigned char)t->sys;
        p = sky_put_le(p, (uint32_t)t->id, 4);
        p = sky_put_le(p, (uint64_t)(utc - (now - t->seen) / 1000), 8);
        unsigned char *points = p;
        unsigned n = 0;
        p += 4;
        for (int k = 0; k < t->n; k++) {
            const tpoint_t *q = &t->p[(t->head + TRAIL_MAX - t->n + k) % TRAIL_MAX];
            if (now - q->t > TRAIL_KEEP) continue;
            p = sky_put_le(p, (uint64_t)(utc - (now - q->t) / 1000), 8);
            p = sky_put_le(p, (uint16_t)q->az, 2);
            *p++ = (unsigned char)q->el;
            *p++ = q->cno;
            *p++ = q->brk || !n;
            n++;
        }
        sky_put_le(points, n, 4);
        trails++;
    }
    sky_put_le(count, trails, 4);
    memcpy(b, "LBESKY1", 8);
    unsigned char *h = sky_put_le(sky_put_le(sky_put_le(sky_put_le(b + 8, CELL_AZ, 2), CELL_EL, 2), TRAIL_SATS, 2), TRAIL_MAX, 2);
    h = sky_put_le(h, (uint64_t)(p - b - SKY_HEAD), 4);
    sky_put_le(h, sky_crc(b + SKY_HEAD, (size_t)(p - b - SKY_HEAD)), 4);
    return (size_t)(p - b);
}

/* Goes through such bytes; add = 0 only checks them, 1 adds them to the map: cells are added up, and a trail comes only
   where this run has none of that satellite yet. 1 = every value is possible. */
static int sky_unpack(const unsigned char *b, size_t size, int add)
{
    const unsigned char *p = b + 8, *end = b + size;
    if (size < SKY_HEAD + CELL_AZ * CELL_EL * 16 + 4 || memcmp(b, "LBESKY1", 8)) return 0;
    if (sky_get(&p, 2) != CELL_AZ || sky_get(&p, 2) != CELL_EL || sky_get(&p, 2) != TRAIL_SATS || sky_get(&p, 2) != TRAIL_MAX) return 0;
    if (sky_get(&p, 4) != size - SKY_HEAD || sky_get(&p, 4) != sky_crc(b + SKY_HEAD, size - SKY_HEAD)) return 0;
    for (int a = 0; a < CELL_AZ; a++)
        for (int e = 0; e < CELL_EL; e++) {
            cell_t c = { 0 }, *mine = &g_cell[a][e];
            c.n = (unsigned)sky_get(&p, 4);
            c.clear = (unsigned)sky_get(&p, 4);
            uint64_t bits = sky_get(&p, 8);
            memcpy(&c.cno, &bits, 8);
            if (c.clear > c.n || !(c.cno >= 0 && c.cno <= 255.0 * c.n)) return 0;
            if (add && mine->n + c.n >= c.n) { mine->n += c.n; mine->clear += c.clear; mine->cno += c.cno; }
        }
    DWORD now = GetTickCount();
    long long utc = sky_utc();
    unsigned trails = (unsigned)sky_get(&p, 4);
    if (trails > TRAIL_SATS) return 0;
    while (trails--) {
        if (end - p < 17) return 0;
        char sys = (char)*p++;
        int id = (int)(int32_t)sky_get(&p, 4);
        long long seen = utc - (long long)sky_get(&p, 8);          /* seconds ago */
        unsigned n = (unsigned)sky_get(&p, 4);
        if (n > TRAIL_MAX || (size_t)(end - p) < n * 13u) return 0;
        /* a computer clock that was set back makes them come from the future: no trail then */
        int use = add && seen >= 0 && seen <= TRAIL_KEEP / 1000;
        for (int i = 0; use && i < TRAIL_SATS; i++) if (g_trail[i].n && g_trail[i].sys == sys && g_trail[i].id == id) use = 0;
        trail_t *t = NULL;
        for (int i = 0; use && !t && i < TRAIL_SATS; i++) if (!g_trail[i].n) t = &g_trail[i];
        if (t) {
            memset(t, 0, sizeof *t);
            t->sys = sys;
            t->id = id;
            t->seen = now - (DWORD)(seen * 1000);
        }
        for (unsigned k = 0; k < n; k++) {
            tpoint_t q;
            long long ago = utc - (long long)sky_get(&p, 8);
            int az = (int)sky_get(&p, 2);
            q.az = (short)az;
            q.el = (signed char)*p++;
            q.cno = *p++;
            q.brk = *p++;
            if (az > 360 || q.el < 0 || q.el > 90 || q.brk > 1) return 0;
            if (!t || ago < 0 || ago > TRAIL_KEEP / 1000) continue;
            q.t = now - (DWORD)(ago * 1000);
            if (!t->n) q.brk = 1;
            t->p[t->n++] = q;
            t->head = t->n % TRAIL_MAX;
        }
    }
    return p == end;
}

static void sky_name(char *t, size_t n, const char *dir, const char *tail)
{
    size_t k = strlen(dir);
    snprintf(t, n, "%s%ssky.bin%s", dir, k && (dir[k - 1] == '/' || dir[k - 1] == '\\') ? "" : "/", tail);
}

/* Reads dir/sky.bin into the map, once a run. 1 = the map has changed. A file that is not whole is left out, and the
   first save renames it to sky.bin.bad; one that cannot be read is never written over. */
static int sky_read(const char *dir)
{
    char path[1200];
    if (g_sky_file != SKY_UNREAD || !dir[0]) return 0;
    sky_name(path, sizeof path, dir, "");
    errno = 0;
    FILE *f = plat_fopen(path, "rb");
    if (!f) { g_sky_file = errno == ENOENT ? SKY_READ : SKY_LOCKED; return 0; }
    unsigned char *b = malloc(SKY_SIZE + 1);
    size_t n = b ? fread(b, 1, SKY_SIZE + 1, f) : 0;
    int bad = !b || ferror(f);
    fclose(f);
    if (bad) g_sky_file = SKY_LOCKED;
    else if (n > SKY_SIZE || !sky_unpack(b, n, 0)) g_sky_file = SKY_BROKEN;
    else { sky_unpack(b, n, 1); g_sky_file = SKY_READ; }
    free(b);
    return g_sky_file == SKY_READ;
}

/* Writes the map to dir/sky.bin: beside the old file, then in its place. 0 = done. Only for the program that may
   write the folder. */
static int sky_save(const char *dir)
{
    char path[1200], other[1200];
    sky_read(dir);                                         /* "Keep history" was off until now: what is there comes first */
    if (g_sky_file == SKY_LOCKED) return 1;
    sky_name(path, sizeof path, dir, "");
    if (g_sky_file == SKY_BROKEN) {
        sky_name(other, sizeof other, dir, ".bad");
        if (plat_file_replace(path, other)) return 1;
        g_sky_file = SKY_READ;
    }
    unsigned char *b = malloc(SKY_SIZE);
    if (!b) return 1;
    size_t n = sky_pack(b);
    sky_name(other, sizeof other, dir, ".tmp");
    FILE *f = plat_fopen(other, "wb");
    int ok = f && fwrite(b, 1, n, f) == n && !plat_file_sync(f);
    if (f && fclose(f)) ok = 0;
    free(b);
    if (ok) ok = !plat_file_replace(other, path);
    if (!ok) plat_file_remove(other);
    return !ok;
}

/* For the front ends, after each status update (end = 0: saves every 5 minutes) and at closing (end = 1). may: this
   copy keeps a history and may write the folder. */
static void sky_keep(const char *dir, int may, int end)
{
    static DWORD last;
    static int started;
    DWORD now = GetTickCount();
    if (!started) { started = 1; last = now; }
    if (!may || !dir[0] || (!end && now - last < 300000)) return;
    last = now;
    sky_save(dir);
}

/* The clear button: the map, the trails and, when this copy may write the folder, the file. */
static void sky_clear(const char *dir, int may)
{
    char path[1200];
    trails_clear();
    if (!may || !dir[0] || g_sky_file == SKY_LOCKED) return;
    sky_name(path, sizeof path, dir, "");
    plat_file_remove(path);
    g_sky_file = SKY_READ;
}

/* The satellite's trail, or a free one, or else the one not heard from for longest. */
static trail_t *trail_find(char sys, int id, DWORD now)
{
    trail_t *spare = &g_trail[0];
    for (int i = 0; i < TRAIL_SATS; i++) {
        trail_t *t = &g_trail[i];
        if (t->n && t->sys == sys && t->id == id) return t;
        if (spare->n && (!t->n || now - t->seen > now - spare->seen)) spare = t;
    }
    memset(spare, 0, sizeof *spare);
    spare->sys = sys; spare->id = id;
    return spare;
}

/* Called with every status update; adds to the trails once per satellite message. */
static void trail_collect(void)
{
    static DWORD last_tick;
    const gpsstate_t *g = &g_ui.g;
    if (!g_ui.connected || g_paused || !g->nsky || g->sat_tick == last_tick) return;
    last_tick = g->sat_tick;
    DWORD now = GetTickCount();
    if (g->have_pvt && (g->fix == 3 || g->fix == 4))     /* before a fix, silence means searching */
        for (int i = 0; i < g->nsky; i++) cell_add(g->sky[i].el, g->sky[i].az, g->sky[i].cno);
    for (int i = 0; i < g->nsky; i++) {
        trail_t *t = trail_find(g->sky[i].sys, g->sky[i].id, now);
        const tpoint_t *last = t->n ? &t->p[(t->head + TRAIL_MAX - 1) % TRAIL_MAX] : NULL;
        int brk = !last || now - t->seen > TRAIL_GAP;
        if (brk) t->sum = t->cnt = 0;
        t->seen = now;
        t->sum += g->sky[i].cno;
        t->cnt++;
        if (!brk && last->el == g->sky[i].el && last->az == g->sky[i].az && now - last->t < 60000) continue;
        tpoint_t *q = &t->p[t->head];
        q->az = (short)g->sky[i].az; q->el = (signed char)g->sky[i].el;
        q->cno = (unsigned char)(t->sum / t->cnt);      /* average since the previous point */
        q->brk = (unsigned char)brk; q->t = now;
        t->head = (t->head + 1) % TRAIL_MAX;
        if (t->n < TRAIL_MAX) t->n++;
        t->sum = t->cnt = 0;
    }
}

/* Signal strength bands for the trails: one hue, stronger signal stands out more. */
#define SIG_BANDS 5
static const char *const sig_name[SIG_BANDS] = { "no signal", "under 25", "25 to 34", "35 to 41", "42 and over" };

static int sig_band(int cno) { return cno <= 0 ? 0 : cno < 25 ? 1 : cno < 35 ? 2 : cno < 42 ? 3 : 4; }

static gfx_color_t sig_colour(int band)
{
    static const gfx_color_t light[SIG_BANDS] = { GFX_RGB(165, 165, 165), GFX_RGB(134, 182, 239), GFX_RGB(85, 152, 231),
                                               GFX_RGB(37, 106, 191), GFX_RGB(16, 66, 129) };
    static const gfx_color_t dark[SIG_BANDS]  = { GFX_RGB(110, 110, 110), GFX_RGB(34, 99, 181), GFX_RGB(57, 135, 229),
                                               GFX_RGB(109, 167, 236), GFX_RGB(183, 211, 246) };
    return g_dark ? dark[band] : light[band];
}

/* The horizon mask: the lowest usable elevation for each degree of azimuth. A model for
   this display only; nothing is sent to the receiver. */
static unsigned char g_mask[360];
static int           g_masked;          /* any direction above zero */

/* "10, 90-180:35, 300-20:25": a bare number applies all round; FROM-TO:ELEVATION is a
   sector, clockwise, and may pass through north. Returns 0, changing nothing, if unclear. */
static int mask_parse(const char *text)
{
    unsigned char m[360] = { 0 };
    const char *p = text;
    while (*p) {
        while (*p == ' ' || *p == ',' || *p == ';') p++;
        if (!*p) break;
        int from = 0, to = 359, el, used = 0;
        size_t len = strcspn(p, ",;");
        char tok[48];
        if (len >= sizeof tok) return 0;
        memcpy(tok, p, len);
        tok[len] = 0;
        p += len;
        if (strchr(tok, ':')) {
            if (sscanf(tok, "%d - %d : %d %n", &from, &to, &el, &used) != 3) return 0;
        } else if (sscanf(tok, "%d %n", &el, &used) != 1) return 0;
        if (!used || tok[used] || from < 0 || from > 360 || to < 0 || to > 360 || el < 0 || el > 89) return 0;
        int span = (to - from + 360) % 360;
        if (!span && to != from) span = 359;              /* 0-360 is the whole circle */
        for (int n = 0; n <= span; n++) {
            int a = (from + n) % 360;
            if (el > m[a]) m[a] = (unsigned char)el;
        }
    }
    memcpy(g_mask, m, sizeof g_mask);
    g_masked = 0;
    for (int a = 0; a < 360; a++) g_masked |= m[a] != 0;
    return 1;
}

static int mask_blocks(int el, int az) { return el < g_mask[((az % 360) + 360) % 360]; }

static gfx_point_t sky_point(int cx, int cy, int R, double el, double az)
{
    double r = R * (90 - el) / 90.0, a = az * 3.14159265358979 / 180;
    gfx_point_t q = { cx + (int)lround(r * sin(a)), cy - (int)lround(r * cos(a)) };
    return q;
}

/* The shaded ring between the horizon and the mask. */
static void mask_fill(gfx_t *cv, int cx, int cy, int R, gfx_color_t shade)
{
    gfx_point_t pt[722];
    for (int a = 0; a <= 360; a++) {
        pt[a] = sky_point(cx, cy, R, 0, a);
        pt[721 - a] = sky_point(cx, cy, R, g_mask[a % 360], a);
    }
    gfx_brush(cv, shade);
    gfx_no_pen(cv);
    gfx_polygon(cv, pt, 722);
}

static void mask_edge(gfx_t *cv, int cx, int cy, int R, gfx_color_t c)
{
    gfx_pen(cv, GFX_SOLID, S(1), c);
    for (int a = 0; a < 360; a++) {
        int e0 = g_mask[a], e1 = g_mask[(a + 1) % 360];
        if (!e0 && !e1) continue;
        gfx_point_t p0 = sky_point(cx, cy, R, e0, a), p1 = sky_point(cx, cy, R, e1, a + 1);
        gfx_move_to(cv, p0.x, p0.y);
        gfx_line_to(cv, p1.x, p1.y);
    }
}

static void trails_draw(gfx_t *cv, int cx, int cy, int R)
{
    uint32_t now = plat_tick_ms();
    for (int i = 0; i < TRAIL_SATS; i++) {
        const trail_t *t = &g_trail[i];
        for (int k = 1; k < t->n; k++) {
            int at = (t->head + TRAIL_MAX - t->n + k) % TRAIL_MAX;
            const tpoint_t *a = &t->p[(at + TRAIL_MAX - 1) % TRAIL_MAX], *b = &t->p[at];
            if (b->brk || now - b->t > TRAIL_KEEP) continue;
            gfx_point_t p0 = sky_point(cx, cy, R, a->el, a->az), p1 = sky_point(cx, cy, R, b->el, b->az);
            int band = sig_band(b->cno);
            gfx_pen(cv, GFX_SOLID, band ? S(3) : S(1), sig_colour(band));
            gfx_move_to(cv, p0.x, p0.y);
            gfx_line_to(cv, p1.x, p1.y);
        }
    }
}

/* Red for weak through yellow to green for strong, as antenna survey instruments show it. */
static gfx_color_t heat_colour(double cno)
{
    static const struct { int at, r, g, b; } stop[] = {
        { 0, 110, 0, 0 }, { 14, 215, 25, 25 }, { 23, 250, 115, 0 }, { 32, 250, 225, 0 },
        { 40, 150, 220, 0 }, { 50, 0, 175, 60 } };
    int i = 0;
    if (cno <= 0) return GFX_RGB(110, 0, 0);
    if (cno >= 50) return GFX_RGB(0, 175, 60);
    while (cno > stop[i + 1].at) i++;
    double f = (cno - stop[i].at) / (stop[i + 1].at - stop[i].at);
    return GFX_RGB((int)(stop[i].r + f * (stop[i + 1].r - stop[i].r)), (int)(stop[i].g + f * (stop[i + 1].g - stop[i].g)),
               (int)(stop[i].b + f * (stop[i + 1].b - stop[i].b)));
}

/* Every cell a satellite has passed through, coloured by the average signal there. */
static void heat_draw(gfx_t *cv, int cx, int cy, int R)
{
    gfx_no_pen(cv);
    for (int a = 0; a < CELL_AZ; a++)
        for (int e = 0; e < CELL_EL; e++) {
            const cell_t *c = &g_cell[a][e];
            if (!c->n) continue;
            gfx_point_t pt[12];
            for (int k = 0; k <= 5; k++) {
                pt[k] = sky_point(cx, cy, R, 5 * e, 10 * a + 2 * k);
                pt[11 - k] = sky_point(cx, cy, R, 5 * e + 5, 10 * a + 2 * k);
            }
            gfx_brush(cv, heat_colour(c->cno / c->n));
            gfx_polygon(cv, pt, 12);
        }
}

static void skyline_draw(gfx_t *cv, int cx, int cy, int R, const int line[CELL_AZ], gfx_color_t c)
{
    gfx_pen(cv, GFX_SOLID, S(2), c);
    for (int a = 0; a < CELL_AZ; a++) {
        if (line[a] < 0) continue;
        for (int k = 0; k <= 10; k++) {
            gfx_point_t q = sky_point(cx, cy, R, line[a], 10 * a + k);
            if (k) gfx_line_to(cv, q.x, q.y);
            else gfx_move_to(cv, q.x, q.y);
        }
        int next = line[(a + 1) % CELL_AZ];
        if (next >= 0) {                                  /* the step to the next direction */
            gfx_point_t q = sky_point(cx, cy, R, next, 10 * a + 10);
            gfx_line_to(cv, q.x, q.y);
        }
    }
}

/* Satellite positions: north up, centre overhead, outer ring the horizon. */
static void draw_sky(gfx_t *cv, gfx_rect_t rc)
{
    const gfx_color_t text = TC(GFX_RGB(40, 40, 40), D_TEXT), grey = TC(GFX_RGB(117, 117, 117), GFX_RGB(160, 160, 160)),
                   rule = TC(GFX_RGB(160, 172, 190), GFX_RGB(51, 65, 85)), back = TC(GFX_RGB(255, 255, 255), GFX_RGB(40, 40, 40)),
                   disc = g_dark ? GFX_RGB(0, 0, 0) : GFX_RGB(226, 232, 240), rim = TC(GFX_RGB(210, 214, 220), GFX_RGB(51, 65, 85));
    const double rad = 3.14159265358979 / 180;
    int R = (rc.bottom - S(46)) / 2, keyw = g_compact ? S(24) : S(220);
    if (R > (rc.right - keyw) / 2) R = (rc.right - keyw) / 2;         /* leave room for the key */
    int spare = rc.right - 2 * R - keyw - S(24);                      /* centre plot and key together */
    int cx = S(24) + R + (spare > 0 ? spare / 2 : 0), cy = S(28) + R + S(4);

    gfx_font(cv, GFX_FONT_BOLD);
    gfx_text_color(cv, text);
    gfx_text(cv, S(8), S(6), "Sky plot", 8);
    gfx_font(cv, GFX_FONT_SMALL);

    {
        gfx_brush(cv, disc);
        gfx_pen(cv, GFX_SOLID, S(2), rim);
        gfx_ellipse(cv, cx - R - S(2), cy - R - S(2), cx + R + S(3), cy + R + S(3));
    }
    if (g_masked) mask_fill(cv, cx, cy, R, TC(GFX_RGB(232, 226, 214), GFX_RGB(66, 60, 50)));
    if (g_sky_heat) heat_draw(cv, cx, cy, R);

    gfx_pen(cv, GFX_SOLID, 1, rule);
    gfx_no_brush(cv);
    for (int el = 0; el <= 60; el += 30) {
        int r = R * (90 - el) / 90;
        gfx_ellipse(cv, cx - r, cy - r, cx + r + 1, cy + r + 1);
    }
    gfx_move_to(cv, cx - R, cy); gfx_line_to(cv, cx + R, cy);
    gfx_move_to(cv, cx, cy - R); gfx_line_to(cv, cx, cy + R);
    label(cv, cx - S(10), cy - R - S(14), cx + S(10), "N", GFX_CENTER, grey);
    label(cv, cx - S(10), cy + R, cx + S(10), "S", GFX_CENTER, grey);
    label(cv, cx + R + S(3), cy - S(7), cx + R + S(14), "E", GFX_LEFT, grey);
    label(cv, cx - R - S(14), cy - S(7), cx - R - S(3), "W", GFX_RIGHT, grey);

    if (g_masked) mask_edge(cv, cx, cy, R, TC(GFX_RGB(150, 125, 85), GFX_RGB(185, 160, 115)));
    if (g_show_trails && !g_sky_heat) trails_draw(cv, cx, cy, R);
    int line[CELL_AZ], known = 0;
    double open = 0;
    if (g_sky_estimate) {
        known = skyline_estimate((const cell_t (*)[CELL_EL])g_cell, line, &open);
        skyline_draw(cv, cx, cy, R, line, text);
    }

    const gpsstate_t *g = &g_ui.g;
    int live = g_ui.connected && !g_paused && g->nsky;
    int total[GNSS_COUNT] = { 0 }, in_fix[GNSS_COUNT] = { 0 };
    int blocked = 0, blocked_used = 0;
    /* unused first, so satellites in the fix are drawn on top */
    for (int pass = 0; live && pass < 2; pass++)
        for (int i = 0; i < g->nsky; i++) {
            if (g->sky[i].used != pass) continue;
            double r = R * (90 - g->sky[i].el) / 90.0;
            int x = cx + (int)lround(r * sin(g->sky[i].az * rad));
            int y = cy - (int)lround(r * cos(g->sky[i].az * rad));
            int k = gnss_index(g->sky[i].sys);
            int state = g->sky[i].used ? SAT_USED : g->sky[i].cno > 0 ? SAT_TRACKED : SAT_SILENT;
            sat_marker(cv, x, y, S(9), net_col(k), state, disc);
            if (mask_blocks(g->sky[i].el, g->sky[i].az)) {
                gfx_pen(cv, GFX_DOT, 1, text);
                gfx_no_brush(cv);
                gfx_ellipse(cv, x - S(13), y - S(13), x + S(13) + 1, y + S(13) + 1);
                blocked++;
                blocked_used += g->sky[i].used;
            }
            char n[16];
            snprintf(n, sizeof n, "%c%d", g->sky[i].sys, g->sky[i].id);
            label(cv, x - S(14), y - S(7), x + S(14), n, GFX_CENTER,
                  state == SAT_USED ? on_colour(net_col(k)) : state == SAT_TRACKED ? text : gfx_readable(grey, disc));
            total[k]++;
            in_fix[k] += g->sky[i].used;
        }

    if (g_compact) return;
    int lx = cx + R + S(34), y = S(30);
    char t[96];
    for (int k = 0; k < GNSS_COUNT; k++) {
        /* before data arrives, list the four main networks; afterwards only those in view */
        if (live ? !total[k] : k > 3) continue;
        sat_marker(cv, lx + S(5), y + S(7), S(5), net_col(k), SAT_USED, back);
        if (live) snprintf(t, sizeof t, "%c  %s: %d of %d used", gnss[k].sys, gnss[k].name, in_fix[k], total[k]);
        else snprintf(t, sizeof t, "%c  %s", gnss[k].sys, gnss[k].name);
        label(cv, lx + S(16), y, rc.right - S(6), t, GFX_LEFT, text);
        y += S(15);
    }
    y += S(8);
    static const char *const style[] = { "solid: used in fix", "ringed: tracked", "outline: no signal" };
    for (int state = SAT_USED; state <= SAT_SILENT; state++, y += S(15)) {
        sat_marker(cv, lx + S(5), y + S(7), S(5), grey, state, back);
        label(cv, lx + S(16), y, rc.right - S(6), style[state], GFX_LEFT, grey);
    }
    if (g_sky_heat) {
        y += S(8);
        label(cv, lx, y, rc.right - S(6), "Average signal, dBHz", GFX_LEFT, text);
        y += S(20);
        for (int i = 0; i < S(100); i++) {              /* the scale, 50 at the top */
            gfx_fill_rect(cv, lx, y + i, lx + S(12), y + i + 1, heat_colour(50 - 50.0 * i / S(100)));
        }
        for (int v = 50; v >= 0; v -= 10) {
            snprintf(t, sizeof t, v ? "%d" : "%d  (none)", v);
            label(cv, lx + S(18), y + S(100) * (50 - v) / 50 - S(7), rc.right - S(6), t, GFX_LEFT, grey);
        }
        y += S(110);
    } else if (g_show_trails) {
        y += S(8);
        label(cv, lx, y, rc.right - S(6), "Trail: signal, dBHz", GFX_LEFT, text);
        y += S(16);
        for (int b = SIG_BANDS - 1; b >= 0; b--, y += S(15)) {
            gfx_fill_rect(cv, lx, y + S(b ? 6 : 7), lx + S(12), y + S(b ? 9 : 8), sig_colour(b));
            label(cv, lx + S(16), y, rc.right - S(6), sig_name[b], GFX_LEFT, grey);
        }
    }
    if (g_masked) {
        y += S(8);
        label(cv, lx, y, rc.right - S(6), "Shaded: below your mask", GFX_LEFT, text);
        y += S(15);
        if (live) {
            snprintf(t, sizeof t, "Dotted ring: %d behind, %d used", blocked, blocked_used);
            label(cv, lx, y, rc.right - S(6), t, GFX_LEFT, grey);
            y += S(15);
        }
    }
    if (g_sky_estimate) {
        y += S(8);
        if (known >= EST_MIN) snprintf(t, sizeof t, "Open sky: about %.0f %%", 100 * open);
        else snprintf(t, sizeof t, "Open sky: not enough data");
        label(cv, lx, y, rc.right - S(6), t, GFX_LEFT, text);
        y += S(15);
        snprintf(t, sizeof t, "%d of %d directions judged", known, CELL_AZ);
        label(cv, lx, y, rc.right - S(6), t, GFX_LEFT, grey);
        y += S(15);
        label(cv, lx, y, rc.right - S(6), "Line: estimated skyline", GFX_LEFT, grey);
        y += S(15);
    }
    if (!live)
        label(cv, lx, y + S(4), rc.right - S(6), !g_ui.connected ? no_device() :
              g_paused ? "Paused (see terminal)" : "Waiting for satellite data", GFX_LEFT, text);
}

/* ------------------------------------------------------------------ */
/* Position scatter                                                     */
/* ------------------------------------------------------------------ */

#define POS_MAX 3600                    /* one fix a second: the last hour */

typedef struct { double lat, lon, alt; } fixpos_t;
static fixpos_t g_pos[POS_MAX];
static int      g_pos_n, g_pos_next;
static int      g_ref_set;              /* a known position was typed; otherwise the average is used */
static double   g_ref_lat, g_ref_lon;

/* A hidden position (g_hide_pos): the plots measure from the average only and give no height above the sea, so that
   nothing in them says where the antenna is. */
static int ref_on(void) { return g_ref_set && !hide_pos(); }

static void pos_clear(void)
{
    g_pos_n = g_pos_next = 0;
}

/* Called with every status update; keeps each new 3D fix once. */
static void pos_collect(void)
{
    static DWORD last_tick;
    const gpsstate_t *g = &g_ui.g;
    if (!g_ui.connected || g_paused || !g->have_pvt || g->pvt_tick == last_tick) return;
    last_tick = g->pvt_tick;
    if (g->fix != 3 && g->fix != 4) return;
    fixpos_t *q = &g_pos[g_pos_next];
    q->lat = g->lat; q->lon = g->lon; q->alt = g->alt;
    g_pos_next = (g_pos_next + 1) % POS_MAX;
    if (g_pos_n < POS_MAX) g_pos_n++;
}

/* "51.4779, -0.0015" in decimal degrees; empty means use the average.
   Returns 0, changing nothing, if unclear. */
static int ref_parse(const char *text)
{
    double lat, lon;
    int used = 0;
    while (*text == ' ') text++;
    if (!*text) { g_ref_set = 0; return 1; }
    if (sscanf(text, "%lf , %lf %n", &lat, &lon, &used) != 2 || !used || text[used] ||
        !(lat >= -89.9 && lat <= 89.9) || !(lon >= -180 && lon <= 180)) return 0;
    g_ref_set = 1;
    g_ref_lat = lat;
    g_ref_lon = lon;
    return 1;
}

/* Length of one degree of latitude and of longitude, in metres, on the WGS84 ellipsoid. */
static void metres_per_degree(double lat, double *north, double *east)
{
    double f = lat * 3.14159265358979 / 180;
    *north = 111132.92 - 559.82 * cos(2 * f) + 1.175 * cos(4 * f);
    *east = 111412.84 * cos(f) - 93.5 * cos(3 * f);
}

static int by_size(const void *a, const void *b)
{
    double d = *(const double *)a - *(const double *)b;
    return d < 0 ? -1 : d > 0;
}

static int by_count(const void *a, const void *b)
{
    return *(const int *)a - *(const int *)b;
}

/* The smallest of 1, 2, 5, 10, 20... that is at least v. */
static double round_up(double v)
{
    double step = 1;
    for (;;) {
        if (v <= step) return step;
        if (v <= 2 * step) return 2 * step;
        if (v <= 5 * step) return 5 * step;
        step *= 10;
    }
}

static void pos_ring(gfx_t *cv, int cx, int cy, double radius_px, gfx_color_t c, int style)
{
    int r = (int)lround(radius_px);
    gfx_pen(cv, style, 1, c);
    gfx_no_brush(cv);
    gfx_ellipse(cv, cx - r, cy - r, cx + r + 1, cy + r + 1);
}

static void pos_dot(gfx_t *cv, int x, int y, int r, gfx_color_t c)
{
    gfx_brush(cv, c);
    gfx_no_pen(cv);
    gfx_ellipse(cv, x - r, y - r, x + r + 2, y + r + 2);
}

/* ---- heat map style, after Fan and Ma, GPS Solutions 18 (2014), figure 4 ---- */

static int  g_pos_heat = 1;
static char g_pick_sys;                 /* satellite to highlight; 0 = the weakest in use */
static int  g_pick_id;

/* How a range error on one satellite moves the position. With G holding a row
   [-east, -north, -up, 1] for each satellite in use, an error of 1 m on satellite n moves the
   solution by inverse(G'G) times row n. Returns 0 if the geometry cannot give a fix. */
static int range_error_effect(const double (*row)[4], int count, int n, double *east, double *north, double *hdop)
{
    double m[4][8] = { { 0 } };
    if (count < 4) return 0;
    for (int i = 0; i < count; i++)
        for (int a = 0; a < 4; a++)
            for (int b = 0; b < 4; b++) m[a][b] += row[i][a] * row[i][b];
    for (int a = 0; a < 4; a++) m[a][4 + a] = 1;
    for (int c = 0; c < 4; c++) {                          /* Gauss-Jordan with row pivoting */
        int best = c;
        for (int r = c + 1; r < 4; r++) if (fabs(m[r][c]) > fabs(m[best][c])) best = r;
        if (fabs(m[best][c]) < 1e-9) return 0;
        for (int k = 0; k < 8; k++) { double t = m[c][k]; m[c][k] = m[best][k]; m[best][k] = t; }
        for (int k = 7; k >= c; k--) m[c][k] /= m[c][c];
        for (int r = 0; r < 4; r++) {
            if (r == c) continue;
            double f = m[r][c];
            for (int k = c; k < 8; k++) m[r][k] -= f * m[c][k];
        }
    }
    *east = *north = 0;
    for (int b = 0; b < 4; b++) {
        *east += m[0][4 + b] * row[n][b];
        *north += m[1][4 + b] * row[n][b];
    }
    *hdop = sqrt(m[0][4] + m[1][5]);
    return 1;
}

static void star(gfx_t *cv, int x, int y, int r, gfx_color_t edge, gfx_color_t inside)
{
    gfx_point_t pt[10];
    for (int i = 0; i < 10; i++) {
        double a = i * 3.14159265358979 / 5, len = i & 1 ? r * 0.42 : r;
        pt[i].x = x + (int)lround(len * sin(a));
        pt[i].y = y - (int)lround(len * cos(a));
    }
    gfx_brush(cv, inside);
    gfx_pen(cv, GFX_SOLID, 1, edge);
    gfx_polygon(cv, pt, 10);
}

#define HEAT_CELLS 48

static void draw_heat(gfx_t *cv, gfx_rect_t rc, const double *de, const double *dn, double widest, double r50, double r95)
{
    const gfx_color_t text = TC(GFX_RGB(40, 40, 40), D_TEXT), grey = TC(GFX_RGB(117, 117, 117), GFX_RGB(160, 160, 160)),
                   rule = TC(GFX_RGB(150, 150, 150), GFX_RGB(105, 105, 105)), back = TC(GFX_RGB(255, 255, 255), GFX_RGB(40, 40, 40));
    /* sparsest to densest, the colours of the published figure */
    const gfx_color_t heat[4] = { TC(GFX_RGB(40, 60, 200), GFX_RGB(110, 140, 255)), TC(GFX_RGB(215, 40, 40), GFX_RGB(240, 90, 90)),
                               TC(GFX_RGB(40, 180, 60), GFX_RGB(80, 220, 90)),   TC(GFX_RGB(215, 195, 0), GFX_RGB(255, 230, 60)) };
    static const char *const heat_name[4] = { "sparsest quarter", "third quarter", "second quarter", "densest quarter" };
    static int cell[HEAT_CELLS][HEAT_CELLS], near_n[POS_MAX], sorted[POS_MAX];
    double half = 3 * round_up(widest * 1.05 / 3);          /* three rings of round size */

    int R = (rc.bottom - S(66)) / 2, keyw = g_compact ? S(80) : S(300);
    if (R > (rc.right - keyw) / 2) R = (rc.right - keyw) / 2;
    int spare = rc.right - 2 * R - keyw - S(10);
    int cx = S(58) + R + (spare > 0 ? spare / 2 : 0), cy = S(30) + R;
    double scale = R / half;

    gfx_pen(cv, GFX_SOLID, 1, rule);
    gfx_no_brush(cv);
    for (int k = 1; k <= 3; k++) {
        int r = k * R / 3;
        gfx_ellipse(cv, cx - r, cy - r, cx + r + 1, cy + r + 1);
    }
    for (int a = 0; a < 180; a += 45) {
        double sa = sin(a * 3.14159265358979 / 180), ca = cos(a * 3.14159265358979 / 180);
        gfx_move_to(cv, cx - (int)lround(R * sa), cy + (int)lround(R * ca));
        gfx_line_to(cv, cx + (int)lround(R * sa), cy - (int)lround(R * ca));
    }
    char t[128];
    for (int k = -3; k <= 3; k++) {
        snprintf(t, sizeof t, "%g", k * half / 3);
        label(cv, cx + k * R / 3 - S(20), cy + R + S(3), cx + k * R / 3 + S(20), t, GFX_CENTER, grey);
        label(cv, cx - R - S(40), cy - k * R / 3 - S(7), cx - R - S(6), t, GFX_RIGHT, grey);
    }
    label(cv, cx - S(40), cy + R + S(19), cx + S(40), "East / m", GFX_CENTER, text);
    gfx_font(cv, GFX_FONT_SMALL);                          /* axis name, reading upwards */
    gfx_text_color(cv, text);
    gfx_text_up(cv, cx - R - S(54), cy, "North / m", 9);

    /* how crowded is it around each fix? */
    memset(cell, 0, sizeof cell);
#define CELL(v) ((int)(((v) + half) / (2 * half) * (HEAT_CELLS - 1)))
    for (int i = 0; i < g_pos_n; i++) {
        int x = CELL(de[i]), y = CELL(dn[i]);
        if (x >= 0 && x < HEAT_CELLS && y >= 0 && y < HEAT_CELLS) cell[y][x]++;
    }
    for (int i = 0; i < g_pos_n; i++) {
        int x = CELL(de[i]), y = CELL(dn[i]), sum = 0;
        for (int v = y - 2; v <= y + 2; v++)
            for (int u = x - 2; u <= x + 2; u++)
                if (u >= 0 && u < HEAT_CELLS && v >= 0 && v < HEAT_CELLS) sum += cell[v][u];
        near_n[i] = sorted[i] = sum;
    }
#undef CELL
    qsort(sorted, (size_t)g_pos_n, sizeof sorted[0], by_count);
    int q1 = g_pos_n ? sorted[g_pos_n / 4] : 0, q2 = g_pos_n ? sorted[g_pos_n / 2] : 0,
        q3 = g_pos_n ? sorted[g_pos_n * 3 / 4] : 0;
    for (int band = 0; band < 4; band++)                    /* densest drawn last, on top */
        for (int i = 0; i < g_pos_n; i++) {
            int b = near_n[i] > q3 ? 3 : near_n[i] > q2 ? 2 : near_n[i] > q1 ? 1 : 0;
            if (b == band)
                pos_dot(cv, cx + (int)lround(de[i] * scale), cy - (int)lround(dn[i] * scale), S(2), heat[b]);
        }

    /* satellites in use, placed as on the sky plot: centre overhead, outer ring the horizon */
    const gpsstate_t *g = &g_ui.g;
    double row[96][4], east = 0, north = 0, hdop = 0;
    int used[96], count = 0, pick = -1;
    for (int i = 0; g_ui.connected && !g_paused && i < g->nsky; i++) {
        if (!g->sky[i].used) continue;
        double el = g->sky[i].el * 3.14159265358979 / 180, az = g->sky[i].az * 3.14159265358979 / 180;
        row[count][0] = -cos(el) * sin(az);
        row[count][1] = -cos(el) * cos(az);
        row[count][2] = -sin(el);
        row[count][3] = 1;
        if (g_pick_sys == g->sky[i].sys && g_pick_id == g->sky[i].id) pick = count;
        used[count++] = i;
    }
    if (!g_pick_sys)
        for (int k = 0; k < count; k++)
            if (pick < 0 || g->sky[used[k]].cno < g->sky[used[pick]].cno) pick = k;
    int effect = pick >= 0 && range_error_effect((const double (*)[4])row, count, pick, &east, &north, &hdop);
    double size = hypot(east, north);
    if (effect && size > 1e-6) {                            /* the line the error would stretch along */
        int ux = (int)lround(R * east / size), uy = (int)lround(R * north / size);
        gfx_pen(cv, GFX_SOLID, S(1), text);
        gfx_move_to(cv, cx - ux, cy + uy);
        gfx_line_to(cv, cx + ux, cy - uy);
        pos_dot(cv, cx - ux, cy + uy, S(2), text);
        pos_dot(cv, cx + ux, cy - uy, S(2), text);
    }
    for (int k = 0; k < count; k++) {
        int i = used[k];
        gfx_point_t q = sky_point(cx, cy, R, g->sky[i].el, g->sky[i].az);
        star(cv, q.x, q.y, S(k == pick ? 8 : 6), text, k == pick ? text : back);
        if (k == pick) {
            snprintf(t, sizeof t, "%c%d", g->sky[i].sys, g->sky[i].id);
            label(cv, q.x + S(9), q.y - S(4), q.x + S(60), t, GFX_LEFT, text);
        }
    }

    if (g_compact) return;
    int lx = cx + R + S(30), y = S(30);
#define KEY(c, ...) do { snprintf(t, sizeof t, __VA_ARGS__); label(cv, lx, y, rc.right - S(6), t, GFX_LEFT, c); y += S(16); } while (0)
    KEY(text, "%d fixes (up to the last hour)", g_pos_n);
    KEY(grey, ref_on() ? "Centre: your reference position" : "Centre: the average position");
    y += S(6);
    for (int b = 3; b >= 0; b--, y += S(16)) {
        pos_dot(cv, lx + S(3), y + S(6), S(3), heat[b]);
        label(cv, lx + S(14), y, rc.right - S(6), heat_name[b], GFX_LEFT, grey);
    }
    y += S(6);
    if (g_pos_n) {
        KEY(text, "50%% within %.2f m", r50);
        KEY(text, "95%% within %.2f m", r95);
    } else
        KEY(text, "%s", !g_ui.connected ? no_device() : g_paused ? "Paused (see terminal)" : "Waiting for a 3D fix");
    y += S(6);
    star(cv, lx + S(5), y + S(7), S(6), text, back);
    label(cv, lx + S(16), y, rc.right - S(6), "satellite in use, by sky position", GFX_LEFT, grey); y += S(18);
    if (effect) {
        double bearing = fmod(atan2(east, north) * 180 / 3.14159265358979 + 360, 180);
        KEY(text, "Line: %c%d error direction", g->sky[used[pick]].sys, g->sky[used[pick]].id);
        KEY(grey, "%s", g_pick_sys ? "(the satellite you chose)" : "(weakest signal in use)");
        KEY(grey, "1 m range error moves %.2f m", size);
        KEY(grey, "along %03.0f / %03.0f degrees", bearing, bearing + 180);
        KEY(grey, "HDOP about %.2f", hdop);
    } else
        KEY(grey, g_pick_sys ? "Chosen satellite is not in use" : "Too few satellites for a line");
#undef KEY
}

/* East and north offsets of each fix from the reference, with the circles that hold 50% and 95%. */
static void draw_pos(gfx_t *cv, gfx_rect_t rc)
{
    const gfx_color_t text = TC(GFX_RGB(40, 40, 40), D_TEXT), grey = TC(GFX_RGB(117, 117, 117), GFX_RGB(160, 160, 160)),
                   rule = TC(GFX_RGB(225, 225, 225), GFX_RGB(70, 70, 70)), blue = TC(GFX_RGB(40, 110, 200), GFX_RGB(90, 165, 245)),
                   amber = TC(GFX_RGB(200, 105, 10), GFX_RGB(240, 160, 50));
    static double de[POS_MAX], dn[POS_MAX], dist[POS_MAX];

    gfx_font(cv, GFX_FONT_BOLD);
    gfx_text_color(cv, text);
    gfx_text(cv, S(8), S(6), "Position scatter", 16);
    gfx_font(cv, GFX_FONT_SMALL);

    /* reference: the typed position, or the average of what is held */
    double mlat = 0, mlon = 0, malt = 0;
    for (int i = 0; i < g_pos_n; i++) {
        mlat += g_pos[i].lat;
        mlon += g_pos[i].lon;
        malt += g_pos[i].alt;
    }
    if (g_pos_n) { mlat /= g_pos_n; mlon /= g_pos_n; malt /= g_pos_n; }
    double rlat = ref_on() ? g_ref_lat : mlat, rlon = ref_on() ? g_ref_lon : mlon;
    double kn, ke;
    metres_per_degree(rlat, &kn, &ke);

    double widest = 0, se = 0, sn = 0, salt = 0;
    for (int i = 0; i < g_pos_n; i++) {
        de[i] = (g_pos[i].lon - rlon) * ke;
        dn[i] = (g_pos[i].lat - rlat) * kn;
        dist[i] = hypot(de[i], dn[i]);
        if (dist[i] > widest) widest = dist[i];
        double e = (g_pos[i].lon - mlon) * ke, n = (g_pos[i].lat - mlat) * kn;
        se += e * e;
        sn += n * n;
        salt += (g_pos[i].alt - malt) * (g_pos[i].alt - malt);
    }
    qsort(dist, (size_t)g_pos_n, sizeof dist[0], by_size);
    /* nearest-rank percentiles: the smallest radius holding at least that share of the fixes */
    double r50 = g_pos_n ? dist[(g_pos_n * 50 + 99) / 100 - 1] : 0;
    double r95 = g_pos_n ? dist[(g_pos_n * 95 + 99) / 100 - 1] : 0;
    if (g_pos_heat) {
        draw_heat(cv, rc, de, dn, widest, r50, r95);
        return;
    }
    double half = round_up(widest * 1.05);             /* the plot reaches this far each way */

    /* square plot, with the key to its right */
    int R = (rc.bottom - S(52)) / 2, keyw = g_compact ? S(66) : S(280);
    if (R > (rc.right - keyw) / 2) R = (rc.right - keyw) / 2;
    int spare = rc.right - 2 * R - keyw - S(4);
    int cx = S(46) + R + (spare > 0 ? spare / 2 : 0), cy = S(28) + R;
    double scale = R / half;

    gfx_pen(cv, GFX_SOLID, 1, rule);
    for (int k = -2; k <= 2; k++) {
        int o = k * R / 2;
        gfx_move_to(cv, cx - R, cy + o); gfx_line_to(cv, cx + R + 1, cy + o);
        gfx_move_to(cv, cx + o, cy - R); gfx_line_to(cv, cx + o, cy + R + 1);
    }
    char t[96];
    for (int k = -2; k <= 2; k += 2) {
        double v = k * half / 2;
        snprintf(t, sizeof t, k ? "%+g m" : "0", v);
        label(cv, cx + k * R / 2 - S(30), cy + R + S(3), cx + k * R / 2 + S(30), t, GFX_CENTER, grey);
        label(cv, cx - R - S(44), cy - k * R / 2 - S(7), cx - R - S(5), t, GFX_RIGHT, grey);
    }
    label(cv, cx - S(30), cy - R - S(15), cx + S(30), "N", GFX_CENTER, grey);
    label(cv, cx + R + S(4), cy - S(7), cx + R + S(16), "E", GFX_LEFT, grey);

    for (int i = 0; i < g_pos_n; i++) {
        int at = (g_pos_next - g_pos_n + i + POS_MAX) % POS_MAX;
        pos_dot(cv, cx + (int)lround((g_pos[at].lon - rlon) * ke * scale),
                    cy - (int)lround((g_pos[at].lat - rlat) * kn * scale), S(2), blue);
    }
    double now_e = 0, now_n = 0;
    if (g_pos_n) {
        int at = (g_pos_next + POS_MAX - 1) % POS_MAX;
        now_e = (g_pos[at].lon - rlon) * ke;
        now_n = (g_pos[at].lat - rlat) * kn;
        pos_ring(cv, cx, cy, r50 * scale, text, GFX_SOLID);
        pos_ring(cv, cx, cy, r95 * scale, text, GFX_DASH);
        pos_dot(cv, cx + (int)lround(now_e * scale), cy - (int)lround(now_n * scale), S(4), amber);
    }
    gfx_pen(cv, GFX_SOLID, S(2), text);              /* the reference itself */
    gfx_move_to(cv, cx - S(6), cy); gfx_line_to(cv, cx + S(7), cy);
    gfx_move_to(cv, cx, cy - S(6)); gfx_line_to(cv, cx, cy + S(7));

    if (g_compact) return;
    int lx = cx + R + S(30), y = S(30);
#define KEY(c, ...) do { snprintf(t, sizeof t, __VA_ARGS__); label(cv, lx, y, rc.right - S(6), t, GFX_LEFT, c); y += S(16); } while (0)
    KEY(text, "%d fixes (up to the last hour)", g_pos_n);
    KEY(grey, ref_on() ? "Cross: your reference position" : "Cross: the average position");
    pos_dot(cv, lx + S(3), y + S(6), S(2), blue);
    label(cv, lx + S(14), y, rc.right - S(6), "a fix", GFX_LEFT, grey); y += S(16);
    pos_dot(cv, lx + S(2), y + S(5), S(4), amber);
    label(cv, lx + S(14), y, rc.right - S(6), "latest fix", GFX_LEFT, grey); y += S(24);
    if (g_pos_n) {
        KEY(text, "Solid circle, 50%%: %.2f m", r50);
        KEY(text, "Dashed circle, 95%%: %.2f m", r95);
        y += S(8);
        KEY(text, "Latest: %+.2f m E, %+.2f m N", now_e, now_n);
        KEY(grey, "Spread: %.2f m E, %.2f m N", sqrt(se / g_pos_n), sqrt(sn / g_pos_n));
        if (hide_pos()) KEY(grey, "Altitude: spread %.2f m", sqrt(salt / g_pos_n));
        else KEY(grey, "Altitude: %.1f m, spread %.2f m", malt, sqrt(salt / g_pos_n));
        if (ref_on())
            KEY(grey, "Average is %.2f m from reference", hypot((mlon - rlon) * ke, (mlat - rlat) * kn));
    } else
        KEY(text, "%s", !g_ui.connected ? no_device() : g_paused ? "Paused (see terminal)" : "Waiting for a 3D fix");
#undef KEY
}

/* ------------------------------------------------------------------ */
/* X-Y plot: any two of the history values against each other           */
/* ------------------------------------------------------------------ */

enum { XY_TIME, XY_BEST, XY_AVG, XY_USED, XY_DRIFT, XY_EAST, XY_NORTH, XY_ALT, XY_COUNT };
static const struct { const char *key, *name, *unit; } xy_values[XY_COUNT] = {
    { "time",    "Time",                  "before now" },
    { "best",    "Best signal",           "C/N0 dBHz" },
    { "average", "Average signal in use", "C/N0 dBHz" },
    { "used",    "Satellites used",       "count" },
    { "drift",   "Receiver clock drift",  "ns/s" },
    { "east",    "East",                  "m" },
    { "north",   "North",                 "m" },
    { "alt",     "Altitude",              "m" },
};
static int g_xy_x = XY_TIME, g_xy_y = XY_ALT;

/* Where east and north are measured from, and how long a degree is there. */
typedef struct { double lat, lon, alt, kn, ke; unsigned long long now; double time_unit; } xy_frame_t;

/* One value of one sample. Returns 0 when the sample does not have it. */
static int xy_get(const sample_t *s, int what, const xy_frame_t *f, double *v)
{
    switch (what) {
    case XY_TIME:  *v = -(double)((long long)f->now - (long long)s->utc) / f->time_unit; return 1;
    case XY_BEST:  *v = s->best; return s->best >= 0;
    case XY_AVG:   *v = s->avg; return s->avg >= 0;
    case XY_USED:  *v = s->used; return s->used >= 0;
    case XY_DRIFT: *v = s->drift; return s->have_drift;
    case XY_EAST:  *v = (s->lon - f->lon) * f->ke; return s->have_pos;
    case XY_NORTH: *v = (s->lat - f->lat) * f->kn; return s->have_pos;
    case XY_ALT:   *v = s->alt - f->alt; return s->have_pos;
    }
    return 0;
}

/* Widens lo..hi to round numbers and returns the spacing of the grid lines. */
static double xy_scale(double *lo, double *hi)
{
    if (*hi - *lo < 1e-9) { *lo -= 1; *hi += 1; }          /* a value that never changed */
    double rough = (*hi - *lo) / 5, mag = pow(10, floor(log10(rough))), m = rough / mag;
    double step = mag * (m <= 1 ? 1 : m <= 2 ? 2 : m <= 5 ? 5 : 10);
    *lo = floor(*lo / step + 1e-9) * step;
    *hi = ceil(*hi / step - 1e-9) * step;
    return step;
}

static void xy_number(char *t, size_t n, double v, double step)
{
    int decimals = step >= 1 ? 0 : (int)ceil(-log10(step) - 1e-9);
    if (fabs(v) < step / 1000) v = 0;                       /* no "-0" */
    snprintf(t, n, "%.*f", decimals, v);
}

static void draw_xy(gfx_t *cv, gfx_rect_t rc)
{
    const gfx_color_t text = TC(GFX_RGB(40, 40, 40), D_TEXT), grey = TC(GFX_RGB(117, 117, 117), GFX_RGB(160, 160, 160)),
                   rule = TC(GFX_RGB(228, 228, 228), GFX_RGB(68, 68, 68)), blue = TC(GFX_RGB(40, 110, 200), GFX_RGB(90, 165, 245)),
                   amber = TC(GFX_RGB(200, 105, 10), GFX_RGB(240, 160, 50));
    int xw = g_xy_x, yw = g_xy_y;
    char t[160];
    const hview_t *v = hv();

    gfx_font(cv, GFX_FONT_BOLD);
    gfx_text_color(cv, text);
    snprintf(t, sizeof t, "X-Y plot, last %s", ranges[g_range].name);
    gfx_text(cv, S(8), S(6), t, (int)strlen(t));
    gfx_font(cv, GFX_FONT_SMALL);

    /* east and north are measured from the typed reference, else from the average held */
    xy_frame_t f = { 0 };
    int fixes = 0;
    for (int i = 0; i < v->n; i++) {
        const sample_t *s = &v->s[i];
        if (s->have_pos) { f.lat += s->lat; f.lon += s->lon; f.alt += s->alt; fixes++; }
    }
    if (fixes) { f.lat /= fixes; f.lon /= fixes; f.alt /= fixes; }
    if (!hide_pos()) f.alt = 0;                             /* the height as it is; hidden: from its average */
    if (ref_on()) { f.lat = g_ref_lat; f.lon = g_ref_lon; }
    metres_per_degree(f.lat, &f.kn, &f.ke);
    f.now = (unsigned long long)v->end;
    const char *time_name;                                  /* time axis in seconds, minutes, hours or days */
    if (v->span < 120) { f.time_unit = 1; time_name = "seconds"; }
    else if (v->span < 7200) { f.time_unit = 60; time_name = "minutes"; }
    else if (v->span < 2 * 86400) { f.time_unit = 3600; time_name = "hours"; }
    else { f.time_unit = 86400; time_name = "days"; }

    double x0 = 0, x1 = 0, y0 = 0, y1 = 0, x, y;
    int n = 0;
    for (int i = 0; i < v->n; i++) {
        if (!xy_get(&v->s[i], xw, &f, &x) || !xy_get(&v->s[i], yw, &f, &y)) continue;
        if (!n || x < x0) x0 = x;
        if (!n || x > x1) x1 = x;
        if (!n || y < y0) y0 = y;
        if (!n || y > y1) y1 = y;
        n++;
    }

    if (xw == XY_TIME) { x0 = -v->span / f.time_unit; x1 = 0; }
    if (yw == XY_TIME) { y0 = -v->span / f.time_unit; y1 = 0; }
    int L = S(64), R = rc.right - S(24), T = S(46), B = rc.bottom - S(40);
    if (!n) {
        label(cv, L, (T + B) / 2, R, !v->n ? (g_ui.connected || g_hv_override ? "No history yet" : no_device()) :
              "No samples with both values yet", GFX_CENTER, text);
        return;
    }
    double xstep = xy_scale(&x0, &x1), ystep = xy_scale(&y0, &y1);
#define PX(q) (L + (int)lround(((q) - x0) / (x1 - x0) * (R - L)))
#define PY(q) (B - (int)lround(((q) - y0) / (y1 - y0) * (B - T)))

    gfx_pen(cv, GFX_SOLID, 1, rule);
    for (int k = 0; k <= (int)lround((x1 - x0) / xstep); k++) {
        double q = x0 + k * xstep;
        gfx_move_to(cv, PX(q), T); gfx_line_to(cv, PX(q), B + 1);
        xy_number(t, sizeof t, q, xstep);
        label(cv, PX(q) - S(40), B + S(4), PX(q) + S(40), t, GFX_CENTER, grey);
    }
    for (int k = 0; k <= (int)lround((y1 - y0) / ystep); k++) {
        double q = y0 + k * ystep;
        gfx_move_to(cv, L, PY(q)); gfx_line_to(cv, R + 1, PY(q));
        xy_number(t, sizeof t, q, ystep);
        label(cv, S(4), PY(q) - S(7), L - S(6), t, GFX_RIGHT, grey);
    }

    if (yw == XY_TIME) snprintf(t, sizeof t, "Y: Time, %s before now", time_name);
    else snprintf(t, sizeof t, "Y: %s, %s", xy_values[yw].name, yw == XY_ALT && hide_pos() ? "m from the average" : xy_values[yw].unit);
    label(cv, S(8), S(26), rc.right - S(70), t, GFX_LEFT, text);
    if (xw == XY_TIME) snprintf(t, sizeof t, "X: Time, %s before now", time_name);
    else snprintf(t, sizeof t, "X: %s, %s", xy_values[xw].name, xw == XY_ALT && hide_pos() ? "m from the average" : xy_values[xw].unit);
    label(cv, L, B + S(20), R, t, GFX_CENTER, text);
    snprintf(t, sizeof t, "%d samples%s", n, (xw == XY_EAST || xw == XY_NORTH || yw == XY_EAST || yw == XY_NORTH) ?
             (ref_on() ? ", metres from your reference" : ", metres from the average") : "");
    label(cv, L, S(26), R, t, GFX_RIGHT, grey);

    /* against time, join neighbouring samples; otherwise each sample is a dot */
    gfx_pen(cv, GFX_SOLID, S(2), blue);
    int joined = 0, lx = 0, ly = 0;
    unsigned last_utc = 0;
    for (int i = 0; i < v->n; i++) {
        const sample_t *s = &v->s[i];
        if (!xy_get(s, xw, &f, &x) || !xy_get(s, yw, &f, &y)) { joined = 0; continue; }
        int px = PX(x), py = PY(y);
        if (xw == XY_TIME) {
            if (joined && (long long)s->utc - (long long)last_utc <= 3LL * v->step) { gfx_move_to(cv, lx, ly); gfx_line_to(cv, px, py); }
            else pos_dot(cv, px, py, S(1), blue);
        } else
            pos_dot(cv, px, py, S(2), blue);
        joined = 1; lx = px; ly = py; last_utc = s->utc;
        gfx_pen(cv, GFX_SOLID, S(2), blue);
    }
    pos_dot(cv, lx, ly, S(4), amber);                       /* the newest of them */
#undef PX
#undef PY
}

/* A filled rectangle with a 1-unit edge just inside. */
static void box(gfx_t *cv, gfx_rect_t r, gfx_color_t inside, gfx_color_t edge)
{
    gfx_fill_rect(cv, r.left, r.top, r.right, r.bottom, inside);
    gfx_frame_rect(cv, r.left, r.top, r.right, r.bottom, edge);
}

static int g_by_net;                    /* satellite bars: coloured by network, not by used / tracked */

/* The legend line for network colours: only the networks in view. */
static void net_legend(gfx_t *cv, int x, int y, const gpsstate_t *g)
{
    for (int n = 0; n < GNSS_COUNT; n++) {
        int seen = 0;
        for (int i = 0; i < g->nsat && !seen; i++) seen = gnss_index(g->sat_sys[i]) == n;
        if (!seen) continue;
        char t[24];
        int len = n < GNSS_COUNT - 1 ? snprintf(t, sizeof t, "%c %s", gnss[n].sys, gnss[n].name)
                                     : snprintf(t, sizeof t, "%s", gnss[n].name);
        gfx_rect_t k = { x, y + S(3), x + S(10), y + S(13) };
        fill(cv, k.left, k.top, k.right, k.bottom, net_col(n));
        gfx_text(cv, k.right + S(4), y, t, len);
        int w = 0;
        gfx_text_size(cv, t, len, &w, NULL);
        x = k.right + S(4) + w + S(14);
    }
}

/* UTC times under a history graph that covers span seconds up to now (PC clock). The format follows
   the span: seconds, minutes, days, or months and years. */
static void time_axis(gfx_t *cv, int left, int right, int bottom, double span, gfx_color_t grey)
{
    static const char *const mon[12] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    const hview_t *v = hv();
    char t[64];
    for (int i = 0; i <= 4; i++) {
        int x = left + i * (right - left) / 4;
        time_t at = (time_t)(v->end - (long long)(span * (4 - i) / 4));
        const struct tm *g = gmtime(&at);
        if (!g) continue;
        if (span < 300) snprintf(t, sizeof t, "%02d:%02d:%02d", g->tm_hour, g->tm_min, g->tm_sec);
        else if (span < 2 * 86400) snprintf(t, sizeof t, "%02d:%02d", g->tm_hour, g->tm_min);
        else if (span < 20 * 86400) snprintf(t, sizeof t, "%02d %s %02d:%02d", g->tm_mday, mon[g->tm_mon], g->tm_hour, g->tm_min);
        else if (span < 400 * 86400) snprintf(t, sizeof t, "%02d %s %d", g->tm_mday, mon[g->tm_mon], 1900 + g->tm_year);
        else snprintf(t, sizeof t, "%s %d", mon[g->tm_mon], 1900 + g->tm_year);
        if (i == 4 && span < 20 * 86400) strcat(t, " UTC");
        if (i == 0) label(cv, x, bottom + S(3), x + S(90), t, GFX_LEFT, grey);
        else if (i == 4) label(cv, x - S(90), bottom + S(3), x, t, GFX_RIGHT, grey);
        else label(cv, x - S(45), bottom + S(3), x + S(45), t, GFX_CENTER, grey);
    }
}

/* Satellite visibility history: how many were seen (with a signal) and how many were active (used in
   the fix), over the recorded hour. Both are counts, so they share one scale. Active is a filled area
   and Seen a line, so the two differ by shape as well as colour. */
static void draw_vis(gfx_t *cv, gfx_rect_t rc)
{
    const gfx_color_t back = TC(GFX_RGB(255, 255, 255), GFX_RGB(40, 40, 40)), grey = TC(GFX_RGB(117, 117, 117), GFX_RGB(160, 160, 160)),
                   rule = TC(GFX_RGB(230, 230, 230), GFX_RGB(66, 66, 66)),
                   act = TC(GFX_RGB(125, 60, 190), GFX_RGB(165, 115, 240)), see = TC(GFX_RGB(0, 125, 175), GFX_RGB(70, 175, 225));
    const hview_t *v = hv();
    char t[96];
    gfx_font(cv, GFX_FONT_BOLD);
    gfx_text_color(cv, TC(GFX_RGB(40, 40, 40), D_TEXT));
    snprintf(t, sizeof t, "Satellite visibility history (seen vs active), last %s", ranges[g_range].name);
    gfx_text(cv, S(8), rc.top + S(6), t, (int)strlen(t));
    gfx_font(cv, GFX_FONT_SMALL);

    int left = S(34), right = rc.right - S(12), top = rc.top + S(46), bottom = rc.bottom - S(18);
    double span = v->span;

    float most = 0, last_seen = -1, last_used = -1;
    for (int i = 0; i < v->n; i++) {
        const sample_t *s = &v->s[i];
        if (s->seen > most) most = s->seen;
        if (s->used > most) most = s->used;
        if (s->seen >= 0) last_seen = s->seen;
        if (s->used >= 0) last_used = s->used;
    }
    int peak = (int)ceilf(most), step = 1, ymax;
    if (peak < 4) peak = 4;
    for (int i = 0, ladder[] = { 1, 2, 5, 10, 20, 50, 100 }; i < 7; i++) {   /* at most six grid steps */
        step = ladder[i];
        if ((peak + step - 1) / step <= 6) break;
    }
    ymax = (peak + step - 1) / step * step;
    if (ymax < 2 * step) ymax = 2 * step;

    /* key, with the latest counts */
    int ky = rc.top + S(26);
    gfx_rect_t k = { S(8), ky + S(3), S(18), ky + S(13) };
    fill(cv, k.left, k.top, k.right, k.bottom, act);
    if (last_used >= 0) snprintf(t, sizeof t, "Sats active (used): %.0f", last_used);
    else snprintf(t, sizeof t, "Sats active (used)");
    label(cv, S(22), ky, S(200), t, GFX_LEFT, grey);
    fill(cv, S(206), ky + S(7), S(220), ky + S(9), see);
    if (last_seen >= 0) snprintf(t, sizeof t, "Sats seen: %.0f", last_seen);
    else snprintf(t, sizeof t, "Sats seen");
    label(cv, S(224), ky, S(380), t, GFX_LEFT, grey);

    for (int val = 0; val <= ymax; val += step) {
        int y = bottom - val * (bottom - top) / ymax;
        fill(cv, left, y, right, y + 1, rule);
        snprintf(t, sizeof t, "%d", val);
        label(cv, 0, y - S(7), left - S(5), t, GFX_RIGHT, grey);
    }
    time_axis(cv, left, right, bottom, span, grey);

    if (!v->n) {
        label(cv, left, (top + bottom) / 2 - S(7), right, "No history yet", GFX_CENTER, grey);
        return;
    }
#define VX(q) (right - (int)((double)(v->end - (long long)(q)->utc) / span * (right - left)))
#define VY(val) (bottom - (int)((val) * (bottom - top) / ymax))
    static trace_t tu, ts;
    tu.cv = ts.cv = cv; tu.c = act; ts.c = see; tu.n = ts.n = 0;
    static gfx_point_t ap[VIEW_MAX + 16];                 /* the area under "used", one polygon per unbroken run */
    int an = 0;
    const sample_t *prev = NULL;
    for (int i = 0; i <= v->n; i++) {
        const sample_t *s = i < v->n ? &v->s[i] : NULL;
        if (s && (double)(v->end - (long long)s->utc) > span) continue;
        int joined = s && prev && (long long)s->utc - (long long)prev->utc <= 3LL * v->step;   /* no joining across gaps */
        if (an && !(joined && s->used >= 0 && prev->used >= 0)) {       /* the run ends: close it on the axis */
            ap[an].x = ap[an - 1].x + 1; ap[an].y = ap[an - 1].y; an++;
            ap[an].x = ap[an - 1].x; ap[an].y = bottom; an++;
            ap[an].x = ap[0].x; ap[an].y = bottom; an++;
            gfx_brush(cv, blend(act, back, 35));
            gfx_no_pen(cv);
            gfx_polygon(cv, ap, an);
            an = 0;
        }
        if (!s) break;
        if (joined) {
            int x0 = VX(prev), x1 = VX(s);
            if (s->used >= 0 && prev->used >= 0) {
                if (!an) { ap[0].x = x0; ap[0].y = VY(prev->used); an = 1; }
                ap[an].x = x1; ap[an].y = VY(s->used); an++;
                trace_seg(&tu, x0, VY(prev->used), x1, VY(s->used));
            }
            if (s->seen >= 0 && prev->seen >= 0) trace_seg(&ts, x0, VY(prev->seen), x1, VY(s->seen));
        }
        prev = s;
    }
#undef VX
#undef VY
    trace_flush(&tu);                               /* both lines on top of the area */
    trace_flush(&ts);
}

/* Satellite SNR by constellation: the average C/N0 of each network's tracked satellites over the
   recorded hour, in the same network colours as the sky plot. Each line ends in the network's letter,
   so identity does not rest on colour alone. */
static void draw_snr(gfx_t *cv, gfx_rect_t rc)
{
    const gfx_color_t grey = TC(GFX_RGB(117, 117, 117), GFX_RGB(160, 160, 160)), rule = TC(GFX_RGB(230, 230, 230), GFX_RGB(66, 66, 66)),
                   back = TC(GFX_RGB(255, 255, 255), GFX_RGB(40, 40, 40));
    gfx_color_t col[GNSS_COUNT];
    for (int n = 0; n < GNSS_COUNT; n++)
        col[n] = net_col(n);
    const hview_t *v = hv();
    char t[96];
    gfx_font(cv, GFX_FONT_BOLD);
    gfx_text_color(cv, TC(GFX_RGB(40, 40, 40), D_TEXT));
    snprintf(t, sizeof t, "Satellite SNR by constellation (average C/N0 dBHz), last %s", ranges[g_range].name);
    gfx_text(cv, S(8), rc.top + S(6), t, (int)strlen(t));
    gfx_font(cv, GFX_FONT_SMALL);

    int left = S(34), right = rc.right - S(24), top = rc.top + S(46), bottom = rc.bottom - S(18);
    double span = v->span;

    int have[GNSS_COUNT] = { 0 };
    float most = 0, latest[GNSS_COUNT] = { 0 };
    for (int i = 0; i < v->n; i++) {
        const sample_t *s = &v->s[i];
        for (int n = 0; n < GNSS_COUNT; n++) {
            if (s->sys_cno[n] > 0) have[n] = 1;
            if (s->sys_cno[n] > most) most = s->sys_cno[n];
            if (s->sys_cno[n] > 0) latest[n] = s->sys_cno[n];
        }
    }
    int ymax = most <= 40 ? 40 : most <= 50 ? 50 : 60;

    /* key: the networks in the recorded history, with their latest averages */
    int x = S(8), ky = rc.top + S(26);
    for (int n = 0; n < GNSS_COUNT; n++) {
        if (!have[n]) continue;
        if (latest[n] > 0) snprintf(t, sizeof t, "%s %.0f", gnss[n].name, latest[n]);
        else snprintf(t, sizeof t, "%s", gnss[n].name);
        fill(cv, x, ky + S(7), x + S(12), ky + S(9), col[n]);
        int w = 0;
        gfx_text_size(cv, t, (int)strlen(t), &w, NULL);
        label(cv, x + S(16), ky, x + S(16) + w + S(2), t, GFX_LEFT, grey);
        x += S(16) + w + S(14);
    }

    for (int val = 0; val <= ymax; val += 10) {
        int y = bottom - val * (bottom - top) / ymax;
        fill(cv, left, y, right, y + 1, rule);
        snprintf(t, sizeof t, "%d", val);
        label(cv, 0, y - S(7), left - S(5), t, GFX_RIGHT, grey);
    }
    time_axis(cv, left, right, bottom, span, grey);

    if (!v->n) {
        label(cv, left, (top + bottom) / 2 - S(7), right, "No history yet", GFX_CENTER, grey);
        return;
    }
#define NX(q) (right - (int)((double)(v->end - (long long)(q)->utc) / span * (right - left)))
#define NY(val) (bottom - (int)((val) * (bottom - top) / ymax))
    int taken[GNSS_COUNT], ntaken = 0;                         /* end letters already placed */
    for (int n = 0; n < GNSS_COUNT; n++) {
        if (!have[n]) continue;
        const sample_t *prev = NULL;
        int endy = -1;
        static trace_t tr;
        tr.cv = cv; tr.c = col[n]; tr.n = 0;
        for (int i = 0; i < v->n; i++) {
            const sample_t *s = &v->s[i];
            if ((double)(v->end - (long long)s->utc) > span) continue;
            if (prev && (long long)s->utc - (long long)prev->utc <= 3LL * v->step && s->sys_cno[n] > 0 && prev->sys_cno[n] > 0)
                trace_seg(&tr, NX(prev), NY(prev->sys_cno[n]), NX(s), NY(s->sys_cno[n]));
            if (s->sys_cno[n] > 0) endy = NY(s->sys_cno[n]);
            prev = s;
        }
        trace_flush(&tr);
        if (endy < 0 || latest[n] <= 0) continue;
        int y = endy - S(7);
        for (int tries = 0; tries < GNSS_COUNT; tries++)       /* move down past a letter in the same place */
            for (int j = 0; j < ntaken; j++)
                if (abs(y - taken[j]) < S(11)) y = taken[j] + S(11);
        taken[ntaken++] = y;
        snprintf(t, sizeof t, "%c", gnss[n].sys);
        label(cv, right + S(5), y, rc.right - S(2), t, GFX_LEFT, gfx_readable(col[n], back));
    }
#undef NX
#undef NY
}
