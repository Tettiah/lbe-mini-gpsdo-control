/*
 * lbe-mini-gpsdo-control-output.c - setting the output: several plans, fractions, checks, read-only, output off after a long loss of lock
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../license.txt)
 *
 * Part of the core: lbe-mini-gpsdo-control-core.c includes this file, so it is NOT compiled on its own and no
 * build line names it.
 *
 * The exact value of a frequency is a fraction num/den in Hz. A plan makes f = gps_hz * N2 / N1, and with
 * f = P/Q (reduced) the oscillator runs at P * n for a whole n, with N1 = Q * n. So P can be 6.5e9 at most and Q
 * can be N_MAX at most, whatever was typed: only then are there products to look at, and all of them fit 64 bits.
 */

/* ---- Exact values ---- */

/* 64 x 64 bits. By hand, because 32-bit compilers have no 128-bit type. */
typedef struct { uint64_t hi, lo; } u128_t;

static u128_t mul_wide(uint64_t a, uint64_t b)
{
    uint64_t al = (uint32_t)a, ah = a >> 32, bl = (uint32_t)b, bh = b >> 32;
    uint64_t ll = al * bl, m = ah * bl + (ll >> 32), m2 = al * bh + (uint32_t)m;
    u128_t r = { ah * bh + (m >> 32) + (m2 >> 32), m2 << 32 | (uint32_t)ll };
    return r;
}

/* a * b / c, rounded down; the result must fit 64 bits. *rest: 1 when something was cut off. */
static uint64_t mul_div(uint64_t a, uint64_t b, uint64_t c, int *rest)
{
    u128_t x = mul_wide(a, b);
    uint64_t r = x.hi % c, q = 0;
    for (int i = 63; i >= 0; i--) {
        int over = r >> 63;
        r = r << 1 | (x.lo >> i & 1);
        q <<= 1;
        if (over || r >= c) { r -= c; q |= 1; }
    }
    *rest = r != 0;
    return q;
}

static uint64_t pow10u(int n) { uint64_t v = 1; while (n-- > 0) v *= 10; return v; }     /* n up to 19 */

static freq_t freq_reduced(uint64_t num, uint64_t den)
{
    uint64_t g = gcd64(num, den);
    freq_t f = { num / g, den / g };
    return f;
}

double freq_hz(freq_t f) { return (double)f.num / (double)f.den; }

/* a - b in Hz: the difference is taken exactly, so it is good to 15 digits however small it is. */
double freq_diff(freq_t a, freq_t b)
{
    u128_t x = mul_wide(a.num, b.den), y = mul_wide(b.num, a.den);
    int neg = x.hi < y.hi || (x.hi == y.hi && x.lo < y.lo);
    if (neg) { u128_t t = x; x = y; y = t; }
    double d = ((double)(x.hi - y.hi - (x.lo < y.lo)) * 18446744073709551616.0 + (double)(x.lo - y.lo)) / (double)a.den / (double)b.den;
    return neg ? -d : d;
}

int freq_same(freq_t a, freq_t b) { return a.num == b.num && a.den == b.den; }

freq_t plan_freq(const plan_t *p)
{
    return freq_reduced((uint64_t)p->gps_hz * p->n2_hs * p->n2_ls, (uint64_t)p->n31 * p->n1_hs * p->nc1_ls);
}

/* "10000000", "1000.5", "about 333.333333333": the digits are the value's own, cut to 9 decimals and rounded. */
void freq_to_text(freq_t f, char *t, size_t n)
{
    int cut = 0;
    while (f.den > UINT64_MAX / 10) { cut |= (f.num | f.den) & 1; f.num >>= 1; f.den >>= 1; }
    uint64_t whole = f.num / f.den, r = f.num % f.den, frac = 0;
    for (int i = 0; i < 9; i++) { r *= 10; frac = frac * 10 + r / f.den; r %= f.den; }
    if (r) {
        cut = 1;
        if (r >= f.den - r && ++frac == 1000000000) { frac = 0; whole++; }
    }
    int digits = 9;
    while (digits && frac % 10 == 0) { frac /= 10; digits--; }
    if (digits) snprintf(t, n, "%s%llu.%0*llu", cut ? "about " : "", (unsigned long long)whole, digits, (unsigned long long)frac);
    else snprintf(t, n, "%s%llu", cut ? "about " : "", (unsigned long long)whole);
}

/* A plan's frequency for a message: with 3 decimals as ever, or, when those would round it, as freq_to_text(). */
static const char *plan_hz_text(const plan_t *p, char *t, size_t n)
{
    freq_t f = plan_freq(p);
    if (1000 % f.den == 0) snprintf(t, n, "%.3f", plan_fout(p));
    else freq_to_text(f, t, n);
    return t;
}

/* The decimals of a plan's frequency for programs, in JSON and metrics: 3 as ever, or 9 when 3 would round it. */
static int plan_places(const plan_t *p)
{
    freq_t f = plan_freq(p);
    return f.den && 1000 % f.den == 0 ? 3 : 9;
}

/* ---- Reading a frequency or a period ---- */

enum { FREQ_BAD = -1, FREQ_FINE = -2 };                /* not understood; more than 9 decimal places */

/* "28.8M", "1000.5", "12.5 kHz" without the space, "1e7", and a period: "100us", "2.5ms". Only the notation counts
   here, not what the device can make; but a frequency (not a period) must lie between 1 Hz and 4 GHz. */
static int freq_number(const char *s, freq_t *out, int *period)
{
    static const struct { const char *name; int e; } units[] = {
        { "s", 0 }, { "ms", 3 }, { "us", 6 }, { "\xC2\xB5s", 6 }, { "\xCE\xBCs", 6 }, { "\xB5s", 6 }, { "ns", 9 } };  /* two kinds of micro */
    uint64_t m = 0;
    int e = 0, places = 0, any = 0;
    *period = 0;
    while (*s == ' ' || *s == '\t') s++;
    for (; isdigit((unsigned char)*s); s++, any = 1) {
        if (m > 99999999999999999ull) return FREQ_BAD;
        m = m * 10 + (uint64_t)(*s - '0');
    }
    if (*s == '.') {
        const char *d = ++s, *last;
        while (isdigit((unsigned char)*s)) { s++; any = 1; }
        for (last = s; last > d && last[-1] == '0'; ) last--;          /* zeros at the end say nothing */
        if (last - d > 9) return FREQ_FINE;
        for (; d < last; d++, places++) {
            if (m > 99999999999999999ull) return FREQ_BAD;
            m = m * 10 + (uint64_t)(*d - '0');
        }
    }
    if (!any || !m) return FREQ_BAD;
    if ((*s == 'e' || *s == 'E') && (isdigit((unsigned char)s[1]) || ((s[1] == '-' || s[1] == '+') && isdigit((unsigned char)s[2])))) {
        char *end;
        long x = strtol(s + 1, &end, 10);
        if (x < -30 || x > 30) return FREQ_BAD;
        e = (int)x;
        s = end;
    }
    e -= places;                                       /* the number is m * 10^e */
    for (size_t i = 0; i < sizeof units / sizeof units[0]; i++) if (!strcmp(s, units[i].name)) {
        *period = 1;
        e = units[i].e - e;                            /* and the frequency 10^e / m */
        while (e > 0 && m % 10 == 0) { m /= 10; e--; }
        if (e > 18) return FREQ_FINE;
        for (; e < 0; e++) { if (m > 99999999999999999ull) return FREQ_BAD; m *= 10; }
        *out = freq_reduced(pow10u(e), m);
        return 0;
    }
    if (*s == 'k' || *s == 'K') { e += 3; s++; }
    else if (*s == 'M' || !strcasecmp(s, "mhz")) { e += 6; s++; }      /* m alone is not mega */
    else if (*s == 'G' || *s == 'g') { e += 9; s++; }
    if (!strcasecmp(s, "hz")) s += 2;
    if (*s) return FREQ_BAD;
    while (e < 0 && m % 10 == 0) { m /= 10; e++; }
    if (e < -9) return FREQ_FINE;
    for (; e > 0; e--) { if (m > 4000000000u) return FREQ_BAD; m *= 10; }
    freq_t f = freq_reduced(m, pow10u(-e));
    if (f.num < f.den || f.num / f.den > 4000000000u || (f.num / f.den == 4000000000u && f.num % f.den)) return FREQ_BAD;
    *out = f;
    return 0;
}

static int freq_read(const char *s, freq_t *out, int *period)
{
    *period = 0;
    for (int i = 0; i < PRESET_COUNT; i++)
        if (!strcasecmp(s, presets[i].name)) { out->num = presets[i].hz; out->den = 1; return 0; }
    return freq_number(s, out, period);
}

int parse_freq_ex(const char *s, freq_t *out)
{
    int period;
    return freq_read(s, out, &period) ? -1 : 0;
}

static int freq_in_range(freq_t f)
{
    uint64_t q = f.num / f.den;
    return q >= FOUT_MIN && (q < FOUT_MAX || (q == FOUT_MAX && f.num % f.den == 0));
}

int freq_check(const char *s, freq_t *out, char *why, size_t n)
{
    int period, r = freq_read(s, out, &period);
    char t[64];
    if (r == FREQ_FINE) snprintf(why, n, "'%.60s' has too many decimal places: 9 at most.", s);
    else if (r) snprintf(why, n, "Bad frequency '%.200s'.", s);
    else if (freq_in_range(*out)) return 0;
    else if (period) {
        freq_to_text(*out, t, sizeof t);
        snprintf(why, n, "A period of %.60s is a frequency of %s Hz. The device makes %u Hz to %u Hz,\n"
                         "so a period must be between about 1.231 ns and 2.739 ms.", s, t, FOUT_MIN, FOUT_MAX);
    } else snprintf(why, n, "Frequency must be between %u Hz and %u Hz.", FOUT_MIN, FOUT_MAX);
    return -1;
}

/* ---- Finding plans ---- */

#define FIND_MS 1000                                   /* the search for the closest value ends after this time */

/* Adds the plans for exactly f in one window to out[], which holds n of max: the new ones sorted among themselves,
   best first, behind the others. One per GPS reference, that with the lowest oscillator frequency, and none for a
   reference that is there already. Goes through them in the order of find_exact(), so that of equal plans the same
   one comes first. Returns the new n. */
static int find_all(freq_t f, int pass, plan_t *out, int n, int max)
{
    const window_t *w = &windows[pass - 1];
    const uint64_t lo = (uint64_t)w->vco_lo, hi = (uint64_t)w->vco_hi, P = f.num, Q = f.den;
    const int first = n;
    if (P > hi || Q > N_MAX) return n;
    for (uint64_t i = 1; i * i <= P; i++) {
        if (P % i) continue;
        for (int half = 0; half < (i * i == P ? 1 : 2); half++) {
            uint64_t dv = half ? P / i : i, a = P / dv;                /* dv = gcd(P, gps); N2 = a * m */
            if (dv > w->gps_hi || a > N_MAX) continue;
            uint64_t k_hi = w->gps_hi / dv;                            /* gps = dv * k; N1 = Q * k * m */
            if (k_hi > hi / P) k_hi = hi / P;
            if (k_hi > N_MAX / Q) k_hi = N_MAX / Q;
            for (uint64_t k = (w->gps_lo + dv - 1) / dv; k <= k_hi; k++) {
                if (gcd64(a, k) != 1) continue;
                uint64_t pk = P * k, b = Q * k, m_hi = hi / pk;        /* Fosc = P * k * m */
                for (uint64_t m = (lo + pk - 1) / pk; m <= m_hi; m++) {
                    if (a * m > N_MAX || b * m > N_MAX) break;
                    plan_t p = { .gps_hz = (uint32_t)(dv * k), .n31 = 1, .bw = 9, .pass = pass };
                    if (!split_hs_ls(a * m, &p.n2_hs, &p.n2_ls)) continue;
                    if (!split_hs_ls(b * m, &p.n1_hs, &p.nc1_ls)) continue;
                    p.nc2_ls = p.nc1_ls;
                    int at = n, there = 0;
                    for (int j = 0; j < first; j++) there |= out[j].gps_hz == p.gps_hz;
                    while (at > first && plan_better(&p, &out[at - 1])) at--;
                    if (there || at >= max) break;
                    if (n < max) n++;
                    memmove(out + at + 1, out + at, (size_t)(n - 1 - at) * sizeof *out);
                    out[at] = p;
                    break;                             /* one plan per reference frequency is enough */
                }
            }
        }
    }
    return n;
}

static int find_both(freq_t f, plan_t *out, int max)
{
    int n = find_all(f, 1, out, 0, max);               /* the plans in the data-sheet range come first */
    return n < max ? find_all(f, 2, out, n, max) : n;
}

/* The steps to the next values above and below: of the numerator over a fixed denominator for a decimal number, of
   the denominator under a fixed numerator for a period. */
typedef struct { uint64_t fixed, v; int up; double off; freq_t f; } step_t;

/* The smallest e up to 18 for which 10^e is a multiple of v, or -1. */
static int decimal_places(uint64_t v)
{
    for (int e = 0; e <= 18; e++) if (pow10u(e) % v == 0) return e;
    return -1;
}

/* Sets s->f and its distance; v = 0 when the value is out of reach. */
static void step_value(step_t *s, freq_t want, int period, double limit)
{
    const uint64_t most = period ? N_MAX : (uint64_t)windows[1].vco_hi;
    if (period ? s->up : !s->up) while (s->v > most) s->v--;           /* v counts down: at most a step or two */
    if (!s->v) return;
    s->f.num = period ? s->fixed : s->v;
    s->f.den = period ? s->v : s->fixed;
    s->off = fabs(freq_diff(s->f, want));
    if (s->off > limit || s->v > most) s->v = 0;
}

/* The closest value that has a plan, on the grid of want: of its last decimal place, or that of the period; or, for
   any value, of a frequency with 9 decimal places. */
static int find_near_on(freq_t want, int any, DWORD t0, plan_t *out, int max, freq_t *actual)
{
    enum { STEPS = 2 * 19 * 19 };
    static _Thread_local step_t st[STEPS];
    const double hz = freq_hz(want), limit = floor(hz / 1000) + 1000;      /* give up beyond 0.1 %, as plan_search() */
    int places = any ? 9 : decimal_places(want.den), period = places < 0 || places > 9, ns = 0;
    if (period && (places = decimal_places(want.num)) < 0) return 0;       /* not a value that can be typed */
    uint64_t two = 1;
    for (int i = 0; i <= places; i++, two *= 2) {      /* every divisor of 10^places */
        uint64_t fixed = two;
        for (int j = 0; j <= places; j++, fixed *= 5) {
            /* the other half of the fraction is about: */
            double other = period ? (double)fixed / hz : (double)fixed * hz;
            if (period ? fixed > (uint64_t)windows[1].vco_hi || other > N_MAX + 1 || other < 0.5
                       : fixed > N_MAX || other > windows[1].vco_hi + 1) continue;
            int rest;
            uint64_t v = period ? mul_div(fixed, want.den, want.num, &rest) : mul_div(fixed, want.num, want.den, &rest);
            for (int up = 1; up >= 0; up--) {
                step_t *s = &st[ns++];
                s->fixed = fixed;
                s->up = up;
                s->v = (period ? !up : up) ? v + 1 : rest ? v : v - 1;
                step_value(s, want, period, limit);
            }
        }
    }
    for (;;) {
        step_t *best = NULL;
        for (int i = 0; i < ns; i++) {
            step_t *s = &st[i];
            if (s->v && (!best || s->off < best->off || (s->off == best->off && s->up > best->up))) best = s;
        }
        if (!best || plat_tick_ms() - t0 > FIND_MS) return 0;
        if (freq_in_range(best->f) && gcd64(best->f.num, best->f.den) == 1) {     /* else another step has it */
            int n = find_both(best->f, out, max);
            if (n) { *actual = best->f; return n; }
        }
        if (period ? best->up : !best->up) best->v--; else best->v++;
        step_value(best, want, period, limit);
    }
}

static int find_near(freq_t want, plan_t *out, int max, freq_t *actual)
{
    const DWORD t0 = plat_tick_ms();
    int n = find_near_on(want, 0, t0, out, max, actual);
    /* the closest period of as many digits is often far away (17ns, 18ns): then the closest frequency */
    return n || decimal_places(want.den) >= 0 ? n : find_near_on(want, 1, t0, out, max, actual);
}

int plan_find(freq_t want, plan_t *out, int max, freq_t *actual)
{
    if (max < 1 || !want.den) return 0;
    want = freq_reduced(want.num, want.den);
    if (!freq_in_range(want)) return 0;
    *actual = want;
    int n = find_both(want, out, max);
    return n ? n : find_near(want, out, max, actual);
}

/* ---- Read-only ---- */

volatile LONG g_read_only;
static _Thread_local int g_ro_cmd;                     /* --read-only for one command of the app or of a tui */

static volatile int g_ro_web;                              /* it was switched on in the web app */

static int ro_on(void) { return g_read_only || g_ro_cmd; }

/* What a feature report may still do then: the LED, the receiver's messages, the query before a reading. All else
   changes the output, also a command that this program does not know. */
static int ro_blocks(const BYTE *report)
{
    return ro_on() && report[1] != CMD_BLINK && report[1] != CMD_UBX_MSG && report[1] != CMD_QUERY;
}

static void ro_say(void)
{
    int k = svc_kind();
    io_eprintf("Read-only: nothing was changed. %s\n",
               g_ro_cmd ? "Leave out --read-only to change the device." :
               k == 'S' && g_ro_web ? "Switch it off on the Settings page of the web app." :
               k == 'S' ? "The service was started so: take readonly=yes out of its configuration, or --read-only off its\n"
                          "command line, and restart it." :
               k == 'A' ? "Switch it off on the app's Settings page." :
               k == 'T' ? "tui was started with --read-only." : "Leave out --read-only to change the device.");
}

static int changes_device(const char *cmd)
{
    static const char *const names[] = { "set", "load", "output", "drive", "reg" };
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) if (!strcmp(cmd, names[i])) return 1;
    return 0;
}

/* ---- The question before output and drive ---- */

static int drive_index(const char *s)
{
    int ma;
    if (!int_arg(s, 0, 99, &ma)) for (int i = 0; i < 4; i++) if (drive_ma[i] == ma) return i;
    return -1;
}

static void change_question(const char *cmd, const char *arg, char *q, size_t n)
{
    int i = strcmp(cmd, "drive") ? 0 : drive_index(arg);
    if (!strcmp(cmd, "output")) snprintf(q, n, "Turn the output %s?", onoff(arg) ? "on" : "OFF");
    else snprintf(q, n, "Set the drive to %d mA (%+.1f dBm at 10 MHz)?", drive_ma[i], drive_dbm[i]);
}

/* 1 = go on. A script (standard input is no terminal) is not asked, and neither is a client from here: it has asked
   on its own side, or is an older one that does not ask. */
static int ask_change(const char *cmd, const char *arg, int yes)
{
    char q[120];
    if (yes || (g_ses && !g_app_job) || (!g_io.is_app && !plat_stdin_is_terminal())) return 1;
    change_question(cmd, arg, q, sizeof q);
    if (confirm(q, 0)) return 1;
    io_printf("Not changed.\n");
    return 0;
}

/* ---- Checking a write ---- */

/* Reads the settings back into *back and compares: a plan (or NULL), output and drive (or -1). 0 = as wanted, 1 = not,
   and why[] names the first difference; -1 = could not be read, which has been said. */
static int write_check(dev_t_ *d, const plan_t *want, int en, int drv, plan_t *back, char *why, size_t n)
{
    int e, v;
    if (read_config(d, back, &e, &v)) return -1;
    if (want) {
        const struct { const char *name; uint32_t want, got; } f[] = {
            { "the GPS reference", want->gps_hz, back->gps_hz }, { "N31", want->n31, back->n31 },
            { "N2_HS", want->n2_hs, back->n2_hs }, { "N2_LS", want->n2_ls, back->n2_ls },
            { "N1_HS", want->n1_hs, back->n1_hs }, { "NC1_LS", want->nc1_ls, back->nc1_ls },
            { "NC2_LS", want->nc2_ls, back->nc2_ls }, { "BWSEL", want->bw, back->bw } };
        for (size_t i = 0; i < sizeof f / sizeof f[0]; i++) if (f[i].want != f[i].got) {
            snprintf(why, n, "%s is %u instead of %u", f[i].name, f[i].got, f[i].want);
            return 1;
        }
    }
    if (en >= 0 && e != en) { snprintf(why, n, "the output is %s instead of %s", e ? "on" : "off", en ? "on" : "off"); return 1; }
    if (drv >= 0 && v != drv) { snprintf(why, n, "the drive is %d mA instead of %d mA", drive_ma[v], drive_ma[drv]); return 1; }
    return 0;
}

#define LOCK_WAIT_MS   30000
#define LOCK_STEADY_MS 2000              /* lock counts when it has been on so long, and not sooner after the write */
#define LOCK_SIGNAL_MS 4000              /* without lock and signal for so long: nothing to wait for */

/* Waits for the PLL after a new plan, which was written at tick written and mono_100ns() mono. The caller must not
   hold dev_lock(). done: "Written" or "Applied". Returns the exit code: 0, 1 = the device has gone, 3 = no lock. */
static int wait_lock(dev_t_ *d, DWORD written, long long mono, const char *done)
{
    int lost = 0, on = 0, signal = 0, any = 0;
    DWORD since = 0, said = 0, age;
    io_printf("Waiting for the PLL to lock, %d s at most.\n", LOCK_WAIT_MS / 1000);
    io_flush();
    break_on();
    while (running(0) && (age = plat_tick_ms() - written) < LOCK_WAIT_MS) {
        int r = input_read(d, 100);
        if (r < 0) { io_eprintf("Read error %lu - device unplugged?\n", plat_last_error()); return 1; }
        if (r && g_ses && ses_rx_mono() < mono) continue;              /* a report from before the write */
        age = plat_tick_ms() - written;
        if (r) {
            any = 1;
            signal = !(d->inbuf[2] & 1);
            if (d->inbuf[2] & 2) { on = 0; lost = 1; }
            else if (!on) { on = 1; since = age; }
        }
        if (on && age >= LOCK_STEADY_MS && age - since >= LOCK_STEADY_MS) {
            if (lost) io_printf("PLL locked again after %lu s.\n", (unsigned long)(since + 999) / 1000);
            else io_printf("The PLL is locked.\n");
            return 0;
        }
        if (!on && !signal && age >= LOCK_SIGNAL_MS) {
            io_printf(any ? "The lock could not be checked: there is no GPS signal.\n"
                          : "The lock could not be checked: the device sends no reports.\n");
            return 0;
        }
        if (age - said >= 10000) { said = age; io_printf("  %lu s: not locked yet\n", (unsigned long)age / 1000); io_flush(); }
    }
    if (plat_tick_ms() - written < LOCK_WAIT_MS) { io_printf("Stopped: the lock was not checked.\n"); return 0; }
    io_eprintf("%s and verified, but the PLL has not locked within %d s. See 'status', and check the plan with 'info'.\n",
               done, LOCK_WAIT_MS / 1000);
    return 3;
}

/* ---- The commands plan, plans, set, output and drive ---- */

#define PLANS_MAX 20

/* The first line about a search's result. nth: the number asked for, or 0. */
static void plan_head(freq_t want, freq_t act, const char *what, const plan_t *p)
{
    char w[64], a[64];
    freq_to_text(want, w, sizeof w);
    freq_to_text(act, a, sizeof a);
    if (freq_same(want, act)) {
        io_printf("%s for %s Hz", what, w);
        if (p) io_printf(" (%s VCO range)", p->pass == 1 ? "in-spec" : "extended");
        io_printf(":\n");
        return;
    }
    double off = freq_diff(act, want);
    io_printf("%s Hz is not available; closest is %s Hz, off by ", w, a);
    if (want.den == 1 && act.den == 1) io_printf("%+lld Hz", (long long)act.num - (long long)want.num);
    else io_printf("%+.4g Hz", off);
    off = off / freq_hz(want) * 1e9;
    io_printf(fabs(off) < 0.05 ? " (%.1g ppb):\n" : " (%.1f ppb):\n", off);        /* never 0.0 */
}

/* plan FREQ, set FREQ: nth 1..PLANS_MAX is a number from the list of "plans", 0 = not given, which is the first. */
static int cmd_plan(dev_t_ *d, const char *arg, int write, int yes, int nth, int no_wait)
{
    freq_t f, act;
    plan_t list[PLANS_MAX], back;
    char why[400], what[40];
    if (freq_check(arg, &f, why, sizeof why)) { io_eprintf("%s\n", why); return 2; }
    int n = plan_find(f, list, nth ? nth : 1, &act);
    if (!n) { freq_to_text(f, why, sizeof why); io_eprintf("No plan found near %s Hz.\n", why); return 1; }
    if (nth > n) {
        freq_to_text(act, why, sizeof why);
        io_eprintf("There %s for %s Hz; 'plans' lists them.\n", n == 1 ? "is only one plan" : "are fewer plans", why);
        return 2;
    }
    const plan_t p = list[nth ? nth - 1 : 0];
    snprintf(what, sizeof what, nth ? "Exact plan %d" : "Exact plan", nth);
    plan_head(f, act, what, &p);
    plan_print(&p);
    if (act.num / act.den < PUB_MIN || freq_diff(act, (freq_t){ PUB_MAX, 1 }) > 0)
        io_printf("Note: outside the published range of 400 Hz to 810 MHz.\n");
    if (!write) return 0;

    if (!confirm("Write this plan to the device?", yes)) { io_printf("Not written.\n"); return 1; }
    BYTE b[20];
    plan_encode(&p, b);
    dev_lock();                               /* the write and its check; also freed when the command ends */
    if (feat_set(d, b, sizeof b)) return 1;
    DWORD at = plat_tick_ms();
    long long mono = mono_100ns();
    plat_sleep_ms(50);
    int bad = write_check(d, &p, -1, -1, &back, why, sizeof why), en = 0, drv;
    if (bad > 0) {
        io_eprintf("Read-back does not match what was written: %s. It shows:\n", why);
        plan_print(&back);
    }
    if (bad) return 1;
    io_printf("Written and verified. Output is now %s Hz.\n", plan_hz_text(&back, why, sizeof why));
    if (no_wait) return 0;
    bad = read_config(d, &back, &en, &drv);
    dev_unlock();                             /* others must be able to read while this one waits */
    if (bad) return 1;
    if (!en) { io_printf("The lock could not be checked: the output is off.\n"); return 0; }
    return wait_lock(d, at, mono, "Written");
}

/* The plan in the device, without a word when there is none: from the program that has it open, else from the device
   itself. 1 = known. */
static int device_plan(const char *serial, int direct, plan_t *p)
{
    int en, drv, ok = 0;
    dev_t_ d;
    g_quiet = 1;
    plat_conn_t *c;
    int r = g_ses || direct ? 0 : plat_ctl_connect(&c, g_sim);
    if (r) {                                           /* somebody has a device open */
        if (r == 1) plat_conn_close(c);
        sub_t *s = r == 1 ? sub_open(serial) : NULL;
        sub_event_t e;
        r = 0;
        for (DWORD t0 = plat_tick_ms(); s && !ok && r >= 0 && plat_tick_ms() - t0 < 3000; ) {
            r = sub_next(s, &e, 100);
            if (r == 1 && e.type == SUB_CONFIG) { *p = e.plan; ok = 1; }
            if (r == 1 && e.type == SUB_HISTORY) free(e.data);
        }
        sub_close(s);
        if (ok || !s || !serial || r != SUB_END) { g_quiet = 0; return ok; }     /* else it may have another one */
    }
    devinfo_t list[16];
    int n = g_ses ? 1 : enum_devices(list, 16);
    if (n && (n == 1 || serial) && !dev_open(&d, serial)) {
        ok = !read_config(&d, p, &en, &drv);
        dev_close(&d);
    }
    g_quiet = 0;
    return ok;
}

static int cmd_plans(const char *arg, int count, const char *serial, int direct)
{
    freq_t f, act;
    plan_t list[PLANS_MAX], dev;
    char why[400], c[4][32];
    if (freq_check(arg, &f, why, sizeof why)) { io_eprintf("%s\n", why); return 2; }
    int n = plan_find(f, list, count, &act), have, shown = 0;
    if (!n) { freq_to_text(f, why, sizeof why); io_eprintf("No plan found near %s Hz.\n", why); return 1; }
    have = device_plan(serial, direct, &dev);
    plan_head(f, act, n == 1 ? "The best plan" : "The best plans", NULL);
    io_printf("  No  %-14s %-13s %-13s %-14s %s\n", "GPS reference", "N2", "N1", "Fosc", "VCO range");
    for (int i = 0; i < n; i++) {
        const plan_t *p = &list[i];
        int same = have && plan_same(p, &dev);
        shown |= same;
        snprintf(c[0], sizeof c[0], "%u Hz", p->gps_hz);
        snprintf(c[1], sizeof c[1], "%u x %u", p->n2_hs, p->n2_ls);
        snprintf(c[2], sizeof c[2], "%u x %u", p->n1_hs, p->nc1_ls);
        snprintf(c[3], sizeof c[3], "%.6f GHz", plan_fosc(p) / 1e9);
        io_printf("%c %2d  %-14s %-13s %-13s %-14s %s\n", same ? '*' : ' ', i + 1, c[0], c[1], c[2], c[3],
                  p->pass == 1 ? "in-spec" : "extended");
    }
    if (shown) io_printf("* is the plan in the device.\n");
    else if (have && freq_same(plan_freq(&dev), act)) {
        io_printf("The device makes this frequency with a plan that is not in this list:\n");
        plan_print(&dev);
    }
    io_printf("'set %s --plan N' writes plan N.\n", arg);
    return 0;
}

static int cmd_output(dev_t_ *d, const char *arg, int yes)
{
    BYTE b[2] = { CMD_OUTPUT_EN, (BYTE)onoff(arg) };
    plan_t p;
    int en, drv;
    if (!ask_change("output", arg, yes)) return 1;
    dev_lock();                               /* the write and its check */
    if (feat_set(d, b, 2) || read_config(d, &p, &en, &drv)) return 1;
    if (en != b[1]) { io_eprintf("Read-back shows the output still %s.\n", en ? "on" : "off"); return 1; }
    io_printf("Output %s, verified.\n", en ? "on" : "off");
    return 0;
}

static int cmd_drive(dev_t_ *d, const char *arg, int yes)
{
    int idx = drive_index(arg), en, drv;
    BYTE b[2] = { CMD_DRIVE, (BYTE)idx };
    plan_t p;
    if (!ask_change("drive", arg, yes)) return 1;
    dev_lock();
    if (feat_set(d, b, 2) || read_config(d, &p, &en, &drv)) return 1;
    if (drv != idx) { io_eprintf("Read-back shows the drive at %d mA.\n", drive_ma[drv]); return 1; }
    io_printf("Drive %d mA: %+.1f dBm at 10 MHz (vendor figure).\n", drive_ma[idx], drive_dbm[idx]);
    return 0;
}

/* ---- Output off after a long loss of lock ---- */

#define LOCKOFF_GAP_MS 5000              /* no report for so long: nobody knows what the PLL did meanwhile */

/* A minute; GPSDO_SIM_MINUTE=SECONDS makes it shorter for tests on the simulator. */
static DWORD lockoff_minute_ms(void)
{
    const char *e = g_sim ? getenv("GPSDO_SIM_MINUTE") : NULL;
    return e && atoi(e) > 0 && atoi(e) < 60 ? (DWORD)atoi(e) * 1000 : 60000;
}

int lockoff_update(lockoff_t *s, int flags, DWORD now, int minutes)
{
    int gap = s->started && now - s->last > LOCKOFF_GAP_MS;
    s->started = 1;
    s->last = now;
    if (minutes <= 0) { s->out = s->fired = 0; return 0; }
    if (!(flags & 2)) { s->armed = 1; s->out = s->fired = 0; return 0; }
    if (!s->armed || s->fired) return 0;
    if (!s->out || gap) { s->out = 1; s->since = now; }
    if (now - s->since < (DWORD)minutes * lockoff_minute_ms()) return 0;
    return s->fired = 1;
}

int lockoff_arg(const char *s, int *minutes)
{
    int on = strcmp(s, "1") ? yes_or_no(s) : -1;       /* 1 is a minute here */
    if (on < 0) return int_arg(s, LOCKOFF_MIN, LOCKOFF_MAX, minutes);
    *minutes = on ? LOCKOFF_DEFAULT : 0;
    return 0;
}

/* ---- The user's own frequency buttons ---- */

/* The text up to an unescaped end character or the end, copied to t (cut to n). Returns where it stopped. */
static const char *fav_part(const char *s, const char *ends, char *t, size_t n)
{
    size_t k = 0;
    for (; *s && !strchr(ends, *s); s++) {
        if (*s == '\\' && s[1]) s++;
        if (k + 1 < n) t[k++] = *s;
    }
    t[k] = 0;
    return s;
}

/* The number of characters, or -1 when it is not UTF-8 (a damaged setting; GTK shows no such text). */
static int utf8_len(const char *s)
{
    int n = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; n++) {
        int more = *p < 0x80 ? 0 : *p >= 0xC2 && *p < 0xE0 ? 1 : (*p & 0xF0) == 0xE0 ? 2 : *p >= 0xF0 && *p < 0xF5 ? 3 : -1;
        if (more < 0 || (*p == 0xE0 && p[1] < 0xA0) || (*p == 0xED && p[1] > 0x9F) || (*p == 0xF0 && p[1] < 0x90) || (*p == 0xF4 && p[1] > 0x8F)) return -1;
        for (p++; more; more--) if ((*p++ & 0xC0) != 0x80) return -1;      /* the end of the text is caught here */
    }
    return n;
}

int fav_ok(const fav_t *f, char *why, size_t n)
{
    freq_t v;
    for (const char *p = f->name; *p; p++)
        if ((unsigned char)*p < 0x20 || *p == 0x7F || utf8_len(f->name) < 0) { snprintf(why, n, "The name has a character that cannot be shown."); return 0; }
    if (!f->name[strspn(f->name, " ")]) { snprintf(why, n, "The button needs a name."); return 0; }
    if (utf8_len(f->name) > FAV_NAME) { snprintf(why, n, "The name is too long: %d characters at most.", FAV_NAME); return 0; }
    return !freq_check(f->freq, &v, why, n);
}

int favs_parse(const char *s, fav_t *out)
{
    int n = 0;
    while (s && *s && n < FAV_MAX) {
        fav_t f;
        char why[400], freq[sizeof f.freq + 8] = "";
        memset(&f, 0, sizeof f);
        s = fav_part(s, "|;", f.name, sizeof f.name);
        if (*s == '|') s = fav_part(s + 1, ";", freq, sizeof freq);
        if (*s) s++;
        char *q = trim(freq);
        if (strlen(q) >= sizeof f.freq) continue;
        strcpy(f.freq, q);
        if (fav_ok(&f, why, sizeof why)) out[n++] = f;                 /* a damaged one is left out, the others stay */
    }
    return n;
}

int favs_text(const fav_t *f, int count, char *out, size_t n)
{
    size_t k = 0;
    if (!n) return -1;
    for (int i = 0; i < count; i++)
        for (int part = 0; part < 2; part++) {
            for (const char *p = part ? f[i].freq : f[i].name; *p; p++) {
                if (strchr("\\|;", *p)) { if (k + 1 < n) out[k] = '\\'; k++; }
                if (k + 1 < n) out[k] = *p;
                k++;
            }
            if (!part || i + 1 < count) { if (k + 1 < n) out[k] = part ? ';' : '|'; k++; }
        }
    if (k >= n) { out[0] = 0; return -1; }
    out[k] = 0;
    return 0;
}
