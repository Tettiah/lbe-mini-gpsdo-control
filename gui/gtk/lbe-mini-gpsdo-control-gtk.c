/*
 * lbe-mini-gpsdo-control-gtk - LBE-Mini GPSDO Control, the GTK 4 app (for the Raspberry Pi desktop; also builds on Windows)
 * Version: MINIGPS_VERSION in ../../core/lbe-mini-gpsdo-control-core.h (shared with the CLI and the Windows app)
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../../license.txt)
 *
 * Roadmap phases 7 and 8: every page of the Windows app (Home, Dashboard, Sky plot, Satellites, History,
 * Stability, Position, X-Y plot, Frequency, NMEA server, Automation, NTP server, Terminal, Help, About,
 * Settings). NOT YET TRIED ON LINUX: written and checked on Windows (MSYS2 UCRT64) only.
 *
 * The same core as the CLI and the Windows app, linked in. The charts are the Windows app's own painters
 * (../charts-*.c, included below unchanged), drawn through draw.h by its cairo/Pango back end
 * (../draw-cairo.c, included too). The terminal runs any lbe-mini-gpsdo-control-cli command through
 * cli_main() with the core's lbe_io_t hooks; a question of the core becomes a Yes/No dialog.
 *
 * Also included, as parts of this one translation unit: gtk-history.c (the history file, recording, the
 * CSV and PDF exports), gtk-servers.c (NMEA, NTP and status servers, UBX bridge, alert actions, automatic
 * profiles, diagnostics), gtk-alerts.c (the Alerts and Events pages, messages and reports, the switches of the Settings
 * page), gtk-cards.c (the Help and About pages), gtk-state.c (ready state, clocks, hidden position),
 * gtk-plans.c (frequencies, plans, the result of a command) and gtk-tests.c (antenna test, survey, self-test, chrony).
 *
 * Threads: the GTK main thread owns the widgets and never touches the device. One worker thread owns the
 * device through the core's owner functions (own_open() ...), as the Windows app's does: while this app has
 * the device, CLI and tui commands run through it over the control channel; when a service, another app or
 * a tui has it, the worker subscribes to that owner's reports, settings and history (sub_open() ..., read only)
 * and feeds them to the same parser, the app says who has the device, and its commands go through the channel.
 * Once the owner has gone the worker opens the device itself; after a service only when none has come back
 * within SERVICE_BACK_MS, or a restart of the service would find the device taken. An owner of an earlier version has no such feed:
 * then the app only says who has the device and tries again every 2 s.
 * Terminal commands run one at a time, each on a thread of its own. The worker hands its data over under
 * a mutex; a 250 ms timer on the main thread picks it up. Output and questions reach the main thread
 * through g_idle_add(). The servers run on the main thread from timers, as in the Windows app (sockets
 * only, never the device). Closing waits for a running command before the worker closes the device.
 *
 * Settings: a key file, <user config dir>/lbe-mini-gpsdo-control/gtk.ini (g_get_user_config_dir(), so
 * XDG_CONFIG_HOME on Linux; on Windows the folder is lbe-mini-gpsdo-control-gtk, apart from the Windows
 * app's own). Never the Windows app's registry key. History: <user data dir>/lbe-mini-gpsdo-control/history.bin
 * (XDG_DATA_HOME, ~/.local/share), the Windows app's file format; one writer at a time (flock).
 *
 * Build, Windows (MSYS2 UCRT64; GTK 4 is not in the MINGW64 repository), from this folder:
 *   gcc -O2 -Wall -Wextra -o lbe-mini-gpsdo-control-gtk.exe lbe-mini-gpsdo-control-gtk.c
 *       ../../core/lbe-mini-gpsdo-control-core.c ../../plat/plat-win.c $(pkg-config --cflags --libs gtk4)
 *       -lhid -lsetupapi -lws2_32 -lwinhttp -lm
 *   (or ../../tests/scripts/phase7/build-gtk.sh; running it needs C:\msys64\ucrt64\bin on PATH)
 * Build, Linux: make -f makefile.linux gui (needs pkg-config gtk4: sudo apt install libgtk-4-dev)
 *
 * Options: see usage() below, or --help.
 */
#include "../../core/lbe-mini-gpsdo-control-core.h"
#include <gtk/gtk.h>
#include <glib/gstdio.h>
#include <cairo-pdf.h>
#include <ctype.h>
#include <locale.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "w32-names.h"                    /* Linux: the few Windows names the chart code uses */
#include "../draw-cairo.c"                /* draw.h on cairo and Pango, and S(), dk(), TC() */

#define APP_NAME "LBE-Mini GPSDO Control"
#define APP_ID   "com.stratuo.lbe-mini-gpsdo-control"
#ifdef _WIN32
#define CONF_DIR "lbe-mini-gpsdo-control-gtk"   /* not the Windows app's %LOCALAPPDATA% folder */
#else
#define CONF_DIR "lbe-mini-gpsdo-control"
#endif
#if defined(_WIN32) && !defined(LBE_STRICT)
#define WIN_BUILD 1                       /* the Windows test build: no system log, no desktop start */
#else
#define WIN_BUILD 0
#endif

enum { TK_OUT, TK_ERR, TK_ECHO, TK_DIM };
enum { PG_HOME, PG_DASH, PG_SKY, PG_SATS, PG_HIST, PG_STAB, PG_POS, PG_XY, PG_FREQ, PG_NMEA, PG_AUTO, PG_ALERTS, PG_EVENTS,
       PG_NTP, PG_TERM, PG_HELP, PG_ABOUT, PG_SETTINGS, PG_COUNT };
static const struct { const char *name, *key; } pages[PG_COUNT] = {
    { "Home", "home" }, { "Dashboard", "dashboard" }, { "Sky plot", "sky" }, { "Satellites", "satellites" },
    { "History", "history" }, { "Stability", "stability" }, { "Position", "position" }, { "X-Y plot", "xy" },
    { "Frequency", "frequency" }, { "NMEA server", "nmea" }, { "Automation", "automation" },
    { "Alerts", "alerts" }, { "Events", "events" }, { "NTP server", "ntp" },
    { "Terminal", "terminal" }, { "Help", "help" }, { "About", "about" }, { "Settings", "settings" } };

enum { THEME_SYSTEM, THEME_LIGHT, THEME_DARK, THEME_BLUE, THEME_BLACK };
static const char *const theme_keys[] = { "system", "light", "dark", "blue", "black" };
static const char *const theme_names[] = { "System", "Light", "Dark", "Dark blue", "Black", NULL };

/* ------------------------------------------------------------------ */
/* State shared between the worker and the main thread                  */
/* ------------------------------------------------------------------ */

typedef struct {
    int        connected, in_use;     /* in_use: own_holder(): 'S', 'A', 'T', '?' not known; 0 = nobody */
    int        via;                   /* connected through that owner of the device (same letters), 0 = opened here */
    int        their_hist, old;       /* via: it keeps a history and sends it; in_use: 1 = too old to send its data, 2 = it has just gone,
                                         3 = the system service, not open to this user; not in_use: 4 = still looking */
    int        their_ro, their_hide;  /* via: the owner refuses changes; it hides the position (-1 = it has not said yet) */
    devinfo_t  info;
    int        have_cfg, enabled, drive;
    plan_t     plan;
    int        reports, flags, losses;
    gpsstate_t g;
    ready_t    ready;                 /* the core's own_ready(), or that owner's carried on */
} shared_t;

static GMutex   g_cs;
static shared_t g_sh;                 /* written by the worker, under g_cs */
static unsigned g_sh_gen, g_sh_conn, g_sh_cfg;   /* bumped by the worker, under g_cs */
static shared_t g_ui;                 /* the main thread's copy */
static char     g_jobs[32][512];      /* command queue, under g_cs */
static char     g_job_change[32];     /* those that are a change the user has confirmed; */
static int      g_job_waits;          /* and the running one has written and only waits for the lock: under g_cs too */
static int      g_jhead, g_jtail;
static GCond    g_job_cond;
static volatile long g_quiet, g_quit, g_busy, g_reconnect, g_enum_req, g_job_live, g_closing, g_abandon;
static GThread *g_worker, *g_worker_self;
static char     g_serial[64];         /* the chosen device, under g_cs */
static devinfo_t g_devs[16];          /* the devices found by the worker, under g_cs */
static int      g_ndev;
static unsigned g_devs_gen;           /* bumped with each list, under g_cs */
static volatile long g_said_gone;     /* when log or watch has said that the device is gone, 0 = never */
static _Thread_local char g_last_out[512];      /* what this thread printed last, for the core's question */
static volatile long g_raw_on;        /* the UBX bridge is on: keep the receiver's bytes */
static char     g_raw[32768];         /* receiver bytes not yet passed on, under g_cs */
static int      g_raw_len;
static BYTE    *g_hist_in;            /* a history from the service for the main thread, under g_cs; and its length */
static size_t   g_hist_in_len;
static volatile long g_lockoff_min;   /* minutes without lock until the worker switches the output off; 0 = never */
static ntp_server_t g_ntp;            /* fed by the worker, run by the NTP page */
static clock_check_t g_clock;         /* the computer's clock against GPS time: fed by the worker, read by Home and /status */

/* What the chart code expects of the front end (the Windows app's globals of the same names) */
static int g_paused;                  /* a terminal command reads the GPS stream itself */
static int g_stream_job;              /* one runs; beside another owner the live data goes on all the same */
static int g_compact;                 /* a dashboard tile: no key beside the plot */
static int g_inset;                   /* room for an Enlarge button: none here (it is in the toolbar) */
static long g_ho_s = -1;              /* seconds in holdover, -1 = not */
static int g_acquiring;
static holdover_t g_ho;
static startup_t g_su;
static monitor_t g_mon;
static int g_lost_clock;              /* a "disconnected" alert is outstanding */
static uint32_t g_tells_at;           /* log or watch, which print alerts themselves, runs in the terminal since then; 0 = no */

static const char *holder_name(void)
{
    int k = g_ui.via ? g_ui.via : g_ui.in_use;
    return k == 'S' ? "the background service" : k == 'A' ? "another copy of the app" :
           k == 'T' ? "the text screen (tui)" : "another program";
}
static const char *no_device(void)
{
    static char t[64];
    if (!g_ui.in_use) return "No device connected";
    snprintf(t, sizeof t, "In use by %s", holder_name());
    return t;
}

/* The shared chart code, as the Windows app has it. */
#include "../charts-history.c"
#include "../charts-demo.c"
#include "../charts-history-draw.c"
#include "../charts-sky.c"
#include "../charts-bars.c"
#include "../charts-stab.c"

#define REF_HINT "Optional: your known latitude, longitude. Empty compares each fix with the average."
#define MASK_HINT "e.g.  10, 90-180:35   means 10 degrees all round, and 35 from east to south"

/* ------------------------------------------------------------------ */
/* Widgets and settings                                                 */
/* ------------------------------------------------------------------ */

static GtkApplication *g_app;
static GtkWidget *g_win, *g_stack, *g_nav[2], *g_nav_row[PG_COUNT], *g_nav_box, *g_title, *g_status[3];
static GtkWidget *g_area[PG_COUNT];                     /* the chart of a page, or NULL */
static GtkWidget *g_conn, *g_gps, *g_pll, *g_loss, *g_info, *g_curplan[2], *g_preview, *g_freq, *g_device;
static GtkStringList *g_device_list;
static GtkWidget *g_output, *g_drive, *g_blink, *g_write, *g_calc, *g_factory, *g_save, *g_load, *g_antenna;
static GtkWidget *g_range_dd[8], *g_bynet, *g_mask_entry, *g_mask_note, *g_trails, *g_heat, *g_estimate;
static int g_nrange;
static GtkWidget *g_ref_entry, *g_ref_note, *g_style, *g_pick, *g_xsel, *g_ysel, *g_record, *g_rec_label;
static GtkStringList *g_pick_list;
static int g_pick_key[100][2];                          /* sys, id of each row of the satellite list */
static GtkWidget *g_term_box, *g_term_slot[2], *g_term_view, *g_input, *g_stop_btn;
static GtkWidget *g_theme_dd, *g_sound, *g_ntp_delay, *g_conf_note, *g_keep_btn, *g_ntp_menu_btn;
static GtkTextBuffer *g_term_buf;
static GtkCssProvider *g_css;
static int g_page = -1, g_theme = THEME_SYSTEM, g_theme_run = -1, g_updating;   /* g_updating: set by code, not by the user */
static volatile long g_end;           /* SIGTERM, SIGHUP or SIGINT (Windows: Ctrl+C, Ctrl+Break): the desktop session ends */
static int g_closed;                  /* the window is going: idle callbacks and the timer leave the widgets alone */
static int g_asking;                  /* the core's question is open */
static guint g_tick_id;
static GtkWidget *g_term_hint, *g_term_sc;
static int g_touch;                   /* the touch layout is on (gtk-touch.c) */
static int g_osk;                     /* there is an on-screen keyboard */
#define TOUCH_ZOOM 1.2                /* its charts are drawn so much bigger */
static PangoFontDescription *g_fonts[GFX_FONTS];
static char g_conf_path[1024];
static GKeyFile *g_conf;
static int g_ntp_menu;                /* the experimental NTP page is in the menu */
static const char *g_layout_path;     /* GPSDO_GTK_LAYOUT: where the tests read the controls' places */

static int g_conf_bad;                /* the last save of the settings failed */

static void conf_failed(const char *why);
static void conf_save(void)
{
    char *dir = g_path_get_dirname(g_conf_path);
    g_mkdir_with_parents(dir, 0700);
    g_free(dir);
    GError *e = NULL;
    g_conf_bad = !g_key_file_save_to_file(g_conf, g_conf_path, &e);
    if (g_conf_bad) {
        fprintf(stderr, "Cannot save the settings to %s: %s\n", g_conf_path, e ? e->message : "?");
        conf_failed(e ? e->message : "?");
        g_clear_error(&e);
    } else conf_failed(NULL);
}
static int conf_int(const char *k, int def)
{
    GError *e = NULL;
    int v = g_key_file_get_integer(g_conf, "settings", k, &e);
    if (e) { g_error_free(e); return def; }
    return v;
}
static void conf_text(const char *k, char *t, size_t n)
{
    char *v = g_key_file_get_string(g_conf, "settings", k, NULL);
    snprintf(t, n, "%s", v ? v : "");
    g_free(v);
}
static int ntp_saved_delay(void);
static void conf_set_int(const char *k, int v)
{
    g_key_file_set_integer(g_conf, "settings", k, v);
    conf_save();
    if (!strcmp(k, "ntp-delay")) ntp_saved_delay();   /* refreshes the command thread's copy */
}
static void conf_set_str(const char *k, const char *v) { g_key_file_set_string(g_conf, "settings", k, v); conf_save(); }
static int theme_find(const char *s) { for (int i = 0; i < 5; i++) if (!g_ascii_strcasecmp(s, theme_keys[i])) return i; return -1; }
static int axis_find(const char *s) { for (int i = 0; i < XY_COUNT; i++) if (!g_ascii_strcasecmp(s, xy_values[i].key)) return i; return -1; }

/* The key file belongs to the main thread (GKeyFile is not thread-safe): the command thread reads the saved NTP
   correction from g_ntp_delay_ms, which the main thread refreshes each time it reads or saves "ntp-delay". */
static volatile long g_ntp_delay_ms;
static int ntp_saved_delay(void)
{
    int ms = conf_int("ntp-delay", 0);
    ms = ms < -NTP_DELAY_MAX ? -NTP_DELAY_MAX : ms > NTP_DELAY_MAX ? NTP_DELAY_MAX : ms;
    plat_atomic_xchg(&g_ntp_delay_ms, ms);
    plat_atomic_xchg(&g_clock.t.delay_ms, ms);           /* the computer clock on Home is corrected with it too */
    return ms;
}

static int ok_theme(const char *v) { return theme_find(v) >= 0; }
static int ok_range(const char *v) { return range_find(v) >= 0; }
static int ok_mask(const char *v)  { return !*v || mask_parse(v); }
static int ok_ref(const char *v)   { return ref_parse(v); }
static int ok_axis(const char *v)  { return axis_find(v) >= 0; }
static int ok_line(const char *v)  { return strlen(v) <= 511; }
static int ok_favs(const char *v)  { fav_t f[FAV_MAX]; return !*v || favs_parse(v, f) > 0; }
static int ok_hhmm(const char *v)  { int h, m; char c; return sscanf(v, "%d:%d%c", &h, &m, &c) == 2 && h >= 0 && h <= 23 && m >= 0 && m <= 59; }

/* What --set NAME=VALUE accepts: the key file's own names. */
enum { CK_BOOL, CK_INT, CK_TEXT };
static const struct { const char *name; int kind, lo, hi; int (*ok)(const char *); } conf_keys[] = {
    { "theme", CK_TEXT, 0, 0, ok_theme }, { "range", CK_TEXT, 0, 0, ok_range }, { "mask", CK_TEXT, 0, 0, ok_mask },
    { "reference", CK_TEXT, 0, 0, ok_ref }, { "x-axis", CK_TEXT, 0, 0, ok_axis }, { "y-axis", CK_TEXT, 0, 0, ok_axis },
    { "ntp-delay", CK_INT, -NTP_DELAY_MAX, NTP_DELAY_MAX, NULL }, { "alert-sound", CK_BOOL, 0, 1, NULL },
    { "sky-heat", CK_BOOL, 0, 1, NULL }, { "sky-estimate", CK_BOOL, 0, 1, NULL }, { "sky-trails", CK_BOOL, 0, 1, NULL },
    { "by-network", CK_BOOL, 0, 1, NULL }, { "position-heat", CK_BOOL, 0, 1, NULL }, { "keep-history", CK_BOOL, 0, 1, NULL },
    { "ntp-menu", CK_BOOL, 0, 1, NULL }, { "touch", CK_INT, 0, 2, NULL }, { "full-screen", CK_BOOL, 0, 1, NULL }, { "favourites", CK_TEXT, 0, 0, ok_favs },
    { "nmea-on", CK_BOOL, 0, 1, NULL }, { "nmea-lan", CK_BOOL, 0, 1, NULL }, { "nmea-port", CK_INT, 1, 65535, NULL },
    { "nmea-sentences", CK_INT, 0, 127, NULL }, { "nmea-talker", CK_INT, 0, 2, NULL }, { "nmea-position", CK_INT, 0, 2, NULL },
    { "ntp-on", CK_BOOL, 0, 1, NULL }, { "ntp-lan", CK_BOOL, 0, 1, NULL }, { "ntp-port", CK_INT, 1, 65535, NULL },
    { "http-on", CK_BOOL, 0, 1, NULL }, { "http-lan", CK_BOOL, 0, 1, NULL }, { "http-port", CK_INT, 1, 65535, NULL },
    { "ubx-on", CK_BOOL, 0, 1, NULL }, { "ubx-lan", CK_BOOL, 0, 1, NULL }, { "ubx-port", CK_INT, 1, 65535, NULL },
    { "act-format", CK_INT, HOOK_AUTO, HOOK_NTFY, NULL }, { "alert-hold", CK_INT, 0, ALERT_HOLD_MAX, NULL },
    { "alert-sats", CK_INT, 0, ALERT_SATS_MAX, NULL }, { "alert-signal", CK_INT, 0, ALERT_CNO_MAX, NULL },
    { "alert-holdover", CK_INT, 0, ALERT_HOLDOVER_MAX, NULL }, { "heartbeat", CK_INT, 0, HEARTBEAT_MAX, NULL },
    { "report", CK_INT, PERIOD_OFF, PERIOD_MONTH, NULL }, { "report-send", CK_BOOL, 0, 1, NULL },
    { "lock-off", CK_BOOL, 0, 1, NULL }, { "lock-off-min", CK_INT, LOCKOFF_MIN, LOCKOFF_MAX, NULL },
    { "read-only", CK_BOOL, 0, 1, NULL }, { "hide-position", CK_BOOL, 0, 1, NULL }, { "ready-after", CK_INT, 1, 1440, NULL },
    { "act-system-log", CK_BOOL, 0, 1, NULL }, { "act-command", CK_TEXT, 0, 0, ok_line }, { "act-webhook", CK_TEXT, 0, 0, ok_line },
    { "auto-conn-on", CK_BOOL, 0, 1, NULL }, { "auto-serial", CK_TEXT, 0, 0, ok_line }, { "auto-conn-profile", CK_TEXT, 0, 0, ok_line },
    { "auto-time-on", CK_BOOL, 0, 1, NULL }, { "auto-time", CK_TEXT, 0, 0, ok_hhmm }, { "auto-time-profile", CK_TEXT, 0, 0, ok_line } };

/* --set NAME=VALUE. 0 = saved. */
static int conf_set_option(const char *nv)
{
    char name[64];
    const char *eq = strchr(nv, '=');
    if (!eq || eq == nv || eq - nv >= (long)sizeof name) return 1;
    snprintf(name, sizeof name, "%.*s", (int)(eq - nv), nv);
    const char *v = eq + 1;
    for (unsigned i = 0; i < sizeof conf_keys / sizeof conf_keys[0]; i++) {
        if (strcmp(name, conf_keys[i].name)) continue;
        if (conf_keys[i].kind == CK_TEXT) {
            if (conf_keys[i].ok && !conf_keys[i].ok(v)) return 1;
            conf_set_str(name, v);
            return 0;
        }
        char *end;
        long n = strtol(v, &end, 10);
        if (!*v || *end || n < conf_keys[i].lo || n > conf_keys[i].hi) return 1;
        conf_set_int(name, (int)n);
        return 0;
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* Theme                                                                */
/* ------------------------------------------------------------------ */

static void hex(char *t, gfx_color_t c) { snprintf(t, 8, "#%02x%02x%02x", GFX_R(c), GFX_G(c), GFX_B(c)); }

/* GTK 4.20 and later: gtk-interface-color-scheme; older GTK (Debian 13 has 4.18): prefer-dark only. The
   system's own choice is read once, before the app sets its own. */
static int has_scheme(void)
{
    GtkSettings *s = gtk_settings_get_default();
    return s && g_object_class_find_property(G_OBJECT_GET_CLASS(s), "gtk-interface-color-scheme") != NULL;
}

static int system_dark(void)
{
    static int dark = -1;
    if (dark < 0) {
        int v = 0;
        if (has_scheme()) g_object_get(gtk_settings_get_default(), "gtk-interface-color-scheme", &v, NULL);
        dark = v == 2;                    /* GTK_INTERFACE_COLOR_SCHEME_DARK */
    }
    return dark;
}

static void charts_refresh(void);
static void alerts_theme(void);

static void theme_apply(void)
{
    int t = g_theme_run >= 0 ? g_theme_run : g_theme;
    system_dark();                        /* before the app's own choice is set */
    g_dark = t == THEME_DARK || t == THEME_BLUE || t == THEME_BLACK || (t == THEME_SYSTEM && system_dark());
    g_blue = t == THEME_BLUE;
    g_black = t == THEME_BLACK;
    if (has_scheme()) g_object_set(gtk_settings_get_default(), "gtk-interface-color-scheme", g_dark ? 2 : 3, NULL);
    else g_object_set(gtk_settings_get_default(), "gtk-application-prefer-dark-theme", g_dark, NULL);
    char page[8], text[8], nav[8], sel[8], hot[8], navt[8], border[8], edit[8], term[8], dim[8], accent[8], rule[8];
    hex(page, page_colour());
    hex(text, TC(GFX_RGB(25, 25, 25), GFX_RGB(232, 232, 232)));
    hex(nav, TC(GFX_RGB(228, 228, 228), GFX_RGB(16, 16, 16)));
    hex(sel, g_black ? GFX_RGB(44, 44, 46) : TC(GFX_RGB(255, 255, 255), GFX_RGB(46, 46, 46)));
    hex(hot, g_black ? GFX_RGB(28, 28, 30) : TC(GFX_RGB(215, 215, 215), GFX_RGB(34, 34, 34)));
    hex(navt, TC(GFX_RGB(25, 25, 25), GFX_RGB(236, 236, 236)));
    hex(border, g_dark ? D_BORDER : GFX_RGB(200, 200, 200));
    hex(edit, g_dark ? D_EDIT : GFX_RGB(255, 255, 255));
    hex(term, dk(GFX_RGB(12, 12, 12)));
    hex(dim, TC(GFX_RGB(96, 96, 96), GFX_RGB(160, 160, 160)));
    hex(accent, C_ACCENT);
    hex(rule, TC(GFX_RGB(218, 218, 218), GFX_RGB(72, 72, 72)));
    char state[5][8];
    for (int i = 0; i < 5; i++) hex(state[i], gfx_state[i]);
    char css[8000];                       /* sizes in pt: px would not follow the text size of the desktop */
    snprintf(css, sizeof css,
        "window.main, .page { background-color: %s; color: %s; }\n"
        ".page label { color: %s; }\n"
        ".nav { background-color: %s; }\n"
        ".nav row { color: %s; padding: 6px 14px; margin: 1px 6px; border-radius: 6px; background: none; }\n"
        ".nav row label { color: %s; }\n"
        ".nav row:hover { background-color: %s; }\n"
        ".nav row:selected { background-color: %s; font-weight: 600; box-shadow: inset 3px 0 %s; }\n"
        ".tnav button { background: none; border: 1px solid %s; box-shadow: none; } .tnav button label { color: %s; } .tnav button:active { background-color: %s; }\n"
        ".tnav button.on { background-color: %s; font-weight: 600; box-shadow: inset 4px 0 %s; }\n"
        ".title { font-size: 15pt; font-weight: 600; }\n"
        ".dim, .page label.dim { color: %s; }\n"
        ".small { font-size: 8.25pt; }\n"
        ".head, .page label.head { font-weight: 600; }\n"
        ".warn, .page label.warn { font-weight: 600; color: %s; }\n"
        ".big, .page label.big { font-size: 19.5pt; font-weight: 600; }\n"
        ".sub, .page label.sub { font-size: 12.75pt; }\n"
        ".rule { background-color: %s; min-height: 1px; }\n"
        ".pill { color: #ffffff; border-radius: 6px; font-weight: 600; padding: 3px 6px; min-width: 118px; }\n"
        ".page label.pill { color: #ffffff; }\n"
        ".pill0 { background-color: %s; } .pill1 { background-color: %s; } .pill2 { background-color: %s; }\n"
        ".pill3 { background-color: %s; } .pill4 { background-color: %s; }\n"
        ".mono { font-family: Consolas, \"DejaVu Sans Mono\", \"Noto Sans Mono\", monospace; }\n"
        "textview.term, textview.term text { background-color: %s; color: #cccccc; }\n"
        ".statusbar { border-top: 1px solid %s; padding: 3px 10px; background-color: %s; }\n"
        ".statusbar label { color: %s; }\n"
        "frame > border { border: 1px solid %s; border-radius: 6px; }\n"
        "list.clients { border: 1px solid %s; }\n",
        page, text, text, nav, navt, navt, hot, sel, accent, border, navt, hot, sel, accent, dim, g_dark ? "#f0a032" : "#b05000", rule, state[0], state[1], state[2], state[3], state[4],
        term, border, nav, navt, border, border);
    if (g_dark) {
        size_t n = strlen(css);
        snprintf(css + n, sizeof css - n,
            ".page entry, .page spinbutton, .page dropdown > button, .page button, .page checkbutton check {"
            " background-color: %s; background-image: none; color: %s; border: 1px solid %s; box-shadow: none; }\n"
            ".page button:hover, .page dropdown > button:hover { background-color: %s; }\n"
            ".page checkbutton check:checked { background-color: %s; }\n"
            "popover contents { background-color: %s; color: %s; }\n"
            "list.clients, list.clients row { background-color: %s; color: %s; }\n"
            "window.chart { background-color: %s; }\n"
            ".page link { color: #5aa5f5; }\n",                  /* GTK's own blue is too dark on Dark blue */
            edit, text, border, border, accent, edit, text, edit, text, page);
    }
    /* greyed out, as the Windows app's disabled controls: the rules above would otherwise colour them as active ones */
    char off[8], hint[8], pick[8];
    hex(off, g_dark ? D_OFF : GFX_RGB(132, 132, 132));
    hex(hint, TC(GFX_RGB(115, 115, 115), D_HINT));          /* light: as GTK itself has it on white */
    hex(pick, g_dark ? GFX_RGB(0, 108, 222) : C_ACCENT);        /* the accent, a little darker behind white words */
    size_t n = strlen(css);
    snprintf(css + n, sizeof css - n,
        ".page label:disabled, .page label.dim:disabled, .page label.head:disabled, .page label.warn:disabled,"
        " .page entry:disabled, .page spinbutton:disabled, .page dropdown > button:disabled, .page button:disabled { color: %s; }\n"
        ".page entry > text > placeholder { color: %s; opacity: 1; }\n"
        ".page entry:disabled > text > placeholder { color: %s; }\n"
        ".page checkbutton check:disabled { opacity: 0.45; }\n"
        ".page button.toggle:checked, .page list.clients row:selected { background-color: %s; background-image: none; color: #ffffff; }\n"
        ".page button.toggle:checked label, .page list.clients row:selected label, .page list.clients row:selected label.dim { color: #ffffff; }\n",
        off, hint, off, pick);
    gtk_css_provider_load_from_string(g_css, css);
    alerts_theme();
    charts_refresh();
}

/* ------------------------------------------------------------------ */
/* Terminal output (any thread)                                         */
/* ------------------------------------------------------------------ */

typedef struct { int kind; char s[]; } post_t;
static void term_text(int kind, const char *s);

static gboolean term_idle(gpointer p)
{
    post_t *m = p;
    if (!g_closed) term_text(m->kind, m->s);
    g_free(m);
    return G_SOURCE_REMOVE;
}

static void term_post(int kind, const char *s)
{
    if ((g_quiet && g_thread_self() == g_worker_self) || !*s) return;   /* quiet: the worker only */
    size_t n = strlen(s) + 1;
    post_t *m = g_malloc(sizeof *m + n);
    m->kind = kind;
    memcpy(m->s, s, n);
    g_idle_add(term_idle, m);
}

static void job_text(const char *s);
static void job_waits(const char *s);
static int term_vpost(int kind, const char *fmt, va_list ap)
{
    char buf[4096];
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    if (g_thread_self() == g_worker_self) {               /* the worker's own lines never become the question */
        if (!g_quiet) term_post(kind, buf);
        return n;
    }
    size_t k = strlen(buf) < sizeof g_last_out ? strlen(buf) : sizeof g_last_out - 1;
    memcpy(g_last_out, buf, k);
    g_last_out[k] = 0;
    if (strstr(buf, "device disconnected")) plat_atomic_xchg(&g_said_gone, (long)(plat_tick_ms() | 1));
    term_post(kind, buf);
    job_text(buf);
    return n;
}
static int term_out(const char *fmt, va_list ap) { return term_vpost(TK_OUT, fmt, ap); }
static int term_err(const char *fmt, va_list ap) { return term_vpost(TK_ERR, fmt, ap); }
static void term_flush(void) { }

/* The core's question, as a Yes/No dialog on the main thread; the command's thread waits for it. */
typedef struct { GMutex m; GCond c; int done, yes; char q[512]; } ask_t;

static void ask_done(GObject *src, GAsyncResult *res, gpointer p)
{
    ask_t *a = p;
    int b = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(src), res, NULL);
    g_asking = 0;
    g_mutex_lock(&a->m);
    a->yes = b == 1;
    a->done = 1;
    g_cond_signal(&a->c);
    g_mutex_unlock(&a->m);
}

static gboolean ask_show(gpointer p)
{
    ask_t *a = p;
    if (g_closed) {                       /* no window to ask in: the answer is no */
        g_mutex_lock(&a->m);
        a->done = 1;
        g_cond_signal(&a->c);
        g_mutex_unlock(&a->m);
        return G_SOURCE_REMOVE;
    }
    GtkAlertDialog *d = gtk_alert_dialog_new("%s", a->q);
    static const char *const buttons[] = { "No", "Yes", NULL };
    gtk_alert_dialog_set_buttons(d, buttons);
    gtk_alert_dialog_set_cancel_button(d, 0);
    gtk_alert_dialog_set_default_button(d, 0);
    g_asking = 1;
    gtk_alert_dialog_choose(d, GTK_WINDOW(g_win), NULL, ask_done, a);
    g_object_unref(d);
    return G_SOURCE_REMOVE;
}

static char *term_read_line(char *buf, int n)
{
    /* On the heap: when the window closes first, ask_show or ask_done can still run after this thread has gone,
       so an unanswered question stays allocated (once, at close) instead of being freed under them. */
    ask_t *a = g_new0(ask_t, 1);
    int yes = 0;
    snprintf(a->q, sizeof a->q, "%s", g_last_out);
    char *e = a->q + strlen(a->q);
    while (e > a->q && (e[-1] == ' ' || e[-1] == '\n')) *--e = 0;
    if (e - a->q >= 5 && !strcmp(e - 5, "[y/N]")) e[-5] = 0;   /* the console's prompt: the buttons ask instead */
    for (e = a->q + strlen(a->q); e > a->q && e[-1] == ' '; ) *--e = 0;
    if (!g_quit) {
        g_mutex_init(&a->m);
        g_cond_init(&a->c);
        g_idle_add(ask_show, a);
        g_mutex_lock(&a->m);
        while (!a->done && !g_quit) {
            gint64 until = g_get_monotonic_time() + 200 * G_TIME_SPAN_MILLISECOND;
            g_cond_wait_until(&a->c, &a->m, until);
        }
        int done = a->done;
        yes = done && a->yes;            /* closing: the answer is no (the dialog goes with the window) */
        g_mutex_unlock(&a->m);
        if (done) { g_mutex_clear(&a->m); g_cond_clear(&a->c); g_free(a); }
    } else g_free(a);
    snprintf(buf, n, "%s\n", yes ? "y" : "n");
    term_post(TK_OUT, buf);
    return buf;
}

/* ------------------------------------------------------------------ */
/* Commands (worker and command threads)                                */
/* ------------------------------------------------------------------ */

static void fmt_hz(char *b, size_t n, double hz)
{
    if (hz >= 1e6)      snprintf(b, n, "%.6f MHz", hz / 1e6);
    else if (hz >= 1e3) snprintf(b, n, "%.6f kHz", hz / 1e3);
    else                snprintf(b, n, "%.3f Hz", hz);
}

static void fmt_plan(char *b, size_t n, const char *head, const plan_t *p)
{
    char f[80];
    freq_t v = plan_freq(p);
    if (v.den == 1) fmt_hz(f, sizeof f, plan_fout(p));
    else { freq_to_text(v, f, sizeof f - 3); strcat(f, " Hz"); }         /* a fraction: all its digits */
    snprintf(b, n, "%s\n  Output     %s\n  GPS ref    %u Hz\n  N2         %u x %u    VCO %.4f GHz\n  N1         %u x %u    BWSEL %u",
             head, f, p->gps_hz, p->n2_hs, p->n2_ls, plan_fosc(p) / 1e9, p->n1_hs, p->nc1_ls, p->bw);
}

enum { UI_PREVIEW, UI_FREQ, UI_BUSY, UI_IDLE, UI_BLINK_ON, UI_BLINK_OFF, UI_HOOK, UI_HOOK_TEST, UI_LOCKOFF, UI_NOT_DONE, UI_JOB_BEGIN, UI_JOB_TEXT, UI_JOB_END };
typedef struct { int what; char s[]; } ui_t;
static void ui_message(int what, const char *s);

static gboolean ui_idle(gpointer p)
{
    ui_t *m = p;
    if (!g_closed) ui_message(m->what, m->s);
    g_free(m);
    return G_SOURCE_REMOVE;
}
static void ui_post(int what, const char *s)
{
    if (!s) s = "";
    size_t n = strlen(s) + 1;
    ui_t *m = g_malloc(sizeof *m + n);
    m->what = what;
    memcpy(m->s, s, n);
    g_idle_add(ui_idle, m);
}

#include "gtk-plans.c"                    /* preview, plans, own frequencies, the result line of a command */

/* A line may start with the program's name, or one of its earlier names. */
static const char *skip_program_name(const char *p)
{
    static const char *const names[] = { "lbe-mini-gpsdo-control-cli", "gpsdo-config-cli", "minigps" };
    while (*p == ' ') p++;
    for (int i = 0; i < 3; i++) {
        size_t n = strlen(names[i]);
        if (!g_ascii_strncasecmp(p, names[i], n) && (p[n] == ' ' || !p[n])) {
            for (p += n; *p == ' '; ) p++;
            break;
        }
    }
    return p;
}

/* Does this line run a command that reads the GPS data itself? only: this one of them, or NULL. */
static int stream_command(const char *line, const char *only)
{
    char w[64];
    int n;
    line = skip_program_name(line);
    while (sscanf(line, " %63s%n", w, &n) == 1) {
        line += n;
        if (!strcmp(w, "--sim") || !strcmp(w, "--direct") || !strcmp(w, "--read-only") || !strcmp(w, "--hide-position")) continue;
        if (!strcmp(w, "-s")) { if (sscanf(line, " %63s%n", w, &n) == 1) line += n; continue; }
        if (only) return !strcmp(w, only);
        return !strcmp(w, "status") || !strcmp(w, "log") || !strcmp(w, "watch") || !strcmp(w, "antenna") || !strcmp(w, "sky") ||
               !strcmp(w, "nmea") || !strcmp(w, "ntp") || !strcmp(w, "http") || !strcmp(w, "ubx") || !strcmp(w, "diag");
    }
    return 0;
}

static int reads_stream(const char *line) { return stream_command(line, NULL); }

/* One terminal line through the CLI, as the Windows app's run_job(). ses: beside the open device, or NULL. */
static void run_job(session_t *ses, const char *line)
{
    char buf[512], *argv[40], delay[16], note[120] = "", t[600];
    int argc = 0;
    const char *cmd = skip_program_name(line);
    if (!*cmd || !g_ascii_strcasecmp(cmd, "help")) cmd = "--help";
    snprintf(buf, sizeof buf, "%s", cmd);
    argv[argc++] = "lbe-mini-gpsdo-control-cli";
    int first = argc;
    for (char *p = buf; *p && argc < 39; ) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        char *start;
        if (*p == '"') { start = ++p; while (*p && *p != '"') p++; }
        else           { start = p;   while (*p && *p != ' ' && *p != '\t') p++; }
        if (*p) *p++ = 0;
        argv[argc++] = start;
    }
    argv[argc] = NULL;
    int c = first;
    for (;;) {
        if (c < argc && (!strcmp(argv[c], "--sim") || !strcmp(argv[c], "--direct") || !strcmp(argv[c], "--read-only") ||
                         !strcmp(argv[c], "--hide-position"))) c++;
        else if (c + 1 < argc && !strcmp(argv[c], "-s")) c += 2;
        else break;
    }
    if (c < argc && (!strcmp(argv[c], "plan") || !strcmp(argv[c], "set")))
        for (int j = c + 1, nth = 1; j < argc; j++) {
            if (!strcmp(argv[j], "-s") && j + 1 < argc) { j++; continue; }
            if (argv[j][0] == '-') { if (!strcmp(argv[j], "--plan")) j++; continue; }
            for (int k = c + 1; k + 1 < argc; k++) if (!strcmp(argv[k], "--plan")) nth = atoi(argv[k + 1]);
            char pv[512];
            preview_text(argv[j], nth, pv, sizeof pv);
            ui_post(UI_PREVIEW, pv);
            ui_post(UI_FREQ, argv[j]);
            break;
        }
    if (c < argc && !strcmp(argv[c], "ntp") && argc < 38) {
        int given = 0;
        for (int j = c + 1; j < argc; j++) if (!strcmp(argv[j], "--delay")) given = 1;
        int ms = (int)g_ntp_delay_ms;     /* this is the command thread: not the key file */
        if (!given && ms) {
            snprintf(delay, sizeof delay, "%d", ms);
            argv[argc++] = "--delay"; argv[argc++] = delay; argv[argc] = NULL;
            snprintf(note, sizeof note, "(using the saved NTP correction of %d ms; add --delay MS to change it)\n", ms);
        }
    }
    snprintf(t, sizeof t, "lbe-mini-gpsdo-control-cli> %s\n", line);
    term_post(TK_ECHO, t);
    if (note[0]) term_post(TK_DIM, note);
    int sim_was = g_sim;                 /* g_stop was cleared by take_job(): a stop given since then holds */
    plat_atomic_xchg(&g_busy, 1);
    ui_post(UI_BUSY, line);
    job_begin(c < argc ? argv[c] : "");
    int rc = ses ? own_job_run(ses, argc, argv) : cli_main(argc, argv);
    job_end(rc);
    g_sim = sim_was;
    plat_atomic_xchg(&g_busy, 0);
    ui_post(UI_IDLE, NULL);
    if (rc && first + 1 < argc && !strcmp(argv[first], "blink"))
        ui_post(onoff(argv[first + 1]) == 0 ? UI_BLINK_ON : UI_BLINK_OFF, NULL);
    if (rc) { snprintf(t, sizeof t, "[exit code %d]\n", rc); term_post(TK_DIM, t); }
}

static struct { session_t *ses; char line[512]; int reads; volatile long done; } g_job;     /* reads: reads_stream() */
static char g_job_line[512];          /* the running command, for the close message (main thread) */

static gpointer job_thread(gpointer arg)
{
    (void)arg;
    run_job(g_job.ses, g_job.line);
    const char *hold = getenv("GPSDO_GTK_TEST_HOLD");    /* tests only: a command that is slow to end, in ms */
    if (hold && *hold) g_usleep((gulong)atol(hold) * 1000);
    plat_atomic_xchg(&g_job.done, 1);
    return NULL;
}

/* The next command, for the worker. Under g_cs together with close_request(): a close either finds the command
   live (it sets g_stop and waits for it) or comes first, and then the command never starts. The stop flag is
   cleared here rather than when the command starts, so a stop given in between is not lost.
   here: the device is open, or its owner is there. Without it a confirmed change ends here (-1): the command would open the
   device itself, behind the back of a service that is only restarting. */
static int take_job(char *out, int here)
{
    int got = 0;
    g_mutex_lock(&g_cs);
    if (!g_closing && g_jhead != g_jtail) {
        memcpy(out, g_jobs[g_jtail], sizeof g_jobs[0]);
        got = g_job_change[g_jtail] && !here ? -1 : 1;
        g_jtail = (g_jtail + 1) % 32;
        if (got > 0) {
            g_job_waits = 0;
            plat_atomic_xchg(&g_stop, 0);
            plat_atomic_xchg(&g_job_live, 1);
        }
    }
    g_mutex_unlock(&g_cs);
    return got;
}

/* change: confirmed by the user. It ends the wait of the change before for the PLL, up to 30 s: that has been written and
   checked, and an output that is to go off must not stay on for so long. */
static void enqueue_as(const char *cmd, int change)
{
    if (g_closing) return;                /* closing: nothing new starts */
    if (strlen(cmd) >= sizeof g_jobs[0]) {     /* cut short it would be another command */
        term_post(TK_ERR, "The command is too long (at most 511 bytes), probably because of the file's path. Nothing was run.\n");
        return;
    }
    g_mutex_lock(&g_cs);
    int next = (g_jhead + 1) % 32, full = next == g_jtail;
    if (!full) {
        snprintf(g_jobs[g_jhead], sizeof g_jobs[0], "%s", cmd);
        g_job_change[g_jhead] = (char)change;
        g_jhead = next;
        if (change && g_job_waits) plat_atomic_xchg(&g_stop, 1);
    }
    g_cond_signal(&g_job_cond);
    g_mutex_unlock(&g_cs);
    if (full) term_post(TK_ERR, "Too many commands are waiting. The last one was not taken.\n");
}

static void enqueue(const char *cmd) { enqueue_as(cmd, 0); }

/* From the command's thread, with what it prints: does it wait for the lock now? With a change behind it, not at all. */
static void job_waits(const char *s)
{
    if (!strstr(s, "Waiting for the PLL")) return;
    g_mutex_lock(&g_cs);
    g_job_waits = 1;
    for (int i = g_jtail; i != g_jhead; i = (i + 1) % 32) if (g_job_change[i]) plat_atomic_xchg(&g_stop, 1);
    g_mutex_unlock(&g_cs);
}

static void wait_job_event(int ms)
{
    g_mutex_lock(&g_cs);
    if (g_jhead == g_jtail && !g_quit && !g_enum_req && !g_reconnect)
        g_cond_wait_until(&g_job_cond, &g_cs, g_get_monotonic_time() + ms * G_TIME_SPAN_MILLISECOND);
    g_mutex_unlock(&g_cs);
}

/* on: 1 = opened here, or the letter of the owner whose data comes through the channel; their_hist: it sends a
   history. All in one step: the main thread must never take another program's device for its own. */
static void set_link(int on, int their_hist, int in_use, int old, const devinfo_t *info)
{
    int via = on > 1 ? on : 0;
    on = on != 0;
    g_mutex_lock(&g_cs);
    if (g_sh.connected != on || g_sh.in_use != in_use || g_sh.old != old || g_sh.via != via) g_sh_conn++;
    g_sh.connected = on;
    g_sh.in_use = in_use;
    g_sh.old = old;
    g_sh.via = via;
    g_sh.their_hist = their_hist;
    memset(&g_sh.ready, 0, sizeof g_sh.ready);
    if (on) { g_sh.info = *info; g_sh.have_cfg = 0; g_sh.reports = 0; memset(&g_sh.g, 0, sizeof g_sh.g); }
    g_sh_gen++;
    g_mutex_unlock(&g_cs);
}

/* The device list, asked for by Refresh (and at the start): on the worker, which owns the device. */
static void list_devices(void)
{
    devinfo_t d[16];
    int n = enum_devices(d, 16);
    g_mutex_lock(&g_cs);
    memcpy(g_devs, d, sizeof d);
    g_ndev = n < 0 ? 0 : n;
    g_devs_gen++;
    g_sh_gen++;
    g_mutex_unlock(&g_cs);
}

static void set_connected(int on, int in_use, int old, const devinfo_t *info) { set_link(on, 0, in_use, old, info); }

/* systemctl restart, or the unit's first RestartSec=5 after a failure. After more failures in a row the unit waits
   longer: then the app takes the device. Unplugged: until RestartMaxDelaySec=1min after the device is back. */
#define SERVICE_BACK_MS 8000
#define SERVICE_REPLUG_MS 70000

/* What the worker makes of the reports: its own device's, or those of the owner it is subscribed to. */
typedef struct { ubx_t u; gpsstate_t g; int flags, losses, reports; uint32_t posted; ready_t ready; } rx_t;     /* ready: that owner's */

/* One report. mono: when the owner got it, 0 = just now, here. */
static void take_report(rx_t *x, const BYTE *b, int len, long long mono)
{
    x->reports++;
    x->losses = b[1];
    x->flags = b[2];
    if (mono) ready_update(&x->ready, x->flags, 1, plat_tick64_ms(), g_ready_limit_s);
    if (!(x->flags & 0x80)) return;
    for (int i = 3; i < len; i++) {
        long long was = x->g.pvt_mono;
        ubx_feed(&x->u, b[i], &x->g);
        if (mono && x->g.pvt_mono != was) x->g.pvt_mono = mono;      /* the NTP server counts from the arrival */
        ntp_feed(&g_ntp, &x->g);
        if (x->g.pvt_mono != was) clock_check_feed(&g_clock, &x->g);
    }
    if (len <= 3 || !g_raw_on || (!mono && g_job_live && g_job.reads)) return;      /* the bridge pauses while a command reads the stream */
    g_mutex_lock(&g_cs);
    if (g_raw_len + len - 3 <= (int)sizeof g_raw) {   /* else nobody is reading: drop it */
        memcpy(g_raw + g_raw_len, b + 3, len - 3);
        g_raw_len += len - 3;
    }
    g_mutex_unlock(&g_cs);
}

/* Hands the state to the main thread, four times a second. */
static void post_state(rx_t *x)
{
    if (plat_tick_ms() - x->posted < 250) return;
    x->posted = plat_tick_ms();
    ready_t own;
    own_ready(&own);
    g_mutex_lock(&g_cs);
    g_sh.ready = g_sh.via ? x->ready : own;
    g_sh.reports = x->reports; g_sh.flags = x->flags; g_sh.losses = x->losses; g_sh.g = x->g;
    g_sh_gen++;
    g_mutex_unlock(&g_cs);
}

static void post_config(const plan_t *p, int en, int drv)
{
    g_mutex_lock(&g_cs);
    g_sh.have_cfg = 1; g_sh.plan = *p; g_sh.enabled = en; g_sh.drive = drv;
    g_sh_cfg++; g_sh_gen++;
    g_mutex_unlock(&g_cs);
}

/* What the owner sent, for up to 50 ms. 0 = it goes on, else SUB_END or SUB_OLD. */
static int take_feed(sub_t *sub, rx_t *x, int *live)
{
    sub_event_t e;
    int r = 0;
    for (int n = 0; n < 500 && (r = sub_next(sub, &e, n ? 0 : 50)) == 1; n++)
        switch (e.type) {
        case SUB_INFO:
            memset(x, 0, sizeof *x);
            if (!g_utf8_validate(e.info.product, -1, NULL)) snprintf(e.info.product, sizeof e.info.product, "LBE-Mini");
            if (!g_utf8_validate(e.info.serial, -1, NULL)) snprintf(e.info.serial, sizeof e.info.serial, "?");
            g_mutex_lock(&g_cs);
            g_sh.their_ro = e.read_only;
            g_sh.their_hide = -1;                         /* SUB_SWITCHES comes before the first report, or not at all */
            g_mutex_unlock(&g_cs);
            set_link(e.holder ? e.holder : '?', e.has_history, 0, 0, &e.info);
            *live = 1;
            break;
        case SUB_REPORT:
            g_mutex_lock(&g_cs);
            if (g_sh.their_hide < 0) g_sh.their_hide = 0;
            g_mutex_unlock(&g_cs);
            take_report(x, e.data, (int)e.len, e.mono);
            break;
        case SUB_CONFIG: post_config(&e.plan, e.enabled, e.drive); break;
        case SUB_READY:  x->ready = e.ready; break;
        case SUB_SWITCHES:
            g_mutex_lock(&g_cs);
            g_sh.their_hide = e.hide_pos;
            g_sh.their_ro = e.read_only;                  /* another app: its user can switch it at any time */
            g_sh_gen++;
            g_mutex_unlock(&g_cs);
            break;
        case SUB_BLINK:  ui_post(e.blink ? UI_BLINK_ON : UI_BLINK_OFF, NULL); break;
        case SUB_HISTORY:
            g_mutex_lock(&g_cs);
            free(g_hist_in);
            g_hist_in = e.data;
            g_hist_in_len = e.len;
            g_sh_gen++;
            g_mutex_unlock(&g_cs);
            break;
        }
    if (*live) post_state(x);
    return r < 0 ? r : 0;
}

/* The device's own thread: the Windows app's worker() on GLib. On closing it waits for the running command
   (the main thread has told it to stop) and closes the device only once that has ended. While another program
   has the device, sub is the connection that brings its data; closing that waits for nothing, and neither does
   looking for an owner that does not answer (own_give_up_on()). */
static gpointer worker(gpointer arg)
{
    (void)arg;
    dev_t_ *d = own_dev();
    static rx_t x;
    sub_t *sub = NULL;
    int open = 0, closing = 0, need_cfg = 0, blink, was_blink = -1, live = 0, holder = 0;
    uint32_t next_try = plat_tick_ms();
    uint64_t back_until = 0;                             /* a service was here: it may only be restarting */
    uint64_t old_until = 0;                              /* the owner is of an earlier version: asked again then */
    uint64_t quit_at = 0;
    GThread *job = NULL;
    g_worker_self = g_thread_self();
    own_give_up_on(&g_quit);
    set_connected(0, 0, 4, NULL);
    /* at the end: the running command first (the window waits for it before it quits), then the clients get 2 s */
    while (!g_quit || job || (open && (!quit_at || plat_tick64_ms() < quit_at))) {
        if (g_abandon) break;                                /* quit while a command still runs: see below */
        if (g_quit && !job && !quit_at) quit_at = plat_tick64_ms() + 2000;
        if (job && g_job.done) {
            g_thread_join(job);
            job = NULL;
            plat_atomic_xchg(&g_job_live, 0);
            need_cfg = 1;
        }
        if (plat_atomic_xchg(&g_enum_req, 0)) list_devices();
        int other = !job && plat_atomic_xchg(&g_reconnect, 0);        /* another device was chosen */
        if (open && !closing && ((g_quit && !job) || other)) {
            closing = 1;
            next_try = plat_tick_ms();
            if (!g_quit) set_connected(0, 0, 4, NULL);
        }
        if (sub && other) {
            sub_close(sub);
            sub = NULL;
            next_try = plat_tick_ms();
            set_connected(0, 0, 4, NULL);
        }
        if (other) back_until = 0;
        if (closing) {
            own_stop();
            if (own_ended()) {
                plat_atomic_xchg(&g_quiet, 1);
                own_close();
                plat_atomic_xchg(&g_quiet, 0);
                open = closing = 0;
            } else own_round();
            continue;
        }
        if (!open && !sub && !job && !g_quit && (int32_t)(plat_tick_ms() - next_try) >= 0) {
            char ser[64];
            g_mutex_lock(&g_cs);
            snprintf(ser, sizeof ser, "%s", g_serial);
            g_mutex_unlock(&g_cs);
            plat_atomic_xchg(&g_quiet, 1);
            live = 0;
            if (plat_tick64_ms() < back_until) {
                devinfo_t list[16];
                if (enum_devices(list, 16) < 1) {        /* the service ended because the device was unplugged */
                    back_until = plat_tick64_ms() + SERVICE_REPLUG_MS;
                    next_try = plat_tick_ms() + 1000;
                    set_connected(0, 0, 0, NULL);
                    plat_atomic_xchg(&g_quiet, 0);
                    continue;
                }
                set_connected(0, 'S', 2, NULL);
                if (!(sub = sub_open(ser[0] ? ser : NULL))) next_try = plat_tick_ms() + 300;
                plat_atomic_xchg(&g_quiet, 0);
                continue;
            }
            int r = own_open(ser[0] ? ser : NULL, 'A');
            if (!r) {
                own_need(0x07, 1); own_need(0x22, 1); own_need(0x04, 1); own_need(0x35, 2); own_need(0x30, 2);
                own_need(LEAP_MSG, LEAP_RATE);
            }
            plat_atomic_xchg(&g_quiet, 0);
            if (!r) {
                open = 1; need_cfg = 1; old_until = 0;
                memset(&x, 0, sizeof x);
                set_connected(1, 0, 0, &d->info);
            } else {
                next_try = plat_tick_ms() + 2000;
                holder = r != OWN_IN_USE ? 0 : own_holder() ? own_holder() : '?';
                if (!holder) old_until = 0;
                set_connected(0, holder, holder && own_denied() ? 3 : old_until != 0, NULL);
                if (holder && plat_tick64_ms() >= old_until) sub = sub_open(ser[0] ? ser : NULL);
            }
        }
        if (open && need_cfg && own_try_lock()) {
            plan_t p;
            int en, drv;
            plat_atomic_xchg(&g_quiet, 1);
            int r = read_config(d, &p, &en, &drv);
            plat_atomic_xchg(&g_quiet, 0);
            own_unlock();
            if (!r) post_config(&p, en, drv);
            need_cfg = 0;
        }
        if (sub) {
            int r = take_feed(sub, &x, &live);
            if (r) {
                sub_close(sub);
                sub = NULL;
                if (r == SUB_OLD) old_until = plat_tick64_ms() + 60000;
                next_try = plat_tick_ms() + (live ? 300 : 2000);      /* the owner has gone: the device is opened here next */
                if (live && g_sh.via == 'S') back_until = plat_tick64_ms() + SERVICE_BACK_MS;
                if (plat_tick64_ms() < back_until) set_connected(0, 'S', 2, NULL);
                else set_connected(0, r == SUB_OLD ? holder : 0, r == SUB_OLD, NULL);
                live = 0;
            }
        }
        /* after the look at the owner: that it has ended must be known before a change is sent to it */
        int got = !job && !(open && need_cfg) && !g_quit && !g_closing ? take_job(g_job.line, open || (sub && live)) : 0;
        if (got > 0) {
            g_job.done = 0;
            g_job.reads = reads_stream(g_job.line);
            g_job.ses = open ? own_job() : NULL;      /* g_job_live was set by take_job() */
            job = g_thread_new("command", job_thread, NULL);
        } else if (got < 0) ui_post(UI_NOT_DONE, NULL);
        if (sub) continue;
        if (!open) { if (job) g_usleep(50000); else wait_job_event(200); continue; }
        int r = own_round();
        if (r < 0) {
            closing = 1;
            next_try = plat_tick_ms() + 2000;
            set_connected(0, 0, 0, NULL);
            continue;
        }
        if (own_changed(&blink)) need_cfg = 1;
        if (blink >= 0 && blink != was_blink) ui_post(blink ? UI_BLINK_ON : UI_BLINK_OFF, NULL);
        if (blink >= 0) was_blink = blink;
        if (r == 1) {
            char news[200];
            take_report(&x, d->inbuf, d->in_len, 0);     /* while a command runs too: the alerts go on */
            if (own_lockoff((int)g_lockoff_min, news, sizeof news)) ui_post(UI_LOCKOFF, news);
        }
        post_state(&x);
    }
    sub_close(sub);
    if (open && job && !g_job.done)       /* the user chose to quit at once: never close the device under the command */
        fprintf(stderr, "lbe-mini-gpsdo-control-gtk: quit while a command was still running; the device was not closed "
                        "by the app (the system releases it as the program ends).\n");
    else if (open) { plat_atomic_xchg(&g_quiet, 1); own_close(); }   /* clients that did not end in 2 s */
    return NULL;
}

/* ------------------------------------------------------------------ */
/* Terminal pane (main thread)                                          */
/* ------------------------------------------------------------------ */

static void term_write(const char *s, const char *tag)
{
    GtkTextIter end;
    gtk_text_buffer_get_end_iter(g_term_buf, &end);
    if (g_utf8_validate(s, -1, NULL)) gtk_text_buffer_insert_with_tags_by_name(g_term_buf, &end, s, -1, tag, NULL);
    else {
        char *v = g_utf8_make_valid(s, -1);
        gtk_text_buffer_insert_with_tags_by_name(g_term_buf, &end, v, -1, tag, NULL);
        g_free(v);
    }
}

static void term_text(int kind, const char *s)
{
    static const struct { const char *t, *tag; } hl[] = {
        { "NO SIGNAL", "red" }, { "UNLOCKED", "red" }, { "not available", "red" },
        { "locked", "green" }, { "Written and verified.", "green" }, { "Applied and verified.", "green" },
        { "ALERT", "red" }, { "RECOVERED", "green" } };
    if (!g_term_buf) return;
    if (gtk_text_buffer_get_char_count(g_term_buf) > 400000) {     /* keep the scrollback bounded */
        GtkTextIter a, b;
        gtk_text_buffer_get_start_iter(g_term_buf, &a);
        gtk_text_buffer_get_iter_at_offset(g_term_buf, &b, 100000);
        gtk_text_buffer_delete(g_term_buf, &a, &b);
    }
    if (kind == TK_ERR) term_write(s, "red");
    else if (kind == TK_ECHO) term_write(s, "cyan");
    else if (kind == TK_DIM) term_write(s, "dim");
    else {
        const char *p = s;
        while (*p) {
            const char *best = NULL;
            int bi = 0;
            for (int i = 0; i < (int)(sizeof hl / sizeof hl[0]); i++) {
                const char *q = strstr(p, hl[i].t);
                if (q && (!best || q < best)) { best = q; bi = i; }
            }
            char part[4096];
            if (!best) { term_write(p, "text"); break; }
            if (best > p) { snprintf(part, sizeof part, "%.*s", (int)(best - p), p); term_write(part, "text"); }
            term_write(hl[bi].t, hl[bi].tag);
            p = best + strlen(hl[bi].t);
        }
    }
    GtkTextIter end;
    gtk_text_buffer_get_end_iter(g_term_buf, &end);
    GtkTextMark *m = gtk_text_buffer_get_mark(g_term_buf, "end");
    gtk_text_buffer_move_mark(g_term_buf, m, &end);
    gtk_text_view_scroll_to_mark(GTK_TEXT_VIEW(g_term_view), m, 0, FALSE, 0, 0);
}

#define INPUT_MAX 500
static char g_hist[32][512];
static int g_nhist, g_hpos;

static void submit_input(void)
{
    const char *text = gtk_editable_get_text(GTK_EDITABLE(g_input));
    char line[2048];
    snprintf(line, sizeof line, "%s", text);
    char *p = line;
    while (*p == ' ') p++;
    for (char *e = p + strlen(p); e > p && e[-1] == ' '; ) *--e = 0;
    if (!*p) return;
    if (g_utf8_strlen(p, -1) > INPUT_MAX || strlen(p) >= sizeof g_hist[0]) {
        term_text(TK_ERR, "That line is too long to run: at most 511 bytes (fewer characters outside plain English letters). Nothing was run.\n");
        return;
    }
    if (g_nhist == 32) { memmove(g_hist[0], g_hist[1], sizeof g_hist[0] * 31); g_nhist--; }
    snprintf(g_hist[g_nhist++], sizeof g_hist[0], "%s", p);
    g_hpos = g_nhist;
    const char *q = skip_program_name(p);
    if (!g_ascii_strcasecmp(q, "clear") || !g_ascii_strcasecmp(q, "cls")) gtk_text_buffer_set_text(g_term_buf, "", 0);
    else enqueue(p);
    gtk_editable_set_text(GTK_EDITABLE(g_input), "");
}

static gboolean input_key(GtkEventControllerKey *k, guint key, guint code, GdkModifierType st, gpointer u)
{
    (void)k; (void)code; (void)u;
    if ((st & GDK_CONTROL_MASK) && (key == GDK_KEY_l || key == GDK_KEY_L)) { gtk_text_buffer_set_text(g_term_buf, "", 0); return TRUE; }
    if ((st & GDK_CONTROL_MASK) && (key == GDK_KEY_c || key == GDK_KEY_C) && g_busy &&
        !gtk_editable_get_selection_bounds(GTK_EDITABLE(g_input), NULL, NULL)) { plat_atomic_xchg(&g_stop, 1); return TRUE; }
    int dir = key == GDK_KEY_Up ? -1 : key == GDK_KEY_Down ? 1 : 0;
    if (!dir || !g_nhist) return FALSE;
    g_hpos += dir;
    if (g_hpos < 0) g_hpos = 0;
    if (g_hpos > g_nhist) g_hpos = g_nhist;
    gtk_editable_set_text(GTK_EDITABLE(g_input), g_hpos < g_nhist ? g_hist[g_hpos] : "");
    gtk_editable_set_position(GTK_EDITABLE(g_input), -1);
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* Status (main thread)                                                 */
/* ------------------------------------------------------------------ */

static void set_label(GtkWidget *w, const char *s)
{
    if (w && strcmp(gtk_label_get_text(GTK_LABEL(w)), s)) gtk_label_set_text(GTK_LABEL(w), s);
}

static int led_state(int pll)          /* 0 unknown, 1 good, 2 fault, 3 holdover, 4 acquiring */
{
    if (!g_ui.connected || !g_ui.reports || g_paused) return 0;
    if (!pll && g_ho_s >= 0) return 3;
    if (!pll && g_acquiring && (g_ui.flags & 1)) return 4;
    return (g_ui.flags & (pll ? 2 : 1)) ? 2 : 1;
}

static void led_text(int pll, char *t, size_t n)
{
    int st = led_state(pll);
    if (pll) { snprintf(t, n, "%s", st == 0 ? "-" : st == 1 ? "LOCKED" : "UNLOCKED"); return; }
    if (st == 3) {
        if (g_ho_s < 3600) snprintf(t, n, "HOLDOVER %ld:%02ld", g_ho_s / 60, g_ho_s % 60);
        else snprintf(t, n, "HOLDOVER %ldh%02ldm", g_ho_s / 3600, g_ho_s / 60 % 60);
    } else if (st == 4) {
        unsigned long sec = (plat_tick_ms() - g_su.start) / 1000;
        snprintf(t, n, "ACQUIRING %lu:%02lu", sec / 60, sec % 60);
    } else snprintf(t, n, "%s", st == 0 ? "-" : st == 1 ? "SIGNAL OK" : "NO SIGNAL");
}

static void set_pill(GtkWidget *w, int pll)
{
    char t[64], cls[8];
    led_text(pll, t, sizeof t);
    set_label(w, t);
    snprintf(cls, sizeof cls, "pill%d", led_state(pll));
    for (int i = 0; i < 5; i++) {
        char c[8];
        snprintf(c, sizeof c, "pill%d", i);
        if (strcmp(c, cls)) gtk_widget_remove_css_class(w, c);
    }
    gtk_widget_add_css_class(w, cls);
}

static void times_shown(void);
static void update_status(void)
{
    char t[512];
    const gpsstate_t *g = &g_ui.g;
    set_pill(g_gps, 0);
    set_pill(g_pll, 1);
    if (g_ui.connected && g_ui.reports && !g_paused) snprintf(t, sizeof t, "Signal losses: %d", g_ui.losses);
    else t[0] = 0;
    set_label(g_loss, t);
    if (!g_ui.connected) set_label(g_info, "-\n-\n-\n-\n-");
    else if (g_paused) set_label(g_info, "paused while a status, log, watch, sky or\nantenna command reads the GPS data\n-\n-\n-");
    else {
        static const char *fx[] = { "no fix", "dead reckoning", "2D fix", "3D fix", "GNSS + DR", "time only" };
        char fix[64], utc[64], pos[96], clk[96], sats[96];      /* pos: hide_pos() */
        if (!g->have_pvt) snprintf(fix, sizeof fix, "waiting for receiver data");
        else snprintf(fix, sizeof fix, "%s, %d satellites used", g->fix < 6 ? fx[g->fix] : "?", g->num_sv);
        if (g->have_pvt && (g->valid & 3) == 3)
            snprintf(utc, sizeof utc, "%04d-%02d-%02d  %02d:%02d:%02d", g->year, g->mon, g->day, g->hh, g->mm, g->ss);
        else snprintf(utc, sizeof utc, "-");
        if (hide_pos()) snprintf(pos, sizeof pos, "hidden");
        else if (g->have_pvt && g->fix >= 2)
            snprintf(pos, sizeof pos, "%.6f %c, %.6f %c, %.0f m", fabs(g->lat), g->lat < 0 ? 'S' : 'N',
                     fabs(g->lon), g->lon < 0 ? 'W' : 'E', g->alt);
        else snprintf(pos, sizeof pos, "-");
        if (g->have_clk) snprintf(clk, sizeof clk, "drift %ld ns/s, accuracy %lu ps/s", (long)g->clk_drift_nss, (unsigned long)g->facc_ps);
        else snprintf(clk, sizeof clk, "-");
        if (g->nsat) snprintf(sats, sizeof sats, "%d in view, %d used, best C/N0 %d dBHz", g->sats_seen, g->sats_used, g->best_cno);
        else snprintf(sats, sizeof sats, "-");
        snprintf(t, sizeof t, "%s\n%s\n%s\n%s\n%s", fix, utc, pos, clk, sats);
        set_label(g_info, t);
    }
    times_shown();
    /* redraw the charts when what they show has changed: the state at once, the data about once a second */
    static gpsstate_t drawn_g;
    static unsigned drawn_ver;
    static char drawn_state[200];
    static uint32_t drawn_at;
    char state[200], a[64], b[64];
    led_text(0, a, sizeof a);
    led_text(1, b, sizeof b);
    snprintf(state, sizeof state, "%d %d %d %s|%s|%d", g_ui.connected, g_ui.reports > 0, g_paused, a, b, g_ui.losses);
    int data = drawn_ver != g_hist_ver || memcmp(&drawn_g, g, sizeof drawn_g);
    if (strcmp(state, drawn_state) || (data && plat_tick_ms() - drawn_at >= 900)) {
        snprintf(drawn_state, sizeof drawn_state, "%s", state);
        drawn_g = *g;
        drawn_ver = g_hist_ver;
        drawn_at = plat_tick_ms();
        charts_refresh();
    }
}

static void update_config(void)
{
    char t[512];
    if (!g_ui.connected) {
        if (g_ui.in_use && g_ui.old == 2) snprintf(t, sizeof t, "Running on the device\n  (the background service has stopped)");
        else if (g_ui.in_use) snprintf(t, sizeof t, "Running on the device\n  (%s is using it)", holder_name());
        else snprintf(t, sizeof t, "Running on the device\n  (no device connected)");
    } else if (!g_ui.have_cfg) snprintf(t, sizeof t, "Running on the device\n  (reading...)");
    else {
        fmt_plan(t, sizeof t, "Running on the device", &g_ui.plan);
        g_updating++;
        gtk_check_button_set_active(GTK_CHECK_BUTTON(g_output), g_ui.enabled);
        gtk_drop_down_set_selected(GTK_DROP_DOWN(g_drive), (guint)g_ui.drive);
        g_updating--;
    }
    for (int i = 0; i < 2; i++) set_label(g_curplan[i], t);
}

static void switches_shown(void);
static void update_conn(void)
{
    char t[300];
    const devinfo_t *i = &g_ui.info;
    if (g_ui.connected)
        snprintf(t, sizeof t, "%.60s   serial %.20s   firmware %x.%02x%s%s", i->product, i->serial,
                 i->version >> 8, i->version & 0xFF, g_ui.via ? "\nLive data through " : "", g_ui.via ? holder_name() : "");
    else if (g_ui.in_use && g_ui.old == 2)
        snprintf(t, sizeof t, "The background service has stopped. This app opens the device itself soon, unless the service is back by then.");
    else if (g_ui.in_use && g_ui.old == 3)
        snprintf(t, sizeof t, "The system's background service has the device, and you are not in its group. Run: sudo usermod -aG lbe-mini USER "
                 "(your user name), then log out and in again.");
    else if (g_ui.in_use && g_ui.old)
        snprintf(t, sizeof t, "%c%s has the device and is of an earlier version, which sends this app no data. Restart it with "
                 "the program that came with this app, or use the command line.", toupper((unsigned char)holder_name()[0]), holder_name() + 1);
    else if (g_ui.in_use == 'S')
        snprintf(t, sizeof t, "The background service is using the device. Stop the service, or use the command line.");
    else if (g_ui.in_use)
        snprintf(t, sizeof t, "%c%s is using the device. Close it, or use the command line.",
                 toupper((unsigned char)holder_name()[0]), holder_name() + 1);
    else if (g_ui.old == 4)
        snprintf(t, sizeof t, "Looking for the device...");
    else
        snprintf(t, sizeof t, "No device connected. Plug one in, or start with --sim to use the simulator.");
    set_label(g_conn, t);
    if (g_ui.via) snprintf(t, sizeof t, "%s through %s", g_sim ? "Simulated device" : "Device", holder_name());
    else snprintf(t, sizeof t, "%s", g_sim ? "Simulated device" : "USB HID 1DD2:2211");
    set_label(g_status[2], t);
    GtkWidget *dev[] = { g_output, g_drive, g_blink, g_write, g_factory, g_save, g_load };
    for (unsigned k = 0; k < sizeof dev / sizeof dev[0]; k++) gtk_widget_set_sensitive(dev[k], g_ui.connected);
    switches_shown();                                    /* read-only: those that change the device stay grey */
    update_config();
    update_status();
}

static void holdover_tick(void)
{
    static uint32_t last;
    uint32_t now = plat_tick_ms();
    if (!g_ui.connected) {
        memset(&g_ho, 0, sizeof g_ho);
        memset(&g_su, 0, sizeof g_su);
        g_ho_s = -1;
        g_acquiring = 0;
        return;
    }
    if (!g_ui.reports || g_paused) { g_ho_s = -1; return; }
    if (now - last > ALERT_GAP_MS) g_ho.active = 0;
    last = now;
    g_ho_s = holdover_update(&g_ho, g_ui.flags, now);
    const char *hint;
    g_acquiring = startup_update(&g_su, g_ui.flags, now, &hint);
    if (hint) {
        char t[200];
        snprintf(t, sizeof t, "%s\n", hint);
        term_text(TK_ERR, t);
        set_label(g_status[1], (g_ui.flags & 1) ? "No GPS signal: check the antenna" : "PLL not locked: see the terminal");
    }
}

/* ------------------------------------------------------------------ */
/* The parts in files of their own                                      */
/* ------------------------------------------------------------------ */

static GtkWidget *mklabel(const char *s, int dim);
static GtkWidget *vbox(int gap);
static GtkWidget *hbox(int gap);
static GtkWidget *button(const char *s, GCallback cb, gpointer data);
static GtkWidget *check(const char *s, int on, GCallback cb, gpointer data);
static GtkWidget *entry(const char *text, int width, GCallback changed, gpointer data);
static GtkWidget *dropdown(const char *const *names, guint sel, GCallback cb, gpointer data);
static void name(GtkWidget *w, const char *n);
static void show_page(int page);
static void message(const char *title, const char *detail);
static GListModel *filters(const char *name, const char *pattern);
static void conf_note(void);
typedef void (*painter_t)(gfx_t *, gfx_rect_t);
static GtkWidget *page_box(void);
static GtkWidget *note(const char *s, int w);
static void add(GtkWidget *box, GtkWidget *w);
static void devices_shown(void);
static void pick_refresh(void);
static void alert_show(int raised, const char *line);

#include "gtk-history.c"                  /* history file, recording, CSV and PDF exports */
#include "gtk-state.c"                    /* the ready state, the clocks and the leap second on Home, the hidden position */
#include "gtk-servers.c"                  /* NMEA, NTP and status servers, UBX bridge, alert actions, profiles */
#include "gtk-alerts.c"                   /* Alerts and Events pages, messages, reports, the switches of Settings */
#include "gtk-tests.c"                    /* antenna test, position survey, self-test, chrony */

/* ------------------------------------------------------------------ */
/* Alerts: the core decides when; the app shows them                    */
/* ------------------------------------------------------------------ */

/* 1 = log or watch prints this one in the terminal as well. They know no loss from before their start, and so not its end,
   and with a shorter hold here they may say nothing. */
static int alert_printed(int raised, const char *line)
{
    static const char *const known[][2] = { { "GPS signal lost,", "GPS signal back" }, { "PLL UNLOCKED", "PLL locked" }, { "GPS fix lost", "GPS fix back" } };
    static int told[3];
    uint32_t now = plat_tick_ms();
    for (int i = 0; i < 3; i++) {
        if (!strstr(line, known[i][!raised])) continue;
        int was = told[i];
        told[i] = raised && g_tells_at && g_al_cfg.hold_s >= ALERT_HOLD_S && now - g_tells_at > (uint32_t)g_al_cfg.hold_s * 1000 + 1500;
        return raised ? told[i] : was && g_tells_at;
    }
    /* it ends them, and they always say so: just before this or just after */
    return raised && strstr(line, "device disconnected") && (g_tells_at || (g_said_gone && now - (uint32_t)g_said_gone < 5000));
}

static void alert_show(int raised, const char *line)
{
    alert_tell(raised, line);
    char t[330];
    snprintf(t, sizeof t, "%s\n", line);
    if (!alert_printed(raised, line)) term_text(TK_OUT, t);
    set_label(g_status[1], line);
    /* the notification area of the Windows app: a desktop notification while the window is not in front */
    if (g_win && !gtk_window_is_active(GTK_WINDOW(g_win)) && !WIN_BUILD) {
        GNotification *n = g_notification_new(raised ? APP_NAME " alert" : APP_NAME);
        g_notification_set_body(n, line);
        g_notification_set_priority(n, raised ? G_NOTIFICATION_PRIORITY_HIGH : G_NOTIFICATION_PRIORITY_NORMAL);
        g_application_send_notification(G_APPLICATION(g_app), "alert", n);
        g_object_unref(n);
    }
    if (raised && gtk_check_button_get_active(GTK_CHECK_BUTTON(g_sound))) gtk_widget_error_bell(g_win);
}

/* A different device was chosen: what was known about the old one no longer applies. */
static void alert_reset(void)
{
    memset(&g_mon, 0, sizeof g_mon);
    memset(&g_ho, 0, sizeof g_ho);
    memset(&g_su, 0, sizeof g_su);
    g_ho_s = -1;
    g_acquiring = 0;
    g_lost_clock = 0;
}

static void alert_connection(void)
{
    char line[128];
    static int was_via;
    static uint32_t lost_at;
    if (g_ui.connected) { was_via = g_ui.via; lost_at = 0; }
    else if (!lost_at) lost_at = plat_tick_ms() | 1;
    /* a service that stops or restarts hands the device over: an alert only if the app has not got it within 15 s */
    if (!g_ui.connected && g_mon.last && !g_lost_clock && (!was_via || (int32_t)(plat_tick_ms() - lost_at) > 15000)) {
        g_lost_clock = 1;
        g_lost_ours = !owner_acts() && (!was_via || was_via == 'T');       /* else that program has said so itself */
        alert_text(line, sizeof line, "ALERT", "device disconnected");
        alert_show(1, line);
    } else if (g_ui.connected && g_lost_clock) {
        alert_text(line, sizeof line, "RECOVERED", "device connected again");
        alert_show(0, line);
        g_lost_clock = 0;
    }
}

/* Once a second: a history sample, a CSV row when recording, and the alerts. */
static void take_sample(void)
{
    static uint32_t last_save;
    static long long last;
    static hdate_t when;
    uint32_t now = plat_tick_ms();
    long long real = hist_utc(), utc = real;
    int off = hist_sim_clock(&utc);
    if (!g_ui.connected || !g_ui.reports || utc == last) return;     /* by the clock's seconds: none is left out */
    last = utc;
    const gpsstate_t *g = &g_ui.g;
    monitor_check(&g_mon, g_ui.flags, g, &g_al_cfg, alert_show);
    if (g_paused) return;
    if (!*g_hist_of) snprintf(g_hist_of, sizeof g_hist_of, "%s", g_ui.info.serial);
    sample_t s;
    hist_sample(&s, 0, now, g, g_ui.flags, &g_su, g_ho_s);
    /* a second that is in it already, as the last one of a service's history, is left out */
    hist_dated(&when, &s, utc, plat_tick64_ms(), g, !off && plat_clock_synced());
    g_hist_shift = when.shift + utc - real;            /* utc - real: only the tests' switch */
    if (!last_save) last_save = now;                    /* the first save comes five minutes after the first sample */
    if (now - last_save > 300000) { last_save = now; hist_save(); }
    record_row();
}

static gboolean tick(gpointer u)
{
    (void)u;
    static unsigned gen = ~0u, conn = ~0u, cfg = ~0u, devs = ~0u;
    if (g_closed) return G_SOURCE_REMOVE;
    if (g_end && !g_closing) {                           /* as if the window were closed: numbers, history and survey are kept */
        gtk_window_close(GTK_WINDOW(g_win));
        if (g_closed) return G_SOURCE_REMOVE;
    }
    g_mutex_lock(&g_cs);
    int changed = gen != g_sh_gen, conn_changed = conn != g_sh_conn, cfg_changed = cfg != g_sh_cfg, devs_changed = devs != g_devs_gen;
    if (changed) g_ui = g_sh;
    gen = g_sh_gen; conn = g_sh_conn; cfg = g_sh_cfg; devs = g_devs_gen;
    g_mutex_unlock(&g_cs);
    if (devs_changed) devices_shown();
    tests_tick();
    if (!changed) return G_SOURCE_CONTINUE;
    holdover_tick();
    g_paused = g_stream_job && !g_ui.via;
    hide_turn();
    switches_shown();
    if (conn_changed) { update_conn(); alerts_owner_shown(); auto_connected(); events_connection(); }
    alert_connection();
    hist_turn();
    hist_take();
    if (conn_changed) conf_note();
    if (cfg_changed) update_config();
    trail_collect();
    pos_collect();
    pick_refresh();
    take_sample();
    sky_keep(g_hist_dir, g_keep_hist && sky_may(), 0);
    update_status();
    return G_SOURCE_CONTINUE;
}

static void ui_message(int what, const char *s)
{
    char t[600];
    switch (what) {
    case UI_PREVIEW: set_label(g_preview, s); break;
    case UI_FREQ: gtk_editable_set_text(GTK_EDITABLE(g_freq), s); break;
    case UI_BUSY:
    case UI_IDLE:
        if (what == UI_BUSY) snprintf(t, sizeof t, "Running: lbe-mini-gpsdo-control-cli %s", s);
        else snprintf(t, sizeof t, "%s", g_closing ? "Closing..." : "Ready");
        if (what == UI_BUSY) snprintf(g_job_line, sizeof g_job_line, "%s", s);
        set_label(g_status[0], t);
        gtk_widget_set_sensitive(g_stop_btn, what == UI_BUSY);
        g_stream_job = what == UI_BUSY && reads_stream(s);
        g_paused = g_stream_job && !g_ui.via;
        g_tells_at = what == UI_BUSY && (stream_command(s, "log") || stream_command(s, "watch")) ? plat_tick_ms() | 1 : 0;
        if (what == UI_IDLE) hide_job_ended();
        holdover_tick();
        update_status();
        break;
    case UI_BLINK_ON:
    case UI_BLINK_OFF:
        g_updating++;
        gtk_check_button_set_active(GTK_CHECK_BUTTON(g_blink), what == UI_BLINK_ON);
        g_updating--;
        break;
    case UI_HOOK:
    case UI_HOOK_TEST:
        hook_shown(what == UI_HOOK_TEST, s);
        break;
    case UI_LOCKOFF: lockoff_news(s); break;
    case UI_NOT_DONE: message("Nothing was changed", "The device, or the program that had it, had gone before the change was made. Try again once it is back."); break;
    case UI_JOB_BEGIN:
    case UI_JOB_TEXT:
    case UI_JOB_END:
        result_shown(what, s);
        selftest_shown(what, s);
        break;
    }
}

/* ------------------------------------------------------------------ */
/* Charts                                                               */
/* ------------------------------------------------------------------ */

enum { VIEW_SATS, VIEW_HIST, VIEW_SKY, VIEW_POS, VIEW_XY, VIEW_DASH, VIEW_STAB, VIEW_COUNT, VIEW_NONE = -1 };
static const char *const view_title[VIEW_COUNT] = { "Satellite signal", "History", "Sky plot", "Position scatter", "X-Y plot",
                                                    "Dashboard", "Stability" };

static int page_view(int page)
{
    switch (page) {
    case PG_DASH: return VIEW_DASH;
    case PG_SKY:  return VIEW_SKY;
    case PG_SATS: return VIEW_SATS;
    case PG_HIST: return VIEW_HIST;
    case PG_STAB: return VIEW_STAB;
    case PG_POS:  return VIEW_POS;
    case PG_XY:   return VIEW_XY;
    }
    return VIEW_NONE;
}

#define TILES 7
static const struct { int page, w, h; painter_t draw; } tiles[TILES] = {    /* w, h: the room each chart likes */
    { PG_SKY, 300, 270, draw_sky },  { PG_POS, 310, 280, draw_pos },  { PG_XY, 350, 270, draw_xy },
    { PG_SATS, 470, 210, draw_bars }, { PG_HIST, 470, 230, draw_history },
    { PG_SATS, 470, 190, draw_vis },  { PG_SATS, 470, 190, draw_snr } };
static gfx_rect_t g_tile[TILES];      /* where each is on the Dashboard page, for clicks */
static int g_main_paint;              /* the Dashboard page is being drawn, not a chart window */

/* One chart at its own scale in r, as the Windows app's draw_tile(). */
static void draw_tile(gfx_t *cv, gfx_rect_t r, int i)
{
    double sx = (double)(r.right - r.left) / S(tiles[i].w), sy = (double)(r.bottom - r.top) / S(tiles[i].h);
    double k = sx < sy ? sx : sy;
    k = k < 0.6 ? 0.6 : k > 1.4 ? 1.4 : k;
    gfx_rect_t l = { 0, 0, (int)((r.right - r.left) / k), (int)((r.bottom - r.top) / k) };
    if (g_main_paint) g_tile[i] = r;
    int saved = gfx_save(cv);
    gfx_cairo_place(cv, r.left, r.top, k);
    card(cv, l);
    gfx_clip(cv, 1, 1, l.right - 1, l.bottom - 1);
    g_compact = 1;
    tiles[i].draw(cv, l);
    g_compact = 0;
    gfx_restore(cv, saved);
}

/* The strip above the dashboard's cards: GPS and PLL in the Home page's colours and words. */
static void draw_dash_status(gfx_t *cv)
{
    static const struct { const char *name; int w; } pill[2] = { { "GPS", 158 }, { "PLL", 112 } };
    gfx_color_t text = TC(GFX_RGB(40, 40, 40), D_TEXT);
    char t[160];
    int x = S(4);
    gfx_font(cv, GFX_FONT_BOLD);
    for (int i = 0; i < 2; i++) {
        gfx_color_t c = gfx_state[led_state(i)];
        gfx_text_color(cv, text);
        gfx_text(cv, x, S(4), pill[i].name, 3);
        x += S(36);
        gfx_rect_t r = { x, S(1), x + S(pill[i].w), S(25) };
        gfx_brush(cv, c);
        gfx_pen(cv, GFX_SOLID, 1, c);
        gfx_round_rect(cv, r.left, r.top, r.right, r.bottom, S(12), S(12));
        led_text(i, t, sizeof t);
        gfx_text_color(cv, GFX_RGB(255, 255, 255));
        gfx_text_box(cv, r, t, GFX_CENTER | GFX_VCENTER | GFX_SINGLE);
        x = (int)r.right + S(18);
    }
    gfx_font(cv, GFX_FONT_UI);
    gfx_text_color(cv, text);
    if (g_ui.connected && g_ui.reports && !g_paused) {
        snprintf(t, sizeof t, "Signal losses: %d", g_ui.losses);
        gfx_text(cv, x, S(4), t, (int)strlen(t));
        lock_since_t l;
        char when[64], span[40];
        lock_now(&l);
        if (l.known) {
            lock_since_parts(&l, when, sizeof when, span, sizeof span);
            snprintf(t, sizeof t, "PLL locked %s, for %s (epoch %lld)", when, span, l.utc);
            gfx_text(cv, S(4), S(30), t, (int)strlen(t));
        }
    }
}

static void draw_dash(gfx_t *cv, gfx_rect_t rc)
{
    int gap = S(8), top = S(54);
    int h = rc.bottom - top - 2 * gap, h1 = h * 44 / 100, h2 = (h - h1) / 2;
    int w3 = (rc.right - 2 * gap) / 3, w2 = (rc.right - gap) / 2;
    int b1 = top + h1, y2 = b1 + gap, y3 = y2 + h2 + gap;
    gfx_rect_t t[TILES] = {
        { 0, top, w3, b1 }, { w3 + gap, top, 2 * w3 + gap, b1 }, { 2 * (w3 + gap), top, rc.right, b1 },
        { 0, y2, w2, y2 + h2 }, { w2 + gap, y2, rc.right, y2 + h2 },
        { 0, y3, w2, rc.bottom }, { w2 + gap, y3, rc.right, rc.bottom } };
    draw_dash_status(cv);
    for (int i = 0; i < TILES; i++) draw_tile(cv, t[i], i);
}

/* One view into rc, as the Windows app's draw_chart(). */
static void draw_view(gfx_t *cv, gfx_rect_t rc, int view)
{
    fill(cv, 0, 0, rc.right, rc.bottom, page_colour());
    if (view == VIEW_DASH) { draw_dash(cv, rc); return; }
    if (view != VIEW_SATS) card(cv, rc);
    switch (view) {
    case VIEW_HIST: draw_history(cv, rc); return;
    case VIEW_SKY:  draw_sky(cv, rc); return;
    case VIEW_POS:  draw_pos(cv, rc); return;
    case VIEW_XY:   draw_xy(cv, rc); return;
    case VIEW_STAB: draw_stab(cv, rc); return;
    }
    if (rc.bottom >= S(420)) {
        gfx_rect_t snr = { rc.left, rc.bottom * 71 / 100, rc.right, rc.bottom };
        gfx_rect_t vis = { rc.left, rc.bottom * 42 / 100, rc.right, snr.top - S(8) };
        card(cv, snr);
        card(cv, vis);
        draw_snr(cv, snr);
        draw_vis(cv, vis);
        rc.bottom = vis.top - S(8);
    } else if (rc.bottom >= S(300)) {
        gfx_rect_t lower = { rc.left, rc.bottom * 54 / 100, rc.right, rc.bottom };
        card(cv, lower);
        draw_vis(cv, lower);
        rc.bottom = lower.top - S(8);
    }
    card(cv, rc);
    draw_bars(cv, rc);
}

/* A page's chart area. */
static void chart_draw(GtkDrawingArea *a, cairo_t *cr, int w, int h, gpointer data)
{
    (void)a;
    gfx_t cv;
    gfx_cairo_begin(&cv, cr, g_fonts);
    g_main_paint = 1;
    if (g_touch) {
        gfx_cairo_place(&cv, 0, 0, TOUCH_ZOOM);
        w = (int)ceil(w / TOUCH_ZOOM); h = (int)ceil(h / TOUCH_ZOOM);
    }
    draw_view(&cv, (gfx_rect_t){ 0, 0, w, h }, page_view(GPOINTER_TO_INT(data)));
    g_main_paint = 0;
    gfx_cairo_end(&cv);
}

static GtkWidget *mklabel(const char *s, int dim);
static GtkWidget *vbox(int gap);
static GtkWidget *hbox(int gap);
static void add(GtkWidget *box, GtkWidget *w);
static void name(GtkWidget *w, const char *n);

/* ---- Separate chart windows, one per view (Enlarge, a double-click, --window) ---- */

static GtkWidget *g_pop[VIEW_COUNT], *g_pop_area[VIEW_COUNT];

/* A bigger window gets bigger text and dots, up to a limit, as in the Windows app. */
static void pop_draw(GtkDrawingArea *a, cairo_t *cr, int w, int h, gpointer data)
{
    (void)a;
    double zx = (double)w / S(660), zy = (double)h / S(400), z = zx < zy ? zx : zy;
    z = z < 1 ? 1 : z > 2.6 ? 2.6 : z;
    gfx_t cv;
    gfx_cairo_begin(&cv, cr, g_fonts);
    int saved = gfx_save(&cv);
    gfx_cairo_place(&cv, 0, 0, z);
    draw_view(&cv, (gfx_rect_t){ 0, 0, (int)ceil(w / z), (int)ceil(h / z) }, GPOINTER_TO_INT(data));
    gfx_restore(&cv, saved);
    gfx_cairo_end(&cv);
}

static void pop_gone(GtkWidget *w, gpointer data)
{
    (void)w;
    g_pop[GPOINTER_TO_INT(data)] = g_pop_area[GPOINTER_TO_INT(data)] = NULL;
}

static gboolean pop_key(GtkEventControllerKey *k, guint key, guint code, GdkModifierType st, gpointer data)
{
    (void)k; (void)code; (void)st;
    GtkWindow *w = GTK_WINDOW(g_pop[GPOINTER_TO_INT(data)]);
    if (key == GDK_KEY_Escape) { gtk_window_destroy(w); return TRUE; }
    if (key == GDK_KEY_F11) {
        if (gtk_window_is_fullscreen(w)) gtk_window_unfullscreen(w); else gtk_window_fullscreen(w);
        return TRUE;
    }
    return FALSE;
}

static void pop_open(int view)
{
    if (view < 0 || view >= VIEW_COUNT) return;
    if (g_pop[view]) { gtk_window_present(GTK_WINDOW(g_pop[view])); return; }
    char t[96];
    snprintf(t, sizeof t, "%s - " APP_NAME, view_title[view]);
    GtkWidget *w = gtk_window_new();                       /* no transient parent: it can go to another screen */
    gtk_window_set_application(GTK_WINDOW(w), g_app);
    gtk_window_set_title(GTK_WINDOW(w), t);
    gtk_window_set_default_size(GTK_WINDOW(w), view == VIEW_DASH ? 1100 : 760, view == VIEW_DASH ? 760 : 500);
    gtk_widget_set_size_request(w, view == VIEW_DASH ? 600 : 520,
                                view == VIEW_SKY || view == VIEW_POS ? 440 : view == VIEW_DASH || view == VIEW_STAB ? 600 : 360);
    gtk_widget_add_css_class(w, "chart");
    GtkWidget *a = gtk_drawing_area_new();
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(a), pop_draw, GINT_TO_POINTER(view), NULL);
    if (g_touch) {                                          /* no Esc and no title bar: a button closes it */
        GtkWidget *b = vbox(0), *r = hbox(8), *l = mklabel(view_title[view], 0), *c = gtk_button_new_with_label("Close");
        gtk_widget_add_css_class(l, "title");
        gtk_widget_add_css_class(r, "page");
        gtk_widget_set_hexpand(l, TRUE);
        gtk_widget_set_margin_start(r, 12); gtk_widget_set_margin_end(r, 8);
        gtk_widget_set_margin_top(r, 6); gtk_widget_set_margin_bottom(r, 6);
        gtk_widget_set_vexpand(a, TRUE);
        name(c, "pop-close");
        g_signal_connect_swapped(c, "clicked", G_CALLBACK(gtk_window_destroy), w);
        add(r, l); add(r, c); add(b, r); add(b, a);
        gtk_window_set_child(GTK_WINDOW(w), b);
        gtk_window_fullscreen(GTK_WINDOW(w));
    } else gtk_window_set_child(GTK_WINDOW(w), a);
    GtkEventController *k = gtk_event_controller_key_new();
    g_signal_connect(k, "key-pressed", G_CALLBACK(pop_key), GINT_TO_POINTER(view));
    gtk_widget_add_controller(w, k);
    g_signal_connect(w, "destroy", G_CALLBACK(pop_gone), GINT_TO_POINTER(view));
    g_pop[view] = w;
    g_pop_area[view] = a;
    gtk_window_present(GTK_WINDOW(w));
}

static void charts_refresh(void)
{
    if (g_page >= 0 && g_area[g_page]) gtk_widget_queue_draw(g_area[g_page]);
    for (int v = 0; v < VIEW_COUNT; v++) if (g_pop_area[v]) gtk_widget_queue_draw(g_pop_area[v]);
}

/* A click on a Dashboard card opens its page; a double-click on another chart opens it in its own window. */
static void chart_click(GtkGestureClick *gc, int n, double x, double y, gpointer data)
{
    (void)gc;
    int page = GPOINTER_TO_INT(data);
    if (g_touch) { x /= TOUCH_ZOOM; y /= TOUCH_ZOOM; }
    if (page == PG_DASH) {
        for (int i = 0; i < TILES; i++)
            if (x >= g_tile[i].left && x < g_tile[i].right && y >= g_tile[i].top && y < g_tile[i].bottom) { show_page(tiles[i].page); return; }
    } else if (n == 2) pop_open(page_view(page));
}

/* ------------------------------------------------------------------ */
/* Controls                                                             */
/* ------------------------------------------------------------------ */

/* A message with an OK button. */
static void message(const char *title, const char *detail)
{
    if (g_closed || !g_win) return;
    GtkAlertDialog *d = gtk_alert_dialog_new("%s", title);
    if (detail) gtk_alert_dialog_set_detail(d, detail);
    gtk_alert_dialog_show(d, GTK_WINDOW(g_win));
    g_object_unref(d);
}

typedef struct { char cmd[1200], serial[192]; int via; } confirm_t;

/* A Yes does not count once the program that was to make the change has gone (a service that is only restarting would find
   the device taken), or when the device was exchanged for another. */
static void confirm_done(GObject *src, GAsyncResult *res, gpointer p)
{
    confirm_t *c = p;
    if (gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(src), res, NULL) == 1) {
        if (c->via && !g_ui.connected) message("Nothing was changed", "The program that had the device has ended. Try again once the device is back.");
        else if (!strcmp(c->serial, g_ui.info.serial)) enqueue_as(c->cmd, 1);
        else message("Nothing was changed", "Another device is in use than when the question came up.");
    }
    g_free(c);
}

/* A change to the device: asks first, then runs cmd in the terminal. */
static void confirm(const char *title, const char *detail, const char *cmd)
{
    confirm_t *c = g_new0(confirm_t, 1);
    snprintf(c->cmd, sizeof c->cmd, "%s", cmd);
    snprintf(c->serial, sizeof c->serial, "%s", g_ui.info.serial);
    c->via = g_ui.via;
    GtkAlertDialog *d = gtk_alert_dialog_new("%s", title);
    char more[1500];
    if (g_ui.via) snprintf(more, sizeof more, "%s\n\nThe change goes through %s, which has the device.", detail, holder_name());
    gtk_alert_dialog_set_detail(d, g_ui.via ? more : detail);
    static const char *const buttons[] = { "Cancel", "Write", NULL };
    gtk_alert_dialog_set_buttons(d, buttons);
    gtk_alert_dialog_set_cancel_button(d, 0);
    gtk_alert_dialog_set_default_button(d, 0);
    gtk_alert_dialog_choose(d, GTK_WINDOW(g_win), NULL, confirm_done, c);
    g_object_unref(d);
}

static void on_output(GtkCheckButton *b, gpointer u)
{
    (void)u;
    if (g_updating) return;
    int on = gtk_check_button_get_active(b);
    g_updating++;
    gtk_check_button_set_active(b, !on);                 /* shown as it is until the device says otherwise */
    g_updating--;
    confirm(on ? "Switch the output on?" : "Switch the output off?",
            on ? "The output starts at once." : "The output stops at once: whatever it feeds loses its reference.",
            on ? "output on -y" : "output off -y");              /* -y: the core does not ask a second time */
}

static void on_drive(GObject *o, GParamSpec *ps, gpointer u)
{
    (void)ps; (void)u;
    if (g_updating) return;
    guint i = gtk_drop_down_get_selected(GTK_DROP_DOWN(o));
    if (i >= 4 || (g_ui.have_cfg && (int)i == g_ui.drive)) return;       /* GTK reports the going back below only after this function */
    char t[64], d[160];
    snprintf(t, sizeof t, "drive %d -y", drive_ma[i]);
    snprintf(d, sizeof d, "The output drive becomes %d mA (%+.1f dBm at 10 MHz) at once.", drive_ma[i], drive_dbm[i]);
    g_updating++;
    if (g_ui.have_cfg) gtk_drop_down_set_selected(GTK_DROP_DOWN(o), (guint)g_ui.drive);
    g_updating--;
    confirm("Change the drive strength?", d, t);
}

static void on_blink(GtkCheckButton *b, gpointer u)
{
    (void)u;
    if (!g_updating) enqueue(gtk_check_button_get_active(b) ? "blink on" : "blink off");
}

/* The frequency box: spaces go, and so does a comma between thousands ("10,000,000"), as in the Windows app. */
static const char *freq_text(void)
{
    static char f[64];
    const char *raw = gtk_editable_get_text(GTK_EDITABLE(g_freq));
    int k = 0;
    for (const char *p = raw; *p && k < (int)sizeof f - 1; p++) {
        if (*p == ' ') continue;
        if (*p == ',' && k > 0 && isdigit((unsigned char)f[k - 1]) && isdigit((unsigned char)p[1]) &&
            isdigit((unsigned char)p[2]) && isdigit((unsigned char)p[3]) && !isdigit((unsigned char)p[4])) continue;
        f[k++] = *p;
    }
    f[k] = 0;
    return f;
}

static void on_calc(GtkButton *b, gpointer u)
{
    (void)b; (void)u;
    const char *f = freq_text();
    char t[100];
    if (!*f) { gtk_widget_grab_focus(g_freq); return; }
    snprintf(t, sizeof t, "plan %s", f);
    enqueue(t);
}

static void on_write(GtkButton *b, gpointer u)
{
    (void)b; (void)u;
    plans_ask(freq_text(), 1);            /* looks for the plan first, then asks */
}

static void on_preset(GtkButton *b, gpointer u)
{
    (void)b;
    gtk_editable_set_text(GTK_EDITABLE(g_freq), presets[GPOINTER_TO_INT(u)].label);
    on_calc(NULL, NULL);
}

static void on_factory(GtkButton *b, gpointer u)
{
    (void)b; (void)u;
    char path[1100], cmd[1200];
    /* a folder only this user can write to: on Windows %TEMP% is the user's own; elsewhere /tmp is shared by all
       users, so the user's runtime folder (XDG_RUNTIME_DIR, 0700; GLib falls back to the user's cache folder) */
#ifdef _WIN32
    const char *dir = g_get_tmp_dir();
#else
    const char *dir = g_get_user_runtime_dir();
    g_mkdir_with_parents(dir, 0700);
#endif
    snprintf(path, sizeof path, "%s%clbe-mini-gpsdo-control-gtk-factory.ini", dir, G_DIR_SEPARATOR);
    FILE *f = fopen(path, "wb");
    if (!f) { message("Factory defaults", "Cannot write the factory settings file."); return; }
    fputs("# The factory settings of the LBE-Mini GPSDO, written by " APP_NAME "\n"
          "output=on\ndrive=32\nfrequency=10000000\n"
          "gps_hz=97600\nn31=1\nn2_hs=10\nn2_ls=6250\nn1_hs=5\nnc1_ls=122\nnc2_ls=122\nbw=9\n", f);
    fclose(f);
    snprintf(cmd, sizeof cmd, "load \"%s\" -y", path);
    confirm("Restore the factory settings?", "Output on, 32 mA drive, 10 MHz.", cmd);
}

/* A file filter for a dialog: "Device profiles (*.ini)" and the like. */
static GListModel *filters(const char *name, const char *pattern)
{
    GListStore *s = g_list_store_new(GTK_TYPE_FILE_FILTER);
    GtkFileFilter *f = gtk_file_filter_new();
    gtk_file_filter_set_name(f, name);
    gtk_file_filter_add_pattern(f, pattern);
    g_list_store_append(s, f);
    g_object_unref(f);
    f = gtk_file_filter_new();
    gtk_file_filter_set_name(f, "All files");
    gtk_file_filter_add_pattern(f, "*");
    g_list_store_append(s, f);
    g_object_unref(f);
    return G_LIST_MODEL(s);
}

static void profile_done(GObject *src, GAsyncResult *res, gpointer save)
{
    GFile *f = save ? gtk_file_dialog_save_finish(GTK_FILE_DIALOG(src), res, NULL)
                    : gtk_file_dialog_open_finish(GTK_FILE_DIALOG(src), res, NULL);
    if (!f) return;
    char *p = g_file_get_path(f), cmd[1200];
    g_object_unref(f);
    if (!p) return;
    if (save) { snprintf(cmd, sizeof cmd, "save \"%s\" -y", p); enqueue(cmd); }   /* the dialog has asked about replacing */
    else {
        snprintf(cmd, sizeof cmd, "load \"%s\" -y", p);
        confirm("Load this profile into the device?", p, cmd);
    }
    g_free(p);
}

static void on_profile(GtkButton *b, gpointer save)
{
    (void)b;
    GtkFileDialog *d = gtk_file_dialog_new();
    gtk_file_dialog_set_title(d, save ? "Save the device's settings" : "Load settings into the device");
    GListModel *fl = filters("Device profiles (*.ini)", "*.ini");
    gtk_file_dialog_set_filters(d, fl);
    g_object_unref(fl);
    if (save) {
        gtk_file_dialog_set_initial_name(d, "reference-profile.ini");
        gtk_file_dialog_save(d, GTK_WINDOW(g_win), NULL, profile_done, save);
    } else gtk_file_dialog_open(d, GTK_WINDOW(g_win), NULL, profile_done, save);
    g_object_unref(d);
}

static void on_cmd(GtkButton *b, gpointer cmd) { (void)b; enqueue(cmd); }
static void on_cmdlist(GtkButton *b, gpointer u) { (void)b; (void)u; show_page(PG_TERM); enqueue("--help"); }
static void on_run(GtkWidget *w, gpointer u) { (void)w; (void)u; submit_input(); if (!g_touch || !g_osk) gtk_widget_grab_focus(g_input); }
static void on_stop(GtkButton *b, gpointer u) { (void)b; (void)u; plat_atomic_xchg(&g_stop, 1); }
static void on_enlarge(GtkButton *b, gpointer u) { (void)b; (void)u; pop_open(page_view(g_page)); }

static void range_choose(int i, int save)
{
    if (i < 0 || i >= RANGE_COUNT) return;
    g_range = i;
    g_updating++;
    for (int k = 0; k < g_nrange; k++) gtk_drop_down_set_selected(GTK_DROP_DOWN(g_range_dd[k]), (guint)i);
    g_updating--;
    if (save) conf_set_str("range", ranges[i].key);
    charts_refresh();
}

static void on_range(GObject *o, GParamSpec *ps, gpointer u)
{
    (void)ps; (void)u;
    if (!g_updating) range_choose((int)gtk_drop_down_get_selected(GTK_DROP_DOWN(o)), 1);
}

static void sky_choose(int heat, int estimate, int keep)
{
    g_sky_heat = heat;
    g_sky_estimate = estimate;
    g_updating++;
    gtk_check_button_set_active(GTK_CHECK_BUTTON(g_heat), heat);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(g_estimate), estimate);
    g_updating--;
    gtk_widget_set_sensitive(g_trails, !heat);           /* the heat map takes the trails' place */
    if (keep) { conf_set_int("sky-heat", heat); conf_set_int("sky-estimate", estimate); }
    charts_refresh();
}

static void on_sky_option(GtkCheckButton *b, gpointer key)
{
    if (g_updating) return;
    int on = gtk_check_button_get_active(b);
    if (!strcmp(key, "sky-heat") || !strcmp(key, "sky-estimate")) {
        sky_choose(gtk_check_button_get_active(GTK_CHECK_BUTTON(g_heat)), gtk_check_button_get_active(GTK_CHECK_BUTTON(g_estimate)), 1);
        return;
    }
    if (!strcmp(key, "sky-trails")) g_show_trails = on;
    else if (!strcmp(key, "by-network")) g_by_net = on;
    conf_set_int(key, on);
    charts_refresh();
}

static void on_mask(GtkEditable *e, gpointer u)
{
    (void)u;
    const char *t = gtk_editable_get_text(e);
    int ok = mask_parse(t);
    set_label(g_mask_note, ok ? MASK_HINT : "Not understood yet. Examples:  10   or   10, 90-180:35, 300-20:25");
    if (!ok) return;
    if (!g_updating) conf_set_str("mask", t);
    charts_refresh();
}

static void on_ref(GtkEditable *e, gpointer u)
{
    (void)u;
    const char *t = gtk_editable_get_text(e);
    int ok = ref_parse(t);
    set_label(g_ref_note, ok ? REF_HINT : "Not understood yet. Type latitude, longitude, for example  51.47790, -0.00147");
    if (!ok) return;
    if (!g_updating) conf_set_str("reference", t);
    charts_refresh();
}

static void on_clear_trails(GtkButton *b, gpointer u) { (void)b; (void)u; sky_clear(g_hist_dir, sky_may()); charts_refresh(); }
static void on_clear_pos(GtkButton *b, gpointer u) { (void)b; (void)u; pos_clear(); charts_refresh(); }

static void style_choose(int heat, int keep)
{
    g_pos_heat = heat;
    g_updating++;
    gtk_drop_down_set_selected(GTK_DROP_DOWN(g_style), heat ? 0 : 1);
    g_updating--;
    gtk_widget_set_sensitive(g_pick, heat);
    if (keep) conf_set_int("position-heat", heat);
    charts_refresh();
}
static void on_style(GObject *o, GParamSpec *ps, gpointer u)
{
    (void)ps; (void)u;
    if (!g_updating) style_choose(gtk_drop_down_get_selected(GTK_DROP_DOWN(o)) == 0, 1);
}

/* A drop-down whose list is open: its list must not change under the pointer. */
static int dropped(GtkWidget *dd)
{
    for (GtkWidget *c = gtk_widget_get_first_child(dd); c; c = gtk_widget_get_next_sibling(c))
        if (GTK_IS_POPOVER(c) && gtk_widget_get_visible(c)) return 1;
    return 0;
}

/* Keeps the satellite list of the Position page: those in use, plus the chosen one. */
static void pick_refresh(void)
{
    static unsigned last_key;
    const gpsstate_t *g = &g_ui.g;
    if (!g_pick || dropped(g_pick)) return;
    unsigned key = 1;
    for (int i = 0; i < g->nsky; i++)
        if (g->sky[i].used) key = key * 131 + ((unsigned)g->sky[i].sys << 16 | (unsigned)g->sky[i].id);
    key = key * 131 + ((unsigned)g_pick_sys << 16 | (unsigned)g_pick_id);
    if (key == last_key) return;
    last_key = key;
    g_updating++;
    guint n = g_list_model_get_n_items(G_LIST_MODEL(g_pick_list));
    const char *first[] = { "Weakest signal", NULL };
    gtk_string_list_splice(g_pick_list, 0, n, first);
    int rows = 1, sel = 0;
    for (int i = 0; i < g->nsky && rows < 100; i++) {
        int chosen = g->sky[i].sys == g_pick_sys && g->sky[i].id == g_pick_id;
        if (!g->sky[i].used && !chosen) continue;
        char t[24];
        snprintf(t, sizeof t, "Satellite %c%d", g->sky[i].sys, g->sky[i].id);
        gtk_string_list_append(g_pick_list, t);
        g_pick_key[rows][0] = g->sky[i].sys;
        g_pick_key[rows][1] = g->sky[i].id;
        if (chosen) sel = rows;
        rows++;
    }
    if (!sel) g_pick_sys = 0;                    /* the chosen one has left the sky */
    gtk_drop_down_set_selected(GTK_DROP_DOWN(g_pick), (guint)sel);
    g_updating--;
}

static void on_pick(GObject *o, GParamSpec *ps, gpointer u)
{
    (void)ps; (void)u;
    if (g_updating) return;
    guint i = gtk_drop_down_get_selected(GTK_DROP_DOWN(o));
    g_pick_sys = i > 0 && i < 100 ? (char)g_pick_key[i][0] : 0;
    g_pick_id = i > 0 && i < 100 ? g_pick_key[i][1] : 0;
    charts_refresh();
}

static void xy_choose(int x, int y, int keep)
{
    if (x < 0 || x >= XY_COUNT || y < 0 || y >= XY_COUNT) return;
    g_xy_x = x;
    g_xy_y = y;
    g_updating++;
    gtk_drop_down_set_selected(GTK_DROP_DOWN(g_xsel), (guint)x);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(g_ysel), (guint)y);
    g_updating--;
    if (keep) { conf_set_str("x-axis", xy_values[x].key); conf_set_str("y-axis", xy_values[y].key); }
    charts_refresh();
}
static void on_axis(GObject *o, GParamSpec *ps, gpointer u)
{
    (void)o; (void)ps; (void)u;
    if (!g_updating) xy_choose((int)gtk_drop_down_get_selected(GTK_DROP_DOWN(g_xsel)), (int)gtk_drop_down_get_selected(GTK_DROP_DOWN(g_ysel)), 1);
}
static void on_swap(GtkButton *b, gpointer u) { (void)b; (void)u; xy_choose(g_xy_y, g_xy_x, 1); }

/* ---- the device list (Home) ---- */

static void devices_shown(void)
{
    devinfo_t d[16];
    int n;
    char cur[64];
    g_mutex_lock(&g_cs);
    memcpy(d, g_devs, sizeof d);
    n = g_ndev;
    snprintf(cur, sizeof cur, "%s", g_serial);
    g_mutex_unlock(&g_cs);
    g_updating++;
    guint had = g_list_model_get_n_items(G_LIST_MODEL(g_device_list));
    gtk_string_list_splice(g_device_list, 0, had, NULL);
    int sel = 0;
    for (int i = 0; i < n; i++) {
        gtk_string_list_append(g_device_list, d[i].serial);
        if (!strcmp(d[i].serial, cur)) sel = i;
    }
    if (!n) gtk_string_list_append(g_device_list, "(none found)");
    gtk_drop_down_set_selected(GTK_DROP_DOWN(g_device), (guint)sel);
    g_updating--;
    char now[64] = "";
    if (n) snprintf(now, sizeof now, "%s", d[sel].serial);
    static int first = 1;
    g_mutex_lock(&g_cs);
    int changed = strcmp(now, g_serial) != 0;
    if (changed && now[0] && g_serial[0]) alert_reset();
    snprintf(g_serial, sizeof g_serial, "%s", now);
    g_mutex_unlock(&g_cs);
    if (changed && !first) plat_atomic_xchg(&g_reconnect, 1);    /* the first list only names the device already opened */
    first = 0;
}

static void on_refresh(GtkButton *b, gpointer u)
{
    (void)b; (void)u;
    plat_atomic_xchg(&g_enum_req, 1);
    g_mutex_lock(&g_cs);
    g_cond_signal(&g_job_cond);
    g_mutex_unlock(&g_cs);
}

static void on_device(GObject *o, GParamSpec *ps, gpointer u)
{
    (void)ps; (void)u;
    if (g_updating) return;
    guint i = gtk_drop_down_get_selected(GTK_DROP_DOWN(o));
    g_mutex_lock(&g_cs);
    int ok = (int)i < g_ndev;
    if (ok) snprintf(g_serial, sizeof g_serial, "%s", g_devs[i].serial);
    g_mutex_unlock(&g_cs);
    if (!ok) return;
    alert_reset();
    plat_atomic_xchg(&g_reconnect, 1);
}

/* ---- Settings ---- */

static void on_theme(GObject *o, GParamSpec *ps, gpointer u)
{
    (void)ps; (void)u;
    if (g_updating) return;
    guint i = gtk_drop_down_get_selected(GTK_DROP_DOWN(o));
    if (i > THEME_BLACK) return;
    g_theme = (int)i;
    g_theme_run = -1;
    conf_set_str("theme", theme_keys[i]);
    theme_apply();
}

static void on_sound(GtkCheckButton *b, gpointer u) { (void)u; if (!g_updating) conf_set_int("alert-sound", gtk_check_button_get_active(b)); }

static void on_ntp_delay(GtkSpinButton *s, gpointer u)
{
    (void)u;
    if (g_updating) return;
    conf_set_int("ntp-delay", gtk_spin_button_get_value_as_int(s));
    ntp_delay_shown();
}

static void on_keep(GtkCheckButton *b, gpointer u)
{
    (void)u;
    if (g_updating) return;
    g_keep_hist = gtk_check_button_get_active(b);
    conf_set_int("keep-history", g_keep_hist);
    if (g_keep_hist && g_hist_unread && g_hist_owner) {
        hist_load();                             /* the file first, or the next line would write over it */
        if (g_hist_note[0]) term_text(TK_ERR, g_hist_note);
        charts_refresh();
    }
    hist_save();
    conf_note();
}

static void nav_rows(void);
static void on_ntp_menu(GtkCheckButton *b, gpointer u)
{
    (void)u;
    if (g_updating) return;
    g_ntp_menu = gtk_check_button_get_active(b);
    conf_set_int("ntp-menu", g_ntp_menu);
    if (!g_ntp_menu && g_ntp.up) ntp_switch(0, 1);      /* hiding the page also stops the server */
    nav_rows();
}

static void clear_hist_done(GObject *src, GAsyncResult *res, gpointer p)
{
    (void)p;
    if (gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(src), res, NULL) == 1) { hist_clear_all(); event_add("clear", "saved history cleared"); charts_refresh(); }
}
static void on_clear_hist(GtkButton *b, gpointer u)
{
    (void)b; (void)u;
    if (g_hist_service) {
        message("Clear saved history", "The graphs show the history of the background service, which keeps it in its own folder. To delete "
                "it, stop the service and delete its history.bin.");
        return;
    }
    GtkAlertDialog *d = gtk_alert_dialog_new("Delete the saved history and clear the graphs?");
    gtk_alert_dialog_set_detail(d, "This cannot be undone.");
    static const char *const buttons[] = { "Cancel", "Delete", NULL };
    gtk_alert_dialog_set_buttons(d, buttons);
    gtk_alert_dialog_set_cancel_button(d, 0);
    gtk_alert_dialog_set_default_button(d, 0);
    gtk_alert_dialog_choose(d, GTK_WINDOW(g_win), NULL, clear_hist_done, NULL);
    g_object_unref(d);
}

#if !WIN_BUILD
static GtkWidget *g_autostart;
/* Start with the desktop: the XDG autostart entry (~/.config/autostart), the Pi's and GNOME's way. */
static void autostart_path(char *t, size_t n)
{
    char *p = g_build_filename(g_get_user_config_dir(), "autostart", APP_ID ".desktop", NULL);
    snprintf(t, n, "%s", p);
    g_free(p);
}

static void on_autostart(GtkCheckButton *b, gpointer u)
{
    (void)u;
    if (g_updating) return;
    char path[1024];
    autostart_path(path, sizeof path);
    int ok = 1;
    if (gtk_check_button_get_active(b)) {
        char *dir = g_path_get_dirname(path);
        g_mkdir_with_parents(dir, 0700);
        g_free(dir);
        const char *exe = g_file_test("/proc/self/exe", G_FILE_TEST_EXISTS) ? g_file_read_link("/proc/self/exe", NULL) : NULL;
        char *text = g_strdup_printf("[Desktop Entry]\nType=Application\nName=" APP_NAME "\nExec=\"%s\"\nIcon=" APP_ID "\n"
                                     "X-GNOME-Autostart-enabled=true\nComment=Started with the desktop by " APP_NAME "\n",
                                     exe ? exe : "lbe-mini-gpsdo-control-gtk");
        ok = g_file_set_contents(path, text, -1, NULL);
        g_free(text);
        g_free((char *)exe);
    } else if (g_file_test(path, G_FILE_TEST_EXISTS)) ok = g_remove(path) == 0;
    if (!ok) message("Start with the desktop", "The autostart entry could not be changed.");
    g_updating++;
    gtk_check_button_set_active(b, g_file_test(path, G_FILE_TEST_EXISTS));     /* what took */
    g_updating--;
}
#endif

/* ------------------------------------------------------------------ */
/* Pages                                                                */
/* ------------------------------------------------------------------ */

static GtkWidget *mklabel(const char *s, int dim)
{
    GtkWidget *l = gtk_label_new(s);
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    if (dim) gtk_widget_add_css_class(l, "dim");
    return l;
}

/* A wrapped note in small dim text, at most w wide. */
static GtkWidget *note(const char *s, int w)
{
    GtkWidget *l = mklabel(s, 1);
    gtk_widget_add_css_class(l, "small");
    gtk_label_set_wrap(GTK_LABEL(l), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(l), w / 7);
    gtk_widget_set_size_request(l, w, -1);
    gtk_widget_set_halign(l, GTK_ALIGN_START);
    return l;
}

static GtkWidget *vbox(int gap) { return gtk_box_new(GTK_ORIENTATION_VERTICAL, gap); }
static GtkWidget *hbox(int gap) { return gtk_box_new(GTK_ORIENTATION_HORIZONTAL, gap); }
static void add(GtkWidget *box, GtkWidget *w) { gtk_box_append(GTK_BOX(box), w); }

/* Tests find the controls by these names (GPSDO_GTK_LAYOUT). */
static void name(GtkWidget *w, const char *n)
{
    char t[80];
    snprintf(t, sizeof t, "t-%s", n);
    gtk_widget_set_name(w, t);
}

static GtkWidget *button(const char *s, GCallback cb, gpointer data)
{
    GtkWidget *b = gtk_button_new_with_label(s);
    g_signal_connect(b, "clicked", cb, data);
    return b;
}

static GtkWidget *check(const char *s, int on, GCallback cb, gpointer data)
{
    GtkWidget *c = gtk_check_button_new_with_label(s);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(c), on);
    g_signal_connect(c, "toggled", cb, data);
    return c;
}

static GtkWidget *entry(const char *text, int width, GCallback changed, gpointer data)
{
    GtkWidget *e = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(e), text ? text : "");
    gtk_widget_set_size_request(e, width, -1);
    if (changed) g_signal_connect(e, "changed", changed, data);
    return e;
}

static GtkWidget *dropdown(const char *const *names, guint sel, GCallback cb, gpointer data)
{
    GtkWidget *d = gtk_drop_down_new_from_strings(names);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(d), sel);
    if (cb) g_signal_connect(d, "notify::selected", cb, data);
    gtk_widget_set_valign(d, GTK_ALIGN_CENTER);
    return d;
}

static GtkWidget *chart_area(int page)
{
    GtkWidget *a = gtk_drawing_area_new();
    gtk_widget_set_hexpand(a, TRUE);
    gtk_widget_set_vexpand(a, TRUE);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(a), chart_draw, GINT_TO_POINTER(page), NULL);
    GtkGesture *gc = gtk_gesture_click_new();
    g_signal_connect(gc, page == PG_DASH ? "released" : "pressed", G_CALLBACK(chart_click), GINT_TO_POINTER(page));
    gtk_widget_add_controller(a, GTK_EVENT_CONTROLLER(gc));
    if (page == PG_DASH) gtk_widget_set_cursor_from_name(a, "pointer");
    char t[40];
    snprintf(t, sizeof t, "chart-%s", pages[page].key);
    name(a, t);
    g_area[page] = a;
    return a;
}

/* The toolbar of Dashboard, Satellites, History, Stability and X-Y plot: one time range for all, and the exports. */
static GtkWidget *range_row(int exports)
{
    GtkWidget *row = hbox(6);
    const char *names[RANGE_COUNT + 1];
    for (int i = 0; i < RANGE_COUNT; i++) names[i] = ranges[i].name;
    names[RANGE_COUNT] = NULL;
    GtkWidget *dd = dropdown(names, (guint)g_range, G_CALLBACK(on_range), NULL);
    say_name(dd, "Time range");
    if (g_nrange < 8) g_range_dd[g_nrange++] = dd;
    add(row, mklabel("Time range", 0));
    add(row, dd);
    if (exports) {
        GtkWidget *c = button("Export CSV...", G_CALLBACK(on_export), GINT_TO_POINTER(0));
        GtkWidget *p = button("Export PDF...", G_CALLBACK(on_export), GINT_TO_POINTER(1));
        gtk_widget_set_margin_start(c, 8);
        add(row, c);
        add(row, p);
        if (g_nrange == 3) { name(c, "export-csv"); name(p, "export-pdf"); }    /* History's */
    }
    return row;
}

static GtkWidget *page_box(void)
{
    GtkWidget *b = vbox(10);
    gtk_widget_add_css_class(b, "page");
    return b;
}

/* A toolbar and the Enlarge button at its right end. */
static GtkWidget *with_enlarge(GtkWidget *row)
{
    GtkWidget *sp = hbox(0);
    gtk_widget_set_hexpand(sp, TRUE);
    add(row, sp);
    GtkWidget *b = button("Enlarge", G_CALLBACK(on_enlarge), NULL);
    gtk_widget_set_tooltip_text(b, "Open this chart in its own window (Esc closes it, F11 fills the screen)");
    add(row, b);
    return row;
}

static GtkWidget *page_home(void)
{
    GtkWidget *p = page_box();
    gtk_widget_add_css_class(p, "home");
    GtkWidget *dev = hbox(8);
    g_device_list = gtk_string_list_new(NULL);
    g_device = gtk_drop_down_new(G_LIST_MODEL(g_device_list), NULL);
    gtk_widget_set_size_request(g_device, 200, -1);
    g_signal_connect(g_device, "notify::selected", G_CALLBACK(on_device), NULL);
    say_name(g_device, "Device");
    name(g_device, "device");
    GtkWidget *rf = button("Refresh", G_CALLBACK(on_refresh), NULL);
    name(rf, "refresh");
    add(dev, mklabel("Device", 0));
    add(dev, g_device);
    add(dev, rf);
    add(p, dev);
    g_conn = mklabel("", 0);
    name(g_conn, "connection");
    gtk_label_set_wrap(GTK_LABEL(g_conn), TRUE);
    add(p, g_conn);
    GtkWidget *fr = gtk_frame_new("GPS and PLL status");
    gtk_widget_set_size_request(fr, 640, -1);
    gtk_widget_set_halign(fr, GTK_ALIGN_START);
    GtkWidget *in = vbox(14);
    gtk_widget_set_margin_start(in, 14); gtk_widget_set_margin_end(in, 14);
    gtk_widget_set_margin_top(in, 10); gtk_widget_set_margin_bottom(in, 14);
    GtkWidget *row = hbox(10);
    g_gps = gtk_label_new("-"); g_pll = gtk_label_new("-"); g_loss = mklabel("", 0);
    gtk_widget_add_css_class(g_gps, "pill"); gtk_widget_add_css_class(g_pll, "pill");
    add(row, mklabel("GPS", 0)); add(row, g_gps);
    GtkWidget *sp = mklabel("PLL", 0);
    gtk_widget_set_margin_start(sp, 14);
    add(row, sp); add(row, g_pll);
    gtk_widget_set_margin_start(g_loss, 18);
    add(row, g_loss);
    add(in, row);
    GtkWidget *grid = hbox(12);
    add(grid, mklabel("Fix\nUTC time\nPosition\nReceiver clock\nSatellites", 1));
    g_info = mklabel("-\n-\n-\n-\n-", 0);
    name(g_info, "fix-lines");
    add(grid, g_info);
    add(in, grid);
    add(in, times_box(gtk_widget_get_first_child(grid)));
    gtk_frame_set_child(GTK_FRAME(fr), in);
    add(p, fr);
    g_curplan[0] = mklabel("", 0);
    gtk_widget_add_css_class(g_curplan[0], "mono");
    gtk_widget_set_margin_start(g_curplan[0], 14);
    add(p, g_curplan[0]);
    return p;
}

static GtkWidget *page_chart(int page)
{
    GtkWidget *p = page_box();
    if (page == PG_DASH || page == PG_STAB) add(p, with_enlarge(range_row(1)));
    if (page == PG_HIST) {
        GtkWidget *row = range_row(1);
        g_record = button("Record log...", G_CALLBACK(on_record), NULL);
        name(g_record, "record");
        gtk_widget_set_margin_start(g_record, 8);
        g_rec_label = mklabel("", 0);
        add(row, g_record);
        add(row, g_rec_label);
        add(p, with_enlarge(row));
    }
    if (page == PG_SATS) {
        GtkWidget *row = range_row(1);
        add(row, ant_switch());
        g_bynet = check("Colour by network", g_by_net, G_CALLBACK(on_sky_option), "by-network");
        add(row, g_bynet);
        add(p, with_enlarge(row));
    }
    if (page == PG_XY) {
        add(p, with_enlarge(range_row(1)));
        GtkWidget *row = hbox(8);
        const char *names[XY_COUNT + 1];
        for (int i = 0; i < XY_COUNT; i++) names[i] = xy_values[i].name;
        names[XY_COUNT] = NULL;
        g_xsel = dropdown(names, (guint)g_xy_x, G_CALLBACK(on_axis), NULL);
        g_ysel = dropdown(names, (guint)g_xy_y, G_CALLBACK(on_axis), NULL);
        say_name(g_xsel, "X axis");
        name(g_xsel, "x-axis");
        say_name(g_ysel, "Y axis");
        name(g_ysel, "y-axis");
        GtkWidget *sw = button("Swap X and Y", G_CALLBACK(on_swap), NULL);
        name(sw, "swap");
        add(row, mklabel("X", 0)); add(row, g_xsel);
        GtkWidget *yl = mklabel("Y", 0);
        gtk_widget_set_margin_start(yl, 12);
        add(row, yl); add(row, g_ysel);
        gtk_widget_set_margin_start(sw, 12);
        add(row, sw);
        add(p, row);
    }
    if (page == PG_SKY) {
        GtkWidget *row = hbox(8);
        g_mask_entry = entry("", 170, G_CALLBACK(on_mask), NULL);
        say_name(g_mask_entry, "Horizon mask");
        name(g_mask_entry, "mask");
        add(row, mklabel("Mask", 0));
        add(row, g_mask_entry);
        g_trails = check("Show trails", g_show_trails, G_CALLBACK(on_sky_option), "sky-trails");
        g_heat = check("Heat map", g_sky_heat, G_CALLBACK(on_sky_option), "sky-heat");
        g_estimate = check("Sky estimate", g_sky_estimate, G_CALLBACK(on_sky_option), "sky-estimate");
        add(row, g_trails);
        add(row, g_heat);
        add(row, g_estimate);
        add(row, button("Clear trails", G_CALLBACK(on_clear_trails), NULL));
        add(p, with_enlarge(row));
        g_mask_note = mklabel(MASK_HINT, 1);
        gtk_widget_add_css_class(g_mask_note, "small");
        gtk_widget_set_margin_start(g_mask_note, 44);
        add(p, g_mask_note);
    }
    if (page == PG_POS) {
        GtkWidget *row = hbox(8);
        g_ref_entry = entry("", 180, G_CALLBACK(on_ref), NULL);
        say_name(g_ref_entry, "Reference position");
        name(g_ref_entry, "reference");
        add(row, mklabel("Reference", 0));
        add(row, g_ref_entry);
        add(row, button("Clear points", G_CALLBACK(on_clear_pos), NULL));
        static const char *const styles[] = { "Heat map", "Dots", NULL };
        g_style = dropdown(styles, g_pos_heat ? 0 : 1, G_CALLBACK(on_style), NULL);
        say_name(g_style, "Show the fixes as");
        name(g_style, "style");
        add(row, g_style);
        g_pick_list = gtk_string_list_new((const char *const[]){ "Weakest signal", NULL });
        g_pick = gtk_drop_down_new(G_LIST_MODEL(g_pick_list), NULL);
        gtk_widget_set_size_request(g_pick, 150, -1);
        say_name(g_pick, "Satellite for the error direction");
        g_signal_connect(g_pick, "notify::selected", G_CALLBACK(on_pick), NULL);
        add(row, g_pick);
        add(p, with_enlarge(row));
        g_ref_note = mklabel(REF_HINT, 1);
        gtk_widget_add_css_class(g_ref_note, "small");
        gtk_widget_set_margin_start(g_ref_note, 76);
        add(p, g_ref_note);
        add(p, survey_row());
    }
    add(p, page == PG_SATS ? ant_beside(chart_area(page)) : chart_area(page));
    return p;
}

static GtkWidget *page_freq(void)
{
    GtkWidget *p = page_box();
    GtkWidget *top = hbox(12);
    GtkWidget *left = vbox(8);
    gtk_widget_set_size_request(left, 450, -1);
    GtkWidget *fo = gtk_frame_new("Output (dBm: Leo Bodnar's figures at 10 MHz)"), *ro = hbox(10);
    gtk_widget_set_margin_start(ro, 14); gtk_widget_set_margin_end(ro, 14);
    gtk_widget_set_margin_top(ro, 6); gtk_widget_set_margin_bottom(ro, 10);
    g_output = check("Output on", 0, G_CALLBACK(on_output), NULL);
    name(g_output, "output");
    char d[4][40];
    const char *dn[5];
    for (int i = 0; i < 4; i++) { snprintf(d[i], sizeof d[i], "%d mA %+.1f dBm", drive_ma[i], drive_dbm[i]); dn[i] = d[i]; }
    dn[4] = NULL;
    g_drive = dropdown(dn, 3, G_CALLBACK(on_drive), NULL);
    say_name(g_drive, "Drive");
    name(g_drive, "drive");
    g_blink = check("Blink LED", 0, G_CALLBACK(on_blink), NULL);
    add(ro, g_output);
    add(ro, mklabel("Drive", 0));
    add(ro, g_drive);
    add(ro, g_blink);
    gtk_frame_set_child(GTK_FRAME(fo), ro);
    add(left, fo);

    GtkWidget *ff = gtk_frame_new("Frequency plan"), *fv = vbox(8);
    gtk_widget_set_margin_start(fv, 14); gtk_widget_set_margin_end(fv, 14);
    gtk_widget_set_margin_top(fv, 6); gtk_widget_set_margin_bottom(fv, 12);
    GtkWidget *r1 = hbox(8);
    g_freq = entry("10M", 120, NULL, NULL);
    say_name(g_freq, "Frequency");
    name(g_freq, "freq");
    g_signal_connect(g_freq, "activate", G_CALLBACK(on_calc), NULL);
    g_calc = button("Calculate", G_CALLBACK(on_calc), NULL);
    g_write = button("Write to device", G_CALLBACK(on_write), NULL);
    name(g_calc, "calculate");
    name(g_write, "write");
    add(r1, mklabel("Frequency", 0));
    add(r1, g_freq);
    add(r1, g_calc);
    add(r1, g_write);
    add(r1, plans_button());
    add(fv, r1);
    g_curplan[1] = mklabel("", 0);
    g_preview = mklabel("Preview\n  Enter a frequency such as 10M, 28.8M\n  or 1000.5, or a period such as 100us,\n  and press Calculate.\n", 0);
    gtk_widget_add_css_class(g_curplan[1], "mono");
    gtk_widget_add_css_class(g_preview, "mono");
    name(g_curplan[1], "plan-running");
    name(g_preview, "preview");
    add(fv, g_curplan[1]);
    add(fv, g_preview);
    GtkWidget *r2 = hbox(4);
    add(r2, mklabel("Presets", 0));
    for (int i = 0; i < PRESET_COUNT; i++) {
        GtkWidget *b = button(presets[i].label, G_CALLBACK(on_preset), GINT_TO_POINTER(i));
        gtk_widget_set_tooltip_text(b, presets[i].use);
        add(r2, b);
    }
    add(fv, r2);
    GtkWidget *r3 = hbox(8);
    g_factory = button("Factory defaults", G_CALLBACK(on_factory), NULL);
    g_save = button("Save profile...", G_CALLBACK(on_profile), GINT_TO_POINTER(1));
    g_load = button("Load profile...", G_CALLBACK(on_profile), NULL);
    name(g_factory, "factory");
    name(g_save, "save-profile");
    name(g_load, "load-profile");
    add(r3, g_factory);
    add(r3, g_save);
    add(r3, g_load);
    add(fv, r3);
    gtk_frame_set_child(GTK_FRAME(ff), fv);
    add(left, ff);
    add(top, left);
    add(top, favs_box());
    add(p, top);
    add(p, result_label());
    g_term_slot[0] = vbox(0);
    gtk_widget_set_vexpand(g_term_slot[0], TRUE);
    add(p, g_term_slot[0]);
    return p;
}

static GtkWidget *terminal_box(void)
{
    GtkWidget *b = vbox(6);
    gtk_widget_set_vexpand(b, TRUE);
    GtkWidget *hint = mklabel("Terminal: type any lbe-mini-gpsdo-control-cli command (Command list or help shows them). "
                              "The device controls run their commands here too.", 0);
    gtk_label_set_wrap(GTK_LABEL(hint), TRUE);
    add(b, hint);
    g_term_hint = hint;
    g_term_view = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(g_term_view), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(g_term_view), TRUE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(g_term_view), GTK_WRAP_CHAR);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(g_term_view), 6);
    say_name(g_term_view, "Terminal");
    name(g_term_view, "terminal-text");
    gtk_widget_add_css_class(g_term_view, "term");
    gtk_widget_add_css_class(g_term_view, "mono");
    g_term_buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(g_term_view));
    gtk_text_buffer_create_tag(g_term_buf, "text", "foreground", "#cccccc", NULL);
    gtk_text_buffer_create_tag(g_term_buf, "red", "foreground", "#f05a64", NULL);
    gtk_text_buffer_create_tag(g_term_buf, "green", "foreground", "#28d23c", NULL);
    gtk_text_buffer_create_tag(g_term_buf, "cyan", "foreground", "#61d6d6", NULL);
    gtk_text_buffer_create_tag(g_term_buf, "dim", "foreground", "#909090", NULL);
    GtkTextIter end;
    gtk_text_buffer_get_end_iter(g_term_buf, &end);
    gtk_text_buffer_create_mark(g_term_buf, "end", &end, FALSE);
    GtkWidget *sc = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sc), g_term_view);
    gtk_widget_set_vexpand(sc, TRUE);
    add(b, sc);
    g_term_sc = sc;
    GtkWidget *row = hbox(6);
    GtkWidget *prompt = mklabel("lbe-mini-gpsdo-control-cli>", 0);
    gtk_widget_add_css_class(prompt, "mono");
    g_input = gtk_entry_new();
    gtk_widget_set_hexpand(g_input, TRUE);
    gtk_entry_set_max_length(GTK_ENTRY(g_input), INPUT_MAX + 11);
    gtk_widget_add_css_class(g_input, "mono");
    say_name(g_input, "Command");
    name(g_input, "input");
    g_signal_connect(g_input, "activate", G_CALLBACK(on_run), NULL);
    GtkEventController *k = gtk_event_controller_key_new();
    g_signal_connect(k, "key-pressed", G_CALLBACK(input_key), NULL);
    gtk_widget_add_controller(g_input, k);
    g_stop_btn = button("Stop", G_CALLBACK(on_stop), NULL);
    gtk_widget_set_sensitive(g_stop_btn, FALSE);
    add(row, prompt);
    add(row, g_input);
    add(row, button("Run", G_CALLBACK(on_run), NULL));
    add(row, g_stop_btn);
    add(row, button("Command list", G_CALLBACK(on_cmd), "--help"));
    add(b, row);
    return b;
}

static GtkWidget *page_term(void)
{
    GtkWidget *p = page_box();
    g_term_slot[1] = vbox(0);
    gtk_widget_set_vexpand(g_term_slot[1], TRUE);
    add(p, g_term_slot[1]);
    return p;
}

static void show_page(int page);
static void charts_refresh(void);
#include "gtk-touch.c"                    /* the layout for a small touch screen */

/* A row of the settings grid: its name on the left, its controls on the right. */
static int set_row(GtkWidget *grid, int y, const char *what, GtkWidget *w)
{
    if (what) gtk_grid_attach(GTK_GRID(grid), mklabel(what, 0), 0, y, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), w, 1, y, 1, 1);
    return y + 1;
}

/* The text under the settings: where they and the history are kept. */
static void conf_note(void)
{
    char t[4000], where[1300];
    if (!g_conf_note) return;
    if (g_hist_service) snprintf(where, sizeof where, "The history shown is the background service's, which saves it; this app saves none meanwhile.");
    else snprintf(where, sizeof where, "History is saved in %s, with the average position of your fixes%s.",
                  g_hist_dir[0] ? g_hist_dir : "your data folder (not for the simulator, unless --history-dir is given)",
                  !g_hist_dir[0] ? "" : !g_keep_hist ? " (not while \"Keep history\" is off)" : g_hist_readonly ? " (not in this run: the file there could not be read, and is left as it is)" :
                  g_hist_owner ? "" : " (read only: another program writes it)");
    snprintf(t, sizeof t, "These choices are remembered, in %s. Alert sound rings the desktop's bell when an alert is raised: "
             "the GPS signal, fix, PLL lock or connection is lost; while the window is not in front, alerts also show as "
             "desktop notifications. There is no notification-area icon: to keep the device watched with the window closed, "
             "run the background service (lbe-mini-gpsdo-control-cli serve); this app then shows the service's live data and "
             "history. %s The NTP server is experimental and unsupported: "
             "it is not a replacement for a real time server; on the Pi, chrony serves time from the service.",
             g_conf_path, where);
    set_label(g_conf_note, t);
}

static GtkWidget *page_settings(void)
{
    GtkWidget *in, *p = scroll_page(&in);
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 12);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 14);
    g_theme_dd = dropdown(theme_names, (guint)(g_theme_run >= 0 ? g_theme_run : g_theme), G_CALLBACK(on_theme), NULL);
    say_name(g_theme_dd, "Appearance");
    name(g_theme_dd, "theme");
    gtk_widget_set_halign(g_theme_dd, GTK_ALIGN_START);
    g_sound = check("Alert sound", conf_int("alert-sound", 0), G_CALLBACK(on_sound), NULL);
    name(g_sound, "sound");
    g_ntp_delay = gtk_spin_button_new_with_range(-NTP_DELAY_MAX, NTP_DELAY_MAX, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(g_ntp_delay), ntp_saved_delay());
    g_signal_connect(g_ntp_delay, "value-changed", G_CALLBACK(on_ntp_delay), NULL);
    say_name(g_ntp_delay, "NTP correction in ms");
    name(g_ntp_delay, "ntp-delay");
    GtkWidget *ntp = hbox(8);
    add(ntp, g_ntp_delay);
    add(ntp, mklabel("ms, added by a typed ntp command unless it gives --delay, and by the NTP server page", 1));
    GtkWidget *hist = vbox(8);
    g_keep_btn = check("Keep history for up to 5 years on this computer", g_keep_hist, G_CALLBACK(on_keep), NULL);
    name(g_keep_btn, "keep-history");
    add(hist, g_keep_btn);
    GtkWidget *hr = hbox(8);
    GtkWidget *clear = button("Clear saved history...", G_CALLBACK(on_clear_hist), NULL);
    name(clear, "clear-history");
    add(hr, clear);
    GtkWidget *rr = range_row(0);
    gtk_widget_set_margin_start(rr, 16);
    add(hr, rr);
    add(hist, hr);
    g_ntp_menu_btn = check("Show the NTP server page (experimental, unsupported)", g_ntp_menu, G_CALLBACK(on_ntp_menu), NULL);
    name(g_ntp_menu_btn, "ntp-menu");
    int y = 0;
    y = set_row(grid, y, "Appearance", g_theme_dd);
    y = set_row(grid, y, "Touch layout", touch_rows());
    y = set_row(grid, y, NULL, g_sound);
    y = set_row(grid, y, "NTP correction", ntp);
#if !WIN_BUILD
    char path[1024];
    autostart_path(path, sizeof path);
    g_autostart = check("Start with the desktop (an autostart entry in ~/.config/autostart)", g_file_test(path, G_FILE_TEST_EXISTS),
                        G_CALLBACK(on_autostart), NULL);
    name(g_autostart, "autostart");
    y = set_row(grid, y, "Running", g_autostart);
#endif
    y = set_row(grid, y, "History", hist);
    y = switches_rows(grid, y);
    set_row(grid, y, "Experimental", g_ntp_menu_btn);
    add(in, grid);
    g_conf_note = mklabel("", 1);
    conf_note();
    name(g_conf_note, "conf-note");
    gtk_label_set_wrap(GTK_LABEL(g_conf_note), TRUE);
    gtk_label_set_selectable(GTK_LABEL(g_conf_note), TRUE);
    gtk_widget_set_size_request(g_conf_note, 600, -1);
    gtk_widget_set_halign(g_conf_note, GTK_ALIGN_START);
    gtk_widget_set_margin_top(g_conf_note, 16);
    add(in, g_conf_note);
    return p;
}

#include "gtk-cards.c"                    /* Help and About */

/* ------------------------------------------------------------------ */
/* The menu                                                             */
/* ------------------------------------------------------------------ */

static void nav_rows(void)
{
    gtk_widget_set_visible(g_nav_row[PG_NTP], g_ntp_menu);
    tnav_place();
    if (!g_ntp_menu && g_page == PG_NTP) show_page(PG_SETTINGS);
}

/* With larger text the menu scrolls: the row of the page that is shown must be in view, also after a start with --page. */
static gboolean nav_seen(gpointer adj)
{
    graphene_rect_t r;
    if (!g_closed && g_page >= 0 && gtk_widget_compute_bounds(g_nav_row[g_page], g_nav_box, &r))
        gtk_adjustment_clamp_page(adj, r.origin.y, r.origin.y + r.size.height);
    return G_SOURCE_REMOVE;
}
static void on_nav_size(GtkAdjustment *a, gpointer u) { (void)u; g_idle_add(nav_seen, a); }      /* not while GTK lays it out */

static void show_page(int page)
{
    if (page < 0 || page >= PG_COUNT) return;
    if (page == PG_NTP && !g_ntp_menu) { g_ntp_menu = 1; nav_rows(); }       /* asked for: shown for this run */
    g_page = page;
    gtk_stack_set_visible_child_name(GTK_STACK(g_stack), pages[page].key);
    gtk_label_set_text(GTK_LABEL(g_title), pages[page].name);
    int slot = page == PG_FREQ ? 0 : 1;              /* the one terminal: under Frequency, or a page of its own */
    GtkWidget *parent = gtk_widget_get_parent(g_term_box);
    if (parent != g_term_slot[slot]) {
        g_object_ref(g_term_box);
        if (parent) gtk_box_remove(GTK_BOX(parent), g_term_box);
        add(g_term_slot[slot], g_term_box);
        g_object_unref(g_term_box);
    }
    int lower = page >= PG_HELP;
    GtkListBoxRow *row = GTK_LIST_BOX_ROW(g_nav_row[page]);
    if (gtk_list_box_get_selected_row(GTK_LIST_BOX(g_nav[lower])) != row) gtk_list_box_select_row(GTK_LIST_BOX(g_nav[lower]), row);
    gtk_list_box_unselect_all(GTK_LIST_BOX(g_nav[!lower]));
    tnav_shown();
    if (g_touch) gtk_adjustment_set_value(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(g_page_sc)), 0);
    if (page == PG_TERM && !g_touch) gtk_widget_grab_focus(g_input);       /* a finger: the keyboard comes when the box is touched */
    if (page == PG_HELP || page == PG_ABOUT) card_top(page);
    if (page == PG_EVENTS) events_look(0);
    charts_refresh();
}

static void on_nav(GtkListBox *b, GtkListBoxRow *row, gpointer u)
{
    (void)b; (void)u;
    if (!row) return;
    int page = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "page"));
    if (page != g_page) show_page(page);
}

/* ------------------------------------------------------------------ */
/* Where the controls are, for the tests (GPSDO_GTK_LAYOUT=FILE)        */
/* ------------------------------------------------------------------ */

static void layout_walk(GtkWidget *w, GtkWidget *top, FILE *f)
{
    const char *n = gtk_widget_get_name(w);
    graphene_rect_t r;
    if (n && !strncmp(n, "t-", 2) && gtk_widget_is_drawable(w) && gtk_widget_compute_bounds(w, top, &r))
    {
        char text[4000] = "";             /* a label's or a box's text, on one line, after a | */
        const char *s = GTK_IS_LABEL(w) ? gtk_label_get_text(GTK_LABEL(w)) : GTK_IS_EDITABLE(w) ? gtk_editable_get_text(GTK_EDITABLE(w))
                      : GTK_IS_CHECK_BUTTON(w) ? (gtk_check_button_get_active(GTK_CHECK_BUTTON(w)) ? "on" : "off")
                      : GTK_IS_DROP_DOWN(w) ? "" : GTK_IS_BUTTON(w) ? gtk_button_get_label(GTK_BUTTON(w)) : "";
        if (GTK_IS_DROP_DOWN(w)) snprintf(text, sizeof text, "%u", gtk_drop_down_get_selected(GTK_DROP_DOWN(w)));
        else if (GTK_IS_TEXT_VIEW(w)) {   /* the end of it */
            GtkTextIter a, b;
            GtkTextBuffer *tb = gtk_text_view_get_buffer(GTK_TEXT_VIEW(w));
            gtk_text_buffer_get_end_iter(tb, &b);
            gtk_text_buffer_get_iter_at_offset(tb, &a, MAX(0, gtk_text_buffer_get_char_count(tb) - 3000));
            char *v = gtk_text_buffer_get_text(tb, &a, &b, FALSE);
            snprintf(text, sizeof text, "%s", v);
            g_free(v);
        }
        else snprintf(text, sizeof text, "%s", s ? s : "");
        for (char *c = text; *c; c++) if (*c == '\n' || *c == '\r') *c = ' ';
        fprintf(f, "%s %.0f %.0f %.0f %.0f | %s\n", n + 2, r.origin.x, r.origin.y, r.size.width, r.size.height, text);
    }
    for (GtkWidget *c = gtk_widget_get_first_child(w); c; c = gtk_widget_get_next_sibling(c)) layout_walk(c, top, f);
}

/* What a screen reader is told about each control on the page: its kind, its own name if it has one, and the text it
   shows. Only with GTK_A11Y=test, which makes GTK keep the names on every system. */
static void layout_said(GtkWidget *w, FILE *f)
{
    if (!gtk_widget_get_mapped(w)) return;
    int box = GTK_IS_EDITABLE(w) && !GTK_IS_TEXT(w), text = GTK_IS_CHECK_BUTTON(w) || (GTK_IS_BUTTON(w) && gtk_button_get_label(GTK_BUTTON(w)));
    if (box || text || GTK_IS_BUTTON(w) || GTK_IS_DROP_DOWN(w) || GTK_IS_LIST_BOX(w) || GTK_IS_TEXT_VIEW(w) || GTK_IS_COLUMN_VIEW(w)) {
        char *said = !gtk_test_accessible_has_property(GTK_ACCESSIBLE(w), GTK_ACCESSIBLE_PROPERTY_LABEL) ? NULL :
                     gtk_test_accessible_check_property(GTK_ACCESSIBLE(w), GTK_ACCESSIBLE_PROPERTY_LABEL, "", -1);
        fprintf(f, "said 0 0 0 0 | %s\t%s\t%s\t%s\n", G_OBJECT_TYPE_NAME(w), gtk_widget_get_name(w), said ? said : "",
                GTK_IS_CHECK_BUTTON(w) ? gtk_check_button_get_label(GTK_CHECK_BUTTON(w)) : text ? gtk_button_get_label(GTK_BUTTON(w)) : "");
        g_free(said);
        if (!GTK_IS_LIST_BOX(w)) return;          /* its parts belong to it */
    }
    for (GtkWidget *c = gtk_widget_get_first_child(w); c; c = gtk_widget_get_next_sibling(c)) layout_said(c, f);
}

static gboolean layout_dump(gpointer u)
{
    (void)u;
    if (g_closed || !g_layout_path) return G_SOURCE_REMOVE;
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.tmp", g_layout_path);
    FILE *f = fopen(tmp, "w");
    if (!f) return G_SOURCE_CONTINUE;
    double x = 0, y = 0;
    gtk_native_get_surface_transform(GTK_NATIVE(g_win), &x, &y);
    GdkSurface *s = gtk_native_get_surface(GTK_NATIVE(g_win));
    fprintf(f, "window %.0f %.0f %d page %s busy %ld\n", x, y, s ? gdk_surface_get_scale_factor(s) : 1,
            g_page >= 0 ? pages[g_page].key : "-", (long)g_busy);
    layout_walk(g_win, g_win, f);
    layout_dialog(f);
    if (!g_strcmp0(g_getenv("GTK_A11Y"), "test")) layout_said(g_dlg ? g_dlg : g_win, f);
    fprintf(f, "history 0 0 0 0 | via %c service %d writes %d seconds %u newest %u\n", g_ui.via ? g_ui.via : '-', g_hist_service,
            g_hist_owner, g_ring[0].n, hist_newest());
    fclose(f);
    g_rename(tmp, g_layout_path);
    return G_SOURCE_CONTINUE;
}

/* ------------------------------------------------------------------ */
/* Start and end                                                        */
/* ------------------------------------------------------------------ */

static struct {
    int page, theme, heat, estimate, by_net, w, h, nexec, window, with_pos;
    const char *freq, *range, *mask, *exec[16], *log, *hist_dir, *csv, *pdf, *ref, *x, *y, *plot, *nmea, *http, *ubx, *ntp;
    double demo;
} opt = { .page = -1, .theme = -1, .w = 1366, .h = 820 };

/* Everything that must stop before the device is closed: the servers, recording, the history; then the worker
   closes the device (the running command has ended, or the user chose to quit at once). */
static void shut_down(int abandon)
{
    if (g_closed) return;
    g_closed = 1;
    if (g_tick_id) { g_source_remove(g_tick_id); g_tick_id = 0; }
    servers_close();
    alerts_close();
    record_stop();
    tests_close();
    hist_save();
    sky_keep(g_hist_dir, g_keep_hist && sky_may(), 1);
    size_t n;
    BYTE *b = hist_pack(&n);
    if (b) hist_dump(".end", b, n);
    free(b);
    for (int v = 0; v < VIEW_COUNT; v++) if (g_pop[v]) gtk_window_destroy(GTK_WINDOW(g_pop[v]));
    plat_atomic_xchg(&g_abandon, abandon);
    plat_atomic_xchg(&g_quit, 1);
    g_mutex_lock(&g_cs);
    plat_atomic_xchg(&g_closing, 1);            /* also when the app ends without close_request(): */
    g_jtail = g_jhead;                          /* nothing new starts, and a running command is told to stop */
    plat_atomic_xchg(&g_stop, 1);
    g_cond_signal(&g_job_cond);
    g_mutex_unlock(&g_cs);
    if (g_worker) { g_thread_join(g_worker); g_worker = NULL; }   /* no command runs now; the clients get 2 s */
    event_add("stop", "app stopped");
}

static guint g_close_timer;
static gint64 g_close_from;
static int g_close_asked;

static void close_now_done(GObject *src, GAsyncResult *res, gpointer p)
{
    (void)p;
    if (gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(src), res, NULL) != 1 || !g_job_live) return;
    if (g_close_timer) { g_source_remove(g_close_timer); g_close_timer = 0; }
    fprintf(stderr, "lbe-mini-gpsdo-control-gtk: quit while \"%s\" was still running.\n", g_job_line);
    shut_down(1);
    gtk_window_destroy(GTK_WINDOW(g_win));
}

/* While closing: the window goes once the running command has ended. After 5 s it says so and offers to quit
   without waiting (the device is then left to the system to close, never closed under the command). */
static gboolean close_wait(gpointer u)
{
    (void)u;
    if (!g_job_live) {
        g_close_timer = 0;
        shut_down(0);
        gtk_window_destroy(GTK_WINDOW(g_win));
        return G_SOURCE_REMOVE;
    }
    if (!g_close_asked && !g_asking && g_get_monotonic_time() - g_close_from > 5 * G_TIME_SPAN_SECOND) {
        g_close_asked = 1;
        char t[800];
        snprintf(t, sizeof t, "\"%s\" has not ended 5 seconds after it was told to stop. The app closes the device only after "
                 "the command has ended, so it is waiting.\n\nQuit now to end the app at once: the system then releases the "
                 "device without the app closing it.", g_job_line);
        term_text(TK_ERR, "Closing: waiting for the running command to end before the device is closed.\n");
        set_label(g_status[0], "Closing: waiting for the running command to end");
        GtkAlertDialog *d = gtk_alert_dialog_new("A command is still running");
        gtk_alert_dialog_set_detail(d, t);
        static const char *const buttons[] = { "Wait", "Quit now", NULL };
        gtk_alert_dialog_set_buttons(d, buttons);
        gtk_alert_dialog_set_cancel_button(d, 0);
        gtk_alert_dialog_set_default_button(d, 0);
        gtk_alert_dialog_choose(d, GTK_WINDOW(g_win), NULL, close_now_done, NULL);
        g_object_unref(d);
    }
    return G_SOURCE_CONTINUE;
}

static gboolean close_request(GtkWindow *w, gpointer u)
{
    (void)w; (void)u;
    if (g_closed) return FALSE;
    g_mutex_lock(&g_cs);                         /* with take_job(): no command starts after this */
    if (!g_closing) {
        plat_atomic_xchg(&g_closing, 1);
        g_close_from = g_get_monotonic_time();
        g_jtail = g_jhead;                       /* queued commands do not start */
    }
    int live = (int)g_job_live;
    g_mutex_unlock(&g_cs);
    plat_atomic_xchg(&g_stop, 1);                /* a running command ends */
    if (live) {                            /* the window stays until the command has ended */
        set_label(g_status[0], "Closing: stopping the running command...");
        if (!g_close_timer) g_close_timer = g_timeout_add(100, close_wait, NULL);
        return TRUE;
    }
    if (g_close_timer) { g_source_remove(g_close_timer); g_close_timer = 0; }
    shut_down(0);
    return FALSE;
}

static GtkWidget *nav_list(int from, int to)
{
    GtkWidget *l = gtk_list_box_new();
    gtk_widget_add_css_class(l, "nav");
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(l), GTK_SELECTION_SINGLE);
    for (int i = from; i <= to; i++) {
        GtkWidget *r = gtk_list_box_row_new();
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(r), mklabel(pages[i].name, 0));
        g_object_set_data(G_OBJECT(r), "page", GINT_TO_POINTER(i));
        char t[40];
        snprintf(t, sizeof t, "nav-%s", pages[i].key);
        name(r, t);
        gtk_list_box_append(GTK_LIST_BOX(l), r);
        g_nav_row[i] = r;
    }
    g_signal_connect(l, "row-selected", G_CALLBACK(on_nav), NULL);
    return l;
}

static void activate(GtkApplication *app, gpointer u)
{
    (void)u;
    if (g_win) { gtk_window_present(GTK_WINDOW(g_win)); return; }
    g_css = gtk_css_provider_new();
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(g_css),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    icon_setup();
    g_win = gtk_application_window_new(app);
    gtk_window_set_title(GTK_WINDOW(g_win), APP_NAME " v" MINIGPS_VERSION " (" MINIGPS_PLATFORM ")");
    gtk_window_set_default_size(GTK_WINDOW(g_win), opt.w, opt.h);
    gtk_widget_set_size_request(g_win, 1000, 640);
    gtk_widget_add_css_class(g_win, "main");
    g_signal_connect(g_win, "close-request", G_CALLBACK(close_request), NULL);

    GtkWidget *outer = vbox(0), *body = hbox(0);
    GtkWidget *navbox = vbox(0);
    gtk_widget_add_css_class(navbox, "nav");
    gtk_widget_set_size_request(navbox, 210, -1);
    g_nav[0] = nav_list(PG_HOME, PG_TERM);
    g_nav[1] = nav_list(PG_HELP, PG_SETTINGS);
    say_name(g_nav[0], "Pages");
    say_name(g_nav[1], "Help, About and Settings");
    gtk_widget_set_margin_top(g_nav[0], 6);
    gtk_widget_set_vexpand(g_nav[0], TRUE);
    gtk_widget_set_margin_bottom(g_nav[1], 6);
    add(navbox, g_nav[0]);
    add(navbox, g_nav[1]);
    GtkWidget *navsc = gtk_scrolled_window_new();        /* all pages fit at the smallest size; with larger text the menu scrolls */
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(navsc), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(navsc), TRUE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(navsc), navbox);
    g_nav_box = navbox;
    g_signal_connect(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(navsc)), "changed", G_CALLBACK(on_nav_size), NULL);
    add(body, navsc);
    g_nav_sc = navsc;
    add(body, tnav_new());

    GtkWidget *right = vbox(8);
    gtk_widget_add_css_class(right, "page");
    gtk_widget_set_hexpand(right, TRUE);
    gtk_widget_set_margin_start(right, 16); gtk_widget_set_margin_end(right, 16);
    gtk_widget_set_margin_top(right, 10); gtk_widget_set_margin_bottom(right, 10);
    g_title = mklabel(pages[0].name, 0);
    gtk_widget_add_css_class(g_title, "title");
    GtkWidget *top = hbox(8);
    g_done = button("Done", G_CALLBACK(on_done), NULL);
    name(g_done, "done");
    gtk_widget_set_hexpand(g_title, TRUE);
    add(top, g_title);
    add(top, g_done);
    add(right, top);
    g_stack = gtk_stack_new();
    gtk_widget_set_vexpand(g_stack, TRUE);
    g_term_box = terminal_box();
    GtkWidget *pg[PG_COUNT] = {
        page_home(), page_chart(PG_DASH), page_chart(PG_SKY), page_chart(PG_SATS), page_chart(PG_HIST), page_chart(PG_STAB),
        page_chart(PG_POS), page_chart(PG_XY), page_freq(), page_nmea(), page_auto(), page_alerts(), page_events(),
        page_ntp(), page_term(), page_help(), page_about(), page_settings() };
    for (int i = 0; i < PG_COUNT; i++) gtk_stack_add_named(GTK_STACK(g_stack), pg[i], pages[i].key);
    g_page_sc = gtk_scrolled_window_new();              /* scrolls only in the touch layout */
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(g_page_sc), g_stack);
    add(right, g_page_sc);
    touch_beside(right);
    add(body, right);
    gtk_widget_set_vexpand(body, TRUE);
    add(outer, body);

    GtkWidget *sb = hbox(24);
    gtk_widget_add_css_class(sb, "statusbar");
    g_statusbar = sb;
    for (int i = 0; i < 3; i++) {
        g_status[i] = mklabel(i == 0 ? "Ready" : "", 0);
        char sn[16];
        snprintf(sn, sizeof sn, "status%d", i);
        name(g_status[i], sn);
        if (i == 1) gtk_widget_set_hexpand(g_status[i], TRUE);
        add(sb, g_status[i]);
    }
    add(outer, sb);
    gtk_window_set_child(GTK_WINDOW(g_win), outer);

    /* the saved choices, or this run's from the command line */
    g_updating++;
    char t[600];
    if (opt.mask) snprintf(t, sizeof t, "%s", opt.mask); else conf_text("mask", t, sizeof t);
    if (mask_parse(t)) gtk_editable_set_text(GTK_EDITABLE(g_mask_entry), t);
    if (opt.ref) snprintf(t, sizeof t, "%s", opt.ref); else conf_text("reference", t, sizeof t);
    if (ref_parse(t)) gtk_editable_set_text(GTK_EDITABLE(g_ref_entry), t);
    g_updating--;
    on_mask(GTK_EDITABLE(g_mask_entry), NULL);           /* the note says whether it was understood */
    on_ref(GTK_EDITABLE(g_ref_entry), NULL);
    sky_choose(g_sky_heat, g_sky_estimate, 0);
    int pos_heat = conf_int("position-heat", 1) != 0;
    if (opt.plot) pos_heat = g_ascii_strcasecmp(opt.plot, "dots") != 0;
    style_choose(pos_heat, 0);
    int ax = g_xy_x, ay = g_xy_y;
    conf_text("x-axis", t, sizeof t);
    if (axis_find(t) >= 0) ax = axis_find(t);
    conf_text("y-axis", t, sizeof t);
    if (axis_find(t) >= 0) ay = axis_find(t);
    if (opt.x) ax = axis_find(opt.x);
    if (opt.y) ay = axis_find(opt.y);
    xy_choose(ax, ay, 0);
    range_choose(g_range, 0);
    theme_apply();
    nav_rows();
    hide_turn();                                         /* before a server starts and before a position is shown */
    servers_load(opt.nmea, opt.ntp, opt.http, opt.ubx);
    alerts_load();
    update_conn();
    g_updating++;
    gtk_widget_set_sensitive(g_full_btn, g_touch);
    g_updating--;
    int page = opt.page >= 0 ? opt.page : opt.freq ? PG_FREQ : opt.nexec ? PG_TERM : PG_HOME;
    show_page(page);
    term_text(TK_DIM, "lbe-mini-gpsdo-control-cli " MINIGPS_VERSION " terminal. Type help for the command list, clear to empty this pane.\n"
                      "Up/Down recall earlier commands; Ctrl+C or Stop ends a running status, log, watch, sky or antenna test.\n\n");
    if (g_hist_note[0]) term_text(TK_ERR, g_hist_note);
    if (opt.freq) {
        gtk_editable_set_text(GTK_EDITABLE(g_freq), opt.freq);
        plans_ask(opt.freq, 0);
    }
    if (opt.log) record_start(opt.log);
    /* the focus starts on the page's own menu row: a list box that gets the focus with no row chosen chooses its first
       one, which made a start on Help, About or Settings (the second list) show Home */
    gtk_window_set_focus(GTK_WINDOW(g_win), g_nav_row[g_page]);
    touch_start();
    gtk_window_present(GTK_WINDOW(g_win));
    if (opt.window && page_view(page) != VIEW_NONE) pop_open(page_view(page));
    g_tick_id = g_timeout_add(250, tick, NULL);
    if (g_layout_path) g_timeout_add(500, layout_dump, NULL);
    plat_atomic_xchg(&g_enum_req, 1);
    g_worker = g_thread_new("device", worker, NULL);
    for (int i = 0; i < opt.nexec; i++) enqueue(opt.exec[i]);
}

static int usage_error(const char *what, const char *arg)
{
    fprintf(stderr, "lbe-mini-gpsdo-control-gtk: %s%s%s\nTry: lbe-mini-gpsdo-control-gtk --help\n", what, arg ? ": " : "", arg ? arg : "");
    return 2;
}

static void usage(void)
{
    printf("usage: lbe-mini-gpsdo-control-gtk [--sim] [--exec \"COMMAND\"]... [--page NAME] [--history] [--sky] [--window]\n"
           "       [--theme MODE] [--freq F] [--range KEY] [--heat] [--estimate] [--by-network] [--mask TEXT] [--ref TEXT]\n"
           "       [--x NAME] [--y NAME] [--plot heat|dots] [--log FILE] [--history-dir DIR] [--demo-history YEARS]\n"
           "       [--nmea PORT] [--http PORT] [--ubx PORT] [--ntp PORT] [--size WxH] [--set NAME=VALUE]... [--version]\n"
           "       lbe-mini-gpsdo-control-gtk [--history-dir DIR] [--range KEY] --export-csv FILE [--with-position] | --export-pdf FILE\n"
           "pages: home, dashboard, sky, satellites, history, stability, position, xy, frequency, nmea, automation, alerts,\n"
           "       events, ntp, terminal, help, about, settings\n"
           "--set saves a setting first (the key file's names), for example theme=system|light|dark|blue|black, ntp-delay=MS,\n"
           "      alert-sound=0|1, range=KEY, sky-heat=0|1, sky-estimate=0|1, sky-trails=0|1, by-network=0|1, mask=TEXT,\n"
           "      reference=LAT,LON, position-heat=0|1, x-axis=NAME, y-axis=NAME, keep-history=0|1, ntp-menu=0|1,\n"
           "      touch=0-2 (automatic, on, off), full-screen=0|1 (of the touch layout),\n"
           "      favourites=NAME|FREQUENCY;NAME|FREQUENCY... (up to six),\n"
           "      nmea-on|nmea-lan|ntp-on|ntp-lan|http-on|http-lan|ubx-on|ubx-lan=0|1, nmea-port|ntp-port|http-port|ubx-port=PORT,\n"
           "      nmea-sentences=0-127, nmea-talker=0-2, nmea-position=0-2,\n"
           "      act-system-log=0|1, act-command=TEXT, act-webhook=URL, act-format=0-2 (automatic, JSON, ntfy),\n"
           "      alert-hold=SEC, alert-sats=N, alert-signal=DBHZ, alert-holdover=MIN, heartbeat=HOURS (0 = off),\n"
           "      report=0-2 (off, week, month), report-send=0|1, lock-off=0|1, lock-off-min=MIN,\n"
           "      read-only=0|1, hide-position=0|1, ready-after=MIN,\n"
           "      auto-conn-on=0|1, auto-serial=TEXT, auto-conn-profile=FILE, auto-time-on=0|1, auto-time=HH:MM, auto-time-profile=FILE\n"
           "settings file: %s\n", g_conf_path);
}

static int is_port(const char *v) { char *e; long n = strtol(v, &e, 10); return *v && !*e && n >= 1 && n <= 65535; }

int main(int argc, char **argv)
{
#ifndef _WIN32
    /* GTK 4.18 picks Vulkan on the Raspberry Pi 5 (Mesa 26.2.8, no EGL configuration for it), and the window then stays black but
       for what changed first; so does any small GTK program. The charts are cairo's anyway, and this takes less memory. */
    g_setenv("GSK_RENDERER", "cairo", FALSE);            /* the user's own value wins */
#endif
    locale_setup();
    char *conf_dir = g_build_filename(g_get_user_config_dir(), CONF_DIR, "gtk.ini", NULL);
    snprintf(g_conf_path, sizeof g_conf_path, "%s", conf_dir);
    g_free(conf_dir);
    g_conf = g_key_file_new();
    g_key_file_load_from_file(g_conf, g_conf_path, G_KEY_FILE_KEEP_COMMENTS, NULL);

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        static const char *const valued[] = { "--exec", "--page", "--theme", "--freq", "--range", "--mask", "--demo-history",
            "--size", "--set", "--log", "--history-dir", "--export-csv", "--export-pdf", "--ref", "--x", "--y", "--plot",
            "--nmea", "--http", "--ubx", "--ntp" };
        int takes = 0;
        for (unsigned k = 0; k < sizeof valued / sizeof valued[0]; k++) takes |= !strcmp(a, valued[k]);
        if (takes && !v) return usage_error("this option needs a value", a);
        if (takes) i++;
        if (!strcmp(a, "--sim")) g_sim = 1;
        else if (!strcmp(a, "--heat")) opt.heat = 1;
        else if (!strcmp(a, "--estimate")) opt.estimate = 1;
        else if (!strcmp(a, "--by-network")) opt.by_net = 1;
        else if (!strcmp(a, "--history")) opt.page = PG_HIST;
        else if (!strcmp(a, "--sky")) opt.page = PG_SKY;
        else if (!strcmp(a, "--window")) opt.window = 1;
        else if (!strcmp(a, "--with-position")) opt.with_pos = 1;
        else if (!strcmp(a, "--version")) { printf("lbe-mini-gpsdo-control-gtk %s (%s), GTK %u.%u.%u\n", MINIGPS_VERSION, MINIGPS_PLATFORM,
                                                  gtk_get_major_version(), gtk_get_minor_version(), gtk_get_micro_version()); return 0; }
        else if (!strcmp(a, "--help") || !strcmp(a, "-h")) { usage(); return 0; }
        else if (!strcmp(a, "--tray") || !strcmp(a, "--collapsed"))
            return usage_error("that option is only in the Windows app (no notification-area icon or icon-only menu here)", a);
        else if (!strcmp(a, "--exec")) {
            if (opt.nexec == 16) return usage_error("at most 16 --exec", NULL);
            opt.exec[opt.nexec++] = v;
        } else if (!strcmp(a, "--page")) {
            opt.page = -1;
            for (int k = 0; k < PG_COUNT; k++) if (!g_ascii_strcasecmp(v, pages[k].key)) opt.page = k;
            if (opt.page < 0) return usage_error("unknown page", v);
        } else if (!strcmp(a, "--theme")) { if ((opt.theme = theme_find(v)) < 0) return usage_error("unknown theme", v); }
        else if (!strcmp(a, "--freq")) opt.freq = v;
        else if (!strcmp(a, "--range")) { if (range_find(v) < 0) return usage_error("unknown time range", v); opt.range = v; }
        else if (!strcmp(a, "--mask")) { if (!mask_parse(v)) return usage_error("mask not understood", v); opt.mask = v; }
        else if (!strcmp(a, "--ref")) { if (!ref_parse(v)) return usage_error("reference position not understood", v); opt.ref = v; }
        else if (!strcmp(a, "--x")) { if (axis_find(v) < 0) return usage_error("unknown axis (time, best, average, used, drift, east, north, alt)", v); opt.x = v; }
        else if (!strcmp(a, "--y")) { if (axis_find(v) < 0) return usage_error("unknown axis (time, best, average, used, drift, east, north, alt)", v); opt.y = v; }
        else if (!strcmp(a, "--plot")) {
            if (g_ascii_strcasecmp(v, "heat") && g_ascii_strcasecmp(v, "dots")) return usage_error("--plot is heat or dots", v);
            opt.plot = v;
        }
        else if (!strcmp(a, "--log")) opt.log = v;
        else if (!strcmp(a, "--history-dir")) opt.hist_dir = v;
        else if (!strcmp(a, "--export-csv")) opt.csv = v;
        else if (!strcmp(a, "--export-pdf")) opt.pdf = v;
        else if (!strcmp(a, "--nmea") || !strcmp(a, "--http") || !strcmp(a, "--ubx") || !strcmp(a, "--ntp")) {
            if (!is_port(v)) return usage_error("not a port number (1-65535)", v);
            if (a[2] == 'n' && a[3] == 'm') opt.nmea = v; else if (a[2] == 'h') opt.http = v; else if (a[2] == 'u') opt.ubx = v; else opt.ntp = v;
        }
        else if (!strcmp(a, "--demo-history")) {
            char *e;
            opt.demo = strtod(v, &e);
            if (*e || !(opt.demo > 0 && opt.demo < 1e6)) return usage_error("--demo-history needs a number above 0", v);
            if (opt.demo > 5) opt.demo = 5;
        } else if (!strcmp(a, "--size")) {
            if (sscanf(v, "%dx%d", &opt.w, &opt.h) != 2 || opt.w < 400 || opt.h < 300) return usage_error("--size needs WxH", v);
        } else if (!strcmp(a, "--set")) {
            if (conf_set_option(v)) return usage_error("cannot set", v);
        } else return usage_error("unknown option", a);
    }
    clock_check_start(&g_clock, 0);
    ntp_saved_delay();                                  /* the command thread's copy, after any --set */
    const char *env = getenv("GPSDO_SIM");
    if (env && *env && strcmp(env, "0")) g_sim = 1;
    g_layout_path = getenv("GPSDO_GTK_LAYOUT");
    if (g_layout_path && !*g_layout_path) g_layout_path = NULL;

    char *t = g_key_file_get_string(g_conf, "settings", "theme", NULL);
    if (t && theme_find(t) >= 0) g_theme = theme_find(t);
    g_free(t);
    g_theme_run = opt.theme;
    t = g_key_file_get_string(g_conf, "settings", "range", NULL);
    if (opt.range) g_range = range_find(opt.range);
    else if (t && range_find(t) >= 0) g_range = range_find(t);
    g_free(t);
    g_sky_heat = opt.heat || conf_int("sky-heat", 0);
    g_sky_estimate = opt.estimate || conf_int("sky-estimate", 0);
    g_show_trails = conf_int("sky-trails", 1);
    g_by_net = opt.by_net || conf_int("by-network", 0);
    g_keep_hist = conf_int("keep-history", 1) != 0;
    g_touch = touch_wanted();
    switches_load();
    g_ntp_menu = conf_int("ntp-menu", 0) != 0 || opt.ntp || opt.page == PG_NTP;   /* asked for: shown for this run */

    static const lbe_io_t io = { term_out, term_err, term_read_line, term_flush, 1 };
    lbe_set_io(&io);
    g_mutex_init(&g_cs);
    g_cond_init(&g_job_cond);

#ifdef _WIN32
    static const char *const ui_font = "Segoe UI";
#else
    static const char *const ui_font = "Noto Sans, DejaVu Sans, Sans";
#endif
    static const struct { int px, weight; } fs[GFX_FONTS] = { { 12, 400 }, { 12, 600 }, { 11, 400 }, { 20, 600 } };
    for (int k = 0; k < GFX_FONTS; k++) {
        g_fonts[k] = pango_font_description_from_string(ui_font);
        pango_font_description_set_absolute_size(g_fonts[k], S(fs[k].px) * PANGO_SCALE);
        pango_font_description_set_weight(g_fonts[k], (PangoWeight)fs[k].weight);
    }

    /* export and quit: no window, no device; the history is only read */
    if (opt.csv || opt.pdf) {
        g_hist_readonly = 1;
        hist_open(opt.hist_dir);
        if (opt.demo > 0 && g_sim) hist_demo(opt.demo);   /* as the Windows app: made-up history is exported too */
        int bad = 0, rows = 0;
        char err[300];
        if (opt.csv && opt.with_pos && hide_pos()) fprintf(stderr, "lbe-mini-gpsdo-control-gtk: " HIDDEN_CSV "\n");
        if (opt.csv && export_csv(opt.csv, opt.with_pos && !hide_pos(), ranges[g_range].secs, &rows)) {
            fprintf(stderr, "lbe-mini-gpsdo-control-gtk: cannot write %s\n", opt.csv);
            bad = 1;
        }
        if (opt.pdf && export_pdf(opt.pdf, ranges[g_range].secs, err, sizeof err)) {
            fprintf(stderr, "lbe-mini-gpsdo-control-gtk: %s\n", err);
            bad = 1;
        }
        if (g_hist_note[0]) fputs(g_hist_note, stderr);
        return bad;
    }

    /* Started plainly (the menu entry) while a copy is already running: that copy shows its window, as the Windows
       app does, and this one ends. Any option means a deliberate second copy. */
    g_app = gtk_application_new(APP_ID, argc == 1 ? G_APPLICATION_DEFAULT_FLAGS : G_APPLICATION_NON_UNIQUE);
    if (argc == 1 && g_application_register(G_APPLICATION(g_app), NULL, NULL) && g_application_get_is_remote(G_APPLICATION(g_app))) {
        char *self[] = { argv[0], NULL };
        int rc = g_application_run(G_APPLICATION(g_app), 1, self);   /* activates the running copy, then returns */
        g_object_unref(g_app);
        return rc;
    }

    event_open("app", 0);
    event_add("start", "app started, version %s", MINIGPS_VERSION);
    hist_open(opt.hist_dir);
    if (g_keep_hist) sky_read(g_hist_dir);
    if (opt.demo > 0 && g_sim) hist_demo(opt.demo);

    plat_console_on_break(&g_end);
    g_signal_connect(g_app, "activate", G_CALLBACK(activate), NULL);
    char *args[] = { argv[0], NULL };
    int rc = g_application_run(G_APPLICATION(g_app), 1, args);
    if (!g_closed) shut_down(0);                        /* the application ended some other way */
    hist_close();
    g_object_unref(g_app);
    return rc;
}
