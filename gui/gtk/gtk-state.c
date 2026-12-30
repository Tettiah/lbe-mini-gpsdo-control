/*
 * gtk-state.c - what the GTK app says about the state of the reference: ready to use, the receiver's time accuracy,
 *               the computer's clock, a leap second; and the hidden position
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../../license.txt)
 *
 * Part of lbe-mini-gpsdo-control-gtk.c (#included there, not compiled on its own).
 *
 * The core decides all of it. The worker keeps the ready state (its own device's, or the one that comes from the
 * device's owner, which has watched longer) and feeds g_clock; the lines on Home and the status server read both.
 */

static void chrony_group(GtkWidget *p);
static void survey_shown(void);
static void ubx_switch(int on, int keep);
static const char *skip_program_name(const char *p);
static nmea_server_t g_ubxs;             /* gtk-servers.c */

/* The user's language for texts and dates, but a decimal point in every number: the files, /status and the boxes are
   read by programs. Before anything of GTK, which would choose the language's own. */
static void locale_setup(void)
{
    const char *test = getenv("GPSDO_GTK_TEST_LOCALE");     /* tests only: this one instead of the user's */
    gtk_disable_setlocale();
    setlocale(LC_ALL, test && *test ? test : "");
    setlocale(LC_NUMERIC, "C");
}

/* 1 = the program that this app gets the device's data from hides the position, or did so until its connection ended:
   that holds until a device is there again, or a restart of the service would show the position for a moment. */
static int hidden_theirs(void)
{
    static int known;
    if (g_ui.connected && !(g_ui.via && g_ui.their_hide < 0)) known = g_ui.via && g_ui.their_hide;
    return known;
}

static int hide_wanted(void) { return hidden_theirs() || conf_int("hide-position", 0) != 0; }

/* ------------------------------------------------------------------ */
/* Home                                                                 */
/* ------------------------------------------------------------------ */

enum { TM_READY, TM_LOCK, TM_ACC, TM_CLOCK, TM_LEAP, TM_COUNT };
static GtkWidget *g_time_row[TM_COUNT][2];             /* its name and its value */

/* names: the label with the names of the lines above, for one width. */
static GtkWidget *times_box(GtkWidget *names)
{
    static const char *const what[TM_COUNT] = { "Ready to use", "PLL locked", "Time accuracy", "Computer clock", "Leap second" };
    static const char *const key[TM_COUNT] = { "ready", "pll-locked", "time-accuracy", "computer-clock", "leap-second" };
    GtkWidget *g = gtk_grid_new();
    GtkSizeGroup *sg = gtk_size_group_new(GTK_SIZE_GROUP_HORIZONTAL);
    gtk_size_group_add_widget(sg, names);
    gtk_grid_set_column_spacing(GTK_GRID(g), 12);
    for (int i = 0; i < TM_COUNT; i++) {
        g_time_row[i][0] = mklabel(what[i], 1);
        g_time_row[i][1] = mklabel("-", 0);
        name(g_time_row[i][1], key[i]);
        gtk_size_group_add_widget(sg, g_time_row[i][0]);
        gtk_accessible_update_relation(GTK_ACCESSIBLE(g_time_row[i][1]), GTK_ACCESSIBLE_RELATION_LABELLED_BY, g_time_row[i][0], NULL, -1);
        gtk_grid_attach(GTK_GRID(g), g_time_row[i][0], 0, i, 1, 1);
        gtk_grid_attach(GTK_GRID(g), g_time_row[i][1], 1, i, 1, 1);
        if (i == TM_LEAP) for (int k = 0; k < 2; k++) gtk_widget_set_visible(g_time_row[i][k], FALSE);
    }
    g_object_unref(sg);
    return g;
}

static void time_row(int i, const char *t, const char *more)
{
    GtkWidget *w = g_time_row[i][1];
    set_label(w, t);
    if (more && g_strcmp0(gtk_widget_get_tooltip_text(w), more)) {
        gtk_widget_set_tooltip_text(w, *more ? more : NULL);
        gtk_accessible_update_property(GTK_ACCESSIBLE(w), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, more, -1);
    }
}

/* Since when the PLL is locked, from the ready state and this app's history (the service's, when that has the device).
   The history counts only after the first fix since the device connected: a device that has just been plugged in says
   "locked" in its first reports too, and the lock in the history is then the one from before it was unplugged. */
static int g_fix_seen;                                 /* set with every new state, in tick() */

static void lock_now(lock_since_t *l)
{
    int how = SINCE_AT_LEAST;
    long long start = 0;
    memset(l, 0, sizeof *l);
    if (!g_ui.connected || !g_ui.reports || g_paused) return;
    if (g_ui.ready.locked && g_ui.ready.from_start && g_fix_seen) {
        start = hist_lock_start(hist_utc() + g_hist_shift, &how);
        if (start) start -= g_hist_shift;
    }
    lock_since(l, &g_ui.ready, start, how);
}

static void times_shown(void)
{
    static uint32_t clock_at;
    static int clock_was;
    char t[200] = "-", more[400] = "";
    int up = g_ui.connected && g_ui.reports && !g_paused;
    ready_t r = g_ui.ready;
    if (up && ready_fresh(&r)) {
        long left = r.limit_s - r.locked_s;
        if (r.state == READY_YES) snprintf(t, sizeof t, "Yes");
        else if (r.state == READY_SETTLING) snprintf(t, sizeof t, "Settling, ready in %ld min", (left + 59) / 60);
        else snprintf(t, sizeof t, "No");
        ready_text(&r, more, sizeof more);
        size_t k = strlen(more);
        snprintf(more + k, sizeof more - k, " This is a rule of time (the maker's advice is 10 to 15 minutes), not a measurement.");
    }
    time_row(TM_READY, t, more);
    lock_since_t l;
    lock_now(&l);
    snprintf(t, sizeof t, up ? "Not locked" : "-");
    if (l.known) {
        char when[64], span[40];
        lock_since_parts(&l, when, sizeof when, span, sizeof span);
        snprintf(t, sizeof t, "%s, for %s (epoch %lld)", when, span, l.utc);
        t[0] = (char)toupper((unsigned char)t[0]);
    }
    time_row(TM_LOCK, t, NULL);
    snprintf(t, sizeof t, "-");
    if (up && tacc_known(&g_ui.g)) {
        tacc_text(more, 32, g_ui.g.tacc_ns);
        snprintf(t, sizeof t, "%.32s (the receiver's estimate, before the USB delay)", more);
    }
    time_row(TM_ACC, t, NULL);
    double off;
    int known = up && clock_check_get(&g_clock, &off, NULL), ms = (int)g_ntp_delay_ms;
    if (known != clock_was || plat_tick_ms() - clock_at >= 1000) {     /* it changes with every look */
        clock_was = known;
        clock_at = plat_tick_ms();
        if (!known) snprintf(t, sizeof t, "-");
        else if (ms) snprintf(t, sizeof t, "%+.1f ms against GPS time (NTP correction of %d ms applied)", off, ms);
        else snprintf(t, sizeof t, "%+.1f ms against GPS time (includes the USB delay)", off);
        if (known && strstr(t, "-0.0 ms") == t) t[0] = '+';
        time_row(TM_CLOCK, t, NULL);
    }
    leap_t leap;
    int on = up && leap_state(&g_ui.g, &leap);
    if (on) {
        leap_text(&leap, more, sizeof more);
        const char *p = strstr(more, ": ");                             /* the row's name says "Leap second" already */
        snprintf(t, sizeof t, "%s", p ? p + 2 : more);
        t[0] = (char)toupper((unsigned char)t[0]);
        time_row(TM_LEAP, t, NULL);
    }
    for (int k = 0; k < 2; k++) gtk_widget_set_visible(g_time_row[TM_LEAP][k], on);
}

/* The same for the status server. */
static void status_times(status_t *st)
{
    st->ready = g_ui.ready;
    st->have_ready = st->connected && st->reports && ready_fresh(&st->ready);
    lock_now(&st->lock);
    st->have_offset = st->connected && st->reports && clock_check_get(&g_clock, &st->computer_offset_ms, NULL);
}

/* ------------------------------------------------------------------ */
/* The hidden position                                                  */
/* ------------------------------------------------------------------ */

static int g_hide_stopped;                /* a command was stopped by the switch: what it still prints goes too */

/* The terminal's text may contain the position. */
static gboolean term_forget(gpointer u)
{
    (void)u;
    if (g_closed || !hide_pos()) return G_SOURCE_REMOVE;
    gtk_text_buffer_set_text(g_term_buf, "", 0);
    term_text(TK_DIM, "The position is hidden from now on. The earlier text of this terminal was removed, as it may have contained it.\n");
    return G_SOURCE_REMOVE;
}

/* 1 = the command runs at the owner of the device, which does not know this app's switch, and prints the position. */
static int prints_there(const char *line)
{
    static const char *const names[] = { "status", "log", "survey" };
    char **w = g_strsplit_set(skip_program_name(line), " \t", -1);
    int found = 0;
    for (int i = 0; g_ui.via && w[i]; i++) for (int k = 0; k < 3; k++) if (!strcmp(w[i], names[k])) found = 1;
    g_strfreev(w);
    return found;
}

static void hide_job_ended(void)
{
    if (!g_hide_stopped) return;
    g_hide_stopped = 0;
    term_forget(NULL);
    if (hide_pos()) term_text(TK_DIM, "The running command was stopped: it began before the position was hidden.\n");
}

/* The core and the charts ask hide_pos(); what is on the screen already goes here. Called with every new state, and after the setting has changed. */
static void hide_turn(void)
{
    static int was, stopped;
    static char ref[200];                 /* the reference position, while its box is empty */
    int on = hide_wanted();
    g_hide_pos = on;
    if (on == was) return;
    was = on;
    if (on) {
        snprintf(ref, sizeof ref, "%s", gtk_editable_get_text(GTK_EDITABLE(g_ref_entry)));
        if ((stopped = g_ubxs.up)) ubx_switch(1, 0);                    /* refused now: its line says why; the setting stays */
        if (g_job_line[0]) {                                            /* a command has printed something */
            term_forget(NULL);
            g_idle_add(term_forget, NULL);                              /* and what is on its way to the terminal */
            if (g_busy && prints_there(g_job_line)) { g_hide_stopped = 1; plat_atomic_xchg(&g_stop, 1); }
        }
    } else if (!g_ubxs.up) ubx_switch(stopped || conf_int("ubx-on", 0), 0);
    g_updating++;
    gtk_entry_set_placeholder_text(GTK_ENTRY(g_ref_entry), on ? "hidden" : NULL);
    gtk_editable_set_text(GTK_EDITABLE(g_ref_entry), on ? "" : ref);
    g_updating--;
    gtk_widget_set_sensitive(g_ref_entry, !on);
    set_label(g_ref_note, on ? "The position is hidden: the plot is measured from the average, without its place." : REF_HINT);
    survey_shown();
    charts_refresh();
}

/* A page whose content scrolls when the window is low: returns the page, *in is where the content goes. */
static GtkWidget *scroll_page(GtkWidget **in)
{
    GtkWidget *p = page_box(), *sc = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sc), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(sc, TRUE);
    *in = vbox(10);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sc), *in);
    add(p, sc);
    return p;
}
