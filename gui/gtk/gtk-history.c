/*
 * gtk-history.c - the GTK app's history file, recording (Record log...) and the CSV and PDF exports
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../../license.txt)
 *
 * Part of lbe-mini-gpsdo-control-gtk.c (#included there, not compiled on its own). Phase 8.
 *
 * history.bin is the Windows app's own format (hist_head_t, then per tier: step, count, a running average,
 * the samples), little-endian with the same structure sizes on x64 and arm64 (the static asserts of the
 * core and charts-history.c), so a file copied from Windows loads on the Pi. It lives in
 * <user data dir>/lbe-mini-gpsdo-control (XDG_DATA_HOME, normally ~/.local/share; the Windows test build:
 * %LOCALAPPDATA%\lbe-mini-gpsdo-control-gtk, never the Windows app's folder), or --history-dir. The
 * simulator saves nothing unless --history-dir is given. The code is shared with the background service
 * (../../core/lbe-mini-gpsdo-control-histfile.c). One program writes a folder: on Linux the one
 * holding an flock() on history.lock in it; on Windows the one holding the Windows app's own
 * named mutex for that folder (so the two apps never both write one folder). The others only read.
 * A file that is there but was not read (it cannot be opened, or "Keep history" was off) is never written over: hist_load().
 * Beside a service that keeps a history the graphs show that one, which comes through the control channel,
 * and this app writes nothing (hist_turn(), hist_take()).
 * Saved every 5 minutes and at the end, through a temporary file renamed over the old one; a file that
 * cannot be read whole is kept as history-YYYYMMDD-HHMMSS.bad. The PDF export draws the Windows app's
 * three A4 pages with cairo (cairo_pdf_surface), with the same painters.
 */
#include "../../core/lbe-mini-gpsdo-control-histfile.c"      /* hist_sample(), hist_pack(), hist_read(), hist_write() */

#define HIDDEN_CSV "The position is hidden, so the file does not contain it."

static char g_hist_dir[1024];             /* empty = not saved */
static int g_keep_hist = 1, g_hist_owner, g_hist_readonly;      /* readonly: an export, or the file must not be written over */
static int g_hist_unread;                 /* this copy may write the file, but has not read it: "Keep history" was off */
static char g_hist_note[2600];            /* why the saved history could not be read, for the terminal */
static void *g_hist_lock;                 /* the right to write g_hist_dir (plat_dir_lock); taken and given back by the main thread */
static int g_hist_given;                  /* the service may want that folder: the right was given up while it has the device */
static char g_hist_of[192];               /* whose samples the graphs have, once a service's history has come */
static int g_hist_service;                /* the graphs show the service's history: never saved here */

/* The saved history into the graphs, with this app's own newer samples behind it. Once this copy has the right to
   write the folder it must come before the first hist_save(). */
static void hist_load(void)
{
    g_hist_unread = !g_keep_hist;
    g_hist_note[0] = 0;
    if (g_keep_hist && hist_read(g_hist_dir, g_hist_owner, g_hist_note, sizeof g_hist_note) >= 2)
        g_hist_readonly = 1;
}

static int hist_save(void)
{
    if (!g_hist_dir[0] || !g_keep_hist || !g_hist_owner || g_hist_readonly || g_hist_unread) return 0;
    size_t n;
    BYTE *b = hist_pack(&n);
    int bad = !b || hist_write(g_hist_dir, b, n);
    free(b);
    return bad;
}

/* Where the history lives, and whether this copy writes it. An export only reads, and never locks. */
static void hist_open(const char *dir_arg)
{
    hist_alloc();
    if (dir_arg && *dir_arg) {
        snprintf(g_hist_dir, sizeof g_hist_dir, "%s", dir_arg);
        size_t n = strlen(g_hist_dir);
        while (n > 3 && (g_hist_dir[n - 1] == '\\' || g_hist_dir[n - 1] == '/')) g_hist_dir[--n] = 0;
    } else if (!g_sim) {
        char *d = g_build_filename(g_get_user_data_dir(), CONF_DIR, NULL);
        snprintf(g_hist_dir, sizeof g_hist_dir, "%s", d);
        g_free(d);
    } else
        return;
    if (!g_hist_readonly) {
        plat_make_dirs(g_hist_dir);
        g_hist_owner = plat_dir_lock(g_hist_dir, &g_hist_lock) == 1;
    }
    hist_load();
}

/* sky.bin goes with history.bin, in the same folder. A service writes no sky.bin, so while it has taken the folder over
   (g_hist_given) this copy goes on saving its own. It saves while "Keep history" is on; the clear button always clears. */
static int sky_may(void)
{
    return g_hist_dir[0] && (g_hist_owner || g_hist_given) && !g_hist_readonly;
}

static void hist_close(void)
{
    plat_dir_unlock(g_hist_lock);
    g_hist_lock = NULL;
}

/* Who writes the history file, once this app's part has changed. A background service of this user keeps its
   history in the same folder, so while a service has the device this copy saves what it has and lets go of the
   folder; when the app records for itself again it takes the folder back and reads the file, which the service may
   have written meanwhile, adding its own newer samples. */
static void hist_turn(void)
{
    static uint32_t tried;
    if (g_ui.in_use == 'S' || (g_ui.via && g_ui.their_hist)) {
        if (g_hist_lock) {
            hist_save();
            plat_dir_unlock(g_hist_lock);
            g_hist_lock = NULL;
        }
        g_hist_owner = 0;
        g_hist_given = 1;
        return;
    }
    if (!g_ui.connected) return;
    if (g_hist_service) {                       /* the graphs go on from here, whoever writes the folder now */
        g_hist_service = 0;
        conf_note();
    }
    if (!g_hist_given || !g_hist_dir[0] || g_hist_readonly || plat_tick_ms() - tried < 1000) return;
    tried = plat_tick_ms();
    char owner[192];                            /* a service can have several devices: this folder's history may be another one's */
    if (history_owner(owner, sizeof owner, g_hist_dir) && strcasecmp(owner, g_ui.info.serial)) return;
    if (plat_dir_lock(g_hist_dir, &g_hist_lock) != 1) return;           /* another copy, or the service is still ending */
    g_hist_owner = 1;
    g_hist_given = 0;
    hist_load();
    if (g_hist_note[0]) term_text(TK_ERR, g_hist_note);
    conf_note();
    charts_refresh();
}

/* For the tests (GPSDO_GTK_HISTORY_DUMP=FILE): the history as it came from the service, and FILE.end at the end. */
static void hist_dump(const char *tail, const BYTE *b, size_t n)
{
    const char *name = getenv("GPSDO_GTK_HISTORY_DUMP");
    char path[1200];
    if (!name || !*name) return;
    snprintf(path, sizeof path, "%s%s", name, tail);
    FILE *f = plat_fopen(path, "wb");
    if (!f) return;
    fwrite(b, 1, n, f);
    fclose(f);
}

/* The service's history has come (the worker leaves it in g_hist_in): it takes the place of this app's in the graphs. */
static void hist_take(void)
{
    g_mutex_lock(&g_cs);
    BYTE *b = g_hist_in;
    size_t n = g_hist_in_len;
    g_hist_in = NULL;
    g_mutex_unlock(&g_cs);
    if (!b) return;
    hist_turn();                                /* this app's own is saved first */
    hist_dump("", b, n);
    if (*g_hist_of && strcmp(g_hist_of, g_ui.info.serial)) hist_reset();          /* this app's samples are those of another device */
    snprintf(g_hist_of, sizeof g_hist_of, "%s", g_ui.info.serial);
    int kept = hist_replace(b, n);
    free(b);
    if (kept >= 0 && !g_hist_service) term_text(TK_ERR, kept ? "The history from the service could not be read in full: the graphs show a part of it.\n"
                                          : "The history from the service could not be read: the graphs show only the last hour at most.\n");
    g_hist_service = 1;
    conf_note();
    charts_refresh();
}

static void hist_clear_all(void)
{
    hist_reset();
    if (g_hist_dir[0] && g_hist_owner) {
        char path[1200];
        hist_path(path, sizeof path, g_hist_dir, "history.bin");
        plat_file_remove(path);
    }
}

/* ------------------------------------------------------------------ */
/* Record log...: a CSV row a second while recording                    */
/* ------------------------------------------------------------------ */

static FILE *g_rec;
static int g_rec_rows;
static char g_rec_path[1024];

static void record_label(void)
{
    char t[64] = "";
    if (g_rec) snprintf(t, sizeof t, "Rec: %d rows", g_rec_rows);
    if (g_rec_label) set_label(g_rec_label, t);
}

static void record_stop(void)
{
    if (!g_rec) return;
    char t[1100];
    snprintf(t, sizeof t, "Recording stopped: %d rows in %s\n", g_rec_rows, g_rec_path);
    fclose(g_rec);
    g_rec = NULL;
    if (!g_closed) {
        term_text(TK_DIM, t);
        gtk_button_set_label(GTK_BUTTON(g_record), "Record log...");
        record_label();
    }
}

static void record_start(const char *path)
{
    char t[1200];
    record_stop();
    g_rec = log_open(path);
    if (!g_rec) {
        snprintf(t, sizeof t, "Cannot write %s:\n%s.", path, log_why);
        message("Record log", t);
        return;
    }
    snprintf(g_rec_path, sizeof g_rec_path, "%s", path);
    g_rec_rows = 0;
    snprintf(t, sizeof t, "Recording to %s\n", path);
    term_text(TK_DIM, t);
    gtk_button_set_label(GTK_BUTTON(g_record), "Stop recording");
    record_label();
}

static void record_row(void)
{
    if (!g_rec) return;
    if (log_row(g_rec, g_ui.flags, g_ui.losses, &g_ui.g, g_ho_s)) {
        record_stop();
        message("Record log", "Writing the log failed. Recording has stopped.");
    } else {
        g_rec_rows++;
        record_label();
    }
}

static void record_done(GObject *src, GAsyncResult *res, gpointer p)
{
    (void)p;
    GFile *f = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(src), res, NULL);
    if (!f) return;
    char *path = g_file_get_path(f);
    g_object_unref(f);
    if (path) record_start(path);
    g_free(path);
}

static void on_record(GtkButton *b, gpointer u)
{
    (void)b; (void)u;
    if (g_rec) { record_stop(); return; }
    char name[1024];
    log_default_name(name, sizeof name);
    char *base = g_path_get_basename(name);
    GtkFileDialog *d = gtk_file_dialog_new();
    gtk_file_dialog_set_title(d, "Record log (an existing file is added to)");
    GListModel *fl = filters("CSV files (*.csv)", "*.csv");
    gtk_file_dialog_set_filters(d, fl);
    g_object_unref(fl);
    gtk_file_dialog_set_initial_name(d, base);
    g_free(base);
    gtk_file_dialog_save(d, GTK_WINDOW(g_win), NULL, record_done, NULL);
    g_object_unref(d);
}

/* ------------------------------------------------------------------ */
/* Export PDF: the Windows app's three A4 pages, drawn with cairo        */
/* ------------------------------------------------------------------ */

/* One framed chart on the page, ly chart units down, h high, 1000 wide. */
static void pdf_block(gfx_t *g, int ly, int h, painter_t draw)
{
    int saved = gfx_save(g);
    gfx_cairo_place(g, 0, ly, 1);
    gfx_fill_rect(g, 0, 0, 1000, h, GFX_RGB(255, 255, 255));
    gfx_frame_rect(g, 0, 0, 1000, h, GFX_RGB(200, 200, 200));
    gfx_clip(g, 0, 0, 1000, h);
    draw(g, (gfx_rect_t){ 0, 0, 1000, h });
    gfx_restore(g, saved);
}

static void pdf_text(gfx_t *g, int font, gfx_color_t c, int y, const char *s)
{
    gfx_font(g, font);
    gfx_text_color(g, c);
    gfx_text(g, 0, y, s, (int)strlen(s));
}

static void pdf_footer(gfx_t *g, int H, int page, int pages)
{
    char t[160], when[40];
    time_t now = (time_t)hist_utc();
    strftime(when, sizeof when, "%d %b %Y %H:%M", gmtime(&now));
    snprintf(t, sizeof t, "Made %s UTC by LBE-Mini GPSDO Control " MINIGPS_VERSION ".  Page %d of %d.", when, page, pages);
    pdf_text(g, GFX_FONT_SMALL, GFX_RGB(117, 117, 117), H - S(14), t);
}

/* Writes the history of the chosen range as an A4 PDF. 0 = success, else err says why. */
static int export_pdf(const char *path, unsigned secs, char *err, size_t errn)
{
    const double pw = 595.2756, ph = 841.8898, m = 14 / 25.4 * 72;   /* A4 in points, 14 mm margins */
    cairo_surface_t *s = cairo_pdf_surface_create(path, pw, ph);
    if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) {
        snprintf(err, errn, "Cannot write %s.", path);
        cairo_surface_destroy(s);
        return 1;
    }
    cairo_pdf_surface_set_metadata(s, CAIRO_PDF_METADATA_TITLE, "LBE-Mini GPSDO Control history");
    cairo_pdf_surface_set_metadata(s, CAIRO_PDF_METADATA_CREATOR, "LBE-Mini GPSDO Control " MINIGPS_VERSION);
    cairo_t *cr = cairo_create(s);
    double zoom = (pw - 2 * m) / 1000.0;
    int H = (int)((ph - 2 * m) / zoom);                                 /* page height in chart units */
    int was_dark = g_dark, was_blue = g_blue, was_black = g_black, was_inset = g_inset;
    g_dark = g_blue = g_black = 0;                                      /* paper is white */
    g_inset = 0;
    hview_t pv = { 0 };
    hview_build(&pv, secs);
    g_hv_override = &pv;
    report_t rep;
    report_stats(&rep, secs);
    char lines[8][220];
    int nlines = report_lines(&rep, secs, lines);
    const gfx_color_t ink = GFX_RGB(30, 30, 30), dim = GFX_RGB(100, 100, 100);
    static const char *const xy_notes[] = {
        "About this report",
        "All times are UTC, from this computer's clock. The graphs use the same time range as the app.",
        "Older data is averaged: 1 second for the last hour, 10 seconds for a day, 5 minutes for 30 days, 1 hour beyond.",
        "GPS, PLL and holdover times are exact seconds, added up over each period.",
        "The X-Y plot shows the two values chosen in the app. Latitude and longitude are not part of this report." };
    static const char *const stab_notes[] = {
        "About these figures",
        "The table always covers the last 24 hours, 7 days, 30 days, 1 year and 5 years, whatever range the app shows.",
        "A loss is counted when GPS signal goes; the longest loss is measured to the step of the averages it is read from.",
        "Allan deviation and the drift histogram use the range chosen in the app. They come from the receiver's clock drift,",
        "which compares the receiver's own oscillator with GPS. They do not measure the output signal of the device." };
    for (int page = 1; page <= 3; page++) {
        gfx_t g;
        gfx_cairo_begin(&g, cr, g_fonts);
        int saved = gfx_save(&g);
        gfx_cairo_place(&g, m, m, zoom);
        if (page == 1) {
            pdf_text(&g, GFX_FONT_TITLE, ink, 0, "LBE-Mini GPSDO Control: history report");
            for (int i = 0; i < nlines; i++) pdf_text(&g, GFX_FONT_UI, i < 2 ? ink : dim, S(34) + i * S(16), lines[i]);
            int y = S(34) + nlines * S(16) + S(10), gap = S(10);
            int rem = H - y - S(28) - 2 * gap;
            int h1 = rem * 38 / 100, h2 = rem * 31 / 100, h3 = rem - h1 - h2;
            pdf_block(&g, y, h1, draw_history);
            y += h1 + gap;
            pdf_block(&g, y, h2, draw_vis);
            y += h2 + gap;
            pdf_block(&g, y, h3, draw_snr);
        } else {
            pdf_text(&g, GFX_FONT_TITLE, ink, 0, page == 2 ? "X-Y plot" : "Stability and reliability");
            int ch = page == 2 ? H * 46 / 100 : H * 62 / 100;
            pdf_block(&g, S(34), ch, page == 2 ? draw_xy : draw_stab);
            int y = S(34) + ch + S(16);
            const char *const *notes = page == 2 ? xy_notes : stab_notes;
            for (int i = 0; i < 5; i++) pdf_text(&g, i ? GFX_FONT_SMALL : GFX_FONT_UI, i ? dim : ink, y + (i ? S(8) : 0) + i * S(15), notes[i]);
        }
        pdf_footer(&g, H, page, 3);
        gfx_restore(&g, saved);
        gfx_cairo_end(&g);
        cairo_show_page(cr);
    }
    cairo_destroy(cr);
    cairo_surface_finish(s);
    int rc = cairo_surface_status(s) != CAIRO_STATUS_SUCCESS;
    cairo_surface_destroy(s);
    g_hv_override = NULL;
    free(pv.s);
    g_dark = was_dark; g_blue = was_blue; g_black = was_black; g_inset = was_inset;
    if (!rc && !g_file_test(path, G_FILE_TEST_IS_REGULAR)) rc = 1;
    if (rc) snprintf(err, errn, "The PDF could not be written to %s.", path);
    return rc;
}

/* ---- Export CSV... and Export PDF...: a file name, then (CSV) whether to include the position ---- */

typedef struct { int pdf; char path[1024]; } export_t;

static void open_file(const char *path)
{
    GFile *f = g_file_new_for_path(path);
    GtkFileLauncher *l = gtk_file_launcher_new(f);
    gtk_file_launcher_launch(l, GTK_WINDOW(g_win), NULL, NULL, NULL);
    g_object_unref(l);
    g_object_unref(f);
}

static void pdf_open_done(GObject *src, GAsyncResult *res, gpointer p)
{
    export_t *e = p;
    if (gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(src), res, NULL) == 1) open_file(e->path);
    g_free(e);
}

/* No question about a hidden position: it stays out. */
static void csv_hidden(export_t *e)
{
    int rows = 0;
    char msg[1300];
    if (export_csv(e->path, 0, ranges[g_range].secs, &rows)) snprintf(msg, sizeof msg, "The file could not be written.");
    else snprintf(msg, sizeof msg, "Saved %d rows to %s. " HIDDEN_CSV, rows, e->path);
    message("Export CSV", msg);
    g_free(e);
}

static void csv_pos_done(GObject *src, GAsyncResult *res, gpointer p)
{
    export_t *e = p;
    int b = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(src), res, NULL);   /* 0 Cancel, 1 No, 2 Yes */
    if (b == 2 && hide_pos()) { csv_hidden(e); return; }         /* hidden since the question */
    if (b == 1 || b == 2) {
        int rows = 0;
        char msg[1200];
        if (export_csv(e->path, b == 2, ranges[g_range].secs, &rows)) message("Export CSV", "The file could not be written.");
        else { snprintf(msg, sizeof msg, "Saved %d rows to %s", rows, e->path); message("Export CSV", msg); }
    }
    g_free(e);
}

static void export_done(GObject *src, GAsyncResult *res, gpointer p)
{
    GFile *f = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(src), res, NULL);
    if (!f) return;
    char *path = g_file_get_path(f);
    g_object_unref(f);
    if (!path) return;
    export_t *e = g_new0(export_t, 1);
    e->pdf = GPOINTER_TO_INT(p);
    snprintf(e->path, sizeof e->path, "%s", path);
    g_free(path);
    GtkAlertDialog *d;
    if (!e->pdf && hide_pos()) { csv_hidden(e); return; }
    if (e->pdf) {
        char err[1200];
        if (export_pdf(e->path, ranges[g_range].secs, err, sizeof err)) { message("Export PDF", err); g_free(e); return; }
        d = gtk_alert_dialog_new("Saved %s", e->path);
        gtk_alert_dialog_set_detail(d, "Open it now?");
        static const char *const buttons[] = { "No", "Yes", NULL };
        gtk_alert_dialog_set_buttons(d, buttons);
        gtk_alert_dialog_set_cancel_button(d, 0);
        gtk_alert_dialog_set_default_button(d, 1);
        gtk_alert_dialog_choose(d, GTK_WINDOW(g_win), NULL, pdf_open_done, e);
    } else {
        d = gtk_alert_dialog_new("Include the position (latitude, longitude, altitude) in the file?");
        gtk_alert_dialog_set_detail(d, "Choose No if you will share it.");
        static const char *const buttons[] = { "Cancel", "No", "Yes", NULL };
        gtk_alert_dialog_set_buttons(d, buttons);
        gtk_alert_dialog_set_cancel_button(d, 0);
        gtk_alert_dialog_set_default_button(d, 1);
        gtk_alert_dialog_choose(d, GTK_WINDOW(g_win), NULL, csv_pos_done, e);
    }
    g_object_unref(d);
}

static void on_export(GtkButton *b, gpointer pdf)
{
    (void)b;
    char name[128], title[128];
    time_t now = (time_t)hist_utc();
    const struct tm *g = gmtime(&now);
    snprintf(name, sizeof name, "lbe-mini-gpsdo-control-history-%s-%04d%02d%02d.%s", ranges[g_range].key,
             g->tm_year + 1900, g->tm_mon + 1, g->tm_mday, pdf ? "pdf" : "csv");
    snprintf(title, sizeof title, "Export the last %s as %s", ranges[g_range].name, pdf ? "an A4 PDF" : "CSV");
    GtkFileDialog *d = gtk_file_dialog_new();
    gtk_file_dialog_set_title(d, title);
    GListModel *fl = pdf ? filters("PDF files (*.pdf)", "*.pdf") : filters("CSV files (*.csv)", "*.csv");
    gtk_file_dialog_set_filters(d, fl);
    g_object_unref(fl);
    gtk_file_dialog_set_initial_name(d, name);
    gtk_file_dialog_save(d, GTK_WINDOW(g_win), NULL, export_done, pdf);
    g_object_unref(d);
}
