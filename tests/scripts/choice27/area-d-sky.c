/*
 * area-d-sky.c DIR - checks of sky.bin (../../../gui/charts-sky.c) and of the plots with a hidden position; built and run by
 * area-d.sh. It includes the GTK app's source for all the chart code needs, but starts no app and opens no window or
 * device. DIR must be empty; it also gets pos-shown.png and pos-hidden.png to look at.
 */
#define main app_main
#include "../../../gui/gtk/lbe-mini-gpsdo-control-gtk.c"
#undef main

static int bad;
#define OK(c) do { if (!(c)) { bad++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)
static char file[1200], badfile[1200];

static int there(const char *p) { FILE *f = fopen(p, "rb"); if (f) fclose(f); return f != NULL; }
static size_t get(unsigned char *b) { FILE *f = fopen(file, "rb"); size_t n = f ? fread(b, 1, SKY_SIZE + 9, f) : 0; if (f) fclose(f); return n; }
static void put(const unsigned char *b, size_t n) { FILE *f = fopen(file, "wb"); fwrite(b, 1, n, f); fclose(f); }
static void forget(void) { trails_clear(); g_sky_file = SKY_UNREAD; }
static int cells(void) { int n = 0; for (int a = 0; a < CELL_AZ; a++) for (int e = 0; e < CELL_EL; e++) n += (int)g_cell[a][e].n; return n; }

static void image(const char *dir, const char *name)
{
    char p[1300];
    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1400, 420);
    cairo_t *cr = cairo_create(s);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_paint(cr);
    gfx_t cv;
    gfx_cairo_begin(&cv, cr, g_fonts);
    gfx_rect_t rc = { 0, 0, 700, 420 };
    g_pos_heat = 0;
    draw_pos(&cv, rc);
    gfx_cairo_end(&cv);
    cairo_translate(cr, 700, 0);
    gfx_cairo_begin(&cv, cr, g_fonts);
    draw_xy(&cv, rc);
    gfx_cairo_end(&cv);
    snprintf(p, sizeof p, "%s/%s", dir, name);
    cairo_surface_write_to_png(s, p);
    cairo_destroy(cr);
    cairo_surface_destroy(s);
}

int main(int argc, char **argv)
{
    if (argc < 2) return 2;
    const char *dir = argv[1];
    static unsigned char b[SKY_SIZE + 9], c[SKY_SIZE + 9];
    static trail_t before[TRAIL_SATS];
    static cell_t cell[CELL_AZ][CELL_EL];
    snprintf(file, sizeof file, "%s/sky.bin", dir);
    snprintf(badfile, sizeof badfile, "%s/sky.bin.bad", dir);

    /* nothing there, an unwritable place, no folder */
    OK(!sky_read(dir) && g_sky_file == SKY_READ);
    sky_keep("", 1, 1);
    sky_keep(dir, 0, 1); OK(!there(file));
    sky_keep(dir, 1, 0); OK(!there(file));                    /* the first save comes after five minutes */

    /* a full map: 128 trails of 360 points, the newest 5 s old, one of them old */
    DWORD now = GetTickCount();
    for (int i = 0; i < TRAIL_SATS; i++) {
        trail_t *t = &g_trail[i];
        t->sys = "GREB"[i % 4]; t->id = i; t->n = TRAIL_MAX; t->head = 7; t->seen = now - 5000;
        for (int k = 0; k < TRAIL_MAX; k++) {
            tpoint_t *q = &t->p[(7 + k) % TRAIL_MAX];
            q->az = (short)k; q->el = (signed char)(k % 91); q->cno = (unsigned char)(k % 50); q->brk = k == 100; q->t = now - (DWORD)(TRAIL_MAX - k) * 5000;
        }
    }
    g_trail[3].seen = now - TRAIL_KEEP - 60000;
    for (int a = 0; a < CELL_AZ; a++) for (int e = 0; e < CELL_EL; e++) { cell_t *q = &g_cell[a][e]; q->n = (unsigned)(a + e); q->clear = (unsigned)e; q->cno = 31.7 * q->n; }
    memcpy(before, g_trail, sizeof before);
    memcpy(cell, g_cell, sizeof cell);
    OK(!sky_save(dir));
    size_t n = get(b);
    printf("full file: %u bytes, largest possible %u\n", (unsigned)n, (unsigned)SKY_SIZE);
    OK(n > 400000 && n <= SKY_SIZE);
    forget();
    OK(sky_read(dir) && !memcmp(cell, g_cell, sizeof cell));
    int found = 0;
    for (int i = 0; i < TRAIL_SATS; i++) {
        const trail_t *t = &g_trail[i];
        if (!t->n) continue;
        const trail_t *o = &before[t->id];
        found++;
        OK(t->sys == o->sys && t->n == TRAIL_MAX && t->id != 3);
        for (int k = 0; k < t->n && !bad; k++) {
            const tpoint_t *p = &t->p[(t->head + TRAIL_MAX - t->n + k) % TRAIL_MAX], *q = &o->p[(7 + k) % TRAIL_MAX];
            OK(p->az == q->az && p->el == q->el && p->cno == q->cno && p->brk == (q->brk || !k) && abs((int)(p->t - q->t)) <= 2100);
        }
    }
    OK(found == TRAIL_SATS - 1);

    /* the live code goes on behind it: a new satellite message continues a trail, after two minutes with a gap */
    g_ui.connected = 1; g_ui.g.nsky = 1; g_ui.g.have_pvt = 1; g_ui.g.fix = 3;
    g_ui.g.sky[0].sys = 'G'; g_ui.g.sky[0].id = 0; g_ui.g.sky[0].el = 40; g_ui.g.sky[0].az = 200; g_ui.g.sky[0].cno = 44;
    g_ui.g.sat_tick = GetTickCount();
    int was = cells();
    trail_collect();
    OK(cells() == was + 1);
    const trail_t *t0 = NULL;
    for (int i = 0; i < TRAIL_SATS; i++) if (g_trail[i].n && g_trail[i].sys == 'G' && !g_trail[i].id) t0 = &g_trail[i];
    OK(t0 && t0->p[(t0->head + TRAIL_MAX - 1) % TRAIL_MAX].az == 200 && !t0->p[(t0->head + TRAIL_MAX - 1) % TRAIL_MAX].brk);

    /* read late ("Keep history" switched on): the file is added to what this run has seen */
    forget();
    g_cell[0][1].n = 5; g_cell[0][1].cno = 100;
    OK(!sky_save(dir) && g_cell[0][1].n == 6 && cells() == was + 5);

    /* damaged in every way: nothing changes in the map, and the first save keeps the file as .bad */
    n = get(b);
    const size_t cut[] = { 0, 1, 23, 24, 5000, n - 1 };
    for (int i = 0; i < 6; i++) { forget(); put(b, cut[i]); OK(!sky_read(dir) && g_sky_file == SKY_BROKEN && !cells()); }
    for (size_t at = 0; at < n; at += at < 30 ? 1 : 4999) { memcpy(c, b, n); c[at] ^= 0x10; forget(); put(c, n); OK(!sky_read(dir) && !cells()); }
    memcpy(c, b, n); c[n] = 0; forget(); put(c, n + 1); OK(!sky_read(dir) && !cells());
    /* a good checksum over impossible values */
    memcpy(c, b, n); c[SKY_HEAD + 4] = 255; sky_put_le(c + 20, sky_crc(c + SKY_HEAD, n - SKY_HEAD), 4);
    forget(); put(c, n); OK(!sky_read(dir) && !cells());
    memcpy(c, b, n); sky_put_le(c + SKY_HEAD + CELL_AZ * CELL_EL * 16, 129, 4); sky_put_le(c + 20, sky_crc(c + SKY_HEAD, n - SKY_HEAD), 4);
    forget(); put(c, n); OK(!sky_read(dir) && !cells());
    OK(there(file) && !there(badfile));                        /* reading alone renames nothing */
    OK(!sky_save(dir) && there(badfile) && there(file));
    forget(); OK(sky_read(dir) && !cells());

    /* a computer clock that was set back an hour: the cells stay, no trail from the future */
    for (int k = 0; k < 2; k++) {
        size_t at = SKY_HEAD + CELL_AZ * CELL_EL * 16 + 4 + 5;
        memcpy(c, b, n);
        const unsigned char *p = c + at;
        uint64_t seen = sky_get(&p, 8);
        sky_put_le(c + at, seen + (k ? 3600 : 0), 8);
        sky_put_le(c + 20, sky_crc(c + SKY_HEAD, n - SKY_HEAD), 4);
        forget(); put(c, n); OK(sky_read(dir) && cells());
        int m = 0;
        for (int i = 0; i < TRAIL_SATS; i++) m += g_trail[i].n > 0;
        OK(m == TRAIL_SATS - 1 - k);
    }

    /* the clear button may remove the file also while "Keep history" is off; an export or a second copy may not */
    snprintf(g_hist_dir, sizeof g_hist_dir, "%s", dir); g_hist_owner = 1; g_keep_hist = 0; OK(sky_may());
    g_hist_readonly = 1; OK(!sky_may()); g_hist_readonly = 0; g_hist_owner = 0; OK(!sky_may()); g_keep_hist = 1; g_hist_dir[0] = 0;
    /* clearing: only the memory without the right to write, else the file too */
    sky_clear(dir, 0); OK(there(file) && !cells());
    sky_clear(dir, 1); OK(!there(file));
    /* something that is no file under that name is left alone */
    OK(!plat_make_dirs(file)); forget(); OK(!sky_read(dir) && g_sky_file == SKY_LOCKED && sky_save(dir) == 1);

    /* the hidden position */
    xy_frame_t f = { .alt = 46, .kn = 1, .ke = 1, .time_unit = 1 };
    sample_t s = { .have_pos = 1, .alt = 47.5f };
    double v;
    OK(xy_get(&s, XY_ALT, &f, &v) && v == 1.5);
    g_ref_set = 1; g_ref_lat = 51.4779; g_ref_lon = -0.0015;
    OK(ref_on()); g_hide_pos = 1; OK(!ref_on()); g_hide_pos = 0;
    static const struct { int px, weight; } fs[GFX_FONTS] = { { 12, 400 }, { 12, 600 }, { 11, 400 }, { 20, 600 } };
    for (int k = 0; k < GFX_FONTS; k++) {
        g_fonts[k] = pango_font_description_from_string("Segoe UI");
        pango_font_description_set_absolute_size(g_fonts[k], fs[k].px * PANGO_SCALE);
        pango_font_description_set_weight(g_fonts[k], (PangoWeight)fs[k].weight);
    }
    hist_alloc();
    hist_demo(0.01);
    for (int i = 0; i < 300; i++) { fixpos_t *q = &g_pos[g_pos_n++]; q->lat = 51.4779 + 3e-6 * demo_noise(i); q->lon = -0.0015 + 3e-6 * demo_noise(i + 999); q->alt = 46 + demo_noise(i + 77); }
    g_pos_next = g_pos_n;
    image(dir, "pos-shown.png");
    g_hide_pos = 1;
    image(dir, "pos-hidden.png");
    printf(bad ? "FAIL sky (%d)\n" : "PASS sky\n", bad);
    return bad != 0;
}
