/*
 * lbe-mini-gpsdo-control-core - the portable core of LBE-Mini GPSDO Control (CLI and app)
 * Version: MINIGPS_VERSION in lbe-mini-gpsdo-control-core.h
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../license.txt)
 *
 * Protocol reverse-engineered from "mini GPS Clock Configuration" v1.10
 * for interoperability. USB HID, VID 0x1DD2 / PID 0x2211.
 *
 * Everything the CLI does except main(): device, frequency plans, UBX and NMEA, simulator, servers,
 * alerts and every command, run through cli_main(). The CLI (../cli/lbe-mini-gpsdo-control-cli.c)
 * and the app (../gui/lbe-mini-gpsdo-control.c) link this file; what they use is declared in
 * lbe-mini-gpsdo-control-core.h, everything else is static.
 *
 * Console output and the confirm question go through the lbe_io_t hooks (lbe_set_io()); the
 * defaults are stdout, stderr and stdin. Real files (CSV logs, profiles, report input) are
 * read and written directly.
 *
 * Built as part of the CLI and of the app (see the build lines at the top of those files).
 * Everything that talks to the operating system goes through ../plat/plat.h (Windows: ../plat/plat-win.c,
 * Linux: ../plat/plat-linux.c, built by ../makefile.linux).
 * The service ("serve") and its control channel are in lbe-mini-gpsdo-control-service.c, the "tui" command in
 * lbe-mini-gpsdo-control-tui.c; this file includes both.
 * This file uses no Win32 call itself; to check, compile it without any Windows header:
 *   gcc -DLBE_STRICT -fsyntax-only -Wall -Wextra -I.. lbe-mini-gpsdo-control-core.c
 */
#include "../core/compat.h"
#include "../plat/plat.h"
#include "lbe-mini-gpsdo-control-core.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <limits.h>
#include <ctype.h>

/* MINIGPS_VERSION, MINIGPS_RELEASED and MINIGPS_PLATFORM are in lbe-mini-gpsdo-control-core.h */
#define MINIGPS_NOTICE "Copyright (C) 2026 Martin Niec, Stratuo - www.stratuo.com\n" \
                       "BSD 3-Clause License"

#define LB_VID 0x1DD2
#define LB_PID 0x2211

/* Feature-report command codes (byte 1 of the report) */
enum {
    CMD_OUTPUT_EN = 0x01,
    CMD_BLINK     = 0x02,
    CMD_DRIVE     = 0x03,
    CMD_SET_PLAN  = 0x04,
    CMD_WRITE_REG = 0x05,
    CMD_UBX_MSG   = 0x08,
    CMD_QUERY     = 0x0A
};

const int drive_ma[4] = { 8, 16, 24, 32 };
/* Leo Bodnar's published output power per drive setting, measured at 10 MHz */
const double drive_dbm[4] = { 6.4, 9.0, 9.9, 10.3 };

/* Simulated device (--sim or GPSDO_SIM=1): no hardware needed */
int g_sim;
static void sim_feature_set(const BYTE *buf);
static void sim_feature_get(BYTE *buf);
static void sim_input_report(BYTE *buf, int len);
static int  sim_away(void);
static void sim_choose(int unit);

/* A thread of "serve" that runs one command for a client or for the service itself; NULL everywhere else.
   See lbe-mini-gpsdo-control-service.c, which holds these functions. */
static _Thread_local session_t *g_ses;
static _Thread_local int g_app_job;      /* a command of the app's own terminal: it prints and asks as without a session */
static int   ses_print(int kind, const char *fmt, va_list ap);
static char *ses_ask(char *buf, int n);
static void  ses_flush(void);
static int   ses_open(dev_t_ *d);
static int   ses_feature(int set, BYTE *buf, int len, unsigned long *err);
static int   ses_input(dev_t_ *d, DWORD ms);
static int   ses_ubx_enable(dev_t_ *d, int id, int rate);
static long long ses_rx_mono(void);
static int   ses_ended(void);
static int   ses_remote(void);
static int   ses_web(void);              /* one of them: a command of the web app, see lbe-mini-gpsdo-control-webrun.c */
static int   ses_file(const char *text);
static void  ses_beep(void);
static void  ses_lock(int on);
static int   svc_kind(void);             /* who has the device here: 'S', 'A', 'T', or 0 */
static int   yes_or_no(const char *v);

/* In lbe-mini-gpsdo-control-output.c */
static int   ro_blocks(const BYTE *report);
static void  ro_say(void);
static const char *plan_hz_text(const plan_t *p, char *t, size_t n);
static int   plan_places(const plan_t *p);
static int   freq_number(const char *s, freq_t *out, int *period);
static int   freq_in_range(freq_t f);
static int   write_check(dev_t_ *d, const plan_t *want, int en, int drv, plan_t *back, char *why, size_t n);
static int   wait_lock(dev_t_ *d, DWORD written, long long mono, const char *done);
#define ERR_READ_ONLY 0x4C424552ul       /* plat_last_error() of a report that ro_blocks() has stopped */
static _Thread_local int g_quiet;        /* no error messages: a look that may fail */

/* Keeps the settings to this session until it unlocks or its command ends; nothing to do outside the service. */
static void dev_lock(void)   { if (g_ses) ses_lock(1); }
static void dev_unlock(void) { if (g_ses) ses_lock(0); }

/* In lbe-mini-gpsdo-control-survey.c */
static int ant_keep(const char *name, int seconds, double four, double used, double received);
static int status_more(const status_t *s, int sat, char *o, int k, int n);
/* In lbe-mini-gpsdo-control-webset.c: the service's own servers say how they stand, for the web app. Nothing elsewhere. */
static void part_programs(int ubx, nmea_server_t *s);          /* NULL: closed; drops the programs that the web app disconnects */
static void part_requests(int ntp, int up, long requests);     /* up: 0 closed, 1 open, 2 with GPS time */
static int  ses_has_profile(void);

static int web_wanted(const char *req);
static const char *web_page_text(void);
static const char *web_policy(void);

/* ------------------------------------------------------------------ */
/* Console output and input (lbe_io_t hooks)                            */
/* ------------------------------------------------------------------ */

static int  std_out(const char *fmt, va_list ap)  { return vprintf(fmt, ap); }
static int  std_err(const char *fmt, va_list ap)  { return vfprintf(stderr, fmt, ap); }
static char *std_read_line(char *buf, int n)      { return fgets(buf, n, stdin); }
static void std_flush(void)                       { fflush(stdout); }

static lbe_io_t g_io = { std_out, std_err, std_read_line, std_flush, 0 };

void lbe_set_io(const lbe_io_t *io)
{
    lbe_io_t d = { std_out, std_err, std_read_line, std_flush, 0 };
    if (io) {
        if (io->out) d.out = io->out;
        if (io->err) d.err = io->err;
        if (io->read_line) d.read_line = io->read_line;
        if (io->flush) d.flush = io->flush;
        d.is_app = io->is_app;
    }
    g_io = d;
}

LBE_PRINTF(1, 2) static int io_printf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = g_ses && !g_app_job ? ses_print('O', fmt, ap) : g_io.out(fmt, ap);
    va_end(ap);
    return n;
}

LBE_PRINTF(1, 2) static int io_eprintf(const char *fmt, ...)
{
    va_list ap;
    if (g_quiet) return 0;
    va_start(ap, fmt);
    int n = g_ses && !g_app_job ? ses_print('E', fmt, ap) : g_io.err(fmt, ap);
    va_end(ap);
    return n;
}

static int   io_puts(const char *s)               { return io_printf("%s\n", s); }
static void  io_flush(void)                       { if (g_ses && !g_app_job) ses_flush(); else g_io.flush(); }
static char *io_read_line(char *buf, int n)       { return g_ses && !g_app_job ? ses_ask(buf, n) : g_io.read_line(buf, n); }

/* ------------------------------------------------------------------ */
/* Texts that differ between the systems                                */
/* ------------------------------------------------------------------ */

#ifdef _WIN32

#define SET_FEATURE_NAME "HidD_SetFeature"
#define GET_FEATURE_NAME "HidD_GetFeature"
#define GET_SIZES_NAME   "HidD_GetPreparsedData"
#define EVENT_SOURCE     "LBE-Mini GPSDO Control"
#define EVENT_LOG_HELP   "--event-log (Windows Event Log)"

static void open_error(void)
{
    io_eprintf("Cannot open device (error %lu). Is the configuration app running?\n", plat_last_error());
}

static void no_device(int to_err)
{
    if (to_err) io_eprintf("No mini GPS reference found (USB 1DD2:2211).\n");
    else io_printf("No mini GPS reference connected.\n");
}

/* A port that cannot be opened for a good reason; 0 = nothing special, the usual text does. */
static int port_denied(char *t, size_t n, int port) { (void)t; (void)n; (void)port; return 0; }

#else

#include <errno.h>

#define SET_FEATURE_NAME "Sending a command to the device"
#define GET_FEATURE_NAME "Reading the device's settings"
#define GET_SIZES_NAME   "Reading the device's report sizes"
#define EVENT_SOURCE     "lbe-mini-gpsdo-control"
#define EVENT_LOG_HELP   "--syslog (system log; --event-log is the same)"

static void open_error(void)
{
    unsigned long err = plat_last_error();
    io_eprintf("Cannot open device (error %lu: %s).\n", err, strerror((int)err));
    if (err == EACCES || err == EPERM)
        io_eprintf("Your account may not use it. Check with 'id' that you are in the group plugdev; if not:\n"
                   "sudo usermod -aG plugdev USER, then log in again. If you are, the udev rule 70-lbe-mini.rules may be\n"
                   "missing: the Debian package and 'make install' bring it. Then plug the device in again.\n");
}

static void no_device(int to_err)
{
    const char *why = plat_hid_unavailable();
    if (why) io_eprintf("%s\n", why);
    else if (to_err) io_eprintf("No mini GPS reference found (USB 1DD2:2211).\n");
    else io_printf("No mini GPS reference connected.\n");
}

/* Call right after the port could not be opened: it goes by plat_sock_error(). */
static int port_denied(char *t, size_t n, int port)
{
    if (port >= 1024 || (plat_sock_error() != EACCES && plat_sock_error() != EPERM)) return 0;
    snprintf(t, n, "No permission to use port %d: ports below 1024 need root or the capability cap_net_bind_service.\n"
                   "Choose a port from 1024 up with -p, or run: sudo setcap cap_net_bind_service=+ep PROGRAM", port);
    return 1;
}

#endif

/* The message for a TCP server that cannot start; server is the app's name for it. */
static void listen_error(int port, const char *server)
{
    char t[320];
    if (port_denied(t, sizeof t, port)) io_eprintf("%s\n", t);
    else io_eprintf("Cannot listen on port %d. Is another program, or the app's %s server, using it?\n", port, server);
}

/* ------------------------------------------------------------------ */
/* Device handling                                                      */
/* ------------------------------------------------------------------ */

int enum_devices(devinfo_t *out, int max)
{
    if (g_sim) {
        if (getenv("GPSDO_SIM_GONE") && sim_away() == 2) return 0;
        const char *gone = getenv("GPSDO_SIM_UNPLUGGED");      /* for tests: no device while this file exists, or not the ones it names */
        char away[100] = "";
        FILE *f = gone && *gone ? fopen(gone, "r") : NULL;
        if (f) { away[fread(away, 1, sizeof away - 1, f)] = 0; fclose(f); if (!strstr(away, "SIM")) return 0; }
        const char *many = getenv("GPSDO_SIM_DEVICES");        /* 1 to 4: SIM0001, SIM0002, ... */
        int all = many ? atoi(many) : 1, n = 0;
        for (int i = 1; i <= (all < 1 ? 1 : all > 4 ? 4 : all) && n < max; i++) {
            char serial[16];
            snprintf(serial, sizeof serial, "SIM%04d", i);
            if (strstr(away, serial)) continue;
            memset(&out[n], 0, sizeof *out);
            strcpy(out[n].path, "simulated");
            strcpy(out[n].serial, serial);
            strcpy(out[n].product, "mini GPS reference (simulated)");
            out[n++].version = 0x0117;
        }
        return n;
    }
    return plat_hid_enum(LB_VID, LB_PID, out, max);
}

int dev_open(dev_t_ *d, const char *want_serial)
{
    if (g_ses) return ses_open(d);
    devinfo_t list[16];
    int n = enum_devices(list, 16);
    if (n == 0) { no_device(1); return -1; }

    int pick = -1;
    if (want_serial) {
        for (int i = 0; i < n; i++)
            if (strcasecmp(list[i].serial, want_serial) == 0) pick = i;
        if (pick < 0) { io_eprintf("No device with serial '%s'.\n", want_serial); return -1; }
    } else if (n > 1) {
        io_eprintf("%d devices connected; choose one with -s SERIAL (see 'lbe-mini-gpsdo-control-cli list').\n", n);
        return -1;
    } else pick = 0;

    memset(d, 0, sizeof *d);
    d->info = list[pick];
    if (g_sim) {
        sim_choose(atoi(d->info.serial + 3));
        d->in_len = d->feat_len = 64;
        d->inbuf = calloc(1, 64);
        return 0;
    }
    int err = plat_hid_open(d->info.path, &d->hid, &d->in_len, &d->feat_len);
    if (err == PLAT_HID_OPEN_FAILED) {
        open_error();
        return -1;
    }
    if (err) {
        io_eprintf(GET_SIZES_NAME " failed.\n");
        return -1;
    }
    d->inbuf = calloc(1, d->in_len ? d->in_len : 64);
    return 0;
}

void dev_close(dev_t_ *d)
{
    plat_hid_close(d->hid);
    d->hid = NULL;
    free(d->inbuf);
}

#define SET_TRIES 5

/* Sends (set) or reads the feature report in buf, d->feat_len bytes. 0 = done. */
static int feat_raw(dev_t_ *d, int set, BYTE *buf)
{
    if (set && ro_blocks(buf)) { plat_set_last_error(ERR_READ_ONLY); return -1; }
    if (!d->hid) { if (set) sim_feature_set(buf); else sim_feature_get(buf); return 0; }
    /* A real clock has rejected a command (error 31) that it accepted when sent again,
       so it is tried a few times (plat_hid_set_feature waits between tries). */
    return set ? plat_hid_set_feature(d->hid, buf, d->feat_len, SET_TRIES) : plat_hid_get_feature(d->hid, buf, d->feat_len);
}

static void event_setting(const BYTE *payload, int len);     /* into the event log, lbe-mini-gpsdo-control-events.c */

static int feat_set(dev_t_ *d, const BYTE *payload, int len)
{
    BYTE buf[256] = { 0 };
    if (len > d->feat_len - 1 || d->feat_len > sizeof buf) return -1;
    memcpy(buf + 1, payload, len);          /* buf[0] = report ID 0 */
    if (ro_blocks(buf)) { ro_say(); return -1; }       /* here for a session's own --read-only, in feat_raw() for all */
    unsigned long err;
    if (g_ses ? ses_feature(1, buf, d->feat_len, &err) : feat_raw(d, 1, buf)) {
        if (!g_ses) err = plat_last_error();
        if (err == ERR_READ_ONLY) ro_say();
        else if (!g_ses || err) io_eprintf(SET_FEATURE_NAME " failed (error %lu).\n", err);
        return -1;
    }
    event_setting(payload, len);
    return 0;
}

/* buf holds 256 bytes, like the one in feat_set */
static int feat_get(dev_t_ *d, BYTE *buf)
{
    if (d->feat_len > 256) return -1;
    memset(buf, 0, d->feat_len);
    unsigned long err;
    if (g_ses ? ses_feature(0, buf, d->feat_len, &err) : feat_raw(d, 0, buf)) {
        if (!g_ses) err = plat_last_error();
        if (!g_ses || err) io_eprintf(GET_FEATURE_NAME " failed (error %lu).\n", err);
        return -1;
    }
    return 0;
}

/* Wait up to ms for one input report. 1 = got one, 0 = timeout, -1 = error.
   A pending read is kept across calls instead of being reissued. */
static int sim_gone(void);

int input_read(dev_t_ *d, DWORD ms)
{
    if (g_ses) return ses_input(d, ms);
    if (!d->hid) {                            /* the simulator sends a report every 100 ms */
        plat_sleep_ms(ms < 100 ? ms : 100);
        if (sim_gone()) return -1;
        sim_input_report(d->inbuf, d->in_len);
        return 1;
    }
    return plat_hid_read(d->hid, d->inbuf, d->in_len, ms);
}

/* ------------------------------------------------------------------ */
/* Frequency plan                                                       */
/* ------------------------------------------------------------------ */

static double plan_f3(const plan_t *p)   { return (double)p->gps_hz / p->n31; }
double plan_fosc(const plan_t *p) { return plan_f3(p) * p->n2_hs * p->n2_ls; }
double plan_fout(const plan_t *p) { return plan_fosc(p) / ((double)p->n1_hs * p->nc1_ls); }

static void plan_decode(const BYTE *b, plan_t *p, int *enabled, int *drive)
{
    /* GetFeature layout: [1] flags, [2] drive, [3..5] GPS Hz, [6..8] N31-1,
       [9] N2_HS-4, [10..12] N2_LS-1, [13] N1_HS-4, [14..16] NC1_LS-1,
       [17..19] NC2_LS-1, [21] BWSEL */
#define U24(o) ((uint32_t)b[o] | (uint32_t)b[(o)+1] << 8 | (uint32_t)b[(o)+2] << 16)
    *enabled  = b[1] & 1;
    *drive    = b[2] > 3 ? 3 : b[2];
    p->gps_hz = U24(3);
    p->n31    = U24(6) + 1;
    p->n2_hs  = b[9] + 4;
    p->n2_ls  = U24(10) + 1;
    p->n1_hs  = b[13] + 4;
    p->nc1_ls = U24(14) + 1;
    p->nc2_ls = U24(17) + 1;
    p->bw     = b[21];
    p->pass   = 0;
#undef U24
}

static void plan_encode(const plan_t *p, BYTE *b /* 20 bytes, b[0] = command */)
{
#define P24(o, v) do { b[o] = (v) & 0xFF; b[(o)+1] = ((v) >> 8) & 0xFF; b[(o)+2] = ((v) >> 16) & 0xFF; } while (0)
    memset(b, 0, 20);
    b[0] = CMD_SET_PLAN;
    P24(1, p->gps_hz);
    P24(4, p->n31 - 1);
    b[7] = p->n2_hs - 4;
    P24(8, p->n2_ls - 1);
    b[11] = p->n1_hs - 4;
    P24(12, p->nc1_ls - 1);
    P24(15, p->nc2_ls - 1);
    b[19] = p->bw;
#undef P24
}

static void plan_print(const plan_t *p)
{
    io_printf("  GPS reference  %u Hz   (N31 = %u, f3 = %.3f Hz)\n", p->gps_hz, p->n31, plan_f3(p));
    io_printf("  Feedback  N2   %u x %u   ->  Fosc = %.6f GHz\n", p->n2_hs, p->n2_ls, plan_fosc(p) / 1e9);
    io_printf("  Output    N1   %u x %u   (NC2_LS = %u)\n", p->n1_hs, p->nc1_ls, p->nc2_ls);
    io_printf("  BWSEL          %u\n", p->bw);
    char hz[64];
    io_printf("  Output         %s Hz\n", plan_hz_text(p, hz, sizeof hz));
}

/* Search limits taken from the original application. */
typedef struct { double vco_lo, vco_hi; uint32_t gps_lo, gps_hi; } window_t;
static const window_t windows[2] = {
    { 4.85e9, 5.67e9, 50000, 990000 },   /* pass 1: Si5328 data-sheet VCO range */
    { 4.20e9, 6.50e9, 20000, 2000000 },  /* pass 2: extended range, used as fallback */
};
#define HS_MIN 4
#define HS_MAX 11
#define LS_MAX (1u << 20)
#define N_MAX  ((uint64_t)HS_MAX * LS_MAX)

static uint64_t gcd64(uint64_t a, uint64_t b) { while (b) { uint64_t t = a % b; a = b; b = t; } return a; }

/* Split n into hs * ls with hs in 4..11 and ls even, ls <= 2^20. Prefers the largest hs. */
static int split_hs_ls(uint64_t n, uint32_t *hs, uint32_t *ls)
{
    for (uint32_t h = HS_MAX; h >= HS_MIN; h--) {
        if (n % h) continue;
        uint64_t l = n / h;
        if (l >= 2 && l <= LS_MAX && (l & 1) == 0) { *hs = h; *ls = (uint32_t)l; return 1; }
    }
    return 0;
}

/*
 * Decide which of two exact plans is better for output quality.
 * Return nonzero if a should be preferred over b.
 */
static int plan_better(const plan_t *a, const plan_t *b)
{
    /* the highest GPS reference frequency wins */
    return a->gps_hz > b->gps_hz;
}

/* Go through every exact plan for f_out in one window and keep the best in *best. Returns 0 if there is none.
   10 MHz alone has hundreds of plans, so none may be left out before plan_better() has seen it. */
static int find_exact(uint32_t fout, int pass, plan_t *best)
{
    int found = 0;
    const window_t *w = &windows[pass - 1];
    uint32_t divs[1536];
    int nd = 0;
    for (uint32_t i = 1; (uint64_t)i * i <= fout && nd < 1534; i++)
        if (fout % i == 0) { divs[nd++] = i; if (i != fout / i) divs[nd++] = fout / i; }

    for (int k = 0; k < nd; k++) {
        uint64_t dv = divs[k];               /* dv = gcd(fout, gps)        */
        uint64_t a = fout / dv;              /* N2 = a * m                 */
        if (a > N_MAX) continue;
        uint32_t g0 = (uint32_t)(((w->gps_lo + dv - 1) / dv) * dv);
        for (uint64_t g = g0; g <= w->gps_hi; g += dv) {
            if (gcd64(fout, g) != dv) continue;
            uint64_t b = g / dv;             /* N1 = b * m  (fout * N1 = g * N2) */
            uint64_t ga = g * a;             /* Fosc = g * a * m           */
            uint64_t m_lo = (uint64_t)((w->vco_lo + ga - 1) / ga), m_hi = (uint64_t)(w->vco_hi / ga);
            for (uint64_t m = m_lo; m <= m_hi; m++) {
                if (a * m > N_MAX || b * m > N_MAX) break;
                plan_t p = { .gps_hz = (uint32_t)g, .n31 = 1, .bw = 9, .pass = pass };
                if (!split_hs_ls(a * m, &p.n2_hs, &p.n2_ls)) continue;
                if (!split_hs_ls(b * m, &p.n1_hs, &p.nc1_ls)) continue;
                p.nc2_ls = p.nc1_ls;
                if (!found || plan_better(&p, best)) *best = p;
                found = 1;
                break;                       /* one plan per reference frequency is enough */
            }
        }
    }
    return found;
}

/* Best plan for f_out; if none is exact, the nearest integer frequency that has one. */
int plan_search(uint32_t fout, plan_t *best, uint32_t *actual)
{
    uint32_t max_delta = fout / 1000 + 1000;     /* give up beyond 0.1 % */
    for (uint32_t delta = 0; delta <= max_delta; delta++) {
        for (int sign = 0; sign < (delta ? 2 : 1); sign++) {
            int64_t f = sign ? (int64_t)fout - delta : (int64_t)fout + delta;
            if (f < FOUT_MIN || f > FOUT_MAX) continue;
            for (int pass = 1; pass <= 2; pass++) {
                if (!find_exact((uint32_t)f, pass, best)) continue;
                *actual = (uint32_t)f;
                return 0;
            }
        }
    }
    return -1;
}

/* ------------------------------------------------------------------ */
/* UBX stream decoding                                                  */
/* ------------------------------------------------------------------ */

/* The PC's steady counter in 100 ns units; unlike the PC's time of day it never jumps. */
long long mono_100ns(void)
{
    return plat_mono_100ns();
}

#define NTP_1900 94354848000000000LL               /* 1900-01-01 in plat_utc_100ns() units (a FILETIME) */

/* The moment the latest NAV-PVT describes, in 100 ns since 1900, including its part of a second.
   Returns 0 if the fields do not make a date and time. */
static int pvt_utc(const gpsstate_t *g, long long *utc)
{
    plat_tm_t st = { 0 };
    int64_t ft;
    st.year = (uint16_t)g->year; st.mon = (uint16_t)g->mon; st.day = (uint16_t)g->day;
    st.hour = (uint16_t)g->hh; st.min = (uint16_t)g->mm; st.sec = (uint16_t)g->ss;
    if (!plat_tm_to_100ns(&st, &ft)) return 0;
    *utc = (long long)ft - NTP_1900 + g->nano / 100;
    return 1;
}

/* sys is the usual one-letter code: G GPS, R GLONASS, E Galileo, B BeiDou, S SBAS, J QZSS. */
static void sky_add(gpsstate_t *g, char sys, int id, int el, int az, int cno, int used)
{
    if (el < 0 || el > 90 || az < 0 || az > 360 || (!el && !az && !cno)) return;   /* position unknown */
    if (g->nsky >= (int)(sizeof g->sky / sizeof g->sky[0])) return;
    int i = g->nsky++;
    g->sky[i].sys = sys; g->sky[i].id = id; g->sky[i].el = el; g->sky[i].az = az;
    g->sky[i].cno = cno; g->sky[i].used = used;
}

/* NAV-SVINFO has one number range for all systems. */
static char svinfo_system(int sv, int *id)
{
    *id = sv;
    if (sv >= 1 && sv <= 32)    return 'G';
    if (sv >= 65 && sv <= 96)   { *id = sv - 64;  return 'R'; }
    if (sv >= 120 && sv <= 158) return 'S';
    if (sv >= 159 && sv <= 163) { *id = sv - 158; return 'B'; }
    if (sv >= 193 && sv <= 197) { *id = sv - 192; return 'J'; }
    if (sv >= 211 && sv <= 246) { *id = sv - 210; return 'E'; }
    return '?';
}

static int32_t  le32(const BYTE *p) { return (int32_t)(p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24); }
static uint16_t le16(const BYTE *p) { return (uint16_t)(p[0] | p[1] << 8); }

static void ubx_message(int cls, int id, const BYTE *p, int len, gpsstate_t *g)
{
    if (cls != 0x01) return;
    if (id == 0x07 && len >= 84) {                         /* NAV-PVT */
        g->have_pvt = 1;
        g->pvt_tick = plat_tick_ms();
        g->pvt_mono = g_ses ? ses_rx_mono() : mono_100ns();
        g->nano = le32(p + 16);
        g->tacc_ns = (uint32_t)le32(p + 12);
        g->year = le16(p + 4); g->mon = p[6]; g->day = p[7];
        g->hh = p[8]; g->mm = p[9]; g->ss = p[10];
        g->valid = p[11];
        g->fix = p[20]; g->num_sv = p[23];
        g->lon = le32(p + 24) * 1e-7; g->lat = le32(p + 28) * 1e-7;
        g->alt = le32(p + 36) / 1000.0;
        g->fix_ok = p[21] & 1;
        g->height = le32(p + 32) / 1000.0;
        g->speed = le32(p + 60) / 1000.0;
        g->course = le32(p + 64) * 1e-5;
    } else if (id == 0x04 && len >= 18) {                  /* NAV-DOP */
        g->dop_tick = plat_tick_ms();
        g->pdop = le16(p + 6) / 100.0;
        g->vdop = le16(p + 10) / 100.0;
        g->hdop = le16(p + 12) / 100.0;
    } else if (id == LEAP_MSG && len >= 24) {              /* NAV-TIMELS */
        g->have_leap = 1;
        g->leap_tick = plat_tick_ms();
        g->leap_now = (signed char)p[9]; g->leap_change = (signed char)p[11];
        g->leap_in_s = le32(p + 12);
        g->leap_valid = p[23] & 3;
    } else if (id == 0x22 && len >= 20) {                  /* NAV-CLOCK */
        g->have_clk = 1;
        g->clk_tick = plat_tick_ms();
        g->clk_bias_ns = le32(p + 4); g->clk_drift_nss = le32(p + 8);
        g->facc_ps = (uint32_t)le32(p + 16);
    } else if (id == 0x35 && len >= 8) {                   /* NAV-SAT (M8 and later) */
        g->sat_tick = g->navsat_tick = plat_tick_ms();
        int n = p[5]; g->nsat = 0; g->sats_seen = g->sats_used = g->best_cno = 0;
        g->nsky = 0;
        for (int i = 0; i < n && 8 + 12 * i + 12 <= len; i++) {
            const BYTE *s = p + 8 + 12 * i;
            int cno = s[2], used = (le32(s + 8) >> 3) & 1;
            char sys = "GSEBIJR"[s[0] < 7 ? s[0] : 0];
            sky_add(g, sys, s[1], (signed char)s[3], (int16_t)(s[4] | s[5] << 8), cno, used);
            if (cno) g->sats_seen++;
            g->sats_used += used;
            if (cno > g->best_cno) g->best_cno = cno;
            if (g->nsat < 64 && cno) { g->sat_sys[g->nsat] = sys; g->sat_id[g->nsat] = s[1]; g->sat_cno[g->nsat] = cno; g->sat_used_flag[g->nsat++] = used; }
        }
    } else if (id == 0x30 && len >= 8) {                   /* NAV-SVINFO (legacy) */
        /* NAV-SAT names the system properly, so it wins while it is arriving */
        if (g->navsat_tick && plat_tick_ms() - g->navsat_tick <= 5000) return;
        g->sat_tick = plat_tick_ms();
        int n = p[4]; g->nsat = 0; g->sats_seen = g->sats_used = g->best_cno = 0;
        g->nsky = 0;
        for (int i = 0; i < n && 8 + 12 * i + 12 <= len; i++) {
            const BYTE *s = p + 8 + 12 * i;
            int cno = s[4], used = s[2] & 1;
            int sv;
            char sys = svinfo_system(s[1], &sv);
            sky_add(g, sys, sv, (signed char)s[5], (int16_t)(s[6] | s[7] << 8), cno, used);
            if (cno) g->sats_seen++;
            g->sats_used += used;
            if (cno > g->best_cno) g->best_cno = cno;
            if (g->nsat < 64 && cno) { g->sat_sys[g->nsat] = sys; g->sat_id[g->nsat] = sv; g->sat_cno[g->nsat] = cno; g->sat_used_flag[g->nsat++] = used; }
        }
    }
}

void ubx_feed(ubx_t *u, BYTE c, gpsstate_t *g)
{
    switch (u->state) {
    case 0: if (c == 0xB5) u->state = 1; return;
    case 1: u->state = (c == 0x62) ? 2 : (c == 0xB5 ? 1 : 0); return;
    case 2: u->cls = c; u->ck_a = c; u->ck_b = c; u->state = 3; return;
    case 3: u->id = c; break;
    case 4: u->len = c; break;
    case 5:
        u->len |= c << 8; u->pos = 0;
        if (u->len > (int)sizeof u->payload) { u->state = 0; return; }
        break;
    case 6: u->payload[u->pos++] = c; break;
    case 7: u->rx_a = c; u->state = 8; return;
    case 8:
        if (u->rx_a == u->ck_a && c == u->ck_b) ubx_message(u->cls, u->id, u->payload, u->len, g);
        u->state = 0; return;
    }
    u->ck_a += c; u->ck_b += u->ck_a;
    if (u->state == 5) u->state = u->len ? 6 : 7;
    else if (u->state == 6) { if (u->pos >= u->len) u->state = 7; }
    else u->state++;
}

/* Whole messages for the UBX bridge. The receiver's I2C port pads with 0xFF when it has nothing to
   send, and a program that connects in the middle of a message should not get half of it, so only
   complete UBX frames and NMEA sentences with a good checksum are passed on (ubx_framer_t). */
int ubx_frames(ubx_framer_t *f, const BYTE *in, int len, BYTE *out, int outmax)
{
    int done = 0;
    while (len > 0) {
        int take = (int)sizeof f->buf - f->n;
        if (take > len) take = len;
        if (take <= 0) { f->n = 0; continue; }          /* cannot happen; never loop forever */
        memcpy(f->buf + f->n, in, take);
        f->n += take; in += take; len -= take;
        int i = 0;
        while (i < f->n) {
            const BYTE *p = f->buf + i;
            int left = f->n - i, size = 0;
            if (p[0] == 0xB5) {
                if (left < 6) break;
                int plen = p[4] | p[5] << 8;
                if (p[1] != 0x62 || plen > (int)sizeof f->buf - 8) { i++; continue; }
                if (left < 8 + plen) break;
                BYTE a = 0, b = 0;
                for (int k = 2; k < 6 + plen; k++) { a += p[k]; b += a; }
                if (a != p[6 + plen] || b != p[7 + plen]) { i++; continue; }
                size = 8 + plen;
            } else if (p[0] == '$') {
                int e = 1;
                while (e < left && e < 100 && p[e] != '\n') e++;
                if (e == left && left < 100) break;
                if (e >= 100 || e < 6 || p[e - 1] != '\r' || p[e - 4] != '*') { i++; continue; }
                BYTE x = 0;
                for (int k = 1; k < e - 4; k++) x ^= p[k];
                char hex[3];
                snprintf(hex, sizeof hex, "%02X", x);
                if (toupper(p[e - 3]) != hex[0] || toupper(p[e - 2]) != hex[1]) { i++; continue; }
                size = e + 1;
            } else { i++; continue; }
            if (done + size <= outmax) { memcpy(out + done, p, size); done += size; }
            i += size;
        }
        memmove(f->buf, f->buf + i, f->n - i);
        f->n -= i;
    }
    return done;
}

static int ubx_rate(dev_t_ *d, int id, int rate)
{
    /* UBX-CFG-MSG(class 0x01, id, rate on the receiver's DDC port), relayed by the firmware */
    BYTE b[14] = { CMD_UBX_MSG, 0x06, 0x01, 0x08, 0x00, 0x01, (BYTE)id, (BYTE)rate };
    return feat_set(d, b, sizeof b);
}

int ubx_enable(dev_t_ *d, int id, int rate)
{
    return g_ses ? ses_ubx_enable(d, id, rate) : ubx_rate(d, id, rate);
}

/* ------------------------------------------------------------------ */
/* Device simulator                                                     */
/* ------------------------------------------------------------------ */

static struct {
    int      started, enabled, drive, blink, losses;
    DWORD    t0, last_epoch;
    plan_t   plan;
    BYTE     msg_rate[256];          /* UBX class 0x01 message rates set via CMD_UBX_MSG */
    BYTE     q[4096];                /* pending UBX bytes */
    int      qlen;
    int      new_plan;               /* the PLL has to lock again since plan_at */
    DWORD    plan_at;
    int      back;                   /* it has just been plugged in: its first reports say "locked" */
    int      again;                  /* it was unplugged and is there again, see sim_away() */
    DWORD    began;                  /* t0 of the program's start */
} sim = { .plan = { 97600, 1, 10, 6250, 5, 122, 122, 9, 0 } };   /* factory 10 MHz plan */
static int sim_unit = 1;                 /* which of the simulated devices, see enum_devices() */

/* Another one of them: it has been switched on just now, and has settings of its own. */
static void sim_choose(int unit)
{
    if (unit == sim_unit) return;
    memset(&sim, 0, sizeof sim);
    sim.plan = (plan_t){ 97600, 1, 10, 6250, 5, 122, 122, 9, 0 };
    sim_unit = unit;
}

/* Settings persist between runs, like the real device's flash, in %TEMP%\lbe-mini-gpsdo-control-sim.dat
   (Linux: the folder plat_temp_dir() finds) */
static void sim_state_path(char *p, DWORD n)
{
    DWORD k = (DWORD)plat_temp_dir(p, n);
    if (sim_unit > 1) snprintf(p + k, n - k, "lbe-mini-gpsdo-control-sim%d.dat", sim_unit);
    else snprintf(p + k, n - k, "lbe-mini-gpsdo-control-sim.dat");
}

/* The folder for what the program keeps for itself (saved antenna tests, surveys, events, reports), without a
   separator at the end; not created here. The simulator never uses the real one: GPSDO_DATA_DIR, or a folder of its
   own in the temporary one. system: the system service's. Returns 0 when there is none. */
int data_dir(char *t, size_t n, int system)
{
    if (!g_sim) return plat_data_dir(t, n, system);
    const char *e = getenv("GPSDO_DATA_DIR");
    if (e && *e) return snprintf(t, n, "%s", e) < (int)n;
    size_t k = plat_temp_dir(t, n);
    return k && snprintf(t + k, n - k, "lbe-mini-gpsdo-control-sim-data") < (int)(n - k);
}

/* Read before every settings read and write, so two copies at once see each other's changes. */
static void sim_load(void)
{
    char path[MAX_PATH]; sim_state_path(path, sizeof path);
    FILE *f = fopen(path, "rb");
    if (f) {
        int en, drv; plan_t p;
        if (fread(&en, sizeof en, 1, f) == 1 && fread(&drv, sizeof drv, 1, f) == 1 &&
            fread(&p, sizeof p, 1, f) == 1) { sim.enabled = en; sim.drive = drv; sim.plan = p; }
        fclose(f);
    }
}

static void sim_init(void)
{
    if (sim.started) return;
    sim.started = 1; sim.enabled = 1; sim.drive = 3;
    const char *age = getenv("GPSDO_SIM_AGE");          /* on for so many seconds already when the program starts: locked at the first look */
    sim.back = getenv("GPSDO_SIM_FRESH") != NULL;      /* just plugged in when the program starts, see sim_input_report() */
    sim.t0 = sim.began = plat_tick_ms() - (DWORD)(age ? atoi(age) : 0) * 1000;
    sim_load();
}

static void sim_save(void)
{
    char path[MAX_PATH]; sim_state_path(path, sizeof path);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fwrite(&sim.enabled, sizeof sim.enabled, 1, f);
    fwrite(&sim.drive, sizeof sim.drive, 1, f);
    fwrite(&sim.plan, sizeof sim.plan, 1, f);
    fclose(f);
}

/* GPSDO_SIM_COMMANDS=FILE lists the commands the simulator gets: seconds, command, and for 08 the message and its rate. */
static void sim_note(const BYTE *b)
{
    const char *e = getenv("GPSDO_SIM_COMMANDS");
    FILE *f = e && *e ? fopen(e, "a") : NULL;
    if (!f) return;
    fprintf(f, "%.1f %02X %02X %d\n", (plat_tick_ms() - sim.t0) / 1000.0, b[1], b[7], b[8]);
    fclose(f);
}

/* GPSDO_SIM_RELOCK=SECONDS: how long the PLL is unlocked after a new plan, instead of about 3 s. */
static double sim_relock(void)
{
    const char *e = getenv("GPSDO_SIM_RELOCK");
    return e && *e ? atof(e) : 2.8;
}

/* GPSDO_SIM_STUCK=FIELD: a setting that ignores what is written, to test the check after a write. */
static void sim_stuck(const plan_t *old, int en, int drv)
{
    const char *e = getenv("GPSDO_SIM_STUCK");
    plan_t *p = &sim.plan;
    const struct { const char *name; uint32_t *now, was; } f[] = {
        { "gps_hz", &p->gps_hz, old->gps_hz }, { "n31", &p->n31, old->n31 }, { "n2_hs", &p->n2_hs, old->n2_hs },
        { "n2_ls", &p->n2_ls, old->n2_ls }, { "n1_hs", &p->n1_hs, old->n1_hs }, { "nc1_ls", &p->nc1_ls, old->nc1_ls },
        { "nc2_ls", &p->nc2_ls, old->nc2_ls }, { "bw", &p->bw, old->bw } };
    for (size_t i = 0; e && i < sizeof f / sizeof f[0]; i++) if (!strcmp(e, f[i].name)) *f[i].now = f[i].was;
    if (e && !strcmp(e, "output")) sim.enabled = en;
    if (e && !strcmp(e, "drive")) sim.drive = drv;
}

static void sim_feature_set(const BYTE *b)
{
    sim_init();
    sim_note(b);
    int keep = b[1] == CMD_OUTPUT_EN || b[1] == CMD_DRIVE || b[1] == CMD_SET_PLAN;
    if (keep) sim_load();                     /* change only this setting, like the real device */
    const plan_t was = sim.plan;
    const int was_on = sim.enabled, was_drive = sim.drive;
    switch (b[1]) {
    case CMD_OUTPUT_EN: sim.enabled = b[2] & 1; break;
    case CMD_BLINK:     sim.blink = b[2] & 1; break;
    case CMD_DRIVE:     sim.drive = b[2] & 3; break;
    case CMD_SET_PLAN: {
        /* re-use the read-back decoder: write layout = read layout shifted by one */
        BYTE rb[64] = { 0 }; int en, drv;
        for (int i = 2; i < 21; i++) rb[i + 1] = b[i];
        plan_decode(rb, &sim.plan, &en, &drv);
        sim.new_plan = 1;
        sim.plan_at = plat_tick_ms();
        break;
    }
    case CMD_UBX_MSG:
        if (b[2] == 0x06 && b[3] == 0x01 && b[6] == 0x01) sim.msg_rate[b[7]] = b[8];
        break;
    }
    if (keep) { sim_stuck(&was, was_on, was_drive); sim_save(); }
}

static void sim_feature_get(BYTE *b)
{
#define P24(o, v) do { b[o] = (v) & 0xFF; b[(o)+1] = ((v) >> 8) & 0xFF; b[(o)+2] = ((v) >> 16) & 0xFF; } while (0)
    sim_init();
    sim_load();
    const plan_t *p = &sim.plan;
    b[1] = (BYTE)sim.enabled;
    b[2] = (BYTE)sim.drive;
    P24(3, p->gps_hz);
    P24(6, p->n31 - 1);
    b[9] = p->n2_hs - 4;
    P24(10, p->n2_ls - 1);
    b[13] = p->n1_hs - 4;
    P24(14, p->nc1_ls - 1);
    P24(17, p->nc2_ls - 1);
    b[21] = p->bw;
#undef P24
}

static void sim_put_ubx(int id, const BYTE *pl, int len)
{
    if (sim.qlen + len + 8 > (int)sizeof sim.q) return;
    BYTE *m = sim.q + sim.qlen, a = 0, c = 0;
    m[0] = 0xB5; m[1] = 0x62; m[2] = 0x01; m[3] = (BYTE)id; m[4] = len & 0xFF; m[5] = len >> 8;
    memcpy(m + 6, pl, len);
    for (int i = 2; i < 6 + len; i++) { a += m[i]; c += a; }
    m[6 + len] = a; m[7 + len] = c;
    sim.qlen += len + 8;
}

static void put32(BYTE *p, int32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }

/* GPSDO_SIM_FAULT=START,LENGTH (seconds) drops signal, fix and lock for a while, to test alerts. */
static int sim_fault(double t)
{
    const char *e = getenv("GPSDO_SIM_FAULT");
    int start, len;
    return e && sscanf(e, "%d,%d", &start, &len) == 2 && t >= start && t < start + len;
}

/* GPSDO_SIM_LEAP=SECONDS[,-1] announces a leap second so many seconds after the start: one more, or with -1 one less. */
static void sim_leap(double t)
{
    const char *e = getenv("GPSDO_SIM_LEAP");
    long in = 0;
    int dir = 1;
    BYTE p[24] = { 0 };
    p[8] = 2;                                                       /* from GPS */
    p[9] = 18;
    put32(p + 12, -86400 * 365);                                    /* none planned: the last one, long ago */
    if (e && sscanf(e, "%ld,%d", &in, &dir) >= 1) {
        long left = in - (long)t;
        dir = dir < 0 ? -1 : 1;
        p[10] = 2;
        if (left > 0) p[11] = (BYTE)dir; else p[9] = (BYTE)(18 + dir);
        put32(p + 12, (int32_t)left);
    }
    p[23] = t >= 4 ? 3 : 0;
    sim_put_ubx(LEAP_MSG, p, sizeof p);
}

/* GPSDO_SIM_GONE=SECONDS unplugs the simulated device that long after the start. SECONDS,LENGTH plugs it in again after
   LENGTH seconds: it then starts afresh, as a device does that had no power. 1 = gone for good, 2 = it comes back. */
static int sim_away(void)
{
    const char *e = getenv("GPSDO_SIM_GONE");
    int start = 0, len = 0;
    sim_init();
    if (!e || sscanf(e, "%d,%d", &start, &len) < 1 || start <= 0 || plat_tick_ms() - sim.began < (DWORD)start * 1000) return 0;
    if (len <= 0) return 1;
    if (plat_tick_ms() - sim.began < (DWORD)(start + len) * 1000) return 2;
    if (!sim.again) {
        sim.again = sim.back = 1;
        sim.t0 = plat_tick_ms();
        sim.qlen = 0;
        memset(sim.msg_rate, 0, sizeof sim.msg_rate);
    }
    return 0;
}

static int sim_gone(void) { return sim_away() != 0; }

/* GPSDO_SIM_MUTE=SECONDS switches every receiver message off once, as another program does when it ends. */
static void sim_mute(double t)
{
    static int done;
    const char *e = getenv("GPSDO_SIM_MUTE");
    if (done || !e || t < atof(e)) return;
    done = 1;
    memset(sim.msg_rate, 0, sizeof sim.msg_rate);
}

/* GPSDO_SIM_ORBIT=N makes the simulated satellites move, N times faster than real ones,
   behind a made-up building to the south-east. Used to try out trails and the horizon mask. */
static double sim_orbit(void)
{
    const char *e = getenv("GPSDO_SIM_ORBIT");
    return e ? atof(e) : 0;
}

/* Turns a sky position about a roughly level axis, which gives a rise-and-set arc. */
static void sim_move(int i, double seconds, int *el, int *az)
{
    const double rad = 3.14159265358979 / 180;
    double v[3] = { cos(*el * rad) * sin(*az * rad), cos(*el * rad) * cos(*az * rad), sin(*el * rad) };
    double k[3] = { cos(i * 0.9), sin(i * 0.9), 0.35 }, n = sqrt(k[0] * k[0] + k[1] * k[1] + k[2] * k[2]);
    for (int j = 0; j < 3; j++) k[j] /= n;
    double a = 0.0083 * seconds * rad, c = cos(a), s = sin(a);      /* about half a degree a minute */
    double d = (k[0] * v[0] + k[1] * v[1] + k[2] * v[2]) * (1 - c);
    double x[3] = { k[1] * v[2] - k[2] * v[1], k[2] * v[0] - k[0] * v[2], k[0] * v[1] - k[1] * v[0] };
    double r[3];
    for (int j = 0; j < 3; j++) r[j] = v[j] * c + x[j] * s + k[j] * d;
    *el = (int)lround(asin(r[2] > 1 ? 1 : r[2] < -1 ? -1 : r[2]) / rad);
    *az = ((int)lround(atan2(r[0], r[1]) / rad) + 360) % 360;
}

/* Roughly normal noise (mean 0, deviation 1), the same sequence on every run. */
static double sim_noise(void)
{
    static unsigned long seed = 12345;
    double sum = 0;
    for (int i = 0; i < 12; i++) {
        seed = (seed * 1103515245UL + 12345UL) & 0x7FFFFFFFUL;
        sum += (seed >> 16) / 32768.0;
    }
    return sum - 6;
}

/* One navigation epoch per second. The receiver gets a 3D fix after ~4 s; the PLL locks ~2 s later. */
static void sim_epoch(double t)
{
    plat_tm_t st; plat_utc_tm(&st);
    int fix = t >= 4 ? 3 : (t >= 2 ? 2 : 0), nsv = t >= 4 ? 10 : (t >= 2 ? 4 : 0);
    if (sim_fault(t)) fix = nsv = 0;
    if (sim.msg_rate[0x07]) {                                       /* NAV-PVT */
        BYTE p[92] = { 0 };
        p[4] = st.year & 0xFF; p[5] = (BYTE)(st.year >> 8); p[6] = (BYTE)st.mon; p[7] = (BYTE)st.day;
        p[8] = (BYTE)st.hour; p[9] = (BYTE)st.min; p[10] = (BYTE)st.sec;
        p[11] = t >= 2 ? 0x07 : 0x00;
        put32(p + 12, fix == 3 ? 25 : fix ? 900 : -1);              /* time accuracy, ns; -1 = not known */
        put32(p + 16, st.ms * 1000000);
        p[20] = (BYTE)fix; p[23] = (BYTE)nsv;
        p[21] = fix >= 2;                                           /* gnssFixOK */
        /* a still antenna: each fix wanders about a metre, and keeps some of the last error */
        static double we, wn, wu;
        we = 0.8 * we + 0.6 * sim_noise();
        wn = 0.8 * wn + 0.6 * sim_noise();
        wu = 0.8 * wu + 0.6 * sim_noise();
        put32(p + 24, -14700 + (int)lround(we * 130));              /* Royal Observatory, Greenwich */
        put32(p + 28, 514779000 + (int)lround(wn * 108));           /* 1e-7 degrees */
        put32(p + 36, 46000 + (int)lround(wu * 1800));              /* millimetres */
        put32(p + 32, 91500 + (int)lround(wu * 1800));              /* above the ellipsoid */
        sim_put_ubx(0x07, p, sizeof p);
    }
    if (sim.msg_rate[0x04] && fix >= 2) {                           /* NAV-DOP */
        BYTE p[18] = { 0 };
        p[6] = 170; p[10] = 140; p[12] = 98;                        /* PDOP 1.70, VDOP 1.40, HDOP 0.98 */
        sim_put_ubx(0x04, p, sizeof p);
    }
    if (sim.msg_rate[0x22]) {                                       /* NAV-CLOCK */
        BYTE p[20] = { 0 };
        put32(p + 4, 412000 + (int)(t * 3)); put32(p + 8, t >= 4 ? -3 : -40);
        put32(p + 12, 25); put32(p + 16, t >= 4 ? 380 : 4200);
        sim_put_ubx(0x22, p, sizeof p);
    }
    if (sim.msg_rate[0x35]) {                                       /* NAV-SAT */
        static const BYTE ids[12] = { 2, 5, 7, 9, 13, 15, 18, 20, 23, 26, 29, 30 };
        static const BYTE cno[12] = { 44, 41, 38, 22, 35, 47, 30, 18, 40, 27, 33, 43 };
        int n = t >= 2 ? 12 : 3;
        BYTE p[8 + 12 * 12] = { 0 };
        p[4] = 1; p[5] = (BYTE)n;
        for (int i = 0; i < n; i++) {
            BYTE *s = p + 8 + 12 * i;
            static const BYTE sys[12] = { 0, 0, 0, 0, 0, 0, 0, 6, 6, 6, 2, 2 };   /* GPS, GLONASS, Galileo */
            static const BYTE el[12]  = { 62, 55, 41, 12, 33, 78, 25, 9, 48, 21, 36, 67 };
            static const short az[12] = { 35, 292, 140, 205, 256, 168, 18, 112, 76, 322, 228, 338 };
            s[0] = sys[i]; s[1] = ids[i];
            s[2] = (BYTE)((t >= 2 ? cno[i] : cno[i] / 2) - 5 * (sim_unit - 1) * (t >= 2));       /* the others have a weaker signal */
            int e = el[i], a = az[i], db = s[2];
            if (sim_orbit() > 0) {
                sim_move(i, t * sim_orbit(), &e, &a);
                db = e < 0 ? 0 : (int)lround(22 + 26 * sin(e * 3.14159265358979 / 180)) + i % 3;
                if (a >= 90 && a <= 170 && e < 38) db = db > 22 ? db - 22 : 0;      /* the building */
                s[2] = (BYTE)db;
            }
            s[3] = (BYTE)(signed char)e;
            s[4] = a & 0xFF; s[5] = (BYTE)(a >> 8);
            int used = t >= 4 && db >= 25;
            put32(s + 8, used ? 0x08 : 0);
        }
        sim_put_ubx(0x35, p, 8 + 12 * n);
    }
    if (sim.msg_rate[LEAP_MSG]) sim_leap(t);                        /* NAV-TIMELS */
}

static void sim_input_report(BYTE *b, int len)
{
    sim_init();
    DWORD now = plat_tick_ms();
    double t = (now - sim.t0) / 1000.0;
    sim_mute(t);
    if (now - sim.last_epoch >= 1000) { sim.last_epoch = now; sim_epoch(t); }
    memset(b, 0xFF, len);
    b[0] = 0;
    b[2] = (t < 2 ? 0x01 : 0) | (t < 6 ? 0x02 : 0);              /* LOS until 2 s, LOL until 6 s */
    if (sim.new_plan && now - sim.plan_at < sim_relock() * 1000) b[2] |= 0x02;
    else sim.new_plan = 0;
    if (sim.back && t < 1) b[2] = 0;                               /* seen on a real device (2026-12-30): its first reports after power-up say "locked" */
    static int faulted;
    if (sim_fault(t) && !faulted) sim.losses++;                     /* the device counts each loss of signal */
    faulted = sim_fault(t);
    if (faulted) b[2] |= 0x03;
    b[1] = (BYTE)sim.losses;
    int n = sim.qlen < len - 3 ? sim.qlen : len - 3;
    if (n > 0) {
        b[2] |= 0x80;
        memcpy(b + 3, sim.q, n);
        memmove(sim.q, sim.q + n, sim.qlen - n);
        sim.qlen -= n;
    }
}

/* ------------------------------------------------------------------ */
/* Commands                                                             */
/* ------------------------------------------------------------------ */

volatile LONG g_stop;           /* set by Ctrl+C (plat_console_on_break) or the app's Stop button */

/* End of a run of -t seconds, 0 for none. 64-bit, so a run of weeks does not wrap round. */
static ULONGLONG run_end(int seconds) { return seconds > 0 ? plat_tick64_ms() + (ULONGLONG)seconds * 1000 : 0; }

/* A pipe whose reader has ended also stops a run. Only a pipe: a run started with no output
   at all (a scheduled or detached log) must keep going. */
static int out_closed(void)
{
    if (g_ses) return ses_ended();
    if (g_io.is_app) return 0;               /* the app: output goes to its terminal, not stdout */
    /* A command that prints nothing for a while (a server, a quiet watch) would never notice from
       ferror() alone, so the pipe is asked with a write of no bytes, which fails once the reader has gone. */
    if (!plat_stdout_is_pipe()) return 0;
    if (ferror(stdout)) return 1;
    return plat_stdout_pipe_gone();
}

/* Ctrl+C stops the command; in the service, cmd_serve() has seen to that. */
static void break_on(void) { if (!g_ses && !g_io.is_app) plat_console_on_break(&g_stop); }       /* the app handles the signals itself */

static int running(ULONGLONG end) { return (g_ses || !g_stop) && !out_closed() && (!end || plat_tick64_ms() < end); }

int read_config(dev_t_ *d, plan_t *p, int *en, int *drv)
{
    BYTE buf[256];
    dev_lock();                               /* no other session's command between the query and the reading */
    if (d->info.version >= 0x0114) {          /* the app does this query first on fw >= 1.14 */
        BYTE q[2] = { CMD_QUERY, 0x04 };
        feat_set(d, q, 2);
        feat_get(d, buf);
        plat_sleep_ms(5);
    }
    int bad = feat_get(d, buf);
    dev_unlock();
    if (bad) return -1;
    plan_decode(buf, p, en, drv);
    return 0;
}

static int cmd_list(void)
{
    devinfo_t list[16];
    int n = enum_devices(list, 16);
    if (!n) { no_device(0); return 1; }
    for (int i = 0; i < n; i++)
        io_printf("%-10s  %s  firmware %x.%02x\n", list[i].serial, list[i].product,
               list[i].version >> 8, list[i].version & 0xFF);
    return 0;
}

static int cmd_info(dev_t_ *d)
{
    plan_t p; int en, drv;
    if (read_config(d, &p, &en, &drv)) return 1;
    io_printf("Device     %s  serial %s  firmware %x.%02x\n", d->info.product, d->info.serial,
           d->info.version >> 8, d->info.version & 0xFF);
    io_printf("Output     %s, drive %d mA (%+.1f dBm at 10 MHz, vendor figure)\n",
           en ? "enabled" : "disabled", drive_ma[drv], drive_dbm[drv]);
    io_printf("Frequency plan:\n");
    plan_print(&p);
    return 0;
}

/* Holdover: GPS signal was there and is now gone, so the clock runs on its own estimate.
   The clock does not report this itself; it is inferred from the signal flag (holdover_t). */
/* Seconds in holdover, or -1 when not in holdover. */
long holdover_update(holdover_t *h, int flags, DWORD now)
{
    if (!(flags & 1)) { h->had_signal = 1; h->active = 0; return -1; }
    if (!h->had_signal) return -1;
    if (!h->active) { h->active = 1; h->since = now; }
    return (long)((now - h->since) / 1000);
}

/* Startup check: GPS acquisition normally takes about 30 s, so until then a missing signal
   is "acquiring", and after a few minutes it is worth a hint. Timed from when watching began. */
#define ACQUIRE_S 180

static int acquire_limit(void)
{
    const char *e = g_sim ? getenv("GPSDO_SIM_ACQUIRE") : NULL;   /* shorter wait for testing */
    return e && atoi(e) > 0 ? atoi(e) : ACQUIRE_S;
}

/* Returns 1 while acquiring (never had signal, still within the limit), else 0.
   *hint is set once, when the limit passes without signal or without PLL lock. */
int startup_update(startup_t *s, int flags, DWORD now, const char **hint)
{
    int limit = acquire_limit();
    *hint = NULL;
    if (!s->started) { s->started = 1; s->start = now; }
    if (!(flags & 1)) s->seen_signal = 1;
    if (!(flags & 2)) s->seen_lock = 1;
    if (now - s->start < (DWORD)limit * 1000) return !s->seen_signal;
    if (!s->hinted && !(s->seen_signal && s->seen_lock)) {
        static _Thread_local char text[160];
        s->hinted = 1;
        snprintf(text, sizeof text, !s->seen_signal
                 ? "No GPS signal after %d s: check the antenna connection and give it a clear view of the sky."
                 : "PLL not locked after %d s: try the antenna test, and check the frequency plan with 'info'.", limit);
        *hint = text;
    }
    return 0;
}

static int cmd_status(dev_t_ *d, int seconds, int show_sats)
{
    ubx_t u = { 0 };
    gpsstate_t g = { 0 };
    break_on();
    ubx_enable(d, 0x07, 1);   /* NAV-PVT   */
    ubx_enable(d, 0x22, 1);   /* NAV-CLOCK */
    ubx_enable(d, 0x35, 2);   /* NAV-SAT   (M8+)    */
    ubx_enable(d, 0x30, 2);   /* NAV-SVINFO (legacy) */
    ubx_enable(d, LEAP_MSG, LEAP_RATE);

    DWORD last = 0;
    int flags = -1, losses = 0, reports = 0;
    holdover_t ho = { 0 };
    long ho_s = -1;
    startup_t su = { 0 };
    int acquiring = 0, leap_told = 0;
    ULONGLONG end = run_end(seconds);
    while (running(end)) {
        int r = input_read(d, 100);
        if (r < 0) { io_eprintf("Read error %lu - device unplugged?\n", plat_last_error()); break; }
        if (r == 1) {
            const BYTE *b = d->inbuf;
            reports++;
            losses = b[1];
            flags = b[2];
            ho_s = holdover_update(&ho, flags, plat_tick_ms());
            const char *hint;
            acquiring = startup_update(&su, flags, plat_tick_ms(), &hint);
            if (hint) io_printf("%s\n", hint);
            if (flags & 0x80)                       /* report carries GPS receiver bytes */
                for (int i = 3; i < d->in_len; i++) ubx_feed(&u, b[i], &g);
        }
        if (plat_tick_ms() - last >= 1000 && reports) {
            last = plat_tick_ms();
            io_printf("GPS %-9s PLL %-8s losses %-3d",
                   (flags & 1) ? (acquiring ? "ACQUIRING" : "NO SIGNAL") : "ok", (flags & 2) ? "UNLOCKED" : "locked", losses);
            if (g.have_pvt) {
                static const char *fx[] = { "none", "DR", "2D", "3D", "GNSS+DR", "time" };
                io_printf(" fix %-4s sv %2d", g.fix < 6 ? fx[g.fix] : "?", g.num_sv);
                if ((g.valid & 3) == 3)
                    io_printf("  %04d-%02d-%02d %02d:%02d:%02d UTC", g.year, g.mon, g.day, g.hh, g.mm, g.ss);
                if (g.fix >= 2 && !hide_pos()) io_printf("  %.6f,%.6f %.0fm", g.lat, g.lon, g.alt);
                if (tacc_known(&g)) {
                    char acc[24];
                    tacc_text(acc, sizeof acc, g.tacc_ns);
                    io_printf("  tAcc %s", acc);
                }
            }
            if (g.have_clk) io_printf("  drift %ld ns/s fAcc %lu ps/s", g.clk_drift_nss, g.facc_ps);
            if (ho_s >= 0) io_printf("  holdover %ld s", ho_s);
            io_printf("\n");
            leap_t leap;
            if (!leap_told && leap_state(&g, &leap)) {
                char text[120];
                leap_told = 1;
                leap_text(&leap, text, sizeof text);
                io_printf("%s\n", text);
            }
            if (show_sats && g.nsat) {
                io_printf("   sats seen %d used %d best C/N0 %d dBHz:", g.sats_seen, g.sats_used, g.best_cno);
                for (int i = 0; i < g.nsat; i++) io_printf(" %c%02d:%d%s", g.sat_sys[i], g.sat_id[i], g.sat_cno[i], g.sat_used_flag[i] ? "*" : "");
                io_printf("\n");
            }
            io_flush();
        }
    }
    if (!reports) io_printf("No input reports received.\n");
    /* restore: switch the extra messages off again, as the original app does on exit */
    ubx_enable(d, 0x07, 0);
    ubx_enable(d, 0x22, 0);
    ubx_enable(d, 0x35, 0);
    ubx_enable(d, 0x30, 0);
    ubx_enable(d, LEAP_MSG, 0);
    return 0;
}

/* ------------------------------------------------------------------ */
/* CSV logging (shared with the GUI's Record button)                    */
/* ------------------------------------------------------------------ */

static const char log_header[] =
    "pc_time_utc,gps_time_utc,gps_signal,pll_locked,signal_losses,fix,sats_in_fix,sats_tracked,"
    "best_cno_dbhz,avg_used_cno_dbhz,latitude,longitude,altitude_m,clock_drift_ns_s,freq_accuracy_ps_s,holdover_s\n";

/* Mean C/N0 of the satellites used in the fix; 0 if none. */
double avg_used_cno(const gpsstate_t *g)
{
    int sum = 0, n = 0;
    for (int i = 0; i < g->nsat; i++)
        if (g->sat_used_flag[i]) { sum += g->sat_cno[i]; n++; }
    return n ? (double)sum / n : 0;
}

/* Append to path, writing the column names first if the file is new or empty. */
const char *log_why = "";   /* why log_open() failed */

/* 1 when the file starts with log_header; a byte order mark (Excel's "CSV UTF-8") and either
   line ending are allowed. */
static int log_header_ok(const char *first, size_t n)
{
    const size_t hl = sizeof log_header - 2;                 /* without its line feed */
    if (n >= 3 && !memcmp(first, "\xEF\xBB\xBF", 3)) { first += 3; n -= 3; }
    return n > hl && !memcmp(first, log_header, hl) &&
           (first[hl] == '\n' || (n > hl + 1 && first[hl] == '\r' && first[hl + 1] == '\n'));
}

FILE *log_open(const char *path)
{
    int newline = 0;
    FILE *r = fopen(path, "rb");
    if (r) {
        /* CON or NUL: nothing to read back, and reading CON would wait for the keyboard */
        int device = plat_file_is_chardev(r);
        char first[sizeof log_header + 4];
        size_t n = device ? 0 : fread(first, 1, sizeof first, r);
        if (n && !log_header_ok(first, n)) {
            fclose(r);
            log_why = "it has different columns (another version or program wrote it)";
            return NULL;
        }
        /* a last row cut off (a full disk, a copy stopped half-way) must not swallow the first new one */
        if (n && !fseek(r, -1, SEEK_END) && fgetc(r) != '\n') newline = 1;
        fclose(r);
    }
    log_why = "the file cannot be opened";
    FILE *f = fopen(path, "a");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    if (ftell(f) == 0) fputs(log_header, f);
    else if (newline) fputs("\n", f);
    return f;
}

/* at: the moment the row stands for, NULL for now. f: NULL for the file of a service's client. */
static int log_row_at(FILE *f, int flags, int losses, const gpsstate_t *g, long holdover_s, const plat_tm_t *at)
{
    plat_tm_t t;
    if (at) t = *at;
    else plat_utc_tm(&t);
    DWORD now = plat_tick_ms();
    int pvt = g->have_pvt && now - g->pvt_tick < LOG_STALE_MS;
    int clk = g->have_clk && now - g->clk_tick < LOG_STALE_MS;
    int sat = g->nsat && now - g->sat_tick < LOG_STALE_MS;
    char gt[32] = "", fix[8] = "", nsv[8] = "", sats[24] = ",", avg[16] = "", pos[64] = ",,", ck[40] = ",";
    static const char *fx[] = { "none", "DR", "2D", "3D", "GNSS+DR", "time" };
    if (pvt) {
        if ((g->valid & 3) == 3)
            snprintf(gt, sizeof gt, "%04d-%02d-%02dT%02d:%02d:%02dZ", g->year, g->mon, g->day, g->hh, g->mm, g->ss);
        snprintf(fix, sizeof fix, "%s", g->fix < 6 ? fx[g->fix] : "?");
        snprintf(nsv, sizeof nsv, "%d", g->num_sv);
        if (g->fix >= 2 && !hide_pos()) snprintf(pos, sizeof pos, "%.7f,%.7f,%.1f", g->lat, g->lon, g->alt);
    }
    if (sat) {
        snprintf(sats, sizeof sats, "%d,%d", g->sats_seen, g->best_cno);
        if (avg_used_cno(g) > 0) snprintf(avg, sizeof avg, "%.1f", avg_used_cno(g));
    }
    if (clk) snprintf(ck, sizeof ck, "%ld,%lu", g->clk_drift_nss, g->facc_ps);

    char hs[24] = "";                                /* a long has up to 20 characters where it is 64 bits */
    if (holdover_s >= 0) snprintf(hs, sizeof hs, "%ld", holdover_s);
    char row[340];
    snprintf(row, sizeof row, "%04d-%02d-%02dT%02d:%02d:%02dZ,%s,%d,%d,%d,%s,%s,%s,%s,%s,%s,%s\n",
             t.year, t.mon, t.day, t.hour, t.min, t.sec, gt,
             !(flags & 1), !(flags & 2), losses, fix, nsv, sats, avg, pos, ck, hs);
    if (!f) return ses_file(row);                    /* the file is the client's */
    return fputs(row, f) < 0 || fflush(f) ? -1 : 0;
}

int log_row(FILE *f, int flags, int losses, const gpsstate_t *g, long holdover_s)   /* the app's Record button */
{
    return log_row_at(f, flags, losses, g, holdover_s, NULL);
}

void log_default_name(char *out, size_t n)
{
    plat_tm_t t;
    plat_local_tm(&t);
    snprintf(out, n, "lbe-mini-gpsdo-control-log-%04d%02d%02d-%02d%02d%02d.csv",
             t.year, t.mon, t.day, t.hour, t.min, t.sec);
}

/* The time stamps of "log". A row is written up to about 0.1 s after its moment, and stamping the
   moment of writing gave the same second twice and then skipped one, which cut the Allan deviation
   in report short. So each row is stamped with its own moment: the first row's moment plus a whole
   number of intervals, rounded to the nearest, which a little lateness cannot change. If the PC
   clock is set meanwhile (by more than a second), the stamps start again from the new time. */
typedef struct { int have; ULONGLONG first; } log_clock_t;

static void log_clock_stamp(log_clock_t *c, DWORD late_ms, int interval, plat_tm_t *out)
{
    ULONGLONG due = (ULONGLONG)plat_utc_100ns() - (ULONGLONG)late_ms * 10000;   /* 100 ns units */
    long long step = (long long)interval * 10000000, k = 0, off = 0;
    if (c->have) {
        k = llround((double)(long long)(due - c->first) / (double)step);
        off = (long long)(due - c->first) - k * step;
    }
    if (!c->have || k < 0 || off < -10000000ll || off > 10000000ll) { c->have = 1; c->first = due; k = 0; }
    ULONGLONG at = c->first + (ULONGLONG)(k * step);
    plat_100ns_to_tm((int64_t)at, out);                 /* whole seconds: the milliseconds are not printed */
}

/* ------------------------------------------------------------------ */
/* Alerts (shared with the GUI)                                         */
/* ------------------------------------------------------------------ */

/* The texts of the other alerts are in monitor_check(). A recovery has " after " in it, an alert never: event_is_alert(). */
static const char *const alert_bad[AL_SATS]   = { "GPS signal lost, holdover", "PLL UNLOCKED", "GPS fix lost" };
static const char *const alert_name[AL_SATS]  = { "GPS signal", "PLL lock", "GPS fix" };
static const char *const alert_good[AL_COUNT] = { "GPS signal back", "PLL locked", "GPS fix back", "enough satellites again",
                                                  "signal strong enough again", "holdover ended" };
#define ALERT_SETTLE_MS 30000    /* AL_SATS and AL_WEAK: the receiver's time to gather satellites after a loss */

/* good: 1, 0, or -1 for not known yet. Returns 1 = raise, -1 = recovered, 0 = nothing. */
static int alert_step(alert_t *a, int good, DWORD now, DWORD hold_ms)
{
    if (good < 0) { a->pending = 0; return 0; }
    if (good && !a->active) { a->armed = 1; a->pending = 0; return 0; }
    if (!good && (a->active || !a->armed)) { a->pending = 0; return 0; }
    if (!a->pending) { a->pending = 1; a->since = now; }
    if (now - a->since < hold_ms) return 0;
    a->pending = 0;
    a->active = !good;
    if (!good) { a->down_at = a->since; return 1; }
    return -1;
}

void alert_text(char *out, size_t n, const char *head, const char *what)
{
    plat_tm_t t;
    plat_utc_tm(&t);
    snprintf(out, n, "%02d:%02d:%02d UTC  %-9s  %s", t.hour, t.min, t.sec, head, what);
}

/* GPSDO_SIM_HURRY=N: with the simulator --max-holdover and ALERT_SETTLE_MS run N times faster (tests). */
static unsigned alert_hurry(void)
{
    const char *e = g_sim ? getenv("GPSDO_SIM_HURRY") : NULL;
    return e && atoi(e) > 0 ? (unsigned)atoi(e) : 1;
}

/* Check every condition once. Calls say() for each alert and recovery; returns the number of new alerts. */
int monitor_update(monitor_t *m, int flags, const gpsstate_t *g, int hold_s,
                          void (*say)(int raised, const char *line))
{
    alert_cfg_t c = { hold_s, 0, 0, 0 };
    return monitor_check(m, flags, g, &c, say);
}

int monitor_check(monitor_t *m, int flags, const gpsstate_t *g, const alert_cfg_t *c,
                  void (*say)(int raised, const char *line))
{
    DWORD now = plat_tick_ms();
    if (m->last && now - m->last > ALERT_GAP_MS)
        for (int i = 0; i < AL_COUNT; i++) m->a[i].pending = 0;
    m->last = now;

    int good[AL_COUNT];
    good[AL_GPS] = !(flags & 1);
    good[AL_PLL] = !(flags & 2);
    good[AL_FIX] = !g->have_pvt ? -1 : (now - g->pvt_tick < LOG_STALE_MS && g->fix >= 2);

    /* One fault, one alert: while the signal or the fix is gone, and just after, few or weak satellites are no news. */
    int sat = good[AL_FIX] > 0 && g->nsat && now - g->sat_tick < LOG_STALE_MS;     /* and none before the first fix */
    double cno = sat && c->min_cno ? avg_used_cno(g) : 0;
    if (!good[AL_GPS] || !good[AL_FIX]) { m->quiet = 1; m->quiet_at = now; }
    else if (m->quiet && now - m->quiet_at >= ALERT_SETTLE_MS / alert_hurry()) m->quiet = 0;
    good[AL_SATS] = !c->min_sats || !sat || m->quiet ? -1 : g->sats_used >= c->min_sats;
    good[AL_WEAK] = !c->min_cno || cno <= 0 || m->quiet ? -1 : cno >= c->min_cno;
    good[AL_HOLD] = -1;
    if (!good[AL_SATS]) m->a[AL_SATS].armed = 1;     /* a limit counts from the start, not only once it was met */
    if (!good[AL_WEAK]) m->a[AL_WEAK].armed = 1;
    /* switched off meanwhile: forget it, or it would never end */
    if (!c->min_sats) m->a[AL_SATS].active = 0;
    if (!c->min_cno) m->a[AL_WEAK].active = 0;
    if (!c->max_holdover_min) m->a[AL_HOLD].active = 0;

    int fresh = 0;
    for (int i = 0; i < AL_COUNT; i++) {
        if (i == AL_HOLD && c->max_holdover_min)       /* by the alert before it, which has waited out the hold time */
            good[i] = !m->a[AL_GPS].active ||
                      (!m->a[i].active && now - m->a[AL_GPS].down_at < (DWORD)c->max_holdover_min * 60000 / alert_hurry());
        int r = alert_step(&m->a[i], good[i], now, i == AL_HOLD ? 0 : (DWORD)c->hold_s * 1000);
        if (!r) continue;
        int t = i == AL_HOLD ? AL_GPS : i;             /* whose times count */
        char what[80], line[128];
        if (r > 0) {
            if (i == AL_SATS) snprintf(what, sizeof what, "only %d satellites used, limit %d", g->sats_used, c->min_sats);
            else if (i == AL_WEAK) snprintf(what, sizeof what, "weak signal, %.1f dBHz on average, limit %d", cno, c->min_cno);
            else if (i == AL_HOLD) snprintf(what, sizeof what, "in holdover for more than %d min", c->max_holdover_min);
            else snprintf(what, sizeof what, "%s", alert_bad[i]);
            m->raised++;
            fresh++;
        } else {
            snprintf(what, sizeof what, "%s after %lu s%s", alert_good[i],
                     (unsigned long)((m->a[t].since - m->a[t].down_at + 500) / 1000), i == AL_GPS ? " of holdover" : "");
        }
        alert_text(line, sizeof line, r > 0 ? "ALERT" : "RECOVERED", what);
        say(r > 0, line);
    }
    return fresh;
}

static void alert_print(int raised, const char *line)
{
    (void)raised;
    io_printf("%s\n", line);
    io_flush();
}

static void alert_print_act(int raised, const char *line);   /* with the alert actions, further down */
static void webhook_wait(DWORD ms);
static void alert_limits_print(const alert_cfg_t *c);        /* lbe-mini-gpsdo-control-events.c */

static void warning_beep(void) { if (g_ses && !g_app_job) ses_beep(); else plat_beep_warning(); }

/* "log" records to a CSV file and reports alerts; "watch" (path = NULL, watch = 1) only reports alerts. */
static int cmd_log(dev_t_ *d, int seconds, int interval, const char *path, int watch, const alert_cfg_t *cfg, int beep)
{
    char def[64];
    if (interval < 1 || watch) interval = 1;
    FILE *f = NULL;
    if (!watch) {
        if (!path) { log_default_name(def, sizeof def); path = def; }
        if (!ses_remote()) f = log_open(path);        /* a client opens its own file */
        if (!f && !ses_remote()) { io_eprintf("Cannot write %s: %s.\n", path, log_why); return 1; }
    }

    ubx_t u = { 0 };
    gpsstate_t g = { 0 };
    break_on();
    ubx_enable(d, 0x07, 1);
    ubx_enable(d, 0x22, 1);
    ubx_enable(d, 0x35, 1);
    ubx_enable(d, 0x30, 1);
    if (watch) io_printf("Watching for lost GPS signal, fix or PLL lock (hold %d s). Press Ctrl+C to stop.\n", cfg->hold_s);
    else io_printf("Logging to %s every %d s. Press Ctrl+C to stop.\n", path, interval);
    alert_limits_print(cfg);
    io_flush();

    DWORD start = plat_tick_ms(), last = start, checked = start;
    monitor_t mon = { 0 };
    holdover_t ho = { 0 };
    startup_t su = { 0 };
    int flags = 0, losses = 0, reports = 0, rows = 0, rc = 0;
    log_clock_t lclock = { 0 };
    ULONGLONG end = run_end(seconds);
    while (running(end)) {
        int r = input_read(d, 100);
        if (r < 0) {
            unsigned long err = plat_last_error();      /* before the alert actions change it */
            char line[128];
            alert_text(line, sizeof line, "ALERT", "device disconnected");
            alert_print_act(1, line);
            if (beep) warning_beep();
            mon.raised++;
            io_eprintf("Read error %lu - device unplugged?\n", err);
            rc = 1;
            break;
        }
        if (r == 1) {
            reports++;
            losses = d->inbuf[1];
            flags = d->inbuf[2];
            holdover_update(&ho, flags, plat_tick_ms());
            const char *hint;
            startup_update(&su, flags, plat_tick_ms(), &hint);
            if (hint) { io_printf("%s\n", hint); io_flush(); }
            if (flags & 0x80)
                for (int i = 3; i < d->in_len; i++) ubx_feed(&u, d->inbuf[i], &g);
        }
        if (reports && plat_tick_ms() - checked >= 250) {
            checked = plat_tick_ms();
            if (monitor_check(&mon, flags, &g, cfg, alert_print_act) && beep) warning_beep();
        }
        if (!watch && plat_tick_ms() - last >= (DWORD)interval * 1000 && reports) {
            last += (DWORD)interval * 1000;          /* fixed cadence, no creeping delay */
            if (plat_tick_ms() - last >= (DWORD)interval * 1000) last = plat_tick_ms();
            plat_tm_t at;
            log_clock_stamp(&lclock, plat_tick_ms() - last, interval, &at);
            if (log_row_at(f, flags, losses, &g, holdover_update(&ho, flags, plat_tick_ms()), &at)) { io_eprintf("Write to %s failed.\n", path); rc = 1; break; }
            rows++;
        }
    }
    if (!watch) {
        if (f && fclose(f)) rc = 1;
        io_printf("%d row%s written to %s.\n", rows, rows == 1 ? "" : "s", path);
    }
    if (ho.active) io_printf("Still in holdover after %lu s.\n", (unsigned long)((plat_tick_ms() - ho.since) / 1000));
    io_printf("%d alert%s.\n", mon.raised, mon.raised == 1 ? "" : "s");
    if (watch && !rc) {
        for (int i = 0; i < AL_SATS; i++)
            if (!mon.a[i].armed) { io_printf("Never seen during this watch: %s.\n", alert_name[i]); rc = 3; }
        if (mon.raised) rc = 3;
    }
    ubx_enable(d, 0x07, 0);
    ubx_enable(d, 0x22, 0);
    ubx_enable(d, 0x35, 0);
    ubx_enable(d, 0x30, 0);
    webhook_wait(g_ses ? 9000 : 15000);                             /* let a last alert's post get out */
    return rc;
}

/* ------------------------------------------------------------------ */
/* Antenna placement test                                               */
/* ------------------------------------------------------------------ */

#define ANTENNA_S 60

/* Mean of the strongest four C/N0 values: four satellites make a 3D fix, and the
   figure does not jump around as weak satellites come and go. */
double strongest_four(const gpsstate_t *g)
{
    int v[64], n = g->nsat > 64 ? 64 : g->nsat, k = n < 4 ? n : 4;
    for (int i = 0; i < n; i++) v[i] = g->sat_cno[i];
    double sum = 0;
    for (int i = 0; i < k; i++) {
        for (int j = i + 1; j < n; j++)
            if (v[j] > v[i]) { int t = v[i]; v[i] = v[j]; v[j] = t; }
        sum += v[i];
    }
    return k ? sum / k : 0;
}

/* Average the satellite signals for a while, to compare antenna positions. */
static int cmd_antenna(dev_t_ *d, int seconds, const char *name)
{
    static struct { int have; double four, used; } prev;   /* kept while the app is open */
    if (seconds <= 0) seconds = ANTENNA_S;
    ubx_t u = { 0 };
    gpsstate_t g = { 0 };
    break_on();
    ubx_enable(d, 0x07, 1);
    ubx_enable(d, 0x35, 1);
    ubx_enable(d, 0x30, 1);
    io_printf("Antenna test for %d s. Leave the antenna still. Press Ctrl+C to end early.\n", seconds);
    io_flush();

    DWORD start = plat_tick_ms(), last = start, said = start, seen = 0;
    double four = 0, used = 0, tracked = 0;
    int n = 0, rc = 0;
    ULONGLONG end = run_end(seconds);
    while (running(end)) {
        int r = input_read(d, 100);
        if (r < 0) { io_eprintf("Read error %lu - device unplugged?\n", plat_last_error()); rc = 1; break; }
        if (r == 1 && (d->inbuf[2] & 0x80))
            for (int i = 3; i < d->in_len; i++) ubx_feed(&u, d->inbuf[i], &g);
        DWORD now = plat_tick_ms();
        if (now - last >= 1000 && g.nsat && g.sat_tick != seen && now - g.sat_tick < LOG_STALE_MS) {
            last = now;
            seen = g.sat_tick;
            four += strongest_four(&g);
            used += g.sats_used;
            tracked += g.nsat;
            n++;
        }
        if (n && now - said >= 10000) {
            said = now;
            io_printf("  %2lu s: strongest four %.1f dBHz, %.1f satellites used so far\n",
                   (unsigned long)((now - start) / 1000), four / n, used / n);
            io_flush();
        }
    }
    ubx_enable(d, 0x07, 0);
    ubx_enable(d, 0x35, 0);
    ubx_enable(d, 0x30, 0);
    if (rc) return rc;
    if (n < 5) { io_printf("Not enough satellite data for a result (%d sample%s).\n", n, n == 1 ? "" : "s"); return 1; }

    four /= n; used /= n; tracked /= n;
    io_printf("Result over %d samples (higher is better):\n", n);
    io_printf("  Strongest four signals   %.1f dBHz\n", four);
    io_printf("  Satellites used          %.1f\n", used);
    io_printf("  Satellites received      %.1f\n", tracked);
    if (name && ant_keep(name, (int)((plat_tick_ms() - start + 500) / 1000), four, used, tracked)) return 1;
    if (g_ses && !g_app_job) return 0;         /* another client's antenna test is no comparison */
    if (prev.have)
        io_printf("  Change from last test    %+.1f dBHz, %+.1f satellites used\n", four - prev.four, used - prev.used);
    prev.have = 1; prev.four = four; prev.used = used;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Sky plot                                                             */
/* ------------------------------------------------------------------ */

#define SKY_ROWS 21
#define SKY_COLS 49

static void sky_put(char grid[SKY_ROWS][SKY_COLS + 1], int row, int col, const char *s)
{
    if (row < 0 || row >= SKY_ROWS) return;
    for (; *s && col < SKY_COLS; s++, col++)
        if (col >= 0) grid[row][col] = *s;
}

/* North up: centre = overhead, outer ring = horizon, inner ring = 45 degrees. */
static void sky_print(const gpsstate_t *g)
{
    const double rad = 3.14159265358979 / 180, ry = 9, rx = 20;
    const int cy = 10, cx = 24;
    char grid[SKY_ROWS][SKY_COLS + 1];
    for (int r = 0; r < SKY_ROWS; r++) { memset(grid[r], ' ', SKY_COLS); grid[r][SKY_COLS] = 0; }
    for (int a = 0; a < 360; a += 5) {
        sky_put(grid, cy - (int)lround(ry * cos(a * rad)), cx + (int)lround(rx * sin(a * rad)), ".");
        if (a % 15 == 0)
            sky_put(grid, cy - (int)lround(ry / 2 * cos(a * rad)), cx + (int)lround(rx / 2 * sin(a * rad)), ".");
    }
    sky_put(grid, cy, cx, "+");
    sky_put(grid, 0, cx, "N");
    sky_put(grid, SKY_ROWS - 1, cx, "S");
    sky_put(grid, cy, cx + (int)rx + 2, "E");
    sky_put(grid, cy, cx - (int)rx - 2, "W");
    for (int i = 0; i < g->nsky; i++) {
        double r = (90 - g->sky[i].el) / 90.0;
        int row = cy - (int)lround(r * ry * cos(g->sky[i].az * rad));
        int col = cx + (int)lround(r * rx * sin(g->sky[i].az * rad)) - 1;
        char name[16];
        snprintf(name, sizeof name, "%c%02d", g->sky[i].sys, g->sky[i].id);
        sky_put(grid, row, col, name);
    }
    for (int r = 0; r < SKY_ROWS; r++) io_printf("%s\n", grid[r]);
}

static int cmd_sky(dev_t_ *d, int seconds)
{
    if (seconds <= 0) seconds = 5;
    ubx_t u = { 0 };
    gpsstate_t g = { 0 };
    break_on();
    ubx_enable(d, 0x35, 1);
    ubx_enable(d, 0x30, 1);
    io_printf("Collecting satellite positions for %d s...\n", seconds);
    io_flush();
    int rc = 0;
    ULONGLONG end = run_end(seconds);
    while (running(end)) {
        int r = input_read(d, 100);
        if (r < 0) { io_eprintf("Read error %lu - device unplugged?\n", plat_last_error()); rc = 1; break; }
        if (r == 1 && (d->inbuf[2] & 0x80))
            for (int i = 3; i < d->in_len; i++) ubx_feed(&u, d->inbuf[i], &g);
    }
    ubx_enable(d, 0x35, 0);
    ubx_enable(d, 0x30, 0);
    if (rc) return rc;
    if (!g.nsky) { io_printf("No satellite positions received.\n"); return 1; }

    sky_print(&g);
    io_printf("\nSat  Elev  Azim  C/N0  Used\n");
    int used = 0;
    for (int i = 0; i < g.nsky; i++) {
        io_printf("%c%02d  %4d  %4d  ", g.sky[i].sys, g.sky[i].id, g.sky[i].el, g.sky[i].az);
        if (g.sky[i].cno) io_printf("%4d  %s\n", g.sky[i].cno, g.sky[i].used ? "yes" : "no");
        else io_printf("   -  no\n");
        used += g.sky[i].used;
    }
    io_printf("%d satellite%s with a position, %d used in the fix.\n", g.nsky, g.nsky == 1 ? "" : "s", used);
    io_printf("G GPS, R GLONASS, E Galileo, B BeiDou, S SBAS, J QZSS.\n");
    return 0;
}

/* ------------------------------------------------------------------ */
/* NMEA 0183 output                                                     */
/* ------------------------------------------------------------------ */

#define NMEA_FRESH   5000              /* ms: older data is left out */

const char *const nmea_names[NS_COUNT] = { "RMC", "GGA", "ZDA", "GSA", "GSV", "VTG", "GLL" };
#define POS_ROUND_DEG 0.01             /* about 1.1 km north-south, less east-west */
static const nmea_opts_t nmea_defaults = { NS_DEFAULT, TALK_AUTO, POS_EXACT };

/* "RMC,GGA,VTG" -> a mask; 0 if a name is unknown or the list is empty. */
static unsigned nmea_parse_sentences(const char *list)
{
    unsigned mask = 0;
    while (list && *list) {
        size_t n = strcspn(list, ",");
        int k = 0;
        while (k < NS_COUNT && !(n == 3 && !strncasecmp(list, nmea_names[k], 3))) k++;
        if (k == NS_COUNT) return 0;
        mask |= 1u << k;
        list += n + (list[n] == ',');
    }
    return mask;
}

/* Appends "$body*CS\r\n"; CS is the exclusive OR of the body's characters. */
static void nmea_add(char *out, int *len, const char *body)
{
    unsigned sum = 0;
    for (const char *p = body; *p; p++) sum ^= (unsigned char)*p;
    if (*len < NMEA_MAX - 100) *len += snprintf(out + *len, NMEA_MAX - *len, "$%s*%02X\r\n", body, sum);
}

/* Degrees as NMEA's degrees-and-minutes with a hemisphere letter: "5128.67380,N". */
static void nmea_angle(char *t, size_t n, double deg, int deg_digits, char plus, char minus)
{
    long long u = llround(fabs(deg) * 60 * 100000);       /* 1e-5 minutes, so 60.00000 cannot appear */
    snprintf(t, n, "%0*d%08.5f,%c", deg_digits, (int)(u / 6000000), (u % 6000000) / 100000.0,
             deg < 0 ? minus : plus);
}

/* The number NMEA uses for a satellite. */
static int nmea_sv(char sys, int id)
{
    if (sys == 'S') return id - 87;                        /* SBAS 120..151 -> 33..64 */
    if (sys == 'R') return id <= 32 ? id + 64 : id;        /* GLONASS slot -> 65.. */
    return id;
}

/* One second of sentences from the latest receiver data: RMC, GGA, ZDA, GSA and GSV.
   Returns the number of bytes, 0 if there is no current position message. */
int nmea_build(const gpsstate_t *g, const nmea_opts_t *o, char *out)
{
    static const char systems[] = "GSREBJ";
    int len = 0;
    DWORD now = plat_tick_ms();
    if (!g->have_pvt || now - g->pvt_tick > NMEA_FRESH) return 0;
    int sats = g->nsky && now - g->sat_tick < NMEA_FRESH;
    int dops = g->dop_tick && now - g->dop_tick < NMEA_FRESH;
    int fix = g->fix_ok && g->fix >= 2 && g->fix <= 4;
    int date_ok = g->valid & 1, time_ok = g->valid & 2;

    /* "GN" when anything but GPS and SBAS is in the fix, else "GP" */
    const char *talker = "GP";
    for (int i = 0; sats && i < g->nsky; i++)
        if (g->sky[i].used && g->sky[i].sys != 'G' && g->sky[i].sys != 'S') talker = "GN";
    if (o->talker == TALK_GP) talker = "GP";             /* for programs that know only GP */
    if (o->talker == TALK_GN) talker = "GN";
    unsigned want = o->sentences;
    int position = hide_pos() ? POS_NONE : o->position;
    int where = fix && position != POS_NONE;         /* position fields filled in */

    /* the receiver reports several times a second, and "nano" may even point to the second before */
    int year = g->year, mon = g->mon, day = g->day, hh = g->hh, mm = g->mm, ss = g->ss, cs = 0;
    long long utc;
    if (date_ok && time_ok && pvt_utc(g, &utc)) {
        unsigned long long f = (unsigned long long)(utc + NTP_1900 + 50000);       /* nearest 10 ms */
        plat_tm_t st;
        if (plat_100ns_to_tm((int64_t)f, &st)) {
            year = st.year; mon = st.mon; day = st.day;
            hh = st.hour; mm = st.min; ss = st.sec; cs = st.ms / 10;
        }
    }

    char b[192], tm[16] = "", date[16] = "", lat[24] = ",", lon[24] = ",";
    if (time_ok) snprintf(tm, sizeof tm, "%02d%02d%02d.%02d", hh, mm, ss, cs);
    if (date_ok) snprintf(date, sizeof date, "%02d%02d%02d", day, mon, year % 100);
    double plat = g->lat, plon = g->lon, palt = g->alt;
    if (position == POS_ROUNDED) {
        plat = round(plat / POS_ROUND_DEG) * POS_ROUND_DEG;
        plon = round(plon / POS_ROUND_DEG) * POS_ROUND_DEG;
        palt = round(palt / 10) * 10;
    }
    if (where) {
        nmea_angle(lat, sizeof lat, plat, 2, 'N', 'S');
        nmea_angle(lon, sizeof lon, plon, 3, 'E', 'W');
    }

    char speed[16] = "", course[16] = "", kmh[16] = "";
    if (where) {
        snprintf(speed, sizeof speed, "%.2f", g->speed * 3600 / 1852);       /* knots */
        snprintf(kmh, sizeof kmh, "%.2f", g->speed * 3.6);
        if (g->speed > 0.5) snprintf(course, sizeof course, "%.1f", g->course);   /* meaningless when still */
    }
    if (want & NS_RMC) {
        snprintf(b, sizeof b, "%sRMC,%s,%c,%s,%s,%s,%s,%s,,,%c", talker, tm, fix ? 'A' : 'V', lat, lon,
                 speed, course, date, fix ? 'A' : 'N');
        nmea_add(out, &len, b);
    }
    if (want & NS_VTG) {
        snprintf(b, sizeof b, "%sVTG,%s,T,,M,%s,N,%s,K,%c", talker, course, speed, kmh, fix ? 'A' : 'N');
        nmea_add(out, &len, b);
    }

    char quality[64] = ",,,";          /* altitude, M, geoid separation, M */
    char hdop[16] = "";
    if (dops && fix) snprintf(hdop, sizeof hdop, "%.2f", g->hdop);
    if (where) snprintf(quality, sizeof quality, "%.1f,M,%.1f,M", palt, g->height - g->alt);
    if (want & NS_GGA) {
        snprintf(b, sizeof b, "%sGGA,%s,%s,%s,%d,%02d,%s,%s,,", talker, tm, lat, lon, fix ? 1 : 0,
                 fix ? (g->num_sv > 99 ? 99 : g->num_sv) : 0, hdop, quality);
        nmea_add(out, &len, b);
    }
    if ((want & NS_GLL) && position != POS_NONE) {    /* GLL is nothing but a position */
        snprintf(b, sizeof b, "%sGLL,%s,%s,%s,%c,%c", talker, lat, lon, tm, fix ? 'A' : 'V', fix ? 'A' : 'N');
        nmea_add(out, &len, b);
    }

    if ((want & NS_ZDA) && time_ok && date_ok) {
        snprintf(b, sizeof b, "%sZDA,%s,%02d,%02d,%04d,00,00", talker, tm, day, mon, year);
        nmea_add(out, &len, b);
    }

    /* GSA: the satellites in the fix, one sentence per system, twelve at most */
    char dop3[48] = ",,";
    if (dops && fix) snprintf(dop3, sizeof dop3, "%.2f,%.2f,%.2f", g->pdop, g->hdop, g->vdop);
    int mode = !fix ? 1 : g->fix == 2 ? 2 : 3, sentences = 0;
    for (const char *sys = systems; (want & NS_GSA) && sats && fix && *sys; sys++) {
        int ids[12], n = 0;
        for (int i = 0; i < g->nsky && n < 12; i++)
            if (g->sky[i].sys == *sys && g->sky[i].used) ids[n++] = nmea_sv(*sys, g->sky[i].id);
        if (!n) continue;
        int at = snprintf(b, sizeof b, "%sGSA,A,%d", talker, mode);
        for (int k = 0; k < 12; k++)
            at += k < n ? snprintf(b + at, sizeof b - at, ",%02d", ids[k]) : snprintf(b + at, sizeof b - at, ",");
        snprintf(b + at, sizeof b - at, ",%s", dop3);
        nmea_add(out, &len, b);
        sentences++;
    }
    if (!sentences && (want & NS_GSA)) {
        snprintf(b, sizeof b, "%sGSA,A,1,,,,,,,,,,,,,,,", talker);
        nmea_add(out, &len, b);
    }

    /* GSV: everything in view, four satellites a sentence; SBAS counts as GPS */
    static const struct { const char *talker; char a, b; } view[] = {
        { "GP", 'G', 'S' }, { "GL", 'R', 'R' }, { "GA", 'E', 'E' }, { "GB", 'B', 'B' }, { "GQ", 'J', 'J' },
    };
    for (int v = 0; (want & NS_GSV) && sats && v < (int)(sizeof view / sizeof view[0]); v++) {
        int list[96], n = 0;
        for (int i = 0; i < g->nsky; i++)
            if (g->sky[i].sys == view[v].a || g->sky[i].sys == view[v].b) list[n++] = i;
        int total = (n + 3) / 4;
        for (int m = 0; m < total; m++) {
            int at = snprintf(b, sizeof b, "%sGSV,%d,%d,%02d", view[v].talker, total, m + 1, n);
            for (int k = 4 * m; k < n && k < 4 * m + 4; k++) {
                int i = list[k];
                at += snprintf(b + at, sizeof b - at, ",%02d,%02d,%03d,", nmea_sv(g->sky[i].sys, g->sky[i].id),
                               g->sky[i].el, g->sky[i].az % 360);
                if (g->sky[i].cno) at += snprintf(b + at, sizeof b - at, "%02d", g->sky[i].cno);
            }
            nmea_add(out, &len, b);
        }
    }
    return len;
}

/* Listens on this PC only, or on every network interface when lan is set. Returns 0 on success. */
int nmea_open(nmea_server_t *s, int port, int lan)
{
    memset(s, 0, sizeof *s);
    for (int i = 0; i < NMEA_CLIENTS; i++) s->client[i] = PLAT_SOCK_INVALID;
    if (port < 1 || port > 65535 || plat_net_init()) return -1;
    s->listener = plat_tcp_listen(port, lan, 4);         /* nobody else may take over the port */
    if (s->listener == PLAT_SOCK_INVALID) {
        plat_net_done();
        return -1;
    }
    s->up = 1;
    return 0;
}

void nmea_drop(nmea_server_t *s, int i)
{
    plat_sock_close(s->client[i]);
    s->client[i] = PLAT_SOCK_INVALID;
}

/* Takes new connections and notices closed ones. Returns how many programs are connected. */
int nmea_poll(nmea_server_t *s)
{
    if (!s->up) return 0;
    for (;;) {
        plat_addr_t a;
        plat_sock_t c = plat_tcp_accept(s->listener, &a);
        if (c == PLAT_SOCK_INVALID) break;
        int i = 0;
        while (i < NMEA_CLIENTS && s->client[i] != PLAT_SOCK_INVALID) i++;
        if (i < NMEA_CLIENTS) {
            s->client[i] = c;
            s->from[i] = a;
            plat_local_tm(&s->since[i]);
        }
        else plat_sock_close(c);
    }
    int n = 0;
    for (int i = 0; i < NMEA_CLIENTS; i++) {
        if (s->client[i] == PLAT_SOCK_INVALID) continue;
        char ignored[256];                                /* the output is one-way */
        int r = plat_sock_recv(s->client[i], ignored, sizeof ignored);
        /* 0 only means the program has finished sending ("nc -N", a script with no input): it may
           still read. One that has really gone is dropped when a send to it fails. */
        if (r < 0 && !plat_sock_would_block()) nmea_drop(s, i);
        else n++;
    }
    return n;
}

/* "192.168.1.20:51234, since 23:10:04" for a connected program. */
void nmea_client_text(const nmea_server_t *s, int i, char *t, size_t n)
{
    const unsigned char *ip = s->from[i].ip;
    snprintf(t, n, "%u.%u.%u.%u:%u, since %02d:%02d:%02d", ip[0], ip[1], ip[2], ip[3], (unsigned)s->from[i].port,
             s->since[i].hour, s->since[i].min, s->since[i].sec);
}

/* A program that cannot keep up is disconnected, so it never delays the others. */
void nmea_send(nmea_server_t *s, const char *data, int len)
{
    for (int i = 0; s->up && i < NMEA_CLIENTS; i++)
        if (s->client[i] != PLAT_SOCK_INVALID && plat_sock_send(s->client[i], data, len) != len) nmea_drop(s, i);
}

void nmea_close(nmea_server_t *s)
{
    if (!s->up) return;
    for (int i = 0; i < NMEA_CLIENTS; i++)
        if (s->client[i] != PLAT_SOCK_INVALID) nmea_drop(s, i);
    plat_sock_close(s->listener);
    plat_net_done();
    s->up = 0;
}

/* True for the first position message seen in each second of GPS time, so output is once a second. */
int nmea_due(const gpsstate_t *g, long long *last)
{
    long long utc, second;
    if (!g->have_pvt) return 0;
    if ((g->valid & 3) == 3 && pvt_utc(g, &utc)) second = (utc + 50000) / 10000000;
    else second = plat_tick_ms() / 1000;                  /* no time yet: go by the PC */
    if (second == *last) return 0;
    *last = second;
    return 1;
}

static int cmd_nmea(dev_t_ *d, int seconds, int port, int lan, int echo, const nmea_opts_t *o)
{
    static const int wanted[] = { 0x07, 0x04, 0x35, 0x30 };    /* PVT, DOP, SAT, SVINFO */
    nmea_server_t server;
    int position = hide_pos() ? POS_NONE : o->position;        /* for the text: nmea_build() asks hide_pos() every time */
    if (nmea_open(&server, port, lan)) {
        listen_error(port, "NMEA");
        return 1;
    }
    io_printf("NMEA 0183 on %s port %d%s. Press Ctrl+C to stop.\n", lan ? "every network interface," : "127.0.0.1",
           port, !lan ? "" : position == POS_NONE ? " - other computers can connect"
                 : " - other computers can read your position");
    io_printf("Sentences:");
    for (int k = 0; k < NS_COUNT; k++) if (o->sentences & (1u << k)) io_printf(" %s", nmea_names[k]);
    io_printf(". Talker: %s. Position: %s.\n", o->talker == TALK_GP ? "always GP" : o->talker == TALK_GN ? "always GN"
           : "GP or GN", position == POS_ROUNDED ? "rounded to about 1 km" : position == POS_NONE ? "left out" : "exact");
    io_flush();
    ubx_t u = { 0 };
    gpsstate_t g = { 0 };
    break_on();
    for (int i = 0; i < 4; i++) ubx_enable(d, wanted[i], 1);
    long long sent = 0;
    int clients = 0, rc = 0;
    char out[NMEA_MAX];
    ULONGLONG end = run_end(seconds);
    while (running(end)) {
        int r = input_read(d, 100);
        if (r < 0) { io_eprintf("Read error %lu - device unplugged?\n", plat_last_error()); rc = 1; break; }
        if (r == 1 && (d->inbuf[2] & 0x80))
            for (int i = 3; i < d->in_len; i++) ubx_feed(&u, d->inbuf[i], &g);
        part_programs(0, &server);
        int n = nmea_poll(&server);
        if (n != clients) {
            io_printf("%d program%s connected", n, n == 1 ? "" : "s");
            for (int i = 0, first = 1; i < NMEA_CLIENTS; i++)
                if (server.client[i] != PLAT_SOCK_INVALID) {
                    char who[64];
                    nmea_client_text(&server, i, who, sizeof who);
                    io_printf("%s%.*s", first ? ": " : "; ", (int)strcspn(who, ","), who);
                    first = 0;
                }
            io_printf(".\n");
            io_flush();
            clients = n;
        }
        if (nmea_due(&g, &sent)) {
            int len = nmea_build(&g, o, out);
            if (len) {
                nmea_send(&server, out, len);
                if (echo) { io_printf("%.*s", len, out); io_flush(); }
            }
        }
    }
    for (int i = 0; i < 4; i++) ubx_enable(d, wanted[i], 0);
    nmea_close(&server);
    part_programs(0, NULL);
    return rc;
}

/* ------------------------------------------------------------------ */
/* NTP time server                                                      */
/* ------------------------------------------------------------------ */

#define NTP_SPAN   300000000LL                     /* 30 s in 100 ns: older messages are not used */
#define NTP_READY  4                               /* messages needed before serving, */
#define NTP_SETTLE 100000000LL                     /* spread over at least 10 s: on the real device the
                                                      best (least delayed) offset was found only after 7 s */
#define NTP_STALE  50000000LL                      /* 5 s in 100 ns: then unsynchronised */

/* Guards the samples. Outside the struct so it survives the server being stopped and started. */
static plat_rwlock_t ntp_lock = PLAT_RWLOCK_INIT;

/* A message can only arrive late, never early, so the largest offset had the least delay. */
static long long ntp_best(const ntp_server_t *s)
{
    long long best = LLONG_MIN;
    for (int i = 0; i < s->n; i++)
        if (s->last_mono - s->when[i] <= NTP_SPAN && s->offset[i] > best) best = s->offset[i];
    return best;
}

/* Takes the time from the latest NAV-PVT, if it is new and the receiver vouches for it.
   Call for every message: the more there are, the better the chance of one with little delay. */
void ntp_feed(ntp_server_t *s, const gpsstate_t *g)
{
    long long utc;
    leap_t leap;
    leap_state(g, &leap);
    plat_atomic_xchg(&s->leap, leap.indicator);
    plat_rwlock_write(&ntp_lock);
    if (s->up && g->have_pvt && g->pvt_mono != s->seen) {
        s->seen = g->pvt_mono;
        /* valid date, valid time, no unresolved whole seconds; a leap second (:60) is skipped */
        if (g->fix_ok && g->fix >= 2 && g->fix <= 5 && (g->valid & 7) == 7 && g->ss <= 59 && pvt_utc(g, &utc)) {
            long long off = utc - g->pvt_mono;
            /* start again after a gap or a jump of more than a second */
            if (s->n && (g->pvt_mono - s->last_mono > NTP_STALE || llabs(off - ntp_best(s)) > 10000000))
                s->n = s->next = 0;
            if (!s->n) s->first_mono = g->pvt_mono;
            s->offset[s->next] = off;
            s->when[s->next] = g->pvt_mono;
            s->next = (s->next + 1) % NTP_WINDOW;
            if (s->n < NTP_WINDOW) s->n++;
            s->last_mono = g->pvt_mono;
        }
    }
    plat_rwlock_write_done(&ntp_lock);
}

/* The time at counter value mono, and when GPS last confirmed it. Returns 0 while unsynchronised. */
int ntp_time(ntp_server_t *s, long long mono, long long *now, long long *confirmed)
{
    plat_rwlock_read(&ntp_lock);
    int ok = s->n >= NTP_READY && s->last_mono - s->first_mono >= NTP_SETTLE && mono - s->last_mono <= NTP_STALE;
    if (ok) {
        long long off = ntp_best(s) + (long long)s->delay_ms * 10000;
        if (now) *now = mono + off;
        if (confirmed) *confirmed = s->last_mono + off;
    }
    plat_rwlock_read_done(&ntp_lock);
    return ok;
}

/* 100 ns since 1900 as an NTP timestamp: seconds, then the fraction in 1/2^32 s. */
static void ntp_stamp(unsigned char *p, long long t)
{
    uint32_t sec = (uint32_t)(t / 10000000);
    uint32_t frac = (uint32_t)(((unsigned long long)(t % 10000000) << 32) / 10000000);
    for (int i = 0; i < 4; i++) {
        p[i] = (unsigned char)(sec >> (24 - 8 * i));
        p[4 + i] = (unsigned char)(frac >> (24 - 8 * i));
    }
}

PLAT_THREAD_FN(ntp_thread)
{
    ntp_server_t *s = arg;
    while (!s->stop) {
        if (plat_sock_wait(s->sock, 200) <= 0) continue;
        unsigned char q[512], r[48] = { 0 };
        plat_addr_t from;
        int n = plat_sock_recvfrom(s->sock, q, sizeof q, &from);
        long long arrived = mono_100ns(), received, confirmed, sent;
        /* only answer client requests, and never with more than was sent */
        if (n < 48) continue;
        int version = q[0] >> 3 & 7, mode = q[0] & 7;
        if (version < 1 || version > 4) continue;
        if (mode != 3 && !(mode == 0 && version == 1)) continue;   /* NTP version 1 has no mode: 0 */
        int ok = ntp_time(s, arrived, &received, &confirmed);
        r[0] = (unsigned char)((ok ? s->leap : 3) << 6 | version << 3 | 4);   /* 3 = unsynchronised */
        r[1] = ok ? 1 : 16;                                             /* stratum; 16 = unsynchronised */
        r[2] = q[2];                                                    /* poll interval */
        r[3] = (unsigned char)-20;                                      /* precision, 2^-20 s */
        r[9] = 0; r[10] = 0x19; r[11] = 0x99;                           /* root dispersion 0.1 s */
        if (ok) memcpy(r + 12, "GPS", 4);
        memcpy(r + 24, q + 40, 8);                                      /* the client's own stamp */
        if (ok) {
            ntp_stamp(r + 16, confirmed);
            ntp_stamp(r + 32, received);
            if (!ntp_time(s, mono_100ns(), &sent, NULL)) sent = received;
            ntp_stamp(r + 40, sent);
        }
        if (plat_sock_sendto(s->sock, r, sizeof r, &from) == sizeof r)
            plat_atomic_inc(&s->requests);
    }
    return 0;
}

void ntp_close(ntp_server_t *s)
{
    if (!s->up) return;
    plat_atomic_xchg(&s->stop, 1);
    plat_thread_join(s->thread);
    plat_sock_close(s->sock);
    plat_net_done();
    plat_rwlock_write(&ntp_lock);
    s->up = 0;
    plat_rwlock_write_done(&ntp_lock);
}

/* Listens on this PC only, or on every network interface when lan is set.
   Returns 0 on success, otherwise the socket error. */
int ntp_open(ntp_server_t *s, int port, int lan, int delay_ms)
{
    plat_rwlock_write(&ntp_lock);
    memset(s, 0, sizeof *s);
    plat_rwlock_write_done(&ntp_lock);
    s->delay_ms = delay_ms;
    if (port < 1 || port > 65535) return PLAT_SOCK_EINVAL;
    int err = plat_net_init();
    if (err) return err;
    s->sock = plat_udp_open(port, lan);              /* nobody else may take over the port */
    if (s->sock == PLAT_SOCK_INVALID || plat_thread_start(&s->thread, ntp_thread, s)) {
        err = plat_sock_error();
        if (s->sock != PLAT_SOCK_INVALID) plat_sock_close(s->sock);
        plat_net_done();
        return err ? err : -1;
    }
    plat_thread_raise_priority(s->thread);
    plat_rwlock_write(&ntp_lock);
    s->up = 1;
    plat_rwlock_write_done(&ntp_lock);
    return 0;
}

#ifdef _WIN32
#define NTP_PORT_HOLDER "The Windows Time service usually holds it."
#else
#define NTP_PORT_HOLDER "A time server such as chrony or ntpsec usually holds it; 'sudo ss -ulpn' shows which."
#endif

/* Call right after ntp_open() failed. */
void ntp_port_error(char *t, size_t n, int port)
{
    if (port_denied(t, n, port)) return;
    snprintf(t, n, port == NTP_PORT ? "Cannot use port %d. " NTP_PORT_HOLDER
                                    : "Cannot use port %d. Is another program using it?", port);
}

/* This PC's network addresses, separated by spaces. Call only while a server is open. */
void lan_addresses(char *t, size_t n)
{
    plat_lan_addresses(t, n);
}

static int cmd_ntp(dev_t_ *d, int seconds, int port, int lan, int delay_ms)
{
    static ntp_server_t server;
    if (ntp_open(&server, port, lan, delay_ms)) {
        char t[320];
        ntp_port_error(t, sizeof t, port);
        io_eprintf("%s\n", t);
        return 1;
    }
    io_printf("NTP on %s UDP port %d%s. Press Ctrl+C to stop.\n", lan ? "every network interface," : "127.0.0.1",
           port, lan ? " - other computers can ask this PC for the time" : "");
    if (lan) {
        char ips[256];
        lan_addresses(ips, sizeof ips);
        io_printf("This PC's addresses: %s\n", ips);
    }
    io_printf("Waiting for GPS time.\n");
    io_flush();
    ubx_t u = { 0 };
    gpsstate_t g = { 0 };
    break_on();
    ubx_enable(d, 0x07, 1);
    ubx_enable(d, LEAP_MSG, LEAP_RATE);
    DWORD start = plat_tick_ms(), reported = start;
    int synced = 0, rc = 0;
    LONG answered = 0;
    ULONGLONG end = run_end(seconds);
    while (running(end)) {
        int r = input_read(d, 100);
        if (r < 0) { io_eprintf("Read error %lu - device unplugged?\n", plat_last_error()); rc = 1; break; }
        if (r == 1 && (d->inbuf[2] & 0x80))
            for (int i = 3; i < d->in_len; i++) ubx_feed(&u, d->inbuf[i], &g);
        ntp_feed(&server, &g);
        int ok = ntp_time(&server, mono_100ns(), NULL, NULL);
        if (ok != synced) {
            synced = ok;
            io_printf(ok ? "Serving GPS time.\n" : "GPS time lost: answering as unsynchronised.\n");
            io_flush();
        }
        part_requests(1, ok ? 2 : 1, server.requests);
        if (server.requests != answered && plat_tick_ms() - reported >= 1000) {
            reported = plat_tick_ms();
            answered = server.requests;
            io_printf("%ld request%s answered.\n", answered, answered == 1 ? "" : "s");
            io_flush();
        }
    }
    ubx_enable(d, 0x07, 0);
    ubx_enable(d, LEAP_MSG, 0);
    ntp_close(&server);
    part_requests(1, 0, 0);
    return rc;
}

/* ------------------------------------------------------------------ */
/* Monitoring: status over HTTP, raw UBX over TCP, alert actions,       */
/* frequency stability and diagnostics (shared with the GUI)           */
/* ------------------------------------------------------------------ */

static void utc_now_text(char *t, size_t n)
{
    plat_tm_t s;
    plat_utc_tm(&s);
    snprintf(t, n, "%04d-%02d-%02dT%02d:%02d:%02dZ", s.year, s.mon, s.day, s.hour, s.min, s.sec);
}

/* The receiver values the status shows, each only while fresh; returns which are there. */
static void status_fresh(const status_t *s, int *pvt, int *clk, int *sat)
{
    DWORD now = plat_tick_ms();
    const gpsstate_t *g = s->g;
    *pvt = s->connected && g && g->have_pvt && now - g->pvt_tick < LOG_STALE_MS;
    *clk = s->connected && g && g->have_clk && now - g->clk_tick < LOG_STALE_MS;
    *sat = s->connected && g && g->nsat && now - g->sat_tick < LOG_STALE_MS;
}

static const char *fix_name(int fix)
{
    static const char *fx[] = { "none", "DR", "2D", "3D", "GNSS+DR", "time" };
    return fix >= 0 && fix < 6 ? fx[fix] : "?";
}

/* The serial as safe text for JSON and Prometheus labels: letters, digits, dot, dash and underscore only. */
static const char *serial_safe(const status_t *s, char *o, size_t n)
{
    size_t k = 0;
    for (const char *p = s->serial; *p && k + 1 < n; p++)
        if (isalnum((unsigned char)*p) || *p == '.' || *p == '-' || *p == '_') o[k++] = *p;
    o[k] = 0;
    return o;
}

/* JSON for /status. Missing values are null, so a dashboard can tell "unknown" from zero. */
static int status_json(const status_t *s, char *o, size_t n)
{
    int pvt, clk, sat, k = 0;
    char now[64], ser[64];
    status_fresh(s, &pvt, &clk, &sat);
    utc_now_text(now, sizeof now);
    const gpsstate_t *g = s->g;
    int up = s->connected && s->reports;
#define J(...) do { if (k < (int)n) k += snprintf(o + k, n - k, __VA_ARGS__); } while (0)
    J("{\n  \"app\": \"LBE-Mini GPSDO Control\",\n  \"version\": \"%s\",\n  \"time_utc\": \"%s\",\n", MINIGPS_VERSION, now);
    J("  \"device\": { \"connected\": %s, \"serial\": ", s->connected ? "true" : "false");
    if (s->connected && *serial_safe(s, ser, sizeof ser)) J("\"%s\" },\n", ser); else J("null },\n");
    if (up) J("  \"gps\": { \"signal\": %s, ", (s->flags & 1) ? "false" : "true");
    else J("  \"gps\": { \"signal\": null, ");
    if (pvt) J("\"fix\": \"%s\", \"fix_ok\": %s, ", fix_name(g->fix), g->fix_ok ? "true" : "false");
    else J("\"fix\": null, \"fix_ok\": null, ");
    if (sat) J("\"satellites_used\": %d, \"satellites_seen\": %d, \"best_cno_dbhz\": %d },\n", g->sats_used, g->sats_seen, g->best_cno);
    else J("\"satellites_used\": null, \"satellites_seen\": null, \"best_cno_dbhz\": null },\n");
    if (up && !(s->flags & 2) && s->have_ready && s->lock.known) {
        static const char *const how[] = { "exact", "about", "at least" };
        char when[64];
        lock_since_parts(&s->lock, when, sizeof when, NULL, 0);
        const char *day = strstr(when, "since ") + 6;
        if (!strncmp(day, "about ", 6)) day += 6;
        J("  \"pll\": { \"locked\": true, \"locked_since\": \"%.10sT%.8sZ\", \"locked_since_unix\": %lld, \"locked_for_s\": %lld, \"since_is\": \"%s\" },\n",
          day, day + 11, s->lock.utc, s->lock.seconds, how[s->lock.how]);
    } else if (up) J("  \"pll\": { \"locked\": %s },\n", (s->flags & 2) ? "false" : "true");
    else J("  \"pll\": { \"locked\": null },\n");
    if (up && s->holdover_s >= 0) J("  \"holdover_s\": %ld,\n", s->holdover_s); else J("  \"holdover_s\": null,\n");
    if (up) J("  \"signal_losses\": %d,\n", s->losses); else J("  \"signal_losses\": null,\n");
    if (clk) J("  \"clock\": { \"drift_ns_s\": %ld, \"bias_ns\": %ld, \"freq_accuracy_ps_s\": %lu },\n",
               g->clk_drift_nss, g->clk_bias_ns, g->facc_ps);
    else J("  \"clock\": null,\n");
    if (pvt && tacc_known(g)) J("  \"time\": { \"accuracy_ns\": %lu, ", (unsigned long)g->tacc_ns);
    else J("  \"time\": { \"accuracy_ns\": null, ");
    if (up && s->have_offset) J("\"computer_offset_ms\": %.1f, ", s->computer_offset_ms);
    else J("\"computer_offset_ms\": null, ");
    leap_t leap;
    if (s->connected && g && leap_state(g, &leap)) J("\"leap_second\": { \"change\": %d, \"in_s\": %ld } },\n", leap.change, leap.in_s);
    else J("\"leap_second\": null },\n");
    if (up && s->have_ready)
        J("  \"ready\": { \"state\": \"%s\", \"locked_s\": %ld, \"limit_s\": %d },\n",
          s->ready.state == READY_YES ? "ready" : s->ready.state == READY_SETTLING ? "settling" : "no", s->ready.locked_s, s->ready.limit_s);
    else J("  \"ready\": null,\n");
    if (s->connected && s->have_plan)
        J("  \"output\": { \"enabled\": %s, \"frequency_hz\": %.*f, \"drive_ma\": %d },\n",
          s->enabled ? "true" : "false", plan_places(&s->plan), plan_fout(&s->plan), drive_ma[s->drive & 3]);
    else J("  \"output\": null,\n");
    k = status_more(s, sat, o, k, (int)n);              /* satellites and last alerts */
    J("  \"alerts_raised\": %u", s->alerts);
    if (s->have_day)
        J(",\n  \"last_24h\": { \"gps_signal_pct\": %.2f, \"pll_locked_pct\": %.2f, \"gps_losses\": %u, \"longest_loss_s\": %u }",
          s->day_gps_pct, s->day_pll_pct, s->day_losses, s->day_longest_s);
    J("\n}\n");
#undef J
    return k < (int)n ? k : (int)n - 1;
}

/* Prometheus text format for /metrics. A value that is not known is left out, as Prometheus expects. */
static int status_metrics(const status_t *s, char *o, size_t n)
{
    int pvt, clk, sat, k = 0;
    char ser[64];
    status_fresh(s, &pvt, &clk, &sat);
    const gpsstate_t *g = s->g;
    int up = s->connected && s->reports;
#define M(name, help, ...) do { if (k < (int)n) k += snprintf(o + k, n - k, "# HELP " name " " help "\n# TYPE " name " gauge\n" name " " __VA_ARGS__); } while (0)
    M("gpsdo_info", "Program version and device serial.", "%s", "");
    if (k < (int)n) k--;                                       /* the label set goes before the value */
    if (k < (int)n) k += snprintf(o + k, n - k, "{version=\"%s\",serial=\"%s\"} 1\n", MINIGPS_VERSION, s->connected ? serial_safe(s, ser, sizeof ser) : "");
    M("gpsdo_up", "1 when the device is connected and reporting.", "%d\n", up);
    if (up) {
        M("gpsdo_gps_signal", "1 when the device has GPS signal.", "%d\n", !(s->flags & 1));
        M("gpsdo_pll_locked", "1 when the output PLL is locked.", "%d\n", !(s->flags & 2));
        M("gpsdo_holdover_seconds", "Seconds in holdover, 0 when not.", "%ld\n", s->holdover_s < 0 ? 0 : s->holdover_s);
        M("gpsdo_signal_losses", "Signal losses counted by the device.", "%d\n", s->losses);
        if (s->have_ready && s->lock.known) M("gpsdo_pll_locked_since_seconds", "Unix time since when the PLL is locked.", "%lld\n", s->lock.utc);
        if (s->have_ready) M("gpsdo_ready", "1 when the PLL has been locked for the set time.", "%d\n", s->ready.state == READY_YES);
    }
    if (pvt && tacc_known(g)) M("gpsdo_time_accuracy_ns", "Receiver time accuracy estimate, ns, without the USB delay.", "%lu\n", (unsigned long)g->tacc_ns);
    if (pvt) M("gpsdo_fix_type", "0 none, 1 DR, 2 2D, 3 3D, 4 GNSS+DR, 5 time.", "%d\n", g->fix);
    if (sat) {
        M("gpsdo_satellites_used", "Satellites used in the fix.", "%d\n", g->sats_used);
        M("gpsdo_satellites_seen", "Satellites with a signal.", "%d\n", g->sats_seen);
        M("gpsdo_best_cno_dbhz", "Strongest satellite signal, dBHz.", "%d\n", g->best_cno);
    }
    if (clk) {
        M("gpsdo_clock_drift_ns_per_s", "Receiver clock drift, ns/s.", "%ld\n", g->clk_drift_nss);
        M("gpsdo_clock_bias_ns", "Receiver clock bias, ns.", "%ld\n", g->clk_bias_ns);
        M("gpsdo_freq_accuracy_ps_per_s", "Receiver frequency accuracy estimate, ps/s.", "%lu\n", g->facc_ps);
    }
    if (s->connected && s->have_plan) {
        M("gpsdo_output_enabled", "1 when the output is on.", "%d\n", s->enabled);
        M("gpsdo_output_frequency_hz", "Output frequency of the plan in the device.", "%.*f\n", plan_places(&s->plan), plan_fout(&s->plan));
        M("gpsdo_output_drive_ma", "Output drive strength, mA.", "%d\n", drive_ma[s->drive & 3]);
    }
    M("gpsdo_alerts_raised", "Alerts raised since the program started.", "%u\n", s->alerts);
    if (s->have_day) {
        M("gpsdo_gps_signal_ratio_24h", "Share of the last 24 hours with GPS signal.", "%.5f\n", s->day_gps_pct / 100);
        M("gpsdo_pll_locked_ratio_24h", "Share of the last 24 hours with the PLL locked.", "%.5f\n", s->day_pll_pct / 100);
        M("gpsdo_gps_losses_24h", "GPS signal losses in the last 24 hours.", "%u\n", s->day_losses);
        M("gpsdo_longest_loss_seconds_24h", "Longest GPS signal loss in the last 24 hours, seconds.", "%u\n", s->day_longest_s);
    }
#undef M
    return k < (int)n ? k : (int)n - 1;
}

/* A listening TCP socket on this PC only, or on every interface. Returns PLAT_SOCK_INVALID on failure. */
static plat_sock_t tcp_listen(int port, int lan)
{
    if (port < 1 || port > 65535 || plat_net_init()) return PLAT_SOCK_INVALID;
    plat_sock_t l = plat_tcp_listen(port, lan, 8);
    if (l == PLAT_SOCK_INVALID) {
        plat_net_done();
        return PLAT_SOCK_INVALID;
    }
    return l;
}

int http_open(http_server_t *h, int port, int lan)
{
    memset(h, 0, sizeof *h);
    for (int i = 0; i < HTTP_CLIENTS; i++) h->c[i].s = PLAT_SOCK_INVALID;
    h->listener = tcp_listen(port, lan);
    if (h->listener == PLAT_SOCK_INVALID) return -1;
    h->up = 1;
    h->lan = lan;
    return 0;
}

void http_close(http_server_t *h)
{
    if (!h->up) return;
    for (int i = 0; i < HTTP_CLIENTS; i++)
        if (h->c[i].s != PLAT_SOCK_INVALID) plat_sock_close(h->c[i].s);
    plat_sock_close(h->listener);
    plat_net_done();
    h->up = 0;
}

static void http_send_all(plat_sock_t s, const char *p, int len)
{
    DWORD t0 = plat_tick_ms();
    while (len > 0 && plat_tick_ms() - t0 < 2000) {
        int r = plat_sock_send(s, p, len);
        if (r > 0) { p += r; len -= r; }
        else if (plat_sock_would_block()) plat_sleep_ms(5);
        else break;
    }
}

/* Serves the status pages: /status (JSON), /metrics (Prometheus) and a short index at /. */
void status_answer(const char *path, char *body, size_t n, const char **type, int *code, void *ctx)
{
    const status_t *s = ctx;
    *code = 200;
    if (!strcmp(path, "/status") || !strcmp(path, "/status.json")) { *type = "application/json"; status_json(s, body, n); }
    else if (!strcmp(path, "/metrics")) { *type = "text/plain; version=0.0.4"; status_metrics(s, body, n); }
    else if (!strcmp(path, "/")) {
        *type = "text/plain";
        snprintf(body, n, "LBE-Mini GPSDO Control %s status server\n\n/status   JSON\n/metrics  Prometheus text format\n", MINIGPS_VERSION);
    } else { *code = 404; *type = "text/plain"; snprintf(body, n, "Not found. Try /status or /metrics.\n"); }
}

/* 1 when the request's Host header names this PC by its loopback address, so a web page that
   renames its own site to 127.0.0.1 (DNS rebinding) cannot read the answers. */
/* The Host value is exactly this name, followed by a port or nothing ("localhost.evil.example" is not). */
static int host_is(const char *v, const char *name)
{
    size_t k = strlen(name);
    return !strncasecmp(v, name, k) && strchr(":/?\r\n \t", v[k]) != NULL;   /* strchr also finds the end; / and ?
                                                                               end the host of http://host/path */
}

static int host_local(const char *v)
{
    return host_is(v, "127.0.0.1") || host_is(v, "localhost") || host_is(v, "[::1]");
}

/* The value of the request's Host line, NULL if there is none; *count is how many Host lines there are. */
static const char *http_host(const char *req, int *count)
{
    const char *host = NULL;
    *count = 0;
    for (const char *p = strchr(req, '\n'); p && p[1] && p[1] != '\r' && p[1] != '\n'; p = strchr(p + 1, '\n'))
        if (!strncasecmp(p + 1, "Host:", 5)) {
            const char *v = p + 6;
            while (*v == ' ' || *v == '\t') v++;
            if (!(*count)++) host = v;
        }
    return host;
}

/* The end of the request's header lines within the len bytes read, or 0 when it has not come yet.
   A byte search, so a NUL in the request cannot hide the end. */
static int http_head_end(const char *b, int len)
{
    for (int i = 0; i < len; i++)
        if (b[i] == '\n' && ((i + 1 < len && b[i + 1] == '\n') ||
                             (i + 2 < len && b[i + 1] == '\r' && b[i + 2] == '\n'))) return i + (b[i + 1] == '\n' ? 2 : 3);
    return 0;
}

static const char *http_reason(int code)
{
    switch (code) {
    case 200: return "OK";
    case 400: return "Bad Request";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 431: return "Request Header Fields Too Large";
    default:  return "Method Not Allowed";
    }
}

/* Takes new connections, reads requests and answers them. Call a few times a second. */
void http_poll(http_server_t *h, http_answer_t answer, void *ctx)
{
    if (!h->up) return;
    for (;;) {
        plat_sock_t c = plat_tcp_accept(h->listener, NULL);
        if (c == PLAT_SOCK_INVALID) break;
        int i = 0;
        while (i < HTTP_CLIENTS && h->c[i].s != PLAT_SOCK_INVALID) i++;
        if (i == HTTP_CLIENTS) {                    /* all busy: make room by dropping the longest-idle one */
            int old = 0;
            for (int k = 1; k < HTTP_CLIENTS; k++) if (plat_tick_ms() - h->c[k].since > plat_tick_ms() - h->c[old].since) old = k;
            if (plat_tick_ms() - h->c[old].since < 250) { plat_sock_close(c); continue; }
            plat_sock_close(h->c[old].s);
            i = old;
        }
        h->c[i].s = c; h->c[i].len = 0; h->c[i].since = plat_tick_ms();
    }
    for (int i = 0; i < HTTP_CLIENTS; i++) {
        http_conn_t *c = &h->c[i];
        if (c->s == PLAT_SOCK_INVALID) continue;
        int r = plat_sock_recv(c->s, c->req + c->len, (int)sizeof c->req - 1 - c->len);
        if (r > 0) c->len += r;
        c->req[c->len] = 0;
        int end = http_head_end(c->req, c->len);
        int full = !end && c->len >= (int)sizeof c->req - 1;   /* the header lines do not fit: refused, never half-read */
        if (!end && !full) {
            if (!r || (r < 0 && !plat_sock_would_block()) || plat_tick_ms() - c->since > 3000) {
                plat_sock_close(c->s);
                c->s = PLAT_SOCK_INVALID;
            }
            continue;
        }
        char body[16384], head[1024];               /* per call: the app and its terminal may serve at once; room for
                                                       /status with 64 satellites and escaped alerts, 10 kB */
        const char *out = body, *policy = "";
        const char *type = "text/plain";
        int code = 400, head_only = 0, hosts = 0;
        char method[16] = "", target[sizeof c->req] = "", path[128] = "";
        int major = 0, minor = 0, used = 0;
        int line_ok = !full && !memchr(c->req, 0, end) &&     /* "GET /status HTTP/1.1" */
                      sscanf(c->req, "%15[A-Z] %8191[^ \r\n] HTTP/%1d.%1d%n", method, target, &major, &minor, &used) == 4 &&
                      (c->req[used] == '\r' || c->req[used] == '\n');
        const char *host = line_ok ? http_host(c->req, &hosts) : NULL;
        if (full) {
            code = 431;
            snprintf(body, sizeof body, "The request is too long.\n");
        } else if (!line_ok || hosts > 1 || (!host && (major > 1 || (major == 1 && minor >= 1)))) {
            snprintf(body, sizeof body, "Bad request.\n");      /* HTTP/1.1 needs exactly one Host line */
        } else {
            const char *p = target;
            head_only = !strcmp(method, "HEAD");
            if (!strncasecmp(p, "http://", 7)) {      /* absolute form: its own host counts, not the Host line */
                host = p + 7;
                p = host + strcspn(host, "/");
            }
            if (!h->lan && host && !host_local(host)) {
                code = 403;
                snprintf(body, sizeof body, "This server answers this PC only.\n");
            } else if (!strcmp(method, "GET") || head_only) {
                snprintf(path, sizeof path, "%.*s", (int)strcspn(*p ? p : "/", "?#"), *p ? p : "/");
                if (!strcmp(path, "/") && web_wanted(c->req)) {
                    code = 200; type = "text/html; charset=utf-8"; out = web_page_text(); policy = web_policy();
                } else answer(path, body, sizeof body, &type, &code, ctx);
            } else {
                code = 405;
                snprintf(body, sizeof body, "Only GET and HEAD are served.\n");
            }
        }
        int blen = (int)strlen(out);
        int hlen = snprintf(head, sizeof head, "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %d\r\n"
                            "%s%sX-Content-Type-Options: nosniff\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n",
                            code, http_reason(code), type, blen, code == 405 ? "Allow: GET, HEAD\r\n" : "", policy);
        http_send_all(c->s, head, hlen);
        if (!head_only) http_send_all(c->s, out, blen);
        plat_sock_shutdown_send(c->s);
        plat_sock_close(c->s);
        c->s = PLAT_SOCK_INVALID;
        h->requests++;
    }
}

/* ---- Alert actions: the system log, a command, a webhook ---- */

static void json_escape(char *o, size_t n, const char *s)
{
    size_t k = 0;
    for (; *s && k + 7 < n; s++) {
        if (*s == '"' || *s == '\\') { o[k++] = '\\'; o[k++] = *s; }
        else if ((unsigned char)*s < 32) k += snprintf(o + k, n - k, "\\u%04x", (unsigned char)*s);
        else o[k++] = *s;
    }
    o[k] = 0;
}

/* For checking an address before it is needed, so a typing error shows at once and not at the first alert. */
static int webhook_url_ok(const char *url)
{
    return plat_http_url_ok(url);
}

/* Posts JSON to an http or https URL and waits for the answer (up to about 12 s).
   Returns the HTTP status code, or -1 with err filled in. A redirect is not followed,
   so a 3xx answer is returned as it is. */
static int webhook_post(const char *url, const char *json, char *err, size_t errn)
{
    return plat_http_post_json(url, json, "LBE-Mini GPSDO Control/" MINIGPS_VERSION, err, errn);
}

/* The JSON a webhook receives: "text" for Slack, Mattermost and most others, "content" for Discord. */
static void webhook_json(char *o, size_t n, int raised, const char *line)
{
    char esc[400];
    json_escape(esc, sizeof esc, line);
    snprintf(o, n, "{\"text\":\"LBE-Mini GPSDO Control: %s\",\"content\":\"LBE-Mini GPSDO Control: %s\","
                   "\"raised\":%s,\"app\":\"LBE-Mini GPSDO Control\",\"version\":\"%s\"}",
             esc, esc, raised ? "true" : "false", MINIGPS_VERSION);
}

typedef struct { char url[512]; char json[1024]; void (*done)(int code, const char *err); int ntfy, raised; char line[256]; } hook_job_t;

static int ntfy_post(const char *url, int raised, const char *line, char *err, size_t errn);    /* lbe-mini-gpsdo-control-events.c */

static volatile LONG g_hooks_busy;                  /* webhooks still being sent */

PLAT_THREAD_FN(webhook_thread)
{
    hook_job_t *j = arg;
    char err[128] = "";
    int code = j->ntfy ? ntfy_post(j->url, j->raised, j->line, err, sizeof err) : webhook_post(j->url, j->json, err, sizeof err);
    if (j->done) j->done(code, err);
    free(j);
    plat_atomic_dec(&g_hooks_busy);
    return 0;
}

/* Waits up to ms for webhooks still being sent, so a command that ends right after an alert
   does not cut its post off. */
static void webhook_wait(DWORD ms)
{
    DWORD t0 = plat_tick_ms();
    while (g_hooks_busy > 0 && plat_tick_ms() - t0 < ms) plat_sleep_ms(50);
}

/* Sends in the background, so an alert is never held up by a slow network. done may be NULL. */
void webhook_send(const char *url, int raised, const char *line, void (*done)(int code, const char *err))
{
    webhook_send_as(HOOK_AUTO, url, raised, line, done);
}

void webhook_send_as(int format, const char *url, int raised, const char *line, void (*done)(int code, const char *err))
{
    hook_job_t *j = calloc(1, sizeof *j);
    if (!j) return;
    snprintf(j->url, sizeof j->url, "%s", url);
    webhook_json(j->json, sizeof j->json, raised, line);
    j->ntfy = webhook_uses_ntfy(format, url);
    j->raised = raised;
    snprintf(j->line, sizeof j->line, "%s", line);
    j->done = done;
    plat_atomic_inc(&g_hooks_busy);
    plat_thread_t t;
    if (!plat_thread_start(&t, webhook_thread, j)) plat_thread_detach(t); else { free(j); plat_atomic_dec(&g_hooks_busy); }
}

/* Everything the user asked for when an alert is raised or recovers. */
void alert_act(const actions_t *a, int raised, const char *line, void (*hook_done)(int code, const char *err))
{
    if (!a) return;
    if (a->event_log) plat_event_log(EVENT_SOURCE, raised, line);
    if (a->command[0]) plat_run_alert(a->command, raised, line);
    if (a->webhook[0]) webhook_send_as(a->format, a->webhook, raised, line, hook_done);
}

/* ---- Frequency stability ---- */

/* Overlapping Allan deviation of fractional-frequency samples y[] taken every tau0 seconds; NAN marks a
   missing sample, and averages that touch one are skipped. Fills tau[], adev[] and how many differences
   each used (fewer means less certain) for averaging times tau0 * 1, 2, 4, ... Returns how many. */
int allan(const double *y, int n, double tau0, double *tau, double *adev, int *used, int max)
{
    double *sum = malloc((n + 1) * sizeof *sum);
    int *cnt = malloc((n + 1) * sizeof *cnt), out = 0;
    if (!sum || !cnt) { free(sum); free(cnt); return -1; }       /* out of memory */
    sum[0] = 0; cnt[0] = 0;
    double ref = 0;                                 /* summing y - ref keeps rounding small: a constant gives 0 */
    for (int i = 0; i < n; i++) if (!isnan(y[i])) { ref = y[i]; break; }
    for (int i = 0; i < n; i++) {
        int ok = !isnan(y[i]);
        sum[i + 1] = sum[i] + (ok ? y[i] - ref : 0);
        cnt[i + 1] = cnt[i] + ok;
    }
    for (int m = 1; out < max && 4 * m <= n; m *= 2) {
        double acc = 0;
        int k = 0;
        for (int j = 0; j + 2 * m <= n; j++) {
            if (cnt[j + m] - cnt[j] != m || cnt[j + 2 * m] - cnt[j + m] != m) continue;
            double d = ((sum[j + 2 * m] - sum[j + m]) - (sum[j + m] - sum[j])) / m;
            acc += d * d;
            k++;
        }
        if (k < 2) continue;
        tau[out] = m * tau0;
        adev[out] = sqrt(acc / (2.0 * k));
        used[out] = k;
        out++;
    }
    free(sum);
    free(cnt);
    return out;
}

/* ---- Diagnostics ---- */

/* The part of a diagnostics report anyone can work out: program, system, devices. No position. */
int diag_system(char *o, size_t n)
{
    char os[192];
    plat_os_version(os, sizeof os);
    int k = snprintf(o, n, "LBE-Mini GPSDO Control %s (%s), released %s\n%s\nSimulated device: %s\n",
                     MINIGPS_VERSION, MINIGPS_PLATFORM, MINIGPS_RELEASED, os, g_sim ? "yes" : "no");
    devinfo_t list[16];
    int nd = enum_devices(list, 16);
    if (!nd && k < (int)n) k += snprintf(o + k, n - k, "Devices: none found\n");
    for (int i = 0; i < nd && k < (int)n; i++)
        k += snprintf(o + k, n - k, "Device: %s, serial %s, firmware %x.%02x\n", list[i].product, list[i].serial,
                      list[i].version >> 8, list[i].version & 0xFF);
    return k < (int)n ? k : (int)n - 1;
}

/* The live part: state, receiver and frequency plan. */
int diag_state(const status_t *s, char *o, size_t n)
{
    int pvt, clk, sat, k = 0;
    status_fresh(s, &pvt, &clk, &sat);
    const gpsstate_t *g = s->g;
#define D(...) do { if (k < (int)n) k += snprintf(o + k, n - k, __VA_ARGS__); } while (0)
    if (!s->connected) { D("Connected: no\n"); return k; }
    D("Connected: %s\n", s->serial[0] ? s->serial : "yes");
    if (s->reports) D("GPS signal: %s; PLL: %s; signal losses: %d; holdover: %s\n", (s->flags & 1) ? "lost" : "yes",
                      (s->flags & 2) ? "unlocked" : "locked", s->losses, s->holdover_s >= 0 ? "yes" : "no");
    else D("Status reports: none yet\n");
    if (pvt) D("Fix: %s%s, %d satellites in the fix\n", fix_name(g->fix), g->fix_ok ? "" : " (not usable)", g->num_sv);
    if (sat) D("Satellites: %d with a signal, best %d dBHz\n", g->sats_seen, g->best_cno);
    if (clk) D("Receiver clock: drift %ld ns/s, bias %ld ns, accuracy %lu ps/s\n", g->clk_drift_nss, g->clk_bias_ns, g->facc_ps);
    if (s->have_plan) {
        char hz[48];
        D("Output: %s, drive %d mA, %s Hz\n", s->enabled ? "on" : "off", drive_ma[s->drive & 3], plan_hz_text(&s->plan, hz, sizeof hz));
        D("Plan: GPS %u Hz, N31 %u, N2 %u x %u, N1 %u x %u, BWSEL %u\n", s->plan.gps_hz, s->plan.n31,
          s->plan.n2_hs, s->plan.n2_ls, s->plan.n1_hs, s->plan.nc1_ls, s->plan.bw);
    }
    if (s->alerts != UINT_MAX) D("Alerts raised: %u\n", s->alerts);
#undef D
    return k < (int)n ? k : (int)n - 1;
}

/* ---- The commands ---- */

static _Thread_local actions_t g_actions;            /* watch and log: --event-log or --syslog, --run, --webhook */

static void hook_result(int code, const char *err)
{
    if (code < 0) io_eprintf("Webhook: %s\n", err);
    else if (code >= 300 && code <= 399)
        io_eprintf("Webhook: answered with HTTP status %d: the address redirects; give the address it moves to.\n", code);
    else if (code < 200 || code > 299) io_eprintf("Webhook: answered with HTTP status %d.\n", code);
}

static void alert_print_act(int raised, const char *line)
{
    alert_print(raised, line);
    alert_act(&g_actions, raised, line, hook_result);
}

/* Fills a status_t from what a command loop knows. */
static void status_fill(status_t *s, dev_t_ *d, int reports, int flags, int losses, long hold, const gpsstate_t *g,
                        const monitor_t *mon)
{
    s->connected = 1;
    s->reports = reports;
    s->flags = flags;
    s->losses = losses;
    s->holdover_s = hold;
    s->g = g;
    s->alerts = (unsigned)mon->raised;
    snprintf(s->serial, sizeof s->serial, "%.40s", d->info.serial);
}

/* An http command of the app's own terminal runs beside the app, which has told web_alert() already. */
static void http_alert(int raised, const char *line) { if (!g_app_job) web_alert(raised, line); }

/* "http": the status pages for monitoring tools, until Ctrl+C or -t seconds. */
static int cmd_http(dev_t_ *d, int seconds, int port, int lan)
{
    static const int wanted[] = { 0x07, 0x22, 0x35, 0x30 };    /* PVT, CLOCK, SAT, SVINFO */
    http_server_t server;
    if (http_open(&server, port, lan)) {
        listen_error(port, "status");
        return 1;
    }
    status_t st = { 0 };
    st.have_plan = !read_config(d, &st.plan, &st.enabled, &st.drive);
    char ips[200] = "";
    if (lan) lan_addresses(ips, sizeof ips);
    io_printf("Status server on http://%.*s:%d/ (/status and /metrics)%s. Press Ctrl+C to stop.\n",
           lan && *ips ? (int)strcspn(ips, " ") : 9, lan && *ips ? ips : "127.0.0.1", port,
           lan ? ", open to other computers" : "");
    io_flush();
    ubx_t u = { 0 };
    gpsstate_t g = { 0 };
    monitor_t mon = { 0 };
    holdover_t ho = { 0 };
    clock_check_t cc;
    clock_check_start(&cc, g_clock_delay_ms);
    break_on();
    for (int i = 0; i < 4; i++) ubx_enable(d, wanted[i], 1);
    ubx_enable(d, LEAP_MSG, LEAP_RATE);
    int flags = 0, losses = 0, reports = 0, rc = 0;
    long served = 0;
    DWORD config_at = plat_tick_ms();
    ULONGLONG end = run_end(seconds);
    while (running(end)) {
        int r = input_read(d, 100);
        if (r < 0) { io_eprintf("Read error %lu - device unplugged?\n", plat_last_error()); rc = 1; break; }
        if (r == 1) {
            reports++;
            losses = d->inbuf[1];
            flags = d->inbuf[2];
            if (flags & 0x80)
                for (int i = 3; i < d->in_len; i++) ubx_feed(&u, d->inbuf[i], &g);
            monitor_update(&mon, flags, &g, ALERT_HOLD_S, http_alert);
            clock_check_feed(&cc, &g);
            if (!g_ses) ready_update(&st.ready, flags, 1, plat_tick64_ms(), g_ready_limit_s);
        }
        if (plat_tick_ms() - config_at >= 5000) {   /* output, drive and plan can be changed meanwhile */
            config_at = plat_tick_ms();
            plan_t p; int en, drv;
            if (!read_config(d, &p, &en, &drv)) { st.plan = p; st.enabled = en; st.drive = drv; st.have_plan = 1; }
        }
        status_fill(&st, d, reports, flags, losses, holdover_update(&ho, flags, plat_tick_ms()), &g, &mon);
        st.have_ready = g_ses ? own_ready(&st.ready) : ready_fresh(&st.ready);
        own_lock_since(&st.lock, &st.ready);
        st.have_offset = clock_check_get(&cc, &st.computer_offset_ms, NULL);
        http_poll(&server, status_answer, &st);
        part_requests(0, 1, server.requests);
        if (server.requests != served) {
            served = server.requests;
            io_printf("%ld request%s answered.\r", served, served == 1 ? "" : "s");
            io_flush();
        }
    }
    io_printf("\n");
    for (int i = 0; i < 4; i++) ubx_enable(d, wanted[i], 0);
    ubx_enable(d, LEAP_MSG, 0);
    http_close(&server);
    part_requests(0, 0, 0);
    return rc;
}

/* "ubx": the receiver's own messages, passed on unchanged to programs that connect. Read-only:
   whatever a program sends is thrown away, so nothing can reconfigure the receiver this way. */
static int cmd_ubx(dev_t_ *d, int seconds, int port, int lan)
{
    static const int wanted[] = { 0x07, 0x22, 0x04, 0x35, 0x30 };   /* PVT, CLOCK, DOP, SAT, SVINFO */
    nmea_server_t server;
    if (hide_pos()) { io_eprintf("%s\n", UBX_HIDDEN); return 2; }
    if (nmea_open(&server, port, lan)) {
        listen_error(port, "UBX");
        return 1;
    }
    io_printf("UBX on %s port %d%s. Read-only: commands from programs are ignored. Press Ctrl+C to stop.\n",
           lan ? "every network interface," : "127.0.0.1", port, lan ? " - other computers can read your position" : "");
    io_flush();
    break_on();
    for (int i = 0; i < 5; i++) ubx_enable(d, wanted[i], 1);
    static ubx_framer_t frames;
    static BYTE whole[sizeof frames.buf + 64];
    frames.n = 0;
    int clients = 0, rc = 0;
    ULONGLONG end = run_end(seconds);
    while (running(end)) {
        int r = input_read(d, 100);
        if (r < 0) { io_eprintf("Read error %lu - device unplugged?\n", plat_last_error()); rc = 1; break; }
        if (hide_pos()) {                              /* switched on meanwhile, in the app or, with this server off, in the web app */
            if (running(end)) io_eprintf("%s\n", UBX_HIDDEN);
            rc = 2;
            break;
        }
        if (r == 1 && (d->inbuf[2] & 0x80) && d->in_len > 3) {
            int n = ubx_frames(&frames, d->inbuf + 3, d->in_len - 3, whole, sizeof whole);
            if (n) nmea_send(&server, (const char *)whole, n);
        }
        part_programs(1, &server);
        int n = nmea_poll(&server);
        if (n != clients) {
            io_printf("%d program%s connected.\n", n, n == 1 ? "" : "s");
            io_flush();
            clients = n;
        }
    }
    for (int i = 0; i < 5; i++) ubx_enable(d, wanted[i], 0);
    nmea_close(&server);
    part_programs(1, NULL);
    return rc;
}

/* "diag": what a bug report needs, without the position. Watches the device for a few seconds. */
static int cmd_diag(const char *serial)
{
    static _Thread_local char t[4096];
    diag_system(t, sizeof t);
    io_printf("%s", t);                                 /* printf: the app's terminal shows it too */
    dev_t_ d;
    int open = !dev_open(&d, serial);
    if (!open) { io_printf("Connected: no\n"); return 0; }
    status_t st = { 0 };
    st.have_plan = !read_config(&d, &st.plan, &st.enabled, &st.drive);
    ubx_t u = { 0 };
    gpsstate_t g = { 0 };
    monitor_t mon = { 0 };
    holdover_t ho = { 0 };
    static const int wanted[] = { 0x07, 0x22, 0x35, 0x30 };
    for (int i = 0; i < 4; i++) ubx_enable(&d, wanted[i], 1);
    DWORD start = plat_tick_ms();
    int flags = 0, losses = 0, reports = 0;
    while (plat_tick_ms() - start < 3000) {
        int r = input_read(&d, 100);
        if (r < 0) break;
        if (r == 1) {
            reports++;
            losses = d.inbuf[1];
            flags = d.inbuf[2];
            if (flags & 0x80)
                for (int i = 3; i < d.in_len; i++) ubx_feed(&u, d.inbuf[i], &g);
        }
    }
    for (int i = 0; i < 4; i++) ubx_enable(&d, wanted[i], 0);
    status_fill(&st, &d, reports, flags, losses, holdover_update(&ho, flags, plat_tick_ms()), &g, &mon);
    st.alerts = UINT_MAX;                            /* a one-off reading has no alert history */
    diag_state(&st, t, sizeof t);
    io_printf("%s", t);
    dev_close(&d);
    return 0;
}

/* "2026-12-11T23:05:00Z" -> seconds since 1970, or -1. */
static long long parse_utc(const char *s)
{
    int y, mo, d, h, mi, se;
    if (sscanf(s, "%4d-%2d-%2dT%2d:%2d:%2d", &y, &mo, &d, &h, &mi, &se) != 6) return -1;
    static const int mdays[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (y < 1970 || mo < 1 || mo > 12 || d < 1 || h < 0 || h > 23 || mi < 0 || mi > 59 || se < 0 || se > 60) return -1;
    int leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
    if (d > mdays[mo - 1] + (mo == 2 && leap)) return -1;   /* no 31 April, no 29 February in 2026 */
    y -= mo <= 2;                                            /* days from civil, H. Hinnant */
    long long era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return ((era * 146097 + doe - 719468) * 86400) + h * 3600 + mi * 60 + se;
}

/* Minutes keep one decimal unless it rounds to a whole number: 299 s is "5 min", not "5.0 min". */
static void dur_text(char *t, size_t n, long long s)
{
    long long tenths = (s * 10 + 30) / 60;           /* s >= 0 here */
    if (s < 120) snprintf(t, n, "%lld s", s);
    else if (s < 7200 && tenths % 10 == 0) snprintf(t, n, "%lld min", tenths / 10);
    else if (s < 7200) snprintf(t, n, "%lld.%lld min", tenths / 10, tenths % 10);
    else if (s < 2 * 86400) snprintf(t, n, "%.1f h", s / 3600.0);
    else snprintf(t, n, "%.1f days", s / 86400.0);
}

typedef struct { long long t, hold; double dr; int gps, pll; } logrow_t;

static int logrow_cmp(const void *a, const void *b)
{
    long long x = ((const logrow_t *)a)->t, y = ((const logrow_t *)b)->t;
    return x < y ? -1 : x > y;
}

static int ll_cmp(const void *a, const void *b)
{
    long long x = *(const long long *)a, y = *(const long long *)b;
    return x < y ? -1 : x > y;
}

/* "report FILE": reliability and frequency stability from a CSV written by "log" or the app.
   Rows are sorted by time first, because the PC clock can step back and log files are added to. */
static int cmd_report(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) { io_eprintf("Cannot open %s.\n", path); return 1; }
    char line[512] = "";                                     /* stays empty if the file is */
    const char *head = line;
    if (fgets(line, sizeof line, f) && !strncmp(line, "\xEF\xBB\xBF", 3)) head += 3;   /* saved by Excel as "CSV UTF-8" */
    if (strncmp(head, "pc_time_utc,", 12)) {
        io_eprintf("%s is not a log written by lbe-mini-gpsdo-control-cli log.\n", path);
        fclose(f);
        return 1;
    }
    int commas = 0;
    for (const char *p = head; *p; p++) commas += *p == ',';
    if (commas < 15) {                                       /* 16 columns since holdover_s was added */
        io_eprintf("%s has different columns, perhaps from an older version; report needs the 16 columns that log writes.\n", path);
        fclose(f);
        return 1;
    }
    int cap = 4096, n = 0;
    logrow_t *rw = malloc(cap * sizeof *rw);
    while (rw && fgets(line, sizeof line, f)) {
        char *col[16] = { 0 };
        int nc = 0;
        for (char *p = line; nc < 16; ) {                   /* empty fields stay empty */
            col[nc++] = p;
            char *c = strchr(p, ',');
            if (!c) { p[strcspn(p, "\r\n")] = 0; break; }
            *c = 0;
            p = c + 1;
        }
        if (nc < 16) continue;
        long long t = parse_utc(col[0]);
        if (t < 0) continue;
        if (n == cap) {
            logrow_t *m = realloc(rw, 2 * cap * sizeof *rw);
            if (!m) { io_eprintf("Out of memory after %d rows; the report covers only the start of %s.\n", n, path); break; }
            rw = m; cap *= 2;
        }
        rw[n].t = t;
        rw[n].gps = atoi(col[2]);
        rw[n].pll = atoi(col[3]);
        rw[n].dr = *col[13] ? atof(col[13]) : NAN;
        rw[n].hold = *col[15] ? atoll(col[15]) : 0;
        n++;
    }
    fclose(f);
    if (!rw) { io_eprintf("Out of memory.\n"); return 1; }
    qsort(rw, n, sizeof *rw, logrow_cmp);
    int k = 0;                                               /* one row per second: drop repeats */
    for (int i = 0; i < n; i++) if (!k || rw[i].t != rw[k - 1].t) rw[k++] = rw[i];
    n = k;
    if (n < 2) { io_printf("%s has fewer than two readable rows.\n", path); free(rw); return 1; }

    /* the most common gap between rows is the sampling step */
    long long tau0 = 1;
    {
        long long *gap = malloc((n - 1) * sizeof *gap);
        if (gap) {
            for (int i = 1; i < n; i++) gap[i - 1] = rw[i].t - rw[i - 1].t;
            qsort(gap, n - 1, sizeof *gap, ll_cmp);
            int best = 0;
            for (int i = 0, j; i < n - 1; i = j) {
                for (j = i; j < n - 1 && gap[j] == gap[i]; j++) ;
                if (j - i > best) { best = j - i; tau0 = gap[i]; }
            }
            free(gap);
        }
    }
    long long maxstep = 3 * tau0;                            /* longer: nothing was logged */

    long long lost_at = -1, longest = 0, pll_s = 0, gps_s = 0, obs = 0, hold_max = 0;
    int gps_losses = 0, pll_losses = 0, was_gps = -1, was_pll = -1;   /* -1: first row, nothing to compare */
    for (int i = 0; i < n; i++) {
        long long t = rw[i].t, step = i ? t - rw[i - 1].t : 0;
        int gps = rw[i].gps, pll = rw[i].pll;
        if (i && step <= maxstep) {                          /* time since the last row, in the state it had */
            obs += step;
            if (!was_gps) gps_s += step;
            if (!was_pll) pll_s += step;
        } else if (i) {                                      /* a gap: the row before stands for one step */
            obs += tau0;
            if (!was_gps) gps_s += tau0;
            if (!was_pll) pll_s += tau0;
            if (!was_gps && lost_at >= 0) {                  /* the gap ends what is known of a loss */
                long long end = rw[i - 1].t + tau0;
                if (end - lost_at > longest) longest = end - lost_at;
                lost_at = gps ? -1 : t;
            }
        }
        /* starting without signal (a cold start) is time without it, but not a loss */
        if (was_gps > 0 && !gps) { gps_losses++; lost_at = t; }
        if (!was_gps && gps && lost_at >= 0) { if (t - lost_at > longest) longest = t - lost_at; lost_at = -1; }
        if (was_pll > 0 && !pll) pll_losses++;
        was_gps = gps; was_pll = pll;
        if (rw[i].hold > hold_max) hold_max = rw[i].hold;
    }
    long long first = rw[0].t, last = rw[n - 1].t;
    if (!was_gps && lost_at >= 0 && last + tau0 - lost_at > longest) longest = last + tau0 - lost_at;

    char a[32], b[32], c[32];
    dur_text(a, sizeof a, last - first);
    dur_text(b, sizeof b, obs);
    io_printf("Log %s: %d rows over %s, %s of it recorded\n\n", path, n, a, b);
    io_printf("Reliability (of the recorded time)\n");
    io_printf("  GPS signal        %6.2f %% of the time, lost %d time%s\n", obs ? 100.0 * (obs - gps_s) / obs : 100.0,
           gps_losses, gps_losses == 1 ? "" : "s");
    dur_text(a, sizeof a, longest);
    dur_text(b, sizeof b, hold_max);
    io_printf("  Longest loss      %s (longest holdover in the log: %s)\n", longest ? a : "none", hold_max ? b : "none");
    io_printf("  PLL locked        %6.2f %% of the time, unlocked %d time%s\n", obs ? 100.0 * (obs - pll_s) / obs : 100.0,
           pll_losses, pll_losses == 1 ? "" : "s");

    double dmin = 1e30, dmax = -1e30, dsum = 0;
    int dn = 0;
    for (int i = 0; i < n; i++)
        if (!isnan(rw[i].dr)) { dsum += rw[i].dr; dn++; if (rw[i].dr < dmin) dmin = rw[i].dr; if (rw[i].dr > dmax) dmax = rw[i].dr; }
    io_printf("\nReceiver clock (its own oscillator against GPS, not the output)\n");
    if (!dn) { io_printf("  No drift values in the log.\n"); free(rw); return 0; }
    io_printf("  Drift             mean %.1f ns/s, from %.0f to %.0f ns/s\n", dsum / dn, dmin, dmax);
    long long slots = (last - first) / tau0 + 1;             /* rows go into a regular grid; gaps stay empty */
    if (slots > 50000000) { io_printf("  The log spans too long for the Allan deviation.\n"); free(rw); return 0; }
    double *y = malloc(slots * sizeof *y);
    for (long long i = 0; y && i < slots; i++) y[i] = NAN;
    for (int i = 0; y && i < n; i++) {
        long long at = (rw[i].t - first) / tau0;
        if (at >= 0 && at < slots && !isnan(rw[i].dr)) y[at] = rw[i].dr * 1e-9;   /* ns/s -> fractional frequency */
    }
    double tau[40], adev[40];
    int used[40];
    int na = y ? allan(y, (int)slots, (double)tau0, tau, adev, used, 40) : 0;
    if (na > 0) {
        io_printf("  Allan deviation (overlapping), from the drift:\n");
        io_printf("    %-12s %-12s %s\n", "tau", "deviation", "differences");
        for (int i = 0; i < na; i++) {
            dur_text(c, sizeof c, (long long)tau[i]);
            if (adev[i] < 1e-15) io_printf("    %-12s %-12s %d\n", c, "below 1e-15", used[i]);
            else io_printf("    %-12s %-12.2e %d\n", c, adev[i], used[i]);
        }
    } else if (!y || na < 0) io_printf("  Not enough memory for the Allan deviation.\n");
    else io_printf("  Too few drift values in a row for the Allan deviation.\n");
    free(y);
    free(rw);
    return 0;
}

static int confirm(const char *what, int yes)
{
    if (yes) return 1;
    io_printf("%s [y/N] ", what);
    io_flush();
    char line[16];
    return io_read_line(line, (int)sizeof line) && (line[0] == 'y' || line[0] == 'Y');
}

static int parse_hz(const char *s, uint32_t *out)
{
    char *e;
    while (*s == ' ' || *s == '\t') s++;
    if (!isdigit((unsigned char)*s) && *s != '.') return -1;     /* no sign, inf or nan */
    if (strpbrk(s, "xX")) return -1;                             /* strtod would read 0x10 as hex */
    double v = strtod(s, &e);
    if (*e == 'k' || *e == 'K') { v *= 1e3; e++; }
    else if (*e == 'M' || !strcasecmp(e, "mhz")) { v *= 1e6; e++; }    /* m alone is not mega */
    else if (*e == 'G' || *e == 'g') { v *= 1e9; e++; }
    if (strcasecmp(e, "hz") == 0) e += 2;
    if (*e || !(v >= 1 && v <= 4e9)) return -1;
    *out = (uint32_t)(v + 0.5);
    return 0;
}

/* Frequencies for common uses. The uses come from Leo Bodnar's product page; the audio
   and video figures themselves are common standard rates added by lbe-mini-gpsdo-control-cli. */
const preset_t presets[] = {
    { "lab10",   10000000, "10M",      "lab and instrument reference" },
    { "lab1",     1000000, "1M",       "lab reference" },
    { "rtlsdr",  28800000, "28.8M",    "RTL-SDR reference" },
    { "audio44", 22579200, "22.5792M", "audio master clock, 44.1 kHz family" },
    { "audio48", 24576000, "24.576M",  "audio master clock, 48 kHz family" },
    { "video27", 27000000, "27M",      "video reference" },
};
_Static_assert(sizeof presets / sizeof presets[0] == PRESET_COUNT, "PRESET_COUNT in the header must match");

/* A preset name or a frequency. */
int parse_freq(const char *s, uint32_t *out)
{
    for (int i = 0; i < PRESET_COUNT; i++)
        if (!strcasecmp(s, presets[i].name)) { *out = presets[i].hz; return 0; }
    return parse_hz(s, out);
}

static int cmd_presets(void)
{
    io_printf("Preset    Frequency     Use (give the name to plan or set)\n");
    for (int i = 0; i < PRESET_COUNT; i++)
        io_printf("%-8s  %-12s  %s\n", presets[i].name, presets[i].label, presets[i].use);
    return 0;
}

int onoff(const char *s)
{
    if (!strcasecmp(s, "on") || !strcmp(s, "1")) return 1;
    if (!strcasecmp(s, "off") || !strcmp(s, "0")) return 0;
    return -1;
}

/* ------------------------------------------------------------------ */
/* Settings profiles                                                    */
/* ------------------------------------------------------------------ */

/* A profile is a small text file of key=value lines, read with fread and written with fputs. */
typedef struct { int enabled, drive, freq_only; freq_t freq; plan_t plan; } profile_t;   /* freq_only: no divider lines */

/* NULL if the dividers are within what the search itself could produce. */
static const char *plan_problem(const plan_t *p)
{
    if (p->gps_hz < windows[1].gps_lo || p->gps_hz > windows[1].gps_hi) return "GPS reference frequency";
    if (!p->n31 || p->n31 > (1u << 19)) return "input divider";
    if (p->n2_hs < HS_MIN || p->n2_hs > HS_MAX || !p->n2_ls || p->n2_ls > LS_MAX || (p->n2_ls & 1)) return "feedback divider";
    if (p->n1_hs < HS_MIN || p->n1_hs > HS_MAX || !p->nc1_ls || p->nc1_ls > LS_MAX ||
        (p->nc1_ls > 1 && (p->nc1_ls & 1)) || !p->nc2_ls || p->nc2_ls > LS_MAX ||
        (p->nc2_ls > 1 && (p->nc2_ls & 1))) return "output divider";     /* LS dividers: 1 or even */
    if (p->bw > 15) return "bandwidth setting";
    if (plan_fosc(p) < windows[1].vco_lo - 1 || plan_fosc(p) > windows[1].vco_hi + 1) return "oscillator frequency";
    if (plan_fout(p) < FOUT_MIN - 1 || plan_fout(p) > FOUT_MAX + 1) return "output frequency";
    return NULL;
}

static int plan_same(const plan_t *a, const plan_t *b)
{
    return a->gps_hz == b->gps_hz && a->n31 == b->n31 && a->n2_hs == b->n2_hs && a->n2_ls == b->n2_ls &&
           a->n1_hs == b->n1_hs && a->nc1_ls == b->nc1_ls && a->nc2_ls == b->nc2_ls && a->bw == b->bw;
}

static char *trim(char *s)
{
    while (*s == ' ' || *s == '\t') s++;
    for (char *e = s + strlen(s); e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r'); ) *--e = 0;
    return s;
}

static int int_arg(const char *s, int lo, int hi, int *out);

/* Reads a profile's text into text[4097]. Returns its length, or -1 after a message. */
static int profile_text(const char *path, char *text)
{
    FILE *f = fopen(path, "rb");
    if (!f) { io_eprintf("Cannot read %s.\n", path); return -1; }
    size_t n = fread(text, 1, 4096, f);              /* one byte more than allowed shows a larger file */
    fclose(f);
    text[n] = 0;
    if (n > 4095) { io_eprintf("%s is too large to be a profile.\n", path); return -1; }
    return (int)n;
}

static int ses_profile_text(char *text);

/* The text of a profile, which it takes apart; path is for the messages. freq_only: profile_plan() has to follow. */
static int profile_parse(const char *path, char *text, profile_t *pr)
{
    static const char *const keys[8] = { "gps_hz", "n31", "n2_hs", "n2_ls", "n1_hs", "nc1_ls", "nc2_ls", "bw" };
    uint32_t v[8] = { 0 };
    freq_t freq = { 0, 1 };
    int have = 0, period, en = -1, drv = -1, line_no = 0;
    char *line = strncmp(text, "\xEF\xBB\xBF", 3) ? text : text + 3;      /* Notepad's byte order mark */
    while (line) {
        char *next = strchr(line, '\n');
        if (next) *next++ = 0;
        line_no++;
        char *key = trim(line);
        line = next;
        if (!*key || *key == '#') continue;
        char *val = strchr(key, '=');
        if (!val) goto bad;
        *val++ = 0;
        key = trim(key);
        val = trim(val);
        if (!strcmp(key, "output")) { if ((en = onoff(val)) < 0) goto bad; continue; }
        if (!strcmp(key, "drive")) {                 /* as strict as the drive command; the last line counts */
            int ma;
            drv = -1;
            if (!int_arg(val, 0, 99, &ma)) for (int i = 0; i < 4; i++) if (drive_ma[i] == ma) drv = i;
            if (drv < 0) goto bad;
            continue;
        }
        if (!strcmp(key, "frequency")) { if (freq_number(val, &freq, &period)) goto bad; continue; }
        int k = 0;
        while (k < 8 && strcmp(key, keys[k])) k++;
        char *end;
        unsigned long x = strtoul(val, &end, 10);
        if (k == 8 || !*val || *end || *val == '-' || x > 0xFFFFFF) goto bad;
        v[k] = (uint32_t)x;
        have |= 1 << k;
    }
    if (en < 0 || drv < 0) { io_eprintf("%s needs both output= and drive= lines.\n", path); return -1; }
    pr->enabled = en;
    pr->freq_only = 0;
    pr->drive = drv;
    if (!have) {                              /* hand-written profile: the dividers are worked out by profile_plan() */
        if (freq.num && !freq_in_range(freq)) {
            io_eprintf("%s: frequency= must be between %u Hz and %u Hz.\n", path, FOUT_MIN, FOUT_MAX);
            return -1;
        }
        pr->freq_only = 1;
        pr->freq = freq;
        return 0;
    }
    if (have != 0xFF) { io_eprintf("%s has only some of the divider lines.\n", path); return -1; }
    plan_t p = { v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], 0 };
    const char *why = plan_problem(&p);
    if (why) { io_eprintf("%s has an invalid %s.\n", path, why); return -1; }
    if (freq.num && fabs(plan_fout(&p) - freq_hz(freq)) > 1) {
        io_eprintf("frequency= does not match the dividers in %s.\n"
                        "To change the frequency by hand, delete the divider lines.\n", path);
        return -1;
    }
    pr->plan = p;
    return 0;
bad:
    io_eprintf("%s: line %d is not understood.\n", path, line_no);
    return -1;
}

static int profile_plan(const char *path, profile_t *pr)
{
    freq_t actual;
    if (!pr->freq_only || (pr->freq.num && plan_find(pr->freq, &pr->plan, 1, &actual) && freq_same(actual, pr->freq))) return 0;
    io_eprintf("%s needs a frequency= that the device can produce exactly.\n", path);
    return -1;
}

static int profile_read(const char *path, profile_t *pr)
{
    char text[4097];
    if ((ses_has_profile() ? ses_profile_text(text) : profile_text(path, text)) < 0) return -1;
    return profile_parse(path, text, pr) || profile_plan(path, pr) ? -1 : 0;
}

/* 1 when path is new or may be replaced. */
static int save_ok(const char *path, int yes)
{
    FILE *f = fopen(path, "rb");
    if (!f) return 1;
    fclose(f);
    char q[600];
    snprintf(q, sizeof q, "Replace %s?", path);
    if (confirm(q, yes)) return 1;
    io_printf("Not saved.\n");
    return 0;
}

static const char *plan_hz_plain(const plan_t *p, char *t, size_t n)      /* as a profile and a command take it */
{
    const char *hz = plan_hz_text(p, t, n);
    return hz + (strncmp(hz, "about ", 6) ? 0 : 6);
}

/* The settings as the text of a profile. */
static void profile_make(const plan_t *p, int en, int drv, char *text, size_t n)
{
    char ht[64];
    snprintf(text, n,
             "# LBE-Mini GPSDO Control profile, written by lbe-mini-gpsdo-control-cli %s\n"
             "output=%s\ndrive=%d\nfrequency=%s\n"
             "gps_hz=%u\nn31=%u\nn2_hs=%u\nn2_ls=%u\nn1_hs=%u\nnc1_ls=%u\nnc2_ls=%u\nbw=%u\n",
             MINIGPS_VERSION, en ? "on" : "off", drive_ma[drv], plan_hz_plain(p, ht, sizeof ht),
             p->gps_hz, p->n31, p->n2_hs, p->n2_ls, p->n1_hs, p->nc1_ls, p->nc2_ls, p->bw);
}

static int cmd_save(dev_t_ *d, const char *path, int yes)
{
    plan_t p; int en, drv;
    if (read_config(d, &p, &en, &drv)) return 1;
    const char *why = plan_problem(&p);
    if (why) { io_eprintf("The device reports an unexpected %s; nothing saved.\n", why); return 1; }
    if (!ses_remote() && !save_ok(path, yes)) return 1;          /* a client has asked already */
    char text[512], ht[64];
    const char *hz = plan_hz_text(&p, ht, sizeof ht);
    profile_make(&p, en, drv, text, sizeof text);
    if (ses_remote()) { if (ses_file(text)) return 1; }
    else {
        FILE *f = fopen(path, "w");
        int ok = f && fputs(text, f) >= 0;
        if (f && fclose(f)) ok = 0;
        if (!ok) { io_eprintf("Cannot write %s.\n", path); return 1; }
    }
    io_printf("Saved %s Hz, %d mA, output %s to %s.\n", hz, drive_ma[drv], en ? "on" : "off", path);
    return 0;
}

static int cmd_load(dev_t_ *d, const char *path, int yes, int no_wait)
{
    char ht[64], why[200];
    profile_t want;
    if (profile_read(path, &want)) return 1;          /* a file problem, not a command line one */
    plan_t p; int en, drv;
    if (read_config(d, &p, &en, &drv)) return 1;
    if (want.freq_only && !plan_problem(&p) && freq_same(plan_freq(&p), want.freq))
        want.plan = p;                        /* only frequency= given, and the device already makes it */
    int new_plan = !plan_same(&p, &want.plan);
    if (!new_plan && en == want.enabled && drv == want.drive) {
        io_printf("The device already matches %s.\n", path);
        return 0;
    }
    io_printf("Device now:  %s Hz, %d mA, output %s\n", plan_hz_text(&p, ht, sizeof ht), drive_ma[drv], en ? "on" : "off");
    double hz = plan_fout(&want.plan);
    if (hz < PUB_MIN - 0.5 || hz > PUB_MAX + 0.5) io_printf("Note: outside the published range of 400 Hz to 810 MHz.\n");
    char q[200];
    snprintf(q, sizeof q, "Apply %s Hz, %d mA, output %s to the device?", plan_hz_text(&want.plan, ht, sizeof ht), drive_ma[want.drive],
             want.enabled ? "on" : "off");
    if (!confirm(q, yes)) { io_printf("Not applied.\n"); return 1; }

    dev_lock();                               /* freed when the command ends */
    /* switch off before changing anything, switch on only once everything else is set */
    BYTE out[2] = { CMD_OUTPUT_EN, (BYTE)want.enabled }, dr[2] = { CMD_DRIVE, (BYTE)want.drive }, b[20];
    if (!want.enabled && feat_set(d, out, 2)) goto partly;
    if (feat_set(d, dr, 2)) goto partly;
    DWORD at = 0;
    long long mono = 0;
    if (new_plan) {                           /* rewriting an unchanged plan would only disturb the PLL */
        plan_encode(&want.plan, b);
        if (feat_set(d, b, sizeof b)) goto partly;
        at = plat_tick_ms();
        mono = mono_100ns();
        plat_sleep_ms(50);
    }
    if (want.enabled && feat_set(d, out, 2)) goto partly;

    plan_t back;
    int bad = write_check(d, &want.plan, want.enabled, want.drive, &back, why, sizeof why);
    if (bad > 0) io_eprintf("Read-back does not match the profile: %s.\n", why);
    if (bad) goto partly;
    dev_unlock();                             /* others must be able to read while this one waits */
    io_printf("Applied and verified: %s Hz, %d mA, output %s.\n", plan_hz_text(&back, ht, sizeof ht),
              drive_ma[want.drive], want.enabled ? "on" : "off");
    if (!new_plan || no_wait) return 0;
    if (!want.enabled) { io_printf("The lock could not be checked: the output is off.\n"); return 0; }
    return wait_lock(d, at, mono, "Applied");
partly:
    io_eprintf("The profile may be only partly applied; check with 'info'.\n");
    return 1;
}

static void usage(void)
{
    io_puts("lbe-mini-gpsdo-control-cli " MINIGPS_VERSION " (" MINIGPS_PLATFORM ") - LBE-Mini GPSDO Control command line,\n"
         "for the Leo Bodnar Mini Precision GPS Reference Clock\n"
         MINIGPS_NOTICE "\n"
         "\n"
         "usage: lbe-mini-gpsdo-control-cli [--sim] [-s SERIAL] COMMAND [args]\n"
         "\n"
         "  --sim                   use a simulated device (or set GPSDO_SIM=1)\n"
         "  --version               print the version\n"
         "  --direct                open the device here even when a service ('serve') has it\n"
         "  --read-only             refuse every change of frequency, output, drive and registers\n"
         "  --hide-position         leave the position out of everything this command shows or sends\n"
         "\n"
         "  list                    list connected devices\n"
         "  info                    show output state and frequency plan\n"
         "  status [-t SEC] [--sats]  live GPS / PLL status (default 10 s, 0 = until Ctrl-C)\n"
         "  log [-t SEC] [-i SEC] [-o FILE]\n"
         "                          record status to CSV every -i seconds (default 1)\n"
         "  watch [-t SEC]          report lost GPS signal, fix or PLL lock; exit code 3 on an\n"
         "                          alert, or if one of them was never good\n"
         "     log and watch take --hold SEC (default 3), --beep, and on each alert or recovery:\n"
         "     " EVENT_LOG_HELP ", --run \"COMMAND\", --webhook URL,\n"
         "     --webhook-format auto|json|ntfy (auto: readable text for ntfy, JSON for others),\n"
         "     and more alerts: --min-sats N, --min-signal DBHZ, --max-holdover MIN (0 = off)\n"
         "  ready [--after MIN] [--wait] [-t SEC]\n"
         "                          ready to use: PLL locked for MIN minutes (default 15)? Exit code 0 yes,\n"
         "                          4 not yet; --wait waits for it\n"
         "  clock [-t SEC] [--delay MS]\n"
         "                          this computer's clock against GPS time (default 20 s); sets nothing\n"
         "  sky [-t SEC]            sky plot and table of satellite positions\n"
         "  antenna [-t SEC] [--name TEXT]\n"
         "                          average signal strength (default 60 s) to compare positions;\n"
         "                          --name saves the result under that name\n"
         "  antenna --list          the saved tests, best first; --delete N removes test number N\n"
         "  survey [-t SEC]         average position over a long time (default 172800 s, two days;\n"
         "                          at least 60), for the reference position of the plots\n"
         "  selftest [-t SEC] [-o FILE]\n"
         "                          check device, reception and this computer (default 20 s), without\n"
         "                          changing anything; exit code 3 when a check failed\n"
         "  nmea [-t SEC] [-p PORT] [--lan] [--print]\n"
         "                          serve NMEA 0183 over TCP (this PC only, port 10110)\n"
         "     nmea also takes --sentences RMC,GGA,ZDA,GSA,GSV,VTG,GLL (default the first five),\n"
         "     --talker auto|gp|gn and --position exact|rounded|none\n"
         "  ntp [-t SEC] [-p PORT] [--lan] [--delay MS]\n"
         "                          serve GPS time over NTP (this PC only, port 123)\n"
         "  web-password [off] [--lan]\n"
         "                          set the password of the service's web app (port 10114), which needs one;\n"
         "                          --lan: also for other computers in your network; off: no web app\n"
         "  http [-t SEC] [-p PORT] [--lan]\n"
         "                          status for monitoring tools: /status (JSON), /metrics (port 10111),\n"
         "                          and a page for a browser or phone at /\n"
         "  ubx [-t SEC] [-p PORT] [--lan]\n"
         "                          pass the receiver's UBX messages on over TCP, read-only (port 10112)\n"
         "  serve [--nmea PORT] [--http PORT] [--ubx PORT] [--ntp PORT] [-o FILE] [--config FILE]\n"
         "                          keep the device open for several servers (PORT or 'on'), a CSV log\n"
         "                          and the other commands of this program, which then use the service\n"
         "     serve also takes -i, -t, --lan, --delay, --sentences, --talker, --position,\n"
         "     --history DIR|on|off (long-term history for the app; on: the usual folder,\n"
         "     Linux only), --chrony SOCKET and --system (both Linux only), --ready-after MIN,\n"
         "     --read-only, and --output-off-after MIN|off: output off when the PLL has lost its\n"
         "     lock for so many minutes (1 to 1440, 'on' is 30, default off); it is never switched\n"
         "     on again\n"
         "     --alerts with the alert options of watch (not --beep): alerts from the service;\n"
         "     --heartbeat HOURS|off a \"still running\" message through the same actions (1 to 168);\n"
         "     --report week|month|off a text file when a week or month ends, --report-send with\n"
         "     a short message to the webhook\n"
         "     --nmea-lan, --http-lan, --ubx-lan and --ntp-lan yes|no: --lan for one server only;\n"
         "     --auto-connect PROFILE a profile kept by the service, applied when it opens the device\n"
         "     (--auto-connect-serial SERIAL: only this one); --auto-time HH:MM and\n"
         "     --auto-time-profile PROFILE: one for every day, local time; --web PORT|on|off:\n"
         "     the web app (port 10114), --web-host NAME: one more name it answers to,\n"
         "     --web-settings no: no setting can be changed in it\n"
         "  chrony-status [--clients]\n"
         "                          does chrony run and use this device, and if not why; which computers\n"
         "                          take the time from here (Linux)\n"
         "  measure-delay [-t SEC] [--server HOST]...\n"
         "                          measure how late GPS time arrives over USB, against up to 8 time servers\n"
         "                          (HOST or HOST:PORT) or, on Linux, chrony (default 600 s); sets nothing\n"
         "  tui [-t SEC]            full-screen dashboard with a command line, for a terminal or SSH;\n"
         "                          keys: F1 or ? help, F2 output, F3 drive, F4 frequency, Enter runs a\n"
         "                          command, Up/Down history, Esc stops it, q, F10 or Ctrl+C quit.\n"
         "                          Not a terminal: status lines (as status -t SEC)\n"
         "  report FILE             reliability and Allan deviation from a log file\n"
         "  report --period week|month [--previous] [--history DIR] [--system]\n"
         "                          availability, losses and signal from the long-term history\n"
         "  events [-n N] [--since YYYY-MM-DD] [-o FILE] [-y] [--system]\n"
         "                          the event log: the newest 20, or as many as asked for (UTC)\n"
         "  diag                    details for a bug report (no position)\n"
         "  presets                 list frequency presets, e.g. 'set rtlsdr'\n"
         "  plan FREQ [--plan N]    compute a frequency plan without writing it\n"
         "  plans FREQ [-n COUNT]   list the best plans for a frequency (1 to 20, default 5)\n"
         "  set FREQ [-y] [--plan N] [--no-wait]\n"
         "                          compute and write a frequency plan, the best or number N of 'plans',\n"
         "                          and wait for the PLL to lock; exit code 3 when it does not in 30 s\n"
         "     FREQ is a frequency (10M, 28.8M, 1000, 1000.5) or a period (100us, 2.5ms, 40ns)\n"
         "  save FILE [-y]          save the device's settings to a profile file\n"
         "  load FILE [-y] [--no-wait]\n"
         "                          apply a profile to the device\n"
         "  output on|off [-y]      enable or disable the output (asks first in a terminal)\n"
         "  drive 8|16|24|32 [-y]   output drive strength in mA (asks first in a terminal)\n"
         "  blink on|off            blink the front LED to identify the device\n"
         "  reg ADDR VALUE --force  raw PLL register write (expert use)\n");
}

/* A whole number in lo..hi, and nothing else. */
static int int_arg(const char *s, int lo, int hi, int *out)
{
    char *e;
    long long v = strtoll(s, &e, 10);
    if (e == s || *e || v < lo || v > hi) return -1;
    *out = (int)v;
    return 0;
}

/* A register address or value, 0-255, decimal or 0x hex. */
static int byte_arg(const char *s, BYTE *out)
{
    char *e;
    if (!isdigit((unsigned char)*s)) return -1;
    int hex = s[0] == '0' && (s[1] == 'x' || s[1] == 'X');
    unsigned long v = strtoul(s, &e, hex ? 16 : 10);              /* 010 is ten, not octal eight */
    if (*e || v > 255) return -1;
    *out = (BYTE)v;
    return 0;
}

/* The options a command takes; any other is refused rather than silently ignored.
   --sim, -s and --help go with every command. */
#define O_Y       (1ull << 0)
#define O_FORCE   (1ull << 1)
#define O_SATS    (1ull << 2)
#define O_BEEP    (1ull << 3)
#define O_LAN     (1ull << 4)
#define O_PRINT   (1ull << 5)
#define O_EVLOG   (1ull << 6)
#define O_RUN     (1ull << 7)
#define O_HOOK    (1ull << 8)
#define O_SENT    (1ull << 9)
#define O_TALK    (1ull << 10)
#define O_POS     (1ull << 11)
#define O_P       (1ull << 12)
#define O_DELAY   (1ull << 13)
#define O_HOLD    (1ull << 14)
#define O_T       (1ull << 15)
#define O_I       (1ull << 16)
#define O_O       (1ull << 17)
#define O_NMEA    (1ull << 18)
#define O_HTTP    (1ull << 19)
#define O_UBX     (1ull << 20)
#define O_NTP     (1ull << 21)
#define O_CHRONY  (1ull << 22)
#define O_SYSTEM  (1ull << 23)
#define O_CONFIG  (1ull << 24)
#define O_HIST    (1ull << 25)
#define O_N       (1ull << 26)           /* area A: setting the output */
#define O_PLAN    (1ull << 27)
#define O_NOWAIT  (1ull << 28)
#define O_OFFAFTER (1ull << 29)
#define O_AFTER   (1ull << 34)
#define O_WAIT    (1ull << 35)
#define O_READY   (1ull << 36)
#define O_ASK     (1ull << 37)
#define O_CLIENTS (1ull << 38)
#define O_ALERTON (1ull << 42)         /* area C, lbe-mini-gpsdo-control-events.c; all but the first and O_PREV take a value */
#define O_HOOKFMT (1ull << 43)
#define O_LIMITS  (1ull << 44)
#define O_HEART   (1ull << 45)
#define O_REPORT  (1ull << 46)
#define O_RSEND   (1ull << 47)
#define O_COUNT   O_N                    /* -n, as for 'plans' */
#define O_SINCE   (1ull << 49)
#define O_PERIOD  (1ull << 50)
#define O_PREV    (1ull << 51)
#define O_EVENTS  (O_ALERTON | O_HOOKFMT | O_LIMITS | O_HEART | O_REPORT | O_RSEND | O_COUNT | O_SINCE | O_PERIOD | O_PREV)
#define O_SERVE  (O_READY | O_NMEA | O_HTTP | O_UBX | O_NTP | O_CHRONY | O_SYSTEM | O_CONFIG | O_HIST | O_WEB)
#define O_ALERTS (O_HOLD | O_BEEP | O_EVLOG | O_RUN | O_HOOK | O_HOOKFMT | O_LIMITS)
#define O_NAME    (1ull << 52)
#define O_LIST    (1ull << 53)
#define O_DELETE  (1ull << 54)
#define O_WEB     (1ull << 55)
#define O_SERVER (O_T | O_P | O_LAN)

static uint64_t option_bit(const char *a)
{
    static const struct { const char *name; uint64_t bit; } o[] = {
        { "-y", O_Y }, { "--yes", O_Y }, { "--force", O_FORCE }, { "--sats", O_SATS }, { "--beep", O_BEEP },
        { "--lan", O_LAN }, { "--print", O_PRINT }, { "--event-log", O_EVLOG }, { "--syslog", O_EVLOG }, { "--run", O_RUN },
        { "--webhook", O_HOOK }, { "--sentences", O_SENT }, { "--talker", O_TALK }, { "--position", O_POS },
        { "-p", O_P }, { "--delay", O_DELAY }, { "--hold", O_HOLD }, { "-t", O_T }, { "-i", O_I }, { "-o", O_O },
        { "--nmea", O_NMEA }, { "--http", O_HTTP }, { "--ubx", O_UBX }, { "--ntp", O_NTP }, { "--chrony", O_CHRONY },
        { "--system", O_SYSTEM }, { "--config", O_CONFIG }, { "--history", O_HIST }, { "--web", O_WEB }, { "--web-host", O_WEB },
        { "--nmea-lan", O_WEB }, { "--http-lan", O_WEB }, { "--ubx-lan", O_WEB }, { "--ntp-lan", O_WEB }, { "--web-settings", O_WEB },
        { "--auto-connect", O_WEB }, { "--auto-connect-serial", O_WEB }, { "--auto-time", O_WEB }, { "--auto-time-profile", O_WEB },
        { "-n", O_N }, { "--plan", O_PLAN }, { "--no-wait", O_NOWAIT }, { "--output-off-after", O_OFFAFTER },
        { "--read-only", 0 },            /* like --sim, with every command */
        { "--after", O_AFTER }, { "--wait", O_WAIT }, { "--ready-after", O_READY }, { "--server", O_ASK },
        { "--clients", O_CLIENTS }, { "--hide-position", 0 },       /* the last goes with every command */
        { "--alerts", O_ALERTON }, { "--webhook-format", O_HOOKFMT }, { "--min-sats", O_LIMITS }, { "--min-signal", O_LIMITS },
        { "--max-holdover", O_LIMITS }, { "--heartbeat", O_HEART }, { "--report", O_REPORT }, { "--report-send", O_RSEND },
        { "--since", O_SINCE }, { "--period", O_PERIOD }, { "--previous", O_PREV },
        { "--name", O_NAME }, { "--list", O_LIST }, { "--delete", O_DELETE },
    };
    for (size_t i = 0; i < sizeof o / sizeof o[0]; i++) if (!strcmp(a, o[i].name)) return o[i].bit;
    return 0;
}

/* Each command, its arguments, whether cli_main opens the device for it, and its options. */
static const struct { const char *name, *args; int min, max, dev; uint64_t opts; } commands[] = {
    { "help", "", 0, 0, 0, 0 },          { "list", "", 0, 0, 0, 0 },          { "presets", "", 0, 0, 0, 0 },
    { "plans", " FREQ", 1, 1, 0, O_N },
    { "diag", "", 0, 0, 0, 0 },          { "report", " FILE", 0, 1, 0, O_PERIOD | O_PREV | O_HIST | O_SYSTEM },   { "plan", " FREQ", 1, 1, 0, O_PLAN },
    { "info", "", 0, 0, 1, 0 },          { "status", "", 0, 0, 1, O_T | O_SATS },
    { "log", "", 0, 0, 1, O_T | O_I | O_O | O_ALERTS },                       { "watch", "", 0, 0, 1, O_T | O_ALERTS },
    { "antenna", "", 0, 0, 1, O_T | O_NAME | O_LIST | O_DELETE },             { "sky", "", 0, 0, 1, O_T },
    { "survey", "", 0, 0, 1, O_T },      { "selftest", "", 0, 0, 0, O_T | O_O },
    { "nmea", "", 0, 0, 1, O_SERVER | O_PRINT | O_SENT | O_TALK | O_POS },   { "http", "", 0, 0, 1, O_SERVER },
    { "ubx", "", 0, 0, 1, O_SERVER },    { "ntp", "", 0, 0, 1, O_SERVER | O_DELAY },
    { "set", " FREQ", 1, 1, 1, O_Y | O_PLAN | O_NOWAIT },    { "save", " FILE", 1, 1, 1, O_Y },   { "load", " FILE", 1, 1, 1, O_Y | O_NOWAIT },
    { "output", " on|off", 1, 1, 1, O_Y }, { "drive", " 8|16|24|32", 1, 1, 1, O_Y },
    { "blink", " on|off", 1, 1, 1, 0 },  { "reg", " ADDR VALUE --force", 2, 2, 1, O_FORCE },
    { "serve", "", 0, 0, 0, O_OFFAFTER | O_SERVE | O_T | O_I | O_O | O_LAN | O_DELAY | O_SENT | O_TALK | O_POS
                          | (O_ALERTS & ~O_BEEP) | O_ALERTON | O_HEART | O_REPORT | O_RSEND },
    { "events", "", 0, 0, 0, O_COUNT | O_SINCE | O_O | O_Y | O_SYSTEM },
    { "web-password", " [off]", 0, 1, 0, O_LAN | O_SYSTEM },
    { "tui", "", 0, 0, 0, O_T },        { "tui-feed", "", 0, 0, 1, O_T },     /* tui-feed: for a tui elsewhere, not in --help */
    { "ready", "", 0, 0, 1, O_T | O_AFTER | O_WAIT }, { "clock", "", 0, 0, 1, O_T | O_DELAY },
    { "chrony-status", "", 0, 0, 0, O_CLIENTS }, { "measure-delay", "", 0, 0, 0, O_T | O_ASK },
    { "app-feed", "", 0, 0, 1, 0 },     /* for the apps, not in --help: see lbe-mini-gpsdo-control-service.c */
};
#define COMMAND_COUNT ((int)(sizeof commands / sizeof commands[0]))

/* Functions chosen on 2026-12-23, one file per area; each is part of the core, like the two below. */
#include "lbe-mini-gpsdo-control-output.c"
#include "lbe-mini-gpsdo-control-timing.c"
#include "lbe-mini-gpsdo-control-events.c"
#include "lbe-mini-gpsdo-control-survey.c"
#include "lbe-mini-gpsdo-control-service.c"
#include "lbe-mini-gpsdo-control-web.c"
#include "lbe-mini-gpsdo-control-webrun.c"
#include "lbe-mini-gpsdo-control-webset.c"
#include "lbe-mini-gpsdo-control-webdata.c"
#include "lbe-mini-gpsdo-control-tui.c"

/* The commands a service runs for its clients. The servers are its own parts, and the rest needs no device. */
static int for_clients(const char *cmd)
{
    static const char *const names[] = { "info", "status", "log", "watch", "antenna", "sky", "diag", "set", "save", "load",
                                         "output", "drive", "blink", "reg", "tui-feed", "app-feed", "ready", "clock",
                                         "survey", "selftest" };
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) if (!strcmp(cmd, names[i])) return 1;
    return 0;
}

/* And for the web app: also those that need no device and no file, but not the two for programs. */
static int for_web(const char *cmd)
{
    static const char *const names[] = { "help", "list", "presets", "plan", "plans", "events", "report", "chrony-status", "measure-delay" };
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) if (!strcmp(cmd, names[i])) return 1;
    return for_clients(cmd) && !strstr(cmd, "-feed");
}

/* The whole CLI. The CLI's main() calls it once; the GUI (../gui/lbe-mini-gpsdo-control.c) calls it
   for every command typed or clicked in its terminal pane. */
int cli_main(int argc, char **argv)
{
    const char *serial = NULL;
    int ai = 1, direct = 0, ro = 0, hide = 0;
    const char *env = getenv("GPSDO_SIM");
    if (!g_ses && env && *env && strcmp(env, "0")) g_sim = 1;
    for (int i = 1; i < argc && (!g_ses || g_app_job); i++)    /* --sim anywhere on the line, before anything is opened */
        if (!strcmp(argv[i], "--sim")) g_sim = 1;
    for (;;) {
        if (ai < argc && !strcmp(argv[ai], "-s") && (ai + 1 == argc || !*argv[ai + 1])) {
            io_eprintf("-s needs a value: the serial number of the device ('list' shows it).\n");
            return 2;
        }
        if (ai + 1 < argc && !strcmp(argv[ai], "-s")) { serial = argv[ai + 1]; ai += 2; }
        else if (ai < argc && !strcmp(argv[ai], "--sim")) ai++;
        else if (ai < argc && !strcmp(argv[ai], "--direct")) { direct = 1; ai++; }
        else if (ai < argc && !strcmp(argv[ai], "--read-only")) { ro = 1; ai++; }
        else if (ai < argc && !strcmp(argv[ai], "--hide-position")) { hide = 1; ai++; }
        else break;
    }
    if (ai < argc && (!strcmp(argv[ai], "--version") || !strcmp(argv[ai], "version"))) {
        io_printf("lbe-mini-gpsdo-control-cli %s (%s)\n%s\n", MINIGPS_VERSION, MINIGPS_PLATFORM, MINIGPS_NOTICE);
        return 0;
    }
    if (ai >= argc || !strcmp(argv[ai], "-h") || !strcmp(argv[ai], "--help")) { usage(); return ai >= argc ? 2 : 0; }
    const char *cmd = argv[ai++];
    int ci = 0;
    while (ci < COMMAND_COUNT && strcmp(cmd, commands[ci].name)) ci++;
    if (ci == COMMAND_COUNT) { io_eprintf("Unknown command '%s'. --help lists the commands.\n", cmd); return 2; }
    if (ses_web() && !for_web(cmd)) { io_eprintf("'%s' does not run in the web app.\n", cmd); return 2; }
    if (ses_remote() && !ses_web() && !for_clients(cmd)) {
        io_eprintf("'%s' does not run through the service. %s\n", cmd, commands[ci].opts & O_P
                   ? "Start the service with this server, or use --direct." : "Run it without the service.");
        return 2;
    }
    if (!strcmp(cmd, "serve"))
        for (int i = ai; i < argc; i++)
            if (!strcmp(argv[i], "--config") && i + 1 < argc) return serve_config(argv[i + 1], argc, argv, ai);
    int yes = 0, force = 0, sats = 0, secs = -1, interval = 1, hold = -1, beep = 0;
    int port = -1, lan = 0, echo = 0, delay = 0;
    int count = 5, nth = 0, no_wait = 0;
    int after = 0, wait = 0, clients = 0, servers = 0;
    const char *server[MD_SERVERS];
    nmea_opts_t nopts = nmea_defaults;
    const char *bad_opt = NULL;
    serve_t so = { 0 };
    events_args_t ev = { 0 };
    survey_opt_t vo = { 0 };
    static _Thread_local char bad_text[200];
    memset(&g_actions, 0, sizeof g_actions);          /* the app's terminal runs many commands: options are per command */
    const char *outfile = NULL;
    const char *pos[4] = { 0 };
    int np = 0;
    for (int i = ai; i < argc && !bad_opt; i++) {
        const char *a = argv[i];
        uint64_t bit = option_bit(a);
        if (bit & ~commands[ci].opts) {
            snprintf(bad_text, sizeof bad_text, "'%s' does not apply to %s. --help lists the options of each command", a, cmd);
            bad_opt = bad_text;
            continue;
        }
        if (ses_remote() && ((bit & (O_EVLOG | O_RUN | O_HOOK | O_HOOKFMT)) || !strcmp(a, "--sim") || !strcmp(a, "--direct"))) {
            snprintf(bad_text, sizeof bad_text, "%.40s does not work through the service, which runs no actions for its clients. "
                     "Use --direct", a);
            bad_opt = bad_text;
            continue;
        }
        int takes_value = (bit & (O_PLAN | O_OFFAFTER | O_NAME | O_DELETE)) != 0 || (bit & ((O_SERVE & ~O_SYSTEM) | (O_EVENTS & ~(O_ALERTON | O_RSEND | O_PREV)))) != 0 || !strcmp(a, "-s") || !strcmp(a, "-p") || !strcmp(a, "-t") || !strcmp(a, "-i") ||
                          !strcmp(a, "-o") || !strcmp(a, "--hold") || !strcmp(a, "--delay") || !strcmp(a, "--run") ||
                          !strcmp(a, "--webhook") || !strcmp(a, "--sentences") || !strcmp(a, "--talker") ||
                          !strcmp(a, "--position") || (bit & (O_AFTER | O_ASK)) != 0;
        if (takes_value && (i + 1 >= argc || (!strcmp(a, "-s") && !*argv[i + 1]))) {
            snprintf(bad_text, sizeof bad_text, "%s needs a value", a);
            bad_opt = bad_text;
        }
        else if (!strcmp(a, "-y") || !strcmp(a, "--yes")) yes = 1;
        else if (!strcmp(a, "--sim")) ;                  /* already taken into account above */
        else if (!strcmp(a, "--direct")) direct = 1;
        else if (!strcmp(a, "--read-only")) ro = 1;
        else if (!strcmp(a, "--no-wait")) no_wait = 1;
        else if (!strcmp(a, "--output-off-after")) {
            if (lockoff_arg(argv[++i], &so.off_after)) bad_opt = "--output-off-after takes a whole number of minutes from 1 to 1440, on (30) or off";
        }
        else if (!strcmp(a, "--hide-position")) hide = 1;
        else if (!strcmp(a, "--wait")) wait = 1;
        else if (!strcmp(a, "--clients")) clients = 1;
        else if (!strcmp(a, "--server")) {
            if (servers == MD_SERVERS) bad_opt = "--server can be given 8 times at most";
            else server[servers++] = argv[++i];
        }
        else if (!strcmp(a, "--after") && int_arg(argv[++i], 1, 1440, &after)) bad_opt = "--after takes a whole number of minutes from 1 to 1440";
        else if (!strcmp(a, "--ready-after") && int_arg(argv[++i], 1, 1440, &so.ready_min))
            bad_opt = "--ready-after takes a whole number of minutes from 1 to 1440";
        else if (!strcmp(a, "--nmea")) { if (port_or_on(argv[++i], NMEA_PORT, &so.nmea)) bad_opt = "--nmea takes a port number, on or off"; }
        else if (!strcmp(a, "--http")) { if (port_or_on(argv[++i], HTTP_PORT, &so.http)) bad_opt = "--http takes a port number, on or off"; }
        else if (!strcmp(a, "--ubx")) { if (port_or_on(argv[++i], UBX_PORT, &so.ubx)) bad_opt = "--ubx takes a port number, on or off"; }
        else if (!strcmp(a, "--web")) {
            if (port_or_on(argv[++i], WEB_PORT, &so.web)) bad_opt = "--web takes a port number, on or off";
            so.web_named = 1;
        }
        else if (!strcmp(a, "--web-host")) {
            so.web_host = argv[++i];
            size_t k = strlen(so.web_host);
            if (!k || k > 120 || strspn(so.web_host, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-.") != k) bad_opt = "--web-host takes a name such as gpsdo.example.org, without a port";
        }
        else if (serve_more(a, i + 1 < argc ? argv[i + 1] : "", &so, bad_text, sizeof bad_text)) { i++; if (*bad_text) bad_opt = bad_text; }
        else if (!strcmp(a, "--ntp")) { if (port_or_on(argv[++i], NTP_PORT, &so.ntp)) bad_opt = "--ntp takes a port number, on or off"; }
#ifdef _WIN32
        else if (!strcmp(a, "--chrony") || !strcmp(a, "--system")) {
            snprintf(bad_text, sizeof bad_text, "%s is for Linux", a);
            bad_opt = bad_text;
        }
#else
        else if (!strcmp(a, "--chrony")) so.chrony = argv[++i];
        else if (!strcmp(a, "--system")) so.system = 1;
#endif
        else if (!strcmp(a, "--history")) { so.history = argv[++i]; if (!*so.history) bad_opt = "--history takes a folder, on or off"; }
        else if ((bit & O_EVENTS) && (bit != O_N || !strcmp(cmd, "events"))) bad_opt = events_option(a, takes_value ? argv[++i] : NULL, &so.al, &ev);
        else if (!strcmp(a, "--name")) vo.name = argv[++i];
        else if (!strcmp(a, "--list")) vo.list = 1;
        else if (!strcmp(a, "--delete")) { if (int_arg(argv[++i], 1, 9999999, &vo.del)) bad_opt = "--delete takes the number of a test; 'antenna --list' shows them"; }
        else if (!strcmp(a, "-s")) serial = argv[++i];
        else if (!strcmp(a, "--force")) force = 1;
        else if (!strcmp(a, "--sats")) sats = 1;
        else if (!strcmp(a, "--beep")) beep = 1;
        else if (!strcmp(a, "--lan")) lan = 1;
        else if (!strcmp(a, "--print")) echo = 1;
        else if (!strcmp(a, "--event-log")) g_actions.event_log = 1;
#ifdef _WIN32
        else if (!strcmp(a, "--syslog")) bad_opt = "--syslog is for Linux; on Windows use --event-log (Windows Event Log)";
#else
        else if (!strcmp(a, "--syslog")) g_actions.event_log = 1;
#endif
        else if (!strcmp(a, "--run")) {
            if (strlen(argv[++i]) >= sizeof g_actions.command) bad_opt = "--run: the command is too long (511 characters at most)";
            else snprintf(g_actions.command, sizeof g_actions.command, "%s", argv[i]);
        } else if (!strcmp(a, "--webhook")) {
            if (strlen(argv[++i]) >= sizeof g_actions.webhook) bad_opt = "--webhook: the address is too long (511 characters at most)";
            else if (!webhook_url_ok(argv[i])) bad_opt = "--webhook: not an http:// or https:// address";
            else snprintf(g_actions.webhook, sizeof g_actions.webhook, "%s", argv[i]);
        }
        else if (!strcmp(a, "--sentences")) {
            so.sentences = argv[i + 1];
            nopts.sentences = nmea_parse_sentences(argv[++i]);
            if (!nopts.sentences) bad_opt = "--sentences takes names from RMC,GGA,ZDA,GSA,GSV,VTG,GLL, e.g. RMC,GGA";
        }
        else if (!strcmp(a, "--talker")) {
            const char *v = so.talker = argv[++i];
            nopts.talker = !strcasecmp(v, "gp") ? TALK_GP : !strcasecmp(v, "gn") ? TALK_GN : TALK_AUTO;
            if (strcasecmp(v, "gp") && strcasecmp(v, "gn") && strcasecmp(v, "auto")) bad_opt = "--talker takes auto, gp or gn";
        }
        else if (!strcmp(a, "--position")) {
            const char *v = so.position = argv[++i];
            nopts.position = !strcasecmp(v, "rounded") ? POS_ROUNDED : !strcasecmp(v, "none") ? POS_NONE : POS_EXACT;
            if (strcasecmp(v, "rounded") && strcasecmp(v, "none") && strcasecmp(v, "exact"))
                bad_opt = "--position takes exact, rounded or none";
        }
        else if (!strcmp(a, "-p") && int_arg(argv[++i], 1, 65535, &port)) bad_opt = "-p takes a port number from 1 to 65535";
        else if (!strcmp(a, "--delay") && int_arg(argv[++i], -NTP_DELAY_MAX, NTP_DELAY_MAX, &delay))
            bad_opt = "--delay takes a whole number of milliseconds from -10000 to 10000";
        else if (!strcmp(a, "--hold") && int_arg(argv[++i], 0, 3600, &hold)) bad_opt = "--hold takes a whole number of seconds from 0 to 3600";
        else if (!strcmp(a, "-t") && int_arg(argv[++i], 0, INT_MAX, &secs)) bad_opt = "-t takes a whole number of seconds, 0 or more";
        else if (!strcmp(a, "-i") && int_arg(argv[++i], 1, 86400, &interval)) bad_opt = "-i takes a whole number of seconds from 1 to 86400";
        else if (!strcmp(a, "-n") && int_arg(argv[++i], 1, 20, &count)) bad_opt = "-n takes a whole number from 1 to 20";
        else if (!strcmp(a, "--plan") && int_arg(argv[++i], 1, 20, &nth)) bad_opt = "--plan takes a number from the list of 'plans', 1 to 20";
        else if (!strcmp(a, "-o")) outfile = argv[++i];
        else if (takes_value) ;                          /* -p, --delay, --hold, -t, -i, -n or --plan, read above */
        else if (!strcmp(a, "-h") || !strcmp(a, "--help")) { usage(); return 0; }   /* status --help */
        else if (a[0] == '-' && (isalpha((unsigned char)a[1]) || a[1] == '-')) {
            snprintf(bad_text, sizeof bad_text, "Unknown option '%s'. --help lists the options", a);
            bad_opt = bad_text;
        }
        else if (np < 4) pos[np++] = a;
        else np++;
    }

    if (bad_opt) { io_eprintf("%s.\n", bad_opt); return 2; }
    so.hide = hide;
    so.ro = ro;
    if (!t_serve_check) hide_for_command(hide);
    if (np < commands[ci].min || np > commands[ci].max) {
        io_eprintf("%s: usage is '%s%s'. --help lists the commands.\n", np < commands[ci].min ? "Missing argument" :
                "Too many arguments", cmd, commands[ci].args);
        return 2;
    }
    if (!strcmp(cmd, "report") && !np && !ev.period && !ev.previous && !so.history && !so.system) {
        io_eprintf("Missing argument: usage is 'report FILE'. --help lists the commands.\n");
        return 2;
    }
    so.al.cfg.hold_s = hold < 0 ? ALERT_HOLD_S : hold;
    so.al.act = g_actions;
    so.al.act.format = so.al.format;
    g_actions.format = so.al.format;
    if (so.al.report_send && !so.al.act.webhook[0]) {
        io_eprintf("--report-send needs the address to send to: --webhook URL.\n");
        return 2;
    }
    /* the app's terminal: another device, or a typed --sim beside a real one, is opened on its own */
    if (g_app_job && g_ses && ((serial && strcasecmp(serial, svc.dev.info.serial)) || g_sim != svc.sim)) g_ses = NULL;
    if (ses_web() && (serial || so.history || so.system || (outfile && !strcmp(cmd, "events")) || (np && !strcmp(cmd, "report")))) {
        io_eprintf("%s: an option or file here does not work in the web app.\n", cmd);      /* no names of files or folders from there */
        return 2;
    }
    if (ses_remote() && serial && strcasecmp(serial, svc.dev.info.serial)) { g_ses->declined = 1; return 1; }
    if (!strcmp(cmd, "help")) { usage(); return 0; }
    if (t_serve_check) ;                                   /* the web app asks only whether these options are right */
    else if (g_ses || g_io.is_app) g_ro_cmd = ro;          /* one command of many here; else for the whole run */
    else if (ro) g_read_only = 1;
    if (!strcmp(cmd, "tui")) {
        if (g_io.is_app || g_ses) { io_eprintf("tui needs a terminal of its own: run it from a shell.\n"); return 2; }
        return cmd_tui(serial, secs);
    }
    if (!strcmp(cmd, "serve")) {
        if (g_io.is_app) { io_eprintf("serve is for the command line program, not for the app.\n"); return 2; }
        so.lan = lan;
        so.delay = delay;
        so.interval = interval;
        so.log = outfile;
        if (t_serve_check) { *t_serve_check = so; return 0; }
        if (!wset.ready) return webset_start(argc, argv, ai, &so);         /* runs this again, with what the web app has changed */
        return cmd_serve(&so, serial, secs);
    }
    if (!strcmp(cmd, "app-feed") && !ses_remote()) {
        io_eprintf("app-feed is for programs: it sends the device's data over the control channel.\n");
        return 2;
    }
    if (!strcmp(cmd, "web-password")) return cmd_web_password(pos[0], lan, so.system);
    if (!strcmp(cmd, "chrony-status")) return cmd_chrony_status(clients);
    if (!strcmp(cmd, "measure-delay")) return cmd_measure_delay(serial, direct, secs, server, servers);
    int early = survey_args(cmd, &vo, secs, outfile);      /* antenna, survey, selftest */
    if (early >= 0) return early;
    int channel = !g_ses && !direct;                       /* try a running service first */
    if (!strcmp(cmd, "selftest")) {
        int rc = channel ? channel_client(cmd, 1, argc, argv, serial, outfile, NULL, &yes) : -1;
        return rc >= 0 ? rc : cmd_selftest(serial, secs < 0 ? SELFTEST_S : secs, outfile);
    }
    if (channel && !strcmp(cmd, "diag")) {
        int rc = channel_client(cmd, 0, argc, argv, serial, NULL, NULL, &yes);
        if (rc >= 0) return rc;
    }
    if (!strcmp(cmd, "list")) return cmd_list();
    if (!strcmp(cmd, "presets")) return cmd_presets();
    if (!strcmp(cmd, "diag")) return cmd_diag(serial);
    if (!strcmp(cmd, "report") && !ev.period && !ev.previous && !so.history && !so.system) return cmd_report(pos[0]);
    if (!strcmp(cmd, "report")) return cmd_period_report(&ev, pos[0], so.history, so.system, serial);
    if (!strcmp(cmd, "events")) return cmd_events(&ev, outfile, yes, so.system || (ses_web() && svc_system));

    /* check what can be checked before the device is opened */
    dev_t_ none = { 0 };
    freq_t hz;
    char why[400];
    BYTE ra = 0, rv = 0;
    if (!strcmp(cmd, "plan")) return cmd_plan(&none, pos[0], 0, 0, nth, 1);      /* pure calculation, no device needed */
    if (!strcmp(cmd, "plans")) return cmd_plans(pos[0], count, serial, direct);
    if (!strcmp(cmd, "set") && freq_check(pos[0], &hz, why, sizeof why)) { io_eprintf("%s\n", why); return 2; }
    if ((!strcmp(cmd, "output") || !strcmp(cmd, "blink")) && onoff(pos[0]) < 0) {
        io_eprintf("%s takes on or off.\n", cmd);
        return 2;
    }
    if (!strcmp(cmd, "drive") && drive_index(pos[0]) < 0) { io_eprintf("Drive must be 8, 16, 24 or 32.\n"); return 2; }
    if (!strcmp(cmd, "reg")) {
        if (byte_arg(pos[0], &ra) || byte_arg(pos[1], &rv)) {
            io_eprintf("reg takes an address and a value from 0 to 255 (or 0x00 to 0xFF).\n");
            return 2;
        }
        if (!force) { io_eprintf("Raw register writes can upset the PLL; add --force to confirm.\n"); return 2; }
    }
    if (changes_device(cmd) && ro_on()) { ro_say(); return 1; }

    if (channel) {
        int rc = channel_client(cmd, commands[ci].opts & O_T, argc, argv, serial, outfile, pos[0], &yes);
        if (rc >= 0) return rc;
    }
    if (!strcmp(cmd, "ubx") && hide_pos()) { io_eprintf("%s\n", UBX_HIDDEN); return 2; }
    dev_t_ d;
    if (dev_open(&d, serial)) return 1;
    int rc = 2;
    if (!strcmp(cmd, "info")) rc = cmd_info(&d);
    else if (!strcmp(cmd, "status")) rc = cmd_status(&d, secs < 0 ? 10 : secs, sats);
    else if (!strcmp(cmd, "log")) rc = cmd_log(&d, secs, interval, outfile, 0, &so.al.cfg, beep);
    else if (!strcmp(cmd, "watch")) rc = cmd_log(&d, secs, 1, NULL, 1, &so.al.cfg, beep);
    else if (!strcmp(cmd, "antenna")) rc = cmd_antenna(&d, secs, vo.name);
    else if (!strcmp(cmd, "survey")) rc = cmd_survey(&d, secs);
    else if (!strcmp(cmd, "sky")) rc = cmd_sky(&d, secs);
    else if (!strcmp(cmd, "ready")) rc = cmd_ready(&d, secs, after, wait);
    else if (!strcmp(cmd, "clock")) rc = cmd_clock(&d, secs < 0 ? 20 : secs, delay);
    else if (!strcmp(cmd, "tui-feed")) rc = cmd_tui_feed(&d, secs);
    else if (!strcmp(cmd, "app-feed")) rc = cmd_app_feed(&d);
    else if (!strcmp(cmd, "nmea")) rc = cmd_nmea(&d, secs, port < 0 ? NMEA_PORT : port, lan, echo, &nopts);
    else if (!strcmp(cmd, "http")) rc = cmd_http(&d, secs, port < 0 ? HTTP_PORT : port, lan);
    else if (!strcmp(cmd, "ubx")) rc = cmd_ubx(&d, secs, port < 0 ? UBX_PORT : port, lan);
    else if (!strcmp(cmd, "ntp")) rc = cmd_ntp(&d, secs, port < 0 ? NTP_PORT : port, lan, delay);
    else if (!strcmp(cmd, "set")) rc = cmd_plan(&d, pos[0], 1, yes, nth, no_wait);
    else if (!strcmp(cmd, "save")) rc = cmd_save(&d, pos[0], yes);
    else if (!strcmp(cmd, "load")) rc = cmd_load(&d, pos[0], yes, no_wait);
    else if (!strcmp(cmd, "output")) rc = cmd_output(&d, pos[0], yes);
    else if (!strcmp(cmd, "drive")) rc = cmd_drive(&d, pos[0], yes);
    else if (!strcmp(cmd, "blink")) {
        BYTE b[2] = { CMD_BLINK, (BYTE)onoff(pos[0]) };
        rc = feat_set(&d, b, 2) ? 1 : 0;
        if (!rc) io_printf(b[1] ? "LED blinking. The device does not report this; look at the device to check.\n"
                             : "LED back to normal.\n");
    } else if (!strcmp(cmd, "reg")) {
        BYTE b[3] = { CMD_WRITE_REG, ra, rv };
        rc = feat_set(&d, b, 3) ? 1 : 0;
        if (!rc) io_printf("Register %u set to %u (0x%02X).\n", ra, rv, rv);
    }
    dev_close(&d);
    return rc;
}
