/*
 * gtk-servers.c - the GTK app's NMEA server, NTP server and Automation pages
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../../license.txt)
 *
 * Part of lbe-mini-gpsdo-control-gtk.c (#included there, not compiled on its own). Phase 8.
 *
 * The same servers as the Windows app, from the same core: NMEA 0183 over TCP, the experimental NTP server,
 * the status server (/status, /metrics) and the UBX bridge; the alert actions (system log, a command, a
 * webhook; their controls are in gtk-alerts.c) and the automatic profiles. They behave as in the Windows app: off unless switched on before
 * (the key file remembers it), --nmea/--http/--ubx/--ntp PORT start one for this run on 127.0.0.1 only, a
 * port in use says so, and "Allow other computers" can only change while the server is off. They run on
 * the main thread from a 100 ms timer and use sockets only, never the device: the worker hands over the GPS
 * state (g_ui), the NTP time (ntp_feed() on the worker) and the receiver's bytes for the bridge (g_raw).
 * The Windows Event Log choice is the system log (syslog) here; the Windows test build leaves it out.
 */

/* One server's controls: switch, Allow other computers, port, address with Copy, and its state line. */
typedef struct { GtkWidget *on, *lan, *port, *addr, *copy, *state; } srv_ui_t;

static nmea_server_t g_nmea, g_ubxs;
static nmea_opts_t g_nopts;
static http_server_t g_http;
static actions_t g_act;
static srv_ui_t g_nmea_ui, g_ntp_ui, g_http_ui, g_ubx_ui;
static GtkWidget *g_sent[NS_COUNT], *g_talk, *g_pos_dd, *g_clients, *g_kick, *g_ntp_corr;
static GtkWidget *g_evlog, *g_run_cmd, *g_hook, *g_hook_test, *g_hook_fmt, *g_act_state;      /* on the Alerts page: gtk-alerts.c */
static GtkWidget *g_auto_conn, *g_auto_serial, *g_auto_cpath, *g_auto_time_on, *g_auto_time, *g_auto_tpath, *g_auto_state;
static long g_http_seen = -1;
static char g_alert_log[10][320];         /* the latest alerts, for Copy diagnostics */
static int g_alert_n;
static int g_auto_loading = 1;            /* until auto_load has filled the page in, changes save nothing */
static guint g_srv_timer, g_auto_timer;
static int g_ubx_shown = -1, g_ubx_paused = -1;
static ubx_framer_t g_ubx_frames;

static const char *text_of(GtkWidget *e) { return gtk_editable_get_text(GTK_EDITABLE(e)); }
static int checked(GtkWidget *c) { return gtk_check_button_get_active(GTK_CHECK_BUTTON(c)); }
static void set_check(GtkWidget *c, int on)
{
    g_updating++;
    gtk_check_button_set_active(GTK_CHECK_BUTTON(c), on);
    g_updating--;
}
static void set_entry(GtkWidget *e, const char *t)
{
    g_updating++;
    gtk_editable_set_text(GTK_EDITABLE(e), t);
    g_updating--;
}
static int port_of(GtkWidget *e) { return atoi(text_of(e)); }

/* A port box must hold a whole number from 1 to 65535; if not, t says so. */
static int port_bad(GtkWidget *e, char *t, size_t n)
{
    const char *s = text_of(e);
    char *end;
    long v = strtol(s, &end, 10);
    if (*s && !*end && v >= 1 && v <= 65535) return 0;
    snprintf(t, n, "'%s' is not a port number (1-65535).", s);
    return 1;
}

static void copy_text(GtkWidget *b, const char *s)
{
    gdk_clipboard_set_text(gtk_widget_get_clipboard(b), s);
    gtk_button_set_label(GTK_BUTTON(b), "Copied");
}

static gboolean copy_back(gpointer b)
{
    if (!g_closed && GTK_IS_BUTTON(b)) gtk_button_set_label(GTK_BUTTON(b), "Copy");
    g_object_unref(b);
    return G_SOURCE_REMOVE;
}

static void on_copy(GtkButton *b, gpointer entry)
{
    const char *t = text_of(entry);
    if (!*t) return;
    copy_text(GTK_WIDGET(b), t);
    g_timeout_add(1500, copy_back, g_object_ref(b));
}

/* host:port another program uses; once the server is open to others, this computer's network address. */
static void server_address(srv_ui_t *u, int up, const char *scheme, const char *path, int ntp)
{
    char t[120] = "", host[64] = "127.0.0.1";
    int port = port_of(u->port), lan = checked(u->lan);
    if (up && lan) {
        char ips[200];
        lan_addresses(ips, sizeof ips);
        if (*ips) snprintf(host, sizeof host, "%.*s", (int)strcspn(ips, " "), ips);
    }
    if (port >= 1 && port <= 65535) {
        if (ntp) snprintf(t, sizeof t, port != NTP_PORT ? "%s:%d" : "%s", host, port);
        else snprintf(t, sizeof t, "%s%s:%d%s", scheme, host, port, path);
    }
    set_entry(u->addr, t);
    gtk_widget_set_sensitive(u->copy, *t != 0);
}

static void srv_shown(srv_ui_t *u, int on, const char *state)
{
    set_check(u->on, on);
    gtk_widget_set_sensitive(u->port, !on);
    gtk_widget_set_sensitive(u->lan, !on);
    set_label(u->state, state);
}

static void srv_keep(const char *what, srv_ui_t *u, int on)
{
    char k[32];
    int port = port_of(u->port);
    snprintf(k, sizeof k, "%s-on", what); g_key_file_set_integer(g_conf, "settings", k, on);
    snprintf(k, sizeof k, "%s-lan", what); g_key_file_set_integer(g_conf, "settings", k, checked(u->lan));
    snprintf(k, sizeof k, "%s-port", what);
    if (port >= 1 && port <= 65535) g_key_file_set_integer(g_conf, "settings", k, port);
    conf_save();
}

static gboolean servers_tick(gpointer u);
static void timer_need(void)
{
    int any = g_nmea.up || g_ntp.up || g_http.up || g_ubxs.up;
    if (any && !g_srv_timer) g_srv_timer = g_timeout_add(100, servers_tick, NULL);
}

/* ------------------------------------------------------------------ */
/* NMEA server                                                          */
/* ------------------------------------------------------------------ */

/* The connected programs, rebuilt only when the list changes so a selection survives. */
static void nmea_clients(void)
{
    static char shown[NMEA_CLIENTS * 64] = "-";
    char now[sizeof shown] = "";
    for (int i = 0; g_nmea.up && i < NMEA_CLIENTS; i++)
        if (g_nmea.client[i] != PLAT_SOCK_INVALID) {
            size_t at = strlen(now);
            nmea_client_text(&g_nmea, i, now + at, sizeof now - at - 1);
            strcat(now, "\n");
        }
    if (!strcmp(now, shown)) return;
    strcpy(shown, now);
    GtkWidget *c;
    while ((c = gtk_widget_get_first_child(g_clients))) gtk_list_box_remove(GTK_LIST_BOX(g_clients), c);
    for (int i = 0; g_nmea.up && i < NMEA_CLIENTS; i++)
        if (g_nmea.client[i] != PLAT_SOCK_INVALID) {
            char t[64];
            nmea_client_text(&g_nmea, i, t, sizeof t);
            GtkWidget *row = gtk_list_box_row_new();
            gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), mklabel(t, 0));
            g_object_set_data(G_OBJECT(row), "slot", GINT_TO_POINTER(i));
            gtk_list_box_append(GTK_LIST_BOX(g_clients), row);
        }
    gtk_widget_set_sensitive(g_kick, FALSE);
}

static void on_client_row(GtkListBox *b, GtkListBoxRow *row, gpointer u) { (void)b; (void)u; gtk_widget_set_sensitive(g_kick, row != NULL); }

/* Disconnects the chosen program. It may connect again; untick Allow other computers to keep others out. */
static void on_kick(GtkButton *b, gpointer u)
{
    (void)b; (void)u;
    GtkListBoxRow *row = gtk_list_box_get_selected_row(GTK_LIST_BOX(g_clients));
    if (!row) return;
    int i = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "slot"));
    if (i >= 0 && i < NMEA_CLIENTS && g_nmea.client[i] != PLAT_SOCK_INVALID) nmea_drop(&g_nmea, i);
    nmea_clients();
}

static void nmea_options(int keep)
{
    unsigned mask = 0;
    for (int k = 0; k < NS_COUNT; k++) if (checked(g_sent[k])) mask |= 1u << k;
    g_nopts.sentences = mask;
    g_nopts.talker = (int)gtk_drop_down_get_selected(GTK_DROP_DOWN(g_talk));
    g_nopts.position = (int)gtk_drop_down_get_selected(GTK_DROP_DOWN(g_pos_dd));
    if (g_nopts.talker > TALK_GN) g_nopts.talker = TALK_AUTO;
    if (g_nopts.position > POS_NONE) g_nopts.position = POS_EXACT;
    gtk_widget_set_sensitive(g_sent[6], g_nopts.position != POS_NONE);   /* GLL is only a position */
    if (keep) {
        g_key_file_set_integer(g_conf, "settings", "nmea-sentences", (int)mask);
        g_key_file_set_integer(g_conf, "settings", "nmea-talker", g_nopts.talker);
        g_key_file_set_integer(g_conf, "settings", "nmea-position", g_nopts.position);
        conf_save();
    }
}
static void on_nmea_option(GObject *o, GParamSpec *ps, gpointer u) { (void)o; (void)ps; (void)u; if (!g_updating) nmea_options(1); }
static void on_sentence(GtkCheckButton *b, gpointer u) { (void)b; (void)u; if (!g_updating) nmea_options(1); }

static void nmea_tick(void)
{
    static long long sent;
    if (!g_nmea.up) return;
    int n = nmea_poll(&g_nmea);
    if (g_ui.connected && !g_paused && nmea_due(&g_ui.g, &sent)) {
        char out[NMEA_MAX];
        int len = g_nopts.sentences ? nmea_build(&g_ui.g, &g_nopts, out) : 0;
        if (len) nmea_send(&g_nmea, out, len);
    }
    char t[200];
    snprintf(t, sizeof t, "On: %s port %s, %d program%s connected%s", checked(g_nmea_ui.lan) ? "every network interface," : "127.0.0.1",
             text_of(g_nmea_ui.port), n, n == 1 ? "" : "s",
             !g_ui.connected ? " (no device)" : g_paused ? " (paused by the terminal)" : !g_nopts.sentences ? " (no sentences ticked)" :
             hide_pos() && g_nopts.position != POS_NONE ? " (position hidden: left out)" : "");
    set_label(g_nmea_ui.state, t);
    nmea_clients();
}

static void nmea_switch(int on, int keep)
{
    char t[160] = "Off";
    int port = port_of(g_nmea_ui.port);
    nmea_close(&g_nmea);
    if (on && port_bad(g_nmea_ui.port, t, sizeof t)) on = 0;
    else if (on && nmea_open(&g_nmea, port, checked(g_nmea_ui.lan))) {
        snprintf(t, sizeof t, "Cannot use port %d. Is another program using it?", port);
        on = 0;
    }
    srv_shown(&g_nmea_ui, on, t);
    server_address(&g_nmea_ui, on, "", "", 0);
    nmea_clients();
    if (on) { timer_need(); nmea_tick(); }
    if (keep) srv_keep("nmea", &g_nmea_ui, on);
}

static void on_srv_switch(GtkCheckButton *b, gpointer which);

static void nmea_load(const char *given)
{
    int on = conf_int("nmea-on", 0), port = conf_int("nmea-port", NMEA_PORT), lan = conf_int("nmea-lan", 0);
    unsigned mask = (unsigned)conf_int("nmea-sentences", NS_DEFAULT);
    int talker = conf_int("nmea-talker", TALK_AUTO), position = conf_int("nmea-position", POS_EXACT);
    char t[16];
    if (given) { port = atoi(given); on = 1; lan = 0; }       /* this computer only, for this run */
    snprintf(t, sizeof t, "%d", port);
    set_entry(g_nmea_ui.port, given ? given : t);
    set_check(g_nmea_ui.lan, lan);
    for (int k = 0; k < NS_COUNT; k++) set_check(g_sent[k], (mask >> k) & 1);
    g_updating++;
    gtk_drop_down_set_selected(GTK_DROP_DOWN(g_talk), (guint)(talker >= 0 && talker <= TALK_GN ? talker : TALK_AUTO));
    gtk_drop_down_set_selected(GTK_DROP_DOWN(g_pos_dd), (guint)(position >= 0 && position <= POS_NONE ? position : POS_EXACT));
    g_updating--;
    nmea_options(0);
    nmea_switch(on != 0, 0);
}

/* ------------------------------------------------------------------ */
/* NTP server (experimental)                                            */
/* ------------------------------------------------------------------ */

/* The Correction box: a whole number of ms that ntp --delay also accepts; if not, t says so and ms is 0. */
static int delay_bad(char *t, size_t n, int *ms)
{
    const char *s = text_of(g_ntp_corr);
    char *end;
    long v = strtol(s, &end, 10);
    *ms = 0;
    if (*s && !*end && v >= -NTP_DELAY_MAX && v <= NTP_DELAY_MAX) { *ms = (int)v; return 0; }
    snprintf(t, n, "'%s' is not a correction (-%d to %d ms).", s, NTP_DELAY_MAX, NTP_DELAY_MAX);
    return 1;
}

static void ntp_tick(void)
{
    if (!g_ntp.up) return;
    char t[400], why[160] = "";
    int ok = ntp_time(&g_ntp, mono_100ns(), NULL, NULL), ms;
    long n = g_ntp.requests;
    if (delay_bad(why, sizeof why, &ms))
        snprintf(why + strlen(why), sizeof why - strlen(why), " Still using %ld ms. ", (long)g_ntp.delay_ms);
    snprintf(t, sizeof t, "%sOn: %s. %ld request%s answered.", why,
             ok ? "serving GPS time" : !g_ui.connected ? "no device, answering as unsynchronised"
             : g_paused ? "paused by the terminal, answering as unsynchronised"
             : "waiting for GPS time, answering as unsynchronised", n, n == 1 ? "" : "s");
    if (!why[0] && checked(g_ntp_ui.lan)) {
        static char known[200];
        static uint32_t asked;
        if (!*known || plat_tick_ms() - asked > 10000) { lan_addresses(known, sizeof known); asked = plat_tick_ms(); }
        size_t at = strlen(t);
        snprintf(t + at, sizeof t - at, " This computer: %s", known);
    }
    set_label(g_ntp_ui.state, t);
}

static void ntp_switch(int on, int keep)
{
    char t[160] = "Off", why[160];
    int port = port_of(g_ntp_ui.port), delay, wrong = delay_bad(why, sizeof why, &delay);
    ntp_close(&g_ntp);
    if (on && port_bad(g_ntp_ui.port, t, sizeof t)) on = 0;
    else if (wrong) { snprintf(t, sizeof t, "%s", why); on = 0; }
    else if (on && ntp_open(&g_ntp, port, checked(g_ntp_ui.lan), delay)) { ntp_port_error(t, sizeof t, port); on = 0; }
    srv_shown(&g_ntp_ui, on, t);
    server_address(&g_ntp_ui, on, "", "", 1);
    if (on) { timer_need(); ntp_tick(); }
    if (keep) {
        srv_keep("ntp", &g_ntp_ui, on);
        if (!wrong) conf_set_int("ntp-delay", delay);
    }
}

/* The Settings page's NTP correction changed: the NTP page shows it, and a running server uses it. */
static void ntp_delay_shown(void)
{
    char t[16];
    int ms = ntp_saved_delay();
    snprintf(t, sizeof t, "%d", ms);
    if (g_ntp_corr && strcmp(text_of(g_ntp_corr), t)) set_entry(g_ntp_corr, t);
    plat_atomic_xchg(&g_ntp.delay_ms, ms);
    if (g_ntp.up) ntp_tick();
}

/* The NTP page's Correction: applies at once; a wrong one is not used, and the state line says why. */
static void on_ntp_corr(GtkEditable *e, gpointer u)
{
    (void)e; (void)u;
    if (g_updating) return;
    char why[160];
    int delay, wrong = delay_bad(why, sizeof why, &delay);
    static int shown;
    if (!wrong) {
        plat_atomic_xchg(&g_ntp.delay_ms, delay);
        conf_set_int("ntp-delay", delay);
        g_updating++;
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(g_ntp_delay), delay);
        g_updating--;
    }
    if (g_ntp.up) ntp_tick();
    else if (wrong) set_label(g_ntp_ui.state, why);
    else if (shown) set_label(g_ntp_ui.state, "Off");
    shown = wrong;
}

static void ntp_load(const char *given)
{
    int on = conf_int("ntp-on", 0), lan = conf_int("ntp-lan", 0), port = conf_int("ntp-port", NTP_PORT);
    if (!g_ntp_menu) on = 0;
    if (given) { port = atoi(given); on = 1; lan = 0; }
    char t[16];
    snprintf(t, sizeof t, "%d", port);
    set_entry(g_ntp_ui.port, given ? given : t);
    snprintf(t, sizeof t, "%d", ntp_saved_delay());
    set_entry(g_ntp_corr, t);
    set_check(g_ntp_ui.lan, lan);
    ntp_switch(on != 0, 0);
}

/* ------------------------------------------------------------------ */
/* Status server and UBX bridge                                         */
/* ------------------------------------------------------------------ */

/* What the status server and Copy diagnostics report, from the main thread's copy of the state. */
static void gui_status(status_t *st, int with_day)
{
    memset(st, 0, sizeof *st);
    st->connected = g_ui.connected;
    st->reports = g_paused ? 0 : g_ui.reports;
    st->flags = g_ui.flags;
    st->losses = g_ui.losses;
    st->holdover_s = g_ho_s;
    st->g = &g_ui.g;
    st->have_plan = g_ui.have_cfg;
    st->plan = g_ui.plan;
    st->enabled = g_ui.enabled;
    st->drive = g_ui.drive;
    st->alerts = (unsigned)g_mon.raised;
    snprintf(st->serial, sizeof st->serial, "%.40s", g_ui.info.serial);
    status_times(st);
    if (with_day) {
        report_t r;
        report_stats(&r, 86400);
        if (r.rows && r.observed) {
            unsigned seen = r.observed;
            st->have_day = 1;
            st->day_gps_pct = 100.0 * (seen - (r.gps_s > seen ? seen : r.gps_s)) / seen;
            st->day_pll_pct = 100.0 * (seen - (r.pll_s > seen ? seen : r.pll_s)) / seen;
            st->day_losses = r.gps_events;
            st->day_longest_s = r.longest;
        }
    }
}

static void gui_answer(const char *path, char *body, size_t n, const char **type, int *code, void *ctx)
{
    (void)ctx;
    status_t st;
    gui_status(&st, !strcmp(path, "/status") || !strcmp(path, "/status.json") || !strcmp(path, "/metrics"));
    status_answer(path, body, n, type, code, &st);
}

static void http_tick(void)
{
    if (!g_http.up) return;
    http_poll(&g_http, gui_answer, NULL);
    if (g_http.requests != g_http_seen) {
        char t[96];
        g_http_seen = g_http.requests;
        snprintf(t, sizeof t, "On, %ld request%s answered", g_http.requests, g_http.requests == 1 ? "" : "s");
        set_label(g_http_ui.state, t);
    }
}

static void http_switch(int on, int keep)
{
    int port = port_of(g_http_ui.port);
    char t[96] = "Off";
    http_close(&g_http);
    if (on && port_bad(g_http_ui.port, t, sizeof t)) on = 0;
    else if (on && http_open(&g_http, port, checked(g_http_ui.lan))) {
        snprintf(t, sizeof t, "Cannot use port %d. Is another program using it?", port);
        on = 0;
    }
    srv_shown(&g_http_ui, on, t);
    server_address(&g_http_ui, on, "http://", "/status", 0);
    g_http_seen = -1;
    if (on) { timer_need(); http_tick(); }
    if (keep) srv_keep("http", &g_http_ui, on);
}

static void ubx_tick(void)
{
    static BYTE buf[sizeof g_raw], whole[sizeof g_raw + sizeof g_ubx_frames.buf];
    if (!g_ubxs.up) return;
    g_mutex_lock(&g_cs);
    int n = g_raw_len;
    memcpy(buf, g_raw, (size_t)n);
    g_raw_len = 0;
    g_mutex_unlock(&g_cs);
    int clients = nmea_poll(&g_ubxs);
    n = ubx_frames(&g_ubx_frames, buf, n, whole, sizeof whole);
    if (n) nmea_send(&g_ubxs, (const char *)whole, n);
    if (clients != g_ubx_shown || g_paused != g_ubx_paused) {
        char t[120];
        g_ubx_shown = clients;
        g_ubx_paused = g_paused;
        snprintf(t, sizeof t, "On, %d program%s connected%s", clients, clients == 1 ? "" : "s", g_paused ? " (paused by the terminal)" : "");
        set_label(g_ubx_ui.state, t);
    }
}

static void ubx_switch(int on, int keep)
{
    int port = port_of(g_ubx_ui.port);
    char t[160] = "Off";
    nmea_close(&g_ubxs);
    plat_atomic_xchg(&g_raw_on, 0);
    if (on && hide_pos()) { snprintf(t, sizeof t, "%s", UBX_HIDDEN); on = keep = 0; }       /* the setting stays */
    else if (on && port_bad(g_ubx_ui.port, t, sizeof t)) on = 0;
    else if (on && nmea_open(&g_ubxs, port, checked(g_ubx_ui.lan))) {
        snprintf(t, sizeof t, "Cannot use port %d. Is another program using it?", port);
        on = 0;
    }
    srv_shown(&g_ubx_ui, on, t);
    server_address(&g_ubx_ui, on, "", "", 0);
    if (on) {
        g_mutex_lock(&g_cs);
        g_raw_len = 0;
        g_mutex_unlock(&g_cs);
        g_ubx_frames.n = 0;
        plat_atomic_xchg(&g_raw_on, 1);
        g_ubx_shown = g_ubx_paused = -1;
        timer_need();
        ubx_tick();
    }
    if (keep) srv_keep("ubx", &g_ubx_ui, on);
}

/* ------------------------------------------------------------------ */
/* Alert actions                                                        */
/* ------------------------------------------------------------------ */

static void actions_read(int keep)
{
    g_act.event_log = WIN_BUILD ? 0 : checked(g_evlog);      /* never the Windows Event Log from this app */
    /* text that does not fit is not cut: half a command must never run, nor half an address be called */
    const char *c = text_of(g_run_cmd), *h = text_of(g_hook);
    int cmd_ok = strlen(c) < sizeof g_act.command, hook_ok = strlen(h) < sizeof g_act.webhook;
    snprintf(g_act.command, sizeof g_act.command, "%s", cmd_ok ? c : "");
    snprintf(g_act.webhook, sizeof g_act.webhook, "%s", hook_ok ? h : "");
    guint fmt = gtk_drop_down_get_selected(GTK_DROP_DOWN(g_hook_fmt));
    g_act.format = fmt <= HOOK_NTFY ? (int)fmt : HOOK_AUTO;
    static int warned;
    if (!cmd_ok || !hook_ok)
        set_label(g_act_state, !cmd_ok ? "The command is too long (at most 511 bytes), so it is not run. Shorten it, or put it in a script."
                                       : "The webhook address is too long (at most 511 bytes), so it is not called.");
    else if (warned) set_label(g_act_state, "");
    warned = !cmd_ok || !hook_ok;
    if (keep && !g_auto_loading) {
        if (!WIN_BUILD) g_key_file_set_integer(g_conf, "settings", "act-system-log", g_act.event_log);
        g_key_file_set_string(g_conf, "settings", "act-command", c);
        g_key_file_set_string(g_conf, "settings", "act-webhook", h);
        g_key_file_set_integer(g_conf, "settings", "act-format", g_act.format);
        conf_save();
    }
}
static void on_actions(GtkWidget *w, gpointer u) { (void)w; (void)u; if (!g_updating) actions_read(1); }
static void on_hook_format(GObject *o, GParamSpec *ps, gpointer u) { (void)o; (void)ps; (void)u; if (!g_updating) actions_read(1); }

/* From the webhook's thread, through ui_post(): the answer, on the main thread. */
static void hook_report(int test, int code, const char *err)
{
    char t[300];
    const char *what = test ? "Test webhook" : "Alert webhook";
    if (code >= 200 && code <= 299) snprintf(t, sizeof t, "%s sent (answer %d)", what, code);
    else if (code > 0) snprintf(t, sizeof t, "%s refused (answer %d)", what, code);
    else snprintf(t, sizeof t, "%s failed: %s", what, err ? err : "?");
    ui_post(test ? UI_HOOK_TEST : UI_HOOK, t);
}
static void hook_done(int code, const char *err) { hook_report(0, code, err); }
static void hook_test_done(int code, const char *err) { hook_report(1, code, err); }

static void hook_shown(int test, const char *s)
{
    set_label(g_act_state, s);
    if (test) gtk_widget_set_sensitive(g_hook_test, TRUE);
}

static void on_hook_test(GtkButton *b, gpointer u)
{
    (void)b; (void)u;
    actions_read(0);
    if (!g_act.webhook[0]) {
        if (!*text_of(g_hook)) set_label(g_act_state, "Type a webhook address first.");
        return;
    }
    char line[160];
    alert_text(line, sizeof line, "TEST", "test message from LBE-Mini GPSDO Control");
    set_label(g_act_state, "Sending...");
    gtk_widget_set_sensitive(g_hook_test, FALSE);          /* one test at a time, so answers cannot cross */
    webhook_send_as(g_act.format, g_act.webhook, 0, line, hook_test_done);
}

/* Called for every alert and recovery. act: 0 = the program that has the device does the actions. */
static void alert_actions(int raised, const char *line, int act)
{
    memmove(g_alert_log[1], g_alert_log[0], sizeof g_alert_log - sizeof g_alert_log[0]);
    snprintf(g_alert_log[0], sizeof g_alert_log[0], "%s", line);
    if (g_alert_n < 10) g_alert_n++;
    if (act) alert_act(&g_act, raised, line, g_act.webhook[0] ? hook_done : NULL);
}

/* ------------------------------------------------------------------ */
/* Automatic profiles                                                   */
/* ------------------------------------------------------------------ */

static void auto_read(int keep)
{
    if (!keep || g_auto_loading) return;
    g_key_file_set_integer(g_conf, "settings", "auto-conn-on", checked(g_auto_conn));
    g_key_file_set_integer(g_conf, "settings", "auto-time-on", checked(g_auto_time_on));
    g_key_file_set_string(g_conf, "settings", "auto-serial", text_of(g_auto_serial));
    g_key_file_set_string(g_conf, "settings", "auto-conn-profile", text_of(g_auto_cpath));
    g_key_file_set_string(g_conf, "settings", "auto-time", text_of(g_auto_time));
    g_key_file_set_string(g_conf, "settings", "auto-time-profile", text_of(g_auto_tpath));
    conf_save();
}
static void on_auto(GtkWidget *w, gpointer u) { (void)w; (void)u; if (!g_updating) auto_read(1); }

static void auto_apply(const char *why, GtkWidget *path_box)
{
    char cmd[1200], t[1200];
    const char *path = text_of(path_box);
    if (!path[0]) return;
    if (g_read_only) { snprintf(t, sizeof t, "%s: no profile loaded, because the app is read-only (Settings).", why); set_label(g_auto_state, t); return; }
    if (strlen(path) >= 1000) { snprintf(t, sizeof t, "%s: the profile path is too long", why); set_label(g_auto_state, t); return; }
    if (!g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
        snprintf(t, sizeof t, "%s: profile not found: %s", why, path);
        set_label(g_auto_state, t);
        return;
    }
    snprintf(cmd, sizeof cmd, "load \"%s\" -y", path);
    enqueue(cmd);
    GDateTime *now = g_date_time_new_now_local();
    char *name = g_path_get_basename(path);
    snprintf(t, sizeof t, "%s: loading %s (%02d:%02d); the terminal shows the result", why, name,
             g_date_time_get_hour(now), g_date_time_get_minute(now));
    g_free(name);
    g_date_time_unref(now);
    set_label(g_auto_state, t);
}

/* A device has just connected: its own profile, if one is set for it (or for any device). */
static void auto_connected(void)
{
    static int was_via;
    static char serial[sizeof g_ui.info.serial];
    if (!g_ui.connected) return;
    /* through another program until now, and the device had not been away: the app only takes it over */
    int before = was_via && !g_lost_clock && !strcmp(serial, g_ui.info.serial);
    was_via = g_ui.via;
    snprintf(serial, sizeof serial, "%s", g_ui.info.serial);
    if (!g_auto_conn || !checked(g_auto_conn)) return;
    char want[64], have[64];
    snprintf(want, sizeof want, "%s", text_of(g_auto_serial));
    snprintf(have, sizeof have, "%.40s", g_ui.info.serial);
    char *w = want;
    while (*w == ' ' || *w == '\t') w++;
    for (size_t e = strlen(w); e && (w[e - 1] == ' ' || w[e - 1] == '\t'); ) w[--e] = 0;
    if (*w && g_ascii_strcasecmp(w, have)) return;
    if (g_ui.via) {                              /* it was not connected now, and its owner may have settings of its own */
        char t[160];
        snprintf(t, sizeof t, "Device connected: no profile loaded, because %s has the device.", holder_name());
        set_label(g_auto_state, t);
        return;
    }
    if (before) {
        set_label(g_auto_state, "Device taken over from another program: no profile loaded.");
        return;
    }
    auto_apply("Device connected", g_auto_cpath);
}

/* Every 5 s: the daily profile, once a day, when its time (local time) has passed while the app was
   running; if the device is not there then, when it connects, the same day. As in the Windows app. */
static long long g_auto_last = -1;
static int g_auto_due_day = -1, g_auto_done_day = -1;

static gboolean auto_tick(gpointer u)
{
    (void)u;
    if (g_closed) return G_SOURCE_REMOVE;
    GDateTime *now = g_date_time_new_now_local();
    long long secs = g_date_time_to_unix(now) + g_date_time_get_utc_offset(now) / G_TIME_SPAN_SECOND;
    int day = g_date_time_get_year(now) * 400 + g_date_time_get_month(now) * 32 + g_date_time_get_day_of_month(now);
    int sec_of_day = g_date_time_get_hour(now) * 3600 + g_date_time_get_minute(now) * 60 + g_date_time_get_second(now);
    g_date_time_unref(now);
    int hh, mm, ok = sscanf(text_of(g_auto_time), "%d:%d", &hh, &mm) == 2 && hh >= 0 && hh <= 23 && mm >= 0 && mm <= 59;
    static int warned;
    if (!ok && checked(g_auto_time_on)) {
        if (!warned) set_label(g_auto_state, "Daily profile: write the time as HH:MM, for example 06:00.");
        warned = 1;
    } else warned = 0;
    if (ok) {
        long long due = secs - sec_of_day + hh * 3600 + mm * 60;
        if (g_auto_last >= 0 && g_auto_last < due && secs >= due && day != g_auto_done_day && checked(g_auto_time_on)) g_auto_due_day = day;
    }
    g_auto_last = secs;
    if (g_auto_due_day >= 0 && g_auto_due_day != day) g_auto_due_day = -1;
    if (g_auto_due_day == day && g_ui.connected && !g_ui.via && checked(g_auto_time_on)) {
        g_auto_due_day = -1;
        g_auto_done_day = day;
        auto_apply("Daily profile", g_auto_tpath);
    }
    return G_SOURCE_CONTINUE;
}

static void browse_done(GObject *src, GAsyncResult *res, gpointer box)
{
    GFile *f = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(src), res, NULL);
    if (!f) return;
    char *p = g_file_get_path(f);
    g_object_unref(f);
    if (p && !g_closed) { set_entry(box, p); auto_read(1); }
    g_free(p);
}

static void on_browse(GtkButton *b, gpointer box)
{
    (void)b;
    GtkFileDialog *d = gtk_file_dialog_new();
    gtk_file_dialog_set_title(d, "Choose a profile");
    GListModel *fl = filters("Profiles (*.ini)", "*.ini");
    gtk_file_dialog_set_filters(d, fl);
    g_object_unref(fl);
    const char *cur = text_of(box);
    if (*cur && g_file_test(cur, G_FILE_TEST_IS_REGULAR)) {
        GFile *f = g_file_new_for_path(cur);
        gtk_file_dialog_set_initial_file(d, f);
        g_object_unref(f);
    }
    gtk_file_dialog_open(d, GTK_WINDOW(g_win), NULL, browse_done, box);
    g_object_unref(d);
}

/* ------------------------------------------------------------------ */
/* Switching, loading and closing                                       */
/* ------------------------------------------------------------------ */

static void on_srv_switch(GtkCheckButton *b, gpointer which)
{
    if (g_updating) return;
    int on = gtk_check_button_get_active(b);
    switch (GPOINTER_TO_INT(which)) {
    case 0: nmea_switch(on, 1); break;
    case 1: ntp_switch(on, 1); break;
    case 2: http_switch(on, 1); break;
    case 3: ubx_switch(on, 1); break;
    }
}

/* Port and Allow other computers only change while the server is off: the address follows the port. */
static void on_srv_port(GtkEditable *e, gpointer which)
{
    (void)e;
    if (g_updating) return;
    int w = GPOINTER_TO_INT(which);
    srv_ui_t *u = w == 0 ? &g_nmea_ui : w == 1 ? &g_ntp_ui : w == 2 ? &g_http_ui : &g_ubx_ui;
    server_address(u, 0, w == 2 ? "http://" : "", w == 2 ? "/status" : "", w == 1);
}

static gboolean servers_tick(gpointer u)
{
    (void)u;
    if (g_closed || !(g_nmea.up || g_ntp.up || g_http.up || g_ubxs.up)) { g_srv_timer = 0; return G_SOURCE_REMOVE; }
    nmea_tick();
    ntp_tick();
    http_tick();
    ubx_tick();
    return G_SOURCE_CONTINUE;
}

static void servers_load(const char *nmea, const char *ntp, const char *http, const char *ubx)
{
    nmea_load(nmea);
    ntp_load(ntp);
    g_auto_loading = 1;
    int on = conf_int("http-on", 0), lan = conf_int("http-lan", 0), port = conf_int("http-port", HTTP_PORT);
    char t[2048];
    if (http) { port = atoi(http); on = 1; lan = 0; }
    snprintf(t, sizeof t, "%d", port);
    set_entry(g_http_ui.port, http ? http : t);
    set_check(g_http_ui.lan, lan);
    http_switch(on, 0);
    on = conf_int("ubx-on", 0); lan = conf_int("ubx-lan", 0); port = conf_int("ubx-port", UBX_PORT);
    if (ubx) { port = atoi(ubx); on = 1; lan = 0; }
    snprintf(t, sizeof t, "%d", port);
    set_entry(g_ubx_ui.port, ubx ? ubx : t);
    set_check(g_ubx_ui.lan, lan);
    ubx_switch(on, 0);
    set_check(g_evlog, WIN_BUILD ? 0 : conf_int("act-system-log", 0));
    conf_text("act-command", t, sizeof t); set_entry(g_run_cmd, t);
    conf_text("act-webhook", t, sizeof t); set_entry(g_hook, t);
    int fmt = conf_int("act-format", HOOK_AUTO);
    g_updating++;
    gtk_drop_down_set_selected(GTK_DROP_DOWN(g_hook_fmt), (guint)(fmt >= HOOK_AUTO && fmt <= HOOK_NTFY ? fmt : HOOK_AUTO));
    g_updating--;
    actions_read(0);
    set_check(g_auto_conn, conf_int("auto-conn-on", 0));
    set_check(g_auto_time_on, conf_int("auto-time-on", 0));
    conf_text("auto-serial", t, sizeof t); set_entry(g_auto_serial, t);
    conf_text("auto-conn-profile", t, sizeof t); set_entry(g_auto_cpath, t);
    conf_text("auto-time", t, sizeof t); set_entry(g_auto_time, t[0] ? t : "06:00");
    conf_text("auto-time-profile", t, sizeof t); set_entry(g_auto_tpath, t);
    g_auto_loading = 0;
    g_auto_timer = g_timeout_add(5000, auto_tick, NULL);
}

static void servers_close(void)
{
    if (g_srv_timer) { g_source_remove(g_srv_timer); g_srv_timer = 0; }
    if (g_auto_timer) { g_source_remove(g_auto_timer); g_auto_timer = 0; }
    plat_atomic_xchg(&g_raw_on, 0);
    nmea_close(&g_nmea);
    nmea_close(&g_ubxs);
    http_close(&g_http);
    ntp_close(&g_ntp);
}

/* ------------------------------------------------------------------ */
/* The pages                                                            */
/* ------------------------------------------------------------------ */

static GtkWidget *grid_new(void)
{
    GtkWidget *g = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(g), 10);
    gtk_grid_set_column_spacing(GTK_GRID(g), 10);
    return g;
}

static void grid_label(GtkWidget *g, int y, const char *s)
{
    GtkWidget *l = mklabel(s, 0);
    gtk_widget_set_size_request(l, 80, -1);
    gtk_grid_attach(GTK_GRID(g), l, 0, y, 1, 1);
}

/* The switch row, Port, and Address with Copy; returns the next grid row. */
static int srv_rows(GtkWidget *g, int y, srv_ui_t *u, const char *title, int which, const char *key, int port_row_alone)
{
    char n[40];
    u->on = check(title, 0, G_CALLBACK(on_srv_switch), GINT_TO_POINTER(which));
    u->lan = gtk_check_button_new_with_label("Allow other computers");
    u->port = entry("", 70, G_CALLBACK(on_srv_port), GINT_TO_POINTER(which));
    gtk_entry_set_max_length(GTK_ENTRY(u->port), 5);
    gtk_editable_set_width_chars(GTK_EDITABLE(u->port), 6);
    gtk_widget_set_halign(u->port, GTK_ALIGN_START);
    gtk_entry_set_input_purpose(GTK_ENTRY(u->port), GTK_INPUT_PURPOSE_DIGITS);
    u->addr = entry("", 220, NULL, NULL);
    gtk_editable_set_editable(GTK_EDITABLE(u->addr), FALSE);
    u->copy = button("Copy", G_CALLBACK(on_copy), u->addr);
    u->state = mklabel("Off", 0);
    gtk_label_set_wrap(GTK_LABEL(u->state), TRUE);
    gtk_widget_set_hexpand(u->state, TRUE);
    const struct { GtkWidget *w; const char *what; } said[] = {        /* a page can have two servers */
        { u->lan, "Allow other computers" }, { u->port, "Port" }, { u->addr, "Address" }, { u->copy, "Copy the address" } };
    for (int i = 0; i < 4; i++) {
        char t[80];
        snprintf(t, sizeof t, "%s: %s", said[i].what, title);
        say_name(said[i].w, t);
    }
    snprintf(n, sizeof n, "%s-on", key); name(u->on, n);
    snprintf(n, sizeof n, "%s-lan", key); name(u->lan, n);
    snprintf(n, sizeof n, "%s-port", key); name(u->port, n);
    snprintf(n, sizeof n, "%s-addr", key); name(u->addr, n);
    snprintf(n, sizeof n, "%s-state", key); name(u->state, n);
    GtkWidget *r = hbox(10);
    add(r, u->on);
    add(r, u->lan);
    if (!port_row_alone) {
        add(r, mklabel("Port", 0));
        add(r, u->port);
    }
    gtk_grid_attach(GTK_GRID(g), r, 1, y++, 2, 1);
    if (port_row_alone) {
        grid_label(g, y, "Port");
        GtkWidget *p = hbox(6);
        add(p, u->port);
        gtk_grid_attach(GTK_GRID(g), p, 1, y++, 1, 1);
    }
    return y;
}

static int srv_address_row(GtkWidget *g, int y, srv_ui_t *u, int state_beside)
{
    grid_label(g, y, "Address");
    GtkWidget *r = hbox(8);
    add(r, u->addr);
    add(r, u->copy);
    if (state_beside) {                   /* one line beside the address: a wrapped one would be measured very tall */
        gtk_label_set_wrap(GTK_LABEL(u->state), FALSE);
        gtk_label_set_ellipsize(GTK_LABEL(u->state), PANGO_ELLIPSIZE_END);
        gtk_widget_set_margin_start(u->state, 8);
        add(r, u->state);
    }
    gtk_grid_attach(GTK_GRID(g), r, 1, y++, 2, 1);
    return y;
}

static GtkWidget *page_nmea(void)
{
    GtkWidget *p = page_box(), *g = grid_new();
    int y = srv_rows(g, 0, &g_nmea_ui, "NMEA server", 0, "nmea", 1);
    y = srv_address_row(g, y, &g_nmea_ui, 0);
    grid_label(g, y, "Sentences");
    GtkWidget *s = gtk_flow_box_new();
    gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(s), GTK_SELECTION_NONE);
    gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(s), NS_COUNT);
    gtk_flow_box_set_min_children_per_line(GTK_FLOW_BOX(s), 4);
    for (int k = 0; k < NS_COUNT; k++) {
        char n[24];
        g_sent[k] = check(nmea_names[k], 0, G_CALLBACK(on_sentence), NULL);
        snprintf(n, sizeof n, "nmea-%s", nmea_names[k]);
        for (char *c = n; *c; c++) *c = (char)tolower((unsigned char)*c);
        name(g_sent[k], n);
        gtk_flow_box_append(GTK_FLOW_BOX(s), g_sent[k]);
    }
    gtk_widget_set_size_request(s, 440, -1);
    gtk_widget_set_halign(s, GTK_ALIGN_START);
    gtk_grid_attach(GTK_GRID(g), s, 1, y++, 2, 1);
    static const char *const talk[] = { "Automatic (GP or GN)", "Always GP", "Always GN", NULL };
    static const char *const pos[] = { "Exact", "Rounded to about 1 km", "Left out (time only)", NULL };
    g_talk = dropdown(talk, 0, G_CALLBACK(on_nmea_option), NULL);
    g_pos_dd = dropdown(pos, 0, G_CALLBACK(on_nmea_option), NULL);
    say_name(g_talk, "Talker ID");
    name(g_talk, "nmea-talker");
    say_name(g_pos_dd, "Position");
    name(g_pos_dd, "nmea-position");
    gtk_widget_set_size_request(g_talk, 220, -1);
    gtk_widget_set_size_request(g_pos_dd, 220, -1);
    gtk_widget_set_halign(g_talk, GTK_ALIGN_START);
    gtk_widget_set_halign(g_pos_dd, GTK_ALIGN_START);
    grid_label(g, y, "Talker ID");
    gtk_grid_attach(GTK_GRID(g), g_talk, 1, y++, 1, 1);
    grid_label(g, y, "Position");
    gtk_grid_attach(GTK_GRID(g), g_pos_dd, 1, y++, 1, 1);
    gtk_grid_attach(GTK_GRID(g), g_nmea_ui.state, 1, y++, 2, 1);
    grid_label(g, y, "Connected");
    g_clients = gtk_list_box_new();
    gtk_widget_add_css_class(g_clients, "clients");
    g_signal_connect(g_clients, "row-selected", G_CALLBACK(on_client_row), NULL);
    GtkWidget *sc = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sc), g_clients);
    gtk_widget_set_size_request(sc, 440, 84);
    gtk_widget_set_halign(sc, GTK_ALIGN_START);
    say_name(g_clients, "Connected programs");
    name(g_clients, "nmea-clients");
    gtk_grid_attach(GTK_GRID(g), sc, 1, y++, 2, 1);
    g_kick = button("Disconnect", G_CALLBACK(on_kick), NULL);
    gtk_widget_set_sensitive(g_kick, FALSE);
    gtk_widget_set_halign(g_kick, GTK_ALIGN_START);
    name(g_kick, "nmea-kick");
    gtk_grid_attach(GTK_GRID(g), g_kick, 1, y++, 1, 1);
    add(p, g);
    GtkWidget *nt = note("Sends time, position and satellites as NMEA 0183 over TCP. In the other program choose a TCP connection "
                         "to the address above. Changes to the sentences, talker ID and position apply at once. Allow other "
                         "computers lets anyone on your network connect, with no password, and they receive what the Position "
                         "setting gives away; switch the server off to change it. Untick GSV if a program is slow or confused "
                         "by many satellites; choose Always GP for older programs that ignore GN sentences.", 600);
    gtk_widget_set_margin_top(nt, 8);
    add(p, nt);
    return p;
}

static GtkWidget *page_ntp(void)
{
    GtkWidget *p, *page = scroll_page(&p), *g = grid_new();
    int y = srv_rows(g, 0, &g_ntp_ui, "NTP server", 1, "ntp", 1);
    grid_label(g, y, "Correction");
    GtkWidget *r = hbox(8);
    g_ntp_corr = entry("0", 70, G_CALLBACK(on_ntp_corr), NULL);
    gtk_editable_set_width_chars(GTK_EDITABLE(g_ntp_corr), 7);
    say_name(g_ntp_corr, "Correction in ms");
    name(g_ntp_corr, "ntp-correction");
    add(r, g_ntp_corr);
    add(r, mklabel("ms added to the time", 0));
    gtk_grid_attach(GTK_GRID(g), r, 1, y++, 1, 1);
    y = srv_address_row(g, y, &g_ntp_ui, 0);
    gtk_widget_set_size_request(g_ntp_ui.state, 600, -1);
    gtk_grid_attach(GTK_GRID(g), g_ntp_ui.state, 1, y++, 2, 1);
    add(p, g);
    chrony_group(p);
    GtkWidget *w = mklabel("Experimental: this does not replace a real NTP server.", 0);
    gtk_widget_add_css_class(w, "warn");
    gtk_widget_set_margin_top(w, 8);
    add(p, w);
    add(p, note("Use it to set a computer's clock roughly, on a network you trust. For anything that depends on the time, "
                "use a proper NTP server or a GPS receiver with a pulse output; on a Raspberry Pi, chrony with the "
                "background service is the supported way.\n\n"
                "- No pulse signal over USB: the time arrives tens of milliseconds late, and the delay changes with the "
                "computer, its load and the USB port. The correction is one fixed guess.\n"
                "- It still answers as stratum 1, so clients may trust it more than better servers. Do not mix it with "
                "other time servers.\n"
                "- About 5 seconds after GPS is lost it stops giving time. It has no holdover.\n"
                "- It runs only while this app is open and the computer is awake. It is not a system service.\n"
                "- No authentication and no rate limit. Allow other computers only on a network you trust.\n"
                "- Most clients only use port 123, which needs root (or CAP_NET_BIND_SERVICE) on Linux and is usually "
                "held by chrony or systemd-timesyncd already.\n"
                "- Tested on one PC only. Serving other computers has not been tested.", 640));
    return page;
}

static GtkWidget *head(const char *s)
{
    GtkWidget *l = mklabel(s, 0);
    gtk_widget_add_css_class(l, "head");
    gtk_widget_set_margin_top(l, 6);
    return l;
}

static GtkWidget *page_auto(void)
{
    GtkWidget *p = page_box();
    GtkWidget *sc = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sc), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(sc, TRUE);
    GtkWidget *in = vbox(6);
    GtkWidget *g = grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(g), 8);
    int y = 0;
    gtk_grid_attach(GTK_GRID(g), head("Status for monitoring tools"), 0, y++, 3, 1);
    y = srv_rows(g, y, &g_http_ui, "Status server", 2, "http", 0);
    y = srv_address_row(g, y, &g_http_ui, 1);
    gtk_grid_attach(GTK_GRID(g), head("UBX bridge for u-center and PyGPSClient"), 0, y++, 3, 1);
    y = srv_rows(g, y, &g_ubx_ui, "UBX bridge", 3, "ubx", 0);
    y = srv_address_row(g, y, &g_ubx_ui, 1);
    gtk_grid_attach(GTK_GRID(g), head("Automatic profiles"), 0, y++, 3, 1);
    GtkWidget *r1 = hbox(8), *r2 = hbox(8);
    g_auto_conn = check("When device", 0, G_CALLBACK(on_auto), NULL);
    g_auto_serial = entry("", 90, G_CALLBACK(on_auto), NULL);
    gtk_entry_set_placeholder_text(GTK_ENTRY(g_auto_serial), "any serial");
    g_auto_cpath = entry("", 230, G_CALLBACK(on_auto), NULL);
    gtk_entry_set_placeholder_text(GTK_ENTRY(g_auto_cpath), "profile .ini file");
    gtk_widget_set_hexpand(g_auto_cpath, TRUE);
    say_name(g_auto_serial, "Serial number of the device");
    name(g_auto_conn, "auto-conn");
    say_name(g_auto_cpath, "Profile for a device that connects");
    name(g_auto_cpath, "auto-conn-profile");
    add(r1, g_auto_conn); add(r1, g_auto_serial); add(r1, mklabel("connects, load", 0)); add(r1, g_auto_cpath);
    GtkWidget *b1 = button("Browse...", G_CALLBACK(on_browse), g_auto_cpath);
    add(r1, b1);
    g_auto_time_on = check("Every day at", 0, G_CALLBACK(on_auto), NULL);
    g_auto_time = entry("06:00", 90, G_CALLBACK(on_auto), NULL);
    g_auto_tpath = entry("", 230, G_CALLBACK(on_auto), NULL);
    gtk_entry_set_placeholder_text(GTK_ENTRY(g_auto_tpath), "profile .ini file");
    gtk_widget_set_hexpand(g_auto_tpath, TRUE);
    name(g_auto_time_on, "auto-time-on");
    say_name(g_auto_time, "Time, hours:minutes");
    name(g_auto_time, "auto-time");
    say_name(g_auto_tpath, "Profile for every day");
    name(g_auto_tpath, "auto-time-profile");
    add(r2, g_auto_time_on); add(r2, g_auto_time); add(r2, mklabel("load", 0)); add(r2, g_auto_tpath);
    GtkWidget *b2 = button("Browse...", G_CALLBACK(on_browse), g_auto_tpath);
    add(r2, b2);
    say_name(b1, "Browse for the profile for a device that connects");
    name(b1, "auto-conn-browse");
    say_name(b2, "Browse for the profile for every day");
    name(b2, "auto-time-browse");
    gtk_widget_set_size_request(r1, 520, -1);
    gtk_grid_attach(GTK_GRID(g), r1, 1, y++, 2, 1);
    gtk_grid_attach(GTK_GRID(g), r2, 1, y++, 2, 1);
    g_auto_state = mklabel("", 1);
    gtk_widget_add_css_class(g_auto_state, "small");
    name(g_auto_state, "auto-state");
    gtk_grid_attach(GTK_GRID(g), g_auto_state, 1, y++, 2, 1);
    add(in, g);
    add(in, note("The status server answers /status (JSON) and /metrics (Prometheus). The UBX bridge passes on the receiver's "
                 "own messages and ignores anything sent to it, so it cannot change the receiver. The status server gives the "
                 "device's state, never its position; the bridge also passes on your exact position. Allow other computers only "
                 "on a network you trust, and switch a server off to change it.\n"
                 "Profiles are applied with load -y, without asking, and only while this app is open. The daily time is this "
                 "computer's local time.", 640));
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sc), in);
    add(p, sc);
    return p;
}
