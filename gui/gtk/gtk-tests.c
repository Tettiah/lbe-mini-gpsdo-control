/*
 * gtk-tests.c - the GTK app's antenna test (Satellites), position survey (Position), self-test (About) and the chrony
 *               group of the NTP server page
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../../license.txt)
 *
 * Part of lbe-mini-gpsdo-control-gtk.c (#included there, not compiled on its own).
 *
 * The antenna test and the survey run on the app's own GPS data (g_ui.g, from tick()), so the graphs, alerts and
 * servers go on, also beside a service. Their files, and chronyc, are read and written on threads of their own. The
 * self-test is the command "selftest"; what it prints comes here through job_text().
 */

static void time_words(char *t, size_t n, long long s)
{
    if (s < 60) snprintf(t, n, "%lld s", s);
    else if (s < 3600) snprintf(t, n, "%lld min", s / 60);
    else if (s < 86400) snprintf(t, n, "%lld h %lld min", s / 3600, s / 60 % 60);
    else snprintf(t, n, "%lld days %lld h", s / 86400, s / 3600 % 24);
}

/* ------------------------------------------------------------------ */
/* Antenna test                                                         */
/* ------------------------------------------------------------------ */

static GtkWidget *g_ant_panel, *g_ant_name, *g_ant_secs, *g_ant_state, *g_ant_list, *g_ant_del, *g_ant_note;
static struct { int on, seconds, n; char name[sizeof ((ant_t *)0)->name], serial[192]; uint64_t start; uint32_t seen, last; double four, used, got; } g_ant;
static ant_t *g_ants;                     /* the saved tests in the file's order, and which one each row shows */
static int g_nants, *g_ant_row, g_ant_busy;

/* Loads the list, after a save or a deletion when one of them is asked for. */
typedef struct {
    int save, seconds, del, n, bad, failed;
    double four, used, got;
    char name[sizeof ((ant_t *)0)->name], utc[sizeof ((ant_t *)0)->utc], why[1400];
    ant_t *t;
} ant_work_t;

static void ant_work(gpointer p)
{
    ant_work_t *w = p;
    char why[1400];
    if (w->save) w->failed = ant_save(w->name, w->seconds, w->four, w->used, w->got, w->why, sizeof w->why);
    if (w->del) w->failed = ant_delete(w->del, w->utc, NULL, w->why, sizeof w->why);
    w->n = ant_load(&w->t, &w->bad, why, sizeof why);
    if (w->n < 0 && !w->failed) snprintf(w->why, sizeof w->why, "%s", why);
}

static void ant_controls(void)
{
    gtk_button_set_label(GTK_BUTTON(g_antenna), g_ant.on ? "Stop" : "Start");
    say_name(g_antenna, g_ant.on ? "Stop the antenna test" : "Start the antenna test");
    gtk_widget_set_sensitive(g_antenna, g_ant.on || (g_ui.connected && !g_ant_busy));
    gtk_widget_set_sensitive(g_ant_name, !g_ant.on);
    gtk_widget_set_sensitive(g_ant_secs, !g_ant.on);
    gtk_widget_set_sensitive(g_ant_del, !g_ant_busy && gtk_list_box_get_selected_row(GTK_LIST_BOX(g_ant_list)) != NULL);
}

static void ant_shown(void)
{
    GtkWidget *c;
    while ((c = gtk_widget_get_first_child(g_ant_list))) gtk_list_box_remove(GTK_LIST_BOX(g_ant_list), c);
    g_free(g_ant_row);
    g_ant_row = g_new0(int, g_nants + 1);
    for (int i = 0; i < g_nants; i++) {                /* best first; equal ones in the order they were made */
        int k = i;
        for (; k > 0 && ant_better(&g_ants[i], &g_ants[g_ant_row[k - 1]]); k--) g_ant_row[k] = g_ant_row[k - 1];
        g_ant_row[k] = i;
    }
    for (int i = 0; i < g_nants; i++) {
        const ant_t *a = &g_ants[g_ant_row[i]];
        char sig[32], diff[32], more[160], all[400], n[24];
        double d = a->four - g_ants[g_ant_row[0]].four;
        snprintf(sig, sizeof sig, "%.1f dBHz", a->four);
        if (i) snprintf(diff, sizeof diff, "%.1f", fabs(d) < 0.05 ? 0 : d);
        else snprintf(diff, sizeof diff, "best");
        snprintf(more, sizeof more, "%.1f used, %.1f received, %d s, %.10s %.5s UTC", a->used, a->received, a->seconds, a->utc, a->utc + 11);
        snprintf(all, sizeof all, "%s: %s, %s%s, %s", a->name, sig, diff, i ? " dB to the best" : "", more);
        GtkWidget *row = gtk_list_box_row_new(), *v = vbox(1), *h = hbox(8), *l = mklabel(a->name, 0), *s = mklabel(sig, 0), *e = mklabel(diff, 0);
        gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
        gtk_widget_set_hexpand(l, TRUE);
        gtk_widget_set_size_request(e, 40, -1);
        gtk_label_set_xalign(GTK_LABEL(e), 1);
        add(h, l); add(h, s); add(h, e);
        add(v, h);
        l = mklabel(more, 1);
        gtk_widget_add_css_class(l, "small");
        gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
        add(v, l);
        gtk_widget_set_margin_start(v, 4); gtk_widget_set_margin_end(v, 4);
        gtk_widget_set_margin_top(v, 2); gtk_widget_set_margin_bottom(v, 2);
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), v);
        gtk_widget_set_tooltip_text(row, all);
        say_name(row, all);
        snprintf(n, sizeof n, "ant-row%d", i + 1);
        name(l, n);
        snprintf(n, sizeof n, "ant-name%d", i + 1);
        name(gtk_widget_get_first_child(h), n);
        snprintf(n, sizeof n, "ant-diff%d", i + 1);
        name(e, n);
        gtk_list_box_append(GTK_LIST_BOX(g_ant_list), row);
    }
}

static void ant_done(gpointer p)
{
    ant_work_t *w = p;
    char t[1700];
    if (!g_closed) {
        g_ant_busy = 0;
        free(g_ants);
        g_ants = w->n > 0 ? w->t : NULL;
        g_nants = w->n > 0 ? w->n : 0;
        if (w->n <= 0) free(w->t);
        ant_shown();
        if (w->save || w->del) {
            if (w->failed) snprintf(t, sizeof t, w->save ? "The result was not saved: %s." : "Nothing was deleted: %s.", w->why);
            else if (w->save) snprintf(t, sizeof t, "Saved: %.1f dBHz (strongest four), %.1f satellites used, %.1f received.", w->four, w->used, w->got);
            else snprintf(t, sizeof t, "Deleted.");
            set_label(g_ant_state, t);
        }
        if (w->n < 0 && !w->failed) snprintf(t, sizeof t, "The saved tests cannot be read: %s.", w->why);
        else if (w->bad) snprintf(t, sizeof t, "%d line%s of the file not understood and left out.", w->bad, w->bad == 1 ? " was" : "s were");
        else if (!g_nants) snprintf(t, sizeof t, "No antenna test is saved yet.");
        else snprintf(t, sizeof t, "Average of the strongest four satellites, and the difference to the best. The satellites in view change over the "
                                   "hours: compare tests made soon after each other.");
        set_label(g_ant_note, t);
        ant_controls();
    } else free(w->t);
    g_free(w);
}

static void ant_do(ant_work_t *w)
{
    g_ant_busy = 1;
    ant_controls();
    bg_run(ant_work, ant_done, w, w->save || w->del);
}

static void ant_reload(GtkWidget *p, gpointer u) { (void)p; (void)u; if (!g_ant_busy && !g_closed) ant_do(g_new0(ant_work_t, 1)); }

static double ant_four(const gpsstate_t *g)            /* mean of the strongest four, as the command antenna */
{
    int top[4] = { 0 }, k = g->nsat < 4 ? g->nsat : 4;
    for (int i = 0; i < g->nsat; i++)
        for (int j = 0, v = g->sat_cno[i]; j < 4; j++) if (v > top[j]) { int t = top[j]; top[j] = v; v = t; }
    return k ? (double)(top[0] + top[1] + top[2] + top[3]) / k : 0;
}

static void ant_end(const char *why)
{
    char t[300];
    g_ant.on = 0;
    if (g_ant.n < 5) {
        snprintf(t, sizeof t, "%s%sNot enough satellite data for a result (%d sample%s). Nothing was saved.", why, *why ? " " : "", g_ant.n, g_ant.n == 1 ? "" : "s");
        set_label(g_ant_state, t);
        ant_controls();
        return;
    }
    ant_work_t *w = g_new0(ant_work_t, 1);
    w->save = 1;
    snprintf(w->name, sizeof w->name, "%s", g_ant.name);
    w->seconds = (int)((plat_tick64_ms() - g_ant.start + 500) / 1000);
    w->four = g_ant.four / g_ant.n; w->used = g_ant.used / g_ant.n; w->got = g_ant.got / g_ant.n;
    ant_do(w);
}

static void ant_tick(void)
{
    char t[200];
    if (!g_ant.on) {
        static int was = -1;
        if (was != g_ui.connected) { was = g_ui.connected; ant_controls(); }
        return;
    }
    if (g_ui.connected && strcmp(g_ant.serial, g_ui.info.serial)) { g_ant.n = 0; ant_end("Another device is in use now."); return; }
    const gpsstate_t *g = &g_ui.g;
    uint32_t now = plat_tick_ms();
    if (g_ui.connected && !g_paused && g->nsat && g->sat_tick != g_ant.seen && now - g->sat_tick < LOG_STALE_MS && now - g_ant.last >= 900) {
        g_ant.last = now;
        g_ant.seen = g->sat_tick;
        g_ant.four += ant_four(g);
        g_ant.used += g->sats_used;
        g_ant.got += g->nsat;
        g_ant.n++;
    }
    int s = (int)((plat_tick64_ms() - g_ant.start) / 1000);
    if (s >= g_ant.seconds) { if (!g_ant_busy) ant_end(""); return; }          /* one change of the file at a time */
    if (g_ant.n) snprintf(t, sizeof t, "%d s of %d s: strongest four %.1f dBHz, %.1f satellites used so far", s, g_ant.seconds, g_ant.four / g_ant.n, g_ant.used / g_ant.n);
    else snprintf(t, sizeof t, "%d s of %d s: %s", s, g_ant.seconds, g_ui.connected ? "waiting for satellite data" : "the device is not connected");
    set_label(g_ant_state, t);
}

static void on_ant_start(GtkWidget *b, gpointer u)
{
    (void)b; (void)u;
    if (g_ant.on) { g_ant.seconds = 0; ant_tick(); return; }
    if (!g_ui.connected || g_ant_busy) return;
    char *nm = g_strstrip(g_strdup(gtk_editable_get_text(GTK_EDITABLE(g_ant_name)))), t[200];
    const char *bad = ant_name_problem(nm);
    if (bad) {
        snprintf(t, sizeof t, "Type a name for this place first: %s.", bad);
        set_label(g_ant_state, t);
        gtk_widget_grab_focus(g_ant_name);
    } else {
        memset(&g_ant, 0, sizeof g_ant);
        g_ant.on = 1;
        g_ant.start = plat_tick64_ms();
        g_ant.last = plat_tick_ms() - 1000;
        g_ant.seen = g_ui.g.sat_tick;                  /* only what comes from now on */
        gtk_spin_button_update(GTK_SPIN_BUTTON(g_ant_secs));
        g_ant.seconds = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(g_ant_secs));
        snprintf(g_ant.name, sizeof g_ant.name, "%s", nm);
        snprintf(g_ant.serial, sizeof g_ant.serial, "%s", g_ui.info.serial);
        ant_controls();
        ant_tick();
    }
    g_free(nm);
}

typedef struct { int del; char utc[sizeof ((ant_t *)0)->utc]; } ant_del_t;

static void ant_del_done(GObject *src, GAsyncResult *res, gpointer p)
{
    ant_del_t *d = p;
    if (gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(src), res, NULL) == 1 && !g_closed && !g_ant_busy) {
        ant_work_t *w = g_new0(ant_work_t, 1);
        w->del = d->del;
        snprintf(w->utc, sizeof w->utc, "%s", d->utc);
        ant_do(w);
    }
    g_free(d);
}

static void on_ant_del(GtkButton *b, gpointer u)
{
    (void)b; (void)u;
    GtkListBoxRow *row = gtk_list_box_get_selected_row(GTK_LIST_BOX(g_ant_list));
    int i = row ? gtk_list_box_row_get_index(row) : -1;
    if (i < 0 || i >= g_nants) return;
    const ant_t *a = &g_ants[g_ant_row[i]];
    ant_del_t *d = g_new0(ant_del_t, 1);
    d->del = g_ant_row[i] + 1;                         /* the core refuses when the list has changed meanwhile */
    snprintf(d->utc, sizeof d->utc, "%s", a->utc);
    GtkAlertDialog *q = gtk_alert_dialog_new("Delete the antenna test \"%s\"?", a->name);
    gtk_alert_dialog_set_detail(q, "This cannot be undone.");
    static const char *const buttons[] = { "Cancel", "Delete", NULL };
    gtk_alert_dialog_set_buttons(q, buttons);
    gtk_alert_dialog_set_cancel_button(q, 0);
    gtk_alert_dialog_set_default_button(q, 0);
    gtk_alert_dialog_choose(q, GTK_WINDOW(g_win), NULL, ant_del_done, d);
    g_object_unref(q);
}

static void on_ant_row(GtkListBox *l, GtkListBoxRow *r, gpointer u) { (void)l; (void)r; (void)u; ant_controls(); }
static void on_ant_switch(GtkToggleButton *b, gpointer u)
{
    (void)u;
    gtk_widget_set_visible(g_ant_panel, gtk_toggle_button_get_active(b));
    if (gtk_toggle_button_get_active(b) && !g_touch) gtk_widget_grab_focus(g_ant_name);
}

/* The button in the Satellites page's toolbar. */
static GtkWidget *ant_switch(void)
{
    GtkWidget *b = gtk_toggle_button_new_with_label("Antenna test");
    g_signal_connect(b, "toggled", G_CALLBACK(on_ant_switch), NULL);
    gtk_widget_set_tooltip_text(b, "Compare places for the antenna: shows or hides the test beside the chart");
    gtk_widget_set_margin_start(b, 8);
    name(b, "antenna");
    return b;
}

static GtkWidget *ant_beside(GtkWidget *chart)
{
    GtkWidget *r = hbox(10), *p = vbox(8), *g = gtk_grid_new(), *s = hbox(8);
    gtk_widget_set_vexpand(r, TRUE);
    add(r, chart);
    g_ant_panel = p;
    gtk_widget_set_size_request(p, 330, -1);
    gtk_widget_set_hexpand(p, FALSE);
    gtk_grid_set_row_spacing(GTK_GRID(g), 8);
    gtk_grid_set_column_spacing(GTK_GRID(g), 10);
    g_ant_name = entry("", 200, NULL, NULL);
    gtk_entry_set_max_length(GTK_ENTRY(g_ant_name), ANT_NAME_CHARS);
    gtk_entry_set_placeholder_text(GTK_ENTRY(g_ant_name), "for example: window, south");
    gtk_widget_set_hexpand(g_ant_name, TRUE);
    g_signal_connect(g_ant_name, "activate", G_CALLBACK(on_ant_start), NULL);
    say_name(g_ant_name, "Name of the antenna test");
    name(g_ant_name, "ant-name");
    g_ant_secs = gtk_spin_button_new_with_range(10, 3600, 10);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(g_ant_secs), 60);
    say_name(g_ant_secs, "Length of the antenna test in seconds");
    name(g_ant_secs, "ant-seconds");
    g_antenna = button("Start", G_CALLBACK(on_ant_start), NULL);
    name(g_antenna, "ant-start");
    add(s, g_ant_secs); add(s, mklabel("s", 0)); add(s, g_antenna);
    gtk_grid_attach(GTK_GRID(g), mklabel("Name", 0), 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(g), g_ant_name, 1, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(g), mklabel("Length", 0), 0, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(g), s, 1, 1, 1, 1);
    add(p, head("Antenna test"));
    add(p, g);
    g_ant_state = mklabel("Put the antenna in its place, type a name and press Start.", 0);
    g_ant_note = mklabel("", 1);
    gtk_widget_add_css_class(g_ant_note, "small");
    GtkWidget *w[2] = { g_ant_state, g_ant_note };
    for (int i = 0; i < 2; i++) {
        gtk_label_set_wrap(GTK_LABEL(w[i]), TRUE);
        gtk_label_set_wrap_mode(GTK_LABEL(w[i]), PANGO_WRAP_WORD_CHAR);          /* a path may be long */
        gtk_label_set_max_width_chars(GTK_LABEL(w[i]), 42);
    }
    name(g_ant_state, "ant-state");
    name(g_ant_note, "ant-note");
    add(p, g_ant_state);
    add(p, head("Saved tests, best first"));
    g_ant_list = gtk_list_box_new();
    gtk_widget_add_css_class(g_ant_list, "clients");
    say_name(g_ant_list, "Saved antenna tests, best first");
    g_signal_connect(g_ant_list, "row-selected", G_CALLBACK(on_ant_row), NULL);
    GtkWidget *sc = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sc), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sc), g_ant_list);
    gtk_widget_set_vexpand(sc, TRUE);
    add(p, sc);
    add(p, g_ant_note);
    g_ant_del = button("Delete", G_CALLBACK(on_ant_del), NULL);
    gtk_widget_set_halign(g_ant_del, GTK_ALIGN_START);
    say_name(g_ant_del, "Delete the chosen antenna test");
    name(g_ant_del, "ant-delete");
    add(p, g_ant_del);
    gtk_widget_set_visible(p, FALSE);
    g_signal_connect(p, "map", G_CALLBACK(ant_reload), NULL);          /* also what the terminal's antenna --name has saved */
    add(r, p);
    ant_controls();
    return r;
}

/* ------------------------------------------------------------------ */
/* Position survey                                                      */
/* ------------------------------------------------------------------ */

static GtkWidget *g_sv_hours, *g_sv_start, *g_sv_ref, *g_sv_text;
static struct { int on, have; survey_t s; survey_result_t r; uint64_t start, end; long long took; uint32_t said; char serial[192], saved[1500]; } g_sv;

static uint64_t sv_hour_ms(void)
{
    const char *e = getenv("GPSDO_GTK_TEST_HOUR");     /* tests only: an hour of so many seconds */
    return e && atoi(e) > 0 ? (uint64_t)atoi(e) * 1000 : 3600000;
}

static int sv_figures(const survey_result_t *r, char *t, size_t n)
{
    int k = 0;
    if (!hide_pos()) k = snprintf(t, n, "%.7f, %.7f, %.1f m above sea level (%.1f m above the ellipsoid); ", r->lat, r->lon, r->alt, r->height);
    return k + snprintf(t + k, n - (size_t)k, "spread %.2f m horizontal, %.2f m vertical", r->horizontal, r->vertical);
}

static void survey_shown(void)
{
    char t[2600], d[40], of[40], f[300];
    survey_result_t r;
    if (!g_sv_text) return;
    gtk_button_set_label(GTK_BUTTON(g_sv_start), g_sv.on ? "Stop survey" : "Start survey");
    gtk_widget_set_sensitive(g_sv_start, g_sv.on || g_ui.connected);
    gtk_widget_set_sensitive(g_sv_hours, !g_sv.on);
    gtk_widget_set_sensitive(g_sv_ref, !g_sv.on && g_sv.have && !hide_pos());
    if (g_sv.on) {
        time_words(d, sizeof d, (long long)(plat_tick64_ms() - g_sv.start) / 1000);
        time_words(of, sizeof of, (long long)(g_sv.end - g_sv.start) / 1000);
        int k = snprintf(t, sizeof t, "Survey: %s of %s, %lld fixes", d, of, g_sv.s.n);
        if (survey_get(&g_sv.s, &r)) { sv_figures(&r, f, sizeof f); snprintf(t + k, sizeof t - (size_t)k, "; so far %s", f); }
        else snprintf(t + k, sizeof t - (size_t)k, " so far%s", g_ui.connected ? "" : " (the device is not connected)");
    } else if (g_sv.have) {
        time_words(d, sizeof d, g_sv.took);
        sv_figures(&g_sv.r, f, sizeof f);
        snprintf(t, sizeof t, "Survey result over %s, %lld fixes: %s. %s%s", d, g_sv.r.fixes, f, g_sv.saved,
                 g_sv.took < 86400 ? " The errors change with the satellites in view: a day or more gives a better average." : "");
    } else snprintf(t, sizeof t, "%s", g_sv.saved[0] ? g_sv.saved :
                    "A survey averages the fixes of a still antenna into a reference position. It improves the plots, not the timing.");
    set_label(g_sv_text, t);
}

typedef struct { survey_result_t r; long long took; int failed; char why[1400]; } sv_save_t;
static void sv_save_work(gpointer p) { sv_save_t *w = p; w->failed = survey_save(&w->r, w->took, w->why, sizeof w->why); }
static void sv_save_done(gpointer p)
{
    sv_save_t *w = p;
    if (!g_closed && !g_sv.on) {
        if (w->failed) snprintf(g_sv.saved, sizeof g_sv.saved, "It was not saved: %s.", w->why);
        else snprintf(g_sv.saved, sizeof g_sv.saved, "Saved in survey.csv.");
        survey_shown();
    }
    g_free(w);
}

/* why: "" when the time is over or the user stopped it. */
static void survey_end(const char *why)
{
    g_sv.on = 0;
    g_sv.took = (long long)(plat_tick64_ms() - g_sv.start + 500) / 1000;
    g_sv.have = survey_get(&g_sv.s, &g_sv.r);
    if (!g_sv.have)
        snprintf(g_sv.saved, sizeof g_sv.saved, "%s%sNot enough 3D fixes for a result (%lld; at least %d are needed). Nothing was saved.", why, *why ? " " : "",
                 g_sv.s.n, SURVEY_FIXES);
    else if (hide_pos()) snprintf(g_sv.saved, sizeof g_sv.saved, "The position is hidden: nothing was saved.");
    else {
        sv_save_t *w = g_new0(sv_save_t, 1);
        w->r = g_sv.r;
        w->took = g_sv.took;
        g_sv.saved[0] = 0;
        bg_run(sv_save_work, sv_save_done, w, 1);
    }
    survey_shown();
}

static void survey_tick(void)
{
    static int was = -1;
    if (was != g_ui.connected) { was = g_ui.connected; survey_shown(); }
    if (!g_sv.on) return;
    if (g_ui.connected && strcmp(g_sv.serial, g_ui.info.serial)) { survey_end("Another device is in use now."); return; }
    if (g_ui.connected && g_ui.reports && !g_paused) survey_add(&g_sv.s, &g_ui.g);
    if (plat_tick64_ms() >= g_sv.end) { survey_end(""); return; }
    if (plat_tick_ms() - g_sv.said < 1000) return;
    g_sv.said = plat_tick_ms();
    survey_shown();
}

static void on_survey(GtkButton *b, gpointer u)
{
    (void)b; (void)u;
    if (g_sv.on) { survey_end(""); return; }
    if (!g_ui.connected) return;
    memset(&g_sv, 0, sizeof g_sv);
    g_sv.on = 1;
    gtk_spin_button_update(GTK_SPIN_BUTTON(g_sv_hours));
    g_sv.start = plat_tick64_ms();
    g_sv.end = g_sv.start + (uint64_t)gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(g_sv_hours)) * sv_hour_ms();
    g_sv.s.last = g_ui.g.pvt_mono;                     /* only what comes from now on */
    snprintf(g_sv.serial, sizeof g_sv.serial, "%s", g_ui.info.serial);
    survey_shown();
}

static void on_survey_ref(GtkButton *b, gpointer u)
{
    (void)b; (void)u;
    char t[80];
    if (!g_sv.have || hide_pos()) return;
    snprintf(t, sizeof t, "%.7f, %.7f", g_sv.r.lat, g_sv.r.lon);
    gtk_editable_set_text(GTK_EDITABLE(g_ref_entry), t);       /* saved by on_ref() */
    if (g_conf_bad) message("The reference was not saved", "It counts until this app ends. The settings file cannot be written.");
}

/* The Position page's second row. */
static GtkWidget *survey_row(void)
{
    GtkWidget *v = vbox(4), *r = hbox(8);
    g_sv_hours = gtk_spin_button_new_with_range(1, 720, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(g_sv_hours), SURVEY_S / 3600);
    say_name(g_sv_hours, "Length of the survey in hours");
    name(g_sv_hours, "survey-hours");
    g_sv_start = button("Start survey", G_CALLBACK(on_survey), NULL);
    name(g_sv_start, "survey-start");
    g_sv_ref = button("Use as reference", G_CALLBACK(on_survey_ref), NULL);
    gtk_widget_set_tooltip_text(g_sv_ref, "Puts the result of the survey into the Reference box");
    name(g_sv_ref, "survey-reference");
    GtkWidget *l = mklabel("Survey", 0);
    gtk_widget_set_size_request(l, 68, -1);
    add(r, l); add(r, g_sv_hours); add(r, mklabel("hours", 0)); add(r, g_sv_start); add(r, g_sv_ref);
    add(v, r);
    g_sv_text = mklabel("", 1);
    gtk_widget_add_css_class(g_sv_text, "small");
    gtk_label_set_wrap(GTK_LABEL(g_sv_text), TRUE);
    gtk_widget_set_margin_start(g_sv_text, 76);
    name(g_sv_text, "survey-text");
    add(v, g_sv_text);
    survey_shown();
    return v;
}

/* At the end of the app: a survey keeps its result so far, as the command does with Ctrl+C. */
static void tests_close(void)
{
    char why[1400];
    if (g_sv.on && survey_get(&g_sv.s, &g_sv.r) && !hide_pos() && survey_save(&g_sv.r, (long long)(plat_tick64_ms() - g_sv.start + 500) / 1000, why, sizeof why))
        fprintf(stderr, "lbe-mini-gpsdo-control-gtk: the survey was not saved: %s\n", why);
    g_sv.on = 0;
    bg_wait(3000);
}

/* ------------------------------------------------------------------ */
/* Self-test                                                            */
/* ------------------------------------------------------------------ */

static GtkWidget *g_st_view, *g_st_state, *g_st_copy, *g_st_save;
static int g_st_run;                      /* 1 = asked for, 2 = it runs, 0 = done */
static GString *g_st_text;                /* the report, as Copy and Save give it */
static char g_st_part[600];

static void st_buttons(int on)
{
    gtk_widget_set_sensitive(g_st_copy, on);
    gtk_widget_set_sensitive(g_st_save, on);
}

static void st_add(const char *line)
{
    if (!strncmp(line, "Watching", 8)) { set_label(g_st_state, line); return; }
    GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(g_st_view));
    GtkTextIter end;
    char *v = g_utf8_make_valid(line, -1);
    const char *tag = !strncmp(v, "PASS", 4) || !strncmp(v, "Result: PASS", 12) ? "green" : !strncmp(v, "FAIL", 4) || !strncmp(v, "Result: FAIL", 12) ? "red" :
                      !strncmp(v, "WARN", 4) ? "amber" : !strncmp(v, "SKIP", 4) ? "dim" : "text";
    int k = !strncmp(v, "Result:", 7) ? (int)strlen(v) : tag[0] == 't' ? 0 : 4;
    gtk_text_buffer_get_end_iter(b, &end);
    gtk_text_buffer_insert_with_tags_by_name(b, &end, v, k, tag, NULL);
    gtk_text_buffer_insert_with_tags_by_name(b, &end, v + k, -1, "text", NULL);
    gtk_text_buffer_insert(b, &end, "\n", 1);
    g_string_append_printf(g_st_text, "%s\n", v);
    g_free(v);
}

static void selftest_shown(int what, const char *s)
{
    if (*s++ != 'S' || !g_st_run || !g_st_view) return;
    if (what == UI_JOB_BEGIN) { g_st_run = 2; set_label(g_st_state, "Testing..."); return; }
    if (g_st_run != 2) return;
    if (what == UI_JOB_TEXT) {
        size_t k = strlen(g_st_part);
        snprintf(g_st_part + k, sizeof g_st_part - k, "%s", s);
        for (char *e; (e = strchr(g_st_part, '\n')); memmove(g_st_part, e + 1, strlen(e + 1) + 1)) { *e = 0; st_add(g_st_part); }
        return;
    }
    g_st_run = 0;
    if (*g_st_part) st_add(g_st_part);
    g_st_part[0] = 0;
    set_label(g_st_state, atoi(s) == 0 ? "Done: nothing failed." : atoi(s) == 3 ? "Done: at least one check failed." : "The self-test could not be done.");
    st_buttons(1);
}

static void on_st_copy(GtkButton *b, gpointer u)
{
    (void)u;
    copy_text(GTK_WIDGET(b), g_st_text->str);
    g_timeout_add(1500, copy_back, g_object_ref(b));
}

typedef struct { char *path, *text, *why; } st_save_t;
static void st_save_work(gpointer p)
{
    st_save_t *w = p;
    GError *e = NULL;
    if (!g_file_set_contents(w->path, w->text, -1, &e)) w->why = g_strdup(e ? e->message : "?");
    g_clear_error(&e);
}
static void st_save_done(gpointer p)
{
    st_save_t *w = p;
    if (!g_closed && w->why) message("The report was not saved", w->why);
    else if (!g_closed && g_st_view) set_label(g_st_state, "Saved.");
    g_free(w->path); g_free(w->text); g_free(w->why);
    g_free(w);
}

static void st_file(GObject *src, GAsyncResult *res, gpointer p)
{
    char *text = p;
    GFile *f = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(src), res, NULL);
    char *path = f ? g_file_get_path(f) : NULL;
    if (f) g_object_unref(f);
    if (!path) { g_free(text); return; }
    st_save_t *w = g_new0(st_save_t, 1);
    w->path = path;
    w->text = text;
    bg_run(st_save_work, st_save_done, w, 1);
}

static void on_st_save(GtkButton *b, gpointer u)
{
    (void)b; (void)u;
    GtkFileDialog *d = gtk_file_dialog_new();
    gtk_file_dialog_set_title(d, "Save the self-test report");
    GListModel *fl = filters("Text files (*.txt)", "*.txt");
    gtk_file_dialog_set_filters(d, fl);
    g_object_unref(fl);
    gtk_file_dialog_set_initial_name(d, "lbe-mini-gpsdo-control-selftest.txt");
    gtk_file_dialog_save(d, GTK_WINDOW(g_dlg ? g_dlg : g_win), NULL, st_file, g_strdup(g_st_text->str));
    g_object_unref(d);
}

/* Closed while it runs: the test ends as well. */
static void st_gone(GtkWidget *w, gpointer u)
{
    (void)w; (void)u;
    if (g_st_run == 2 && !g_closed) plat_atomic_xchg(&g_stop, 1);
    g_st_run = 0;
    g_st_view = NULL;
}

static void on_selftest(GtkButton *b, gpointer u)
{
    (void)b; (void)u;
    GtkWidget *in = dlg_new("Self-test", 820, 470);
    g_st_state = mklabel(g_job_live ? "Waiting for the running command to end..." : "Starting...", 0);
    name(g_st_state, "dlg-st-state");
    add(in, g_st_state);
    g_st_view = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(g_st_view), FALSE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(g_st_view), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(g_st_view), 6);
    gtk_text_view_set_accepts_tab(GTK_TEXT_VIEW(g_st_view), FALSE);    /* Tab goes on to the buttons */
    gtk_widget_add_css_class(g_st_view, "term");
    gtk_widget_add_css_class(g_st_view, "mono");
    say_name(g_st_view, "Report of the self-test");
    static const char *const tags[][2] = { { "text", "#cccccc" }, { "red", "#f05a64" }, { "green", "#28d23c" }, { "amber", "#f0a032" }, { "dim", "#909090" } };
    for (int i = 0; i < 5; i++)
        gtk_text_buffer_create_tag(gtk_text_view_get_buffer(GTK_TEXT_VIEW(g_st_view)), tags[i][0], "foreground", tags[i][1], NULL);
    GtkWidget *sc = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sc), g_st_view);
    gtk_widget_set_vexpand(sc, TRUE);
    add(in, sc);
    GtkWidget *r = dlg_buttons(in), *c = button("Close", G_CALLBACK(dlg_close), NULL);
    g_st_copy = button("Copy", G_CALLBACK(on_st_copy), NULL);
    g_st_save = button("Save...", G_CALLBACK(on_st_save), NULL);
    name(g_st_copy, "dlg-st-copy");
    name(g_st_save, "dlg-st-save");
    name(c, "dlg-cancel");
    add(r, g_st_copy); add(r, g_st_save); add(r, c);
    st_buttons(0);
    if (g_st_text) g_string_free(g_st_text, TRUE);
    g_st_text = g_string_new(NULL);
    g_st_part[0] = 0;
    g_st_run = 1;
    g_signal_connect(g_dlg, "destroy", G_CALLBACK(st_gone), NULL);
    gtk_window_present(GTK_WINDOW(g_dlg));
    enqueue("selftest");
}

/* ------------------------------------------------------------------ */
/* chrony (Linux)                                                       */
/* ------------------------------------------------------------------ */

#define CHRONY_EVERY_MS 10000

static GtkWidget *g_chr_text;
static int g_chr_busy;
static uint32_t g_chr_next;

static void chrony_work(gpointer p) { chrony_read(p, 1); }

static void chrony_done(gpointer p)
{
    chrony_state_t *c = p;
    char t[6000];
    g_chr_busy = 0;
    if (!g_closed) {
        chrony_text(c, t, sizeof t);
        size_t k = strlen(t);
#define C(...) do { if (k < sizeof t) k += (size_t)snprintf(t + k, sizeof t - k, __VA_ARGS__); } while (0)
        if (c->running == CHRONY_RUNS && c->have_clients == CHRONY_CLIENTS_ROOT)
            C("chrony tells only root who asks for the time: sudo lbe-mini-gpsdo-control-cli chrony-status --clients\n");
        else if (c->running == CHRONY_RUNS && c->have_clients == CHRONY_CLIENTS_YES) {
            if (!c->clients) C("No computer has asked for the time.\n");
            else C("%d computer%s asked for the time:\n", c->clients, c->clients == 1 ? " has" : "s have");
            for (int i = 0; i < c->listed; i++) {
                char last[40] = "not known";
                if (c->client[i].last_s >= 0) { time_words(last, sizeof last - 4, c->client[i].last_s); strcat(last, " ago"); }
                C("    %s: %lu request%s, last %s", c->client[i].name, c->client[i].requests, c->client[i].requests == 1 ? "" : "s", last);
                if (c->client[i].dropped) C(", %lu not answered", c->client[i].dropped);
                C("\n");
            }
            if (c->clients > c->listed) C("    and %d more\n", c->clients - c->listed);
        }
#undef C
        k = strlen(t);
        if (k && t[k - 1] == '\n') t[k - 1] = 0;
        set_label(g_chr_text, t);
        g_chr_next = plat_tick_ms() + CHRONY_EVERY_MS;
    }
    g_free(c);
}

/* Every 10 s while the page is shown. */
static void chrony_tick(void)
{
    if (!g_chr_text || g_page != PG_NTP || g_chr_busy || (int32_t)(plat_tick_ms() - g_chr_next) < 0) return;
    g_chr_busy = 1;
    bg_run(chrony_work, chrony_done, g_new0(chrony_state_t, 1), 0);
}

/* On the NTP server page. chrony is for Linux; on Windows only a test, which names its own chronyc, sees this. */
static void chrony_group(GtkWidget *p)
{
    const char *test = getenv("GPSDO_CHRONYC");
    if (WIN_BUILD && !(test && *test)) return;
    add(p, head("chrony"));
    g_chr_text = mklabel("Asking chrony...", 0);
    gtk_label_set_wrap(GTK_LABEL(g_chr_text), TRUE);
    gtk_label_set_selectable(GTK_LABEL(g_chr_text), TRUE);             /* the commands in it can be copied */
    gtk_label_set_max_width_chars(GTK_LABEL(g_chr_text), 100);
    gtk_widget_set_size_request(g_chr_text, 640, -1);
    gtk_widget_set_halign(g_chr_text, GTK_ALIGN_START);
    name(g_chr_text, "chrony");
    add(p, g_chr_text);
    g_chr_next = plat_tick_ms();
}

/* From tick(), four times a second, also without a device. */
static void tests_tick(void)
{
    ant_tick();
    survey_tick();
    chrony_tick();
}
