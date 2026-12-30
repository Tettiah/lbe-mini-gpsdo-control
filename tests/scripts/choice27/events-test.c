/*
 * events-test.c - lbe-mini-gpsdo-control-events.c by itself: messages, weeks and months in several time zones, the
 * report's figures against a count second by second, the event log with damage and with several writers.
 * Includes the core, so that it reaches its static functions. Simulator only: it opens no device and sends nothing.
 *   events-test FOLDER            all tests; writes only below FOLDER
 *   events-test FOLDER append N   adds N events from each of 4 threads (area-c.py starts several of these at once)
 */
#include "../../../core/lbe-mini-gpsdo-control-core.c"
#include <time.h>
#include <unistd.h>

static int g_bad, g_checks;
static void check(int ok, const char *what, ...)
{
    va_list ap;
    g_checks++;
    if (ok) return;
    g_bad++;
    printf("FAIL  ");
    va_start(ap, what);
    vprintf(what, ap);
    va_end(ap);
    printf("\n");
}

static int g_per_thread;
PLAT_THREAD_FN(append_thread)
{
    for (int i = 0; i < g_per_thread; i++) event_add("setting", "thread %d, event %d, \"quoted\"", (int)(intptr_t)arg, i);
    return 0;
}

static void sentence(const char *head, const char *what, const char *want)
{
    char line[256], s[400];
    alert_text(line, sizeof line, head, what);
    alert_sentence(s, sizeof s, line);
    check(!strcmp(s, want), "sentence for '%s': %s", what, s);
}

static void messages(void)
{
    sentence("ALERT", "GPS signal lost, holdover", "GPS signal lost. The device runs on without GPS (holdover).");
    sentence("ALERT", "PLL UNLOCKED", "The PLL has lost its lock. The output frequency is not reliable now.");
    sentence("ALERT", "GPS fix lost", "GPS fix lost. The receiver has too few usable satellites.");
    sentence("RECOVERED", "GPS signal back after 35 s of holdover", "The GPS signal is back, after 35 s without it.");
    sentence("RECOVERED", "PLL locked after 600 s", "The PLL is locked again, after 10 min.");
    sentence("RECOVERED", "GPS fix back after 7 s", "The GPS fix is back, after 7 s.");
    sentence("ALERT", "only 1 satellites used, limit 5", "Only 1 satellite is in use, fewer than the limit of 5. Is the antenna covered?");
    sentence("ALERT", "weak signal, 27.5 dBHz on average, limit 30", "The satellite signals are weak: 27.5 dBHz on average, below the limit of 30. Check the antenna and its cable.");
    sentence("ALERT", "in holdover for more than 60 min", "No GPS for more than 60 minutes: the device still runs on its own, and its frequency drifts.");
    sentence("RECOVERED", "enough satellites again after 90 s", "There are enough satellites again, after 90 s.");
    sentence("RECOVERED", "holdover ended after 7200 s", "The device follows GPS again, after 2.0 h without it.");
    sentence("ALERT", "device disconnected", "The device was unplugged, or it does not answer any more.");
    sentence("TEST", "test message from LBE-Mini GPSDO Control", "Test message from LBE-Mini GPSDO Control.");
    sentence("ALERT", "output switched off after a long loss of lock", "Output switched off after a long loss of lock.");
    char s[400];
    alert_sentence(s, sizeof s, "");
    check(!s[0], "empty line: '%s'", s);
    alert_sentence(s, 6, "00:00:00 UTC  ALERT      GPS fix lost");
    check(strlen(s) == 5, "short buffer");

    static const struct { const char *url; int ntfy; } u[] = {
        { "https://ntfy.sh/topic", 1 }, { "http://NTFY.example.org:8080/t", 1 }, { "https://user:p@ntfy.home/t", 1 }, { "https://ntfy.sh?x", 1 },
        { "https://hooks.slack.com/ntfy.sh", 0 }, { "https://example.org/?u=@ntfy.sh/", 0 }, { "http://127.0.0.1/t", 0 }, { "https://myntfy.sh/t", 0 }, { "ntfy.sh/t", 0 } };
    for (size_t i = 0; i < sizeof u / sizeof u[0]; i++) check(webhook_uses_ntfy(HOOK_AUTO, u[i].url) == u[i].ntfy, "auto for %s", u[i].url);
    check(webhook_uses_ntfy(HOOK_NTFY, "http://127.0.0.1/t") && !webhook_uses_ntfy(HOOK_JSON, "https://ntfy.sh/t"), "json and ntfy by name");
    const char *bad[] = { "Title: a\r\nX: b", NULL };
    char err[128] = "";
    if (!strstr(MINIGPS_PLATFORM, "none")) {           /* port 9 of this computer: refused before anything is sent */
        int rc = plat_http_post("http://127.0.0.1:9/", "text/plain", bad, "x", "test", err, sizeof err);
        check(rc == -1 && (strstr(err, "control character") || strstr(err, "LBE_NO_CURL")), "a line break in a header: %d %s", rc, err);
    }
    static const struct { freq_t hz; const char *t; } h[] = { { { 10000000, 1 }, "10 MHz" }, { { 28800000, 1 }, "28.8 MHz" }, { { 1000, 1 }, "1 kHz" }, { { 400, 1 }, "400 Hz" },
        { { 32768, 1 }, "32.768 kHz" }, { { 100, 1 }, "100 Hz" }, { { 2001, 2 }, "1.0005 kHz" }, { { 16001, 16 }, "1000.0625 Hz" }, { { 8001, 16 }, "500.0625 Hz" } };
    for (size_t i = 0; i < sizeof h / sizeof h[0]; i++) { hz_text(s, sizeof s, h[i].hz); check(!strcmp(s, h[i].t), "hz_text: %s", s); }
}

/* ---- monitor_check() with made-up receiver data; the time runs for real, so the waits are short ---- */

static char g_said[2000];
static void said(int raised, const char *line) { (void)raised; strncat(g_said, line, sizeof g_said - strlen(g_said) - 2); strcat(g_said, "|"); }
static void watch_for(monitor_t *m, int flags, int used, int cno, const alert_cfg_t *c, int ms)
{
    gpsstate_t g = { 0 };
    g_said[0] = 0;
    for (DWORD t0 = plat_tick_ms(); plat_tick_ms() - t0 < (DWORD)ms; plat_sleep_ms(50)) {
        g.have_pvt = 1; g.fix = flags & 1 ? 0 : 3; g.pvt_tick = g.sat_tick = plat_tick_ms();
        g.nsat = 10; g.sats_used = used;
        for (int i = 0; i < 10; i++) { g.sat_cno[i] = cno; g.sat_used_flag[i] = i < used; }
        monitor_check(m, flags, &g, c, said);
    }
}
static void kinds(void)
{
    alert_cfg_t c = { 0, 5, 30, 1 };
    monitor_t m = { 0 };
    putenv("GPSDO_SIM_HURRY=60");                      /* a minute and the 30 s of quiet: 1 s and 0.5 s */
    watch_for(&m, 0, 3, 40, &c, 200); check(strstr(g_said, "only 3 satellites used, limit 5") && !strstr(g_said, "weak"), "few from the start: %s", g_said);
    watch_for(&m, 0, 8, 40, &c, 200); check(strstr(g_said, "enough satellites again after 0 s") != NULL, "enough again: %s", g_said);
    watch_for(&m, 0, 8, 25, &c, 200); check(strstr(g_said, "weak signal, 25.0 dBHz on average, limit 30") != NULL, "weak: %s", g_said);
    watch_for(&m, 0, 8, 40, &c, 200); check(strstr(g_said, "signal strong enough again") != NULL, "strong again: %s", g_said);
    watch_for(&m, 1, 0, 0, &c, 600);  check(strstr(g_said, "GPS signal lost") && strstr(g_said, "GPS fix lost") && !strstr(g_said, "satellites") && !strstr(g_said, "weak") && !strstr(g_said, "in holdover"), "lost, no more than that: %s", g_said);
    watch_for(&m, 1, 0, 0, &c, 800);  check(strstr(g_said, "in holdover for more than 1 min") != NULL, "long holdover: %s", g_said);
    watch_for(&m, 1, 0, 0, &c, 1200); check(!g_said[0], "said once: %s", g_said);
    watch_for(&m, 0, 3, 25, &c, 300); check(strstr(g_said, "GPS signal back") && strstr(g_said, "holdover ended after 3 s") && !strstr(g_said, "satellites"), "back, few satellites are no news yet: %s", g_said);
    watch_for(&m, 0, 3, 25, &c, 500); check(strstr(g_said, "only 3") && strstr(g_said, "weak"), "but they are later: %s", g_said);
    memset(&c, 0, sizeof c);
    watch_for(&m, 0, 3, 25, &c, 200); check(!g_said[0] && !m.a[AL_SATS].active, "switched off: %s", g_said);
    /* at the start satellites may come before the first word on the fix: nothing to report yet, also without a hold time */
    alert_cfg_t few = { 0, 5, 30, 0 };
    monitor_t start = { 0 };
    gpsstate_t g = { 0 };
    g_said[0] = 0;
    g.nsat = 4; g.sat_tick = plat_tick_ms();
    monitor_check(&start, 1, &g, &few, said);
    check(!g_said[0], "before the first fix: %s", g_said);
    putenv("GPSDO_SIM_HURRY=");
}

/* ---- Weeks and months ---- */

static void zone(const char *tz, const char *what)
{
#ifdef _WIN32
    (void)tz; (void)what;                              /* Windows has no such setting: the computer's own zone is tested */
#else
    static char e[80];
    snprintf(e, sizeof e, "TZ=%s", tz);
    putenv(e);
    tzset();
    (void)what;
#endif
    /* every hour of two years: the period holds it, ends where the next begins, and begins at the start of a local day */
    for (int kind = PERIOD_WEEK; kind <= PERIOD_MONTH; kind++) {
        period_t last = { 0 }, p, q;
        int n = 0;
        for (long long t = 1767222000 - 90 * 86400LL; t < 1767222000 + 640 * 86400LL; t += 3600) {
            if (last.to > t && t >= last.from) { if (t % (86400 * 5)) continue; }
            period_at(&p, kind, t);
            if (last.name[0] && !strcmp(p.name, last.name)) { check(p.from == last.from && p.to == last.to, "%s: %s differs", tz, p.name); continue; }
            check(p.from <= t && t < p.to, "%s: %s does not hold its time", tz, p.name);
            if (last.name[0]) check(p.from == last.to, "%s: %s begins %lld s after the one before", tz, p.name, p.from - last.to);
            q = p; period_before(&q);
            if (last.name[0]) check(!strcmp(q.name, last.name), "%s: before %s is %s", tz, p.name, q.name);
            plat_tm_t a, b;
            long long day = local_day(p.from, &a);
            check(local_day(p.from - 1, &b) < day && (kind == PERIOD_MONTH ? a.day == 1 : (day + 3) % 7 == 0), "%s: %s begins on the wrong day", tz, p.name);
            long long h = (p.to - p.from) / 3600;
            check(kind == PERIOD_WEEK ? h >= 167 && h <= 169 : h >= 28 * 24 && h <= 31 * 24 + 1, "%s: %s has %lld h", tz, p.name, h);
            last = p;
            n++;
        }
        check(n > (kind == PERIOD_WEEK ? 100 : 23), "%s: only %d periods", tz, n);
    }
}

static void periods(void)
{
    static const char *const tz[] = { "UTC0", "CET-1CEST,M3.5.0,M10.5.0/3", "IST-5:30", "CST5CDT,M3.2.0/0,M11.1.0/1", "XXX-14", "YYY12",
                                      "EST5EDT,M3.2.0,M11.1.0", "AEST-10AEDT,M10.1.0,M4.1.0/3", "ZZZ4QQQ,M10.3.0/0,M2.3.0/0" };
#ifdef _WIN32
    zone(tz[0], "this computer");
#else
    for (size_t i = 0; i < sizeof tz / sizeof tz[0]; i++) zone(tz[i], tz[i]);
    putenv((char *)"TZ=CET-1CEST,M3.5.0,M10.5.0/3");
    tzset();
    static const struct { int kind; long long utc; const char *name; int hours; } w[] = {
        { PERIOD_WEEK, 1774742400, "2026-w13", 167 },  /* 2026-03-29, summer time begins */
        { PERIOD_WEEK, 1792882800, "2026-w43", 169 },  /* 2026-10-25, it ends */
        { PERIOD_WEEK, 1798758000, "2026-w53", 168 },  /* 2027-01-01 is still in week 53 of 2026 */
        { PERIOD_WEEK, 1767135600, "2026-w01", 168 },  /* 2025-12-31 is in week 1 of 2026 */
        { PERIOD_MONTH, 1774742400, "2026-03", 743 }, { PERIOD_MONTH, 1798758000, "2027-01", 744 },
        { PERIOD_MONTH, 1798757999, "2026-12", 744 }, { PERIOD_MONTH, 1835391600, "2028-02", 696 } };
    for (size_t i = 0; i < sizeof w / sizeof w[0]; i++) {
        period_t p;
        period_at(&p, w[i].kind, w[i].utc);
        check(!strcmp(p.name, w[i].name) && (p.to - p.from) == w[i].hours * 3600LL, "%lld: %s with %lld h, not %s with %d h", w[i].utc, p.name, (p.to - p.from) / 3600, w[i].name, w[i].hours);
    }
#endif
}

/* ---- The report against a count ---- */

static unsigned g_seed = 7;
static unsigned rnd(unsigned n) { g_seed = g_seed * 1103515245u + 12345u; return (g_seed >> 8) % n; }
static int number_after(const char *text, const char *head, const char *key, char *out, size_t n)
{
    const char *p = strstr(text, head);
    p = p ? strstr(p, key) : NULL;
    if (!p) return 0;
    p += strlen(key);
    p += strspn(p, " ");
    snprintf(out, n, "%.*s", (int)strcspn(p, "\n"), p);
    return 1;
}

/* days of seconds up to end, with losses and gaps; compares the week and month that hold at */
static void figures(const char *name, long long end, int days, int kind, long long at, int off_s, long long now)
{
    period_t p;
    period_at(&p, kind, at);
    hist_reset();
    unsigned lost_left = 0, pll_left = 0, gap = 0, lost_s = 0, pll_s = 0, events = 0, pevents = 0, run = 0, longest = 0, seen = 0;
    int was = 0, pwas = 0;
    for (long long t = end - days * 86400LL; t < end; t++) {
        if (gap) { gap--; continue; }
        if (!rnd(400000)) { gap = 600 + rnd((unsigned)off_s); was = pwas = 0; run = 0; lost_left = pll_left = 0; continue; }
        if (!lost_left && !rnd(60000)) lost_left = 1 + rnd(rnd(4) ? 200 : 9000);
        if (!pll_left && !rnd(90000)) pll_left = 1 + rnd(100);
        int lost = lost_left > 0, pl = pll_left > 0 || lost;
        if (lost_left) lost_left--;
        if (pll_left) pll_left--;
        sample_t s = { 0 };
        s.utc = (unsigned)t; s.n = 1;
        s.gps_lost_s = (unsigned)lost; s.pll_unlocked_s = (unsigned)pl; s.holdover_s = (unsigned)lost;
        s.startup = (unsigned char)((lost ? 4 : 0) | (pl ? 8 : 0));
        s.gps_losses = (unsigned short)lost; s.pll_losses = (unsigned short)pl;
        s.edge = (unsigned char)(EDGE_KNOWN | (lost ? EDGE_GPS_FIRST | EDGE_GPS_LAST : 0) | (pl ? EDGE_PLL_FIRST | EDGE_PLL_LAST : 0));
        s.used = lost ? 0 : 9; s.seen = 12; s.avg = 38; s.best = 45;
        hist_feed(&s);
        if (t >= p.from && t < p.to && t < now) {
            seen++; lost_s += (unsigned)lost; pll_s += (unsigned)pl;
            events += lost && !(was && run); pevents += pl && !pwas;
            run = lost ? run + 1 : 0;
            if (run > longest) longest = run;
            pwas = pl;
        } else { run = 0; pwas = 0; }
        was = lost;
    }
    char text[REPORT_TEXT], brief[256], got[80], want[80], w2[80];
    int made = period_report(g_ring, &p, now, 0, text, sizeof text, brief, sizeof brief);
    check(made == (seen > 0), "%s: made %d of %u s", name, made, seen);
    if (!made) return;
    long long all = (now < p.to ? now : p.to) - p.from;
    check(number_after(text, "Time covered", "(", got, sizeof got) && fabs(atof(got) - 100.0 * seen / (double)all) < 0.3, "%s: covered %s, not %.2f", name, got, 100.0 * seen / (double)all);
    check((strstr(text, "saw only a part") != NULL) == (seen < 0.99 * (double)all) || fabs(100.0 * seen / (double)all - 99) < 0.3, "%s: whole or partly", name);
    /* the hour tier does not cut at a border of the period: a little is allowed where it was needed */
    int hours = p.from < now - 29 * 86400LL;
    number_after(text, "GPS signal\n", "losses", got, sizeof got);
    check(abs(atoi(got) - (int)events) <= hours, "%s: %s losses, counted %u", name, got, events);
    number_after(text, "PLL lock\n", "losses", got, sizeof got);
    check(abs(atoi(got) - (int)pevents) <= hours, "%s: %s unlocks, counted %u", name, got, pevents);
    if (!hours) {
        dur_text(want, sizeof want, lost_s);
        number_after(text, "GPS signal\n", "time lost", got, sizeof got);
        check(!strcmp(got, lost_s ? want : "none"), "%s: lost %s, not %s", name, got, want);
        dur_text(want, sizeof want, pll_s);
        number_after(text, "PLL lock\n", "time lost", got, sizeof got);
        check(!strcmp(got, pll_s ? want : "none"), "%s: unlocked %s, not %s", name, got, want);
        dur_text(want, sizeof want, longest);
        if (longest) {
            number_after(text, "GPS signal\n", "longest loss", got, sizeof got);
            snprintf(w2, sizeof w2, "at most ");
            check(!strcmp(got, want) || !strncmp(got, w2, 8), "%s: longest %s, not %s", name, got, want);
        }
    }
    check(!strstr(text, "latitude") && !strstr(text, "http") && strlen(text) < REPORT_TEXT - 200 && strlen(brief) < 200, "%s: text %d", name, (int)strlen(text));
}

static void reports(void)
{
    hist_alloc();
    long long now = 1798000000 / 300 * 300;            /* 2026-12-23 */
    period_t p;
    period_at(&p, PERIOD_WEEK, now - 7 * 86400);
    figures("last week", now, 20, PERIOD_WEEK, now - 7 * 86400, 5000, now);
    figures("last week, long gaps", now, 20, PERIOD_WEEK, now - 7 * 86400, 200000, now);
    figures("last week, right after its end", p.to + 10, 12, PERIOD_WEEK, p.from, 5000, p.to + 10);
    figures("this week", now, 9, PERIOD_WEEK, now - 1, 5000, now);
    figures("this month", now, 25, PERIOD_MONTH, now - 1, 5000, now);
    figures("last month", now, 60, PERIOD_MONTH, now - 28 * 86400, 5000, now);
    figures("only the last half hour", now, 0, PERIOD_WEEK, now - 1, 5000, now);
    figures("a week before the history", now, 3, PERIOD_WEEK, now - 21 * 86400, 5000, now);
    /* a month of 31 days right after its end needs the hour tier for its first day */
    period_at(&p, PERIOD_MONTH, now);
    figures("31 days", p.to + 10, 45, PERIOD_MONTH, now, 5000, p.to + 10);
    hist_reset();
}

/* ---- The event log ---- */

static void put_file(const char *path, const char *text, size_t n)
{
    FILE *f = fopen(path, "wb");
    if (f) { fwrite(text, 1, n, f); fclose(f); }
}

static void events(const char *dir)
{
    char path[1200], old[1200], junk[4096];
    event_t *e;
    snprintf(path, sizeof path, "%s/events.csv", dir);
    snprintf(old, sizeof old, "%s/events-1.csv", dir);
    remove(path); remove(old);
    check(events_read(&e, 0, 0, 0) == 0 && !e, "no file");
    check(!event_add("start", "plain") && !event_add("alert", "a \"quoted\", text\nwith a line break"), "written");
    int n = events_read(&e, 0, 0, 0);
    check(n == 2 && !strcmp(e[1].text, "a \"quoted\", text with a line break") && !strcmp(e[0].kind, "start") && llabs(e[0].utc - unix_now()) < 5, "read back: %d", n);
    free(e);
    /* a line cut off by a power cut does not swallow the next one */
    FILE *f = fopen(path, "ab"); fputs("2026-12-23T12:00:00Z,service,sig", f); fclose(f);
    event_add("stop", "after the cut");
    n = events_read(&e, 0, 0, 0);
    check(n == 3 && !strcmp(e[2].text, "after the cut"), "after a cut line: %d", n);
    free(e);
    /* noise, long lines, zero bytes: no crash, and the good lines are still found */
    for (int round = 0; round < 300; round++) {
        for (size_t i = 0; i < sizeof junk; i++) junk[i] = (char)(rnd(3) ? "\",\n\r2026-T:Z,"[rnd(13)] : (int)rnd(256));
        put_file(path, junk, 1 + rnd(sizeof junk));
        event_add("stop", "good");
        n = events_read(&e, 0, 0, 0);
        check(n >= 1 && !strcmp(e[n - 1].text, "good"), "noise, round %d: %d", round, n);
        free(e);
    }
    remove(path);
    plat_make_dirs(path);                              /* there, but it cannot be read */
    check(events_read(&e, 0, 0, 0) == -2 && !e, "a log that cannot be read");
    rmdir(path);
    for (int i = 0; i < 1000; i++) event_add("setting", "%d", i);
    n = events_read(&e, 7, 0, 0);
    check(n == 7 && atoi(e[0].text) == 993 && atoi(e[6].text) == 999, "the newest 7: %d, %s", n, n ? e[0].text : "");
    free(e);
    check(events_read(&e, 0, unix_now() + 100, 0) == 0, "since a later time");
    free(e);
    static const struct { const char *kind, *text; int alert; } a[] = {
        { "signal", "GPS signal lost, holdover", 1 }, { "signal", "GPS signal back after 3 s of holdover", 0 }, { "lock", "PLL UNLOCKED", 1 },
        { "alert", "enough satellites again after 3 s", 0 }, { "alert", "only 3 satellites used, limit 5", 1 }, { "disconnected", "device disconnected", 1 },
        { "output", "output switched off", 0 }, { "start", "service started", 0 } };
    for (size_t i = 0; i < sizeof a / sizeof a[0]; i++) {
        event_t v = { 0 };
        snprintf(v.kind, sizeof v.kind, "%s", a[i].kind);
        snprintf(v.text, sizeof v.text, "%s", a[i].text);
        check(event_is_alert(&v) == a[i].alert, "alert or not: %s", a[i].text);
    }
    remove(path);
}

int main(int argc, char **argv)
{
    static char e[1200];
    if (argc < 2) { fprintf(stderr, "usage: events-test FOLDER [append N]\n"); return 2; }
    g_sim = 1;
    snprintf(e, sizeof e, "GPSDO_DATA_DIR=%s", argv[1]);
    putenv(e);
    plat_make_dirs(argv[1]);
    if (argc > 3) {
        plat_thread_t t[4];
        g_per_thread = atoi(argv[3]);
        for (int i = 0; i < 4; i++) plat_thread_start(&t[i], append_thread, (void *)(intptr_t)i);
        for (int i = 0; i < 4; i++) plat_thread_join(t[i]);
        return 0;
    }
    messages();
    kinds();
    periods();
    events(argv[1]);
    reports();
    printf("%d checks, %d failed\n", g_checks, g_bad);
    return g_bad != 0;
}
