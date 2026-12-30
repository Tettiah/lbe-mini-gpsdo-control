/*
 * lbe-mini-gpsdo-control-events.c - alerts, event log, still-running message and periodic reports
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../license.txt)
 *
 * Part of the core: lbe-mini-gpsdo-control-core.c includes this file, so it is NOT compiled on its own and no
 * build line names it.
 *
 * What is watched for (monitor_check()) and the alert actions are in the core file; here are
 *   - the readable form of a message, and the post to ntfy (https://docs.ntfy.sh/publish/): the text is the body of a
 *     POST to the topic's address, with the headers Title, Priority and Tags
 *   - the event log, events.csv: utc,source,kind,text, one line per event. Longer than 4 MB it becomes events-1.csv.
 *     Kinds: start stop connected disconnected signal lock fix alert setting output clear.
 *     It never holds the position or an address
 *   - the service's parts "alerts" and "reports", and the commands "events" and "report --period"
 *   - the report of a week (from Monday) or a month by local time, reports/report-2026-w51.txt or report-2026-12.txt
 *
 * Switches of the simulator for tests: GPSDO_SIM_HEARTBEAT=SECONDS (instead of hours), GPSDO_SIM_PERIOD=SECONDS (a "week" or
 * "month" is that long, counted from 1970), GPSDO_SIM_EVENTS_MAX=BYTES (instead of 4 MB), GPSDO_SIM_NOW=UTC (seconds since
 * 1970: the time "report --period" takes for now), GPSDO_SIM_CLOCK=OFF:SEC (hist_sim_clock() in -histfile.c), GPSDO_SIM_BOOT and
 * GPSDO_SIM_SUPPLY_LOW (the computer's power, further down).
 */
#include "lbe-mini-gpsdo-control-history.c"       /* the samples and their tiers, as the apps have them */
#include "lbe-mini-gpsdo-control-histfile.c"

/* A whole number from a test switch, only with the simulator; 0 = not set. */
static long long sim_number(const char *name)
{
    const char *e = g_sim ? getenv(name) : NULL;
    long long v = e ? strtoll(e, NULL, 10) : 0;
    return v > 0 ? v : 0;
}

static long long unix_now(void) { return plat_utc_100ns() / 10000000 - 11644473600LL; }

/* 10 MHz, 28.8 MHz, 1 kHz */
static void hz_text(char *t, size_t n, freq_t f)
{
    double hz = (double)f.num / f.den;
    if (1000 % f.den) {                                /* finer than a millihertz: not rounded */
        freq_to_text(f, t, n);
        size_t k = strlen(t);
        snprintf(t + k, n - k, " Hz");
        return;
    }
    const char *unit = hz >= 1e6 ? "MHz" : hz >= 1e3 ? "kHz" : "Hz";
    char num[48];
    snprintf(num, sizeof num, "%.*f", hz >= 1e6 ? 9 : hz >= 1e3 ? 6 : 3, hz / (hz >= 1e6 ? 1e6 : hz >= 1e3 ? 1e3 : 1));
    size_t k = strlen(num);
    while (k > 1 && num[k - 1] == '0') num[--k] = 0;
    if (num[k - 1] == '.') num[--k] = 0;
    snprintf(t, n, "%s %s", num, unit);
}

/* ------------------------------------------------------------------ */
/* Messages for people                                                  */
/* ------------------------------------------------------------------ */

/* The parts of a line of alert_text(): "12:00:00 UTC  ALERT      GPS fix lost". Returns the last one. */
static const char *line_parts(const char *line, char *head, size_t n)
{
    const char *p = strstr(line, " UTC  ");
    *head = 0;
    if (!p) return line;
    p += 6;
    size_t k = strcspn(p, " ");
    snprintf(head, n, "%.*s", (int)k, p);
    p += k;
    return p + strspn(p, " ");
}

void alert_sentence(char *out, size_t n, const char *line)
{
    static const struct { const char *text, *say; } t[] = {
        { "GPS signal lost, holdover", "GPS signal lost. The device runs on without GPS (holdover)." },
        { "PLL UNLOCKED", "The PLL has lost its lock. The output frequency is not reliable now." },
        { "GPS fix lost", "GPS fix lost. The receiver has too few usable satellites." },
        { "GPS signal back", "The GPS signal is back" },
        { "PLL locked", "The PLL is locked again" },
        { "GPS fix back", "The GPS fix is back" },
        { "enough satellites again", "There are enough satellites again" },
        { "signal strong enough again", "The GPS signal is strong enough again" },
        { "holdover ended", "The device follows GPS again" },
        { "device disconnected", "The device was unplugged, or it does not answer any more." },
        { "device connected again", "The device is connected again." },
    };
    char head[16], how[40];
    const char *what = line_parts(line, head, sizeof head), *after = strstr(what, " after ");
    long long s;
    int len = 0, sats, limit;
    double cno;
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) {
        size_t k = strlen(t[i].text);
        if (strncmp(what, t[i].text, k) || (what[k] && what + k != after)) continue;
        if (!after || sscanf(after, " after %lld s", &s) != 1) { snprintf(out, n, "%s", t[i].say); return; }
        dur_text(how, sizeof how, s < 0 ? 0 : s);
        snprintf(out, n, "%s, after %s%s.", t[i].say, how, t[i].text[0] == 'h' || strstr(after, "holdover") ? " without it" : "");
        return;
    }
    if (sscanf(what, "only %d satellites used, limit %d", &sats, &limit) == 2)
        len = snprintf(out, n, "Only %d satellite%s in use, fewer than the limit of %d. Is the antenna covered?", sats, sats == 1 ? " is" : "s are", limit);
    else if (sscanf(what, "weak signal, %lf dBHz on average, limit %d", &cno, &limit) == 2)
        len = snprintf(out, n, "The satellite signals are weak: %.1f dBHz on average, below the limit of %d. Check the antenna and its cable.", cno, limit);
    else if (sscanf(what, "in holdover for more than %d min", &limit) == 1)
        len = snprintf(out, n, "No GPS for more than %d minute%s: the device still runs on its own, and its frequency drifts.", limit, limit == 1 ? "" : "s");
    if (len > 0) return;
    snprintf(out, n, "%s", what);                      /* any other text: with a capital and a full stop */
    if (*out) *out = (char)toupper((unsigned char)*out);
    size_t k = strlen(out);
    if (k && k + 1 < n && !strchr(".!?", out[k - 1])) { out[k] = '.'; out[k + 1] = 0; }
}

int webhook_format(const char *name)
{
    return !strcasecmp(name, "auto") ? HOOK_AUTO : !strcasecmp(name, "json") ? HOOK_JSON : !strcasecmp(name, "ntfy") ? HOOK_NTFY : -1;
}

int webhook_uses_ntfy(int format, const char *url)
{
    if (format != HOOK_AUTO) return format == HOOK_NTFY;
    const char *h = strstr(url, "://");
    if (!h) return 0;
    h += 3;
    size_t len = strcspn(h, "/?#");
    for (size_t i = len; i > 0; i--) if (h[i - 1] == '@') { h += i; break; }       /* behind a user name */
    return !strncasecmp(h, "ntfy.", 5);                /* ntfy.sh too */
}

/* Called from the webhook's own thread. */
static int ntfy_post(const char *url, int raised, const char *line, char *err, size_t errn)
{
    static const struct { const char *head, *title; } titles[] = {
        { "RECOVERED", "recovered" }, { "RUNNING", "still running" }, { "REPORT", "report" }, { "STARTED", "alerts are on" }, { "TEST", "test" } };
    char head[16], title[64] = "message", text[400], h1[96], h2[40], h3[64];
    line_parts(line, head, sizeof head);
    for (size_t i = 0; i < sizeof titles / sizeof titles[0]; i++) if (!strcmp(head, titles[i].head)) snprintf(title, sizeof title, "%s", titles[i].title);
    alert_sentence(text, sizeof text, line);
    snprintf(h1, sizeof h1, "Title: LBE-Mini GPSDO: %s", raised ? "alert" : title);
    snprintf(h2, sizeof h2, "Priority: %d", raised ? 4 : 3);
    snprintf(h3, sizeof h3, "Tags: %s", raised ? "warning" : !strcmp(head, "RECOVERED") ? "white_check_mark" : "information_source");
    const char *headers[] = { h1, h2, h3, NULL };
    return plat_http_post(url, "text/plain; charset=utf-8", headers, text, "LBE-Mini GPSDO Control/" MINIGPS_VERSION, err, errn);
}

/* watch and log, and the service: which limits are watched as well */
static void alert_limits_print(const alert_cfg_t *c)
{
    if (c->min_sats) io_printf("Also reported: fewer than %d satellites in use.\n", c->min_sats);
    if (c->min_cno) io_printf("Also reported: signals below %d dBHz on average.\n", c->min_cno);
    if (c->max_holdover_min) io_printf("Also reported: holdover of more than %d min.\n", c->max_holdover_min);
}

/* ------------------------------------------------------------------ */
/* Event log                                                            */
/* ------------------------------------------------------------------ */

#define EVENTS_MAX  (4 * 1024 * 1024)
#define EVENTS_HEAD "utc,source,kind,text\n"

static struct { char source[16]; int system; volatile long told; } g_events = { "command", 0, 0 };

void event_open(const char *source, int system)
{
    snprintf(g_events.source, sizeof g_events.source, "%s", source);
    g_events.system = system;
}

/* A field of a CSV line: quoted when it must be, always on one line. */
static size_t csv_put(char *o, size_t n, const char *s)
{
    int quote = strpbrk(s, ",\"\r\n") != NULL;
    size_t k = 0;
    if (quote) o[k++] = '"';
    for (; *s && k + 4 < n; s++) {
        if (*s == '"') o[k++] = '"';
        o[k++] = (unsigned char)*s < ' ' ? ' ' : *s;
    }
    if (quote) o[k++] = '"';
    o[k] = 0;
    return k;
}

int event_add(const char *kind, const char *fmt, ...)
{
    char dir[1100], path[1200], older[1200], text[200], line[520], now[64];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    utc_now_text(now, sizeof now);
    int k = snprintf(line, sizeof line, "%s,%s,%s,", now, g_events.source, kind);
    k += (int)csv_put(line + k, sizeof line - (size_t)k - 2, text);
    line[k] = '\n';
    line[k + 1] = 0;
    long long most = sim_number("GPSDO_SIM_EVENTS_MAX");
    if (!data_dir(dir, sizeof dir, g_events.system)) snprintf(dir, sizeof dir, "(no folder)");
    else {
        hist_path(path, sizeof path, dir, "events.csv");
        hist_path(older, sizeof older, dir, "events-1.csv");
        for (int i = 0; i < 2; i++) {
            if (!plat_file_append(path, older, most ? most : EVENTS_MAX, EVENTS_HEAD, line)) return 0;
            if (i || plat_make_dirs(dir)) break;       /* the folder is made when it is missing */
        }
    }
    unsigned long err = plat_last_error();
    if (!plat_atomic_xchg(&g_events.told, 1)) {
        session_t *me = g_ses;                         /* this program's own trouble, not the client's */
        if (ses_remote()) g_ses = NULL;
        io_eprintf("The event log in %s cannot be written (error %lu). This is said only once.\n", dir, err);
        g_ses = me;
    }
    plat_set_last_error(err);
    return -1;
}

void event_alert(int raised, const char *line)
{
    static const struct { const char *text, *kind; } t[] = {
        { "GPS signal ", "signal" }, { "PLL ", "lock" }, { "GPS fix ", "fix" }, { "device disconnected", "disconnected" },
        { "device connected", "connected" }, { "power ", "power" }, { "computer went off", "power" }, { "supply voltage ", "power" } };
    char head[16];
    const char *what = line_parts(line, head, sizeof head), *kind = "alert";
    (void)raised;                                      /* the text says it: event_is_alert() */
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) if (!strncmp(what, t[i].text, strlen(t[i].text))) { kind = t[i].kind; break; }
    event_add(kind, "%s", what);
}

int event_is_alert(const event_t *e)
{
    static const char *const kinds[] = { "signal", "lock", "fix", "alert", "disconnected", "power" };
    for (size_t i = 0; i < sizeof kinds / sizeof kinds[0]; i++) if (!strcmp(e->kind, kinds[i])) return !strstr(e->text, " after ");
    return 0;
}

/* feat_set() has sent this command: a change of the settings is an event. */
static void event_setting(const BYTE *b, int len)
{
    if (len >= 2 && b[0] == CMD_OUTPUT_EN) event_add("output", "output switched %s", b[1] & 1 ? "on" : "off");
    else if (len >= 2 && b[0] == CMD_DRIVE) event_add("setting", "drive set to %d mA", drive_ma[b[1] & 3]);
    else if (len >= 3 && b[0] == CMD_WRITE_REG) event_add("setting", "register %u set to %u", b[1], b[2]);
    else if (len >= 20 && b[0] == CMD_SET_PLAN) {
        BYTE rb[64] = { 0 };                           /* written as it is read back, one byte earlier */
        plan_t p;
        int en, drv;
        char hz[64];
        for (int i = 1; i < 20; i++) rb[i + 2] = b[i];
        plan_decode(rb, &p, &en, &drv);
        hz_text(hz, sizeof hz, plan_freq(&p));
        event_add("setting", "frequency set to %s", hz);
    }
}

/* One line of the file. 1 = an event. */
static int event_parse(char *s, event_t *e)
{
    char *f[4], *o;
    memset(e, 0, sizeof *e);
    for (int i = 0; i < 4; i++) {
        f[i] = s;
        if (*s == '"') {
            f[i] = o = ++s;
            while (*s && (*s != '"' || s[1] == '"')) { if (*s == '"') s++; *o++ = *s++; }
            if (*s != '"') return 0;                   /* cut off */
            s++;
            char end = *s;
            *o = 0;
            if (end && end != ',') return 0;
            if (i < 3 && !end) return 0;
            s++;
        } else {
            s += strcspn(s, ",");
            if (i < 3 && !*s) return 0;
            if (*s) *s++ = 0;
        }
    }
    if ((e->utc = parse_utc(f[0])) < 0) return 0;      /* the header line, or damage */
    snprintf(e->source, sizeof e->source, "%s", f[1]);
    snprintf(e->kind, sizeof e->kind, "%s", f[2]);
    snprintf(e->text, sizeof e->text, "%s", f[3]);
    return 1;
}

/* The next line without its end; one that is longer than any of ours comes back empty. 0 = end of the file. */
static int event_line(FILE *f, char *line, size_t n)
{
    size_t k = 0;
    int c;
    while ((c = fgetc(f)) != EOF && c != '\n') {
        if (k < n) line[k] = c < ' ' || c == 127 ? ' ' : (char)c;
        k++;
    }
    size_t end = k < n ? k : 0;
    while (end && line[end - 1] == ' ') end--;         /* a CR, if somebody has edited the file */
    line[end] = 0;
    return c != EOF || k;
}

int events_read(event_t **out, int max, long long since, int system)
{
    char dir[1100], path[1200], line[1024];
    size_t n = 0, room = 0, next = 0;
    event_t *a = NULL, e;
    *out = NULL;
    if (!data_dir(dir, sizeof dir, system)) return 0;
    for (int i = 0; i < 2; i++) {
        hist_path(path, sizeof path, dir, i ? "events.csv" : "events-1.csv");
        errno = 0;
        FILE *f = plat_fopen(path, "rb");
        int bad = !f && errno != ENOENT;               /* e.g. the service's log, and this user is not in its group */
        while (f && event_line(f, line, sizeof line)) {
            if (!event_parse(line, &e) || e.utc < since) continue;
            if (max > 0 && n == (size_t)max) { a[next] = e; next = (next + 1) % n; continue; }     /* a ring of the newest */
            if (n == room) {
                room = room ? room * 2 : 256;
                if (max > 0 && room > (size_t)max) room = (size_t)max;
                event_t *b = realloc(a, room * sizeof *a);
                if (!b) { free(a); fclose(f); return -1; }
                a = b;
            }
            a[n++] = e;
        }
        if (f) { bad = ferror(f) != 0; fclose(f); }
        if (bad) { free(a); return -2; }
    }
    if (next) {                                        /* the ring's oldest to the front */
        event_t *b = malloc(n * sizeof *b);
        if (!b) { free(a); return -1; }
        for (size_t i = 0; i < n; i++) b[i] = a[(next + i) % n];
        free(a);
        a = b;
    }
    *out = a;
    return (int)n;
}

#define EVENT_CSV_MAX 520

/* An event as a line of the exported file. */
static void event_csv(char *line, size_t n, const event_t *e)
{
    char text[420];
    plat_tm_t t = { 0 };
    plat_100ns_to_tm((e->utc + 11644473600LL) * 10000000, &t);
    csv_put(text, sizeof text, e->text);
    snprintf(line, n, "%04d-%02d-%02dT%02d:%02d:%02dZ,%s,%s,%s\n", t.year, t.mon, t.day, t.hour, t.min, t.sec, e->source, e->kind, text);
}

int events_export(const char *path, const event_t *e, int n)
{
    FILE *f = plat_fopen(path, "wb");
    if (!f) return -1;
    fputs(EVENTS_HEAD, f);
    for (int i = 0; i < n; i++) {
        char line[EVENT_CSV_MAX];
        event_csv(line, sizeof line, &e[i]);
        fputs(line, f);
    }
    int bad = ferror(f) != 0;
    return fclose(f) || bad ? -1 : 0;
}

/* ------------------------------------------------------------------ */
/* Still running                                                        */
/* ------------------------------------------------------------------ */

int heartbeat_due(heartbeat_t *h, int hours)
{
    ULONGLONG now = plat_tick64_ms(), s = (ULONGLONG)sim_number("GPSDO_SIM_HEARTBEAT");
    ULONGLONG every = s ? s * 1000 : (ULONGLONG)hours * 3600000;
    if (hours != h->hours) { h->hours = hours; h->next = now + every; }
    if (hours <= 0 || now < h->next) return 0;
    h->next += every;
    if (h->next <= now) h->next = now + every;         /* the computer slept: one message is enough */
    return 1;
}

void heartbeat_text(char *out, size_t n, const status_t *s, long long alert_ago_s, long long up_s)
{
    char what[300], state[100], output[80] = "", ago[40], last[80], hold[60] = "", hz[64];
    dur_text(ago, sizeof ago, alert_ago_s >= 0 ? alert_ago_s : up_s < 0 ? 0 : up_s);
    if (alert_ago_s >= 0) snprintf(last, sizeof last, "last alert %s ago", ago);
    else snprintf(last, sizeof last, "no alert in %s", ago);
    if (s->connected && s->reports && s->holdover_s >= 0) {
        char h[40];
        dur_text(h, sizeof h, s->holdover_s);
        snprintf(hold, sizeof hold, " (holdover %s)", h);
    }
    if (!s->connected) snprintf(state, sizeof state, "no device");
    else if (!s->reports) snprintf(state, sizeof state, "no data from the device yet");
    else snprintf(state, sizeof state, "GPS signal %s%s, PLL %s", s->flags & 1 ? "lost" : "yes", hold, s->flags & 2 ? "unlocked" : "locked");
    if (s->connected && s->have_plan) {
        hz_text(hz, sizeof hz, plan_freq(&s->plan));
        snprintf(output, sizeof output, ", output %s %s", hz, s->enabled ? "on" : "off");
    }
    snprintf(what, sizeof what, "still running: %s%s, %s", state, output, last);
    alert_text(out, n, "RUNNING", what);
}

/* ------------------------------------------------------------------ */
/* Weeks and months                                                     */
/* ------------------------------------------------------------------ */

int period_kind(const char *name)
{
    return !strcasecmp(name, "week") ? PERIOD_WEEK : !strcasecmp(name, "month") ? PERIOD_MONTH : !strcasecmp(name, "off") ? PERIOD_OFF : -1;
}

/* The local date at utc as days since 1970-01-01, and as year and month. */
static long long local_day(long long utc, plat_tm_t *t)
{
    plat_tm_t d = { 0 };
    int64_t at = 0;
    if (!plat_utc_to_local((utc + 11644473600LL) * 10000000, t)) plat_100ns_to_tm((utc + 11644473600LL) * 10000000, t);
    d.year = t->year; d.mon = t->mon; d.day = t->day;
    plat_tm_to_100ns(&d, &at);
    return at / 864000000000LL - 134774;               /* days from 1601 to 1970 */
}

/* When that local day begins, in UTC seconds. By search, because the clock may change on any day, also at midnight. */
static long long day_start(long long day)
{
    long long lo = day * 86400 - 15 * 3600, hi = day * 86400 + 15 * 3600;       /* zones go from UTC-12 to UTC+14 */
    plat_tm_t t;
    while (hi - lo > 1) {
        long long mid = lo + (hi - lo) / 2;
        if (local_day(mid, &t) >= day) hi = mid; else lo = mid;
    }
    return hi;
}

static void day_date(long long day, plat_tm_t *t) { plat_100ns_to_tm((day + 134774) * 864000000000LL, t); }

void period_at(period_t *p, int kind, long long utc)
{
    long long len = sim_number("GPSDO_SIM_PERIOD");
    plat_tm_t t, d;
    memset(p, 0, sizeof *p);
    p->kind = kind;
    if (len) {
        p->from = utc / len * len;
        p->to = p->from + len;
        snprintf(p->name, sizeof p->name, "sim-%lld", p->from);
        return;
    }
    long long day = local_day(utc, &t);
    if (kind == PERIOD_WEEK) {
        long long monday = day - (day + 3) % 7;        /* 1970-01-01 was a Thursday */
        p->from = day_start(monday);
        p->to = day_start(monday + 7);
        /* ISO 8601: the week belongs to the year its Thursday is in */
        day_date(monday + 3, &d);
        plat_tm_t jan = { d.year, 1, 1, 0, 0, 0, 0 };
        int64_t first = 0;
        plat_tm_to_100ns(&jan, &first);
        snprintf(p->name, sizeof p->name, "%04u-w%02d", d.year, (int)((monday + 3 + 134774 - first / 864000000000LL) / 7 + 1));
        return;
    }
    p->from = day_start(day - t.day + 1);
    for (long long next = day - t.day + 29; ; next++) {
        day_date(next, &d);
        if (d.day == 1) { p->to = day_start(next); break; }
    }
    snprintf(p->name, sizeof p->name, "%04u-%02u", t.year, t.mon);
}

void period_before(period_t *p) { period_at(p, p->kind, p->from - 1); }

/* Losses of the signal, or of the lock, over samples in time order: as report_stats() of ../gui/charts-stab.c counts them. */
typedef struct { unsigned lost_s, events, longest, run; int on, part; } loss_t;    /* part: longest is not exact */

static void loss_add(loss_t *l, const sample_t *prev, const sample_t *s, int next, int pll)
{
    const int real = pll ? 8 : 4, start = pll ? 2 : 1, first = pll ? EDGE_PLL_FIRST : EDGE_GPS_FIRST, last = pll ? EDGE_PLL_LAST : EDGE_GPS_LAST;
    unsigned lost = pll ? s->pll_unlocked_s : s->gps_lost_s, count = pll ? s->pll_losses : s->gps_losses;
    if (!next || (s->startup & start)) l->on = -1;     /* the state before is not known */
    int edges = next && (prev->edge & s->edge & EDGE_KNOWN);
    int cont = edges ? (prev->edge & last) && (s->edge & first) : 1;
    int full = next && (pll ? prev->pll_unlocked_s : prev->gps_lost_s) >= (prev->n ? prev->n : 1u);
    int fresh = !l->on || ((s->startup & real) && (l->on < 0 || !(prev->startup & real) || !cont));
    l->lost_s += lost;
    if (s->edge & EDGE_KNOWN) l->events += count - (edges && cont && count);
    else if (lost && fresh) l->events++;
    if (!lost) l->run = 0;
    else if (fresh) l->run = lost;
    else if (l->run) l->run = (edges ? cont : full) ? l->run + lost : lost;
    if (l->run > l->longest) { l->longest = l->run; l->part = count > 1; }
    l->on = lost != 0;
}

/* The samples of a time, each second once: from the finest tier that still has it. Each coarser tier is used only
   for the time before the finer one begins, at a border that all finer ones share. */
typedef struct { const ring_t *r; int tier; unsigned at; long long begin[TIERS + 1]; } samples_t;

static const sample_t *ring_nth(const ring_t *r, int t, unsigned i)      /* ring_at() for any program's rings */
{
    return &r[t].a[(r[t].next + tier_def[t].cap - r[t].n + i) % tier_def[t].cap];
}

static void samples_open(samples_t *it, const void *rings)
{
    memset(it, 0, sizeof *it);
    it->r = rings;
    long long begin = LLONG_MAX;
    for (int t = 0; t < TIERS; t++) {
        long long b = it->r[t].a && it->r[t].n ? ring_nth(it->r, t, 0)->utc : LLONG_MAX;
        if (b != LLONG_MAX && it->r[t].n == tier_def[t].cap && t + 1 < TIERS) {        /* full: older ones are in the next tier */
            long long step = tier_def[t + 1].step;
            b = (b + step - 1) / step * step;
        }
        if (b < begin) begin = b;
        it->begin[t] = begin;
    }
    it->tier = TIERS - 1;
}

static const sample_t *samples_next(samples_t *it)
{
    for (; it->tier >= 0; it->tier--, it->at = 0) {
        int t = it->tier;
        long long end = t ? it->begin[t - 1] : LLONG_MAX;
        while (it->r[t].a && it->at < it->r[t].n) {
            const sample_t *s = ring_nth(it->r, t, it->at++);
            if ((long long)s->utc + tier_def[t].step > end) break;            /* from here on the finer tier has it */
            if ((long long)s->utc >= it->begin[t]) return s;
        }
    }
    return NULL;
}

static void local_text(char *t, size_t n, long long utc)
{
    plat_tm_t l = { 0 };
    local_day(utc, &l);
    snprintf(t, n, "%04u-%02u-%02u %02u:%02u", l.year, l.mon, l.day, l.hour, l.min);
}

/* Availability never rounds up to 100 while something was lost. */
static void pct_text(char *t, size_t n, double lost, double all)
{
    double p = all > 0 ? 100.0 * (1 - lost / all) : 0;
    if (lost > 0 && p > 99.999) p = 99.999;
    snprintf(t, n, p == 100 ? "100 %%" : p > 99.9 ? "%.3f %%" : "%.2f %%", p);
}

/* Set by the service, which can have one device and then another: the one a report is about, its part of the file's name, and
   whether the event log has the alerts of several. Empty in the apps. */
static char period_dev[192], period_tag[100];
static int  period_shared;

int period_report(const void *rings, const period_t *p, long long now, int system, char *text, size_t n, char *brief, size_t bn)
{
    samples_t it;
    const sample_t *s, *prev = NULL;
    acc_t a = { 0 };
    loss_t gps = { .on = -1 }, pll = { .on = -1 };
    double seen = 0;
    unsigned step = 1;
    int coarse = 0;
    float umin = 1e9f;
    long long to = p->to < now ? p->to : now, all = to - p->from;
    if (n) *text = 0;
    if (bn) *brief = 0;
    if (all <= 0) return 0;
    samples_open(&it, rings);
    while ((s = samples_next(&it))) {
        unsigned st = tier_def[it.tier].step;
        long long mid = (long long)s->utc + st / 2;    /* an hour that a border cuts counts where most of it lies */
        if (mid < p->from || mid >= to) continue;
        loss_add(&gps, prev, s, prev && (long long)s->utc <= (long long)prev->utc + (step > 1 ? step : 3), 0);
        loss_add(&pll, prev, s, prev && (long long)s->utc <= (long long)prev->utc + (step > 1 ? step : 3), 1);
        prev = s;
        step = st;
        coarse |= st > 1;
        seen += s->n ? s->n : 1;
        if (s->used >= 0 && s->used < umin) umin = s->used;
        acc_add(&a, s);
    }
    if (!prev) return 0;
    if (seen > (double)all) seen = (double)all;

    char from[32], until[32], made[32], c1[40], c2[40], c3[40], g1[24], l1[24], what[40];
    int k = 0;
    event_t *ev;
    int ne = events_read(&ev, 0, p->from, system), alerts = 0, kinds[5] = { 0 };
    static const char *const kind[5] = { "signal", "lock", "fix", "disconnected", "alert" };
    static const char *const kind_name[5] = { "GPS signal lost", "PLL unlocked", "GPS fix lost", "device disconnected", "limits and others" };
    for (int i = 0; i < ne; i++)
        if (ev[i].utc < to && event_is_alert(&ev[i])) {
            alerts++;
            for (int j = 0; j < 5; j++) if (!strcmp(ev[i].kind, kind[j])) kinds[j]++;
        }
    free(ev);
    local_text(from, sizeof from, p->from);
    local_text(until, sizeof until, p->to);
    local_text(made, sizeof made, now);
    pct_text(g1, sizeof g1, gps.lost_s, seen);
    pct_text(l1, sizeof l1, pll.lost_s, seen);
    snprintf(what, sizeof what, "%s %s", p->kind == PERIOD_WEEK ? "week" : "month", p->name);
#define R(...) do { if (k < (int)n) k += snprintf(text + k, n - (size_t)k, __VA_ARGS__); } while (0)
    R("LBE-Mini GPSDO Control %s: report for the %s%s\n\n", MINIGPS_VERSION, what, now < p->to ? ", so far" : "");
    R("From            %s local time\nTo              %s\nMade            %s\n", from, until, made);
    if (*period_dev) R("Device          %s\n", period_dev);
    dur_text(c1, sizeof c1, (long long)seen);
    dur_text(c2, sizeof c2, all);
    R("Time covered    %s of %s (%.1f %%)\n", c1, c2, 100 * seen / (double)all);
    if (seen < 0.99 * (double)all) R("                The program saw only a part of this time; the figures below are for that part.\n");
    for (int i = 0; i < 2; i++) {
        const loss_t *l = i ? &pll : &gps;
        R("\n%s\n  available     %s of the time covered\n  losses        %u\n", i ? "PLL lock" : "GPS signal", i ? l1 : g1, l->events);
        dur_text(c1, sizeof c1, l->lost_s);
        dur_text(c3, sizeof c3, l->longest);
        R("  time lost     %s\n", l->lost_s ? c1 : "none");
        if (l->longest) R("  longest loss  %s%s\n", l->part ? "at most " : "", c3);
    }
    dur_text(c1, sizeof c1, a.hold);
    R("\nHoldover        %s\n", a.hold ? c1 : "none");
    if (a.wu > 0) R("Satellites      %.1f used on average, %.0f at least%s\n", a.used / a.wu, umin, coarse ? " (by averages)" : "");
    if (a.ws > 0) R("                %.1f received on average\n", a.seen / a.ws);
    if (a.wa > 0) R("Signal          %.1f dBHz on average, satellites in use\n", a.avg / a.wa);
    if (a.wb > 0) R("                %.1f dBHz on average, strongest satellite\n", a.best / a.wb);
    if (alerts) {
        R("\nAlerts in the event log: %d\n", alerts);
        for (int j = 0; j < 5; j++) if (kinds[j]) R("  %-21s %d\n", kind_name[j], kinds[j]);
        if (period_shared) R("  (of all devices that the service had in this time)\n");
    } else R("\nAlerts in the event log: %s\n", ne < 0 ? "not known, it cannot be read" : "none");
    R("\nOnly a loss after there was signal or lock is counted; the time lost also holds the start, until the first one.\n");
#undef R
    dur_text(c1, sizeof c1, gps.longest);
    snprintf(brief, bn, "%s: GPS signal %s, %u loss%s%s%s; PLL lock %s, %u loss%s; %.0f %% of the time covered", what, g1, gps.events,
             gps.events == 1 ? "" : "es", gps.longest ? ", longest " : "", gps.longest ? c1 : "", l1, pll.events, pll.events == 1 ? "" : "es",
             floor(100 * seen / (double)all));
    return 1;
}

#define REPORT_TEXT 4096

/* Where the report of that time is kept; make: with the folder. 1 = path. */
static int period_path(const period_t *p, int system, int make, char *path, size_t n)
{
    char dir[1100], sub[1160], name[160];
    if (!data_dir(dir, sizeof dir, system)) return 0;
    hist_path(sub, sizeof sub, dir, "reports");
    snprintf(name, sizeof name, "report-%s%s%s.txt", p->name, *period_tag ? "-" : "", period_tag);
    hist_path(path, n, sub, name);
    return !make || !plat_make_dirs(sub);
}

/* The three steps of period_run(): is a report missing, making it (this needs the rings), writing it. */
static int period_due(period_state_t *st, int kind, int system, period_t *p, long long *at, char *path, size_t n)
{
    long long now = unix_now();
    ULONGLONG tick = plat_tick64_ms();
    *path = 0;
    if (kind == PERIOD_OFF || tick < st->next) return 0;
    st->next = tick + (sim_number("GPSDO_SIM_PERIOD") ? 500 : 10000);
    *at = now;
    period_at(p, kind, now - (sim_number("GPSDO_SIM_PERIOD") ? 1 : 10));       /* a little later: its last samples are there */
    period_before(p);
    if (!strcmp(st->done, p->name)) return 0;
    FILE *f = period_path(p, system, 0, path, n) ? plat_fopen(path, "rb") : NULL;
    if (!f) return 1;
    fclose(f);                                         /* made before a restart */
    snprintf(st->done, sizeof st->done, "%s", p->name);
    return 0;
}

/* made: period_report() has made text. Returns what period_run() does. */
static int period_store(period_state_t *st, const period_t *p, int system, int made, const char *text, char *path, size_t n)
{
    char tmp[1300];
    int ok = !made;                                    /* nothing seen of it: done as well */
    FILE *f;
    if (made && period_path(p, system, 1, path, n)) {
        snprintf(tmp, sizeof tmp, "%s.tmp", path);
        if ((f = plat_fopen(tmp, "wb"))) {
            ok = fputs(text, f) >= 0;
            ok = !plat_file_sync(f) && ok;
            ok = !fclose(f) && ok;
            ok = ok && !plat_file_replace(tmp, path);
            if (!ok) { unsigned long e = plat_last_error(); plat_file_remove(tmp); plat_set_last_error(e); }
        }
    }
    if (ok) { snprintf(st->done, sizeof st->done, "%s", p->name); st->said = 0; return made; }
    st->next = plat_tick64_ms() + 300000;
    return st->said++ ? 0 : -1;
}

int period_run(period_state_t *st, int kind, const void *rings, int system, char *path, size_t n, char *brief, size_t bn)
{
    period_t p;
    long long now;
    char text[REPORT_TEXT];
    if (!period_due(st, kind, system, &p, &now, path, n)) return 0;
    return period_store(st, &p, system, period_report(rings, &p, now, system, text, sizeof text, brief, bn), text, path, n);
}

/* ------------------------------------------------------------------ */
/* The service's parts                                                  */
/* ------------------------------------------------------------------ */

typedef struct {
    int on, format, heartbeat, report, report_send, system;
    alert_cfg_t cfg;
    actions_t act;
} alert_opts_t;

static alert_opts_t svc_al;                  /* the owner sets it, also while the parts run: they take a copy, svc_al_get() */
static plat_rwlock_t svc_al_lock = PLAT_RWLOCK_INIT;
static long svc_al_gen;                      /* counts the changes */
static void svc_hook(int code, const char *err);     /* these two: lbe-mini-gpsdo-control-webset.c, how a webhook went; a report is there */
static void svc_report(const char *name);
static void svc_hist_read(int on);           /* these four: lbe-mini-gpsdo-control-service.c */
static int  svc_hist_there(void);
static int  report_folder(char *dir, size_t n, const char *serial, int system, int named);
static int  svc_gone(void);
static int  yes_or_no(const char *v);

static volatile long svc_alerted;            /* an alert came: cmd_alerts() notes the time */

static void svc_al_get(alert_opts_t *o)
{
    plat_rwlock_read(&svc_al_lock);
    *o = svc_al;
    plat_rwlock_read_done(&svc_al_lock);
}

/* An alert, a recovery or a message of the service. Any of its own parts may call this. */
static void svc_say(int raised, const char *line)
{
    alert_opts_t o;
    svc_al_get(&o);
    alert_print(raised, line);
    alert_act(&o.act, raised, line, svc_hook);
}

static void svc_alert(int raised, const char *line)
{
    event_alert(raised, line);
    if (raised) plat_atomic_xchg(&svc_alerted, 1);
    alert_opts_t o;
    svc_al_get(&o);
    if (o.on) svc_say(raised, line);
}

/* ---- The computer's power ----
   Every minute the service writes the time and the name of this start of the computer into alive.txt, and removes the file when it
   stops in order. A file that is there at the start is from a run that was cut off: by the power, when the computer has started
   again since. A Pi has no clock of its own while it is off, so nothing is said before the GPS time is known. */
typedef struct { char path[1200], id[48]; long long last, seen; int cut, same, low; ULONGLONG t0, saved, asked, low_t, low_seen; } power_t;

/* plat_boot(), or with the simulator GPSDO_SIM_BOOT="NAME UPTIME POWER" (POWER: what plat_boot_by_power() says). */
static int power_boot(char *id, size_t n, double *up, int *by)
{
    const char *e = g_sim ? getenv("GPSDO_SIM_BOOT") : NULL;
    char t[48];
    if (e && sscanf(e, "%47s %lf %d", t, up, by) == 3) { snprintf(id, n, "%s", t); return 1; }
    *by = plat_boot_by_power();
    return plat_boot(id, n, up);
}

static void power_begin(power_t *p)
{
    char dir[1100], line[120] = "", id[48] = "";
    double up;
    int by;
    memset(p, 0, sizeof *p);
    p->t0 = plat_tick64_ms();
    if (!data_dir(dir, sizeof dir, svc_al.system) || !power_boot(p->id, sizeof p->id, &up, &by)) { p->id[0] = 0; return; }
    hist_path(p->path, sizeof p->path, dir, "alive.txt");
    FILE *f = plat_fopen(p->path, "r");
    if (!f) return;
    if (!fgets(line, sizeof line, f) || sscanf(line, "%lld %47s", &p->last, id) != 2) p->last = 0;
    fclose(f);
    p->cut = 1;
    p->same = !strcmp(id, p->id);
}

/* "2026-12-27 18:31" */
static void power_when(char *t, size_t n, long long utc)
{
    plat_tm_t d;
    if (plat_100ns_to_tm((utc + 11644473600LL) * 10000000, &d)) snprintf(t, n, "%04d-%02d-%02d %02d:%02d", d.year, d.mon, d.day, d.hour, d.min);
    else snprintf(t, n, "?");
}

static void power_tell(power_t *p, long long utc)
{
    char line[320], text[200], from[32], to[32], id[48];
    double up = 0;
    int by = -1;
    power_boot(id, sizeof id, &up, &by);
    long long back = utc - (long long)up;
    const char *what = by == 1 ? "power was off" : "computer went off without a shutdown";
    power_when(from, sizeof from, p->last);
    power_when(to, sizeof to, back);
    if (p->same) snprintf(text, sizeof text, "service was cut off at about %s UTC", from);
    else if (!p->last || back < p->last) snprintf(text, sizeof text, "%s until about %s UTC", what, to);
    else snprintf(text, sizeof text, "%s from about %s to %s UTC", what, from, strncmp(from, to, 10) ? to : to + 11);
    alert_text(line, sizeof line, "ALERT", text);
    svc_alert(1, line);
    web_alert(1, line);                            /* no monitor finds this one for the page */
    p->cut = 0;
}

static void power_look(power_t *p, const gpsstate_t *g)
{
    char line[320], text[200];
    ULONGLONG now = plat_tick64_ms();
    if (now - p->asked < 1000) return;
    p->asked = now;

    long long from = sim_number("GPSDO_SIM_SUPPLY_LOW");       /* low for 3 s, from this second on */
    int low = from ? now - p->t0 >= (ULONGLONG)from * 1000 && now - p->t0 < (ULONGLONG)(from + 3) * 1000 : plat_supply_low();
    if (low == 1) {
        p->low_seen = now;
        if (!p->low) {
            p->low = 1;
            p->low_t = now;
            alert_text(line, sizeof line, "ALERT", "supply voltage too low");
            svc_alert(1, line);
            web_alert(1, line);                            /* no monitor finds this one for the page */
        }
    } else if (!low && p->low && now - p->low_seen >= (from ? 2000 : 60000)) {      /* it comes and goes: one event for all of it */
        p->low = 0;
        snprintf(text, sizeof text, "supply voltage normal again after %llu s", (unsigned long long)(p->low_seen - p->low_t) / 1000 + 1);
        alert_text(line, sizeof line, "RECOVERED", text);
        svc_alert(0, line);
        web_alert(0, line);                            /* no monitor finds this one for the page */
    }

    plat_tm_t d = { (uint16_t)g->year, (uint16_t)g->mon, (uint16_t)g->day, (uint16_t)g->hh, (uint16_t)g->mm, (uint16_t)(g->ss > 59 ? 59 : g->ss), 0 };
    int64_t t;
    if (!p->id[0] || !g->have_pvt || (g->valid & 3) != 3 || plat_tick_ms() - g->pvt_tick > LOG_STALE_MS || !plat_tm_to_100ns(&d, &t)) return;
    long long utc = t / 10000000 - 11644473600LL;
    /* the event gets the computer's time: wait until that is right as well, but not for ever */
    if (p->cut && (llabs(unix_now() - utc) < 60 || now - p->t0 > 600000)) power_tell(p, utc);
    if (!p->cut && (!p->saved || now - p->saved >= 60000)) {
        p->saved = now;
        snprintf(text, sizeof text, "%lld %s\n", utc, p->id);
        plat_write_private(p->path, text);             /* fails with the event log, which says so */
    }
}

/* The part "alerts". It always runs, for the event log; actions and output only when they are asked for. */
static int cmd_alerts(dev_t_ *d)
{
    static ubx_t u;
    static gpsstate_t g;
    alert_opts_t now, *o = &now;
    long gen = __atomic_load_n(&svc_al_gen, __ATOMIC_ACQUIRE);
    svc_al_get(o);
    monitor_t mon = { 0 };
    holdover_t ho = { 0 };
    startup_t su = { 0 };
    heartbeat_t hb = { 0 };
    static power_t power;
    char line[320];
    int flags = 0, losses = 0, reports = 0, rc = 0, sats = o->on && (o->cfg.min_sats || o->cfg.min_cno);
    ULONGLONG t0 = plat_tick64_ms(), alert_at = 0;
    DWORD checked = plat_tick_ms();
    alert_cfg_t cfg = o->cfg;
    if (!o->on) memset(&cfg, 0, sizeof cfg), cfg.hold_s = ALERT_HOLD_S;
    memset(&u, 0, sizeof u);
    memset(&g, 0, sizeof g);
    plat_atomic_xchg(&svc_alerted, 0);
    ubx_enable(d, 0x07, 1);
    if (sats) { ubx_enable(d, 0x35, 1); ubx_enable(d, 0x30, 1); }
    if (o->on) {
        alert_limits_print(&cfg);
        alert_text(line, sizeof line, "STARTED", "alerts are on, the service watches the device");
        svc_say(0, line);
    } else if ((o->act.event_log || o->act.command[0] || o->act.webhook[0]) && !o->heartbeat && !o->report_send)
        io_printf("Alerts are off, so their actions are not used. Switch them on with --alerts or alerts=yes.\n");
    heartbeat_due(&hb, o->heartbeat);
    power_begin(&power);
    while (running(0)) {
        if (__atomic_load_n(&svc_al_gen, __ATOMIC_ACQUIRE) != gen) {            /* changed in the web app: what is lost now stays known */
            int was = o->on;
            alert_cfg_t before = cfg;
            gen = __atomic_load_n(&svc_al_gen, __ATOMIC_ACQUIRE);
            svc_al_get(o);
            cfg = o->cfg;
            if (!o->on) memset(&cfg, 0, sizeof cfg), cfg.hold_s = ALERT_HOLD_S;
            int want = o->on && (o->cfg.min_sats || o->cfg.min_cno);
            if (want != sats) { sats = want; ubx_enable(d, 0x35, sats); ubx_enable(d, 0x30, sats); }
            if (o->on && memcmp(&cfg, &before, sizeof cfg)) alert_limits_print(&cfg);
            if (o->on && !was) {
                alert_text(line, sizeof line, "STARTED", "alerts are on, the service watches the device");
                svc_say(0, line);
            } else if (!o->on && was) io_printf("Alerts are off.\n");
        }
        power_look(&power, &g);
        int r = input_read(d, 100);
        if (r < 0) { rc = 1; break; }
        if (r == 1) {
            const char *hint;
            reports++;
            losses = d->inbuf[1];
            flags = d->inbuf[2];
            holdover_update(&ho, flags, plat_tick_ms());
            startup_update(&su, flags, plat_tick_ms(), &hint);
            if (hint && o->on) { io_printf("%s\n", hint); io_flush(); }
            if (flags & 0x80) for (int i = 3; i < d->in_len; i++) ubx_feed(&u, d->inbuf[i], &g);
        }
        if (reports && plat_tick_ms() - checked >= 250) {
            checked = plat_tick_ms();
            monitor_check(&mon, flags, &g, &cfg, svc_alert);
        }
        if (plat_atomic_xchg(&svc_alerted, 0)) alert_at = plat_tick64_ms();
        if (heartbeat_due(&hb, o->heartbeat)) {
            status_t st = { 0 };
            st.have_plan = !read_config(d, &st.plan, &st.enabled, &st.drive);
            status_fill(&st, d, reports, flags, losses, holdover_update(&ho, flags, plat_tick_ms()), &g, &mon);
            ULONGLONG now = plat_tick64_ms();
            heartbeat_text(line, sizeof line, &st, alert_at ? (long long)(now - alert_at) / 1000 : -1, (long long)(now - t0) / 1000);
            svc_say(0, line);
        }
    }
    if (rc || svc_gone()) {                            /* the owner may have stopped this part before it saw that itself */
        rc = 1;
        alert_text(line, sizeof line, "ALERT", "device disconnected");
        svc_alert(1, line);
    }
    if (power.id[0] && !power.cut) plat_file_remove(power.path);
    ubx_enable(d, 0x07, 0);
    if (sats) { ubx_enable(d, 0x35, 0); ubx_enable(d, 0x30, 0); }
    webhook_wait(9000);                                /* let the last message get out, within the time a service has to end */
    return rc;
}

/* The part "reports": looks now and then whether a week or month has ended without a report. */
static int cmd_reports(dev_t_ *d)
{
    static char path[1300], brief[256], text[REPORT_TEXT];
    period_state_t st = { 0 };
    period_t p;
    long long now;
    char line[320];
    int rc = 0, nothing = 0;
    alert_opts_t o;
    svc_report("");
    svc_al_get(&o);                                    /* another kind of report starts this part anew */
    io_printf("A report is written when a %s has ended.\n", o.report == PERIOD_WEEK ? "week" : "month");
    while (running(0)) {
        if (input_read(d, 200) < 0) { rc = 1; break; }
        if (!svc_hist_there()) continue;               /* the saved history is not read yet */
        int due = period_due(&st, o.report, o.system, &p, &now, path, sizeof path);
        if (!due && st.done[0] && !nothing) svc_report(st.done);
        if (!due) continue;
        svc_hist_read(1);                              /* not while the file is written: a slow card would hold the history up */
        int made = period_report(g_ring, &p, now, o.system, text, sizeof text, brief, sizeof brief);
        svc_hist_read(0);
        int r = period_store(&st, &p, o.system, made, text, path, sizeof path);
        unsigned long err = plat_last_error();
        nothing = !made;                               /* there is no file of that time then */
        if (r < 0) io_eprintf("Cannot write the report %s (error %lu). It is tried again.\n", path, err);
        if (r <= 0) continue;
        io_printf("Report written: %s\n", path);
        svc_report(st.done);
        svc_al_get(&o);
        if (o.report_send) {
            alert_text(line, sizeof line, "REPORT", brief);
            webhook_send_as(o.act.format, o.act.webhook, 0, line, svc_hook);
        }
    }
    webhook_wait(9000);
    return rc;
}

/* ------------------------------------------------------------------ */
/* Command line                                                         */
/* ------------------------------------------------------------------ */

typedef struct { int count, period, previous; long long since; } events_args_t;

/* The options of this file. v: the value, for those that take one. Returns what is wrong with it, or NULL. */
static const char *events_option(const char *a, const char *v, alert_opts_t *al, events_args_t *ev)
{
    if (!strcmp(a, "--alerts")) al->on = 1;
    else if (!strcmp(a, "--report-send")) al->report_send = 1;
    else if (!strcmp(a, "--previous")) ev->previous = 1;
    else if (!strcmp(a, "--webhook-format")) { if ((al->format = webhook_format(v)) < 0) return "--webhook-format takes auto, json or ntfy"; }
    else if (!strcmp(a, "--min-sats")) { if (int_arg(v, 0, ALERT_SATS_MAX, &al->cfg.min_sats)) return "--min-sats takes a whole number of satellites from 0 to 50, 0 = off"; }
    else if (!strcmp(a, "--min-signal")) { if (int_arg(v, 0, ALERT_CNO_MAX, &al->cfg.min_cno)) return "--min-signal takes a whole number of dBHz from 0 to 60, 0 = off"; }
    else if (!strcmp(a, "--max-holdover")) { if (int_arg(v, 0, ALERT_HOLDOVER_MAX, &al->cfg.max_holdover_min)) return "--max-holdover takes a whole number of minutes from 0 to 10080, 0 = off"; }
    else if (!strcmp(a, "--heartbeat")) {
        if (!strcasecmp(v, "off")) al->heartbeat = 0;
        else if (int_arg(v, 1, HEARTBEAT_MAX, &al->heartbeat)) return "--heartbeat takes a whole number of hours from 1 to 168, or off";
    }
    else if (!strcmp(a, "--report")) { if ((al->report = period_kind(v)) < 0) return "--report takes week, month or off"; }
    else if (!strcmp(a, "--period")) { if ((ev->period = period_kind(v)) <= 0) return "--period takes week or month"; }
    else if (!strcmp(a, "-n")) { if (int_arg(v, 1, 1000000, &ev->count)) return "-n takes a whole number from 1 to 1000000"; }
    else if (!strcmp(a, "--since")) {
        char t[40];
        snprintf(t, sizeof t, "%.12sT00:00:00", v);
        ev->since = strlen(v) == 10 && v[4] == '-' && v[7] == '-' ? parse_utc(t) : -1;
        if (ev->since < 0) return "--since takes a date (UTC) as YYYY-MM-DD, e.g. 2026-12-01";
    }
    return NULL;
}

static int cmd_events(const events_args_t *a, const char *outfile, int yes, int system)
{
    event_t *e;
    char dir[1100] = "";
    int n = events_read(&e, a->count ? a->count : a->since || outfile ? 0 : 20, a->since, system), rc = 0;
    data_dir(dir, sizeof dir, system);
    if (n == -2) { io_eprintf("The event log in %s cannot be read. May this user read there?\n", dir); return 1; }
    if (n < 0) { io_eprintf("Not enough memory for the event log.\n"); return 1; }
    if (outfile) {
        if (!n) { io_printf("No events to write.\n"); rc = 1; }
        else if (!save_ok(outfile, yes)) rc = 1;
        else if (events_export(outfile, e, n)) { io_eprintf("Cannot write %s.\n", outfile); rc = 1; }
        else io_printf("%d event%s written to %s.\n", n, n == 1 ? "" : "s", outfile);
    } else if (!n) io_printf("No events%s in %s.\n", a->since ? " since then" : "", dir);
    for (int i = 0; !outfile && i < n && !out_closed(); i++) {
        plat_tm_t t = { 0 };
        plat_100ns_to_tm((e[i].utc + 11644473600LL) * 10000000, &t);
        io_printf("%04d-%02d-%02d %02d:%02d:%02d UTC  %-8s %-12s  %s\n", t.year, t.mon, t.day, t.hour, t.min, t.sec, e[i].source, e[i].kind, e[i].text);
    }
    free(e);
    return rc;
}

static int cmd_period_report(const events_args_t *a, const char *file, const char *dir, int system, const char *serial)
{
    static char note[2600];
    char usual[1100], text[REPORT_TEXT], brief[256];
    period_t p;
    if (!a->period || file) {
        io_eprintf("report takes a log file, or --period week|month with --previous, --history DIR and --system; not both.\n");
        return 2;
    }
    if (ses_web()) {                                   /* the history of the service, which is in memory */
        long long at = sim_number("GPSDO_SIM_NOW");
        if (!svc_hist_there()) { io_eprintf("The service keeps no history, or it has not read it yet.\n"); return 1; }
        if (!at) at = unix_now();
        period_at(&p, a->period, at);
        if (a->previous) period_before(&p);
        svc_hist_read(1);
        int ok = period_report(g_ring, &p, at, svc_al.system, text, sizeof text, brief, sizeof brief);
        svc_hist_read(0);
        if (ok) io_printf("%s", text);
        else io_eprintf("The history has nothing of the %s %s.\n", p.kind == PERIOD_WEEK ? "week" : "month", p.name);
        return !ok;
    }
    if (dir && yes_or_no(dir) == 0) { io_eprintf("report reads the history from a folder: --history DIR.\n"); return 2; }
    if (!dir || yes_or_no(dir) > 0) {
        if (!data_dir(usual, sizeof usual, system)) { io_eprintf("There is no usual folder for the history here. Name it with --history DIR.\n"); return 1; }
        dir = usual;
    }
    if (!hist_alloc()) { io_eprintf("Not enough memory for the history.\n"); return 1; }
    int named = dir != usual;
    if (named) { snprintf(usual, sizeof usual, "%s", dir); dir = usual; }
    if (!report_folder(usual, sizeof usual, serial, system, named)) {
        io_eprintf("It is not known which device the history in %s belongs to: history-device.txt cannot be read.\n", dir);
        return 1;
    }
    note[0] = 0;
    hist_reset();
    hist_read(dir, 0, note, sizeof note);
    if (note[0]) io_eprintf("%s", note);
    if (!g_ring[0].n && !g_ring[3].n) {
        io_eprintf("There is no history in %s. A service with --history or the app keeps one; name its folder with --history DIR.\n", dir);
        return 1;
    }
    long long now = sim_number("GPSDO_SIM_NOW");
    if (!now) now = unix_now();
    period_at(&p, a->period, now);
    if (a->previous) period_before(&p);
    int made = period_report(g_ring, &p, now, system, text, sizeof text, brief, sizeof brief);
    if (made) io_printf("%s", text);
    else io_eprintf("The history has nothing of the %s %s.\n", p.kind == PERIOD_WEEK ? "week" : "month", p.name);
    hist_reset();
    return !made;
}
