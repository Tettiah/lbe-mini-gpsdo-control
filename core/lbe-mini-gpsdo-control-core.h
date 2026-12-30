/*
 * lbe-mini-gpsdo-control-core.h - what the CLI and the app use of the core
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../license.txt)
 *
 * The core is lbe-mini-gpsdo-control-core.c. This header declares the types, constants, globals and
 * functions that ../cli/lbe-mini-gpsdo-control-cli.c (main) and ../gui/lbe-mini-gpsdo-control.c
 * use; everything else in the core is static. Not a public interface.
 *
 * Like the core, it uses only compat.h, plat.h and the C library, so it compiles with -DLBE_STRICT.
 */
#ifndef LBE_CORE_H
#define LBE_CORE_H

#include "compat.h"
#include "../plat/plat.h"
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/* Bump with every new version (and MINIGPS_RELEASED, both .rc files and both .manifest files), and keep
   frozen copies of every source file as <name>-<version>.<ext> beside it, with the #include lines in the copies
   pointing to the copies:
     core/  compat.h, lbe-mini-gpsdo-control-core.c and .h, and the parts the core includes: -output.c, -timing.c,
            -events.c, -survey.c, -service.c, -tui.c, -history.c, -histfile.c, -web.c, -webrun.c, -webset.c,
            -webdata.c and -webpage.h (made by tools/web-page.py)
     plat/  plat.h, plat-win.c, plat-linux.c
     cli/   lbe-mini-gpsdo-control-cli.c and .exe
     gui/   lbe-mini-gpsdo-control.c and .exe, and what it includes: draw.h, draw-gdi.c, charts-*.c, pages-*.c
     gui/gtk/  every .c and .h, with gui/draw-cairo.c
   A release script makes them; they are not in the public repository. */
#define MINIGPS_VERSION "1.1.0"
#define MINIGPS_RELEASED "2026-12-30"
/* the button "Visit website" of the apps; the web app has the same address in web/output.js */
#define MINIGPS_DOCS_URL "https://stratuo.com/docs/software/apps/lbe-mini-gpsdo-control/index.html"
#ifndef MINIGPS_BUILD                                     /* a package gives its own version, such as 1.1.0, or 1.1.0+dev20261230.0120 for a test build */
#define MINIGPS_BUILD MINIGPS_VERSION
#endif
#if defined(_WIN64) || (!defined(_WIN32) && defined(__x86_64__))
#define MINIGPS_PLATFORM "x64"
#elif defined(__aarch64__)
#define MINIGPS_PLATFORM "arm64"
#elif defined(__arm__)
#define MINIGPS_PLATFORM "arm"
#else
#define MINIGPS_PLATFORM "x86"
#endif

#if defined(__GNUC__) && defined(__MINGW_PRINTF_FORMAT)
#define LBE_PRINTF(f, a) __attribute__((format(__MINGW_PRINTF_FORMAT, f, a)))
#elif defined(__GNUC__)
#define LBE_PRINTF(f, a) __attribute__((format(printf, f, a)))
#else
#define LBE_PRINTF(f, a)
#endif

/* ------------------------------------------------------------------ */
/* Console I/O hooks                                                    */
/* ------------------------------------------------------------------ */

/* Where the core's console output goes and where its one question (confirm, "[y/N]") is answered.
   Real files (CSV logs, profiles, report input) do not go through here. */
typedef struct {
    int   (*out)(const char *fmt, va_list ap);   /* standard output, like vprintf */
    int   (*err)(const char *fmt, va_list ap);   /* standard error, like vfprintf(stderr, ...) */
    char *(*read_line)(char *buf, int n);        /* one answer line, like fgets(buf, n, stdin) */
    void  (*flush)(void);                        /* after a prompt or a progress line, like fflush(stdout) */
    int   is_app;                                /* 1 in the app: a closed stdout pipe does not end a run */
} lbe_io_t;

/* Sets the hooks; a NULL hook (or io == NULL) means the stdio default. Call once at start-up,
   before any command runs. */
void lbe_set_io(const lbe_io_t *io);

/* ------------------------------------------------------------------ */
/* Device                                                               */
/* ------------------------------------------------------------------ */

/* Published output range; the divider arithmetic reaches a little further (FOUT_MIN/MAX) */
#define PUB_MIN 400u
#define PUB_MAX 810000000u
#define FOUT_MIN 365u          /* 4.2 GHz / (11 * 2^20) */
#define FOUT_MAX 812500000u    /* 6.5 GHz / (4 * 2) */

extern const int drive_ma[4];             /* drive setting 0..3 in mA */
extern const double drive_dbm[4];         /* Leo Bodnar's published output power per drive setting, at 10 MHz */

extern int g_sim;                         /* simulated device (--sim or GPSDO_SIM=1) */
int data_dir(char *t, size_t n, int system);     /* where the program keeps its own files; 0 = nowhere */
extern volatile LONG g_stop;              /* set by Ctrl+C (plat_console_on_break) or the app's Stop button */

typedef plat_hid_info_t devinfo_t;   /* path, serial, product, version */

typedef struct {
    plat_hid_t *hid;                  /* NULL for the simulator */
    devinfo_t  info;
    USHORT     in_len, feat_len;
    BYTE      *inbuf;
} dev_t_;

int  enum_devices(devinfo_t *out, int max);
int  dev_open(dev_t_ *d, const char *want_serial);
void dev_close(dev_t_ *d);
int  input_read(dev_t_ *d, DWORD ms);

/* ------------------------------------------------------------------ */
/* Frequency plan                                                       */
/* ------------------------------------------------------------------ */

typedef struct {
    uint32_t gps_hz;   /* GPS time-pulse frequency feeding the PLL */
    uint32_t n31;      /* input divider                             */
    uint32_t n2_hs, n2_ls;   /* feedback divider (VCO = f3 * N2)     */
    uint32_t n1_hs, nc1_ls;  /* output divider                       */
    uint32_t nc2_ls;
    uint32_t bw;       /* loop bandwidth select                      */
    int      pass;     /* 1 = in-spec VCO window, 2 = extended       */
} plan_t;

double plan_fosc(const plan_t *p);
double plan_fout(const plan_t *p);
int    plan_search(uint32_t fout, plan_t *best, uint32_t *actual);
int    read_config(dev_t_ *d, plan_t *p, int *en, int *drv);

/* Frequencies for common uses (the Frequency page's buttons) */
typedef struct { const char *name; uint32_t hz; const char *label, *use; } preset_t;
#define PRESET_COUNT 6
extern const preset_t presets[PRESET_COUNT];

int parse_freq(const char *s, uint32_t *out);   /* a preset name or a frequency; 0 = done */
int onoff(const char *s);                       /* 1 on, 0 off, -1 neither */

/* ------------------------------------------------------------------ */
/* Setting the output (lbe-mini-gpsdo-control-output.c)                  */
/* ------------------------------------------------------------------ */

typedef struct { uint64_t num, den; } freq_t;      /* the exact value in Hz, reduced: 1000.5 Hz is 2001/2 */

int    parse_freq_ex(const char *s, freq_t *out);  /* a preset, a frequency (10M, 1000.5) or a period (100us, 2.5ms); 0 = done */
int    freq_check(const char *s, freq_t *out, char *why, size_t n);    /* also its range; 0 = fine, else why[] says what is wrong */
void   freq_to_text(freq_t f, char *t, size_t n);     /* "10000000", "1000.5", "about 333.333333333"; without the unit */
double freq_hz(freq_t f);
double freq_diff(freq_t a, freq_t b);              /* a - b in Hz, also when both are nearly the same */
int    freq_same(freq_t a, freq_t b);
freq_t plan_freq(const plan_t *p);                 /* what the plan makes, exactly */

/* The plans for want, best first, at most max (the first is what "set" writes, number N what "set --plan N" does).
   Returns how many. *actual is want, or, when that has none, the closest value that has: this can take a second. 0 = none. */
int    plan_find(freq_t want, plan_t *out, int max, freq_t *actual);

/* Read-only: the program that has the device open refuses every change of plan, output, drive and registers, also for
   its clients. Any thread may set it at any time. */
extern volatile LONG g_read_only;

/* Output off after a long loss of lock. A program that has the device open calls own_lockoff() after every own_round()
   that returned 1; the state is kept inside. lockoff_update() alone is the rule: 1 = now, once per loss. */
#define LOCKOFF_MIN     1                /* minutes */
#define LOCKOFF_MAX     1440
#define LOCKOFF_DEFAULT 30
typedef struct { int started, armed, out, fired; DWORD since, last; } lockoff_t;
int  lockoff_update(lockoff_t *s, int flags, DWORD now, int minutes);      /* minutes 0 = switched off */
int  lockoff_arg(const char *s, int *minutes);     /* "30", "on", "off"; 0 = understood */
enum { LOCKOFF_NONE, LOCKOFF_DONE, LOCKOFF_READ_ONLY, LOCKOFF_FAILED };    /* the last two: the output is still on */
int  own_lockoff(int minutes, char *text, size_t n);       /* not LOCKOFF_NONE: text[] is news for the log, events, alerts */

/* The user's own frequency buttons, kept in one setting: name|frequency;name|frequency... with \ before \ | and ; */
#define FAV_MAX  6
#define FAV_NAME 24                      /* characters */
typedef struct { char name[4 * FAV_NAME + 2], freq[32]; } fav_t;
int  fav_ok(const fav_t *f, char *why, size_t n);          /* 1 = may be kept, else why[] says what is wrong */
int  favs_parse(const char *s, fav_t *out);                /* out[FAV_MAX]; returns how many; damaged ones are left out */
int  favs_text(const fav_t *f, int count, char *out, size_t n);        /* 0 = done, -1 = out is too small */

/* ------------------------------------------------------------------ */
/* UBX stream decoding                                                  */
/* ------------------------------------------------------------------ */

typedef struct {
    int state, cls, id, len, pos;
    BYTE ck_a, ck_b, rx_a;
    BYTE payload[1024];
} ubx_t;

typedef struct {
    int have_pvt, fix, num_sv, valid;
    int year, mon, day, hh, mm, ss;
    double lat, lon, alt;
    int have_clk; long clk_bias_ns, clk_drift_nss; unsigned long facc_ps;
    int sats_seen, sats_used, best_cno;
    int sat_cno[64], sat_id[64], sat_used_flag[64], nsat;
    char sat_sys[64];                      /* system letter; the same number is reused across systems */
    DWORD pvt_tick, clk_tick, sat_tick;   /* when each message type last arrived */
    int fix_ok;                            /* the receiver says the fix is usable */
    double height, speed, course;          /* above the ellipsoid (m), over ground (m/s), degrees */
    double pdop, hdop, vdop;               /* 0 = not reported */
    DWORD dop_tick;
    /* sky positions, including satellites with no signal yet */
    struct { char sys; int id, el, az, cno, used; } sky[96];
    int nsky;
    DWORD navsat_tick;
    long long pvt_mono;                    /* PC counter when NAV-PVT arrived, 100 ns */
    int nano;                              /* adds to hh:mm:ss, may be negative */
    uint32_t tacc_ns;                      /* the receiver's estimate of its time error; read it with tacc_known() */
    int have_leap, leap_valid;             /* NAV-TIMELS; bits: 1 leap_now is valid, 2 the next two are */
    int leap_now, leap_change;             /* GPS minus UTC in s; +1 or -1 when a leap second is planned */
    long leap_in_s;                        /* seconds to it when the message came */
    DWORD leap_tick;
} gpsstate_t;

/* Whole UBX frames and NMEA sentences for the UBX bridge (ubx_frames) */
typedef struct {
    BYTE buf[4096];
    int n;
} ubx_framer_t;

long long mono_100ns(void);               /* the PC's steady counter in 100 ns units */
void ubx_feed(ubx_t *u, BYTE c, gpsstate_t *g);
int  ubx_frames(ubx_framer_t *f, const BYTE *in, int len, BYTE *out, int outmax);
int  ubx_enable(dev_t_ *d, int id, int rate);
double avg_used_cno(const gpsstate_t *g); /* mean C/N0 of the satellites used in the fix; 0 if none */
double strongest_four(const gpsstate_t *g); /* mean of the four highest C/N0: the figure of the antenna test */

/* ------------------------------------------------------------------ */
/* Holdover, start-up, CSV logging and alerts                           */
/* ------------------------------------------------------------------ */

typedef struct { int had_signal, active; DWORD since; } holdover_t;
typedef struct { DWORD start; int started, seen_signal, seen_lock, hinted; } startup_t;

long holdover_update(holdover_t *h, int flags, DWORD now);              /* seconds in holdover, or -1 */
int  startup_update(startup_t *s, int flags, DWORD now, const char **hint);

#define LOG_STALE_MS 5000    /* older receiver data is left blank, not repeated */

extern const char *log_why;               /* why log_open() failed */
FILE *log_open(const char *path);
int   log_row(FILE *f, int flags, int losses, const gpsstate_t *g, long holdover_s);   /* the app's Record button */
void  log_default_name(char *out, size_t n);

#define ALERT_HOLD_S 3       /* a change must last this long before it is reported */
#define ALERT_GAP_MS 3000    /* after a pause in checking, start the hold time again */

/* AL_SATS, AL_WEAK and AL_HOLD are off unless alert_cfg_t gives them a limit */
enum { AL_GPS, AL_PLL, AL_FIX, AL_SATS, AL_WEAK, AL_HOLD, AL_COUNT };

typedef struct {
    int   armed;             /* has been good once, so losing it is news */
    int   active;            /* alert raised and not yet recovered       */
    int   pending;           /* a change is waiting out the hold time    */
    DWORD since, down_at;
} alert_t;

typedef struct {
    alert_t a[AL_COUNT];
    DWORD   last;
    int     raised;          /* alerts raised so far */
    int     quiet;           /* the signal or the fix was lost: AL_SATS and AL_WEAK wait until a while after quiet_at */
    DWORD   quiet_at;
} monitor_t;

void alert_text(char *out, size_t n, const char *head, const char *what);
int  monitor_update(monitor_t *m, int flags, const gpsstate_t *g, int hold_s,
                    void (*say)(int raised, const char *line));

/* Alert actions: the system log (Windows Event Log, syslog on Linux), a command, a webhook */
typedef struct { int event_log; char command[512]; char webhook[512]; int format; } actions_t;    /* format: HOOK_AUTO ... */

void webhook_send(const char *url, int raised, const char *line, void (*done)(int code, const char *err));
void alert_act(const actions_t *a, int raised, const char *line, void (*hook_done)(int code, const char *err));

/* ------------------------------------------------------------------ */
/* Alerts and events (lbe-mini-gpsdo-control-events.c)                  */
/* ------------------------------------------------------------------ */

/* What to watch for. 0 = that kind is off; hold_s 0 = report at once. */
typedef struct { int hold_s, min_sats, min_cno, max_holdover_min; } alert_cfg_t;
#define ALERT_HOLD_MAX     3600      /* the ranges the options and the apps' boxes take */
#define ALERT_SATS_MAX     50
#define ALERT_CNO_MAX      60        /* dBHz */
#define ALERT_HOLDOVER_MAX 10080     /* minutes, a week */
int  monitor_check(monitor_t *m, int flags, const gpsstate_t *g, const alert_cfg_t *c,
                   void (*say)(int raised, const char *line));      /* monitor_update() with all kinds */

/* The form of a webhook's message. Auto: ntfy when the host is ntfy.sh or begins with "ntfy.", else JSON. */
enum { HOOK_AUTO, HOOK_JSON, HOOK_NTFY };
int  webhook_format(const char *name);                              /* "auto", "json", "ntfy"; -1 = none of them */
int  webhook_uses_ntfy(int format, const char *url);
void webhook_send_as(int format, const char *url, int raised, const char *line, void (*done)(int code, const char *err));
void alert_sentence(char *out, size_t n, const char *line);         /* a line of alert_text() as a sentence for people */

/* The event log, events.csv in data_dir(): utc,source,kind,text. Safe from any thread and between programs. */
void event_open(const char *source, int system);                    /* once at the start: "app", "service"; else "command" */
LBE_PRINTF(2, 3) int event_add(const char *kind, const char *fmt, ...);    /* 0 = written; a folder that fails is said once */
void event_alert(int raised, const char *line);                     /* a line from monitor_check() or alert_text(): its kind is found */
typedef struct { long long utc; char source[16], kind[16], text[200]; } event_t;         /* utc: seconds since 1970 */
int  events_read(event_t **out, int max, long long since, int system);      /* the newest max (0 = all) from since on, oldest
                                                                       first; free() *out. How many, -1 = no memory,
                                                                       -2 = the log is there but cannot be read */
int  events_export(const char *path, const event_t *e, int n);      /* as CSV; 0 = done */
int  event_is_alert(const event_t *e);                              /* something was lost or went wrong; 0 = also a recovery */

struct status;                                                      /* status_t, below */
/* "Still running". Call often; 1 = send heartbeat_text() now. hours 0 = off. The first after one period. */
typedef struct { int hours; ULONGLONG next; } heartbeat_t;
#define HEARTBEAT_MAX 168
int  heartbeat_due(heartbeat_t *h, int hours);
void heartbeat_text(char *out, size_t n, const struct status *s, long long alert_ago_s, long long up_s);    /* alert_ago_s -1 = none yet */

/* The report of a week or month, from the rings of lbe-mini-gpsdo-control-history.c (pass g_ring). */
enum { PERIOD_OFF, PERIOD_WEEK, PERIOD_MONTH };
typedef struct { int kind; long long from, to; char name[24]; } period_t;    /* seconds since 1970, to is no longer in it;
                                                                                name: 2026-w51 or 2026-12 */
int  period_kind(const char *name);                                 /* "week", "month", "off"; -1 = none of them */
void period_at(period_t *p, int kind, long long utc);               /* the one that utc lies in, by local time */
void period_before(period_t *p);
int  period_report(const void *rings, const period_t *p, long long now, int system, char *text, size_t n, char *brief, size_t bn);
                                                                    /* 1 = made, 0 = the history has nothing of it */
typedef struct { char done[24]; ULONGLONG next; int said; } period_state_t;    /* zero at the start */
int  period_run(period_state_t *st, int kind, const void *rings, int system, char *path, size_t n, char *brief, size_t bn);
     /* Call every second or so, once the history is loaded. 1 = the report of the period that has ended was written to
        path (once, also after a restart), 0 = nothing to do, -1 = cannot be written (said once per period; tried again) */

/* ------------------------------------------------------------------ */
/* NMEA 0183 output                                                     */
/* ------------------------------------------------------------------ */

#define NMEA_PORT    10110             /* registered for NMEA 0183 over IP */
#define NMEA_CLIENTS 8
#define NMEA_MAX     4096              /* room for one second of sentences */

/* Which sentences to send, which talker ID, and how much of the position to give away. */
enum { NS_RMC = 1, NS_GGA = 2, NS_ZDA = 4, NS_GSA = 8, NS_GSV = 16, NS_VTG = 32, NS_GLL = 64, NS_COUNT = 7 };
#define NS_DEFAULT (NS_RMC | NS_GGA | NS_ZDA | NS_GSA | NS_GSV)
extern const char *const nmea_names[NS_COUNT];
enum { TALK_AUTO, TALK_GP, TALK_GN };
enum { POS_EXACT, POS_ROUNDED, POS_NONE };
typedef struct { unsigned sentences; int talker, position; } nmea_opts_t;

typedef struct {
    int up;
    plat_sock_t listener, client[NMEA_CLIENTS];
    plat_addr_t from[NMEA_CLIENTS];           /* who each one is */
    plat_tm_t since[NMEA_CLIENTS];            /* when it connected, local time */
} nmea_server_t;

int  nmea_build(const gpsstate_t *g, const nmea_opts_t *o, char *out);
int  nmea_open(nmea_server_t *s, int port, int lan);
void nmea_drop(nmea_server_t *s, int i);
int  nmea_poll(nmea_server_t *s);
void nmea_client_text(const nmea_server_t *s, int i, char *t, size_t n);
void nmea_send(nmea_server_t *s, const char *data, int len);
void nmea_close(nmea_server_t *s);
int  nmea_due(const gpsstate_t *g, long long *last);

/* ------------------------------------------------------------------ */
/* NTP time server                                                      */
/* ------------------------------------------------------------------ */

#define NTP_PORT   123
#define NTP_WINDOW 512                             /* room for 30 s at up to 17 messages a second */
#define NTP_DELAY_MAX 10000                        /* ms either way: --delay and the app's Correction box */

typedef struct {
    int up;
    plat_sock_t sock;
    plat_thread_t thread;
    volatile LONG stop, requests, delay_ms;
    long long offset[NTP_WINDOW];                  /* UTC minus PC counter, 100 ns */
    long long when[NTP_WINDOW];                    /* PC counter at each */
    int n, next;
    long long first_mono, last_mono, seen;
    volatile LONG leap;                            /* the NTP leap indicator, from ntp_feed() */
} ntp_server_t;

void ntp_feed(ntp_server_t *s, const gpsstate_t *g);
int  ntp_time(ntp_server_t *s, long long mono, long long *now, long long *confirmed);
int  ntp_open(ntp_server_t *s, int port, int lan, int delay_ms);
void ntp_close(ntp_server_t *s);
void ntp_port_error(char *t, size_t n, int port);
void lan_addresses(char *t, size_t n);

/* ------------------------------------------------------------------ */
/* Time and state (lbe-mini-gpsdo-control-timing.c)                     */
/* ------------------------------------------------------------------ */

/* Hide the position: log rows, NMEA, the command status and the UBX server obey it. --hide-position in front of one
   command sets it for that command alone, so ask hide_pos(), which knows both. */
extern int g_hide_pos;
int  hide_pos(void);
#define UBX_HIDDEN "The UBX server cannot run while the position is hidden: its data contains it. Switch one of them off."

/* The receiver's own time accuracy, before the delay over USB. 0 = not known (or older than 5 s). */
int  tacc_known(const gpsstate_t *g);
void tacc_text(char *t, size_t n, uint32_t ns);        /* "25 ns", "4.2 us", "12 ms" */

/* Ready to use: a rule of time, not a measurement. Call for every report with plat_tick64_ms(), and once with
   connected = 0 when the device is gone. What was not watched for 10 s does not count. */
#define READY_LIMIT_S 900              /* the maker's advice is 10 to 15 minutes */
enum { READY_NO, READY_SETTLING, READY_YES };
typedef struct {
    int       state, limit_s;
    int       looked, locked;          /* reports have come; the PLL is locked */
    int       from_start;              /* it already was at the first look: locked_s is the least it can be */
    long      locked_s;
    ULONGLONG since, last;             /* plat_tick64_ms() */
} ready_t;
extern int g_ready_limit_s;            /* for the owner and /status */
int  ready_update(ready_t *r, int flags, int connected, ULONGLONG now, int limit_s);     /* returns the state */
void ready_text(const ready_t *r, char *t, size_t n);  /* one sentence */
int  ready_fresh(const ready_t *r);    /* 1 = reports come: only then is the state worth showing */
int  own_ready(ready_t *r);            /* the owner's, kept by own_round(); 1 = reports come; 0 = all of *r is 0 */

/* Since when the PLL is locked. The ready state knows it to the second when it saw the lock come. When the PLL was locked
   at the first look (the program was started later), the history knows more: hist_lock_start(). */
enum { SINCE_EXACT, SINCE_ABOUT, SINCE_AT_LEAST };     /* ABOUT: from the history's 5-minute or 1-hour samples */
typedef struct {
    int       known;                   /* 0 = not locked, or no reports */
    int       how;                     /* SINCE_... */
    long long utc, seconds;            /* the start in seconds since 1970, and how long ago that is */
} lock_since_t;
void lock_since(lock_since_t *l, const ready_t *r, long long hist, int how);   /* hist: the history's start, 0 = none */
void own_lock_since(lock_since_t *l, const ready_t *r);                        /* the same with the service's history */
void lock_since_parts(const lock_since_t *l, char *when, size_t n1, char *span, size_t n2);   /* "at least since 2026-12-28 19:04:34 UTC", "2 h 13 min" */

/* A leap second, from NAV-TIMELS (0x26): ask for LEAP_MSG at LEAP_RATE. */
#define LEAP_MSG  0x26
#define LEAP_RATE 4
typedef struct {
    int  change;                       /* +1 a second is added, -1 one is left out, 0 = none announced */
    long in_s;                         /* seconds to it */
    int  indicator;                    /* for NTP and chrony: 1 (61 s) or 2 (59 s) on the UTC day that ends with it */
} leap_t;
int  leap_state(const gpsstate_t *g, leap_t *l);       /* 1 = announced */
void leap_text(const leap_t *l, char *t, size_t n);    /* "Leap second: one second is added in 3.2 days ..." */

/* The computer's clock against GPS time. Feed every message, ask when you like. It never sets a clock. */
typedef struct { ntp_server_t t; } clock_check_t;
extern int g_clock_delay_ms;           /* the measured USB delay for /status of the service */
void clock_check_start(clock_check_t *c, int delay_ms);
void clock_check_feed(clock_check_t *c, const gpsstate_t *g);
int  clock_check_get(clock_check_t *c, double *offset_ms, double *spread_ms);     /* computer minus GPS; 1 = known */

/* chrony, asked with chronyc. chrony_read() can take some seconds: not on the thread of a window. */
enum { CHRONY_NOT_HERE = -3, CHRONY_NO_PROGRAM = -2, CHRONY_SILENT = -1, CHRONY_OFF = 0, CHRONY_RUNS = 1 };
enum { CHRONY_CLIENTS_NO, CHRONY_CLIENTS_YES, CHRONY_CLIENTS_ROOT };
#define CHRONY_CLIENTS 32
typedef struct {
    int  running;                      /* CHRONY_..., above */
    char ref[64];                      /* what chrony follows, "" = nothing yet */
    int  stratum, leap;                /* leap: 0 none, 1 added, 2 left out, 3 not synchronised */
    double system_ms, rms_ms, error_ms;    /* computer clock minus chrony's time; its usual error; the most it can be */
    int  sources;
    char mini;                         /* the mini's state in "chronyc sources" (* + - ? x ~), 0 = not listed */
    int  mini_reach, mini_noselect;    /* the last 8 polls as bits; noselect: 1 yes, 0 no, -1 not known */
    long mini_last_s;                  /* age of the last sample, -1 = none */
    double mini_offset_ms;             /* computer clock minus the mini's time */
    int  mini_samples;                 /* the next one from "chronyc sourcestats"; 0 = none */
    double mini_spread_ms;
    int  have_clients;                 /* CHRONY_CLIENTS_...: ROOT = only root may ask */
    int  clients, listed;              /* computers that have asked for the time; how many are in client[] */
    struct { char name[64]; unsigned long requests, dropped; long last_s; } client[CHRONY_CLIENTS];
} chrony_state_t;
int  chrony_read(chrony_state_t *c, int with_clients); /* returns running */
void chrony_text(const chrony_state_t *c, char *t, size_t n);  /* the answer in words, several lines */

/* ------------------------------------------------------------------ */
/* Status server (HTTP) and UBX bridge                                  */
/* ------------------------------------------------------------------ */

#define HTTP_PORT    10111             /* status for monitoring tools */
#define UBX_PORT     10112             /* the receiver's own messages, for u-center or PyGPSClient */
#define WEB_PORT     10114             /* the web app of the service: a page and an API behind a password */
#define HTTP_CLIENTS 8

/* What the status server reports. The CLI fills in what it knows; the app adds its history figures.
   The position is left out on purpose: monitoring needs the state, not where the antenna is. */
typedef struct status {
    int connected, reports, flags, losses;
    long holdover_s;                   /* -1 = not in holdover */
    const gpsstate_t *g;
    int have_plan, enabled, drive;
    plan_t plan;
    char serial[64];
    unsigned alerts;                   /* raised since the program started */
    int have_day;                      /* the app's last-24-hours figures below are filled in */
    double day_gps_pct, day_pll_pct;
    unsigned day_losses, day_longest_s;
    int have_ready;                    /* ready and computer_offset_ms (computer minus GPS) are filled in */
    ready_t ready;
    lock_since_t lock;                 /* since when the PLL is locked */
    int have_offset;
    double computer_offset_ms;
} status_t;

typedef struct { plat_sock_t s; int len; DWORD since; char req[8192]; } http_conn_t;   /* room for a browser's cookies */
typedef struct { int up, lan; plat_sock_t listener; http_conn_t c[HTTP_CLIENTS]; long requests; } http_server_t;

/* Answers one request: path in, body, content type and status code out. */
typedef void (*http_answer_t)(const char *path, char *body, size_t n, const char **type, int *code, void *ctx);

int  http_open(http_server_t *h, int port, int lan);
void http_close(http_server_t *h);
void http_poll(http_server_t *h, http_answer_t answer, void *ctx);
void status_answer(const char *path, char *body, size_t n, const char **type, int *code, void *ctx);  /* ctx: a status_t */

/* ------------------------------------------------------------------ */
/* Statistics, diagnostics and the commands                             */
/* ------------------------------------------------------------------ */

int allan(const double *y, int n, double tau0, double *tau, double *adev, int *used, int max);
int diag_system(char *o, size_t n);
int diag_state(const status_t *s, char *o, size_t n);

/* ------------------------------------------------------------------ */
/* Antenna tests, survey, web page (lbe-mini-gpsdo-control-survey.c)    */
/* ------------------------------------------------------------------ */

/* Saved antenna tests: antenna.csv in data_dir(). Functions that fail return -1, with a sentence without its full
   stop in why (1400 bytes hold any). Names are UTF-8, up to 40 characters, without control characters. */
#define ANT_NAME_CHARS 40
typedef struct { char utc[24], name[124]; int seconds; double four, used, received; } ant_t;     /* four: strongest four, dBHz */
const char *ant_name_problem(const char *name);          /* NULL = the name can be used */
int ant_load(ant_t **list, int *bad, char *why, size_t whyn);    /* how many, oldest first: number 1; free() the list;
                                                            bad: lines that were not understood and are left out */
int ant_save(const char *name, int seconds, double four, double used, double received, char *why, size_t whyn);   /* 0 = done */
int ant_delete(int number, const char *utc, ant_t *gone, char *why, size_t whyn);    /* from 1; utc: only if it is still that
                                                            test, or NULL; gone: the deleted one, or NULL. 0 = done */
int ant_better(const ant_t *a, const ant_t *b);          /* 1 = a is the better one */

/* Position survey: start with a survey_t of zeros and call survey_add() after each report. */
#define SURVEY_S     172800                  /* two days, unless -t says otherwise */
#define SURVEY_MIN_S 60
#define SURVEY_FIXES 10                      /* fewer give no result */
typedef struct { long long n, last; double first[4], mean[4], sq[4]; } survey_t;
typedef struct {
    long long fixes;
    double lat, lon, alt, height;            /* degrees; metres above sea level and above the ellipsoid */
    double east, north, horizontal, vertical;    /* spread: standard deviation, metres; horizontal: both together */
} survey_result_t;
int survey_add(survey_t *s, const gpsstate_t *g);            /* 1 = a new 3D fix was counted */
int survey_get(const survey_t *s, survey_result_t *r);       /* 1 = there is a result */
int survey_save(const survey_result_t *r, long long seconds, char *why, size_t whyn);    /* to survey.csv; 0 = done */

/* The status server's page shows the last WEB_ALERTS lines it was given here: call it for every alert and recovery. */
#define WEB_ALERTS 5
void web_alert(int raised, const char *line);

/* The whole CLI: one command line, argv[0] is skipped. Returns the exit code. */
int cli_main(int argc, char **argv);

/* ------------------------------------------------------------------ */
/* The app as the device's owner (lbe-mini-gpsdo-control-service.c)     */
/* ------------------------------------------------------------------ */

/* All for one thread, the app's worker, except own_job_run(). While the device is open, other programs'
   commands run through the control channel, as with "serve". None of these waits for a client. */

typedef struct session session_t;

enum { OWN_NONE = -1, OWN_IN_USE = -2 };     /* no device; a service, another copy of the app or a tui has it */
int  own_open(const char *serial, int kind); /* 0 = open, or a code above; kind 'A' app, 'T' tui (told to clients) */
int  own_holder(void);                       /* after OWN_IN_USE: 'S' service, 'A' app, 'T' tui, 0 = not known */
int  own_denied(void);                       /* and 1 = it is the system service, but this user is not in its group */
void own_give_up_on(volatile long *flag);    /* own_open() and sub_open() wait for a busy owner up to 9 s, or until *flag */
dev_t_ *own_dev(void);                       /* the open device: its description and the last report */
void own_need(int id, int rate);             /* a receiver message the app itself needs; before the first own_round() */
int  own_round(void);                        /* 1 = a report in own_dev()->inbuf, 0 = none came, -1 = unplugged */
int  own_try_lock(void);                     /* 1 = no command is in the middle of a change: read_config() may run */
void own_unlock(void);
int  own_changed(int *blink);                /* 1 = a client has changed output, drive or plan; *blink: 1, 0 or -1 */

session_t *own_job(void);                    /* a place for a command of the app's terminal, or NULL */
int  own_job_run(session_t *s, int argc, char **argv);     /* cli_main() there, on a thread of its own */

void own_stop(void);                         /* has every command end; then own_round() until own_ended() */
int  own_ended(void);
void own_close(void);                        /* also when the device is gone */

/* ------------------------------------------------------------------ */
/* The app beside the device's owner (lbe-mini-gpsdo-control-service.c)  */
/* ------------------------------------------------------------------ */

/* When own_open() says OWN_IN_USE: what the owner receives comes through the control channel, read only, so that
   the app shows the device as if it had opened it. One thread at a time; only the connecting can wait (4 s). */
typedef struct subscription sub_t;
enum { SUB_INFO, SUB_REPORT, SUB_CONFIG, SUB_BLINK, SUB_HISTORY, SUB_SWITCHES, SUB_READY };
enum { SUB_END = -1, SUB_OLD = -2 };         /* the owner has gone or stopped answering; it does not know this yet */
typedef struct {
    int       type;
    int       holder, has_history;           /* INFO, the first event: 'S', 'A', 'T' or 0; 1 = HISTORY will come */
    int       read_only;                     /* INFO, SWITCHES: 1 = the owner refuses changes */
    devinfo_t info;                          /* INFO, without the path */
    BYTE     *data;                          /* REPORT: as dev_t_.inbuf, until the next call; HISTORY: the bytes of */
    size_t    len;                           /*   a history.bin, for the caller to free() */
    long long mono;                          /* REPORT: mono_100ns() when it arrived */
    int       enabled, drive, blink;         /* CONFIG (at first and after a change), BLINK */
    plan_t    plan;
    int       hide_pos;                      /* SWITCHES: 1 = the owner hides the position: do so too */
    ready_t   ready;                         /* READY: the owner's (it has watched longer); go on with ready_update() */
} sub_event_t;

sub_t *sub_open(const char *serial);         /* NULL = nobody answers; serial: only this device, or NULL */
int  sub_next(sub_t *s, sub_event_t *e, DWORD ms);           /* 1 = an event, 0 = none within ms, or a code above */
void sub_close(sub_t *s);                    /* NULL is allowed */

#endif /* LBE_CORE_H */
