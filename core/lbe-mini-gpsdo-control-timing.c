/*
 * lbe-mini-gpsdo-control-timing.c - time and state: ready to use, PC clock, leap second, USB delay, chrony
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../license.txt)
 *
 * Part of the core: lbe-mini-gpsdo-control-core.c includes this file, so it is NOT compiled on its own and no
 * build line names it.
 */

/* ---- Hide the position ---- */

#ifndef LBE_HIDE_POS_DEFINED
#define LBE_HIDE_POS_DEFINED
int g_hide_pos;
#endif

static _Thread_local int t_hide_pos;     /* --hide-position of the command that runs on this thread */

int hide_pos(void) { return __atomic_load_n(&g_hide_pos, __ATOMIC_RELAXED) || t_hide_pos; }

/* In a program of its own the option is for the whole program, or a service would not pass it on to its parts. A
   command of the app's terminal or of a service's client must not change it for the others. */
static void hide_for_command(int on)
{
    t_hide_pos = on;
    if (on && !g_ses && !g_io.is_app) g_hide_pos = 1;
}

/* ---- The receiver's time accuracy ---- */

int tacc_known(const gpsstate_t *g)
{
    return g->have_pvt && g->tacc_ns && g->tacc_ns != 0xFFFFFFFFu && plat_tick_ms() - g->pvt_tick < LOG_STALE_MS;
}

void tacc_text(char *t, size_t n, uint32_t ns)
{
    if (ns < 10000) snprintf(t, n, "%lu ns", (unsigned long)ns);
    else if (ns < 10000000) snprintf(t, n, "%.0f us", ns / 1e3);
    else snprintf(t, n, "%.0f ms", ns / 1e6);
}

/* ---- Ready to use ---- */

#define READY_GAP_MS 10000               /* without a report for so long: what happened meanwhile is not known */

int g_ready_limit_s = READY_LIMIT_S;

int ready_update(ready_t *r, int flags, int connected, ULONGLONG now, int limit_s)
{
    int locked = connected && !(flags & 2);
    if (!connected || (r->looked && now - r->last > READY_GAP_MS)) r->looked = r->locked = 0;
    if (locked && !r->locked) { r->since = now; r->from_start = !r->looked; }
    if (!locked) { r->since = 0; r->from_start = 0; }
    r->locked = locked;
    if (connected) r->looked = 1;
    r->last = now;
    r->limit_s = limit_s;
    r->locked_s = locked ? (long)((now - r->since) / 1000) : 0;
    return r->state = !locked ? READY_NO : r->locked_s < limit_s ? READY_SETTLING : READY_YES;
}

/* For who only reads it: when the reports have stopped, the last word is not true for ever. */
int ready_fresh(const ready_t *r) { return r->looked && plat_tick64_ms() - r->last <= READY_GAP_MS; }

void ready_text(const ready_t *r, char *t, size_t n)
{
    char has[32], left[32], limit[32];
    dur_text(has, sizeof has, r->locked_s);
    dur_text(left, sizeof left, r->limit_s > r->locked_s ? r->limit_s - r->locked_s : 0);
    dur_text(limit, sizeof limit, r->limit_s);
    if (!r->looked) snprintf(t, n, "Not known: no report from the device yet.");
    else if (r->state == READY_NO) snprintf(t, n, "Not ready: the PLL is not locked.");
    else if (r->state == READY_YES)
        snprintf(t, n, "Ready to use: the PLL has been locked for %s%s (needed: %s).", r->from_start ? "at least " : "", has, limit);
    else
        snprintf(t, n, "Not ready yet: the PLL has been locked for %s%s; ready in %s%s.", r->from_start ? "at least " : "", has, left,
                 r->from_start ? " at the latest" : "");
}

void lock_since(lock_since_t *l, const ready_t *r, long long hist, int how)
{
    static _Thread_local long long was;
    memset(l, 0, sizeof *l);
    if (!ready_fresh(r) || !r->locked) return;
    long long now = plat_utc_100ns() / 10000 - 11644473600000LL, own = (now - (long long)(plat_tick64_ms() - r->since)) / 1000;
    if (llabs(own - was) <= 2) own = was;              /* two clocks: the second shown must not go back and forth */
    else was = own;
    l->known = 1;
    l->utc = own;
    l->how = r->from_start ? SINCE_AT_LEAST : SINCE_EXACT;
    if (r->from_start && hist > 0 && hist <= own) { l->utc = hist; l->how = how; }
    l->seconds = now / 1000 > l->utc ? now / 1000 - l->utc : 0;
}

void lock_since_parts(const lock_since_t *l, char *when, size_t n1, char *span, size_t n2)
{
    static const char *const how[] = { "since", "since about", "at least since" };
    long long s = l->seconds, m = s / 60;
    plat_tm_t d = { 0 };
    char day[64] = "?";
    if (plat_100ns_to_tm((l->utc + 11644473600LL) * 10000000, &d))
        snprintf(day, sizeof day, "%04u-%02u-%02u %02u:%02u:%02u", d.year, d.mon, d.day, d.hour, d.min, d.sec);
    if (when) snprintf(when, n1, "%s %s UTC", how[l->how], day);
    if (!span) return;
    if (s < 60) snprintf(span, n2, "%lld s", s);
    else if (m < 60) snprintf(span, n2, "%lld min %lld s", m, s % 60);
    else if (m < 1440) snprintf(span, n2, "%lld h %lld min", m / 60, m % 60);
    else snprintf(span, n2, "%lld d %lld h %lld min", m / 1440, m / 60 % 24, m % 60);
}

/* "ready": through a service (or the app) its owner's knowledge; alone only what this command sees itself. */
static int cmd_ready(dev_t_ *d, int seconds, int after_min, int wait)
{
    int limit = after_min ? after_min * 60 : g_ready_limit_s, shown = -1, r;
    ready_t own = { 0 }, look;
    char t[200];
    DWORD t0 = plat_tick_ms();
    ULONGLONG end = run_end(seconds);
    break_on();
    while (running(end)) {
        if ((r = input_read(d, 100)) < 0) { io_eprintf("Read error %lu - device unplugged?\n", plat_last_error()); return 1; }
        if (r == 1) ready_update(&own, d->inbuf[2], 1, plat_tick64_ms(), limit);
        if (!own.looked) {
            if (plat_tick_ms() - t0 < 5000) continue;
            io_eprintf("No input reports received.\n");
            return 1;
        }
        if (g_ses && own_ready(&look)) {               /* with this command's limit */
            look.limit_s = limit;
            look.state = !look.locked ? READY_NO : look.locked_s < limit ? READY_SETTLING : READY_YES;
            own = look;
        }
        if (own.state == READY_YES && wait) break;
        if (!wait && seconds < 0) break;
        if (wait && own.state != shown) {
            shown = own.state;
            ready_text(&own, t, sizeof t);
            io_printf("%s Waiting.\n", t);
            io_flush();
        }
    }
    ready_text(&own, t, sizeof t);
    io_printf("%s\n", t);
    if (own.looked && own.state != READY_YES && !g_ses)
        io_printf("This command asked no service, so the time counts from its own start: what was before is not known.\n");
    io_printf("This is a rule of time (the maker's advice is 10 to 15 minutes), not a measurement.\n");
    return !own.looked ? 1 : own.state == READY_YES ? 0 : 4;
}

/* ---- Leap second ---- */

#define LEAP_KEEP_MS 3600000u            /* the plan does not change within the hour a message may be missing */

int leap_state(const gpsstate_t *g, leap_t *l)
{
    DWORD now = plat_tick_ms(), age = now - g->leap_tick;
    memset(l, 0, sizeof *l);
    if (!g->have_leap || age > LEAP_KEEP_MS || !(g->leap_valid & 2) || (g->leap_change != 1 && g->leap_change != -1)) return 0;
    long in = g->leap_in_s - (long)(age / 1000);
    if (in <= 0) return 0;                             /* it has happened */
    l->change = g->leap_change;
    l->in_s = in;
    /* on the last day only: the event is not after this day's end (2 s to spare, as the message is late) */
    if ((g->valid & 3) == 3 && g->have_pvt && now - g->pvt_tick < LOG_STALE_MS &&
        in <= 86400 - (g->hh * 3600L + g->mm * 60 + g->ss) + 2) l->indicator = l->change > 0 ? 1 : 2;
    return 1;
}

void leap_text(const leap_t *l, char *t, size_t n)
{
    char in[32];
    dur_text(in, sizeof in, l->in_s);
    if (!l->change) snprintf(t, n, "No leap second is announced.");
    else snprintf(t, n, "Leap second: one second is %s in %s, at the end of a UTC day.", l->change > 0 ? "added" : "left out", in);
}

/* ---- This computer's clock ---- */

int g_clock_delay_ms;

void clock_check_start(clock_check_t *c, int delay_ms)
{
    memset(c, 0, sizeof *c);
    c->t.delay_ms = delay_ms;
    c->t.up = 1;                                       /* the NTP server's estimate, without its socket */
}

void clock_check_feed(clock_check_t *c, const gpsstate_t *g) { ntp_feed(&c->t, g); }

int clock_check_get(clock_check_t *c, double *offset_ms, double *spread_ms)
{
    long long m0 = mono_100ns(), sys = plat_utc_100ns(), m1 = mono_100ns(), now, lo = LLONG_MAX, hi = LLONG_MIN;
    if (!ntp_time(&c->t, m0 + (m1 - m0) / 2, &now, NULL)) return 0;
    *offset_ms = (double)(sys - (now + NTP_1900)) / 1e4;
    if (!spread_ms) return 1;
    plat_rwlock_read(&ntp_lock);
    for (int i = 0; i < c->t.n; i++) {
        if (c->t.last_mono - c->t.when[i] > NTP_SPAN) continue;
        if (c->t.offset[i] < lo) lo = c->t.offset[i];
        if (c->t.offset[i] > hi) hi = c->t.offset[i];
    }
    plat_rwlock_read_done(&ntp_lock);
    *spread_ms = hi >= lo ? (double)(hi - lo) / 1e4 : 0;
    return 1;
}

static int cmd_clock(dev_t_ *d, int seconds, int delay_ms)
{
    clock_check_t c;
    ubx_t u = { 0 };
    gpsstate_t g = { 0 };
    double off = 0, spread = 0;
    int known = 0, rc = 0;
    clock_check_start(&c, delay_ms);
    break_on();
    ubx_enable(d, 0x07, 1);
    if (seconds) io_printf("Comparing this computer's clock with GPS time for %d s.\n", seconds);
    else io_printf("Comparing this computer's clock with GPS time. Press Ctrl+C for the result.\n");
    io_flush();
    ULONGLONG end = run_end(seconds);
    while (running(end)) {
        int r = input_read(d, 100);
        if (r < 0) { io_eprintf("Read error %lu - device unplugged?\n", plat_last_error()); rc = 1; break; }
        if (r == 1 && (d->inbuf[2] & 0x80))
            for (int i = 3; i < d->in_len; i++) ubx_feed(&u, d->inbuf[i], &g);
        clock_check_feed(&c, &g);
        if (clock_check_get(&c, &off, &spread)) known = 1;
        else known = 0;                                /* the receiver has lost the time again */
    }
    ubx_enable(d, 0x07, 0);
    if (rc) return rc;
    if (!known) {
        io_eprintf("No valid GPS time to compare with. It takes a fix and about 10 s of messages; try a longer -t.\n");
        return 1;
    }
    io_printf("Computer clock minus GPS time: %+.1f ms (%s).\n", off, off > 0.05 ? "the computer is ahead" : off < -0.05 ? "the computer is behind" : "together");
    io_printf("The slowest message came %.1f ms later than the quickest, which counts.\n", spread);
    if (delay_ms) io_printf("Corrected with the delay you gave, %d ms.\n", delay_ms);
    else io_printf("The delay of the time over USB is still in it, so the computer looks that much too far ahead: about 53 ms were\n"
                   "measured on one Windows PC. 'measure-delay' measures it, --delay MS takes it out.\n");
    io_printf("The clock was not set.\n");
    return 0;
}

/* ---- chrony ---- */

#define CHRONY_MINI "GPS"                /* its refid in chrony-lbe-mini.conf */

/* Runs "chronyc -n -c REPORT". GPSDO_CHRONYC=PROGRAM runs another program with the same arguments, for tests. */
static int chronyc(const char *report, char *out, size_t n)
{
    const char *e = getenv("GPSDO_CHRONYC");
    const char *argv[] = { e && *e ? e : "chronyc", "-n", "-c", report, NULL };
#ifdef _WIN32
    if (!e || !*e) return CHRONY_NOT_HERE;
#endif
    int rc = plat_run_capture(argv, out, n, 5000);
    if (rc == -1) return CHRONY_NO_PROGRAM;
    if (rc == -2) return CHRONY_SILENT;
    return !rc ? CHRONY_RUNS : CHRONY_OFF;
}

/* The next line of *p cut at its commas, up to max parts; returns how many, 0 for an empty line, -1 at the end. */
static int csv_line(char **p, char **f, int max)
{
    char *l = *p, *e;
    int n = 0;
    if (!l || !*l) return -1;
    e = strchr(l, '\n');
    *p = e ? e + 1 : NULL;
    if (e) *e = 0;
    l[strcspn(l, "\r")] = 0;
    if (!*l) return 0;
    while (n < max) {
        f[n++] = l;
        if (!(l = strchr(l, ','))) break;
        *l++ = 0;
    }
    return n;
}

/* chronyc writes a decimal point; atof() wants the comma where the GTK app runs in a language that has it. */
static double num(const char *t)
{
    double v = 0, part = 1;
    int neg = *t == '-';
    if (*t == '-' || *t == '+') t++;
    for (; isdigit((unsigned char)*t); t++) v = v * 10 + (*t - '0');
    if (*t == '.') while (isdigit((unsigned char)*++t)) v += (*t - '0') * (part /= 10);
    return neg ? -v : v;
}

int chrony_read(chrony_state_t *c, int with_clients)
{
    enum { SIZE = 65536 };
    char *t = malloc(SIZE), *p, *f[16];
    int n, ok = 0;
    memset(c, 0, sizeof *c);
    c->mini_noselect = -1;
    c->mini_last_s = -1;
    c->leap = 3;
    if (!t) return c->running = CHRONY_SILENT;
    c->running = chronyc("tracking", t, SIZE);
    if (c->running != CHRONY_RUNS) { free(t); return c->running; }
    for (p = t; (n = csv_line(&p, f, 16)) >= 0; ) {
        /* refid, name, stratum, reference time, system, last, RMS offset, frequency, residual, skew, root delay,
           root dispersion, interval, leap. system: seconds the computer's clock is behind */
        if (n < 14) continue;
        ok = 1;
        c->leap = !strcmp(f[13], "Normal") ? 0 : !strcmp(f[13], "Insert second") ? 1 : !strcmp(f[13], "Delete second") ? 2 : 3;
        c->stratum = atoi(f[2]);
        if (c->leap != 3) snprintf(c->ref, sizeof c->ref, "%s", f[1]);
        c->system_ms = -num(f[4]) * 1e3;
        c->rms_ms = num(f[6]) * 1e3;
        c->error_ms = fabs(num(f[4])) * 1e3 + (num(f[10]) / 2 + num(f[11])) * 1e3;
    }
    if (!ok) { free(t); return c->running = CHRONY_OFF; }      /* "506 Cannot talk to daemon" */
    if (chronyc("sources", t, SIZE) == CHRONY_RUNS)
        for (p = t; (n = csv_line(&p, f, 16)) >= 0; ) {
            /* mode, state, name, stratum, poll, reach (octal), last sample, its offset now, as measured, error */
            if (n < 10) continue;
            c->sources++;
            if (f[0][0] != '#' || strcmp(f[2], CHRONY_MINI)) continue;
            c->mini = f[1][0] == ' ' || !f[1][0] ? '-' : f[1][0];
            c->mini_reach = (int)strtol(f[5], NULL, 8);
            c->mini_last_s = c->mini_reach ? atol(f[6]) : -1;
            c->mini_offset_ms = num(f[7]) * 1e3;
        }
    if (c->mini && chronyc("sourcestats", t, SIZE) == CHRONY_RUNS)
        for (p = t; (n = csv_line(&p, f, 16)) >= 0; )
            /* name, samples, runs, span, frequency, skew, offset, standard deviation */
            if (n >= 8 && !strcmp(f[0], CHRONY_MINI)) { c->mini_samples = atoi(f[1]); c->mini_spread_ms = num(f[7]) * 1e3; }
    if (c->mini == '?' && c->mini_reach && chronyc("selectdata", t, SIZE) == CHRONY_RUNS)
        for (p = t; (n = csv_line(&p, f, 16)) >= 0; )                    /* chrony 4: state (N = noselect), name, ... */
            if (n >= 2 && !strcmp(f[1], CHRONY_MINI)) c->mini_noselect = f[0][0] == 'N';
    if (with_clients) {
        int rc = chronyc("clients", t, SIZE);
        /* a user who is not root gets "501 Not authorised" (as text, with exit code 1) */
        c->have_clients = rc == CHRONY_RUNS && !strstr(t, "501 ") ? CHRONY_CLIENTS_YES : CHRONY_CLIENTS_ROOT;
        for (p = t; c->have_clients == CHRONY_CLIENTS_YES && (n = csv_line(&p, f, 16)) >= 0; ) {
            /* address, requests, dropped, interval, limited interval, last; the same for chronyc's commands */
            if (n < 10 || !strtoul(f[1], NULL, 10)) continue;
            c->clients++;
            if (c->listed == CHRONY_CLIENTS) continue;
            int i = c->listed++;
            unsigned long last = strtoul(f[5], NULL, 10);
            snprintf(c->client[i].name, sizeof c->client[i].name, "%s", f[0]);
            c->client[i].requests = strtoul(f[1], NULL, 10);
            c->client[i].dropped = strtoul(f[2], NULL, 10);
            c->client[i].last_s = last < 0x7FFFFFFFul ? (long)last : -1;
        }
    }
    free(t);
    return c->running;
}

void chrony_text(const chrony_state_t *c, char *o, size_t n)
{
    size_t k = 0;
    char t[32];
    if (!n) return;
    *o = 0;
#define C(...) do { if (k < n) k += (size_t)snprintf(o + k, n - k, __VA_ARGS__); } while (0)
    if (c->running == CHRONY_NOT_HERE) C("chrony is for Linux. On Windows this program serves the time itself, with 'ntp'.\n");
    if (c->running == CHRONY_NO_PROGRAM) C("The program chronyc cannot be started. Install chrony: sudo apt install chrony\n");
    if (c->running == CHRONY_SILENT) C("chronyc does not answer. Look at: systemctl status chrony\n");
    if (c->running == CHRONY_OFF) C("chrony is not running. Start it: sudo systemctl enable --now chrony\n");
    if (c->running != CHRONY_RUNS) return;
    if (c->ref[0]) {
        C("chrony is running and follows %s (stratum %d).\n", !strcmp(c->ref, CHRONY_MINI) ? "this device (" CHRONY_MINI ")" : c->ref, c->stratum);
        C("Computer clock minus chrony's time: %+.3f ms, usually within %.3f ms; the time is good to %.1f ms by chrony's reckoning.\n",
          c->system_ms, c->rms_ms, c->error_ms);
        if (c->leap) C("Leap second: one second is %s at the end of this UTC day.\n", c->leap == 1 ? "added" : "left out");
    } else C("chrony is running, but has no time yet (not synchronised).\n");
    if (!c->mini) {
        C("chrony does not know this device: none of its %d source%s is the reference clock " CHRONY_MINI ". Put the refclock line of\n"
          "chrony-lbe-mini.conf into chrony's configuration, set chrony= for the service, and restart both.\n", c->sources, c->sources == 1 ? "" : "s");
        return;
    }
    if (!c->mini_reach) {
        C("This device is listed (" CHRONY_MINI "), but none of its last samples has arrived. Is the service running with chrony= set to the\n"
          "same socket, has the device a fix, and may the service write to the socket? Its log says so.\n");
        return;
    }
    switch (c->mini) {
    case '*': C("chrony uses this device: it is the selected source.\n"); break;
    case '+': C("chrony uses this device, together with others.\n"); break;
    case 'x': C("chrony does not use this device: its time disagrees with the other sources (false ticker). Usually the USB delay is\n"
                "not corrected: 'measure-delay' measures it, delay= in the service's configuration takes it out.\n"); break;
    case '~': C("chrony does not use this device: its samples vary too much.\n"); break;
    case '-': C("chrony accepts this device, but does not use it now: other sources are better.\n"); break;
    default:
        if (c->mini_noselect == 1) C("chrony only watches this device: its refclock line has the option noselect.\n");
        else if (!c->mini_noselect) C("chrony does not use this device yet: it has too few samples, or none that is good enough.\n");
        else C("chrony does not use this device: its refclock line has the option noselect, or it has too few samples yet.\n");
    }
    if (c->mini_last_s >= 0) {
        dur_text(t, sizeof t, c->mini_last_s);
        C("Computer clock minus this device's time: %+.3f ms, last sample %s ago", c->mini_offset_ms, t);
        if (c->mini_samples) C("; spread %.3f ms over %d samples", c->mini_spread_ms, c->mini_samples);
        C(".\n");
    }
#undef C
}

static int cmd_chrony_status(int with_clients)
{
    chrony_state_t c;
    char t[2048];
    chrony_read(&c, with_clients);
    chrony_text(&c, t, sizeof t);
    if (c.running != CHRONY_RUNS) { io_eprintf("%s", t); return c.running == CHRONY_NOT_HERE ? 2 : 1; }
    io_printf("%s", t);
    int rc = c.mini_reach && (c.mini == '*' || c.mini == '+') ? 0 : 3;
    if (!with_clients) return rc;
    if (c.have_clients == CHRONY_CLIENTS_ROOT) {
        io_eprintf("chrony tells only root who asks for the time: sudo lbe-mini-gpsdo-control-cli chrony-status --clients\n");
        return 1;
    }
    if (!c.clients) io_printf("No computer has asked for the time. Others may only do so after a line 'allow' in chrony's configuration.\n");
    else io_printf("%d computer%s asked for the time:\n", c.clients, c.clients == 1 ? " has" : "s have");
    for (int i = 0; i < c.listed; i++) {
        char last[32] = "not known";
        if (c.client[i].last_s >= 0) { dur_text(t, sizeof t, c.client[i].last_s); snprintf(last, sizeof last, "%.20s ago", t); }
        io_printf("  %-24s %8lu request%s last %s", c.client[i].name, c.client[i].requests, c.client[i].requests == 1 ? ", " : "s,", last);
        if (c.client[i].dropped) io_printf(", %lu not answered", c.client[i].dropped);
        io_printf("\n");
    }
    if (c.clients > c.listed) io_printf("  and %d more\n", c.clients - c.listed);
    return rc;
}

/* ---- The delay over USB ---- */

/* The device's time is what the last byte of its message says when it arrives here, so it is late by the way through
   the receiver and USB. A time server's answer has a way out and a way back, which cancel. Both are held against the
   computer's steady counter, so its clock, right or wrong, does not count. */

#define MD_SERVERS 8
#define MD_KEEP    1024                  /* samples kept of each server, the newest: 18 hours */
#define MD_POLL_S  64
#define MD_FAST_S  16                    /* a short run asks more often, but never faster than this */
#define MD_MIN_S   30

typedef struct {
    char        name[80];
    plat_addr_t at;
    int         off;                     /* it told us to stop */
    ULONGLONG   next;
    int         n, seen;                 /* kept, all */
    struct { double delay, trip; } s[MD_KEEP];          /* ms */
} md_server_t;

static int dbl_cmp(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

static double median(double *v, int n)                 /* sorts v; n > 0 */
{
    qsort(v, (size_t)n, sizeof *v, dbl_cmp);
    return n & 1 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2;
}

static long long ntp_from(const BYTE *p)               /* an NTP timestamp in 100 ns since 1900 */
{
    uint32_t sec = (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
    uint32_t frac = (uint32_t)p[4] << 24 | (uint32_t)p[5] << 16 | (uint32_t)p[6] << 8 | p[7];
    return (long long)sec * 10000000 + (long long)(((unsigned long long)frac * 10000000) >> 32);
}

/* HOST or HOST:PORT. 0 = found. */
static int md_find(const char *text, md_server_t *s)
{
    char host[80];
    const char *colon = strrchr(text, ':');
    int port = NTP_PORT;
    size_t len = colon ? (size_t)(colon - text) : strlen(text);
    if (!len || strlen(text) >= sizeof host || (colon && (int_arg(colon + 1, 1, 65535, &port) || memchr(text, ':', len)))) {
        io_eprintf("--server takes HOST or HOST:PORT, not '%s'. Only IPv4 is used.\n", text);
        return 2;
    }
    snprintf(host, sizeof host, "%.*s", (int)len, text);
    snprintf(s->name, sizeof s->name, "%s", text);
    s->at.port = (uint16_t)port;
    if (plat_resolve(host, s->at.ip)) { io_eprintf("No IPv4 address is known for %s.\n", host); return 1; }
    return 0;
}

/* One question. 1 = *off (UTC since 1900 minus the counter), *mid (the counter then) and *trip, in 100 ns; 0 = no
   answer within a second; -1 = an answer that is of no use, *why says it. */
static int md_ask(plat_sock_t sock, md_server_t *s, long long *off, long long *mid, long long *trip, const char **why)
{
    BYTE q[48] = { 0x23 }, r[128];                     /* version 4, client; nothing about this computer's clock */
    static _Thread_local unsigned long long key;
    plat_addr_t from;
    long long t1, t4, t2, t3;
    key = (key ^ (unsigned long long)mono_100ns()) * 0x9E3779B97F4A7C15ull + 0x632BE59BD9B4E019ull;
    for (int i = 0; i < 8; i++) q[40 + i] = (BYTE)(key >> (8 * i + 3));       /* comes back, and ties the answer to it */
    t1 = mono_100ns();
    if (plat_sock_sendto(sock, q, sizeof q, &s->at) != (int)sizeof q) return 0;
    for (;;) {
        long long left = 10000000 - (mono_100ns() - t1);
        if (left <= 0 || g_stop) return 0;
        if (plat_sock_wait(sock, (int)(left / 10000 < 200 ? left / 10000 + 1 : 200)) <= 0) continue;
        int n = plat_sock_recvfrom(sock, r, sizeof r, &from);
        t4 = mono_100ns();
        if (n < 48 || memcmp(from.ip, s->at.ip, 4) || from.port != s->at.port || memcmp(r + 24, q + 40, 8) || (r[0] & 7) != 4) continue;
        break;
    }
    *why = NULL;
    if (!r[1]) { *why = "it asks not to be asked (kiss-o'-death); it is left alone now"; s->off = 1; return -1; }
    if (r[0] >> 6 == 3 || r[1] > 15) { *why = "it has no valid time itself"; return -1; }
    t2 = ntp_from(r + 32);
    t3 = ntp_from(r + 40);
    if (!t2 || t3 < t2) { *why = "its answer makes no sense"; return -1; }
    *off = ((t2 - t1) + (t3 - t4)) / 2;
    *mid = t1 + (t4 - t1) / 2;
    *trip = (t4 - t1) - (t3 - t2);
    if (*trip < 0) *trip = 0;
    return 1;
}

/* The result, in ms: the middle value, the smallest and the largest. */
static int md_result(double mid, double lo, double hi, int used, int all, int chrony)
{
    if (fabs(mid) > NTP_DELAY_MAX) {
        io_eprintf("The two times are %.1f s apart: that is no delay. One of them is wrong.\n", mid / 1e3);
        return 1;
    }
    io_printf("USB delay: %.1f ms (middle of the best %d of %d samples, which lie between %.1f and %.1f ms).\n", mid, used, all, lo, hi);
    if (used < 5) io_printf("These are few samples: measure for 600 s or longer before you rely on it.\n");
    if (mid < -1) io_printf("It is below zero, which a delay cannot be: the way to the server takes longer in one direction, or its time\n"
                            "is off. Try a server that is nearer.\n");
    io_printf("delay=%ld\n", lround(mid));
    if (chrony) io_printf("That is what is left: if the service has a delay= already, add it to that one.\n");
    io_printf("Enter this line in the service's configuration, or give it as --delay. Nothing was changed.\n");
    return 0;
}

/* Without a server: chrony knows the network's time and gets the device's samples; the difference is the delay. */
static int md_chrony(int seconds)
{
    chrony_state_t c;
    static _Thread_local double v[MD_KEEP];            /* the web app can run two at once */
    char t[2048];
    int n = 0;
    long long last = 0;
    if (chrony_read(&c, 0) == CHRONY_NOT_HERE) {
        io_eprintf("measure-delay needs a time server to compare with: --server HOST, for example the one of your network or provider.\n"
                   "It asks no server that you have not named.\n");
        return 2;
    }
    const char *no = c.running != CHRONY_RUNS || !c.mini || !c.mini_reach ? "chrony gets no samples of this device to compare"
                   : c.mini == '*' || !strcmp(c.ref, CHRONY_MINI) || c.mini == '+' ? "chrony follows this device, so it cannot check it (add noselect to its refclock line)"
                   : !c.ref[0] ? "chrony has no time of its own yet" : NULL;
    if (no) {
        chrony_text(&c, t, sizeof t);
        io_eprintf("%sSo %s. Name a time server instead: --server HOST.\n", t, no);
        return 1;
    }
    if (seconds) io_printf("Comparing this device with chrony's time, which follows %s, for %d s.\n", c.ref, seconds);
    else io_printf("Comparing this device with chrony's time, which follows %s. Press Ctrl+C for the result.\n", c.ref);
    io_flush();
    break_on();
    ULONGLONG end = run_end(seconds), next = 0;
    while (running(end)) {
        ULONGLONG now = plat_tick64_ms();
        if (now < next) { plat_sleep_ms(100); continue; }
        next = now + MD_FAST_S * 1000;
        if (chrony_read(&c, 0) != CHRONY_RUNS || !c.mini_reach || c.mini_last_s < 0) continue;
        if (c.mini == '*' || c.mini == '+') { io_eprintf("chrony follows this device now, so it cannot check it any longer.\n"); break; }
        long long at = (long long)(now / 1000) - c.mini_last_s;
        if (n && at - last < 3) continue;              /* the sample it had before */
        last = at;
        if (n < MD_KEEP) v[n++] = c.mini_offset_ms;    /* the computer's clock, right by chrony, minus the late device */
        io_printf("  %8.1f ms\n", c.mini_offset_ms);
        io_flush();
    }
    if (!n) { io_eprintf("No sample was there to compare.\n"); return 1; }
    double mid = median(v, n);
    if (chrony_read(&c, 0) == CHRONY_RUNS && c.ref[0]) io_printf("chrony's own time is good to %.1f ms by its reckoning.\n", c.error_ms);
    return md_result(mid, v[0], v[n - 1], n, n, 1);
}

static int cmd_measure_delay(const char *serial, int direct, int seconds, const char *const *names, int count)
{
    static _Thread_local ubx_t u;
    static _Thread_local gpsstate_t g;
    if (seconds < 0) seconds = 600;
    if (seconds && seconds < MD_MIN_S) { io_eprintf("measure-delay needs at least %d s (-t), better 600.\n", MD_MIN_S); return 2; }
    if (!count) return md_chrony(seconds);

    md_server_t *srv = calloc((size_t)count, sizeof *srv);
    double *all = malloc((size_t)count * MD_KEEP * sizeof *all), *trips = malloc(MD_KEEP * sizeof *trips), mids[MD_SERVERS];
    plat_sock_t sock = PLAT_SOCK_INVALID;
    dev_t_ d;
    sub_t *sub = NULL;
    clock_check_t c;
    int rc = 1, net = 0, open = 0, told = 0, asked = 0;
    if (!srv || !all || !trips) { io_eprintf("Not enough memory.\n"); goto done; }
    if (plat_net_init()) { io_eprintf("The network cannot be used.\n"); goto done; }
    net = 1;
    for (int i = 0; i < count; i++) if ((rc = md_find(names[i], &srv[i]))) goto done;
    rc = 1;
    if ((sock = plat_udp_open(0, 1)) == PLAT_SOCK_INVALID) { io_eprintf("Cannot open a socket (error %d).\n", plat_sock_error()); goto done; }

    /* beside a service or the app: its reports, read only; the network's part stays in this program */
    if (!g_ses && !direct) sub = sub_open(serial);
    if (!sub) {
        if (dev_open(&d, serial)) goto done;
        open = 1;
        ubx_enable(&d, 0x07, 1);
    }
    memset(&u, 0, sizeof u);
    memset(&g, 0, sizeof g);
    clock_check_start(&c, 0);
    break_on();
    if (seconds) io_printf("Measuring for %d s against %d time server%s. Waiting for GPS time.\n", seconds, count, count == 1 ? "" : "s");
    else io_printf("Measuring against %d time server%s until Ctrl+C. Waiting for GPS time.\n", count, count == 1 ? "" : "s");
    io_flush();
    int every = seconds && seconds < 300 ? MD_FAST_S : MD_POLL_S, lost = 0, known = 0;
    ULONGLONG end = run_end(seconds);
    while (running(end)) {
        const BYTE *b = NULL;
        int len = 0, r;
        long long mono = 0;
        if (sub) {
            sub_event_t e;
            r = sub_next(sub, &e, 100);
            if (r == SUB_END && !known && serial) {    /* it has another device than the one asked for */
                sub_close(sub);
                sub = NULL;
                if (dev_open(&d, serial)) { lost = 1; break; }
                open = 1;
                ubx_enable(&d, 0x07, 1);
                continue;
            }
            if (r < 0) {
                io_eprintf(r == SUB_OLD ? "The service is of an earlier version: restart it, or use --direct.\n"
                                        : "The program that has the device has ended or does not answer.\n");
                lost = 1;
                break;
            }
            if (r && e.type == SUB_INFO) known = 1;
            if (r && e.type == SUB_REPORT) { b = e.data; len = (int)e.len; mono = e.mono; }
            if (r && e.type == SUB_HISTORY) free(e.data);
        } else {
            r = input_read(&d, 100);
            if (r < 0) { io_eprintf("Read error %lu - device unplugged?\n", plat_last_error()); lost = 1; break; }
            if (r == 1) { b = d.inbuf; len = d.in_len; }
        }
        if (b && (b[2] & 0x80)) {
            long long was = g.pvt_mono;
            for (int i = 3; i < len; i++) ubx_feed(&u, b[i], &g);
            if (mono && g.pvt_mono != was) g.pvt_mono = mono;          /* when the owner got it */
            clock_check_feed(&c, &g);
        }
        ULONGLONG now = plat_tick64_ms();
        if (!ntp_time(&c.t, mono_100ns(), NULL, NULL)) continue;
        if (!told) {
            told = 1;
            io_printf("GPS time is valid. Each server is asked every %d s.\n", every);
            io_flush();
            for (int i = 0; i < count; i++) srv[i].next = now + (ULONGLONG)i * 1000;
        }
        for (int i = 0; i < count; i++) {
            long long off, mid, trip, gps;
            const char *why = NULL;
            if (srv[i].off || now < srv[i].next) continue;
            srv[i].next = now + (ULONGLONG)every * 1000;
            asked++;
            r = md_ask(sock, &srv[i], &off, &mid, &trip, &why);
            if (g_stop) break;
            if (r <= 0) { io_eprintf("  %-28s %s.\n", srv[i].name, why ? why : "no answer"); break; }
            if (!ntp_time(&c.t, mid, &gps, NULL)) break;
            int k = srv[i].seen++ % MD_KEEP;
            if (srv[i].n < MD_KEEP) srv[i].n++;
            srv[i].s[k].delay = (double)(off - (gps - mid)) / 1e4;
            srv[i].s[k].trip = (double)trip / 1e4;
            io_printf("  %-28s %8.1f ms   round trip %.1f ms\n", srv[i].name, srv[i].s[k].delay, srv[i].s[k].trip);
            io_flush();
            break;                                     /* the reports come first again */
        }
    }

    /* of every server the half with the shortest round trips: those had the least waiting on the way */
    int used = 0, seen = 0, with = 0;
    double lo = 0, hi = 0;
    for (int i = 0; i < count; i++) {
        int n = srv[i].n, k = 0;
        if (!n) continue;
        for (int j = 0; j < n; j++) trips[j] = srv[i].s[j].trip;
        double limit = (qsort(trips, (size_t)n, sizeof *trips, dbl_cmp), trips[n < 4 ? n - 1 : (n - 1) / 2]);
        for (int j = 0; j < n; j++) if (srv[i].s[j].trip <= limit) all[used + k++] = srv[i].s[j].delay;
        double m = mids[with++] = median(all + used, k);
        if (count > 1) io_printf("%s: %.1f ms from %d samples\n", srv[i].name, m, k);
        used += k;
        seen += n;
    }
    if (used) {
        double mid = median(all, used);
        lo = all[0];
        hi = all[used - 1];
        qsort(mids, (size_t)with, sizeof *mids, dbl_cmp);
        if (mids[with - 1] - mids[0] > 10) io_printf("The servers disagree by %.1f ms: leave out the one that is far off, and measure again.\n", mids[with - 1] - mids[0]);
        rc = md_result(mid, lo, hi, used, seen, 0);
    } else if (!lost)
        io_eprintf(!told ? "No valid GPS time to compare with. It takes a fix and about 10 s of messages; try a longer -t.\n" :
                   asked ? "No server has given a usable answer. Is UDP port 123 open to the outside?\n" : "Stopped before a server was asked.\n");
done:
    if (open) { ubx_enable(&d, 0x07, 0); dev_close(&d); }
    sub_close(sub);
    if (sock != PLAT_SOCK_INVALID) plat_sock_close(sock);
    if (net) plat_net_done();
    free(srv);
    free(all);
    free(trips);
    return rc;
}
