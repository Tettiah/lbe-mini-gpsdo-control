/*
 * gtk-alerts.c - the GTK app's Alerts and Events pages, the still-running message, the reports, and the switches
 *                "Read-only", "Hide the position" and "Ready after" of the Settings page
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../../license.txt)
 *
 * Part of lbe-mini-gpsdo-control-gtk.c (#included there, not compiled on its own).
 *
 * The rules are the core's (monitor_check(), own_lockoff(), heartbeat_due(), period_run(), events_read()); this file
 * holds the controls and hands over their values. Who acts: the program that has the device. While that is a
 * service or another copy of the app, this one still shows alerts by its own limits, but it runs no action, writes no
 * event of the device, sends no message, makes no report and leaves the output alone (owner_acts()). The text
 * screen (tui) does none of this itself, so beside it the app goes on acting, except for the output.
 *
 * Reading the event log, making a report and writing files are done one after the other on a thread of their own
 * (task()), with a copy of what they need; the results come back through g_idle_add().
 */

static GtkWidget *g_al_hold, *g_al_sats, *g_al_cno, *g_al_hov, *g_al_beat_on, *g_al_beat, *g_al_rep, *g_al_rep_send,
                 *g_al_rep_now, *g_al_rep_state, *g_al_off_on, *g_al_off_min;
static GtkWidget *g_al_own[16], *g_al_why[4];      /* greyed while the device's owner does it; and what says so */
static int g_al_nown;
static alert_cfg_t g_al_cfg = { ALERT_HOLD_S, 0, 0, 0 };
static int g_al_hours, g_al_kind;                  /* still running and reports: 0 = off */
static heartbeat_t g_al_heart;
static period_state_t g_al_period;
static int g_al_making;                            /* a report is being made */
static gint64 g_al_start, g_al_last;               /* when the app started, and the last alert (0 = none yet) */
static int g_lost_ours;                            /* g_lost_clock: this app has reported the loss, and so it does the return, whoever
                                                      has the device then. 0 = the device's owner has said so itself */
static guint g_al_timer;
static GtkWidget *g_ev_view, *g_ev_scroll, *g_ev_none, *g_ev_note, *g_ro_banner, *g_ro_btn, *g_hide_btn, *g_hide_note, *g_ready_spin;
static GtkStringList *g_ev_list;                   /* a row: time, source and text with a tab between them */
static int g_ev_busy;

/* ------------------------------------------------------------------ */
/* Slow work: files and the event log                                   */
/* ------------------------------------------------------------------ */

typedef struct { void (*work)(gpointer), (*done)(gpointer); gpointer p; } task_t;
static GThreadPool *g_tasks;

static gboolean task_idle(gpointer p)
{
    task_t *t = p;
    if (!g_closed) t->done(t->p);                  /* at the end of the program the rest is left to the system */
    g_free(t);
    return G_SOURCE_REMOVE;
}
static void task_run(gpointer p, gpointer u)
{
    task_t *t = p;
    (void)u;
    t->work(t->p);
    g_idle_add(task_idle, t);
}
static void task(void (*work)(gpointer), void (*done)(gpointer), gpointer p)
{
    task_t *t = g_new0(task_t, 1);
    t->work = work; t->done = done; t->p = p;
    if (!g_tasks) g_tasks = g_thread_pool_new(task_run, NULL, 1, FALSE, NULL);
    g_thread_pool_push(g_tasks, t, NULL);
}

/* ------------------------------------------------------------------ */
/* Who acts, and what goes out                                          */
/* ------------------------------------------------------------------ */

static int owner_acts(void)
{
    int k = g_ui.via ? g_ui.via : g_ui.in_use;
    return k && k != 'T';
}

/* Every alert and recovery that the app shows: its web page, and when it is this app's to act, the event log and the actions. */
static void alert_tell(int raised, const char *line)
{
    int ours = g_lost_clock ? g_lost_ours : !owner_acts();
    web_alert(raised, line);
    if (ours) event_alert(raised, line);
    if (raised) g_al_last = g_get_monotonic_time();
    alert_actions(raised, line, ours);
}

/* From the worker: what own_lockoff() has done, or could not do. */
static void lockoff_news(const char *text)
{
    char line[320];
    alert_text(line, sizeof line, "ALERT", text);
    alert_show(1, line);
}

/* The event log's connected and disconnected, for a device of this app's own; alert_connection() writes most losses. */
static void events_connection(void)
{
    static char had[64];
    const devinfo_t *d = &g_ui.info;
    if (g_ui.connected && !g_ui.via) {
        if (strncmp(had, d->serial, sizeof had - 1) && (!g_lost_clock || !g_lost_ours))
            event_add("connected", "device connected, firmware %x.%02x", d->version >> 8, d->version & 0xFF);
        snprintf(had, sizeof had, "%.63s", d->serial);
    } else had[0] = 0;
}

static void heartbeat_tick(void)
{
    char line[320], t[330];
    if (!heartbeat_due(&g_al_heart, owner_acts() ? 0 : g_al_hours)) return;
    status_t st;
    gint64 now = g_get_monotonic_time();
    gui_status(&st, 0);
    st.reports = g_ui.reports;                     /* also while the display is paused */
    heartbeat_text(line, sizeof line, &st, g_al_last ? (now - g_al_last) / G_USEC_PER_SEC : -1, (now - g_al_start) / G_USEC_PER_SEC);
    alert_act(&g_act, 0, line, g_act.webhook[0] ? hook_done : NULL);
    snprintf(t, sizeof t, "%s\n", line);
    term_text(TK_DIM, t);
}

/* ------------------------------------------------------------------ */
/* Reports                                                              */
/* ------------------------------------------------------------------ */

typedef struct {
    ring_t r[TIERS];                               /* a copy: the graphs go on meanwhile */
    period_state_t st;
    period_t p;
    int kind, result;
    unsigned long err;
    char path[1300], brief[256], now[1024];        /* now: "Report now..." writes to this file */
} report_job_t;

static void report_free(report_job_t *j)
{
    for (int t = 0; t < TIERS; t++) free(j->r[t].a);
    free(j);
}

static report_job_t *report_job(int kind)
{
    report_job_t *j = calloc(1, sizeof *j);
    if (!j) return NULL;
    j->kind = kind;
    for (int t = 0; t < TIERS; t++) {
        size_t size = tier_def[t].cap * sizeof(sample_t);
        if (!g_ring[t].a) continue;
        if (!(j->r[t].a = malloc(size))) { report_free(j); return NULL; }
        memcpy(j->r[t].a, g_ring[t].a, size);
        j->r[t].n = g_ring[t].n;
        j->r[t].next = g_ring[t].next;
    }
    return j;
}

static void report_say(int kind, const char *s)
{
    char t[1700];
    set_label(g_al_rep_state, s);
    gtk_widget_set_visible(g_al_rep_state, *s != 0);
    if (!*s) return;
    snprintf(t, sizeof t, "%s\n", s);
    term_text(kind, t);
}

static void report_work(gpointer p)
{
    report_job_t *j = p;
    if (!j->now[0]) {
        j->result = period_run(&j->st, j->kind, j->r, 0, j->path, sizeof j->path, j->brief, sizeof j->brief);
        j->err = plat_last_error();
        return;
    }
    char text[4096];
    j->result = period_report(j->r, &j->p, hist_utc(), 0, text, sizeof text, j->brief, sizeof j->brief);
    if (!j->result) return;
    FILE *f = plat_fopen(j->now, "wb");
    int ok = f && fputs(text, f) >= 0;
    if (f) ok = !fclose(f) && ok;
    if (!ok) { j->err = plat_last_error(); j->result = -1; }
}

static void report_done(gpointer p)
{
    report_job_t *j = p;
    char t[1600], line[320];
    g_al_making = 0;
    if (j->kind == g_al_kind) g_al_period = j->st;
    if (j->result < 0) {
        snprintf(t, sizeof t, "Cannot write the report %s (error %lu). It is tried again.", j->path, j->err);
        report_say(TK_ERR, t);
    } else if (j->result) {
        snprintf(t, sizeof t, "Report written: %s", j->path);
        report_say(TK_DIM, t);
        if (checked(g_al_rep_send) && g_act.webhook[0]) {
            alert_text(line, sizeof line, "REPORT", j->brief);
            webhook_send_as(g_act.format, g_act.webhook, 0, line, hook_done);
        }
    }
    report_free(j);
}

/* Once a second, not while it is still open who has the device. The copy of the history is only made when the report of the
   last period is not known to be there. */
static void report_tick(void)
{
    static int wait;
    if (!g_al_kind || g_al_making || owner_acts() || g_ui.old == 4 || ++wait < (g_sim ? 1 : 10)) return;
    wait = 0;
    period_t p;
    period_at(&p, g_al_kind, hist_utc());
    period_before(&p);
    if (!strcmp(p.name, g_al_period.done) || plat_tick64_ms() < g_al_period.next) return;
    report_job_t *j = report_job(g_al_kind);
    if (!j) return;                                /* no memory now: at the next look */
    j->st = g_al_period;
    g_al_making = 1;
    task(report_work, report_done, j);
}

static void report_now_done(gpointer p)
{
    report_job_t *j = p;
    char t[1300];
    gtk_widget_set_sensitive(g_al_rep_now, TRUE);
    if (!j->result) {
        snprintf(t, sizeof t, "The history has nothing of the %s %s yet. No file was written.", j->kind == PERIOD_WEEK ? "week" : "month", j->p.name);
        report_say(TK_ERR, t);
    } else if (j->result < 0) {
        snprintf(t, sizeof t, "Cannot write %s (error %lu).", j->now, j->err);
        report_say(TK_ERR, t);
        message("Report now", t);
    } else {
        snprintf(t, sizeof t, "Report written: %s", j->now);
        report_say(TK_DIM, t);
    }
    report_free(j);
}

static void report_file(GObject *src, GAsyncResult *res, gpointer kind)
{
    GFile *f = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(src), res, NULL);
    if (!f) return;
    char *path = g_file_get_path(f);
    g_object_unref(f);
    if (path && !g_closed) {
        report_job_t *j = strlen(path) < sizeof j->now ? report_job(GPOINTER_TO_INT(kind)) : NULL;
        if (!j) message("Report now", strlen(path) < sizeof j->now ? "Not enough memory. No file was written." : "The file's name is too long. No file was written.");
        else {
            snprintf(j->now, sizeof j->now, "%s", path);
            period_at(&j->p, j->kind, hist_utc());
            gtk_widget_set_sensitive(g_al_rep_now, FALSE);
            task(report_work, report_now_done, j);
        }
    }
    g_free(path);
}

/* The week or month chosen in the list, so far; with "Off" the month. */
static void on_report_now(GtkButton *b, gpointer u)
{
    (void)b; (void)u;
    int kind = g_al_kind ? g_al_kind : PERIOD_MONTH;
    char name[80];
    period_t p;
    period_at(&p, kind, hist_utc());
    snprintf(name, sizeof name, "report-%s-so-far.txt", p.name);
    GtkFileDialog *d = gtk_file_dialog_new();
    gtk_file_dialog_set_title(d, kind == PERIOD_WEEK ? "Report of this week, so far" : "Report of this month, so far");
    GListModel *fl = filters("Text files (*.txt)", "*.txt");
    gtk_file_dialog_set_filters(d, fl);
    g_object_unref(fl);
    gtk_file_dialog_set_initial_name(d, name);
    gtk_file_dialog_save(d, GTK_WINDOW(g_win), NULL, report_file, GINT_TO_POINTER(kind));
    g_object_unref(d);
}

/* ------------------------------------------------------------------ */
/* The Alerts page                                                      */
/* ------------------------------------------------------------------ */

/* A number of the key file; one that is out of range (edited by hand) counts as not there. */
static int conf_number(const char *k, int def, int lo, int hi)
{
    int v = conf_int(k, def);
    return v < lo || v > hi ? def : v;
}

static int spin_value(GtkWidget *w) { return gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(w)); }

/* A box for a whole number. The wheel scrolls the page and never changes a setting on the way. */
static GtkWidget *spin(const char *id, const char *spoken, int lo, int hi, int value, GCallback cb, const char *key)
{
    GtkWidget *w = gtk_spin_button_new_with_range(lo, hi, 1);
    gtk_spin_button_set_numeric(GTK_SPIN_BUTTON(w), TRUE);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(w), value);
    GListModel *l = gtk_widget_observe_controllers(w);
    for (guint i = g_list_model_get_n_items(l); i-- > 0; ) {
        GtkEventController *c = g_list_model_get_item(l, i);
        if (GTK_IS_EVENT_CONTROLLER_SCROLL(c)) gtk_event_controller_set_propagation_phase(c, GTK_PHASE_NONE);
        g_object_unref(c);
    }
    g_object_unref(l);
    g_signal_connect(w, "value-changed", cb, (gpointer)key);
    say_name(w, spoken);
    name(w, id);
    return w;
}

/* What the controls say, for the tick, the monitor and the worker. */
static void alerts_read(void)
{
    g_al_cfg = (alert_cfg_t){ spin_value(g_al_hold), spin_value(g_al_sats), spin_value(g_al_cno), spin_value(g_al_hov) };
    g_al_hours = checked(g_al_beat_on) ? spin_value(g_al_beat) : 0;
    int kind = (int)gtk_drop_down_get_selected(GTK_DROP_DOWN(g_al_rep));
    kind = kind > PERIOD_MONTH ? PERIOD_OFF : kind;
    if (kind != g_al_kind) memset(&g_al_period, 0, sizeof g_al_period);
    g_al_kind = kind;
    plat_atomic_xchg(&g_lockoff_min, checked(g_al_off_on) ? spin_value(g_al_off_min) : 0);
}

static void on_al_number(GtkSpinButton *s, gpointer key)
{
    if (g_updating) return;
    conf_set_int(key, gtk_spin_button_get_value_as_int(s));
    alerts_read();
}

static void on_al_beat(GtkWidget *w, gpointer u)
{
    (void)w; (void)u;
    if (g_updating) return;
    alerts_read();
    conf_set_int("heartbeat", g_al_hours);
}

static void on_al_check(GtkCheckButton *b, gpointer key)
{
    if (g_updating) return;
    conf_set_int(key, gtk_check_button_get_active(b));
    alerts_read();
}

static void on_al_report(GObject *o, GParamSpec *ps, gpointer u)
{
    (void)o; (void)ps; (void)u;
    if (g_updating) return;
    alerts_read();
    conf_set_int("report", g_al_kind);
    report_say(TK_DIM, "");
}

/* A part that the device's owner does itself. */
static GtkWidget *owned(GtkWidget *w)
{
    if (g_al_nown < (int)(sizeof g_al_own / sizeof g_al_own[0])) g_al_own[g_al_nown++] = w;
    return w;
}

static GtkWidget *why_label(int i)
{
    char n[16];
    g_al_why[i] = mklabel("", 1);
    gtk_widget_add_css_class(g_al_why[i], "small");
    gtk_widget_set_visible(g_al_why[i], FALSE);
    snprintf(n, sizeof n, "al-why%d", i);
    name(g_al_why[i], n);
    return g_al_why[i];
}

/* With every change of who has the device. */
static void alerts_owner_shown(void)
{
    int k = g_ui.via ? g_ui.via : g_ui.in_use, theirs = owner_acts();
    const char *who = k == 'A' ? "The copy of the app that has the device does this." :
                      "The service that has the device does this. See its configuration file.";
    for (int i = 0; i < g_al_nown; i++) gtk_widget_set_sensitive(g_al_own[i], !theirs);
    for (int i = 0; i < 4; i++) {
        int tui = i == 3 && k == 'T';                  /* the last one: the output, which only the owner can switch */
        set_label(g_al_why[i], tui ? "The text screen (tui) has the device: this app cannot switch the output off." : who);
        gtk_widget_set_visible(g_al_why[i], theirs || tui);
        if (i == 3) { gtk_widget_set_sensitive(g_al_off_on, !theirs && !tui); gtk_widget_set_sensitive(g_al_off_min, !theirs && !tui); }
    }
}

static void row_add(GtkWidget *g, int *y, const char *before, GtkWidget *w, const char *after)
{
    GtkWidget *r = hbox(8);
    if (before) add(r, mklabel(before, 0));
    add(r, w);
    if (after) add(r, mklabel(after, 0));
    gtk_grid_attach(GTK_GRID(g), r, 1, (*y)++, 2, 1);
}

static GtkWidget *page_alerts(void)
{
    GtkWidget *in, *p = scroll_page(&in), *g = grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(g), 8);
    int y = 0;
#define HEAD(s) gtk_grid_attach(GTK_GRID(g), head(s), 0, y++, 3, 1)
#define WIDE(w) gtk_grid_attach(GTK_GRID(g), w, 1, y++, 2, 1)
    HEAD("Alert actions: when an alert is raised or recovers");
    g_evlog = check("Write it to the system log (syslog)", 0, G_CALLBACK(on_actions), NULL);
    name(g_evlog, "act-system-log");
#if !WIN_BUILD
    WIDE(owned(g_evlog));
#endif
    grid_label(g, y, "Run command");
    g_run_cmd = entry("", 520, G_CALLBACK(on_actions), NULL);
    gtk_entry_set_placeholder_text(GTK_ENTRY(g_run_cmd), "e.g. a shell script with its full path; the help guide has one that keeps a list");
    gtk_entry_set_max_length(GTK_ENTRY(g_run_cmd), 511);
    say_name(g_run_cmd, "Run command");
    name(g_run_cmd, "act-command");
    WIDE(owned(g_run_cmd));
    grid_label(g, y, "Webhook URL");
    GtkWidget *hr = hbox(8);
    g_hook = entry("", 432, G_CALLBACK(on_actions), NULL);
    gtk_entry_set_placeholder_text(GTK_ENTRY(g_hook), "https://...");
    gtk_entry_set_max_length(GTK_ENTRY(g_hook), 511);
    say_name(g_hook, "Webhook URL");
    name(g_hook, "act-webhook");
    g_hook_test = button("Test", G_CALLBACK(on_hook_test), NULL);
    name(g_hook_test, "hook-test");
    add(hr, g_hook);
    add(hr, g_hook_test);
    WIDE(owned(hr));
    grid_label(g, y, "Message format");
    static const char *const formats[] = { "Automatic", "JSON", "Text for ntfy", NULL };      /* HOOK_AUTO ... */
    g_hook_fmt = dropdown(formats, 0, G_CALLBACK(on_hook_format), NULL);
    gtk_widget_set_halign(g_hook_fmt, GTK_ALIGN_START);
    say_name(g_hook_fmt, "Message format");
    name(g_hook_fmt, "act-format");
    GtkWidget *fr = hbox(12);
    add(fr, owned(g_hook_fmt));
    g_act_state = mklabel("", 1);
    gtk_label_set_wrap(GTK_LABEL(g_act_state), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(g_act_state), 70);
    gtk_widget_add_css_class(g_act_state, "small");
    name(g_act_state, "act-state");
    add(fr, g_act_state);
    WIDE(fr);
    WIDE(why_label(0));

    HEAD("What is reported");
    WIDE(mklabel("GPS signal, GPS fix and PLL lock: always. A limit of 0 is off.", 0));
    g_al_hold = spin("alert-hold", "A change must last this many seconds", 0, ALERT_HOLD_MAX, ALERT_HOLD_S, G_CALLBACK(on_al_number), "alert-hold");
    row_add(g, &y, "A change must last", g_al_hold, "s");
    g_al_sats = spin("alert-sats", "Fewer than this many satellites in use, 0 is off", 0, ALERT_SATS_MAX, 0, G_CALLBACK(on_al_number), "alert-sats");
    row_add(g, &y, "Fewer than", g_al_sats, "satellites in use");
    g_al_cno = spin("alert-signal", "Mean signal below this many dBHz, 0 is off", 0, ALERT_CNO_MAX, 0, G_CALLBACK(on_al_number), "alert-signal");
    row_add(g, &y, "Mean signal below", g_al_cno, "dBHz");
    g_al_hov = spin("alert-holdover", "Holdover longer than this many minutes, 0 is off", 0, ALERT_HOLDOVER_MAX, 0, G_CALLBACK(on_al_number), "alert-holdover");
    row_add(g, &y, "Holdover longer than", g_al_hov, "min");

    HEAD("Still running");
    GtkWidget *r = hbox(8);
    g_al_beat_on = check("Send a message every", 0, G_CALLBACK(on_al_beat), NULL);
    name(g_al_beat_on, "heartbeat-on");
    g_al_beat = spin("heartbeat", "Hours between two messages", 1, HEARTBEAT_MAX, 24, G_CALLBACK(on_al_beat), NULL);
    add(r, g_al_beat_on);
    add(r, g_al_beat);
    add(r, mklabel("hours", 0));
    WIDE(owned(r));
    WIDE(why_label(1));

    HEAD("Reports");
    r = hbox(8);
    static const char *const periods[] = { "Off", "Every week", "Every month", NULL };        /* PERIOD_OFF ... */
    g_al_rep = dropdown(periods, 0, G_CALLBACK(on_al_report), NULL);
    say_name(g_al_rep, "Reports");
    name(g_al_rep, "report");
    g_al_rep_send = check("Send the main figures as a message", 0, G_CALLBACK(on_al_check), "report-send");
    name(g_al_rep_send, "report-send");
    g_al_rep_now = button("Report now...", G_CALLBACK(on_report_now), NULL);
    gtk_widget_set_tooltip_text(g_al_rep_now, "The week or month so far, to a file. With Off: the month.");
    name(g_al_rep_now, "report-now");
    add(r, owned(g_al_rep));
    add(r, owned(g_al_rep_send));
    add(r, g_al_rep_now);
    WIDE(r);
    g_al_rep_state = mklabel("", 1);
    gtk_widget_add_css_class(g_al_rep_state, "small");
    gtk_label_set_wrap(GTK_LABEL(g_al_rep_state), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(g_al_rep_state), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_max_width_chars(GTK_LABEL(g_al_rep_state), 90);
    gtk_label_set_selectable(GTK_LABEL(g_al_rep_state), TRUE);
    gtk_widget_set_visible(g_al_rep_state, FALSE);
    name(g_al_rep_state, "report-state");
    WIDE(g_al_rep_state);
    WIDE(why_label(2));

    HEAD("Output off after a long loss of lock");
    r = hbox(8);
    g_al_off_on = check("Switch the output off when the PLL has had no lock for", 0, G_CALLBACK(on_al_check), "lock-off");
    name(g_al_off_on, "lock-off");
    g_al_off_min = spin("lock-off-min", "Minutes without lock until the output is switched off", LOCKOFF_MIN, LOCKOFF_MAX, LOCKOFF_DEFAULT, G_CALLBACK(on_al_number), "lock-off-min");
    add(r, g_al_off_on);
    add(r, g_al_off_min);
    add(r, mklabel("minutes", 0));
    WIDE(r);
    GtkWidget *stays = mklabel("The output stays off until you switch it on again.", 1);
    WIDE(stays);
    WIDE(why_label(3));
#undef HEAD
#undef WIDE
    add(in, g);
    char dir[1100], t[2600];
    if (!data_dir(dir, sizeof dir, 0)) snprintf(dir, sizeof dir, "the program's data folder");
    snprintf(t, sizeof t, "The command runs without a window and without waiting; GPSDO_ALERT holds the alert and GPSDO_RAISED is 1 for "
             "an alert, 0 for a recovery or a message. Give files a full path. The webhook gets a JSON post with \"text\" and \"content\", "
             "which Slack, Discord, Mattermost and Home Assistant accept, or plain text for ntfy; Automatic takes ntfy when the "
             "address's host is ntfy.sh or begins with ntfy.\n"
             "The satellite and signal limits wait while the GPS signal or the fix is lost, and for 30 s after it is back.\n"
             "The still-running message goes through the same actions, the first one after one period. Reports are text files in %s%creports, "
             "from the history on this computer, written when a week (from Monday) or a month has ended, by local time; their main figures "
             "go to the webhook only.\n"
             "All of this works only while this app is open. For a device that is watched all the time use the background service.",
             dir, G_DIR_SEPARATOR);
    GtkWidget *nt = note(t, 640);
    gtk_label_set_wrap_mode(GTK_LABEL(nt), PANGO_WRAP_WORD_CHAR);
    add(in, nt);
    return p;
}

/* ------------------------------------------------------------------ */
/* The Events page                                                      */
/* ------------------------------------------------------------------ */

#define EV_ROWS 500

typedef struct { int max, n, system, result; event_t *e; char path[1024]; } events_job_t;

/* The folder of the system service's event log, when that is another one than this user's. 1 = dir. */
static int events_second(char *dir, size_t n)
{
    char own[1100];
    return data_dir(dir, n, 1) && data_dir(own, sizeof own, 0) && strcmp(own, dir) && g_file_test(dir, G_FILE_TEST_IS_DIR);
}

static int event_older(const void *a, const void *b)
{
    long long x = ((const event_t *)a)->utc, y = ((const event_t *)b)->utc;
    return x < y ? -1 : x > y;
}

/* The newest max events, oldest first (0 = all); system: with those of the system service, which has the device. */
static void events_work(gpointer p)
{
    events_job_t *j = p;
    j->n = events_read(&j->e, j->max, 0, 0);
    if (j->system && j->n >= 0) {
        event_t *s, *both;
        int n = events_read(&s, j->max, 0, 1);
        if (n > 0 && (both = malloc((size_t)(j->n + n) * sizeof *both))) {
            if (j->n) memcpy(both, j->e, (size_t)j->n * sizeof *both);
            memcpy(both + j->n, s, (size_t)n * sizeof *both);
            n += j->n;
            qsort(both, (size_t)n, sizeof *both, event_older);        /* seconds only: of the same second either may come first */
            int skip = j->max && n > j->max ? n - j->max : 0;
            memmove(both, both + skip, (size_t)(n - skip) * sizeof *both);
            free(j->e);
            j->e = both;
            j->n = n - skip;
        }
        if (n > 0) free(s);
    }
    if (j->path[0] && j->n > 0) j->result = events_export(j->path, j->e, j->n);
}

static char *event_row(const event_t *e)
{
    plat_tm_t t = { 0 };
    plat_100ns_to_tm((e->utc + 11644473600LL) * 10000000, &t);
    char *src = g_utf8_make_valid(e->source, -1), *text = g_utf8_make_valid(e->text, -1);
    char *s = g_strdup_printf("%04d-%02d-%02d %02d:%02d:%02d\t%s\t%s", t.year, t.mon, t.day, t.hour, t.min, t.sec, src, text);
    g_free(src);
    g_free(text);
    return s;
}

/* The list in the window, newest first. Only what is new is put in, so that the place and the chosen row stay. */
static void events_shown(gpointer p)
{
    events_job_t *j = p;
    char dir[1100] = "", t[1300];
    g_ev_busy = 0;
    data_dir(dir, sizeof dir, 0);
    int top = gtk_adjustment_get_value(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(g_ev_scroll))) < 1;
    guint had = g_list_model_get_n_items(G_LIST_MODEL(g_ev_list)), n = j->n > 0 ? (guint)j->n : 0, fresh = n;
    char **row = g_new0(char *, n + 1);
    for (guint i = 0; i < n; i++) row[i] = event_row(&j->e[n - 1 - i]);
    for (guint k = 0; k < n && had; k++) {             /* the old rows begin at k in the new ones? */
        guint i = 0;
        while (i < had && k + i < n && !strcmp(row[k + i], gtk_string_list_get_string(g_ev_list, i))) i++;
        if (k + i == n) { fresh = k; break; }
    }
    if (fresh == n) gtk_string_list_splice(g_ev_list, 0, had, (const char *const *)row);
    else {
        guint stay = n - fresh;
        if (had > stay) gtk_string_list_splice(g_ev_list, stay, had - stay, NULL);
        char *cut = row[fresh];
        row[fresh] = NULL;
        if (fresh) gtk_string_list_splice(g_ev_list, 0, 0, (const char *const *)row);
        row[fresh] = cut;
    }
    g_strfreev(row);
    for (GtkWidget *w = gtk_widget_get_first_child(g_ev_view); w && top && n; w = gtk_widget_get_next_sibling(w))      /* GTK keeps the old first row in place */
        if (GTK_IS_LIST_VIEW(w)) gtk_widget_activate_action(w, "list.scroll-to-item", "u", 0u);
    if (j->n < 0) snprintf(t, sizeof t, j->n == -2 ? "The event log in %s cannot be read. May this user read there?" : "Not enough memory for the event log.", dir);
    else snprintf(t, sizeof t, "No events yet.");
    set_label(g_ev_none, t);
    gtk_widget_set_visible(g_ev_none, n == 0);
    gtk_widget_set_visible(g_ev_scroll, n > 0);
    if (n) snprintf(t, sizeof t, "%u event%s shown, newest first, from events.csv in %s%s", n, n == 1 ? "" : "s", dir,
                    j->system ? ", with those of the system service." : ".");
    else t[0] = 0;
    set_label(g_ev_note, t);
    free(j->e);
    free(j);
}

/* Looks whether the files have changed since the list was read, and reads them again then, or when asked to. */
static void events_look(int always)
{
    static struct { gint64 size, time; } was[2];
    char dir[1100];
    int changed = always, second = g_ui.via == 'S' && events_second(dir, sizeof dir);
    if (g_ev_busy) return;
    for (int i = 0; i < 2; i++) {
        GStatBuf s = { 0 };
        if (i ? second && data_dir(dir, sizeof dir, 1) : data_dir(dir, sizeof dir, 0)) {
            char *f = g_build_filename(dir, "events.csv", NULL);
            if (g_stat(f, &s)) memset(&s, 0, sizeof s);
            g_free(f);
        }
        if (was[i].size != s.st_size || was[i].time != (gint64)s.st_mtime) changed = 1;
        was[i].size = s.st_size;
        was[i].time = (gint64)s.st_mtime;
    }
    if (!changed) return;
    events_job_t *j = calloc(1, sizeof *j);
    if (!j) return;
    j->max = EV_ROWS;
    j->system = second;
    g_ev_busy = 1;
    task(events_work, events_shown, j);
}

static void on_ev_refresh(GtkButton *b, gpointer u) { (void)b; (void)u; events_look(1); }

static void events_exported(gpointer p)
{
    events_job_t *j = p;
    char t[1300];
    if (j->n < 0) snprintf(t, sizeof t, "The event log cannot be read. No file was written.");
    else if (!j->n) snprintf(t, sizeof t, "No events yet. No file was written.");
    else if (j->result) snprintf(t, sizeof t, "Cannot write %s.", j->path);
    else snprintf(t, sizeof t, "%d event%s written to %s.", j->n, j->n == 1 ? "" : "s", j->path);
    message("Export the event log", t);
    free(j->e);
    free(j);
}

/* 1 = path is one of the event log's own files, by whatever name: an export over it would lose what is written meanwhile. */
static int events_itself(const char *path)
{
    int same = 0;
    GFile *f = g_file_new_for_path(path);
    GFileInfo *to = g_file_query_info(f, G_FILE_ATTRIBUTE_ID_FILE, G_FILE_QUERY_INFO_NONE, NULL, NULL);
    g_object_unref(f);
    for (int i = 0; to && i < 4 && !same; i++) {
        char dir[1100];
        if (!data_dir(dir, sizeof dir, i > 1)) continue;
        f = g_file_new_build_filename(dir, i & 1 ? "events-1.csv" : "events.csv", NULL);
        GFileInfo *log = g_file_query_info(f, G_FILE_ATTRIBUTE_ID_FILE, G_FILE_QUERY_INFO_NONE, NULL, NULL);
        g_object_unref(f);
        const char *x = g_file_info_get_attribute_string(to, G_FILE_ATTRIBUTE_ID_FILE), *y = log ? g_file_info_get_attribute_string(log, G_FILE_ATTRIBUTE_ID_FILE) : NULL;
        same = x && y && !strcmp(x, y);
        if (log) g_object_unref(log);
    }
    if (to) g_object_unref(to);
    return same;
}

static void events_file(GObject *src, GAsyncResult *res, gpointer u)
{
    (void)u;
    GFile *f = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(src), res, NULL);
    if (!f) return;
    char *path = g_file_get_path(f), dir[1100];
    g_object_unref(f);
    if (path && events_itself(path)) {
        message("Export the event log", "That is the event log itself. No file was written: choose another name.");
        g_free(path);
        return;
    }
    events_job_t *j = path && !g_closed && strlen(path) < sizeof j->path ? calloc(1, sizeof *j) : NULL;
    if (j) {
        snprintf(j->path, sizeof j->path, "%s", path);
        j->system = g_ui.via == 'S' && events_second(dir, sizeof dir);
        task(events_work, events_exported, j);
    } else if (path && !g_closed) message("Export the event log", "No file was written: its name is too long, or there is not enough memory.");
    g_free(path);
}

static void on_ev_export(GtkButton *b, gpointer u)
{
    (void)b; (void)u;
    char name[80];
    time_t now = (time_t)hist_utc();
    const struct tm *g = gmtime(&now);
    snprintf(name, sizeof name, "lbe-mini-gpsdo-control-events-%04d%02d%02d.csv", g->tm_year + 1900, g->tm_mon + 1, g->tm_mday);
    GtkFileDialog *d = gtk_file_dialog_new();
    gtk_file_dialog_set_title(d, "Export the whole event log as CSV");
    GListModel *fl = filters("CSV files (*.csv)", "*.csv");
    gtk_file_dialog_set_filters(d, fl);
    g_object_unref(fl);
    gtk_file_dialog_set_initial_name(d, name);
    gtk_file_dialog_save(d, GTK_WINDOW(g_win), NULL, events_file, NULL);
    g_object_unref(d);
}

static void folder_opened(GObject *src, GAsyncResult *res, gpointer u)
{
    (void)u;
    GError *e = NULL;
    if (gtk_file_launcher_launch_finish(GTK_FILE_LAUNCHER(src), res, &e)) return;
    message("The folder could not be opened", e ? e->message : NULL);
    g_clear_error(&e);
}

static void on_ev_folder(GtkButton *b, gpointer u)
{
    (void)b; (void)u;
    char dir[1100];
    if (!data_dir(dir, sizeof dir, 0) || !g_file_test(dir, G_FILE_TEST_IS_DIR)) {
        message("Open folder", "The folder of the event log is not there yet: nothing has been written to it.");
        return;
    }
    GFile *f = g_file_new_for_path(dir);
    GtkFileLauncher *l = gtk_file_launcher_new(f);
    gtk_file_launcher_launch(l, GTK_WINDOW(g_win), NULL, folder_opened, NULL);
    g_object_unref(l);
    g_object_unref(f);
}

/* For the tests: event<row>-<column>; the row changes when new ones come in above. */
static void ev_named(GtkListItem *it, GParamSpec *ps, gpointer col)
{
    char n[40];
    (void)ps;
    snprintf(n, sizeof n, "event%u-%d", gtk_list_item_get_position(it), GPOINTER_TO_INT(col));
    if (gtk_list_item_get_child(it)) name(gtk_list_item_get_child(it), n);
}

static void ev_setup(GtkSignalListItemFactory *f, GtkListItem *it, gpointer col)
{
    (void)f;
    GtkWidget *l = mklabel("", 0);
    if (GPOINTER_TO_INT(col) == 2) gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
    else gtk_label_set_width_chars(GTK_LABEL(l), GPOINTER_TO_INT(col) ? 9 : 20);      /* wide enough at every text size */
    gtk_list_item_set_child(it, l);
    g_signal_connect(it, "notify::position", G_CALLBACK(ev_named), col);
}

static void ev_bind(GtkSignalListItemFactory *f, GtkListItem *it, gpointer col)
{
    (void)f;
    int c = GPOINTER_TO_INT(col);
    GtkWidget *l = gtk_list_item_get_child(it);
    char **part = g_strsplit(gtk_string_object_get_string(gtk_list_item_get_item(it)), "\t", 3);
    if (g_strv_length(part) == 3) {
        gtk_label_set_text(GTK_LABEL(l), part[c]);
        gtk_widget_set_tooltip_text(l, c == 2 && strlen(part[c]) > 60 ? part[c] : NULL);     /* in case it is cut off */
    }
    g_strfreev(part);
    ev_named(it, NULL, col);
}

static GtkWidget *page_events(void)
{
    static const char *const cols[3] = { "Time (UTC)", "Source", "Event" };
    GtkWidget *p = page_box(), *row = hbox(8);
    GtkWidget *rf = button("Refresh", G_CALLBACK(on_ev_refresh), NULL), *ex = button("Export...", G_CALLBACK(on_ev_export), NULL),
              *of = button("Open folder", G_CALLBACK(on_ev_folder), NULL);
    name(rf, "events-refresh");
    name(ex, "events-export");
    name(of, "events-folder");
    add(row, rf); add(row, ex); add(row, of);
    add(p, row);
    g_ev_list = gtk_string_list_new(NULL);
    GtkSingleSelection *sel = gtk_single_selection_new(G_LIST_MODEL(g_ev_list));
    gtk_single_selection_set_autoselect(sel, FALSE);
    gtk_single_selection_set_can_unselect(sel, TRUE);
    g_ev_view = gtk_column_view_new(GTK_SELECTION_MODEL(sel));
    gtk_column_view_set_show_row_separators(GTK_COLUMN_VIEW(g_ev_view), TRUE);
    gtk_widget_add_css_class(g_ev_view, "events");
    say_name(g_ev_view, "Events, newest first");
    for (int i = 0; i < 3; i++) {
        GtkListItemFactory *f = gtk_signal_list_item_factory_new();
        g_signal_connect(f, "setup", G_CALLBACK(ev_setup), GINT_TO_POINTER(i));
        g_signal_connect(f, "bind", G_CALLBACK(ev_bind), GINT_TO_POINTER(i));
        GtkColumnViewColumn *c = gtk_column_view_column_new(cols[i], f);
        gtk_column_view_column_set_expand(c, i == 2);
        gtk_column_view_append_column(GTK_COLUMN_VIEW(g_ev_view), c);
        g_object_unref(c);
    }
    g_ev_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(g_ev_scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(g_ev_scroll), g_ev_view);
    gtk_widget_set_vexpand(g_ev_scroll, TRUE);
    gtk_widget_set_visible(g_ev_scroll, FALSE);
    add(p, g_ev_scroll);
    g_ev_none = mklabel("No events yet.", 0);
    gtk_label_set_wrap(GTK_LABEL(g_ev_none), TRUE);
    gtk_widget_set_vexpand(g_ev_none, TRUE);
    gtk_widget_set_valign(g_ev_none, GTK_ALIGN_START);
    gtk_widget_set_margin_top(g_ev_none, 8);
    name(g_ev_none, "events-none");
    add(p, g_ev_none);
    g_ev_note = mklabel("", 1);
    gtk_widget_add_css_class(g_ev_note, "small");
    gtk_label_set_ellipsize(GTK_LABEL(g_ev_note), PANGO_ELLIPSIZE_MIDDLE);
    name(g_ev_note, "events-note");
    add(p, g_ev_note);
    return p;
}

/* ------------------------------------------------------------------ */
/* Read-only, Hide the position, Ready after                            */
/* ------------------------------------------------------------------ */

/* 1 = this app may change the device now: for the controls that do so. */
static int can_write(void) { return g_ui.connected && !g_read_only && !(g_ui.via && g_ui.their_ro); }

/* At once on a change, here or at the owner of the device. The hidden position itself: hide_turn() in gtk-state.c. */
static void switches_shown(void)
{
    static int was_ro = -1;
    int ro = g_read_only ? 1 : g_ui.via && g_ui.their_ro ? 2 : 0;
    GtkWidget *change[] = { g_output, g_drive, g_write, g_factory, g_load };
    for (unsigned k = 0; k < sizeof change / sizeof change[0]; k++) gtk_widget_set_sensitive(change[k], can_write());
    if (ro != was_ro) {
        char t[200];
        was_ro = ro;
        snprintf(t, sizeof t, ro == 1 ? "Read-only: nothing can be changed from this app. Switch it off on the Settings page."
                                      : "Read-only: %s refuses every change of the device.", holder_name());
        set_label(g_ro_banner, t);
        gtk_widget_set_visible(g_ro_banner, ro != 0);
    }
    set_label(g_hide_note, hidden_theirs() ? "The program that has the device hides the position, so it is hidden here too."
              : "Left out of the pages, the terminal, NMEA and copied text; the plots show metres from the average. The UBX bridge does not run.");
}

static void on_read_only(GtkCheckButton *b, gpointer u)
{
    (void)u;
    if (g_updating) return;
    plat_atomic_xchg(&g_read_only, gtk_check_button_get_active(b));
    conf_set_int("read-only", (int)g_read_only);
    switches_shown();
}

static void on_hide(GtkCheckButton *b, gpointer u)
{
    (void)u;
    if (g_updating) return;
    conf_set_int("hide-position", gtk_check_button_get_active(b));
    hide_turn();
    switches_shown();
}

static void on_ready(GtkSpinButton *s, gpointer u)
{
    (void)u;
    if (g_updating) return;
    g_ready_limit_s = gtk_spin_button_get_value_as_int(s) * 60;
    conf_set_int("ready-after", g_ready_limit_s / 60);
}

/* In main(), before the worker opens the device: nothing may be written, or shown, before these are known. */
static void switches_load(void)
{
    plat_atomic_xchg(&g_read_only, conf_int("read-only", 0) != 0);
    g_hide_pos = conf_int("hide-position", 0) != 0;
    g_ready_limit_s = 60 * conf_number("ready-after", READY_LIMIT_S / 60, 1, 1440);
}

static int set_row(GtkWidget *grid, int y, const char *what, GtkWidget *w);
static int switches_rows(GtkWidget *grid, int y)
{
    GtkWidget *b = vbox(2);
    g_ro_btn = check("Read-only", (int)g_read_only, G_CALLBACK(on_read_only), NULL);
    name(g_ro_btn, "read-only");
    add(b, g_ro_btn);
    add(b, note("No change of frequency, output, drive or registers can be made from this app.", 600));
    y = set_row(grid, y, "Device", b);
    b = hbox(8);
    g_ready_spin = spin("ready-after", "Ready after this many minutes of lock", 1, 1440, g_ready_limit_s / 60, G_CALLBACK(on_ready), NULL);
    add(b, mklabel("Ready after", 0));
    add(b, g_ready_spin);
    add(b, mklabel("minutes of lock", 0));
    y = set_row(grid, y, NULL, b);
    b = vbox(2);
    g_hide_btn = check("Hide the position", conf_int("hide-position", 0) != 0, G_CALLBACK(on_hide), NULL);
    name(g_hide_btn, "hide-position");
    g_hide_note = note("", 600);
    name(g_hide_note, "hide-note");
    add(b, g_hide_btn);
    add(b, g_hide_note);
    return set_row(grid, y, "Privacy", b);
}

/* ------------------------------------------------------------------ */
/* Start, once a second, end                                            */
/* ------------------------------------------------------------------ */

/* The settings file could not be written: said once, until it can be written again. */
static void conf_failed(const char *why)
{
    static int said;
    char t[1500];
    if (!why) { said = 0; return; }
    if (said || !g_term_buf || g_closed) return;
    said = 1;
    snprintf(t, sizeof t, "The settings could not be saved to %s: %s\n", g_conf_path, why);
    term_text(TK_ERR, t);
    set_label(g_status[1], "The settings could not be saved: see the terminal");
}

/* The colours of the list, with every change of the theme. */
static void alerts_theme(void)
{
    static GtkCssProvider *css;
    char t[1500], back[8], text[8], line[8], top[8], sel[8];
    if (!css) {
        css = gtk_css_provider_new();
        gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    }
    hex(back, g_dark ? D_EDIT : GFX_RGB(255, 255, 255));
    hex(text, TC(GFX_RGB(25, 25, 25), GFX_RGB(232, 232, 232)));
    hex(line, g_dark ? D_BORDER : GFX_RGB(218, 218, 218));
    hex(top, g_dark ? page_colour() : GFX_RGB(240, 240, 240));
    hex(sel, g_dark ? GFX_RGB(30, 70, 110) : GFX_RGB(204, 228, 247));
    snprintf(t, sizeof t,
        ".page columnview.events, .page columnview.events listview, .page columnview.events row { background-color: %s; color: %s; }\n"
        ".page columnview.events { border: 1px solid %s; }\n"
        ".page columnview.events row { border-color: %s; }\n"
        ".page columnview.events row:selected { background-color: %s; }\n"
        ".page columnview.events > header > button { background-color: %s; background-image: none; color: %s; border: none;"
        " border-bottom: 1px solid %s; border-radius: 0; box-shadow: none; font-weight: 600; }\n",
        back, text, line, line, sel, top, text, line);
    gtk_css_provider_load_from_string(css, t);
}

static gboolean alerts_tick(gpointer u)
{
    (void)u;
    if (g_closed) { g_al_timer = 0; return G_SOURCE_REMOVE; }
    heartbeat_tick();
    report_tick();
    if (g_page == PG_EVENTS) events_look(0);
    return G_SOURCE_CONTINUE;
}

/* In activate(), when every page is there. */
static void alerts_load(void)
{
    g_ro_banner = mklabel("", 0);
    gtk_widget_add_css_class(g_ro_banner, "warn");
    gtk_label_set_wrap(GTK_LABEL(g_ro_banner), TRUE);
    gtk_widget_set_visible(g_ro_banner, FALSE);
    name(g_ro_banner, "read-only-note");
    name(g_ref_note, "reference-note");
    gtk_box_prepend(GTK_BOX(gtk_stack_get_child_by_name(GTK_STACK(g_stack), pages[PG_FREQ].key)), g_ro_banner);
    gtk_label_set_ellipsize(GTK_LABEL(g_status[1]), PANGO_ELLIPSIZE_END);         /* a long alert must not widen the window */
    static const struct { GtkWidget **w; const char *key; int lo, hi, def; } num[] = {
        { &g_al_hold, "alert-hold", 0, ALERT_HOLD_MAX, ALERT_HOLD_S }, { &g_al_sats, "alert-sats", 0, ALERT_SATS_MAX, 0 },
        { &g_al_cno, "alert-signal", 0, ALERT_CNO_MAX, 0 }, { &g_al_hov, "alert-holdover", 0, ALERT_HOLDOVER_MAX, 0 },
        { &g_al_off_min, "lock-off-min", LOCKOFF_MIN, LOCKOFF_MAX, LOCKOFF_DEFAULT } };
    g_updating++;
    for (unsigned i = 0; i < sizeof num / sizeof num[0]; i++)
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(*num[i].w), conf_number(num[i].key, num[i].def, num[i].lo, num[i].hi));
    int hours = conf_number("heartbeat", 0, 0, HEARTBEAT_MAX);
    if (hours) gtk_spin_button_set_value(GTK_SPIN_BUTTON(g_al_beat), hours);
    g_updating--;
    set_check(g_al_beat_on, hours > 0);
    set_check(g_al_rep_send, conf_int("report-send", 0) != 0);
    set_check(g_al_off_on, conf_int("lock-off", 0) != 0);
    g_updating++;
    gtk_drop_down_set_selected(GTK_DROP_DOWN(g_al_rep), (guint)conf_number("report", PERIOD_OFF, PERIOD_OFF, PERIOD_MONTH));
    g_updating--;
    alerts_read();
    alerts_owner_shown();
    switches_shown();
    g_al_start = g_get_monotonic_time();
    g_al_timer = g_timeout_add(1000, alerts_tick, NULL);
}

static void alerts_close(void)
{
    /* a number that was typed and not left yet counts as well */
    GtkWidget *typed[] = { g_al_hold, g_al_sats, g_al_cno, g_al_hov, g_al_beat, g_al_off_min, g_ready_spin, g_ntp_delay };
    for (unsigned i = 0; g_al_timer && i < sizeof typed / sizeof typed[0]; i++) gtk_spin_button_update(GTK_SPIN_BUTTON(typed[i]));
    if (g_al_timer) { g_source_remove(g_al_timer); g_al_timer = 0; }
    if (g_tasks) { g_thread_pool_free(g_tasks, FALSE, TRUE); g_tasks = NULL; }    /* a file that is being written is finished */
}
