/*
 * lbe-mini-gpsdo-control-webset - the web app: settings that work at once, servers, automatic profiles, what the page keeps
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../license.txt)
 *
 * Part of the core: lbe-mini-gpsdo-control-core.c includes this file after lbe-mini-gpsdo-control-web.c.
 * docs/web-api.md describes the API.
 *
 * Settings: the keys of the configuration file. What the web app changes is in data_dir()/web-settings.conf and wins over that
 * file and the command line. Both together are given to cli_main() as the options of one "serve", so a value from the web is
 * read and refused by the same code as one from the file.
 *
 * Who may touch what: a wgen_t holds one whole set of options with its texts. The web thread has one of its own (wset.cur), the
 * owner thread another (wset.own); a new one is handed over through wset.next and the owner frees what it had. The parts have
 * copies: of their arguments (session_start()), of svc_al and of wauto, both behind a lock. svc_srv, behind a lock too, is
 * what the parts tell the web thread.
 */

static void webdata_forget(void);                                       /* -webdata.c: what was gathered from a device */
static int profile_kept(const char *name, char *text, size_t n);        /* -webrun.c: a profile kept by the service; 0 = read */

/* ---- What the parts tell the web app ---- */

enum { PT_NMEA, PT_HTTP, PT_UBX, PT_NTP, PT_WEB, PT_CHRONY, PT_LOG, PT_HISTORY, PT_ALERTS, PT_REPORTS, PT_AUTO, PARTS };
#define PT_SERVERS 4                       /* the first ones */

typedef struct { long id; int kick; plat_addr_t from; long long since; } wprog_t;
typedef struct {
    struct { int up; wprog_t p[NMEA_CLIENTS]; } tcp[2];         /* NMEA, UBX */
    struct { int up; long requests; } req[2];                   /* status server, NTP */
    char error[PT_SERVERS][240];           /* a server that could not start or has ended */
    char hook[240], report[64], profile[400];
    long ids;
    ULONGLONG testing;                     /* a test message is on its way since then; 0 = none */
} wsrv_t;
static wsrv_t svc_srv;
static plat_rwlock_t svc_srv_lock = PLAT_RWLOCK_INIT;

static int own_part(void) { return g_ses && !g_app_job && !g_ses->conn && g_ses->name; }

static void part_programs(int ubx, nmea_server_t *s)
{
    if (!own_part()) return;
    plat_rwlock_write(&svc_srv_lock);
    svc_srv.tcp[ubx].up = s != NULL;
    for (int i = 0; i < NMEA_CLIENTS; i++) {
        wprog_t *p = &svc_srv.tcp[ubx].p[i];
        if (!s || s->client[i] == PLAT_SOCK_INVALID) { memset(p, 0, sizeof *p); continue; }
        if (!p->id || p->from.port != s->from[i].port || memcmp(p->from.ip, s->from[i].ip, 4)) {
            memset(p, 0, sizeof *p);
            p->id = ++svc_srv.ids;
            p->from = s->from[i];
            p->since = unix_now();
        }
        if (p->kick) { nmea_drop(s, i); memset(p, 0, sizeof *p); }
    }
    plat_rwlock_write_done(&svc_srv_lock);
}

static void part_requests(int ntp, int up, long requests)
{
    if (!own_part()) return;
    plat_rwlock_write(&svc_srv_lock);
    svc_srv.req[ntp].up = up;
    svc_srv.req[ntp].requests = requests;
    plat_rwlock_write_done(&svc_srv_lock);
    if (!ntp) FLAG_SET(&svc_web.http, up);             /* only while it really runs does it list the alerts for both */
}

static void svc_text(char *to, size_t n, const char *text)
{
    plat_rwlock_write(&svc_srv_lock);
    snprintf(to, n, "%s", text);
    plat_rwlock_write_done(&svc_srv_lock);
}

static void svc_report(const char *name)
{
    char t[64] = "";
    if (*name) snprintf(t, sizeof t, "report-%.40s.txt", name);
    svc_text(svc_srv.report, sizeof svc_srv.report, t);
}

/* How a webhook went, in the words of the Windows app. From the webhook's own thread. */
static void svc_hook_say(int test, int code, const char *err)
{
    char t[240];
    const char *what = test ? "Test webhook" : "Alert webhook";
    if (code >= 200 && code <= 299) snprintf(t, sizeof t, "%s sent (answer %d)", what, code);
    else if (code > 0) snprintf(t, sizeof t, "%s refused (answer %d)", what, code);
    else snprintf(t, sizeof t, "%s failed: %.180s", what, err);
    svc_text(svc_srv.hook, sizeof svc_srv.hook, t);
}
static void svc_hook(int code, const char *err) { hook_result(code, err); svc_hook_say(0, code, err); }
static void svc_hook_test(int code, const char *err)
{
    svc_hook_say(1, code, err);
    plat_rwlock_write(&svc_srv_lock);
    svc_srv.testing = 0;
    plat_rwlock_write_done(&svc_srv_lock);
}

/* ---- The settings ---- */

enum { WK_VALUE, WK_SWITCH, WK_LAN, WK_PORT, WK_HISTORY, WK_PROFILE };
static const struct { const char *key; int kind; } wkeys[] = {
    { "nmea", WK_PORT }, { "nmea_lan", WK_LAN }, { "sentences", WK_VALUE }, { "talker", WK_VALUE }, { "position", WK_VALUE },
    { "http", WK_PORT }, { "http_lan", WK_LAN }, { "ubx", WK_PORT }, { "ubx_lan", WK_LAN }, { "ntp", WK_PORT }, { "ntp_lan", WK_LAN }, { "delay", WK_VALUE },
    { "readonly", WK_SWITCH }, { "hide_position", WK_SWITCH }, { "history", WK_HISTORY }, { "ready_after", WK_VALUE }, { "output_off_after", WK_VALUE },
    { "alerts", WK_SWITCH }, { "hold", WK_VALUE }, { "min_sats", WK_VALUE }, { "min_signal", WK_VALUE }, { "max_holdover", WK_VALUE },
    { "syslog", WK_SWITCH }, { "webhook", WK_VALUE }, { "webhook_format", WK_VALUE }, { "heartbeat", WK_VALUE }, { "report", WK_VALUE }, { "report_send", WK_SWITCH },
    { "auto_connect", WK_PROFILE }, { "auto_connect_serial", WK_VALUE }, { "auto_time", WK_VALUE }, { "auto_time_profile", WK_PROFILE },
};
enum { WKEYS = sizeof wkeys / sizeof wkeys[0] };

typedef struct { char *v[WKEYS]; } wlayer_t;               /* what the web app has changed; NULL = not that one */
typedef struct { wlayer_t l; int argc; char *argv[420]; serve_t o; long number; } wgen_t;      /* o and argv point into l; number: see wset.asked */

static struct {
    int ready;                             /* webset_start() has been here */
    int argc, at;                          /* the options without the web app's; at: the first behind "serve" */
    char **argv;
    serve_t base;
    wgen_t *cur;                           /* the web thread's */
    wgen_t *own;                           /* the owner thread's */
    wgen_t *next;                          /* from the first to the second */
    long asked, done;                      /* the number of the last one handed over, and of the one in force */
} wset;

static int wkey(const char *key)
{
    for (int i = 0; i < WKEYS; i++) if (!strcmp(key, wkeys[i].key)) return i;
    return -1;
}

static void wlayer_free(wlayer_t *l) { for (int i = 0; i < WKEYS; i++) { free(l->v[i]); l->v[i] = NULL; } }

static int wlayer_put(wlayer_t *l, int k, const char *v)
{
    char *t = v && *v ? strdup(v) : NULL;
    if (v && *v && !t) return -1;
    free(l->v[k]);
    l->v[k] = t;
    return 0;
}

static int wlayer_copy(wlayer_t *to, const wlayer_t *from)
{
    memset(to, 0, sizeof *to);
    for (int i = 0; i < WKEYS; i++) if (wlayer_put(to, i, from->v[i])) { wlayer_free(to); return -1; }
    return 0;
}

static void wgen_free(wgen_t *g) { if (g) { wlayer_free(&g->l); free(g); } }

/* readonly=yes and hide_position=yes of the configuration cannot be undone from the web. */
static int wlocked(int k) { return (wset.base.ro && !strcmp(wkeys[k].key, "readonly")) || (wset.base.hide && !strcmp(wkeys[k].key, "hide_position")); }

/* 1 when the web app's value takes the place of the one in the configuration. */
static int wover(const wlayer_t *l, int k)
{
    if (!l->v[k] || wlocked(k)) return 0;
    /* history: switched on again it goes on in the folder that the configuration names */
    return wkeys[k].kind != WK_HISTORY || !wset.base.history || yes_or_no(wset.base.history) >= 0 || !yes_or_no(l->v[k]);
}

/* What the options say together, which no option can check alone. NULL = nothing is wrong. What the configuration alone says is
   not judged here: the service runs with it. Two servers with one port are a mistake that has to be refused: after the next start
   the wrong one of them could have it, and the service would end, or the web app could not be reached any more. */
static const char *serve_conflict(const serve_t *o, const wlayer_t *l)
{
    static _Thread_local char same[120];
    static const char *const names[] = { "nmea", "http", "ubx", "web" };
    const int port[] = { o->nmea, o->http, o->ubx, o->web_named ? o->web : WEB_PORT };       /* NTP is UDP */
    char dir[1100];
    int hist = o->history ? yes_or_no(o->history) : 1, web[4] = { 0 };
    if (o->hide && o->ubx) return UBX_HIDDEN;
    if (hist > 0 && !history_dir(dir, sizeof dir, g_sim, o->system)) {
        if (o->history && wover(l, wkey("history"))) return "There is no usual folder for the history here. history= in the configuration file can name one.";
        hist = 0;
    }
    if (o->al.report && !hist) return "The reports need the long-term history: switch it on as well, or the reports off.";
    for (int i = 0; i < 3; i++) web[i] = wover(l, wkey(names[i]));
    for (int i = 0; i < 4; i++)
        for (int k = i + 1; k < 4; k++) if (port[i] && port[i] == port[k] && (web[i] || web[k])) {
            snprintf(same, sizeof same, "%s and %s cannot both have port %d%s.", names[i], names[k], port[i], k == 3 ? ": it is the one of this web app" : "");
            return same;
        }
    return NULL;
}

/* The options with the web app's changes, read by the parser of serve. NULL: err says what is wrong. */
static wgen_t *wgen_make(const wlayer_t *l, char *err, size_t n)
{
    static const char *const pairs[] = { "-s", "-t", "-i", "-o", "--chrony", "--run", "--web", "--web-host", "--web-settings" };
    wgen_t *g = calloc(1, sizeof *g);
    session_t *me = g_ses, *s = me ? me : calloc(1, sizeof *s);
    char said[1000] = "";
    snprintf(err, n, "Not enough memory.");
    if (!g || !s || wlayer_copy(&g->l, l)) { free(g); if (!me) free(s); return NULL; }
    l = &g->l;
    int c = 0, max = (int)(sizeof g->argv / sizeof g->argv[0]) - 2 * WKEYS - 3;
    for (int i = 0; i < wset.argc && c < max; i++) {
        char *a = wset.argv[i];
        int k = 0, two = 0;
        if (i < wset.at) { g->argv[c++] = a; continue; }
        if (!strcmp(a, "--syslog")) a = (char *)"--event-log";
        while (k < WKEYS && strcmp(a, conf_option(wkeys[k].key))) k++;
        for (size_t p = 0; p < sizeof pairs / sizeof pairs[0]; p++) two |= !strcmp(a, pairs[p]);
        if (k < WKEYS) two = wkeys[k].kind != WK_SWITCH;
        if (k < WKEYS && wover(l, k)) { i += two; continue; }
        g->argv[c++] = a;
        if (two && i + 1 < wset.argc) g->argv[c++] = wset.argv[++i];
    }
    for (int k = 0; k < WKEYS; k++) {
        if (!wover(l, k) || (wkeys[k].kind == WK_SWITCH && yes_or_no(l->v[k]) != 1)) continue;
        g->argv[c++] = (char *)conf_option(wkeys[k].key);
        if (wkeys[k].kind != WK_SWITCH) g->argv[c++] = l->v[k];
    }
    g->argc = c;

    /* its messages are collected; the settings of this thread stay as they are */
    int hide = t_hide_pos, ro = g_ro_cmd;
    g_ses = s;
    ses_flush();
    s->nout = 0;
    s->cap = said;
    s->cap_max = sizeof said;
    t_serve_check = &g->o;
    int rc = cli_main(g->argc, g->argv);
    t_serve_check = NULL;
    g_ses = s;
    ses_flush();
    s->cap = NULL;
    g_ses = me;
    if (!me) free(s);
    t_hide_pos = hide;
    g_ro_cmd = ro;

    const char *why = rc ? NULL : serve_conflict(&g->o, l);
    if (!rc && !why) return g;
    if (why) snprintf(err, n, "%s", why);
    else {                                             /* the names of the options become those of the settings */
        size_t o = 0;
        for (const char *p = said; *p && *p != '\n' && o + 40 < n; ) {
            int k = WKEYS;
            size_t len = 0;
            if (p[0] == '-' && p[1] == '-' && (p == said || p[-1] == ' '))
                for (k = 0; k < WKEYS; k++) {
                    len = strlen(conf_option(wkeys[k].key));
                    if (!strncmp(p, conf_option(wkeys[k].key), len) && strchr(" :,.\n", p[len])) break;
                }
            if (k < WKEYS) { o += (size_t)snprintf(err + o, n - o, "%s", wkeys[k].key); p += len; }
            else err[o++] = *p++;
        }
        err[o] = 0;
    }
    wgen_free(g);
    return NULL;
}

/* The value in force, as the configuration file would have it. */
static void wvalue(const serve_t *o, int k, char *t, size_t n)
{
    static const char *const names[] = { "nmea", "http", "ubx", "ntp" }, *const kinds[] = { "off", "week", "month" }, *const forms[] = { "auto", "json", "ntfy" };
    const char *key = wkeys[k].key, *s = NULL;
    int number = -1, zero_off = 0, on = -1;
    if (wkeys[k].kind == WK_PORT || wkeys[k].kind == WK_LAN) {
        const int port[] = { o->nmea, o->http, o->ubx, o->ntp };
        int i = 0;
        while (strncmp(key, names[i], strlen(names[i]))) i++;
        if (wkeys[k].kind == WK_LAN) on = serve_lan(o, names[i]);
        else { number = port[i]; zero_off = 1; }
    }
    else if (!strcmp(key, "sentences")) s = o->sentences ? o->sentences : "RMC,GGA,ZDA,GSA,GSV";       /* NS_DEFAULT */
    else if (!strcmp(key, "talker")) s = o->talker ? o->talker : "auto";
    else if (!strcmp(key, "position")) s = o->position ? o->position : "exact";
    else if (!strcmp(key, "delay")) { snprintf(t, n, "%d", o->delay); return; }
    else if (!strcmp(key, "readonly")) on = o->ro;
    else if (!strcmp(key, "hide_position")) on = o->hide;
    else if (!strcmp(key, "history")) {
        char dir[1100];
        int h = o->history ? yes_or_no(o->history) : 1;
        s = h < 0 || (h && history_dir(dir, sizeof dir, g_sim, o->system)) ? "on" : "off";
    }
    else if (!strcmp(key, "ready_after")) number = o->ready_min ? o->ready_min : READY_LIMIT_S / 60;
    else if (!strcmp(key, "output_off_after")) { number = o->off_after; zero_off = 1; }
    else if (!strcmp(key, "alerts")) on = o->al.on;
    else if (!strcmp(key, "hold")) number = o->al.cfg.hold_s;
    else if (!strcmp(key, "min_sats")) number = o->al.cfg.min_sats;
    else if (!strcmp(key, "min_signal")) number = o->al.cfg.min_cno;
    else if (!strcmp(key, "max_holdover")) number = o->al.cfg.max_holdover_min;
    else if (!strcmp(key, "syslog")) on = o->al.act.event_log;
    else if (!strcmp(key, "webhook")) s = o->al.act.webhook;
    else if (!strcmp(key, "webhook_format")) s = forms[o->al.format];
    else if (!strcmp(key, "heartbeat")) { number = o->al.heartbeat; zero_off = 1; }
    else if (!strcmp(key, "report")) s = kinds[o->al.report];
    else if (!strcmp(key, "report_send")) on = o->al.report_send;
    else if (!strcmp(key, "auto_connect")) s = o->auto_connect;
    else if (!strcmp(key, "auto_connect_serial")) s = o->auto_serial;
    else if (!strcmp(key, "auto_time")) s = o->auto_time;
    else if (!strcmp(key, "auto_time_profile")) s = o->auto_time_profile;
    if (on >= 0) s = on ? "yes" : "no";
    if (zero_off && !number) s = "off";
    if (number >= 0 && !s) snprintf(t, n, "%d", number);
    else snprintf(t, n, "%s", s ? s : "");
}

/* ---- Files of key=value lines ---- */

static int wfile(char *t, size_t n, const char *name)
{
    char dir[1100];
    if (!data_dir(dir, sizeof dir, svc_system)) return 0;
    hist_path(t, n, dir, name);
    return 1;
}

/* Calls line() for each. -1 = there is a file, but it cannot be read. */
static int wfile_read(const char *name, void (*line)(void *ctx, const char *key, const char *val), void *ctx)
{
    char path[1300], *text = malloc(32769);
    if (!text || !wfile(path, sizeof path, name)) { free(text); return text ? 0 : -1; }       /* no folder at all: nothing to read */
    FILE *f = plat_fopen(path, "rb");
    if (!f) { free(text); return plat_file_there(path) ? -1 : 0; }
    size_t n = fread(text, 1, 32768, f);
    int bad = ferror(f) != 0;
    fclose(f);
    text[n] = 0;
    for (char *l = text, *next; l && !bad; l = next) {
        if ((next = strchr(l, '\n'))) *next++ = 0;
        char *key = trim(l), *val = strchr(key, '=');
        if (!*key || *key == '#' || !val) continue;
        *val++ = 0;
        if (utf8_len(key) >= 0 && utf8_len(val) >= 0) line(ctx, trim(key), trim(val));
    }
    free(text);
    return bad ? -1 : 0;
}

/* 0 = written. */
static int wfile_write(const char *name, const char *text)
{
    char path[1300], dir[1100];
    if (!wfile(path, sizeof path, name) || !data_dir(dir, sizeof dir, svc_system) || plat_make_dirs(dir)) return -1;
    return plat_write_private(path, text);
}

static int wlayer_write(const wlayer_t *l)
{
    char *t = malloc(WKEYS * 700 + 300);
    int k = t ? snprintf(t, 300, "# Settings changed in the web app. They win over the configuration file and the command line. To go back to those:\n"
                                 "# delete this file and restart the service.\n") : 0;
    if (!t) return -1;
    for (int i = 0; i < WKEYS; i++) if (l->v[i]) k += snprintf(t + k, 700, "%s=%.600s\n", wkeys[i].key, l->v[i]);
    int rc = wfile_write("web-settings.conf", t);
    free(t);
    return rc;
}

static void wlayer_line(void *ctx, const char *key, const char *val)
{
    int k = wkey(key);
    if (k < 0) io_eprintf("web-settings.conf: '%.40s' is not a setting of the web app. It is left out.\n", key);
    else if (*val && (wkeys[k].kind != WK_SWITCH || yes_or_no(val) >= 0)) wlayer_put(ctx, k, val);
}

/* serve starts, with its options read: now the web app's changes are laid over them, and cli_main() runs again. A change that
   does not go with the configuration any more is left out: it never keeps the service from starting. */
static int webset_start(int argc, char **argv, int at, const serve_t *o)
{
    wlayer_t l = { { 0 } };
    char err[400];
    int any = 0;
    wset.ready = 1;
    wset.argc = argc;
    wset.argv = argv;
    wset.at = at;
    wset.base = *o;
    svc_system = o->system;
    if (wfile_read("web-settings.conf", wlayer_line, &l)) {        /* what was hidden or protected there must not come out by that */
        io_eprintf("web-settings.conf cannot be read: the changes of the web app are not used. The position is hidden and the device\n"
                   "read-only until the settings are changed there.\n");
        wlayer_free(&l);
        wlayer_put(&l, wkey("hide_position"), "yes");
        wlayer_put(&l, wkey("readonly"), "yes");
    }
    for (int i = 0; i < WKEYS; i++) any |= l.v[i] != NULL;
    if (any && !(wset.own = wgen_make(&l, err, sizeof err))) {
        io_eprintf("web-settings.conf: %s\n", err);
        int hide = wkey("hide_position"), ubx = wkey("ubx"), ro = wkey("readonly");
        if (l.v[hide] && yes_or_no(l.v[hide]) == 1) wlayer_put(&l, ubx, "off");        /* rather no server than a position shown */
        wset.own = wgen_make(&l, err, sizeof err);
        for (int i = 0; i < WKEYS && !wset.own; i++) {
            if (!l.v[i] || i == hide || i == ro) continue;
            char *was = l.v[i];
            l.v[i] = NULL;
            if ((wset.own = wgen_make(&l, err, sizeof err))) { io_eprintf("%s of the web app is not used.\n", wkeys[i].key); free(was); }
            else l.v[i] = was;
        }
        for (int i = 0; i < WKEYS && !wset.own; i++) if (i != hide && i != ro) wlayer_put(&l, i, i == ubx && l.v[hide] ? "off" : NULL);
        if (!wset.own && !(wset.own = wgen_make(&l, err, sizeof err))) wlayer_free(&l);
    }
    wset.cur = wgen_make(&l, err, sizeof err);         /* NULL: the configuration itself is wrong, which the next line says */
    wlayer_free(&l);
    return wset.own ? cli_main(wset.own->argc, wset.own->argv) : cli_main(argc, argv);
}

/* ---- Automatic profiles ---- */

static struct { char connect[64], serial[200], time[8], profile[64]; int now; } wauto;       /* now: the device has just been opened */
static plat_rwlock_t wauto_lock = PLAT_RWLOCK_INIT;

static void auto_say(const char *text)
{
    svc_text(svc_srv.profile, sizeof svc_srv.profile, text);
    event_add("setting", "%s", text);
    io_printf("%s\n", text);
}

/* Applies a kept profile as the command load does: not when the device has these settings already. */
static void auto_apply(dev_t_ *d, const char *why, const char *name)
{
    static char text[4097];
    char said[1000] = "", t[400], *l, *next;
    session_t *s = g_ses;
    int same = 0;
    if (!*name) return;
    if (g_read_only) { snprintf(t, sizeof t, "%s: profile %s not loaded: read-only", why, name); auto_say(t); return; }
    if (profile_kept(name, text, sizeof text)) { snprintf(t, sizeof t, "%s: profile not found: %s", why, name); auto_say(t); return; }
    ses_flush();
    s->nout = 0;
    s->cap = said;
    s->cap_max = sizeof said;
    s->file = text;
    int locked = s->locked, rc = cmd_load(d, name, 1, 1);
    while (s->locked > locked) ses_lock(0);
    s->file = NULL;
    ses_flush();
    s->cap = NULL;
    for (l = said; l; l = next) {                      /* the line that says how it went */
        if ((next = strchr(l, '\n'))) *next++ = 0;
        if (*l && strncmp(l, "Device now:", 11) && strncmp(l, "Note:", 5)) break;
    }
    if (l && !rc) same = !strncmp(l, "The device already", 18);
    if (same) snprintf(t, sizeof t, "%s: the device already has the settings of profile %s", why, name);
    else snprintf(t, sizeof t, "%s: profile %s %s. %.240s", why, name, rc ? "not loaded" : "loaded", l ? l : "");
    auto_say(t);
}

static void auto_skip(const char *why, const char *name)
{
    char t[300];
    snprintf(t, sizeof t, "%s: profile %s not loaded: there are several devices, and no serial number is given for it", why, name);
    auto_say(t);
}

/* The service's part "auto". The rules of the Windows app: a profile when the device connects, which here is when the service
   has opened it, or when this is switched on; and one a day, once its time (local) has passed while the service ran. A changed
   time or profile starts the day afresh. */
static int cmd_auto(dev_t_ *d)
{
    long long last = -1;                               /* local time at the last look, seconds */
    int due_day = -1, done_day = -1, rc = 0, hh, mm;
    char had[2][64] = { "", "" };
    while (running(0)) {
        char connect[64], serial[200], at[8], profile[64];
        if (input_read(d, 200) < 0) { rc = 1; break; }
        plat_rwlock_write(&wauto_lock);
        int now = wauto.now;
        wauto.now = 0;
        snprintf(connect, sizeof connect, "%s", wauto.connect);
        snprintf(serial, sizeof serial, "%s", wauto.serial);
        snprintf(at, sizeof at, "%s", wauto.time);
        snprintf(profile, sizeof profile, "%s", wauto.profile);
        plat_rwlock_write_done(&wauto_lock);
        if (strcmp(had[0], at) || strcmp(had[1], profile)) due_day = done_day = -1;
        snprintf(had[0], sizeof had[0], "%s", at);
        snprintf(had[1], sizeof had[1], "%s", profile);
        /* where several devices are known, a profile is only for the one that is named: nothing is written to another by accident */
        int named = *serial && !strcasecmp(serial, d->info.serial), nobody = svc_dev.several && !*serial;
        if (now && *connect) {
            if (named || (!*serial && !nobody)) auto_apply(d, "Device connected", connect);
            else if (nobody) auto_skip("Device connected", connect);
        }

        plat_tm_t t;
        int64_t ticks;
        plat_local_tm(&t);
        if (!plat_tm_to_100ns(&t, &ticks)) continue;
        long long secs = ticks / 10000000;
        int day = t.year * 400 + t.mon * 32 + t.day;
        if (sscanf(at, "%d:%d", &hh, &mm) == 2) {
            long long due = secs - (t.hour * 3600 + t.min * 60 + t.sec) + hh * 3600 + mm * 60;
            if (last >= 0 && last < due && secs >= due && day != done_day) due_day = day;
            if (due_day == day) {
                due_day = -1;
                done_day = day;
                if (named || !svc_dev.several) auto_apply(d, "Daily profile", profile);
                else if (nobody) auto_skip("Daily profile", profile);
            }
        } else due_day = -1;
        last = secs;
        if (due_day >= 0 && due_day != day) due_day = -1;
    }
    return rc;
}

/* ---- The parts of the service, by the owner thread ---- */

static struct {
    const char *name;
    session_t *s;                          /* NULL = it does not run */
    int web;                               /* its settings come from the web app, or have been changed there: its end is not the service's */
    int stopping;
    char sig[1500], want[1500];            /* the settings it runs with, and the ones it should have */
    ULONGLONG retry;
    char error[240];
} part[PARTS] = { { .name = "nmea" }, { .name = "http" }, { .name = "ubx" }, { .name = "ntp" }, { .name = "web" }, { .name = "chrony" },
                  { .name = "log" }, { .name = "history" }, { .name = "alerts" }, { .name = "reports" }, { .name = "auto" } };
#define PART_RETRY_MS 10000

/* What a part needs to know at its start, as a text to compare; "" = it is not wanted. o->history is the folder here, or NULL. */
static void part_want(const serve_t *o, int i, char *t, size_t n)
{
    int lan = i < PT_SERVERS && serve_lan(o, part[i].name);
    *t = 0;
    if (i == PT_NMEA && o->nmea) snprintf(t, n, "%d %d %.520s %.20s %.20s", o->nmea, lan, o->sentences ? o->sentences : "", o->talker ? o->talker : "", o->position ? o->position : "");
    if (i == PT_HTTP && o->http) snprintf(t, n, "%d %d %d", o->http, lan, o->delay);
    if (i == PT_UBX && o->ubx) snprintf(t, n, "%d %d", o->ubx, lan);
    if (i == PT_NTP && o->ntp) snprintf(t, n, "%d %d %d", o->ntp, lan, o->delay);
    if (i == PT_CHRONY && o->chrony) snprintf(t, n, "%d", o->delay);
    if (i == PT_HISTORY && o->history) snprintf(t, n, "%s", o->history);
    if (i == PT_REPORTS && o->history && o->al.report) snprintf(t, n, "%d", o->al.report);
    if ((i == PT_AUTO && (o->auto_connect || o->auto_time)) || (i == PT_LOG && o->log) || i == PT_ALERTS || (i == PT_WEB && (o->web || !o->web_named))) strcpy(t, "1");
}

static void part_error(int i, const char *text)
{
    snprintf(part[i].error, sizeof part[i].error, "%s", text);
    if (i < PT_SERVERS) svc_text(svc_srv.error[i], sizeof svc_srv.error[i], text);
}

static int part_start(const serve_t *o, int i)
{
    const int port[PARTS] = { [PT_NMEA] = o->nmea, [PT_HTTP] = o->http, [PT_UBX] = o->ubx, [PT_NTP] = o->ntp,
                              [PT_WEB] = o->web_named ? o->web : WEB_PORT, [PT_CHRONY] = o->delay, [PT_LOG] = o->interval };
    strcpy(part[i].sig, part[i].want);
    part[i].stopping = 0;
    svc.known = part[i].error[0] ? part[i].error : NULL;
    int rc = serve_part(o, part[i].name, port[i]);
    svc.known = NULL;
    part[i].s = NULL;
    for (int k = 0; !rc && k < CH_SESSIONS; k++) if (svc.s[k] && svc.s[k]->name == part[i].name) part[i].s = svc.s[k];
    return rc;
}

/* svc_reap() clears up this session. 0 = its end is one the service cannot go on with. */
static int part_ended(const session_t *s)
{
    int i = 0;
    while (i < PARTS && part[i].s != s) i++;
    if (i == PARTS) return 0;
    part[i].s = NULL;
    if (part[i].stopping) { part[i].stopping = 0; return 1; }
    if (!part[i].web) return 0;
    part_error(i, s->why[0] ? s->why : "It has ended.");
    if (i == PT_LOG && !part[i].retry) event_add("setting", "no log is written: %.200s", s->why[0] ? s->why : "it has ended");
    part[i].retry = plat_tick64_ms() + PART_RETRY_MS;
    return 1;
}

/* Everything of the settings that is not the arguments of a part. first: the service starts. */
static void settings_apply(const serve_t *o, int first)
{
    if (o->hide) FLAG_SET(&g_hide_pos, 1);             /* before anything else is shown */
    else { t_hide_pos = 0; FLAG_SET(&g_hide_pos, 0); }
    g_ro_web = o->ro && !wset.base.ro;
    FLAG_SET(&g_read_only, o->ro != 0);
    g_ready_limit_s = o->ready_min ? o->ready_min * 60 : READY_LIMIT_S;
    g_clock_delay_ms = o->delay;
    FLAG_SET(&svc_hist.on, o->history != NULL);
    alert_opts_t al = o->al;
    al.system = o->system;
    if (first || memcmp(&al, &svc_al, sizeof al)) {
        plat_rwlock_write(&svc_al_lock);
        svc_al = al;
        plat_rwlock_write_done(&svc_al_lock);
        FLAG_SET(&svc_al_gen, svc_al_gen + 1);
    }
    char *serial = NULL, copy[200];
    snprintf(copy, sizeof copy, "%s", o->auto_serial ? o->auto_serial : "");
    serial = trim(copy);
    plat_rwlock_write(&wauto_lock);
    if ((first && !svc_dev.quiet) || (!first && !wauto.connect[0] && o->auto_connect)) wauto.now = 1;        /* as the Windows app: also when it is switched on */
    snprintf(wauto.connect, sizeof wauto.connect, "%s", o->auto_connect ? o->auto_connect : "");
    snprintf(wauto.serial, sizeof wauto.serial, "%s", serial);
    snprintf(wauto.time, sizeof wauto.time, "%s", o->auto_time ? o->auto_time : "");
    snprintf(wauto.profile, sizeof wauto.profile, "%s", o->auto_time_profile ? o->auto_time_profile : "");
    plat_rwlock_write_done(&wauto_lock);
}

/* Is this one of the words? */
static int word_in(const char *words, const char *w)
{
    size_t k = strlen(w);
    for (const char *p = words; (p = strstr(p, w)); p++) if ((p == words || p[-1] == ' ') && (!p[k] || p[k] == ' ')) return 1;
    return 0;
}

/* The service starts: every part that is wanted. */
static int parts_begin(const serve_t *o)
{
    static const char *const keys[PARTS] = { "nmea nmea_lan sentences talker position", "http http_lan delay", "ubx ubx_lan", "ntp ntp_lan delay", "", "delay", "",
                                             "history", "", "history report", "auto_connect auto_time" };
    int rc = 0;
    char tag[100];
    settings_apply(o, 1);
    device_tag(tag, sizeof tag);
    if (*svc_dev.chosen || *tag) part[PT_LOG].web = 1;         /* a log that cannot be written must not take the web app away: the choice could not be undone */
    for (int i = 0; i < PARTS; i++) {
        for (int k = 0; wset.own && k < WKEYS; k++) if (wover(&wset.own->l, k) && word_in(keys[i], wkeys[k].key)) part[i].web = 1;
        part_want(o, i, part[i].want, sizeof part[i].want);
        if (part[i].want[0] && part_start(o, i)) {
            if (part[i].web) { part_error(i, "Cannot start a thread."); part[i].retry = plat_tick64_ms() + PART_RETRY_MS; }
            else rc = 1;
        }
    }
    return rc;
}

static void serve_now(serve_t *o, const serve_t *given)
{
    *o = wset.own ? wset.own->o : *given;
    o->history = serve_history(o);
    snprintf(period_dev, sizeof period_dev, "%s", svc.dev.info.serial);
    device_tag(period_tag, sizeof period_tag);
    period_shared = svc_dev.several || *period_tag;
}

static void parts_forget(void)
{
    for (int i = 0; i < PARTS; i++) { part[i].s = NULL; part[i].stopping = 0; part[i].retry = 0; part[i].sig[0] = 0; part_error(i, ""); }
    plat_rwlock_write(&svc_hist.lock);
    hist_reset();
    plat_rwlock_write_done(&svc_hist.lock);
    webdata_forget();
    webrun_forget();
    svc_text(svc_srv.profile, sizeof svc_srv.profile, "");
}

/* ---- Which device ---- */

#define WEB_DEVICE_FILE "web-device.conf"

static void webdevice_line(void *ctx, const char *key, const char *val) 
{
    (void)ctx;
    if (!strcmp(key, "device")) snprintf(svc_dev.chosen, sizeof svc_dev.chosen, "%s", val);
    if (!strcmp(key, "first")) snprintf(svc_dev.first, sizeof svc_dev.first, "%s", val);
}

static void webdevice_read(void)
{
    svc_dev.chosen[0] = svc_dev.first[0] = 0;
    int bad = wfile_read(WEB_DEVICE_FILE, webdevice_line, NULL);
    if (bad) io_eprintf(WEB_DEVICE_FILE " cannot be read: the choice of the web app is not used.\n");
    svc_dev.noted = bad || *svc_dev.first;             /* a file that cannot be read keeps its choice for the next start */
}

static int webdevice_write(void)
{
    char t[800];
    snprintf(t, sizeof t, "# The device that was chosen in the web app, by its serial number. serial= in the configuration file wins.\n"
             "# first: the one that was here first. Reports and the log of others have their serial number in the name.\ndevice=%s\nfirst=%s\n",
             svc_dev.chosen, svc_dev.first);
    return wfile_write(WEB_DEVICE_FILE, t);
}

/* Every round of the owner thread: new settings, and the parts that they concern. */
static void webset_owner(serve_t *o)
{
    wgen_t *g = __atomic_exchange_n(&wset.next, NULL, __ATOMIC_ACQ_REL);
    if (g) {
        serve_t now = g->o;
        now.history = serve_history(&g->o);
        for (int i = 0; i < PARTS; i++) {
            part_want(&now, i, part[i].want, sizeof part[i].want);
            if (!strcmp(part[i].want, part[i].sig) || part[i].stopping) continue;      /* one that stops starts again as is wanted then */
            part[i].web = 1;
            part[i].retry = 0;
            part_error(i, "");
            part[i].sig[0] = 0;
            if (part[i].s) { part[i].stopping = 1; FLAG_SET(&part[i].s->stop, 1); }
        }
        settings_apply(&now, 0);
        *o = now;
        wgen_free(wset.own);
        wset.own = g;
        FLAG_SET(&wset.done, g->number);
    }
    int closing = 0;                                   /* two servers may be changing places: the port has to be free first */
    for (int i = 0; i < PT_SERVERS; i++) closing |= part[i].stopping;
    for (int i = 0; i < PARTS; i++) {
        if (i < PT_SERVERS && closing) continue;
        /* it has run for a minute: an error from now on is a new one, and is told again */
        if (part[i].s && part[i].retry && plat_tick64_ms() > part[i].retry + 60000) { part[i].retry = 0; part_error(i, ""); }
        if (part[i].s || !part[i].want[0] || !part[i].web || plat_tick64_ms() < part[i].retry) continue;
        if (part_start(o, i)) { part_error(i, "Cannot start a thread."); part[i].retry = plat_tick64_ms() + PART_RETRY_MS; }
    }
}

/* ---- What the page asks for ---- */

typedef struct { char *t; size_t k, n; } wtext_t;          /* a text that grows */

LBE_PRINTF(2, 3) static void wt_add(wtext_t *w, const char *fmt, ...)
{
    va_list ap;
    for (int i = 0; i < 2; i++) {
        va_start(ap, fmt);
        int len = vsnprintf(w->t ? w->t + w->k : NULL, w->t ? w->n - w->k : 0, fmt, ap);
        va_end(ap);
        if (len < 0) return;
        if (w->t && w->k + (size_t)len < w->n) { w->k += (size_t)len; return; }
        size_t n = (w->k + (size_t)len + 1024) * 2;
        char *t = realloc(w->t, n);
        if (!t) { if (w->t) w->t[w->k] = 0; return; }
        w->t = t;
        w->n = n;
    }
}

static void wt_quoted(wtext_t *w, const char *s)
{
    size_t n = 6 * strlen(s) + 8;
    char *t = malloc(n);
    if (t) json_escape(t, n, s);
    if (t && utf8_len(t) < 0) for (char *p = t; *p; p++) if (*p & 0x80) *p = '?';      /* from the configuration file, or an error text of the system */
    wt_add(w, "\"%s\"", t ? t : "");
    free(t);
}

static void wt_reply(web_conn_t *c, wtext_t *w, int head)
{
    if (w->t) web_reply(c, 200, "application/json", "", w->t, head); else web_say(c, 500, "", "Not enough memory.");
    free(w->t);
}

/* Why nothing can be changed here, "" = it can. */
static const char *wset_shut(void)
{
    if (!wset.cur) return "The settings of this service cannot be read.";
    if (wset.base.no_web_settings) return "The settings can only be changed in the configuration of the service: web_settings=no is there.";
    if (wset.base.ro) return "Read-only: the service was started so. The settings can only be changed in its configuration.";
    return "";
}

static void wset_get(web_conn_t *c, int head)
{
    wtext_t w = { 0 };
    const char *why = wset_shut();
    char v[700];
    wt_add(&w, "{\"editable\":%s,\"why\":", *why ? "false" : "true");
    wt_quoted(&w, why);
    wt_add(&w, ",\n\"settings\":{");
    for (int i = 0; i < WKEYS && wset.cur; i++) {
        wvalue(&wset.cur->o, i, v, sizeof v);
        wt_add(&w, "%s\"%s\":", i ? "," : "", wkeys[i].key);
        wt_quoted(&w, v);
    }
    wt_add(&w, "},\n\"changed\":[");
    for (int i = 0, n = 0; i < WKEYS && wset.cur; i++) if (wover(&wset.cur->l, i)) wt_add(&w, "%s\"%s\"", n++ ? "," : "", wkeys[i].key);
    wt_add(&w, "],\"locked\":[");
    for (int i = 0, n = 0; i < WKEYS; i++) if (wlocked(i)) wt_add(&w, "%s\"%s\"", n++ ? "," : "", wkeys[i].key);
    wt_add(&w, "],\"run\":");
    wt_quoted(&w, wset.base.al.act.command);
    wt_add(&w, "}\n");
    wt_reply(c, &w, head);
}

/* One setting of a request into the layer. 0 = done, else why. */
static int wset_take(wlayer_t *l, const char *key, char *val, int quoted, char *why, size_t n)
{
    static const char *const never[] = { "run", "web", "web_host", "web_settings", "lan", "system", "serial", "log", "interval", "chrony" };
    int k = wkey(key), kind = k < 0 ? 0 : wkeys[k].kind, on;
    for (size_t i = 0; i < sizeof never / sizeof never[0]; i++)
        if (!strcmp(key, never[i])) { snprintf(why, n, "%s can only be set in the configuration of the service.", key); return -1; }
    if (k < 0) { snprintf(why, n, "There is no setting %.39s.", key); return -1; }
    if (!quoted) {
        if (!strcmp(val, "null")) *val = 0;
        else if (!strcmp(val, "true") || !strcmp(val, "false")) strcpy(val, kind == WK_PORT || kind == WK_HISTORY ? *val == 't' ? "on" : "off" : *val == 't' ? "yes" : "no");
    }
    for (const char *p = val; *p; p++) if ((unsigned char)*p < 32 || *p == 127) { snprintf(why, n, "%s has a character that cannot be there.", key); return -1; }
    val = trim(val);
    if (strlen(val) > (strcmp(key, "webhook") ? 120 : 511)) { snprintf(why, n, "%s is too long.", key); return -1; }
    on = yes_or_no(val);
    if (*val && (kind == WK_SWITCH || kind == WK_LAN) && on < 0) { snprintf(why, n, "%s takes yes or no.", key); return -1; }
    if (*val && kind == WK_HISTORY && on < 0) { snprintf(why, n, "history takes on or off here. Its folder can only be named in the configuration of the service."); return -1; }
    if (*val && wlocked(k) && !on) { snprintf(why, n, "%s=yes is in the configuration of the service. It can only be switched off there.", key); return -1; }
    if (*val && kind == WK_PROFILE) {
        char *text = malloc(4097);
        for (char *p = val; *p; p++) *p = (char)tolower((unsigned char)*p);      /* as the names are kept */
        int none = !text || !profile_name_ok(val) || profile_kept(val, text, 4097);
        free(text);
        if (none) { snprintf(why, n, "%s: there is no profile %.60s here.", key, val); return -1; }
    }
    if (wlayer_put(l, k, val)) { snprintf(why, n, "Not enough memory."); return -1; }
    return 0;
}

static void wset_post(web_conn_t *c, const char *body)
{
    char key[40], val[2048], why[400], news[180] = "";
    int r, quoted, some = 0;
    uint64_t seen = 0;
    wlayer_t l;
    if (*wset_shut()) { web_say(c, 403, "", wset_shut()); return; }
    if (wlayer_copy(&l, &wset.cur->l)) { web_say(c, 500, "", "Not enough memory."); return; }
    while ((r = json_next(&body, key, sizeof key, val, sizeof val, &quoted)) == 1) {
        int k = wkey(key);
        if (k >= 0 && seen >> k & 1) { r = -1; break; }
        if (wset_take(&l, key, val, quoted, why, sizeof why)) { web_say(c, 400, "", why); wlayer_free(&l); return; }
        seen |= 1ull << k;
        some = 1;
    }
    if (r || !some) {
        web_say(c, 400, "", r ? "The request is not a flat JSON object of texts, numbers, true and false." : "Give the settings to change, such as {\"nmea\":\"on\"}.");
        wlayer_free(&l);
        return;
    }
    wgen_t *mine = wgen_make(&l, why, sizeof why), *theirs = mine ? wgen_make(&l, why, sizeof why) : NULL;
    if (!theirs) { web_say(c, 400, "", why); wgen_free(mine); wlayer_free(&l); return; }
    if (wlayer_write(&l)) {
        snprintf(why, sizeof why, "The settings cannot be saved (error %lu). Nothing was changed.", plat_last_error());
        web_say(c, 500, "", why);
        wgen_free(mine); wgen_free(theirs); wlayer_free(&l);
        return;
    }
    wlayer_free(&l);

    /* The event names what differs now, but no address and no serial number. */
    size_t at = 0;
    int differs = 0;
    for (int i = 0; i < WKEYS; i++) {
        char a[700], b[700];
        wvalue(&wset.cur->o, i, a, sizeof a);
        wvalue(&mine->o, i, b, sizeof b);
        if (!strcmp(a, b)) continue;
        differs = 1;
        if (at + 70 > sizeof news) { event_add("setting", "web app: %s", news); at = 0; }      /* the next line takes the others */
        int secret = !strcmp(wkeys[i].key, "webhook") || !strcmp(wkeys[i].key, "auto_connect_serial");
        at += (size_t)snprintf(news + at, sizeof news - at, "%s%s%s%.40s", at ? ", " : "", wkeys[i].key, secret ? " changed" : "=", secret ? "" : *b ? b : "(none)");
    }
    wgen_free(wset.cur);
    wset.cur = mine;
    long asked = theirs->number = ++wset.asked;
    wgen_free(__atomic_exchange_n(&wset.next, theirs, __ATOMIC_ACQ_REL));       /* one that the owner has not taken yet */
    if (differs) event_add("setting", "web app: %s", news);
    /* The owner thread takes it in its next round. It is waited for, so that a hidden position is hidden when the answer is there. */
    for (DWORD t0 = plat_tick_ms(); FLAG_GET(&wset.done) < asked && plat_tick_ms() - t0 < 1000; ) plat_sleep_ms(5);
    web_say(c, 200, "", !differs ? "Nothing is different." : FLAG_GET(&wset.done) < asked ? "Saved. It takes effect in a moment." : "Saved.");
}

/* The state of a server in the words of the Windows app. */
static void wserver_get(wtext_t *w, const wsrv_t *s, const serve_t *o, int i)
{
    static const char *const names[] = { "nmea", "http", "ubx", "ntp" };
    const int port[] = { o->nmea, o->http, o->ubx, o->ntp };
    char t[400];
    int lan = serve_lan(o, names[i]), tcp = i == PT_UBX, n = 0, up = i == PT_NMEA || i == PT_UBX ? s->tcp[tcp].up : s->req[i == PT_NTP].up;
    long requests = s->req[i == PT_NTP].requests;
    if (i == PT_NMEA || i == PT_UBX) for (int k = 0; k < NMEA_CLIENTS; k++) n += s->tcp[tcp].p[k].id != 0;
    if (!port[i]) snprintf(t, sizeof t, i == PT_UBX && hide_pos() ? "Off: the position is hidden" : "Off");
    else if (!up && s->error[i][0]) snprintf(t, sizeof t, "%s It is tried again.", s->error[i]);
    else if (!up) snprintf(t, sizeof t, "Starting");
    else if (i == PT_NMEA) snprintf(t, sizeof t, "On: %s port %d, %d program%s connected", lan ? "every network interface," : "127.0.0.1", port[i], n, n == 1 ? "" : "s");
    else if (i == PT_UBX) snprintf(t, sizeof t, "On, %d program%s connected", n, n == 1 ? "" : "s");
    else if (i == PT_HTTP) snprintf(t, sizeof t, "On, %ld request%s answered", requests, requests == 1 ? "" : "s");
    else snprintf(t, sizeof t, "On: %s. %ld request%s answered.", up == 2 ? "serving GPS time" : "waiting for GPS time, answering as unsynchronised", requests, requests == 1 ? "" : "s");
    wt_add(w, ",\n\"%s\":{\"on\":%s,\"port\":%d,\"lan\":%s,\"state\":", names[i], port[i] ? "true" : "false", port[i], lan ? "true" : "false");
    wt_quoted(w, t);
    wt_add(w, ",\"error\":");
    wt_quoted(w, port[i] && !up ? s->error[i] : "");
    if (i == PT_HTTP || i == PT_NTP) wt_add(w, ",\"requests\":%ld", up ? requests : 0L);
    if (i == PT_NTP) wt_add(w, ",\"delay_ms\":%d", o->delay);
    if (i == PT_NMEA || i == PT_UBX) {
        wt_add(w, ",\"clients\":[");
        for (int k = 0, first = 1; k < NMEA_CLIENTS; k++) {
            const wprog_t *p = &s->tcp[tcp].p[k];
            if (!p->id) continue;
            wt_add(w, "%s{\"id\":%ld,\"address\":\"%u.%u.%u.%u:%u\",\"since_utc\":%lld}", first ? "" : ",", p->id, p->from.ip[0], p->from.ip[1], p->from.ip[2], p->from.ip[3],
                   (unsigned)p->from.port, p->since);
            first = 0;
        }
        wt_add(w, "]");
    }
    wt_add(w, "}");
}

static void wservers_get(web_conn_t *c, int head)
{
    static wsrv_t s;                                   /* only the web thread is here */
    const serve_t *o = wset.cur ? &wset.cur->o : &wset.base;
    wtext_t w = { 0 };
    char ips[400] = "", t[300];
    plat_rwlock_read(&svc_srv_lock);
    s = svc_srv;
    plat_rwlock_read_done(&svc_srv_lock);
    lan_addresses(ips, sizeof ips);
    wt_add(&w, "{\"addresses\":[");
    for (char *p = ips, *e; *p; p = e) {
        e = p + strcspn(p, " ");
        wt_add(&w, "%s\"%.*s\"", p == ips ? "" : ",", (int)(e - p), p);
        e += strspn(e, " ");
    }
    wt_add(&w, "]");
    for (int i = 0; i < PT_SERVERS; i++) wserver_get(&w, &s, o, i);
    wt_add(&w, ",\n\"auto\":{\"state\":");
    wt_quoted(&w, s.profile);
    snprintf(t, sizeof t, "%s%s%s", o->al.on ? "On" : "Off", s.hook[0] ? ". " : "", s.hook);
    wt_add(&w, "},\n\"alerts\":{\"state\":");
    wt_quoted(&w, t);
    wt_add(&w, "},\n\"reports\":{\"last\":");
    wt_quoted(&w, o->al.report ? s.report : "");
    wt_add(&w, "}}\n");
    wt_reply(c, &w, head);
}

static void wkick(web_conn_t *c, const char *body)
{
    char t[24];
    int id, found = 0;
    if (!json_field(body, "id", t, sizeof t) || int_arg(t, 1, INT_MAX, &id)) { web_say(c, 400, "", "Give the id of a connected program: {\"id\":1}"); return; }
    plat_rwlock_write(&svc_srv_lock);
    for (int i = 0; i < 2; i++)
        for (int k = 0; k < NMEA_CLIENTS; k++) if (svc_srv.tcp[i].p[k].id == id) found = svc_srv.tcp[i].p[k].kick = 1;
    plat_rwlock_write_done(&svc_srv_lock);
    if (found) web_say(c, 200, "", "Disconnected."); else web_say(c, 400, "", "This program is not connected any more.");
}

static void whook_test(web_conn_t *c)
{
    const actions_t *a = wset.cur ? &wset.cur->o.al.act : &wset.base.al.act;
    char line[160];
    ULONGLONG now = plat_tick64_ms();
    if (!a->webhook[0]) { web_say(c, 400, "", "Type a webhook address first."); return; }
    plat_rwlock_write(&svc_srv_lock);
    int busy = svc_srv.testing && now - svc_srv.testing < 30000;
    if (!busy) { svc_srv.testing = now; snprintf(svc_srv.hook, sizeof svc_srv.hook, "Sending..."); }
    plat_rwlock_write_done(&svc_srv_lock);
    if (busy) { web_say(c, 400, "", "The last test message is still on its way."); return; }      /* one at a time, so answers cannot cross */
    alert_text(line, sizeof line, "TEST", "test message from LBE-Mini GPSDO Control");
    webhook_send_as(a->format, a->webhook, 0, line, svc_hook_test);
    web_say(c, 200, "", "Sending...");
}

/* ---- What every browser shows alike: favourites, horizon mask, reference position ---- */

#define WPREF_MAX 1000
enum { WP_FAVOURITES, WP_MASK, WP_REFERENCE, WPREFS };
static const char *const wprefs[WPREFS] = { "favourites", "mask", "reference" };

static void wpref_line(void *ctx, const char *key, const char *val)
{
    char (*v)[WPREF_MAX + 1] = ctx;
    for (int i = 0; i < WPREFS; i++) if (!strcmp(key, wprefs[i])) snprintf(v[i], sizeof v[i], "%s", val);
}

/* Is this a horizon mask? The rules of mask_parse() in ../gui/charts-sky.c: "10, 90-180:35". */
static int mask_ok(const char *p)
{
    for (;;) {
        p += strspn(p, " ,;");
        if (!*p) return 1;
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
    }
}

/* A reference position, "51.4779, -0.0015": as ref_parse() there. */
static int ref_ok(const char *text)
{
    double lat, lon;
    int used = 0;
    return !*text || (sscanf(text, "%lf , %lf %n", &lat, &lon, &used) == 2 && used && !text[used] && lat >= -89.9 && lat <= 89.9 && lon >= -180 && lon <= 180);
}

/* Reads the buttons as the apps do and writes them back; a damaged one, which they would leave out, is refused. */
static int favs_ok(char *v, char *why, size_t n)
{
    fav_t f[FAV_MAX];
    int want = 0, any = 0;
    for (const char *p = v; ; p++) {
        if (*p == '\\' && p[1]) { p++; any = 1; }
        else if (*p == ';' || !*p) { want += any; any = 0; if (!*p) break; }
        else if (*p != ' ') any = 1;
    }
    if (want > FAV_MAX) { snprintf(why, n, "There is room for %d buttons.", FAV_MAX); return 0; }
    int have = favs_parse(v, f);
    if (have != want) { snprintf(why, n, "A button is not understood. Each has a name of at most %d characters and a frequency that the device can make.", FAV_NAME); return 0; }
    if (favs_text(f, have, v, WPREF_MAX + 1)) { snprintf(why, n, "favourites is too long."); return 0; }
    return 1;
}

static void wprefs_get(web_conn_t *c, int head)
{
    static char v[WPREFS][WPREF_MAX + 1];
    wtext_t w = { 0 };
    memset(v, 0, sizeof v);
    wfile_read("web-prefs.conf", wpref_line, v);
    for (int i = 0; i < WPREFS; i++) {
        wt_add(&w, "%s\"%s\":", i ? "," : "{", wprefs[i]);
        if (i == WP_REFERENCE && hide_pos()) wt_add(&w, "null"); else wt_quoted(&w, v[i]);
    }
    wt_add(&w, "}\n");
    wt_reply(c, &w, head);
}

static void wprefs_post(web_conn_t *c, const char *body)
{
    static char v[WPREFS][WPREF_MAX + 1], t[WPREFS * (WPREF_MAX + 20)];
    char key[40], val[2048], why[300];
    int r, quoted, some = 0, k = 0, seen = 0;
    if (*wset_shut()) { web_say(c, 403, "", wset_shut()); return; }
    memset(v, 0, sizeof v);
    if (wfile_read("web-prefs.conf", wpref_line, v)) { web_say(c, 500, "", "web-prefs.conf cannot be read. Nothing was changed."); return; }
    while ((r = json_next(&body, key, sizeof key, val, sizeof val, &quoted)) == 1) {
        int i = 0;
        while (i < WPREFS && strcmp(key, wprefs[i])) i++;
        if (i == WPREFS) { snprintf(why, sizeof why, "There is no %.39s here.", key); web_say(c, 400, "", why); return; }
        if (seen >> i & 1) { r = -1; break; }
        seen |= 1 << i;
        if (!quoted && !strcmp(val, "null")) val[0] = 0;
        why[0] = 0;
        char *p = trim(val);
        size_t len = strlen(p);
        if (len > WPREF_MAX) snprintf(why, sizeof why, "%s is too long: 1000 bytes at most.", key);
        for (size_t j = 0; j < len; j++) if ((unsigned char)p[j] < 32 || p[j] == 127) { snprintf(why, sizeof why, "%s has a character that cannot be there.", key); break; }
        if (*why) { web_say(c, 400, "", why); return; }
        if (i == WP_REFERENCE && hide_pos()) { web_say(c, 400, "", "The position is hidden: the reference position cannot be changed."); return; }
        snprintf(v[i], sizeof v[i], "%s", p);
        if (i == WP_MASK && !mask_ok(v[i])) snprintf(why, sizeof why, "The horizon mask is not understood. Example: 10, 90-180:35");
        if (i == WP_REFERENCE && !ref_ok(v[i])) snprintf(why, sizeof why, "The reference position is not understood. Example: 51.4779, -0.0015");
        if (i == WP_FAVOURITES) favs_ok(v[i], why, sizeof why);
        if (*why) { web_say(c, 400, "", why); return; }
        some = 1;
    }
    if (r || !some) { web_say(c, 400, "", "Give favourites, mask or reference, as texts."); return; }
    for (int i = 0; i < WPREFS; i++) if (v[i][0]) k += snprintf(t + k, sizeof t - (size_t)k, "%s=%s\n", wprefs[i], v[i]);
    t[k] = 0;
    if (wfile_write("web-prefs.conf", t)) {
        snprintf(why, sizeof why, "This cannot be saved (error %lu). Nothing was changed.", plat_last_error());
        web_say(c, 500, "", why);
    } else web_say(c, 200, "", "Saved.");
}

/* Why the web app cannot change over, or "". */
static const char *wdevice_shut(void)
{
    if (svc_dev.fixed) return "The configuration of the service names the device: serial= is there.";
    return wset_shut();
}

/* The devices that are connected. The list is kept for 2 s: looking for them takes the system a while. */
static int wdevices(devinfo_t **list)
{
    static devinfo_t have[16];
    static int n;
    static ULONGLONG at;
    if (!at || plat_tick64_ms() - at >= 2000) {
        n = enum_devices(have, 16);
        qsort(have, (size_t)n, sizeof *have, serial_cmp);
        at = plat_tick64_ms();
    }
    *list = have;
    return n;
}

static void wdevices_get(web_conn_t *c, int head)
{
    wtext_t w = { 0 };
    devinfo_t *l;
    char why[300];
    int n = wdevices(&l);
    plat_rwlock_read(&svc_dev.lock);
    snprintf(why, sizeof why, "%s", svc_dev.why);
    plat_rwlock_read_done(&svc_dev.lock);
    wt_add(&w, "{\"devices\":[");
    for (int i = 0; i < n; i++) {
        wt_add(&w, "%s{\"serial\":", i ? "," : "");
        wt_quoted(&w, l[i].serial);
        wt_add(&w, ",\"product\":");
        wt_quoted(&w, l[i].product);
        wt_add(&w, ",\"firmware\":\"%x.%02x\",\"current\":%s}", l[i].version >> 8, l[i].version & 0xFF, !strcasecmp(l[i].serial, svc.dev.info.serial) ? "true" : "false");
    }
    wt_add(&w, "],\n\"changeable\":%s,\"why\":", *wdevice_shut() ? "false" : "true");
    wt_quoted(&w, wdevice_shut());
    wt_add(&w, ",\"missing\":");                       /* the chosen one, while another stands in for it */
    wt_quoted(&w, svc_dev.other ? svc_dev.chosen : "");
    wt_add(&w, ",\"several\":%s,\"kept\":%s,\"error\":", svc_dev.several ? "true" : "false", svc_dev.unkept ? "false" : "true");
    wt_quoted(&w, why);
    wt_add(&w, "}\n");
    wt_reply(c, &w, head);
}

static void wdevice_post(web_conn_t *c, const char *body)
{
    char t[192];
    devinfo_t *l;
    int n, i = 0;
    if (*wdevice_shut()) { web_say(c, 403, "", wdevice_shut()); return; }
    if (!json_field(body, "serial", t, sizeof t) || !*t) { web_say(c, 400, "", "Give the serial number of a connected device: {\"serial\":\"...\"}"); return; }
    n = wdevices(&l);
    while (i < n && strcasecmp(l[i].serial, t)) i++;
    if (i == n) { web_say(c, 400, "", "This device is not connected."); return; }
    if (!strcasecmp(t, svc.dev.info.serial) && !svc_dev.other) { web_say(c, 200, "", "This is the device in use."); return; }
    plat_rwlock_write(&svc_dev.lock);
    snprintf(svc_dev.want, sizeof svc_dev.want, "%s", l[i].serial);
    svc_dev.why[0] = 0;
    plat_rwlock_write_done(&svc_dev.lock);
    web_say(c, 200, "", "Changing over. This takes a few seconds.");
}

static int webset_request(web_conn_t *c, const char *what, const char *query, const char *body, int head)
{
    (void)query;
    if (!body) {
        if (!strcmp(what, "settings")) wset_get(c, head);
        else if (!strcmp(what, "servers")) wservers_get(c, head);
        else if (!strcmp(what, "prefs")) wprefs_get(c, head);
        else if (!strcmp(what, "devices")) wdevices_get(c, head);
        else return 0;
    } else if (!strcmp(what, "settings")) wset_post(c, body);
    else if (!strcmp(what, "kick")) wkick(c, body);
    else if (!strcmp(what, "webhook-test")) whook_test(c);
    else if (!strcmp(what, "prefs")) wprefs_post(c, body);
    else if (!strcmp(what, "device")) wdevice_post(c, body);
    else return 0;
    return 1;
}
