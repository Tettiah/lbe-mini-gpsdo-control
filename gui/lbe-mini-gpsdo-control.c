/*
 * lbe-mini-gpsdo-control - LBE-Mini GPSDO Control for Leo Bodnar Mini Precision GPS Reference Clock (Windows app)
 * Version: MINIGPS_VERSION in ../core/lbe-mini-gpsdo-control-core.h (shared with the CLI)
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../license.txt)
 *
 * The protocol code is the CLI's own core, ../core/lbe-mini-gpsdo-control-core.c, linked in; its
 * console output goes into the terminal pane through the core's lbe_io_t hooks. Every button runs
 * the matching lbe-mini-gpsdo-control-cli command in that terminal, and any CLI command can be
 * typed there as well.
 *
 * Drawing: the chart and plot painters (draw_sky, draw_pos, draw_xy, draw_history, draw_vis, draw_snr, draw_bars,
 * draw_stab and their helpers) draw only through draw.h; draw-gdi.c, included below, is its GDI back end. The
 * window code keeps the double buffering, the dashboard tile scaling and the PDF printer.
 *
 * Threads: the UI thread owns the windows. One worker thread owns the device: it polls input reports
 * for the live status and does what the commands ask of the device, so it is never used by two threads
 * at once. Queued commands run in turn, each on a thread of its own, and other programs' commands come
 * in through the control channel (the core's own_...() functions). While a service, another copy of the app or
 * tui has the device, the worker subscribes to that owner's reports and settings (the core's sub_...() functions,
 * read only) and feeds them to the same parser, and the commands go through the channel. Once the owner has gone
 * the worker opens the device itself; after a service only when none has come back within SERVICE_BACK_MS. An
 * owner of an earlier version has no such feed: then the app only says who has the device.
 *
 * Build (MSYS2 MINGW64); the core's system calls are in the platform layer ../plat/plat-win.c, linked in too:
 *   windres lbe-mini-gpsdo-control.rc -O coff -o lbe-mini-gpsdo-control-res.o
 *   gcc -m64 -O2 -Wall -Wextra -mwindows -o lbe-mini-gpsdo-control.exe lbe-mini-gpsdo-control.c
 *       ../core/lbe-mini-gpsdo-control-core.c ../plat/plat-win.c lbe-mini-gpsdo-control-res.o -lhid -lsetupapi -lws2_32 -lwinhttp -lcomctl32 -lcomdlg32 -lgdi32 -ldwmapi
 *       -luxtheme -lwinspool -static
 *
 * Options: --sim            use the simulated clock (or GPSDO_SIM=1)
 *          --exec "CMD"     run a terminal command at startup (repeatable)
 *          --freq F         pre-fill the frequency box and calculate its plan
 *          --log FILE       start recording to a CSV file at startup
 *          --history        show the history graphs instead of the satellite chart
 *          --sky            show the sky plot instead
 *          --heat           sky plot as a heat map for this run
 *          --estimate       show the sky visibility estimate for this run
 *          --by-network     colour the satellite bars by network for this run
 *          --window         also open that view in its own window
 *          --page NAME      start on home, dashboard, sky, satellites, history, stability, position, xy,
 *                           frequency, nmea, automation, alerts, events, ntp,
 *                           terminal, help, about or settings
 *          --tray           start in the notification area (used by Start with Windows)
 *          --collapsed      start with the menu showing icons only
 *          --theme MODE     system, light, dark, blue or black for this run (not saved)
 *          --http PORT      start the status server on this PC only, for this run
 *          --ubx PORT       start the UBX bridge on this PC only, for this run
 */
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <shellapi.h>
#include <winspool.h>
#include <commctrl.h>
#include <commdlg.h>
#include <richedit.h>
#include <uxtheme.h>
#include <dwmapi.h>
#include <setupapi.h>
#include <hidsdi.h>
#include <hidpi.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>
#include <math.h>
#include <time.h>
#include <errno.h>

#include "../core/lbe-mini-gpsdo-control-core.h"
#include "draw-gdi.c"                   /* the chart painters draw through draw.h; this is its GDI back end */

#define APP_NAME "LBE-Mini GPSDO Control"
#define APP_LONG_NAME APP_NAME " for Leo Bodnar Mini Precision GPS Reference Clock"

static ntp_server_t g_ntp;             /* fed by the device thread, run by the NTP page */

enum { WM_APP_TEXT = WM_APP + 1, WM_APP_STATUS, WM_APP_BUSY, WM_APP_CONN, WM_APP_PREVIEW, WM_APP_FREQ, WM_APP_HOOK, WM_APP_BOTTOM, WM_APP_HISTORY, WM_APP_SWITCHES, WM_APP_NOT_DONE };
enum { WM_APP_SHOW = WM_APP + 20 /* a second copy was started: show this one */, WM_APP_TRAY };
enum { TK_OUT, TK_ERR, TK_ECHO, TK_DIM };
enum { ID_DEVICE = 100, ID_REFRESH, ID_OUTPUT, ID_DRIVE, ID_BLINK, ID_FREQ, ID_CALC, ID_WRITE,
       ID_FACTORY, ID_INPUT, ID_RUN, ID_STOP, ID_RECORD, ID_SOUND, ID_SAVE, ID_LOAD, ID_THEME,
       ID_TH_SYSTEM, ID_TH_LIGHT, ID_TH_DARK, ID_TH_BLUE, ID_TH_BLACK,
       ID_ANTENNA, ID_ENLARGE, ID_MASK, ID_TRAILS, ID_HEAT, ID_ESTIMATE, ID_CLEARTRAILS, ID_REF, ID_CLEARPOS, ID_XY_X, ID_XY_Y, ID_XY_SWAP, ID_POS_STYLE, ID_POS_SAT, ID_NMEA, ID_NMEA_PORT, ID_NMEA_COPY, ID_NMEA_LAN, ID_NMEA_SENT, ID_NMEA_TALK, ID_NMEA_POS, ID_NMEA_LIST, ID_NMEA_KICK, ID_NTP, ID_NTP_LAN, ID_NTP_PORT, ID_NTP_DELAY, ID_NTP_COPY, ID_BURGER, ID_OPENHELP, ID_CMDLIST, ID_WEBSITE, ID_LICENSE,
       ID_TRAY, ID_STARTUP, ID_TERMCMDS, ID_BYNET, ID_RANGE, ID_EXPCSV, ID_EXPPDF, ID_KEEPHIST, ID_CLEARHIST, ID_NTPMENU,
       ID_HTTP, ID_HTTP_LAN, ID_HTTP_PORT, ID_HTTP_COPY, ID_UBX, ID_UBX_LAN, ID_UBX_PORT, ID_UBX_COPY,
       ID_EVLOG, ID_RUNCMD, ID_HOOK, ID_HOOK_TEST, ID_AUTO_CONN, ID_AUTO_SERIAL, ID_AUTO_CPATH, ID_AUTO_CBROWSE,
       ID_AUTO_TIME_ON, ID_AUTO_TIME, ID_AUTO_TPATH, ID_AUTO_TBROWSE, ID_DIAG,
       ID_NAV /* ID_NAV + page */, ID_PRESET = ID_NAV + 24 /* ID_PRESET + n; keep last */ };

static HWND g_hwnd, hDevLbl, hDevice, hRefresh, hConn,
            hGrpOut, hOutput, hDriveLbl, hDrive, hBlink,
            hGrpFreq, hFreqLbl, hFreq, hCalc, hWrite, hCurPlan, hPreview, hFactory,
            hGrpStat, hGpsLbl, hGps, hPllLbl, hPll, hLoss, hInfoLbl, hInfo, hSats,
            hRecord, hRecLbl, hSound, hSave, hLoad, hTheme, hAntenna, hByNet, hEnlarge, hPresetLbl, hPreset[8],
            hTermLbl, hTerm, hBar, hPrompt, hInput, hTermCmds, hRun, hStop, hStatus;
static HFONT hFontUI, hFontBold, hFontSmall, hFontMono, hFontTerm;
static HBRUSH brGood, brBad, brIdle, brHold, brAcq, brInBar;
static wchar_t g_monoface[32] = L"Consolas";
static int g_dpi = 96;
#define S(x) MulDiv((x), g_dpi, 96)

/* The pages behind the left-hand menu. */
enum { PG_HOME, PG_DASH, PG_SKY, PG_SATS, PG_HIST, PG_STAB, PG_POS, PG_XY, PG_FREQ, PG_NMEA, PG_AUTO, PG_ALERTS, PG_EVENTS, PG_NTP, PG_TERM, PG_HELP,
       PG_ABOUT, PG_SETTINGS, PG_COUNT };
static const struct { const char *name, *key; wchar_t icon; } pages[PG_COUNT] = {
    { "Home",       "home",       0xE80F },
    { "Dashboard",  "dashboard",  0xF246 },
    { "Sky plot",   "sky",        0xE774 },
    { "Satellites", "satellites", 0xE904 },
    { "History",    "history",    0xE9D2 },
    { "Stability",  "stability",  0xEA18 },
    { "Position",   "position",   0xE81D },
    { "X-Y plot",   "xy",         0xE9F9 },
    { "Frequency",  "frequency",  0xE9D9 },
    { "NMEA server", "nmea",      0xE968 },
    { "Automation", "automation", 0xE945 },
    { "Alerts",     "alerts",     0xEA8F },
    { "Events",     "events",     0xE8FD },
    { "NTP server", "ntp",        0xE895 },
    { "Terminal",   "terminal",   0xE756 },
    { "Help",       "help",       0xE897 },
    { "About",      "about",      0xE946 },
    { "Settings",   "settings",   0xE713 },
};
static int    g_page, g_collapsed, g_hot_nav;
static HWND   hMaskLbl, hMask, hMaskNote, hTrails, hHeat, hEstimate, hClearTrails;
static HWND   hRefLbl, hRef, hRefNote, hClearPos;
static HWND   hXLbl, hXSel, hYLbl, hYSel, hSwap, hStyle, hPick, hStyleLbl, hPickLbl, hSerialLbl, hTimeLbl;
static HWND   hRangeLbl, hRange, hExpCsv, hExpPdf, hHistLbl, hKeepHist, hClearHist, hExpLbl, hNtpMenu;
static int    g_ntp_menu;                  /* the experimental NTP page is in the menu */
static HWND   hNmea, hAddrLbl, hAddr, hCopy, hNmeaPortLbl, hNmeaPort, hNmeaState, hNmeaNote;
static HWND   hNmeaLan, hSentLbl, hSent[NS_COUNT], hTalkLbl, hTalk, hPosLbl, hPos, hClientsLbl, hClients, hKick;
static HWND   hAutoHead[4], hHttp, hHttpLan, hHttpPortLbl, hHttpPort, hHttpAddrLbl, hHttpAddr, hHttpCopy, hHttpState,
              hUbx, hUbxLan, hUbxPortLbl, hUbxPort, hUbxAddrLbl, hUbxAddr, hUbxCopy, hUbxState,
              hEvLog, hRunLbl2, hRunCmd, hHookLbl, hHook, hHookTest, hActState,
              hAutoConn, hAutoSerial, hAutoLoad1, hAutoCPath, hAutoCBrowse,
              hAutoTimeOn, hAutoTime, hAutoLoad2, hAutoTPath, hAutoTBrowse, hAutoState, hAutoNote, hDiag;
static HWND   hNtp, hNtpLan, hNtpPortLbl, hNtpPort, hNtpDelayLbl, hNtpDelay, hNtpMs, hNtpAddrLbl, hNtpAddr,
              hNtpCopy, hNtpState, hNtpWarn, hNtpNote;
static HWND   hSelfTest;
static HWND   hNav[PG_COUNT], hBurger, hTitle, hTip, hHelp, hAboutCard, hOpenHelp, hCmdList, hSite, hLicense,
              hThemeLbl, hSetNote, hRunLbl, hTray, hStartup;
static HFONT  hFontNav, hFontIcon, hFontTitle;
static HBRUSH brNavLight, brNavDark;
static void   show_page(int page);
static alert_cfg_t g_alert_cfg = { ALERT_HOLD_S, 0, 0, 0 };    /* what the Alerts page says */
static int    g_job_tells;              /* the terminal runs log or watch, which print the alerts themselves: see job_watch() */
static volatile LONG g_said_gone;      /* when log or watch has said that the device is gone, 0 = never */
static int    g_alert_told;             /* job_watch() is at work, and the terminal has the alert already */
static int    g_released;               /* another device was chosen: its going is no fault */
static void   alert_record(int raised, const char *line, int log);      /* pages-alerts.c, the Alerts and Events pages, has all these */
static void   dev_seen(const gpsstate_t *g, int flags);
static void   lockoff_round(void);
static void   alerts_conn(void);
static int    g_hide_stopped;           /* the switch for the position has stopped a command: what it still prints is left out */
static int    g_drive_on = -1;          /* the drive whose command waits or runs, -1 = none */
static int    stream_command(const char *line, const char *only);
static void   events_theme(void);
static void   events_refresh(void);
static void   alerts_layout(int x, int y, int cw, int bottom);
static void   events_layout(int x, int y, int cw, int bottom);
static int    switches_layout(int x, int y, int cw);
static int    g_in_tray;                /* the window is hidden and the icon is in the notification area */
static void   tray_notify(DWORD icon, const char *title, const char *text);
static void   tray_tip(void);
/* The pages-*.c files, included before on_command() */
static void   job_begins(const char *cmd);          /* the command's own lines go to the pages too */
static void   job_says(const char *s, int err);
static void   job_ends(int rc);
static int    reads_stream(const char *line);
static void   tests_report(const gpsstate_t *g, const ready_t *theirs);      /* the worker, for every report; theirs: of another owner, or NULL */
static void   home_rows(int x, int y, int w);
static int    home_rows_height(void);
static void   lock_now(lock_since_t *l);
static int    ant_place(int x, int bottom, int w);  /* these two: the height they take above bottom */
static int    survey_place(int x, int bottom, int w);
static int    output_place(int x, int y, int w);    /* the Frequency page's boxes; returns the end */
static void   clock_correction(int ms);
static void   page_shown(int page);
static void   tests_other_device(void);
#define POS_HIDDEN_HINT "The position is hidden (Settings): distances are from the average, and no reference is used."

#define C_TERM_BG  dk(RGB(12, 12, 12))
#define C_INBAR    dk(RGB(30, 30, 30))
#define C_TEXT     RGB(204, 204, 204)
#define C_RED      RGB(240, 90, 100)
#define C_GREEN    RGB(40, 210, 60)
#define C_CYAN     RGB(97, 214, 214)
#define C_DIM      RGB(144, 144, 144)

/* Theme. The terminal is dark in all of them; everything else follows g_dark.
   Dark, Dark blue and Black share one set of dark greys, which dk turns into each theme's own.
   The numbers are saved, so new themes go at the end. */
enum { THEME_SYSTEM, THEME_LIGHT, THEME_DARK, THEME_BLUE, THEME_BLACK };
static int    g_theme = THEME_SYSTEM; /* what the user chose     */
static int    g_dark;                 /* what is being shown now */
static int    g_blue;                 /* dark, in blue           */
static int    g_black;                /* dark, on black          */

/* Dark follows Stratum NTP's Dark theme: page #1C1C1E (from 32), cards #2C2C2E (from 40), text
   #F5F5F7 (from 232) and dim text near #98989D (from 160), each grey with a touch of blue. The
   greys in between are spread over the steps in order, so what was lighter stays lighter. */
static int stratum_grey(int v)
{
    static const BYTE from[] = { 0, 12, 16, 32, 40, 45, 56, 72, 90, 160, 232, 255 },
                      to[]   = { 0, 12, 18, 28, 44, 50, 58, 68, 84, 152, 245, 255 };
    int i = 1;
    while (i < (int)sizeof from - 1 && v > from[i]) i++;
    return to[i - 1] + (v - from[i - 1]) * (to[i] - to[i - 1]) / (from[i] - from[i - 1]);
}

/* A dark-theme colour as shown now. Real colours (status, satellite systems, signal bands) pass
   through unchanged, so they mean the same in every theme; only near-neutral greys change.
   Dark: Stratum NTP's Dark greys (stratum_grey).
   Dark blue: greys become slate blue of the same lightness, dark ones a muted navy, light ones
   (text) a cool white. Black follows Stratum NTP's Black theme: only the page, menu pane and
   terminal (greys up to 32) turn black and the cards and input boxes (33 to 45) nearly black,
   40 becoming 11 (#0B0B0B) and 45 becoming 15; text, buttons and grid lines are as in Dark.
   Outlines and menu highlights are set where they are defined (D_BORDER, card, C_NAV_*). */
static COLORREF dk(COLORREF c)
{
    int r = GetRValue(c), g = GetGValue(c), b = GetBValue(c);
    int hi = max(r, max(g, b)), lo = min(r, min(g, b));
    if (!g_dark || hi - lo > 12) return c;
    int v = (r + g + b) / 3;
    if (g_black && v <= 45) {
        int w = v <= 32 ? 0 : 11 + (v - 40) * 4 / 5;
        return RGB(w, w, w);
    }
    if (g_blue) {
        if (v < 140) return RGB(v * 78 / 100, v * 88 / 100 + 2, min(255, v * 104 / 100 + 13));
        return RGB(v * 96 / 100, v * 98 / 100, min(255, v + 5));
    }
    int w = stratum_grey(v);
    return RGB(w, w, w ? min(255, w + 2) : 0);
}
static HBRUSH brDkBg, brDkEdit;
#define TC(light, dark) (g_dark ? dk(dark) : (light))
#define D_BG     dk(RGB(32, 32, 32))
#define D_EDIT   dk(RGB(45, 45, 45))
#define D_TEXT   dk(RGB(232, 232, 232))
#define D_HINT   dk(RGB(172, 172, 172))                        /* the words of an empty input box */
#define D_OFF    dk(g_black ? RGB(120, 120, 120) : RGB(134, 134, 134))  /* a control that cannot be used now */
#define D_BORDER (g_dark && !g_blue ? RGB(58, 58, 60) /* Stratum NTP */ : dk(RGB(90, 90, 90)))
#define C_ACCENT (g_dark ? RGB(10, 132, 255) /* Stratum NTP */ : RGB(0, 120, 212))

/* ------------------------------------------------------------------ */
/* State shared between the worker and the UI                           */
/* ------------------------------------------------------------------ */

typedef struct {
    int        connected, in_use;     /* in_use: who has the device, own_holder(): 'S', 'A', 'T', '?' not known; 0 = nobody */
    int        via;                   /* connected through that owner of the device (same letters), 0 = opened here */
    int        old;                   /* in_use: 1 = too old to send its data, 2 = it has just gone, and may come back */
    int        their_ro, their_hide;  /* via: the owner refuses changes; it hides the position (-1 = it has not said yet) */
    devinfo_t  info;
    int        have_cfg, enabled, drive;
    plan_t     plan;
    int        reports, flags, losses;
    gpsstate_t g;
} shared_t;

static CRITICAL_SECTION g_cs;
static shared_t g_sh;                 /* written by the worker, under g_cs */
static shared_t g_ui;                 /* the UI thread's copy            */
static const char *holder_name(void)   /* who has the device, from the owner's greeting */
{
    int k = g_ui.via ? g_ui.via : g_ui.in_use;
    return k == 'S' ? "the background service" : k == 'A' ? "another copy of the app" :
           k == 'T' ? "the text screen (tui)" : "another program";
}
static const char *no_device(void)
{
    static char t[64];
    if (!g_ui.in_use) return "No device connected";
    if (g_ui.old == 2) return "The background service has stopped";
    snprintf(t, sizeof t, "In use by %s", holder_name());
    return t;
}
static char     g_serial[64];         /* selected clock, under g_cs      */
static char     g_jobs[32][512];      /* command queue, under g_cs       */
static char     g_job_change[32];     /* those that are a change the user has confirmed */
static int      g_jhead, g_jtail;
static HANDLE   g_job_event, g_thread;
static volatile LONG g_quiet, g_quit, g_busy, g_reconnect;
static volatile LONG g_asked;         /* 1 = the worker has looked for the device: g_ui.in_use and .via count */
static _Thread_local char g_last_out[512];      /* last line this thread printed, for confirm() prompts */
static volatile LONG g_raw_on;        /* the UBX bridge is on: keep the receiver's bytes */
static char     g_raw[32768];         /* receiver bytes not yet passed on, under g_cs */
static int      g_raw_len;

/* ------------------------------------------------------------------ */
/* Terminal output (called from the worker)                             */
/* ------------------------------------------------------------------ */

static DWORD g_worker_tid;                        /* the worker thread, whose output g_quiet mutes */
static void term_post(int kind, const char *s)
{
    if ((g_quiet && GetCurrentThreadId() == g_worker_tid) || !g_hwnd || !*s) return;   /* quiet: the worker only */
    char *p = _strdup(s);
    if (p && !PostMessageA(g_hwnd, WM_APP_TEXT, kind, (LPARAM)p)) free(p);
}

static int term_vpost(int kind, const char *fmt, va_list ap)
{
    char buf[4096];
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    if (g_quiet && GetCurrentThreadId() == g_worker_tid) return n;       /* g_last_out is the command's */
    size_t k = strlen(buf) < sizeof g_last_out ? strlen(buf) : sizeof g_last_out - 1;
    memcpy(g_last_out, buf, k);
    g_last_out[k] = 0;
    if (strstr(buf, "device disconnected")) InterlockedExchange(&g_said_gone, (LONG)(GetTickCount() | 1));
    job_says(buf, kind == TK_ERR);
    term_post(kind, buf);
    return n;
}

/* The core's console output and its confirm question (lbe_io_t hooks, set in WinMain) */
static int term_out(const char *fmt, va_list ap) { return term_vpost(TK_OUT, fmt, ap); }
static int term_err(const char *fmt, va_list ap) { return term_vpost(TK_ERR, fmt, ap); }
static void term_flush(void) { }                   /* the pane shows each piece as it comes */

/* confirm() in the core asks for a line; here the question becomes a message box. */
static char *term_read_line(char *buf, int n)
{
    char q[sizeof g_last_out];
    snprintf(q, sizeof q, "%s", g_last_out);
    char *e = q + strlen(q);
    while (e > q && (e[-1] == ' ' || e[-1] == '\n')) *--e = 0;
    if (e - q >= 5 && !strcmp(e - 5, "[y/N]")) e[-5] = 0;   /* the console's prompt: the buttons ask instead */
    for (e = q + strlen(q); e > q && e[-1] == ' '; ) *--e = 0;
    int yes = MessageBoxA(g_hwnd, q, APP_NAME, MB_YESNO | MB_ICONQUESTION) == IDYES;
    snprintf(buf, n, "%s\n", yes ? "y" : "n");
    term_post(TK_OUT, buf);
    return buf;
}

/* ------------------------------------------------------------------ */
/* Formatting                                                           */
/* ------------------------------------------------------------------ */

static void fmt_hz(char *b, size_t n, double hz)
{
    if (hz >= 1e6)      snprintf(b, n, "%.6f MHz", hz / 1e6);
    else if (hz >= 1e3) snprintf(b, n, "%.6f kHz", hz / 1e3);
    else                snprintf(b, n, "%.3f Hz", hz);
}

static void fmt_plan(char *b, size_t n, const char *head, const plan_t *p)
{
    char f[48];
    freq_t v = plan_freq(p);
    if (v.den == 1) fmt_hz(f, sizeof f, plan_fout(p));
    else { freq_to_text(v, f, sizeof f - 3); strcat(f, " Hz"); }                 /* a fraction is not cut off */
    snprintf(b, n, "%s\r\n"
                   "  Output     %s\r\n"
                   "  GPS ref    %u Hz\r\n"
                   "  N2         %u x %u    VCO %.4f GHz\r\n"
                   "  N1         %u x %u    BWSEL %u",
             head, f, p->gps_hz, p->n2_hs, p->n2_ls, plan_fosc(p) / 1e9, p->n1_hs, p->nc1_ls, p->bw);
}

/* ------------------------------------------------------------------ */
/* Worker thread                                                        */
/* ------------------------------------------------------------------ */

/* here: the device is open, or its owner is there. Without it a confirmed change ends here (-1): the command would open the
   device itself, behind the back of a service that is only restarting. */
static int take_job(char *out, int here)
{
    int got = 0;
    EnterCriticalSection(&g_cs);
    if (g_jhead != g_jtail) {
        memcpy(out, g_jobs[g_jtail], sizeof g_jobs[0]);
        got = g_job_change[g_jtail] && !here ? -1 : 1;
        g_jtail = (g_jtail + 1) % 32;
    }
    LeaveCriticalSection(&g_cs);
    return got;
}

/* nth: the plan's number in the list of "plans", 0 = the first. */
static void post_preview(const char *arg, int nth)
{
    freq_t f, actual;
    plan_t p[20];
    char t[900], head[160], why[400];
    int n;
    if (nth < 1 || nth > 20) nth = 1;
    if (freq_check(arg, &f, why, sizeof why)) snprintf(t, sizeof t, "Preview\r\n%s", why);
    else if ((n = plan_find(f, p, nth, &actual)) < nth)
        snprintf(t, sizeof t, n ? "Preview\r\n  There are only %d plans for this." : "Preview\r\n  No plan found near this frequency.", n);
    else {
        double hz = freq_hz(actual), off = freq_diff(actual, f);
        if (hz < PUB_MIN || freq_diff(actual, (freq_t){ PUB_MAX, 1 }) > 0) snprintf(head, sizeof head, "Preview: OUTSIDE published 400 Hz-810 MHz");
        else if (freq_same(actual, f)) snprintf(head, sizeof head, "Preview: exact, %s VCO range", p[nth - 1].pass == 1 ? "in-spec" : "extended");
        else snprintf(head, sizeof head, fabs(off / hz) < 5e-11 ? "Preview: nearest, %+.4g Hz (%.1g ppb)" : "Preview: nearest, %+.4g Hz (%.1f ppb)",
                      off, off / freq_hz(f) * 1e9);
        fmt_plan(t, sizeof t, head, &p[nth - 1]);
    }
    char *s = _strdup(t);
    if (s && !PostMessageA(g_hwnd, WM_APP_PREVIEW, 0, (LPARAM)s)) free(s);
}

static void post_busy(const char *what)
{
    char *s = what ? _strdup(what) : NULL;
    if (!PostMessageA(g_hwnd, WM_APP_BUSY, what != NULL, (LPARAM)s)) free(s);
}

static DWORD saved_number(const char *name, DWORD fallback);

/* Windows picks where a new window opens; this keeps it inside the work area of that monitor, so a small
   screen does not put its bottom under the taskbar. No larger than the work area, unless the smallest
   size the window allows is larger; then its top left corner stays visible. */
static void fit_work_area(HWND h)
{
    MONITORINFO mi = { .cbSize = sizeof mi };
    RECT r;
    if (!GetWindowRect(h, &r) || !GetMonitorInfoA(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi)) return;
    RECT wa = mi.rcWork;
    int w = r.right - r.left, ht = r.bottom - r.top;
    if (w > wa.right - wa.left) w = wa.right - wa.left;
    if (ht > wa.bottom - wa.top) ht = wa.bottom - wa.top;
    SetWindowPos(h, NULL, 0, 0, w, ht, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    GetWindowRect(h, &r);                                    /* the size it accepted */
    int x = r.left, y = r.top;
    if (r.right > wa.right) x -= r.right - wa.right;
    if (r.bottom > wa.bottom) y -= r.bottom - wa.bottom;
    if (x < wa.left) x = wa.left;
    if (y < wa.top) y = wa.top;
    SetWindowPos(h, NULL, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

/* The NTP page's saved correction, kept within what ntp --delay accepts: before 1.0.1 the page saved
   any number, and a typed ntp then failed. */
static int ntp_saved_delay(void)
{
    LONG ms = (LONG)saved_number("NtpDelay", 0);              /* the page allows a negative delay */
    return ms < -NTP_DELAY_MAX ? -NTP_DELAY_MAX : ms > NTP_DELAY_MAX ? NTP_DELAY_MAX : (int)ms;
}

/* A terminal line may start with the program's name, which is optional, or one of its earlier
   names (gpsdo-config-cli up to 0.0.32, minigps up to 0.0.28). Returns the line after it. */
static const char *skip_program_name(const char *p)
{
    static const char *const names[] = { "lbe-mini-gpsdo-control-cli", "gpsdo-config-cli", "minigps" };
    while (*p == ' ') p++;
    for (int i = 0; i < 3; i++) {
        size_t n = strlen(names[i]);
        if (!_strnicmp(p, names[i], n) && (p[n] == ' ' || !p[n])) {
            for (p += n; *p == ' '; ) p++;
            break;
        }
    }
    return p;
}

/* Run one terminal line through the CLI, exactly as if typed after "lbe-mini-gpsdo-control-cli".
   Typed lines, --exec lines and button commands all come here. ses is the command's place beside the
   open device, or NULL when no device is open. */
static void run_job(session_t *ses, const char *line)
{
    char buf[512], ser[64], *argv[40], delay[16], note[120] = "";
    int argc = 0;
    const char *cmd = skip_program_name(line);
    if (!*cmd || !_stricmp(cmd, "help")) cmd = "--help";   /* the name alone, or help: the command list */
    snprintf(buf, sizeof buf, "%s", cmd);
    EnterCriticalSection(&g_cs);
    snprintf(ser, sizeof ser, "%s", g_serial);
    LeaveCriticalSection(&g_cs);

    argv[argc++] = "lbe-mini-gpsdo-control-cli";
    if (ser[0]) { argv[argc++] = "-s"; argv[argc++] = ser; }   /* a typed -s comes later and wins */
    int first = argc;
    char *p = buf;
    while (*p && argc < 39) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        char *start;
        if (*p == '"') { start = ++p; while (*p && *p != '"') p++; }
        else           { start = p;   while (*p && *p != ' ' && *p != '\t') p++; }
        if (*p) *p++ = 0;
        argv[argc++] = start;
    }
    argv[argc] = NULL;
    if (p[strspn(p, " \t")]) {               /* without its end it would be another command */
        snprintf(note, sizeof note, "The command has too many parts (at most %d). Nothing was run.\n", argc - first);
        term_post(TK_ERR, note);
        return;
    }

    /* plan and set commands also update the GUI preview, whether clicked or typed */
    int c = first;
    for (;;) {
        if (c < argc && (!strcmp(argv[c], "--sim") || !strcmp(argv[c], "--direct") || !strcmp(argv[c], "--read-only") ||
                         !strcmp(argv[c], "--hide-position"))) c++;
        else if (c + 1 < argc && !strcmp(argv[c], "-s")) c += 2;
        else break;
    }
    if (c < argc && (!strcmp(argv[c], "plan") || !strcmp(argv[c], "set")))
        for (int j = c + 1, nth = 0; j < argc; j++) {
            for (int k = c + 1; k + 1 < argc; k++) if (!strcmp(argv[k], "--plan")) nth = atoi(argv[k + 1]);
            if ((!strcmp(argv[j], "-s") || !strcmp(argv[j], "--plan")) && j + 1 < argc) { j++; continue; }
            if (!strcmp(argv[j], "-y") || (argv[j][0] == '-' && argv[j][1] == '-')) continue;
            post_preview(argv[j], nth);                          /* -5 too: the Preview says it is wrong */
            char *f = _strdup(argv[j]);                          /* the Frequency box follows too */
            if (f && !PostMessageA(g_hwnd, WM_APP_FREQ, 0, (LPARAM)f)) free(f);
            break;
        }
    /* a typed ntp uses the correction saved on the NTP page, unless it gives its own --delay */
    if (c < argc && !strcmp(argv[c], "ntp") && argc < 38) {
        int given = 0;
        for (int j = c + 1; j < argc; j++) if (!strcmp(argv[j], "--delay")) given = 1;
        int ms = ntp_saved_delay();
        if (!given && ms) {
            snprintf(delay, sizeof delay, "%d", ms);
            argv[argc++] = "--delay"; argv[argc++] = delay; argv[argc] = NULL;
            snprintf(note, sizeof note, "(using the NTP page's correction of %d ms; add --delay MS to change it)\n", ms);
        }
    }

    char echo[600];
    snprintf(echo, sizeof echo, "lbe-mini-gpsdo-control-cli> %s\n", line);
    term_post(TK_ECHO, echo);
    if (note[0]) term_post(TK_DIM, note);
    int sim_was = g_sim;
    InterlockedExchange(&g_stop, 0);
    InterlockedExchange(&g_busy, 1);
    post_busy(line);
    job_begins(c < argc ? argv[c] : "");
    int rc = ses ? own_job_run(ses, argc, argv) : cli_main(argc, argv);
    g_sim = sim_was;                  /* a typed --sim lasts for that command only */
    InterlockedExchange(&g_busy, 0);
    job_ends(rc);
    post_busy(NULL);
    if (rc && first + 1 < argc && !strcmp(argv[first], "blink"))
        PostMessageA(hBlink, BM_SETCHECK, onoff(argv[first + 1]) == 0 ? BST_CHECKED : BST_UNCHECKED, 0);
    if (rc) { char t[48]; snprintf(t, sizeof t, "[exit code %d]\n", rc); term_post(TK_DIM, t); }
}

static struct { session_t *ses; char line[512]; int stream; volatile LONG done; } g_job;    /* the command that runs; stream: it shows the GPS data itself */

static DWORD WINAPI job_thread(LPVOID arg)
{
    (void)arg;
    run_job(g_job.ses, g_job.line);
    InterlockedExchange(&g_job.done, 1);
    return 0;
}

/* Ask the receiver for the messages the status panel shows. */
static void ubx_all(void)
{
    own_need(0x07, 1);                /* NAV-PVT    */
    own_need(0x22, 1);                /* NAV-CLOCK  */
    own_need(0x04, 1);                /* NAV-DOP    */
    own_need(0x35, 2);                /* NAV-SAT    */
    own_need(0x30, 2);                /* NAV-SVINFO */
    own_need(LEAP_MSG, LEAP_RATE);    /* NAV-TIMELS */
}

/* on: 1 = opened here, or the letter of the owner whose data comes through the channel (sub_open()). All in one
   step: the window must never take another program's device for its own. */
static void set_link(int on, int in_use, int old, const devinfo_t *info)
{
    int via = on > 1 ? on : 0;
    on = on != 0;
    EnterCriticalSection(&g_cs);
    int changed = g_sh.connected != on || g_sh.in_use != in_use || g_sh.via != via || g_sh.old != old;
    g_sh.connected = on;
    g_sh.in_use = in_use;
    g_sh.via = via;
    g_sh.old = old;
    if (on) { g_sh.info = *info; g_sh.have_cfg = 0; g_sh.reports = 0; memset(&g_sh.g, 0, sizeof g_sh.g); }
    LeaveCriticalSection(&g_cs);
    if (changed) PostMessageA(g_hwnd, WM_APP_CONN, on, 0);
}

static void set_connected(int on, int in_use, const devinfo_t *info) { set_link(on, in_use, 0, info); }

/* Once a service has ended the app waits so long for it to come back before it opens the device itself: a restart
   would find the device taken. The second one: after its device was unplugged, from when that is back. The GTK app's
   times, with the same reasons there. */
#define SERVICE_BACK_MS   8000
#define SERVICE_REPLUG_MS 70000

/* What the worker makes of the reports: its own device's, or those of the owner it is subscribed to. */
typedef struct { ubx_t u; gpsstate_t g; int flags, losses, reports; DWORD posted; ready_t ready; } rx_t;     /* ready: that owner's */

/* One report. mono: when the owner got it, 0 = just now, here. live: no command of the terminal shows the same data. */
static void take_report(rx_t *x, const BYTE *b, int len, long long mono, int live)
{
    x->reports++;
    x->losses = b[1];
    x->flags = b[2];
    if (mono) ready_update(&x->ready, x->flags, 1, GetTickCount64(), g_ready_limit_s);
    if (x->flags & 0x80)
        for (int i = 3; i < len; i++) {
            long long was = x->g.pvt_mono;
            ubx_feed(&x->u, b[i], &x->g);
            if (mono && x->g.pvt_mono != was) x->g.pvt_mono = mono;      /* the clocks count from the arrival there */
            if (live) ntp_feed(&g_ntp, &x->g);
        }
    tests_report(&x->g, mono ? &x->ready : NULL);
    dev_seen(&x->g, x->flags);
    if (!live || !(x->flags & 0x80) || len <= 3 || !g_raw_on) return;
    EnterCriticalSection(&g_cs);
    if (g_raw_len + len - 3 <= (int)sizeof g_raw && !(mono && g_sh.their_hide)) {    /* else nobody is reading: drop it */
        memcpy(g_raw + g_raw_len, b + 3, len - 3);
        g_raw_len += len - 3;
    }
    LeaveCriticalSection(&g_cs);
}

/* Hands the state to the window, four times a second. */
static void post_state(rx_t *x)
{
    if (GetTickCount() - x->posted < 250) return;
    x->posted = GetTickCount();
    EnterCriticalSection(&g_cs);
    g_sh.reports = x->reports; g_sh.flags = x->flags; g_sh.losses = x->losses; g_sh.g = x->g;
    LeaveCriticalSection(&g_cs);
    PostMessageA(g_hwnd, WM_APP_STATUS, 0, 0);
}

static void post_config(const plan_t *p, int en, int drv)
{
    EnterCriticalSection(&g_cs);
    g_sh.have_cfg = 1; g_sh.plan = *p; g_sh.enabled = en; g_sh.drive = drv;
    LeaveCriticalSection(&g_cs);
    PostMessageA(g_hwnd, WM_APP_STATUS, 1, 0);
}

/* What the owner sent, for up to 50 ms. 0 = it goes on, else SUB_END or SUB_OLD. *live: its letter, once it has begun. */
static int take_feed(sub_t *sub, rx_t *x, int *live)
{
    sub_event_t e;
    int r = 0, turned;
    for (int n = 0; n < 500 && (r = sub_next(sub, &e, n ? 0 : 50)) == 1; n++)
        switch (e.type) {
        case SUB_INFO:
            memset(x, 0, sizeof *x);
            *live = e.holder ? e.holder : '?';
            EnterCriticalSection(&g_cs);
            g_sh.their_ro = e.read_only;
            g_sh.their_hide = -1;                         /* SUB_SWITCHES comes before the first report, or not at all */
            LeaveCriticalSection(&g_cs);
            set_link(*live, 0, 0, &e.info);
            break;
        case SUB_REPORT:
            EnterCriticalSection(&g_cs);
            if (g_sh.their_hide < 0) g_sh.their_hide = 0;
            LeaveCriticalSection(&g_cs);
            take_report(x, e.data, (int)e.len, e.mono, 1);
            break;
        case SUB_CONFIG: post_config(&e.plan, e.enabled, e.drive); break;
        case SUB_READY:  x->ready = e.ready; break;
        case SUB_SWITCHES:
            EnterCriticalSection(&g_cs);
            g_sh.their_hide = e.hide_pos;
            turned = g_sh.their_ro != e.read_only;             /* a copy of the app: its user can switch it at any time */
            g_sh.their_ro = e.read_only;
            LeaveCriticalSection(&g_cs);
            PostMessageA(g_hwnd, WM_APP_STATUS, 0, 0);
            if (turned) PostMessageA(g_hwnd, WM_APP_SWITCHES, 0, 0);
            break;
        case SUB_BLINK:  PostMessageA(hBlink, BM_SETCHECK, e.blink ? BST_CHECKED : BST_UNCHECKED, 0); break;
        case SUB_HISTORY:
            if (!PostMessageA(g_hwnd, WM_APP_HISTORY, e.len, (LPARAM)e.data)) free(e.data);
            break;
        }
    if (*live) post_state(x);
    return r < 0 ? r : 0;
}

/* While another program has the device, sub is the connection that brings its data; closing that waits for nothing, and
   neither does looking for an owner that does not answer, once the app is to end (own_give_up_on()). */
static DWORD WINAPI worker(LPVOID arg)
{
    (void)arg;
    dev_t_ *d = own_dev();
    static rx_t x;
    sub_t *sub = NULL;
    int open = 0, closing = 0, need_cfg = 0, blink, feed = 0, holder = 0;    /* feed: whose data sub has brought, 0 = none yet */
    DWORD next_try = GetTickCount();
    ULONGLONG quit_at = 0, back_until = 0, old_until = 0;    /* a service may only be restarting; an owner without a feed is asked again */
    ULONGLONG show_at = 0;                                   /* the owner's settings are shown again then */
    HANDLE job = NULL;                                       /* the running command's thread */
    g_worker_tid = GetCurrentThreadId();
    own_give_up_on(&g_quit);
    PostMessageA(g_hwnd, WM_APP_CONN, 0, 0);

    /* at the end the command and the clients get 2 s: WM_CLOSE waits 3 s */
    while (!g_quit || ((open || job) && (!quit_at || GetTickCount64() < quit_at))) {
        if (g_quit && !quit_at) quit_at = GetTickCount64() + 2000;
        if (job && g_job.done) {
            WaitForSingleObject(job, INFINITE);
            CloseHandle(job);
            job = NULL;
            need_cfg = 1;
            if (sub) show_at = GetTickCount64() + 1500;      /* a change comes by itself, within a second; a refused one does not */
            if (open && !g_job.ses) memset(&x.u, 0, sizeof x.u);         /* the reports meanwhile were the command's */
        }
        int other = !job && InterlockedExchange(&g_reconnect, 0);        /* another device was chosen */
        if (open && !closing && (g_quit || other)) {
            closing = 1;
            next_try = GetTickCount();
            InterlockedExchange(&g_asked, 0);                /* who has the device next is open */
            if (!g_quit) set_connected(0, 0, NULL);
        }
        if (sub && other) {
            sub_close(sub);
            sub = NULL;
            next_try = GetTickCount();
            InterlockedExchange(&g_asked, 0);
            set_connected(0, 0, NULL);
        }
        if (other) back_until = old_until = 0;
        if (closing) {
            own_stop();
            if (own_ended()) {
                InterlockedExchange(&g_quiet, 1);
                own_close();
                InterlockedExchange(&g_quiet, 0);
                open = closing = 0;
            } else own_round();
            continue;
        }
        if (!open && !sub && !job && !g_quit && (LONG)(GetTickCount() - next_try) >= 0) {
            char ser[64];
            EnterCriticalSection(&g_cs);
            snprintf(ser, sizeof ser, "%s", g_serial);
            LeaveCriticalSection(&g_cs);
            InterlockedExchange(&g_quiet, 1);
            feed = 0;
            if (GetTickCount64() < back_until) {
                devinfo_t list[16];
                if (enum_devices(list, 16) < 1) {            /* the service ended because the device was unplugged */
                    back_until = GetTickCount64() + SERVICE_REPLUG_MS;
                    next_try = GetTickCount() + 1000;
                    set_connected(0, 0, NULL);
                } else {
                    set_link(0, 'S', 2, NULL);
                    if (!(sub = sub_open(ser[0] ? ser : NULL))) next_try = GetTickCount() + 300;
                }
                InterlockedExchange(&g_quiet, 0);
                continue;
            }
            int r = own_open(ser[0] ? ser : NULL, 'A');
            if (!r) ubx_all();
            InterlockedExchange(&g_quiet, 0);
            if (!r) {
                open = 1; need_cfg = 1; old_until = 0;
                memset(&x, 0, sizeof x);
                set_connected(1, 0, &d->info);
            } else {
                next_try = GetTickCount() + 2000;
                holder = r != OWN_IN_USE ? 0 : own_holder() ? own_holder() : '?';
                if (!holder) old_until = 0;
                set_link(0, holder, holder && old_until, NULL);
                if (holder && GetTickCount64() >= old_until) sub = sub_open(ser[0] ? ser : NULL);
            }
            InterlockedExchange(&g_asked, 1);
        }
        if (open && need_cfg && own_try_lock()) {            /* else a client is changing something: next round */
            plan_t p;
            int en, drv;
            InterlockedExchange(&g_quiet, 1);
            int r = read_config(d, &p, &en, &drv);
            InterlockedExchange(&g_quiet, 0);
            own_unlock();
            if (!r) post_config(&p, en, drv);
            need_cfg = 0;
        }
        if (sub) {
            if (show_at && GetTickCount64() >= show_at) { show_at = 0; PostMessageA(g_hwnd, WM_APP_STATUS, 1, 0); }
            int r = take_feed(sub, &x, &feed);
            if (r) {
                sub_close(sub);
                sub = NULL;
                show_at = 0;
                if (r == SUB_OLD) old_until = GetTickCount64() + 60000;
                next_try = GetTickCount() + (feed ? 300 : 2000);          /* the owner has gone: the device is opened here next */
                if (feed == 'S') back_until = GetTickCount64() + SERVICE_BACK_MS;
                if (GetTickCount64() < back_until) set_link(0, 'S', 2, NULL);
                else if (r == SUB_OLD) set_link(0, holder, 1, NULL);
                else if (feed) { InterlockedExchange(&g_asked, 0); set_connected(0, 0, NULL); }      /* else it does not answer, but has it */
            }
        }
        /* Commands run after connecting and reading the settings, so the panel is filled in first, and after the look at the
           owner: that it has ended must be known before a change is sent to it. */
        int got = !job && !(open && need_cfg) && !g_quit ? take_job(g_job.line, open || (sub && feed)) : 0;
        if (got > 0) {
            g_job.done = 0;
            g_job.ses = open ? own_job() : NULL;
            g_job.stream = reads_stream(g_job.line);
            job = CreateThread(NULL, 0, job_thread, NULL, 0, NULL);
        } else if (got < 0) PostMessageA(g_hwnd, WM_APP_NOT_DONE, 0, 0);
        if (sub) continue;
        if (!open) { WaitForSingleObject(job ? job : g_job_event, job ? 50 : 200); continue; }
        int r = own_round();
        if (r < 0) {                  /* unplugged: go back to looking for it */
            closing = 1;
            next_try = GetTickCount() + 2000;
            InterlockedExchange(&g_asked, 0);
            set_connected(0, 0, NULL);
            continue;
        }
        if (own_changed(&blink)) need_cfg = 1;               /* a client did it: the display follows */
        if (blink >= 0) PostMessageA(hBlink, BM_SETCHECK, blink ? BST_CHECKED : BST_UNCHECKED, 0);
        /* Beside a command of the terminal the reports still come here. The display goes on, except while a command
           such as status shows the same data; the antenna test and the survey always do. */
        int live = !job || (g_job.ses && !g_job.stream);
        if (r == 1 && (live || g_job.ses)) {
            take_report(&x, d->inbuf, d->in_len, 0, live);
            lockoff_round();                                 /* also while a command runs */
        }
        if (live) post_state(&x);
    }
    sub_close(sub);
    if (open) { InterlockedExchange(&g_quiet, 1); own_close(); }     /* a command or client did not end in time */
    return 0;
}

/* ------------------------------------------------------------------ */
/* Terminal pane (UI thread)                                            */
/* ------------------------------------------------------------------ */

static void term_write(const char *s, COLORREF c)
{
    static wchar_t w[8192];
    if (MultiByteToWideChar(CP_ACP, 0, s, -1, w, 8192) <= 0) return;
    CHARRANGE cr = { -1, -1 };
    SendMessageW(hTerm, EM_EXSETSEL, 0, (LPARAM)&cr);
    CHARFORMAT2W cf = { .cbSize = sizeof cf, .dwMask = CFM_COLOR, .crTextColor = c };
    SendMessageW(hTerm, EM_SETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);
    SendMessageW(hTerm, EM_REPLACESEL, FALSE, (LPARAM)w);
}

/* Normal output is coloured like a status line: red for faults, green for good news. */
static void term_text(int kind, const char *s)
{
    static const struct { const char *t; COLORREF c; } hl[] = {
        { "NO SIGNAL", C_RED }, { "UNLOCKED", C_RED }, { "not available", C_RED },
        { "locked", C_GREEN }, { "Written and verified.", C_GREEN }, { "Applied and verified.", C_GREEN },
        { "ALERT", C_RED }, { "RECOVERED", C_GREEN },
    };
    GETTEXTLENGTHEX gl = { GTL_NUMCHARS, 1200 };
    if (SendMessageW(hTerm, EM_GETTEXTLENGTHEX, (WPARAM)&gl, 0) > 400000) {   /* keep the scrollback bounded */
        CHARRANGE cr = { 0, 100000 };
        SendMessageW(hTerm, EM_EXSETSEL, 0, (LPARAM)&cr);
        SendMessageW(hTerm, EM_REPLACESEL, FALSE, (LPARAM)L"");
    }
    if (kind == TK_ERR)       term_write(s, C_RED);
    else if (kind == TK_ECHO) term_write(s, C_CYAN);
    else if (kind == TK_DIM)  term_write(s, C_DIM);
    else {
        char part[4096];
        const char *p = s;
        while (*p) {
            const char *best = NULL;
            int bi = 0;
            for (int i = 0; i < (int)(sizeof hl / sizeof hl[0]); i++) {
                const char *q = strstr(p, hl[i].t);
                if (q && (!best || q < best)) { best = q; bi = i; }
            }
            if (!best) { term_write(p, C_TEXT); break; }
            if (best > p) { snprintf(part, sizeof part, "%.*s", (int)(best - p), p); term_write(part, C_TEXT); }
            term_write(hl[bi].t, hl[bi].c);
            p = best + strlen(hl[bi].t);
        }
    }
    SendMessageW(hTerm, WM_VSCROLL, SB_BOTTOM, 0);
}

/* 1 = it will run. */
/* change: confirmed by the user, see change() */
static int enqueue_as(const char *cmd, int change)
{
    if (strlen(cmd) >= sizeof g_jobs[0]) {               /* cut short it would be another command */
        term_post(TK_ERR, "The command is too long (at most 511 bytes), probably because of the file's path. Nothing was run.\n");
        return 0;
    }
    EnterCriticalSection(&g_cs);
    int next = (g_jhead + 1) % 32, full = next == g_jtail;
    if (!full) {
        snprintf(g_jobs[g_jhead], sizeof g_jobs[0], "%s", cmd);
        g_job_change[g_jhead] = (char)change;
        g_jhead = next;
    }
    LeaveCriticalSection(&g_cs);
    if (full) term_post(TK_ERR, "Too many commands are waiting. The last one was not taken.\n");
    SetEvent(g_job_event);
    return !full;
}

static int enqueue(const char *cmd) { return enqueue_as(cmd, 0); }

/* A window's text in the app's code page (UTF-8), cut at a whole character and always ended.
   Returns 1 if all of it fitted. GetWindowTextA is not used: it can fill the buffer with
   non-ASCII text and leave it without its end, and edit limits count characters, not bytes. */
static int win_text(HWND h, char *buf, int n)
{
    if (n <= 0) return 0;
    buf[0] = 0;
    int wn = GetWindowTextLengthW(h) + 1;
    wchar_t sw[512], *w = wn <= 512 ? sw : malloc(wn * sizeof *w);
    if (!w) return 0;
    int got = GetWindowTextW(h, w, wn);
    if (got < 0) got = 0;
    int c = got, k = got ? WideCharToMultiByte(CP_ACP, 0, w, c, NULL, 0, NULL, NULL) : 0, fits = k < n;
    if (!fits) {                                    /* cut: the most whole characters that fit */
        c = got < n - 1 ? got : n - 1;
        while (c > 0 && (k = WideCharToMultiByte(CP_ACP, 0, w, c, NULL, 0, NULL, NULL)) > n - 1) c--;
        if (c > 0 && IS_HIGH_SURROGATE(w[c - 1])) c--;
        k = c ? WideCharToMultiByte(CP_ACP, 0, w, c, NULL, 0, NULL, NULL) : 0;
    }
    if (k > 0) k = WideCharToMultiByte(CP_ACP, 0, w, c, buf, n - 1, NULL, NULL);
    buf[k > 0 ? k : 0] = 0;
    if (w != sw) free(w);
    return fits;
}

#define INPUT_MAX 500                 /* a terminal line, in characters; the command queue holds 511 bytes */
static char g_hist[32][512];
static int  g_nhist, g_hpos;

static void submit_input(void)
{
    char line[3 * INPUT_MAX + 1];                        /* UTF-8: up to 3 bytes a character */
    int fits = win_text(hInput, line, sizeof line);
    char *p = line;
    while (*p == ' ') p++;
    for (char *e = p + strlen(p); e > p && e[-1] == ' '; ) *--e = 0;
    if (!*p) return;
    if (!fits || strlen(p) >= sizeof g_hist[0]) {        /* refused as it is, not run cut short */
        term_text(TK_ERR, "That line is too long to run: at most 511 bytes (fewer characters outside plain English letters). Nothing was run.\n");
        return;
    }
    if (g_nhist == 32) { memmove(g_hist[0], g_hist[1], sizeof g_hist[0] * 31); g_nhist--; }
    snprintf(g_hist[g_nhist++], sizeof g_hist[0], "%s", p);
    g_hpos = g_nhist;
    SetWindowTextA(hInput, "");

    const char *q = skip_program_name(p);                /* run_job does the same; needed here for clear */
    if (!_stricmp(q, "clear") || !_stricmp(q, "cls")) { SetWindowTextW(hTerm, L""); return; }
    enqueue(p);
}

static void history_step(int dir)
{
    if (!g_nhist) return;
    g_hpos += dir;
    if (g_hpos < 0) g_hpos = 0;
    if (g_hpos >= g_nhist) { g_hpos = g_nhist; SetWindowTextA(hInput, ""); return; }
    SetWindowTextA(hInput, g_hist[g_hpos]);
    SendMessageA(hInput, EM_SETSEL, INPUT_MAX, INPUT_MAX);
}

/* Enter in the terminal input runs the line; in the frequency box it calculates. */
static LRESULT CALLBACK edit_sub(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref)
{
    (void)ref;
    int ctrl = GetKeyState(VK_CONTROL) & 0x8000;
    if (m == WM_GETDLGCODE && l) {
        const MSG *msg = (const MSG *)l;
        if (msg->message == WM_KEYDOWN && (msg->wParam == VK_RETURN || (id == 1 && (msg->wParam == VK_UP || msg->wParam == VK_DOWN))))
            return DLGC_WANTALLKEYS | DefSubclassProc(h, m, w, l);
    }
    if (m == WM_CHAR && w == '\r') return 0;
    if (m == WM_KEYDOWN) {
        if (w == VK_RETURN) {
            if (id == 1) submit_input();
            else SendMessageA(g_hwnd, WM_COMMAND, ID_CALC, 0);
            return 0;
        }
        if (id == 1 && (w == VK_UP || w == VK_DOWN)) { history_step(w == VK_UP ? -1 : 1); return 0; }
        if (id == 1 && ctrl && w == 'C' && g_busy) {
            DWORD a, b;
            SendMessageA(h, EM_GETSEL, (WPARAM)&a, (LPARAM)&b);
            if (a == b) { InterlockedExchange(&g_stop, 1); return 0; }
        }
        if (id == 1 && ctrl && w == 'L') { SetWindowTextW(hTerm, L""); return 0; }
    }
    return DefSubclassProc(h, m, w, l);
}

/* ------------------------------------------------------------------ */
/* Status panel                                                         */
/* ------------------------------------------------------------------ */

static void charts_refresh(void);
static int g_export_bad;               /* exit code of --export-csv and --export-pdf */

static void relayout(void);
static void set_text(HWND h, const char *s)
{
    char cur[1024];
    win_text(h, cur, sizeof cur);
    if (strcmp(cur, s)) SetWindowTextA(h, s);
}

static int g_paused;                  /* a terminal status, log or watch command owns the GPS stream */
static int g_stream_job;              /* one runs; beside another owner the live data goes on all the same */

/* ------------------------------------------------------------------ */
/* History and recording (UI thread only, so no locking)                */
/* ------------------------------------------------------------------ */

#include "charts-history.c"
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"             /* of this only hist_head_t, hist_newest() and hist_replace() are used here */
#include "../core/lbe-mini-gpsdo-control-histfile.c"
#pragma GCC diagnostic pop

/* Saving and loading. Only one copy of the app writes the files; a second copy only reads them.
   Beside another owner of the device this stays so: the copy that writes the folder keeps its own history, now with
   the samples it gets through that owner, and never takes the owner's in, so history.bin only ever holds what this
   app itself has seen. A copy that writes nothing (hist_take()) shows the history of a service that keeps one. */
static char g_hist_dir[MAX_PATH];         /* empty = not saved */
static int g_keep_hist = 1, g_hist_owner, g_hist_readonly;
static HANDLE g_hist_mutex;
static char g_hist_note[MAX_PATH * 2 + 300];      /* why the saved history could not be read, for the terminal */

static void hist_file(char *p, size_t n) { snprintf(p, n, "%s\\history.bin", g_hist_dir); }

static int hist_save(void)
{
    char path[MAX_PATH + 16], tmp[MAX_PATH + 24];
    if (!g_hist_dir[0] || !g_keep_hist || !g_hist_owner || g_hist_readonly) return 0;
    hist_file(path, sizeof path);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return 1;
    hist_head_t h = { { 'L', 'B', 'E', 'H', 'I', 'S', 'T', '1' }, sizeof(sample_t), sizeof(acc_t), TIERS };
    int ok = fwrite(&h, sizeof h, 1, f) == 1;
    for (int t = 0; ok && t < TIERS; t++) {
        unsigned hd[3] = { tier_def[t].step, g_ring[t].n, g_acc[t].n != 0 };
        ok = fwrite(hd, sizeof hd, 1, f) == 1 && fwrite(&g_acc[t], sizeof(acc_t), 1, f) == 1;
        for (unsigned i = 0; ok && i < g_ring[t].n; i++) ok = fwrite(ring_at(t, i), sizeof(sample_t), 1, f) == 1;
    }
    ok = fclose(f) == 0 && ok;
    if (!ok) { DeleteFileA(tmp); return 1; }
    return MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) ? 0 : 1;
}

static void hist_load(void)
{
    char path[MAX_PATH + 16];
    hist_file(path, sizeof path);
    FILE *f = fopen(path, "rb");
    if (!f) return;
    hist_head_t h;
    int ok = fread(&h, sizeof h, 1, f) == 1 && !memcmp(h.magic, "LBEHIST1", 8) && h.sample_size == sizeof(sample_t) &&
             h.acc_size == sizeof(acc_t) && h.tiers == TIERS;
    int t = 0;
    for (; ok && t < TIERS; t++) {
        unsigned hd[3];
        ok = fread(hd, sizeof hd, 1, f) == 1 && hd[0] == tier_def[t].step && hd[1] <= tier_def[t].cap &&
             g_ring[t].a && fread(&g_acc[t], sizeof(acc_t), 1, f) == 1;
        if (ok && hd[1]) ok = fread(g_ring[t].a, sizeof(sample_t), hd[1], f) == hd[1];
        if (ok) { g_ring[t].n = hd[1]; g_ring[t].next = hd[1] % tier_def[t].cap; }
    }
    fclose(f);
    if (!ok) {
        /* Keep the copies that were read whole; only the damaged one and those after it start empty. */
        int kept = t > 0 ? t - 1 : 0;
        if (kept == 0) hist_reset();
        else
            for (int k = kept; k < TIERS; k++) {
                g_ring[k].n = g_ring[k].next = 0;
                memset(&g_acc[k], 0, sizeof g_acc[k]);
            }
        /* The next save would overwrite the file: the writing copy keeps it under another name first. */
        if (g_hist_owner && !g_hist_readonly) {
            char bad[MAX_PATH + 48];
            SYSTEMTIME st;
            GetLocalTime(&st);
            snprintf(bad, sizeof bad, "%s\\history-%04u%02u%02u-%02u%02u%02u.bad", g_hist_dir,
                     st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
            int moved = MoveFileExA(path, bad, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
            snprintf(g_hist_note, sizeof g_hist_note,
                     "The history file %s could not be read in full (damaged, or from another version). %s%s%s%s\n",
                     path, kept ? "What could be read is kept. " : "The history starts empty. ",
                     moved ? "The old file is kept as " : "The old file could not be renamed, so history is not saved this run.",
                     moved ? bad : "", moved ? "." : "");
            if (!moved) g_hist_readonly = 1;            /* never overwrite a file that could not be kept */
        } else
            snprintf(g_hist_note, sizeof g_hist_note, "The history file %s could not be read in full (damaged, or from another version).\n", path);
    }
    g_hist_ver++;
}

static unsigned hash_str(const char *s)
{
    unsigned h = 2166136261u;
    for (; *s; s++) h = (h ^ (unsigned char)(*s | 0x20)) * 16777619u;
    return h;
}

/* Where the history lives: %LOCALAPPDATA%\lbe-mini-gpsdo-control, or --history-dir. The simulator
   keeps nothing on disk unless it is given a directory. */
static void hist_open(const char *dir_arg)
{
    for (int t = 0; t < TIERS; t++)
        if (!g_ring[t].a) g_ring[t].a = calloc(tier_def[t].cap, sizeof(sample_t));
    if (dir_arg && *dir_arg) {
        snprintf(g_hist_dir, sizeof g_hist_dir, "%s", dir_arg);
        size_t n = strlen(g_hist_dir);
        while (n > 3 && (g_hist_dir[n - 1] == '\\' || g_hist_dir[n - 1] == '/')) g_hist_dir[--n] = 0;
    } else if (!g_sim) {
        const char *base = getenv("LOCALAPPDATA");
        if (!base || !*base) return;
        snprintf(g_hist_dir, sizeof g_hist_dir, "%s\\lbe-mini-gpsdo-control", base);
    } else
        return;
    CreateDirectoryA(g_hist_dir, NULL);
    char name[96];
    snprintf(name, sizeof name, "Local\\lbe-mini-gpsdo-control-history-%08x", hash_str(g_hist_dir));
    /* The writer holds the mutex until it exits. Testing only whether the mutex existed would leave
       no writer at all once the first copy closed while a read-only copy still ran. An export only
       reads, so it never takes the mutex. A copy that starts read-only stays so: taking over later
       would overwrite the newer file of the copy that closed. */
    g_hist_mutex = CreateMutexA(NULL, FALSE, name);
    DWORD wr = g_hist_mutex && !g_hist_readonly ? WaitForSingleObject(g_hist_mutex, 0) : WAIT_FAILED;
    g_hist_owner = wr == WAIT_OBJECT_0 || wr == WAIT_ABANDONED;
    if (g_keep_hist) hist_load();
}

static void hist_clear_all(void)
{
    hist_reset();
    if (g_hist_dir[0] && g_hist_owner) {
        char path[MAX_PATH + 16];
        hist_file(path, sizeof path);
        DeleteFileA(path);
    }
}

/* The history of a service has come, as the bytes of history.bin: into the graphs, with this copy's newer samples behind
   it. Only where nothing is saved from the graphs, now or later: a second copy, or the simulator without a folder. */
static int g_hist_theirs;
static char g_hist_of[192];               /* whose samples the graphs have */
static void hist_take(BYTE *b, size_t n)
{
    if (!g_hist_dir[0] || !g_hist_owner) {
        if (*g_hist_of && strcmp(g_hist_of, g_ui.info.serial)) hist_reset();      /* the service has another device now: this app's samples are not of that one */
        snprintf(g_hist_of, sizeof g_hist_of, "%s", g_ui.info.serial);
        int kept = hist_replace(b, n);
        if (kept >= 0 && !g_hist_theirs) term_post(TK_ERR, kept ? "The history from the service could not be read in full: the graphs show a part of it.\n"
                                                   : "The history from the service could not be read: the graphs show only the last hour at most.\n");
        g_hist_theirs = 1;
        charts_refresh();
    }
    free(b);
}

#include "charts-demo.c"
enum { VIEW_SATS, VIEW_HIST, VIEW_SKY, VIEW_POS, VIEW_XY, VIEW_DASH, VIEW_STAB, VIEW_COUNT };
static int g_compact;                  /* a dashboard tile: no key beside the plot */
static void show_page(int page);
static int      g_view;                                   /* what the chart area shows */
static int      g_inset;                /* room for the Enlarge button while drawing the main chart */
static FILE    *g_log;
static int      g_log_rows;
static char     g_log_path[MAX_PATH];

static void record_label(void)
{
    char t[MAX_PATH + 64] = "";
    if (g_log) {
        const char *name = strrchr(g_log_path, '\\');
        (void)name;                       /* the terminal shows the file name; room is short here */
        snprintf(t, sizeof t, "Rec: %d rows", g_log_rows);
    }
    set_text(hRecLbl, t);
}

static void record_stop(void)
{
    if (!g_log) return;
    char t[MAX_PATH + 64];
    snprintf(t, sizeof t, "Recording stopped: %d rows in %s\n", g_log_rows, g_log_path);
    fclose(g_log);
    g_log = NULL;
    term_post(TK_DIM, t);
    SetWindowTextA(hRecord, "Record log...");
    record_label();
}

static void record_start(const char *path)
{
    char t[MAX_PATH + 128];
    record_stop();
    g_log = log_open(path);
    if (!g_log) {
        snprintf(t, sizeof t, "Cannot write %s:\n%s.", path, log_why);
        MessageBoxA(g_hwnd, t, "Record log", MB_OK | MB_ICONWARNING);
        return;
    }
    snprintf(g_log_path, sizeof g_log_path, "%s", path);
    g_log_rows = 0;
    snprintf(t, sizeof t, "Recording to %s\n", path);
    term_post(TK_DIM, t);
    SetWindowTextA(hRecord, "Stop recording");
    record_label();
}

static void record_ask(void)
{
    char path[MAX_PATH];
    log_default_name(path, sizeof path);
    OPENFILENAMEA o = { .lStructSize = sizeof o };
    o.hwndOwner = g_hwnd;
    o.lpstrFilter = "CSV files (*.csv)\0*.csv\0All files\0*.*\0";
    o.lpstrFile = path;
    o.nMaxFile = sizeof path;
    o.lpstrDefExt = "csv";
    o.lpstrTitle = "Record log (an existing file is added to)";
    o.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
    if (GetSaveFileNameA(&o)) record_start(path);
}

/* ------------------------------------------------------------------ */
/* Alerts: the CLI decides when; the app shows them                     */
/* ------------------------------------------------------------------ */

static startup_t  g_su;
static int        g_acquiring;
static holdover_t g_ho;
static long       g_ho_s = -1;        /* seconds in holdover, -1 = not */

/* Follow holdover from the same status updates the panel shows. */
static void holdover_tick(void)
{
    static DWORD last;
    DWORD now = GetTickCount();
    if (!g_ui.connected) {
        memset(&g_ho, 0, sizeof g_ho);
        memset(&g_su, 0, sizeof g_su);
        g_ho_s = -1;
        g_acquiring = 0;
        return;
    }
    if (!g_ui.reports || g_paused) { g_ho_s = -1; return; }
    if (now - last > ALERT_GAP_MS) g_ho.active = 0;          /* not watched meanwhile: count again */
    last = now;
    g_ho_s = holdover_update(&g_ho, g_ui.flags, now);

    const char *hint;
    g_acquiring = startup_update(&g_su, g_ui.flags, now, &hint);
    if (hint) {
        char t[200];
        snprintf(t, sizeof t, "%s\n", hint);
        term_post(TK_ERR, t);
        SendMessageA(hStatus, SB_SETTEXTA, 1,                /* the full hint is in the terminal */
                     (LPARAM)((g_ui.flags & 1) ? "No GPS signal: check the antenna" : "PLL not locked: see the terminal"));
    }
}

static monitor_t g_mon;
static int       g_lost_clock;        /* a "disconnected" alert is outstanding */
static int       g_lost_theirs;       /* and the device was lost by another owner, which has said so itself */
static int       g_lost_ours;         /* and this app has acted on it: so it does on the return, whoever has the device then */
static int       g_was_via;           /* whose data the app had last (g_ui.via) */
static DWORD     g_lost_at;           /* without a device since then, 0 = not */
static int       alert_ours(void);    /* pages-alerts.c: this alert is the app's to act on */

static void alert_actions(int raised, const char *line, int act);   /* Alerts page, further down */

static void alert_show(int raised, const char *line)
{
    int ours = g_lost_clock ? g_lost_ours : alert_ours();
    alert_record(raised, line, ours);
    alert_actions(raised, line, ours);
    char t[340];
    snprintf(t, sizeof t, "%s\n", line);
    if (!g_alert_told) term_post(TK_OUT, t);
    SendMessageA(hStatus, SB_SETTEXTA, 1, (LPARAM)line);
    tray_notify(raised ? NIIF_WARNING : NIIF_INFO, raised ? APP_NAME " alert" : APP_NAME, line);
    if (!raised) return;
    FLASHWINFO fw = { sizeof fw, g_hwnd, FLASHW_TRAY | FLASHW_TIMERNOFG, 0, 0 };
    FlashWindowEx(&fw);
    if (SendMessageA(hSound, BM_GETCHECK, 0, 0) == BST_CHECKED) MessageBeep(MB_ICONWARNING);
}

/* A different clock was chosen: what was known about the old one no longer applies. */
static void alert_reset(void)
{
    memset(&g_mon, 0, sizeof g_mon);
    memset(&g_ho, 0, sizeof g_ho);
    memset(&g_su, 0, sizeof g_su);
    g_ho_s = -1;
    g_acquiring = 0;
    g_lost_clock = 0;
    g_lost_theirs = 0;
    g_was_via = 0;
    g_released = 1;
}

static void alert_connection(void)
{
    char line[128];
    if (g_ui.connected) { g_was_via = g_ui.via; g_lost_at = 0; }
    else if (!g_lost_at) g_lost_at = GetTickCount() | 1;
    /* an owner that stops or restarts hands the device over: an alert only if the app has not got it within 15 s */
    if (!g_ui.connected && g_mon.last && !g_lost_clock && (!g_was_via || (LONG)(GetTickCount() - g_lost_at) > 15000)) {
        g_lost_clock = 1;
        g_lost_theirs = g_was_via && g_was_via != 'T';          /* that program has said so itself */
        g_lost_ours = alert_ours();
        alert_text(line, sizeof line, "ALERT", "device disconnected");
        g_alert_told = g_job_tells || (g_said_gone && GetTickCount() - (DWORD)g_said_gone < 5000);     /* log and watch end with it and say so */
        alert_show(1, line);
        g_alert_told = 0;
    } else if (g_ui.connected && g_lost_clock) {
        alert_text(line, sizeof line, "RECOVERED", "device connected again");
        alert_show(0, line);
        g_lost_clock = 0;
        g_lost_theirs = 0;
    }
}

/* Once a second: keep a history sample and, when recording, write a CSV row. */
static void take_sample(void)
{
    static DWORD last, last_save;
    DWORD now = GetTickCount();
    if (!g_ui.connected || !g_ui.reports || g_paused || now - last < 950) return;
    last = now;
    if (!*g_hist_of) snprintf(g_hist_of, sizeof g_hist_of, "%s", g_ui.info.serial);

    const gpsstate_t *g = &g_ui.g;
    g_alert_told = g_job_tells;                                /* log or watch, through the owner of the device: see job_watch() */
    if (!g_released) monitor_check(&g_mon, g_ui.flags, g, &g_alert_cfg, alert_show);     /* else this is still the one before */
    g_alert_told = 0;
    sample_t sv = { 0 }, *s = &sv;
    int sat = g->nsat && now - g->sat_tick < LOG_STALE_MS;
    double avg = sat ? avg_used_cno(g) : 0;
    s->utc = (unsigned)hist_utc();
    s->n = 1;
    s->best = sat ? (float)g->best_cno : -1;
    s->avg = avg > 0 ? (float)avg : -1;
    s->have_drift = g->have_clk && now - g->clk_tick < LOG_STALE_MS;
    s->drift = (float)g->clk_drift_nss;
    s->gps_lost_s = (g_ui.flags & 1) != 0;
    s->pll_unlocked_s = (g_ui.flags & 2) != 0;
    s->startup = ((g_ui.flags & 1) && !g_su.seen_signal) | ((g_ui.flags & 2) && !g_su.seen_lock) << 1;
    /* bits 2 and 3, a real loss, as the averaged samples carry them: so a loss straight after a gap
       in the samples counts in the short ranges too */
    if (s->gps_lost_s && !(s->startup & 1)) s->startup |= 4;
    if (s->pll_unlocked_s && !(s->startup & 2)) s->startup |= 8;
    s->gps_losses = (s->startup & 4) != 0;
    s->pll_losses = (s->startup & 8) != 0;
    s->edge = EDGE_KNOWN | (s->gps_losses ? EDGE_GPS_FIRST | EDGE_GPS_LAST : 0) | (s->pll_losses ? EDGE_PLL_FIRST | EDGE_PLL_LAST : 0);
    s->holdover_s = g_ho_s >= 0;
    s->used = sat ? (float)g->sats_used : -1;
    s->seen = sat ? (float)g->sats_seen : -1;
    {
        int count[7] = { 0 };
        for (int i = 0; sat && i < g->nsat; i++)
            if (g->sat_cno[i] > 0) {
                int n = gnss_index(g->sat_sys[i]);
                s->sys_cno[n] += (float)g->sat_cno[i];
                count[n]++;
            }
        for (int n = 0; n < 7; n++)
            if (count[n]) s->sys_cno[n] /= (float)count[n];
    }
    s->have_pos = g->have_pvt && now - g->pvt_tick < LOG_STALE_MS && (g->fix == 3 || g->fix == 4);
    s->lat = g->lat; s->lon = g->lon; s->alt = (float)g->alt;
    /* the second in which the service's history ends is already in it */
    if (!g_hist_theirs || s->utc > hist_newest() || hist_newest() - s->utc > 10) hist_feed(s);
    if (!last_save) last_save = now;                    /* the first save comes five minutes after the first sample */
    if (now - last_save > 300000) { last_save = now; hist_save(); }

    if (g_log) {
        if (log_row(g_log, g_ui.flags, g_ui.losses, g, g_ho_s)) {
            record_stop();
            MessageBoxA(g_hwnd, "Writing the log failed. Recording has stopped.", "Record log", MB_OK | MB_ICONWARNING);
        } else {
            g_log_rows++;
            record_label();
        }
    }
}

#include "charts-history-draw.c"

static int led_state(HWND h)          /* 0 unknown, 1 good, 2 fault, 3 holdover, 4 acquiring */
{
    if (!g_ui.connected || !g_ui.reports || g_paused) return 0;
    int bit = h == hGps ? 1 : 2;
    if (h == hGps && g_ho_s >= 0) return 3;
    if (h == hGps && g_acquiring && (g_ui.flags & 1)) return 4;
    return (g_ui.flags & bit) ? 2 : 1;
}

static void update_status(void)
{
    char t[512];
    const gpsstate_t *g = &g_ui.g;
    int st = led_state(hGps);
    if (st == 3) {
        if (g_ho_s < 3600) snprintf(t, sizeof t, "HOLDOVER %ld:%02ld", g_ho_s / 60, g_ho_s % 60);
        else snprintf(t, sizeof t, "HOLDOVER %ldh%02ldm", g_ho_s / 3600, g_ho_s / 60 % 60);
        set_text(hGps, t);
    } else if (st == 4) {
        unsigned long sec = (GetTickCount() - g_su.start) / 1000;
        snprintf(t, sizeof t, "ACQUIRING %lu:%02lu", sec / 60, sec % 60);
        set_text(hGps, t);
    } else set_text(hGps, st == 0 ? "-" : st == 1 ? "SIGNAL OK" : "NO SIGNAL");
    st = led_state(hPll);
    set_text(hPll, st == 0 ? "-" : st == 1 ? "LOCKED" : "UNLOCKED");
    InvalidateRect(hGps, NULL, TRUE);
    InvalidateRect(hPll, NULL, TRUE);
    tray_tip();
    if (g_ui.connected && g_ui.reports && !g_paused) snprintf(t, sizeof t, "Signal losses: %d", g_ui.losses);
    else t[0] = 0;
    set_text(hLoss, t);

    if (!g_ui.connected) set_text(hInfo, "-\r\n-\r\n-\r\n-\r\n-");
    else if (g_paused) set_text(hInfo, "paused while a status, log, watch, sky or\r\nantenna command reads the GPS data\r\n-\r\n-\r\n-");
    else {
        static const char *fx[] = { "no fix", "dead reckoning", "2D fix", "3D fix", "GNSS + DR", "time only" };
        char fix[64], utc[64], pos[96], clk[96], sats[96];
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
        if (g->have_clk) snprintf(clk, sizeof clk, "drift %ld ns/s, accuracy %lu ps/s", g->clk_drift_nss, g->facc_ps);
        else snprintf(clk, sizeof clk, "-");
        if (g->nsat) snprintf(sats, sizeof sats, "%d in view, %d used, best C/N0 %d dBHz", g->sats_seen, g->sats_used, g->best_cno);
        else snprintf(sats, sizeof sats, "-");
        snprintf(t, sizeof t, "%s\r\n%s\r\n%s\r\n%s\r\n%s", fix, utc, pos, clk, sats);
        set_text(hInfo, t);
    }

    /* The device thread posts four times a second, but the receiver sends about once a second and the
       history grows once a second: redraw the charts only when what they show has changed, the
       data at most about once a second and the GPS and PLL state at once. */
    static gpsstate_t drawn_g;
    static unsigned drawn_ver;
    static char drawn_state[200];
    static DWORD drawn_at;
    char state[200], a[64], b[64], c[64];
    win_text(hGps, a, sizeof a); win_text(hPll, b, sizeof b); win_text(hLoss, c, sizeof c);
    snprintf(state, sizeof state, "%d %d %d %s|%s|%s", g_ui.connected, g_ui.reports > 0, g_paused, a, b, c);
    int data = drawn_ver != g_hist_ver || memcmp(&drawn_g, g, sizeof drawn_g);
    if (strcmp(state, drawn_state) || (data && GetTickCount() - drawn_at >= 900)) {
        snprintf(drawn_state, sizeof drawn_state, "%s", state);
        drawn_g = *g;
        drawn_ver = g_hist_ver;
        drawn_at = GetTickCount();
        charts_refresh();
    }
}

static void update_config(void)
{
    char t[512];
    if (!g_ui.connected) {
        if (g_ui.in_use) snprintf(t, sizeof t, g_ui.old == 2 ? "Running on the device\r\n  (%s has stopped)" : "Running on the device\r\n  (%s is using it)", holder_name());
        set_text(hCurPlan, g_ui.in_use ? t : "Running on the device\r\n  (no device connected)");
        return;
    }
    if (!g_ui.have_cfg) { set_text(hCurPlan, "Running on the device\r\n  (reading...)"); return; }
    fmt_plan(t, sizeof t, "Running on the device", &g_ui.plan);
    set_text(hCurPlan, t);
    SendMessageA(hOutput, BM_SETCHECK, g_ui.enabled ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageA(hDrive, CB_SETCURSEL, g_drive_on >= 0 ? g_drive_on : g_ui.drive, 0);
}

static int g_conn_two;                         /* the line under the device selector has two rows */
static void update_conn(void)
{
    char t[300];
    const devinfo_t *i = &g_ui.info;
    if (g_ui.connected)
        snprintf(t, sizeof t, "%.60s   serial %.20s   firmware %x.%02x%s%s", i->product, i->serial, i->version >> 8, i->version & 0xFF,
                 g_ui.via ? "\r\nLive data through " : "", g_ui.via ? holder_name() : "");
    else if (g_ui.in_use && g_ui.old == 2)
        snprintf(t, sizeof t, "The background service has stopped.\r\nThis app opens the device itself soon, unless the service is back by then.");
    else if (g_ui.in_use && g_ui.old)
        snprintf(t, sizeof t, "%c%s is using the device, in an earlier version that sends this app no data.\r\nRestart it with this version.",
                 toupper((unsigned char)holder_name()[0]), holder_name() + 1);
    else if (g_ui.in_use == 'S')
        snprintf(t, sizeof t, "The background service is using the device. Stop the service, or use the command line.");
    else if (g_ui.in_use)
        snprintf(t, sizeof t, "%c%s is using the device. Close it, or use the command line.",
                 toupper((unsigned char)holder_name()[0]), holder_name() + 1);
    else
        snprintf(t, sizeof t, "No device connected. Plug one in, or start with --sim to use the simulator.");
    set_text(hConn, t);
    int two = strchr(t, '\n') != NULL;
    if (two != g_conn_two) { g_conn_two = two; relayout(); }
    SendMessageA(hStatus, SB_SETTEXTA, 2, (LPARAM)(g_ui.via == 'S' ? "Live through the service" : g_ui.via == 'A' ? "Live through another app" :
                 g_ui.via == 'T' ? "Live through tui" : g_ui.via ? "Live through a program" : g_sim ? "Simulated device" : "USB HID 1DD2:2211"));
    BOOL en = g_ui.connected;
    EnableWindow(hOutput, en); EnableWindow(hDrive, en); EnableWindow(hBlink, en);
    EnableWindow(hWrite, en); EnableWindow(hFactory, en);
    EnableWindow(hSave, en); EnableWindow(hLoad, en);
    EnableWindow(hAntenna, en);
    alerts_conn();
    update_config();
    update_status();
}

#include "charts-sky.c"

/* sky.bin goes with history.bin: the same folder, and the same copy of the app writes it, while
   "Keep history" is on; the clear button always clears. */
static int sky_may(void) { return g_hist_dir[0] && g_hist_owner && !g_hist_readonly; }

/* The colour of the window behind the cards. */
static COLORREF page_colour(void) { return g_dark ? D_BG : GetSysColor(COLOR_BTNFACE); }

#include "charts-bars.c"

/* Copies a block of device pixels between two DCs, whatever scaling either has. */
static void copy_pixels(HDC to, int tx, int ty, HDC from, int fx, int fy, int w, int h)
{
    int st = SaveDC(to), sf = SaveDC(from);
    HDC dcs[2] = { to, from };
    for (int i = 0; i < 2; i++) {
        SetMapMode(dcs[i], MM_TEXT);
        SetViewportOrgEx(dcs[i], 0, 0, NULL);
        SetWindowOrgEx(dcs[i], 0, 0, NULL);
    }
    BitBlt(to, tx, ty, w, h, from, fx, fy, SRCCOPY);
    RestoreDC(from, sf);
    RestoreDC(to, st);
}

/* The time graphs (History, visibility, SNR) take tens of milliseconds to draw from thousands of
   samples, yet move by only a pixel or so a second. So each is drawn again when its view has moved
   on by about a 600th of its range (every second for 5 minutes, 6 s for an hour, 2.4 min for
   24 hours), or when a new averaged sample arrives, and otherwise copied from its last drawing,
   kept per window and graph. */
static HWND g_paint_wnd;              /* the window being painted; NULL for a PDF */

typedef void (*painter_t)(gfx_t *, gfx_rect_t);   /* a chart painter: draws only through draw.h */

/* A draw.h surface on a GDI DC, with the app's fonts. End it with gfx_gdi_end(). */
static void gfx_open(gfx_t *g, HDC dc)
{
    const HFONT font[GFX_FONTS] = { hFontUI, hFontBold, hFontSmall, hFontTitle };
    gfx_gdi_begin(g, dc, font);
}

static void draw_cached(gfx_t *cv, gfx_rect_t rc, painter_t draw)
{
    typedef struct { HWND wnd; painter_t draw; HBITMAP bmp; DWORD used; int at[4]; long long state[6]; } cache_t;
    static cache_t c[12];
    HDC dc = gfx_gdi_dc(cv);
    const hview_t *v = hv();
    POINT p[2] = { { rc.left, rc.top }, { rc.right, rc.bottom } };
    LPtoDP(dc, p, 2);
    int w = p[1].x - p[0].x, h = p[1].y - p[0].y;
    if (!g_paint_wnd || g_hv_override || w <= 0 || h <= 0 || !v->step) { draw(cv, rc); return; }
    int at[4] = { p[0].x, p[0].y, w, h };
    long long q = (long long)v->span / 600 > v->step ? (long long)v->span / 600 : v->step;
    /* the last: a new averaged sample of the coarser copies (every 10 s, 5 min or hour), drawn at
       once and not when the view next moves on, which is up to days later for 5 years */
    long long state[6] = { v->end / q, g_hist_gen, g_range, g_dark * 4 + g_blue * 2 + g_black, g_dpi * 4 + g_compact * 2 + (g_inset > 0),
                           v->tier ? (long long)g_ring[v->tier].n << 32 | g_ring[v->tier].next : 0 };
    DWORD now = GetTickCount();
    cache_t *e = NULL, *spare = NULL;
    for (int i = 0; i < 12; i++) {
        if (c[i].bmp && now - c[i].used > 5000) { DeleteObject(c[i].bmp); memset(&c[i], 0, sizeof c[i]); }   /* not shown now */
        if (c[i].bmp && c[i].wnd == g_paint_wnd && c[i].draw == draw && !memcmp(c[i].at, at, sizeof at)) e = &c[i];
        if (!c[i].bmp && !spare) spare = &c[i];
    }
    HDC mem = CreateCompatibleDC(dc);
    if (e && !memcmp(e->state, state, sizeof state)) {
        HGDIOBJ old = SelectObject(mem, e->bmp);
        copy_pixels(dc, p[0].x, p[0].y, mem, 0, 0, w, h);
        SelectObject(mem, old);
        e->used = now;
        DeleteDC(mem);
        return;
    }
    draw(cv, rc);
    if (!e && spare) {
        e = spare;
        e->bmp = CreateCompatibleBitmap(dc, w, h);
        e->wnd = g_paint_wnd; e->draw = draw;
        memcpy(e->at, at, sizeof at);
    }
    if (e && e->bmp) {
        HGDIOBJ old = SelectObject(mem, e->bmp);
        copy_pixels(mem, 0, 0, dc, p[0].x, p[0].y, w, h);
        SelectObject(mem, old);
        memcpy(e->state, state, sizeof state);
        e->used = now;
    }
    DeleteDC(mem);
}

/* The dashboard: every plot and graph at once, each on its own card. */
#define TILES 7
static const struct { int page, w, h; painter_t draw; } tiles[TILES] = {    /* w, h: the room each chart likes */
    { PG_SKY, 300, 270, draw_sky },  { PG_POS, 310, 280, draw_pos },  { PG_XY, 350, 270, draw_xy },
    { PG_SATS, 470, 210, draw_bars }, { PG_HIST, 470, 230, draw_history },
    { PG_SATS, 470, 190, draw_vis },  { PG_SATS, 470, 190, draw_snr } };
static RECT g_tile[TILES];             /* where each is in the main window, for clicks */
static int g_main_paint;               /* the main window is being painted, not a chart window or a PDF */

/* One chart drawn at its own scale into r, by moving and scaling the drawing origin. */
static void draw_tile(gfx_t *cv, gfx_rect_t r, int i)
{
    HDC dc = gfx_gdi_dc(cv);
    SIZE ext;
    GetViewportExtEx(dc, &ext);
    double zoom = ext.cx / 1000.0;
    double sx = (double)(r.right - r.left) / S(tiles[i].w), sy = (double)(r.bottom - r.top) / S(tiles[i].h);
    double k = sx < sy ? sx : sy;
    k = k < 0.6 ? 0.6 : k > 1.4 ? 1.4 : k;
    gfx_rect_t l = { 0, 0, (int)((r.right - r.left) / k), (int)((r.bottom - r.top) / k) };
    if (g_main_paint) {
        RECT at = { (int)(r.left * zoom), (int)(r.top * zoom), (int)(r.right * zoom), (int)(r.bottom * zoom) };
        g_tile[i] = at;
    }
    int saved = SaveDC(dc);
    SetViewportOrgEx(dc, (int)lround(r.left * zoom), (int)lround(r.top * zoom), NULL);
    SetViewportExtEx(dc, (int)lround(1000 * zoom * k), (int)lround(1000 * zoom * k), NULL);
    card(cv, l);
    IntersectClipRect(dc, 1, 1, l.right - 1, l.bottom - 1);
    int inset = g_inset;
    g_inset = 0;
    g_compact = 1;
    if (tiles[i].draw == draw_history || tiles[i].draw == draw_vis || tiles[i].draw == draw_snr) draw_cached(cv, l, tiles[i].draw);
    else tiles[i].draw(cv, l);
    g_compact = 0;
    g_inset = inset;
    RestoreDC(dc, saved);
}

/* The strip above the cards: GPS and PLL state in the colours and words of the Home page. */
static void draw_dash_status(HDC dc)
{
    const COLORREF text = TC(RGB(40, 40, 40), D_TEXT);
    const struct { const char *name; HWND from; int w; } pill[2] = { { "GPS", hGps, 158 }, { "PLL", hPll, 112 } };
    char t[160];
    int x = S(4);
    HGDIOBJ was = SelectObject(dc, hFontBold);
    for (int i = 0; i < 2; i++) {
        COLORREF c = gfx_state[led_state(pill[i].from)];
        SetTextColor(dc, text);
        TextOutA(dc, x, S(4), pill[i].name, 3);
        x += S(36);
        RECT r = { x, S(1), x + S(pill[i].w), S(25) };
        HBRUSH br = CreateSolidBrush(c);
        HPEN pen = CreatePen(PS_SOLID, 1, c);
        HGDIOBJ ob = SelectObject(dc, br), op = SelectObject(dc, pen);
        RoundRect(dc, r.left, r.top, r.right, r.bottom, S(12), S(12));
        SelectObject(dc, ob);
        SelectObject(dc, op);
        DeleteObject(br);
        DeleteObject(pen);
        win_text(pill[i].from, t, sizeof t);
        SetTextColor(dc, RGB(255, 255, 255));
        DrawTextA(dc, t, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        x = r.right + S(18);
    }
    SelectObject(dc, hFontUI);
    SetTextColor(dc, text);
    win_text(hLoss, t, sizeof t);
    TextOutA(dc, x, S(4), t, (int)strlen(t));
    lock_since_t l;
    char when[64], span[40];
    lock_now(&l);
    if (l.known) {
        lock_since_parts(&l, when, sizeof when, span, sizeof span);
        snprintf(t, sizeof t, "PLL locked %s, for %s (epoch %lld)", when, span, l.utc);
        TextOutA(dc, S(4), S(30), t, (int)strlen(t));
    }
    SelectObject(dc, was);
}

static void draw_dash(gfx_t *cv, gfx_rect_t rc)
{
    int gap = S(8), top = S(54);                        /* a strip for the status and the Enlarge button, and the line since when */
    int h = rc.bottom - top - 2 * gap, h1 = h * 44 / 100, h2 = (h - h1) / 2;
    int w3 = (rc.right - 2 * gap) / 3, w2 = (rc.right - gap) / 2;
    int b1 = top + h1, y2 = b1 + gap, y3 = y2 + h2 + gap;
    gfx_rect_t t[TILES] = {
        { 0, top, w3, b1 }, { w3 + gap, top, 2 * w3 + gap, b1 }, { 2 * (w3 + gap), top, rc.right, b1 },
        { 0, y2, w2, y2 + h2 }, { w2 + gap, y2, rc.right, y2 + h2 },
        { 0, y3, w2, rc.bottom }, { w2 + gap, y3, rc.right, rc.bottom } };
    draw_dash_status(gfx_gdi_dc(cv));
    for (int i = 0; i < TILES; i++) draw_tile(cv, t[i], i);
}

static void draw_stab(gfx_t *cv, gfx_rect_t rc);   /* with the report, further down */

/* Draws one view into rc. The satellite view is a C/N0 bar chart: green when used in the fix and grey
   when only tracked, or in network colours, solid when used and pale with an outline when tracked. */
static void draw_chart(gfx_t *cv, gfx_rect_t rc, int view)
{
    fill(cv, 0, 0, rc.right, rc.bottom, page_colour());
    if (view == VIEW_DASH) {
        draw_dash(cv, rc);
        return;
    }
    if (view != VIEW_SATS) card(cv, rc);
    if (view == VIEW_HIST) {
        draw_cached(cv, rc, draw_history);
        return;
    }
    if (view == VIEW_SKY) {
        draw_sky(cv, rc);
        return;
    }
    if (view == VIEW_POS) {
        draw_pos(cv, rc);
        return;
    }
    if (view == VIEW_XY) {
        draw_xy(cv, rc);
        return;
    }
    if (view == VIEW_STAB) {
        draw_stab(cv, rc);
        return;
    }

    _Static_assert(GNSS_COUNT == 7, "sample_t.sys_cno has one place per network");
    if (rc.bottom >= S(420)) {                   /* room for all three: bars, visibility, SNR */
        gfx_rect_t snr = { rc.left, rc.bottom * 71 / 100, rc.right, rc.bottom };
        gfx_rect_t vis = { rc.left, rc.bottom * 42 / 100, rc.right, snr.top - S(8) };
        card(cv, snr);
        card(cv, vis);
        draw_cached(cv, snr, draw_snr);
        draw_cached(cv, vis, draw_vis);
        rc.bottom = vis.top - S(8);
    } else if (rc.bottom >= S(300)) {            /* shorter: bars and visibility */
        gfx_rect_t lower = { rc.left, rc.bottom * 54 / 100, rc.right, rc.bottom };
        card(cv, lower);
        draw_cached(cv, lower, draw_vis);
        rc.bottom = lower.top - S(8);
    }
    card(cv, rc);
    draw_bars(cv, rc);
}

/* ------------------------------------------------------------------ */
/* Time range, and export of the history as CSV or an A4 PDF            */
/* ------------------------------------------------------------------ */

static void menu_state_save(const char *name, int value);

static void range_choose(int i, int save)
{
    if (i < 0 || i >= RANGE_COUNT) return;
    g_range = i;
    if (hRange) SendMessageA(hRange, CB_SETCURSEL, (WPARAM)i, 0);
    if (save) menu_state_save("HistRange", i);
    charts_refresh();
}

#include "charts-stab.c"

/* One framed chart on the page: origin and clip move to the chart, the chart draws itself. */
static void pdf_block(HDC dc, double zoom, int mx, int my, int ly, int h, painter_t draw)
{
    int saved = SaveDC(dc);
    SetViewportOrgEx(dc, mx, my + (int)lround(ly * zoom), NULL);
    RECT rc = { 0, 0, 1000, h };
    HBRUSH frame = CreateSolidBrush(RGB(200, 200, 200));
    FillRect(dc, &rc, (HBRUSH)GetStockObject(WHITE_BRUSH));
    FrameRect(dc, &rc, frame);
    DeleteObject(frame);
    IntersectClipRect(dc, 0, 0, 1000, h);
    SetBkMode(dc, TRANSPARENT);
    gfx_t g;
    gfx_open(&g, dc);
    draw(&g, (gfx_rect_t){ rc.left, rc.top, rc.right, rc.bottom });
    gfx_gdi_end(&g);
    RestoreDC(dc, saved);
}

static void pdf_page(HDC dc, double zoom, int mx, int my)
{
    SetMapMode(dc, MM_ANISOTROPIC);
    SetWindowExtEx(dc, 1000, 1000, NULL);
    SetViewportExtEx(dc, (int)lround(1000 * zoom), (int)lround(1000 * zoom), NULL);
    SetViewportOrgEx(dc, mx, my, NULL);
    SetBkMode(dc, TRANSPARENT);
}

static void pdf_text(HDC dc, HFONT font, COLORREF c, int y, const char *s)
{
    SelectObject(dc, font);
    SetTextColor(dc, c);
    TextOutA(dc, 0, y, s, (int)strlen(s));
}

static void pdf_footer(HDC dc, int H, int page, int pages)
{
    char t[160];
    time_t now = (time_t)hist_utc();
    char when[40];
    strftime(when, sizeof when, "%d %b %Y %H:%M", gmtime(&now));
    snprintf(t, sizeof t, "Made %s UTC by LBE-Mini GPSDO Control " MINIGPS_VERSION ".  Page %d of %d.", when, page, pages);
    pdf_text(dc, hFontSmall, RGB(117, 117, 117), H - S(14), t);
}

/* Prints the history of the chosen range to A4 pages with Windows' own "Microsoft Print to PDF" printer,
   using the same chart drawing as the screen. Returns 0 on success, else fills in err. */
static int export_pdf(const char *path, unsigned secs, char *err, size_t errn)
{
    char printer[] = "Microsoft Print to PDF";
    HANDLE hp = NULL;
    DEVMODEA *dm = NULL;
    HDC dc = NULL;
    int rc = 1;
    if (!OpenPrinterA(printer, &hp, NULL)) {
        snprintf(err, errn, "Windows has no \"Microsoft Print to PDF\" printer. Turn it on under Optional features, or use Export CSV.");
        return 1;
    }
    LONG size = DocumentPropertiesA(NULL, hp, printer, NULL, NULL, 0);
    if (size > 0) dm = calloc(1, (size_t)size);
    if (dm && DocumentPropertiesA(NULL, hp, printer, dm, NULL, DM_OUT_BUFFER) == IDOK) {
        dm->dmFields |= DM_PAPERSIZE | DM_ORIENTATION;
        dm->dmPaperSize = DMPAPER_A4;
        dm->dmOrientation = DMORIENT_PORTRAIT;
        if (DocumentPropertiesA(NULL, hp, printer, dm, dm, DM_IN_BUFFER | DM_OUT_BUFFER) == IDOK)
            dc = CreateDCA("WINSPOOL", printer, NULL, dm);
    }
    ClosePrinter(hp);
    free(dm);
    if (!dc) {
        snprintf(err, errn, "Could not set up the PDF printer.");
        return 1;
    }
    DOCINFOA di = { sizeof di, "LBE-Mini GPSDO Control history", path, NULL, 0 };
    if (StartDocA(dc, &di) <= 0) {
        snprintf(err, errn, "The PDF printer would not start.");
        DeleteDC(dc);
        return 1;
    }

    int dpi = GetDeviceCaps(dc, LOGPIXELSX);
    int pw = GetDeviceCaps(dc, HORZRES), ph = GetDeviceCaps(dc, VERTRES);
    int mx = MulDiv(140, dpi, 254), my = mx;                     /* 14 mm margins */
    double zoom = (pw - 2.0 * mx) / 1000.0;
    int H = (int)((ph - 2.0 * my) / zoom);                       /* page height in chart units */

    int was_dark = g_dark, was_blue = g_blue, was_black = g_black, was_inset = g_inset;
    g_dark = g_blue = g_black = 0;                               /* paper is white */
    g_inset = 0;
    hview_t pv = { 0 };
    hview_build(&pv, secs);
    g_hv_override = &pv;
    report_t rep;
    report_stats(&rep, secs);
    char lines[8][220];
    int nlines = report_lines(&rep, secs, lines);
    const COLORREF ink = RGB(30, 30, 30), dim = RGB(100, 100, 100);

    if (StartPage(dc) > 0) {
        pdf_page(dc, zoom, mx, my);
        pdf_text(dc, hFontTitle, ink, 0, "LBE-Mini GPSDO Control: history report");
        for (int i = 0; i < nlines; i++) pdf_text(dc, hFontUI, i < 2 ? ink : dim, S(34) + i * S(16), lines[i]);
        int y = S(34) + nlines * S(16) + S(10), gap = S(10);
        int rem = H - y - S(28) - 2 * gap;                       /* what is left for the three charts */
        int h1 = rem * 38 / 100, h2 = rem * 31 / 100, h3 = rem - h1 - h2;
        pdf_block(dc, zoom, mx, my, y, h1, draw_history);
        y += h1 + gap;
        pdf_block(dc, zoom, mx, my, y, h2, draw_vis);
        y += h2 + gap;
        pdf_block(dc, zoom, mx, my, y, h3, draw_snr);
        pdf_footer(dc, H, 1, 3);
        EndPage(dc);
    }
    if (StartPage(dc) > 0) {
        pdf_page(dc, zoom, mx, my);
        pdf_text(dc, hFontTitle, ink, 0, "X-Y plot");
        int xyh = H * 46 / 100;
        pdf_block(dc, zoom, mx, my, S(34), xyh, draw_xy);
        int y = S(34) + xyh + S(16);
        static const char *const notes[] = {
            "About this report",
            "All times are UTC, from this PC's clock. The graphs use the same time range as the app.",
            "Older data is averaged: 1 second for the last hour, 10 seconds for a day, 5 minutes for 30 days, 1 hour beyond.",
            "GPS, PLL and holdover times are exact seconds, added up over each period.",
            "The X-Y plot shows the two values chosen in the app. Latitude and longitude are not part of this report." };
        for (int i = 0; i < 5; i++) pdf_text(dc, i ? hFontSmall : hFontUI, i ? dim : ink, y + (i ? S(8) : 0) + i * S(15), notes[i]);
        pdf_footer(dc, H, 2, 3);
        EndPage(dc);
    }
    if (StartPage(dc) > 0) {
        pdf_page(dc, zoom, mx, my);
        pdf_text(dc, hFontTitle, ink, 0, "Stability and reliability");
        int sh = H * 62 / 100;
        pdf_block(dc, zoom, mx, my, S(34), sh, draw_stab);
        int y = S(34) + sh + S(16);
        static const char *const notes[] = {
            "About these figures",
            "The table always covers the last 24 hours, 7 days, 30 days, 1 year and 5 years, whatever range the app shows.",
            "A loss is counted when GPS signal goes; the longest loss is measured to the step of the averages it is read from.",
            "Allan deviation and the drift histogram use the range chosen in the app. They come from the receiver's clock drift,",
            "which compares the receiver's own oscillator with GPS. They do not measure the output signal of the device." };
        for (int i = 0; i < 5; i++) pdf_text(dc, i ? hFontSmall : hFontUI, i ? dim : ink, y + (i ? S(8) : 0) + i * S(15), notes[i]);
        pdf_footer(dc, H, 3, 3);
        EndPage(dc);
    }
    rc = EndDoc(dc) > 0 ? 0 : 1;
    DeleteDC(dc);
    g_hv_override = NULL;
    free(pv.s);
    g_dark = was_dark; g_blue = was_blue; g_black = was_black; g_inset = was_inset;
    if (!rc && GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) rc = 1;
    if (rc) snprintf(err, errn, "The PDF printer did not write the file.");
    return rc;
}

/* The Export CSV and Export PDF buttons: ask for a file name, then write. */
static void export_ask(int pdf)
{
    char path[MAX_PATH], err[300];
    time_t now = (time_t)hist_utc();
    const struct tm *g = gmtime(&now);
    snprintf(path, sizeof path, "lbe-mini-gpsdo-control-history-%s-%04d%02d%02d.%s", ranges[g_range].key,
             g->tm_year + 1900, g->tm_mon + 1, g->tm_mday, pdf ? "pdf" : "csv");
    OPENFILENAMEA o = { .lStructSize = sizeof o };
    o.hwndOwner = g_hwnd;
    o.lpstrFilter = pdf ? "PDF files (*.pdf)\0*.pdf\0All files\0*.*\0" : "CSV files (*.csv)\0*.csv\0All files\0*.*\0";
    o.lpstrFile = path;
    o.nMaxFile = sizeof path;
    o.lpstrDefExt = pdf ? "pdf" : "csv";
    snprintf(err, sizeof err, "Export the last %s as %s", ranges[g_range].name, pdf ? "an A4 PDF" : "CSV");
    o.lpstrTitle = err;
    o.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY | OFN_OVERWRITEPROMPT;
    if (!GetSaveFileNameA(&o)) return;
    char msg[MAX_PATH + 200];
    if (pdf) {
        if (export_pdf(path, ranges[g_range].secs, err, sizeof err)) {
            MessageBoxA(g_hwnd, err, "Export PDF", MB_OK | MB_ICONWARNING);
            return;
        }
        snprintf(msg, sizeof msg, "Saved %s\n\nOpen it now?", path);
        if (MessageBoxA(g_hwnd, msg, "Export PDF", MB_YESNO | MB_ICONINFORMATION) == IDYES)
            ShellExecuteA(g_hwnd, "open", path, NULL, NULL, SW_SHOWNORMAL);
        return;
    }
    int pos = hide_pos() ? IDNO : MessageBoxA(g_hwnd, "Include the position (latitude, longitude, altitude) in the file?\n\n"
                          "Choose No if you will share it.", "Export CSV", MB_YESNOCANCEL | MB_ICONQUESTION | MB_DEFBUTTON2);
    if (pos == IDCANCEL) return;
    if (hide_pos()) pos = IDNO;                        /* the program that has the device hides it since the question */
    int rows = 0;
    if (export_csv(path, pos == IDYES, ranges[g_range].secs, &rows)) {
        MessageBoxA(g_hwnd, "The file could not be written.", "Export CSV", MB_OK | MB_ICONWARNING);
        return;
    }
    snprintf(msg, sizeof msg, "Saved %d rows to %s", rows, path);
    MessageBoxA(g_hwnd, msg, "Export CSV", MB_OK | MB_ICONINFORMATION);
}

/* Paints a view without flicker, magnified by zoom: text, dots and lines grow with it. */
static void paint_view(HWND h, int view, double zoom)
{
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(h, &ps);
    RECT rc;
    GetClientRect(h, &rc);
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
    HGDIOBJ old = SelectObject(mem, bmp);
    RECT logical = { 0, 0, (int)ceil(rc.right / zoom), (int)ceil(rc.bottom / zoom) };
    SetMapMode(mem, MM_ANISOTROPIC);
    SetWindowExtEx(mem, 1000, 1000, NULL);
    SetViewportExtEx(mem, (int)lround(1000 * zoom), (int)lround(1000 * zoom), NULL);
    g_inset = h == hSats ? S(62) : 0;
    g_main_paint = h == hSats;
    g_paint_wnd = h;
    gfx_t g;
    gfx_open(&g, mem);
    draw_chart(&g, (gfx_rect_t){ logical.left, logical.top, logical.right, logical.bottom }, view);
    gfx_gdi_end(&g);
    g_paint_wnd = NULL;
    SetMapMode(mem, MM_TEXT);                      /* the copy below is in screen pixels */
    BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(h, &ps);
}

/* A bigger area gets bigger text and dots, up to a limit. */
static double chart_zoom(HWND h)
{
    RECT rc;
    GetClientRect(h, &rc);
    double zx = (double)rc.right / S(660), zy = (double)rc.bottom / S(400);
    double z = zx < zy ? zx : zy;
    return z < 1 ? 1 : z > 2.6 ? 2.6 : z;
}

/* ------------------------------------------------------------------ */
/* Separate chart windows, one per view                                 */
/* ------------------------------------------------------------------ */

static HWND g_pop[VIEW_COUNT];
static const char *const view_title[VIEW_COUNT] = { "Satellite signal", "History", "Sky plot", "Position scatter", "X-Y plot", "Dashboard",
                                                    "Stability" };

static void charts_refresh(void)
{
    InvalidateRect(hSats, NULL, FALSE);
    for (int v = 0; v < VIEW_COUNT; v++)
        if (g_pop[v]) InvalidateRect(g_pop[v], NULL, FALSE);
}

static void title_colour(HWND h)
{
    COLORREF cap = g_dark ? D_BG : 0xFFFFFFFF /* DWMWA_COLOR_DEFAULT */;
    DwmSetWindowAttribute(h, 35 /* DWMWA_CAPTION_COLOR, Windows 11 */, &cap, sizeof cap);
}

static void title_theme(HWND h)
{
    BOOL on = g_dark;
    DwmSetWindowAttribute(h, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &on, sizeof on);
    title_colour(h);
    SetWindowPos(h, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    InvalidateRect(h, NULL, FALSE);
}

static LRESULT CALLBACK pop_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    int view = (int)GetWindowLongPtrA(h, GWLP_USERDATA);
    switch (m) {
    case WM_NCCREATE:
        SetWindowLongPtrA(h, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTA *)l)->lpCreateParams);
        break;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: paint_view(h, view, chart_zoom(h)); return 0;
    case WM_GETMINMAXINFO: {
        MINMAXINFO *mm = (MINMAXINFO *)l;
        /* each view needs its own size: the Stability table and both charts, and the
           Dashboard's bar chart with its title, key and labels apart */
        mm->ptMinTrackSize.x = view == VIEW_DASH ? S(600) : S(520);
        mm->ptMinTrackSize.y = view == VIEW_SKY || view == VIEW_POS ? S(440)
                             : view == VIEW_DASH || view == VIEW_STAB ? S(600) : S(360);
        return 0;
    }
    case WM_KEYDOWN:
        if (w == VK_ESCAPE) DestroyWindow(h);
        else if (w == VK_F11) ShowWindow(h, IsZoomed(h) ? SW_RESTORE : SW_MAXIMIZE);
        return 0;
    case WM_DESTROY:
        g_pop[view] = NULL;
        return 0;
    }
    return DefWindowProcA(h, m, w, l);
}

/* Opens the view in its own window, or brings the existing one forward. */
static void pop_open(int view)
{
    if (g_pop[view]) {
        if (IsIconic(g_pop[view])) ShowWindow(g_pop[view], SW_RESTORE);
        SetForegroundWindow(g_pop[view]);
        return;
    }
    char t[96];
    snprintf(t, sizeof t, "%s - " APP_NAME, view_title[view]);
    /* no owner, so it has its own taskbar button and can go behind the main window or to another screen */
    g_pop[view] = CreateWindowExA(0, "MiniGpsChart", t, WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                                  view == VIEW_DASH ? S(1100) : S(760), view == VIEW_DASH ? S(760) : S(500), NULL, NULL, GetModuleHandleA(NULL),
                                  (void *)(INT_PTR)view);
    if (!g_pop[view]) return;
    title_theme(g_pop[view]);
    ShowWindow(g_pop[view], SW_SHOWNORMAL);
}

/* The chart inside the main window. Its Enlarge button is a child, so its messages go up to the main window. */
static LRESULT CALLBACK sats_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: paint_view(h, g_view, chart_zoom(h)); return 0;
    case WM_COMMAND:
    case WM_NOTIFY: return SendMessageA(GetParent(h), m, w, l);
    case WM_LBUTTONDBLCLK: if (g_view != VIEW_DASH) pop_open(g_view); return 0;
    case WM_LBUTTONUP:
        if (g_view == VIEW_DASH) {
            POINT p = { (short)LOWORD(l), (short)HIWORD(l) };
            for (int i = 0; i < TILES; i++)
                if (PtInRect(&g_tile[i], p)) { show_page(tiles[i].page); break; }
        }
        return 0;
    case WM_SETCURSOR:
        if (g_view == VIEW_DASH && (HWND)w == h) { SetCursor(LoadCursor(NULL, IDC_HAND)); return TRUE; }
        break;
    case WM_SIZE:
        if (hEnlarge) MoveWindow(hEnlarge, LOWORD(l) - S(62), S(4), S(58), S(20), TRUE);
        break;
    }
    return DefWindowProcA(h, m, w, l);
}

/* Dark strip under the terminal that holds the prompt and the input line. */
static LRESULT CALLBACK bar_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_ERASEBKGND: {
        RECT rc;
        GetClientRect(h, &rc);
        FillRect((HDC)w, &rc, brInBar);
        return 1;
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT:
        SetTextColor((HDC)w, (HWND)l == hPrompt ? C_CYAN : RGB(235, 235, 235));
        SetBkColor((HDC)w, C_INBAR);
        return (LRESULT)brInBar;
    case WM_SIZE: {
        int cw = LOWORD(l), ch = HIWORD(l);
        TEXTMETRICA tm;
        HDC dc = GetDC(h);
        HGDIOBJ o = SelectObject(dc, hFontMono);
        GetTextMetricsA(dc, &tm);
        char prompt[64];
        SIZE ps = { 0 };
        int pn = GetWindowTextA(hPrompt, prompt, sizeof prompt);   /* our own short ASCII text */
        SelectObject(dc, hFontTerm);                       /* the prompt's own font */
        GetTextExtentPoint32A(dc, prompt, pn, &ps);
        int pw = S(8) + ps.cx + S(8);                      /* the prompt sets where typing starts */
        SelectObject(dc, o);
        ReleaseDC(h, dc);
        int eh = tm.tmHeight + S(2);
        MoveWindow(hPrompt, S(8), (ch - eh) / 2, pw - S(8), eh, TRUE);
        MoveWindow(hInput, pw, (ch - eh) / 2, cw - pw - S(8), eh, TRUE);
        return 0;
    }
    }
    return DefWindowProcA(h, m, w, l);
}

/* ------------------------------------------------------------------ */
/* Light and dark themes                                                */
/* ------------------------------------------------------------------ */

/* Light mode leaves Windows' own control drawing alone. Dark mode repaints the
   controls Windows has no dark style for: buttons, check boxes, group boxes and
   the status bar. Menus, message boxes and file dialogs stay as Windows draws them. */

#define THEME_KEY settings_key()

/* The app's registry key. A simulator run with GPSDO_SIM_CHANNEL (a test) has settings of its own. */
static const char *settings_key(void)
{
    static char key[80];
    if (!key[0]) {
        char ch[20] = "";
        if (g_sim) plat_sim_channel(ch, sizeof ch);
        snprintf(key, sizeof key, "Software\\lbe-mini-gpsdo-control%s%s", ch[0] ? "-test" : "", ch);
    }
    return key;
}
#define REF_HINT "Optional: your known latitude, longitude. Empty compares each fix with the average."
#define MASK_HINT "e.g.  10, 90-180:35   means 10 degrees all round, and 35 from east to south"

static int system_prefers_dark(void)
{
    DWORD light = 1, n = sizeof light;
    RegGetValueA(HKEY_CURRENT_USER, "Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 "AppsUseLightTheme", RRF_RT_REG_DWORD, NULL, &light, &n);
    return light == 0;
}

static int theme_wants_dark(void)
{
    HIGHCONTRASTA hc = { 0 };
    hc.cbSize = sizeof hc;
    if (SystemParametersInfoA(SPI_GETHIGHCONTRAST, sizeof hc, &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON))
        return 0;                                  /* high contrast colours win */
    return g_theme == THEME_DARK || g_theme == THEME_BLUE || g_theme == THEME_BLACK ||
           (g_theme == THEME_SYSTEM && system_prefers_dark());
}

static void theme_load(void)
{
    DWORD v = 0, n = sizeof v;
    if (RegGetValueA(HKEY_CURRENT_USER, THEME_KEY, "Theme", RRF_RT_REG_DWORD, NULL, &v, &n) == 0 && v <= THEME_BLACK)
        g_theme = (int)v;
}

/* Keeps a setting for the next start. The terminal says it once when that fails, and again only after it has worked. */
static void setting_save(const char *name, DWORD type, const void *data, size_t n)
{
    static int told;
    char t[140];
    LSTATUS r = RegSetKeyValueA(HKEY_CURRENT_USER, THEME_KEY, name, type, data, (DWORD)n);
    if (r && !told) {
        snprintf(t, sizeof t, "The settings cannot be saved (error %ld). They count until the app is closed.\n", (long)r);
        term_post(TK_ERR, t);
    }
    told = r != 0;
}

static void setting_number(const char *name, int value)
{
    DWORD v = (DWORD)value;
    setting_save(name, REG_DWORD, &v, sizeof v);
}

static void theme_save(void) { setting_number("Theme", g_theme); }

/* The dark themes of Windows have no frame of their own for a list box, only the light one: it is drawn over here. */
static LRESULT CALLBACK frame_sub(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref)
{
    (void)ref;
    LRESULT r = DefSubclassProc(h, m, w, l);
    if (m == WM_NCDESTROY) RemoveWindowSubclass(h, frame_sub, id);
    if (m != WM_NCPAINT || !g_dark || !(GetWindowLongA(h, GWL_EXSTYLE) & WS_EX_CLIENTEDGE)) return r;
    RECT rc;
    GetWindowRect(h, &rc);
    OffsetRect(&rc, -rc.left, -rc.top);
    HDC dc = GetWindowDC(h);
    HBRUSH line = CreateSolidBrush(D_BORDER);
    int edge = GetSystemMetrics(SM_CXEDGE);
    for (int i = 0; i < edge; i++, InflateRect(&rc, -1, -1)) FrameRect(dc, &rc, i ? brDkEdit : line);
    DeleteObject(line);
    ReleaseDC(h, dc);
    return r;
}

/* In the dark themes Windows writes the hint of an empty input box, and what is in a greyed out one, in greys too dark to
   read, and asks nobody for them: those two are painted here. */
static LRESULT CALLBACK edit_dark_sub(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref)
{
    (void)ref;
    if (m == WM_NCDESTROY) RemoveWindowSubclass(h, edit_dark_sub, id);
    if (m != WM_PAINT || !g_dark || (GetWindowLongA(h, GWL_STYLE) & ES_MULTILINE)) {
        LRESULT r = DefSubclassProc(h, m, w, l);
        if (g_dark && (m == WM_CHAR || m == WM_KEYDOWN || m == WM_SETTEXT || m == WM_CUT || m == WM_CLEAR || m == WM_UNDO ||
                       m == EM_REPLACESEL || m == WM_SETFOCUS || m == WM_KILLFOCUS || m == WM_ENABLE) &&
            (!IsWindowEnabled(h) || !GetWindowTextLengthW(h))) InvalidateRect(h, NULL, TRUE);   /* it may have drawn at once */
        return r;
    }
    wchar_t t[600] = L"";
    int on = IsWindowEnabled(h), n = GetWindowTextW(h, t, 600);
    if (on && !n) SendMessageW(h, EM_GETCUEBANNER, (WPARAM)t, 600);
    if (!t[0] || (on && n)) return DefSubclassProc(h, m, w, l);
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(h, &ps);
    RECT all, r;
    GetClientRect(h, &all);
    SendMessageW(h, EM_GETRECT, 0, (LPARAM)&r);
    HBRUSH back = (HBRUSH)SendMessageW(GetParent(h), on ? WM_CTLCOLOREDIT : WM_CTLCOLORSTATIC, (WPARAM)dc, (LPARAM)h);
    FillRect(dc, &all, back);
    HGDIOBJ was = SelectObject(dc, (HFONT)SendMessageW(h, WM_GETFONT, 0, 0));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, on ? D_HINT : D_OFF);
    /* where the box itself puts its first letter, also when a long text is scrolled */
    int x = on ? r.left : (short)LOWORD(SendMessageW(h, EM_POSFROMCHAR, 0, 0));
    ExtTextOutW(dc, x, r.top, ETO_CLIPPED, &r, t, (UINT)wcslen(t), NULL);
    SelectObject(dc, was);
    EndPaint(h, &ps);
    return 0;
}

/* A greyed out drop-down list: Windows' own grey is too dark as well, so its words are written again. */
static LRESULT CALLBACK combo_off_sub(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref)
{
    (void)ref;
    if (m == WM_NCDESTROY) RemoveWindowSubclass(h, combo_off_sub, id);
    LRESULT r = DefSubclassProc(h, m, w, l);
    COMBOBOXINFO ci = { .cbSize = sizeof ci };
    if (m != WM_PAINT || !g_dark || IsWindowEnabled(h) || !GetComboBoxInfo(h, &ci)) return r;
    wchar_t t[200] = L"";
    GetWindowTextW(h, t, 200);
    HDC dc = GetDC(h);
    COLORREF face = GetPixel(dc, ci.rcItem.left + 1, ci.rcItem.top + 1);
    if (face != CLR_INVALID) {
        HBRUSH back = CreateSolidBrush(face);
        FillRect(dc, &ci.rcItem, back);
        DeleteObject(back);
        HGDIOBJ was = SelectObject(dc, (HFONT)SendMessageW(h, WM_GETFONT, 0, 0));
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(128, 128, 128));
        InflateRect(&ci.rcItem, -1, 0);
        DrawTextW(dc, t, -1, &ci.rcItem, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(dc, was);
    }
    ReleaseDC(h, dc);
    return r;
}

static BOOL CALLBACK theme_child(HWND h, LPARAM l)
{
    (void)l;
    char cls[32];
    GetClassNameA(h, cls, sizeof cls);
    if (!_stricmp(cls, "ComboBox") || !_stricmp(cls, "Edit"))
        SetWindowTheme(h, g_dark ? L"DarkMode_CFD" : NULL, NULL);
    if (!_stricmp(cls, "Edit")) SetWindowSubclass(h, edit_dark_sub, 9, 0);
    if (!_stricmp(cls, "ComboBox")) SetWindowSubclass(h, combo_off_sub, 10, 0);
    else if (!_stricmp(cls, "ListBox")) {
        SetWindowSubclass(h, frame_sub, 8, 0);
        SetWindowTheme(h, g_dark ? L"DarkMode_Explorer" : NULL, NULL);          /* the scroll bar */
    }
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* Help page: an About card that scrolls                                */
/* ------------------------------------------------------------------ */

#define WIDE_(x) L##x
#define WIDE(x)  WIDE_(x)
enum { LINK_SITE, LINK_LICENSE, LINK_COUNT };
static HFONT hFontAbout, hFontAboutSub, hFontAboutBody, hFontAboutBold, hFontAboutLink;
static HICON g_logo;
static RECT  g_link[LINK_COUNT];                 /* where the links were last drawn */
static int   g_card_scroll[2], g_card_height[2];   /* 0 Help, 1 About */

static HFONT about_font(int pt, int weight, int underline)
{
    return CreateFontW(-MulDiv(pt, g_dpi, 72), 0, 0, 0, weight, 0, underline, 0, DEFAULT_CHARSET, 0, 0,
                       CLEARTYPE_QUALITY, 0, L"Segoe UI");
}

static void about_open(int link)
{
    if (link == LINK_SITE) {
        ShellExecuteA(g_hwnd, "open", "https://www.stratuo.com", NULL, NULL, SW_SHOWNORMAL);
        return;
    }
    /* license.txt sits beside the program, or one folder up; failing that, the text online */
    static const char *const where[] = { "license.txt", "..\\license.txt" };
    char dir[MAX_PATH], path[MAX_PATH * 2];
    GetModuleFileNameA(NULL, dir, sizeof dir);
    char *slash = strrchr(dir, '\\');
    if (slash) slash[1] = 0;
    for (int i = 0; i < 2; i++) {
        snprintf(path, sizeof path, "%s%s", dir, where[i]);
        if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) {
            char quoted[sizeof path + 2];
            snprintf(quoted, sizeof quoted, "\"%s\"", path);
            ShellExecuteA(g_hwnd, "open", "notepad.exe", quoted, NULL, SW_SHOWNORMAL);
            return;
        }
    }
    ShellExecuteA(g_hwnd, "open", "https://opensource.org/license/bsd-3-clause", NULL, NULL, SW_SHOWNORMAL);
}

/* Wrapped text at (x, y); returns its height. With draw off it only measures. */
static int about_text(HDC dc, int draw, int x, int y, int w, const wchar_t *text, HFONT f, COLORREF c)
{
    RECT r = { x, y, x + w, y };
    SelectObject(dc, f);
    DrawTextW(dc, text, -1, &r, DT_WORDBREAK | DT_NOPREFIX | DT_CALCRECT);
    int h = r.bottom - r.top;
    if (draw) {
        r.right = x + w;
        SetTextColor(dc, c);
        DrawTextW(dc, text, -1, &r, DT_WORDBREAK | DT_NOPREFIX);
    }
    return h;
}

/* One line piece after another; returns the width used, and notes where a link landed. */
static int about_piece(HDC dc, int draw, int x, int y, const wchar_t *text, HFONT f, COLORREF c, int link)
{
    SIZE z;
    SelectObject(dc, f);
    GetTextExtentPoint32W(dc, text, lstrlenW(text), &z);
    if (draw) {
        SetTextColor(dc, c);
        TextOutW(dc, x, y, text, lstrlenW(text));
    }
    if (link >= 0) SetRect(&g_link[link], x, y, x + z.cx, y + z.cy);
    return z.cx;
}

static int about_section(HDC dc, int draw, int x, int y, int w, const wchar_t *title)
{
    y += S(30);
    int tw = about_piece(dc, draw, x, y, title, hFontAboutBold, TC(RGB(20, 20, 20), D_TEXT), -1);
    if (draw) {
        RECT line = { x + tw + S(14), y + S(10), x + w, y + S(10) + 1 };
        HBRUSH b = CreateSolidBrush(TC(RGB(218, 218, 218), RGB(72, 72, 72)));
        FillRect(dc, &line, b);
        DeleteObject(b);
    }
    return y + S(32);
}

/* The buttons under a card, left to right, wrapping if the window is narrow. Returns the new y. */
static int card_buttons(HWND h, int draw, int pad, int y, int width, HWND first, HWND second, HWND third, HWND fourth)
{
    int bw = S(160), bh = S(34), bx = pad;
    HWND buttons[] = { first, second, third, fourth };
    for (int i = 0; i < 4 && buttons[i]; i++) {
        if (bx + bw > width - pad && bx > pad) { bx = pad; y += bh + S(10); }
        if (!draw && h) SetWindowPos(buttons[i], NULL, bx, y, bw, bh, SWP_NOZORDER | SWP_NOACTIVATE);
        bx += bw + S(12);
    }
    return y + bh + S(36);
}

/* The Help card: what each page does, and where to read more. */
static int help_layout(HWND h, HDC dc, int draw, int width, int scroll)
{
    static const wchar_t *const page_name[] = { L"Home", L"Dashboard", L"Sky plot", L"Satellites", L"History", L"Stability",
        L"Position", L"X-Y plot", L"Frequency", L"NMEA server", L"Automation", L"Alerts", L"Events", L"NTP server", L"Terminal" };
    static const wchar_t *const page_what[] = {
        L"Device, GPS and PLL status, ready to use, clock comparison, and the running frequency plan.",
        L"Status and every plot and graph on one screen.",
        L"Where the satellites are, coloured by network.",
        L"Signal strength of each satellite, and antenna tests, saved for comparison.",
        L"Signal and drift graphs, and CSV recording.",
        L"Time locked and losses from a day to 5 years; Allan deviation and drift.",
        L"Heat map or scatter of position fixes, and the position survey.",
        L"Any history value plotted against another.",
        L"Output, frequency plans, presets, your own frequencies and profiles.",
        L"Position and time for other programs, with the address.",
        L"Status for monitoring tools, UBX bridge and automatic profiles.",
        L"What is reported and how, still-running messages, reports, output off after a long loss of lock.",
        L"The event log: start, stop, connection, alerts and changes of the settings.",
        L"Experimental and unsupported; shown only when ticked on Settings.",
        L"Every lbe-mini-gpsdo-control-cli command." };
    COLORREF ink = TC(RGB(20, 20, 20), D_TEXT), dim = TC(RGB(95, 95, 95), RGB(168, 168, 168));
    int pad = S(36), x = pad, w = width - 2 * pad;
    if (w > S(640)) w = S(640);
    int col = x + S(134), y = S(10) - scroll;

    y = about_section(dc, draw, x, y, w, L"Pages");
    for (int i = 0; i < (int)(sizeof page_name / sizeof page_name[0]); i++) {
        about_piece(dc, draw, x, y, page_name[i], hFontAboutBold, ink, -1);
        y += about_text(dc, draw, col, y, x + w - col, page_what[i], hFontAboutBody, ink) + S(10);
    }
    y += about_text(dc, draw, x, y + S(4), w, L"Enlarge on a chart, or a double-click, opens it in its own window.",
                    hFontAboutBody, dim) + S(4);

    y += S(32);
    if (draw) {
        RECT line = { pad, y, width - pad, y + 1 };
        HBRUSH b = CreateSolidBrush(TC(RGB(218, 218, 218), RGB(72, 72, 72)));
        FillRect(dc, &line, b);
        DeleteObject(b);
    }
    y += S(18);
    y += about_text(dc, draw, pad, y, width - 2 * pad, L"The help guide has pictures and every command in full.",
                    hFontAboutBody, dim) + S(18);
    y = card_buttons(h, draw, pad, y, width, hOpenHelp, hCmdList, NULL, NULL);
    return y + scroll;
}

/* Lays the About card out for a width, drawing it if asked, scrolled up by "scroll". Returns the full height. */
static int about_layout(HWND h, HDC dc, int draw, int width, int scroll)
{
    COLORREF ink = TC(RGB(20, 20, 20), D_TEXT), dim = TC(RGB(95, 95, 95), RGB(168, 168, 168));
    COLORREF blue = TC(RGB(0, 95, 184), RGB(96, 165, 250));
    int pad = S(36), logo = S(160), stacked = width < S(640);
    int x = stacked ? pad : pad + logo + S(40);
    int w = width - x - pad;
    if (w > S(640)) w = S(640);
    int y = S(40) - scroll;

    if (draw) DrawIconEx(dc, pad, y, g_logo, logo, logo, 0, NULL, DI_NORMAL);
    if (stacked) y += logo + S(24);

    y += about_text(dc, draw, x, y - S(6), w, L"LBE-Mini GPSDO Control " WIDE(MINIGPS_VERSION), hFontAbout, ink);
    y += about_text(dc, draw, x, y, w, L"for Leo Bodnar Mini Precision GPS Reference Clock", hFontAboutSub, dim) + S(16);
    y += about_text(dc, draw, x, y, w, L"Free, open-source Windows app and command-line tool for the device: "
                    L"frequency settings, GPS and satellite status, history, stability and plots, NMEA and status servers, and alert actions.",
                    hFontAboutBody, ink) + S(18);
    y += about_text(dc, draw, x, y, w, L"Version " WIDE(MINIGPS_VERSION) L"  \x00B7  released " WIDE(MINIGPS_RELEASED),
                    hFontAboutBody, dim) + S(4);
    y += about_text(dc, draw, x, y, w, L"64-bit (" WIDE(MINIGPS_PLATFORM) L")  \x00B7  not made or endorsed by "
                    L"Leo Bodnar Electronics", hFontAboutBody, dim);

    int col = x + S(134);
    y = about_section(dc, draw, x, y, w, L"Credits");
    about_piece(dc, draw, x, y, L"Author", hFontAboutBody, dim, -1);
    about_piece(dc, draw, col, y, L"Martin Niec", hFontAboutBody, ink, -1);
    y += S(32);
    about_piece(dc, draw, x, y, L"Company", hFontAboutBody, dim, -1);
    int used = about_piece(dc, draw, col, y, L"Stratuo \x00B7 ", hFontAboutBody, ink, -1);
    about_piece(dc, draw, col + used, y, L"www.stratuo.com", hFontAboutLink, blue, LINK_SITE);
    y += S(32);
    about_piece(dc, draw, x, y, L"Copyright", hFontAboutBody, dim, -1);
    y += about_text(dc, draw, col, y, x + w - col, L"Copyright \x00A9 2026 Martin Niec, Stratuo", hFontAboutBody, ink);

    y = about_section(dc, draw, x, y, w, L"License");
    used = about_piece(dc, draw, x, y, L"Licensed under the ", hFontAboutBody, ink, -1);
    about_piece(dc, draw, x + used, y, L"BSD 3-Clause License", hFontAboutLink, blue, LINK_LICENSE);
    y += S(24);
    y += about_text(dc, draw, x, y, w, L"(BSD-3-Clause), open source.", hFontAboutBody, ink) + S(10);
    y += about_text(dc, draw, x, y, w, L"Provided \"as is\". No warranty of accuracy or completeness.", hFontAboutBody, dim);

    y = about_section(dc, draw, x, y, w, L"Privacy");
    y += about_text(dc, draw, x, y, w, L"Nothing is sent to the author or anyone else, and there are no analytics or "
                    L"advertising. The network is used only by the servers on the NMEA server, Automation and NTP pages when you switch "
                    L"them on, by a webhook you set up, and by your browser when you open a web link. Programs that connect to the NMEA "
                    L"server receive your position, unless its Position setting leaves it out; the UBX bridge always passes it on. "
                    L"History and survey results are saved only on this PC, in your profile folder, with the average position of your fixes, "
                    L"and so is the event log, without a position.",
                    hFontAboutBody, ink);

    /* under both columns: a rule, where settings live, and the buttons */
    y += S(32);
    if (draw) {
        RECT line = { pad, y, width - pad, y + 1 };
        HBRUSH b = CreateSolidBrush(TC(RGB(218, 218, 218), RGB(72, 72, 72)));
        FillRect(dc, &line, b);
        DeleteObject(b);
    }
    y += S(18);
    y += about_text(dc, draw, pad, y, width - 2 * pad, L"Settings are kept in the registry, under "
                    L"HKEY_CURRENT_USER\\Software\\lbe-mini-gpsdo-control.", hFontAboutBody, dim) + S(18);
    y = card_buttons(h, draw, pad, y, width, hSite, hLicense, hDiag, hSelfTest);
    return y + scroll;
}

/* Which card a panel is, and its layout. */
static int card_index(HWND h) { return h == hAboutCard; }

static int card_layout(HWND h, HDC dc, int draw, int width, int scroll, int about, int place_buttons)
{
    HWND target = place_buttons ? h : NULL;
    return about ? about_layout(target, dc, draw, width, scroll) : help_layout(target, dc, draw, width, scroll);
}

static void about_scroll(HWND h, int to)
{
    RECT r;
    GetClientRect(h, &r);
    int i = card_index(h);
    int most = g_card_height[i] - r.bottom;
    if (to > most) to = most;
    if (to < 0) to = 0;
    g_card_scroll[i] = to;
    HDC dc = GetDC(h);
    card_layout(h, dc, 0, r.right, to, i, 1);              /* moves the buttons */
    ReleaseDC(h, dc);
    SCROLLINFO si = { sizeof si, SIF_RANGE | SIF_PAGE | SIF_POS, 0, g_card_height[i] - 1, (UINT)r.bottom, to, 0 };
    SetScrollInfo(h, SB_VERT, &si, TRUE);
    RedrawWindow(h, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

/* Which link is under the mouse, or -1. */
static int about_link_at(HWND h)
{
    if (!card_index(h)) return -1;                         /* only About has links */
    POINT p;
    GetCursorPos(&p);
    ScreenToClient(h, &p);
    for (int i = 0; i < LINK_COUNT; i++)
        if (PtInRect(&g_link[i], p)) return i;
    return -1;
}

static LRESULT CALLBACK about_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    RECT r;
    switch (m) {
    case WM_ERASEBKGND: return 1;
    case WM_SIZE: {
        GetClientRect(h, &r);
        HDC dc = GetDC(h);
        g_card_height[card_index(h)] = card_layout(h, dc, 0, r.right, 0, card_index(h), 0);
        ReleaseDC(h, dc);
        about_scroll(h, g_card_scroll[card_index(h)]);
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        GetClientRect(h, &r);
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, r.right, r.bottom);
        HGDIOBJ old = SelectObject(mem, bmp), font = SelectObject(mem, hFontUI);
        HBRUSH card = CreateSolidBrush(TC(RGB(255, 255, 255), RGB(40, 40, 40)));
        FillRect(mem, &r, card);
        DeleteObject(card);
        SetBkMode(mem, TRANSPARENT);
        card_layout(h, mem, 1, r.right, g_card_scroll[card_index(h)], card_index(h), 0);
        BitBlt(dc, 0, 0, r.right, r.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, font);
        SelectObject(mem, old);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_VSCROLL: {
        GetClientRect(h, &r);
        SCROLLINFO si = { sizeof si, SIF_TRACKPOS, 0, 0, 0, 0, 0 };
        GetScrollInfo(h, SB_VERT, &si);
        int to = g_card_scroll[card_index(h)];
        switch (LOWORD(w)) {
        case SB_LINEUP:        to -= S(32); break;
        case SB_LINEDOWN:      to += S(32); break;
        case SB_PAGEUP:        to -= r.bottom - S(32); break;
        case SB_PAGEDOWN:      to += r.bottom - S(32); break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION: to = si.nTrackPos; break;
        case SB_TOP:           to = 0; break;
        case SB_BOTTOM:        to = g_card_height[card_index(h)]; break;
        }
        about_scroll(h, to);
        return 0;
    }
    case WM_MOUSEWHEEL:
        about_scroll(h, g_card_scroll[card_index(h)] - GET_WHEEL_DELTA_WPARAM(w) * S(96) / WHEEL_DELTA);
        return 0;
    case WM_SETCURSOR:
        if ((HWND)w == h && about_link_at(h) >= 0) {
            SetCursor(LoadCursor(NULL, IDC_HAND));
            return TRUE;
        }
        break;
    case WM_LBUTTONUP: {
        int link = about_link_at(h);
        if (link >= 0) about_open(link);
        return 0;
    }
    case WM_COMMAND:
        /* a button reached with Tab is scrolled into view; only a click goes on to the main window */
        if (HIWORD(w) == BN_SETFOCUS) about_scroll(h, g_card_height[card_index(h)]);
        if (HIWORD(w) != BN_CLICKED) return 0;
        return SendMessageA(GetParent(h), m, w, l);
    case WM_NOTIFY:
    case WM_DRAWITEM:
        return SendMessageA(GetParent(h), m, w, l);
    case WM_CTLCOLORBTN: {
        static HBRUSH light, dark;
        static int tint = -1;
        if (!light) light = CreateSolidBrush(RGB(255, 255, 255));
        if (tint != g_dark + 2 * g_blue + 4 * g_black) { /* made again when the theme is switched */
            if (dark) DeleteObject(dark);
            dark = CreateSolidBrush(dk(RGB(40, 40, 40)));
            tint = g_dark + 2 * g_blue + 4 * g_black;
        }
        return (LRESULT)(g_dark ? dark : light);
    }
    }
    return DefWindowProcA(h, m, w, l);
}

/* The brushes made from theme colours, made again when the theme changes. */
static void theme_brushes(void)
{
    HBRUSH *mine[] = { &brNavDark, &brInBar, &brDkBg, &brDkEdit };
    const COLORREF col[] = { dk(RGB(16, 16, 16)), C_INBAR, D_BG, D_EDIT };
    for (int i = 0; i < 4; i++) {
        if (*mine[i]) DeleteObject(*mine[i]);
        *mine[i] = CreateSolidBrush(col[i]);
    }
    if (hTerm) SendMessageW(hTerm, EM_SETBKGNDCOLOR, 0, C_TERM_BG);
}

static void theme_apply(void)
{
    g_dark = theme_wants_dark();
    g_blue = g_dark && g_theme == THEME_BLUE;
    g_black = g_dark && g_theme == THEME_BLACK;
    theme_brushes();
    BOOL on = g_dark;
    DwmSetWindowAttribute(g_hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &on, sizeof on);
    title_colour(g_hwnd);
    EnumChildWindows(g_hwnd, theme_child, 0);
    SetWindowTheme(hTerm, g_dark ? L"DarkMode_Explorer" : NULL, NULL);      /* its scroll bar */
    SetWindowTheme(hHelp, g_dark ? L"DarkMode_Explorer" : NULL, NULL);
    SetWindowTheme(hAboutCard, g_dark ? L"DarkMode_Explorer" : NULL, NULL);
    events_theme();
    SetWindowPos(g_hwnd, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    RedrawWindow(g_hwnd, NULL, NULL, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_FRAME);
    for (int v = 0; v < VIEW_COUNT; v++)
        if (g_pop[v]) title_theme(g_pop[v]);
}

/* Sun, moon, or a half-filled circle for "follow Windows". */
static void draw_theme_glyph(HDC dc, int cx, int cy, COLORREF c)
{
    int r = S(6);
    HBRUSH br = CreateSolidBrush(c);
    HPEN pen = CreatePen(PS_SOLID, S(1), c);
    HGDIOBJ ob = SelectObject(dc, br), op = SelectObject(dc, pen);
    if (g_theme == THEME_LIGHT) {
        static const int ray[8][2] = { {10,0}, {7,7}, {0,10}, {-7,7}, {-10,0}, {-7,-7}, {0,-10}, {7,-7} };
        Ellipse(dc, cx - S(3), cy - S(3), cx + S(4), cy + S(4));
        for (int i = 0; i < 8; i++) {
            MoveToEx(dc, cx + ray[i][0] * S(5) / 10, cy + ray[i][1] * S(5) / 10, NULL);
            LineTo(dc, cx + ray[i][0] * S(8) / 10, cy + ray[i][1] * S(8) / 10);
        }
    } else if (g_theme == THEME_DARK || g_theme == THEME_BLUE || g_theme == THEME_BLACK) {   /* a moon for the dark themes */
        HRGN moon = CreateEllipticRgn(cx - r, cy - r, cx + r + 1, cy + r + 1);
        HRGN bite = CreateEllipticRgn(cx - r / 4, cy - r - r / 3, cx + r + r, cy + r / 2);
        CombineRgn(moon, moon, bite, RGN_DIFF);
        FillRgn(dc, moon, br);
        DeleteObject(moon);
        DeleteObject(bite);
    } else {
        SelectObject(dc, GetStockObject(NULL_BRUSH));
        Ellipse(dc, cx - r, cy - r, cx + r + 1, cy + r + 1);
        SelectObject(dc, br);
        Chord(dc, cx - r, cy - r, cx + r + 1, cy + r + 1, cx, cy - r, cx, cy + r);
    }
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(br);
    DeleteObject(pen);
}

static void box_dc(HDC dc, RECT r, COLORREF inside, COLORREF edge)
{
    HBRUSH br = CreateSolidBrush(inside), eb = CreateSolidBrush(edge);
    FillRect(dc, &r, br);
    FrameRect(dc, &r, eb);
    DeleteObject(br);
    DeleteObject(eb);
}

static void fill_dc(HDC dc, int l, int t, int r, int b, COLORREF c)
{
    RECT rc = { l, t, r, b };
    HBRUSH br = CreateSolidBrush(c);
    FillRect(dc, &rc, br);
    DeleteObject(br);
}

/* NM_CUSTOMDRAW from a button or check box. */
static LRESULT button_draw(const NMCUSTOMDRAW *cd)
{
    HWND h = cd->hdr.hwndFrom;
    int theme_button = h == hTheme;
    RECT r = cd->rc;
    if (!g_dark) {                                  /* Windows draws it; only add the glyph */
        if (theme_button && cd->dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYPOSTPAINT;
        if (theme_button && cd->dwDrawStage == CDDS_POSTPAINT)
            draw_theme_glyph(cd->hdc, r.left + S(18), (r.top + r.bottom) / 2, RGB(40, 40, 40));
        return CDRF_DODEFAULT;
    }
    if (cd->dwDrawStage != CDDS_PREPAINT) return CDRF_DODEFAULT;

    HDC dc = cd->hdc;
    LONG style = GetWindowLongA(h, GWL_STYLE) & BS_TYPEMASK;
    int check = style == BS_AUTOCHECKBOX || style == BS_CHECKBOX;
    int off = !IsWindowEnabled(h);
    COLORREF text = off ? D_OFF : D_TEXT;
    COLORREF edge = (cd->uItemState & CDIS_FOCUS) && (cd->uItemState & CDIS_SHOWKEYBOARDCUES) ? C_ACCENT : D_BORDER;
    char t[64];
    win_text(h, t, sizeof t);
    SelectObject(dc, (HFONT)SendMessageA(h, WM_GETFONT, 0, 0));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, text);
    FillRect(dc, &r, brDkBg);

    if (check) {
        int side = S(14), top = (r.top + r.bottom - side) / 2;
        int ticked = SendMessageA(h, BM_GETCHECK, 0, 0) == BST_CHECKED;
        RECT b = { r.left, top, r.left + side, top + side };
        COLORREF fillc = ticked ? (off ? dk(RGB(80, 80, 80)) : C_ACCENT) : (cd->uItemState & CDIS_HOT) ? dk(RGB(60, 60, 60)) : D_EDIT;
        box_dc(dc, b, fillc, ticked ? fillc : (edge == C_ACCENT ? C_ACCENT : dk(RGB(150, 150, 150))));
        if (ticked) {
            HPEN pen = CreatePen(PS_SOLID, S(2), RGB(255, 255, 255));
            HGDIOBJ op = SelectObject(dc, pen);
            MoveToEx(dc, b.left + side * 2 / 10, top + side * 5 / 10, NULL);
            LineTo(dc, b.left + side * 4 / 10, top + side * 7 / 10);
            LineTo(dc, b.left + side * 8 / 10, top + side * 3 / 10);
            SelectObject(dc, op);
            DeleteObject(pen);
        }
        r.left += side + S(6);
        DrawTextA(dc, t, -1, &r, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    } else {
        COLORREF face = off ? dk(RGB(40, 40, 40)) : (cd->uItemState & CDIS_SELECTED) ? dk(RGB(45, 45, 45)) :
                        (cd->uItemState & CDIS_HOT) ? dk(RGB(72, 72, 72)) : dk(RGB(56, 56, 56));
        box_dc(dc, r, face, edge);
        if (theme_button) draw_theme_glyph(dc, r.left + S(18), (r.top + r.bottom) / 2, text);
        DrawTextA(dc, t, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    return CDRF_SKIPDEFAULT;
}

static LRESULT CALLBACK group_sub(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref)
{
    (void)id; (void)ref;
    if (!g_dark || m != WM_PAINT) return DefSubclassProc(h, m, w, l);
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(h, &ps);
    RECT r;
    GetClientRect(h, &r);
    char t[96];
    win_text(h, t, sizeof t);
    SelectObject(dc, hFontUI);
    SIZE sz;
    GetTextExtentPoint32A(dc, t, (int)strlen(t), &sz);
    RECT frame = { r.left, r.top + sz.cy / 2, r.right, r.bottom };
    HBRUSH eb = CreateSolidBrush(D_BORDER);
    FrameRect(dc, &frame, eb);
    DeleteObject(eb);
    SetBkColor(dc, D_BG);
    SetTextColor(dc, D_TEXT);
    TextOutA(dc, S(9), 0, t, (int)strlen(t));
    EndPaint(h, &ps);
    return 0;
}

static LRESULT CALLBACK status_sub(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref)
{
    (void)id; (void)ref;
    if (g_dark && m == WM_ERASEBKGND) return 1;
    if (!g_dark || m != WM_PAINT) return DefSubclassProc(h, m, w, l);
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(h, &ps);
    RECT r;
    GetClientRect(h, &r);
    FillRect(dc, &r, brDkBg);
    fill_dc(dc, r.left, r.top, r.right, r.top + 1, D_BORDER);
    SelectObject(dc, hFontUI);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, D_TEXT);
    int parts = (int)SendMessageA(h, SB_GETPARTS, 0, 0);
    for (int i = 0; i < parts; i++) {
        RECT pr;
        SendMessageA(h, SB_GETRECT, i, (LPARAM)&pr);
        char t[700] = "";
        if (LOWORD(SendMessageA(h, SB_GETTEXTLENGTHA, i, 0)) < sizeof t) SendMessageA(h, SB_GETTEXTA, i, (LPARAM)t);
        if (i) fill_dc(dc, pr.left, pr.top + S(2), pr.left + 1, pr.bottom - S(2), D_BORDER);
        pr.left += S(5);
        DrawTextA(dc, t, -1, &pr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_EXPANDTABS | DT_NOPREFIX);
    }
    EndPaint(h, &ps);
    return 0;
}

/* A drop-down list asks the combo box itself for its colours. */
static LRESULT CALLBACK combo_sub(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref)
{
    (void)id; (void)ref;
    if (g_dark && (m == WM_CTLCOLORLISTBOX || m == WM_CTLCOLOREDIT)) {
        SetTextColor((HDC)w, D_TEXT);
        SetBkColor((HDC)w, D_EDIT);
        return (LRESULT)brDkEdit;
    }
    return DefSubclassProc(h, m, w, l);
}

static void theme_menu(void)
{
    HMENU menu = CreatePopupMenu();
    AppendMenuA(menu, MF_STRING, ID_TH_SYSTEM, "Follow Windows");
    AppendMenuA(menu, MF_STRING, ID_TH_LIGHT, "Light");
    AppendMenuA(menu, MF_STRING, ID_TH_DARK, "Dark");
    AppendMenuA(menu, MF_STRING, ID_TH_BLUE, "Dark blue");
    AppendMenuA(menu, MF_STRING, ID_TH_BLACK, "Black");
    CheckMenuRadioItem(menu, ID_TH_SYSTEM, ID_TH_BLACK, ID_TH_SYSTEM + g_theme, MF_BYCOMMAND);
    RECT r;
    GetWindowRect(hTheme, &r);
    TrackPopupMenu(menu, TPM_RIGHTALIGN, r.right, r.bottom, 0, g_hwnd, NULL);
    DestroyMenu(menu);
}

/* ------------------------------------------------------------------ */
/* Main window                                                          */
/* ------------------------------------------------------------------ */

static HWND mk(DWORD ex, const char *cls, const char *text, DWORD style, int id, HFONT f)
{
    HWND h = CreateWindowExA(ex, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10,
                             g_hwnd, (HMENU)(INT_PTR)id, GetModuleHandleA(NULL), NULL);
    SendMessageA(h, WM_SETFONT, (WPARAM)(f ? f : hFontUI), FALSE);
    return h;
}

/* ------------------------------------------------------------------ */
/* Left-hand menu                                                       */
/* ------------------------------------------------------------------ */

#define NAV_W  (g_collapsed ? S(52) : S(210))
#define C_NAV      TC(RGB(228, 228, 228), RGB(16, 16, 16))
#define C_NAV_SEL  (g_black ? RGB(44, 44, 46) : TC(RGB(255, 255, 255), RGB(46, 46, 46)))
#define C_NAV_HOT  (g_black ? RGB(28, 28, 30) : TC(RGB(215, 215, 215), RGB(34, 34, 34)))
#define C_NAV_TEXT TC(RGB(25, 25, 25), RGB(236, 236, 236))

static void pill(HDC dc, int x, int y, int w, int h, COLORREF inside, COLORREF edge)
{
    HBRUSH br = CreateSolidBrush(inside);
    HPEN pen = CreatePen(PS_INSIDEFRAME, S(1), edge);
    HGDIOBJ ob = SelectObject(dc, br), op = SelectObject(dc, pen);
    RoundRect(dc, x, y, x + w, y + h, h, h);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(br);
    DeleteObject(pen);
}

/* Owner-drawn menu buttons: real buttons, so Tab, Space and screen-reader names work. */
static void nav_draw(const DRAWITEMSTRUCT *d)
{
    HDC dc = d->hDC;
    RECT r = d->rcItem;
    int id = (int)d->CtlID, page = id - ID_NAV;
    int selected = page >= 0 && page < PG_COUNT && page == g_page;
    int hot = g_hot_nav == id || (d->itemState & ODS_SELECTED);

    fill_dc(dc, r.left, r.top, r.right, r.bottom, C_NAV);
    if (selected || hot) {
        COLORREF face = selected ? C_NAV_SEL : C_NAV_HOT;
        HRGN rgn = CreateRoundRectRgn(r.left + S(4), r.top + S(2), r.right - S(4) + 1, r.bottom - S(2) + 1, S(8), S(8));
        HBRUSH br = CreateSolidBrush(face);
        FillRgn(dc, rgn, br);
        DeleteObject(br);
        DeleteObject(rgn);
    }
    if (selected) pill(dc, r.left + S(4), r.top + S(9), S(4), r.bottom - r.top - S(18), C_ACCENT, C_ACCENT);

    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, C_NAV_TEXT);

    wchar_t glyph[2] = { id == ID_BURGER ? 0xE700 : pages[page].icon, 0 };
    RECT ic = { r.left + S(8), r.top, r.left + S(44), r.bottom };
    SelectObject(dc, hFontIcon);
    DrawTextW(dc, glyph, 1, &ic, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    if (!g_collapsed && id != ID_BURGER) {
        RECT t = { r.left + S(52), r.top, r.right - S(8), r.bottom };
        SelectObject(dc, hFontNav);
        DrawTextA(dc, pages[page].name, -1, &t, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }
    if ((d->itemState & ODS_FOCUS) && !(d->itemState & ODS_NOFOCUSRECT)) {
        RECT f = { r.left + S(4), r.top + S(2), r.right - S(4), r.bottom - S(2) };
        HBRUSH br = CreateSolidBrush(C_ACCENT);
        FrameRect(dc, &f, br);
        DeleteObject(br);
    }
}

static LRESULT CALLBACK nav_sub(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref)
{
    (void)id; (void)ref;
    int me = GetDlgCtrlID(h);
    if (m == WM_LBUTTONDBLCLK) m = WM_LBUTTONDOWN;       /* every click counts */
    if (m == WM_ERASEBKGND) return 1;
    if (m == WM_MOUSEMOVE && g_hot_nav != me) {
        TRACKMOUSEEVENT t = { sizeof t, TME_LEAVE, h, 0 };
        TrackMouseEvent(&t);
        /* The mouse can reach this button before the last one hears it has left,
           so repaint the last one now or it keeps its hover colour. */
        HWND was = g_hot_nav ? GetDlgItem(GetParent(h), g_hot_nav) : NULL;
        g_hot_nav = me;
        if (was) InvalidateRect(was, NULL, FALSE);
        InvalidateRect(h, NULL, FALSE);
    }
    if (m == WM_MOUSELEAVE) {
        if (g_hot_nav == me) g_hot_nav = 0;
        InvalidateRect(h, NULL, FALSE);                    /* always: drop any hover colour */
    }
    return DefSubclassProc(h, m, w, l);
}

static HWND nav_button(const char *name, int id)
{
    HWND h = mk(0, "BUTTON", name, BS_OWNERDRAW | WS_TABSTOP, id, NULL);
    SetWindowSubclass(h, nav_sub, 6, 0);
    TOOLINFOA ti = { .cbSize = TTTOOLINFOA_V2_SIZE, .uFlags = TTF_IDISHWND | TTF_SUBCLASS, .hwnd = g_hwnd,
                     .uId = (UINT_PTR)h, .lpszText = (char *)name };
    SendMessageA(hTip, TTM_ADDTOOLA, 0, (LPARAM)&ti);
    return h;
}

/* Settings were kept under Software\\gpsdo-config for 0.0.29 to 0.0.32 and Software\\minigps up to
   0.0.28. Copy the newest of them once to the new key; the old keys are left in place. */
static void settings_migrate(void)
{
    static const char *const earlier[] = { "Software\\gpsdo-config", "Software\\minigps" };
    HKEY k, old, now;
    if (strstr(THEME_KEY, "-test")) return;             /* a test starts with the defaults */
    if (!RegOpenKeyExA(HKEY_CURRENT_USER, THEME_KEY, 0, KEY_READ, &k)) { RegCloseKey(k); return; }
    for (int i = 0; i < 2; i++) {
        if (RegOpenKeyExA(HKEY_CURRENT_USER, earlier[i], 0, KEY_READ, &old)) continue;
        if (!RegCreateKeyExA(HKEY_CURRENT_USER, THEME_KEY, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &now, NULL)) {
            RegCopyTreeA(old, NULL, now);
            RegCloseKey(now);
        }
        RegCloseKey(old);
        return;
    }
}

static void menu_state_load(void)
{
    DWORD v, n = sizeof v;
    if (!RegGetValueA(HKEY_CURRENT_USER, THEME_KEY, "Collapsed", RRF_RT_REG_DWORD, NULL, &v, &n)) g_collapsed = v != 0;
}

static void menu_state_save(const char *name, int value) { setting_number(name, value); }

/* ------------------------------------------------------------------ */
/* Pages: every control stays a child of the main window; layout() shows */
/* the ones that belong to the current page and hides the rest.          */
/* ------------------------------------------------------------------ */

static DWORD_PTR g_pass;

static void place(HWND h, int x, int y, int w, int ht)
{
    SetPropA(h, "pass", (HANDLE)g_pass);
    MoveWindow(h, x, y, w, ht, TRUE);
    ShowWindow(h, SW_SHOWNA);
}

/* The toolbar of Dashboard, Satellites, History and X-Y plot: one time range for all of them. */
static void place_time_row(int x, int bottom)
{
    place(hRangeLbl, x, bottom - S(21), S(70), S(20));
    place(hRange, x + S(72), bottom - S(25), S(130), S(260));
    place(hExpCsv, x + S(214), bottom - S(26), S(104), S(26));
    place(hExpPdf, x + S(324), bottom - S(26), S(104), S(26));
}

/* The height a static text needs at width w, as it wraps. */
static int text_height(HWND h, int w)
{
    char t[400];
    win_text(h, t, sizeof t);
    HDC dc = GetDC(h);
    HGDIOBJ old = SelectObject(dc, (HFONT)SendMessageA(h, WM_GETFONT, 0, 0));
    RECT r = { 0, 0, w, 0 };
    DrawTextA(dc, t, -1, &r, DT_WORDBREAK | DT_NOPREFIX | DT_CALCRECT);
    SelectObject(dc, old);
    ReleaseDC(h, dc);
    return r.bottom;
}

static void layout_terminal(int x, int y, int w, int bottom)
{
    int barh = S(30), bw = S(70), lw = S(110);
    int lh = text_height(hTermLbl, w);              /* the hint takes two lines on a narrow window */
    if (lh < S(20)) lh = S(20);
    place(hTermLbl, x, y, w, lh);
    y += lh + S(2);
    int th = bottom - barh - y;
    if (th < S(40)) th = S(40);
    RECT was;
    GetWindowRect(hTerm, &was);
    place(hTerm, x, y, w, th);
    /* RichEdit wraps text for a new size only when it paints. WM_APP_BOTTOM paints first and scrolls to the newest line
       then: before that, text that fitted the size before has nothing to scroll, and the oldest lines stay. */
    if (was.right - was.left != w || was.bottom - was.top != th) PostMessageA(g_hwnd, WM_APP_BOTTOM, 0, 0);
    place(hBar, x, y + th, w - 2 * bw - lw - S(18), barh);
    place(hTermCmds, x + w - 2 * bw - lw - S(12), y + th + S(2), lw, S(26));
    place(hRun, x + w - 2 * bw - S(6), y + th + S(2), bw, S(26));
    place(hStop, x + w - bw, y + th + S(2), bw, S(26));
}

static void layout(int w, int h)
{
    RECT sb;
    SendMessageA(hStatus, WM_SIZE, 0, 0);
    GetWindowRect(hStatus, &sb);
    int sbh = sb.bottom - sb.top, nav = NAV_W, bottom = h - sbh - S(10);
    g_pass++;

    /* menu */
    int ny = S(8), ih = S(38);
    place(hBurger, 0, ny, S(52), ih); ny += ih + S(6);
    int by = h - sbh - S(6) - 3 * ih, items = 0;
    for (int i = PG_HOME; i <= PG_TERM; i++) items += !(i == PG_NTP && !g_ntp_menu);
    int ti = items ? (by - S(6) - ny) / items : ih;    /* a short window: closer rows, never over Help */
    if (ti > ih) ti = ih;
    if (ti < S(24)) ti = S(24);
    for (int i = PG_HOME; i <= PG_TERM; i++) {
        if (i == PG_NTP && !g_ntp_menu) continue;      /* experimental: only when ticked on Settings */
        place(hNav[i], 0, ny, nav, ti);
        ny += ti;
    }
    place(hNav[PG_HELP], 0, by, nav, ih);
    place(hNav[PG_ABOUT], 0, by + ih, nav, ih);
    place(hNav[PG_SETTINGS], 0, by + 2 * ih, nav, ih);

    /* page */
    int x = nav + S(16), cw = w - x - S(16), y = S(54);
    place(hTitle, x, S(12), cw, S(32));
    switch (g_page) {
    case PG_HOME: {
        place(hDevLbl, x, y + S(4), S(48), S(20));
        place(hDevice, x + S(50), y, S(200), S(200));
        place(hRefresh, x + S(256), y - S(1), S(76), S(26));
        place(hConn, x, y + S(g_conn_two ? 28 : 34), cw, S(g_conn_two ? 36 : 20));
        int gy = y + S(64), gw = cw > S(640) ? S(640) : cw, gh = S(178) + home_rows_height();
        place(hGrpStat, x, gy, gw, gh);
        place(hGpsLbl, x + S(14), gy + S(30), S(32), S(20));
        place(hGps, x + S(48), gy + S(26), S(130), S(26));
        place(hPllLbl, x + S(196), gy + S(30), S(30), S(20));
        place(hPll, x + S(228), gy + S(26), S(130), S(26));
        place(hLoss, x + S(376), gy + S(30), gw - S(390), S(20));
        home_rows(x + S(14), gy + S(62), gw - S(28));
        place(hCurPlan, x + S(14), gy + gh + S(18), gw - S(28), S(92));
        break;
    }
    case PG_DASH:
        place_time_row(x, y + S(26));
        place(hSats, x, y + S(34), cw, bottom - y - S(34));
        break;
    case PG_SKY:
        place(hMaskLbl, x, y + S(5), S(40), S(20));
        place(hMask, x + S(44), y + S(1), S(170), S(24));
        place(hTrails, x + S(222), y + S(2), S(100), S(22));
        place(hHeat, x + S(324), y + S(2), S(92), S(22));
        place(hEstimate, x + S(418), y + S(2), S(108), S(22));
        place(hClearTrails, x + S(532), y, S(100), S(26));
        place(hMaskNote, x + S(44), y + S(29), cw - S(44), S(18));
        place(hSats, x, y + S(50), cw, bottom - y - S(50));
        break;
    case PG_SATS:
        place_time_row(x, y + S(26));
        place(hByNet, x + S(436), y + S(2), S(170), S(22));
        place(hSats, x, y + S(34), cw, bottom - y - S(34) - ant_place(x, bottom, cw));
        break;
    case PG_POS: {
        int rx = x, nx = x;                       /* hidden: no box for a reference, and the others move up */
        if (!hide_pos()) {
            place(hRefLbl, x, y + S(5), S(70), S(20));
            place(hRef, x + S(74), y + S(1), S(180), S(24));
            rx += S(262);
            nx += S(74);
        }
        place(hClearPos, rx, y, S(100), S(26));
        place(hStyleLbl, rx + S(108), y, 0, 0);
        place(hPickLbl, rx + S(224), y, 0, 0);
        place(hStyle, rx + S(108), y + S(1), S(108), S(200));
        place(hPick, rx + S(224), y + S(1), S(150), S(260));
        place(hRefNote, nx, y + S(29), x + cw - nx, S(18));
        place(hSats, x, y + S(50), cw, bottom - y - S(50) - survey_place(x, bottom, cw));
        break;
    }
    case PG_XY:
        place_time_row(x, y + S(26));
        place(hXLbl, x, y + S(39), S(14), S(20));
        place(hXSel, x + S(18), y + S(35), S(190), S(260));
        place(hYLbl, x + S(224), y + S(39), S(14), S(20));
        place(hYSel, x + S(242), y + S(35), S(190), S(260));
        place(hSwap, x + S(446), y + S(34), S(120), S(26));
        place(hSats, x, y + S(68), cw, bottom - y - S(68));
        break;
    case PG_STAB:
        place_time_row(x, y + S(26));
        place(hSats, x, y + S(34), cw, bottom - y - S(34));
        break;
    case PG_AUTO: {
        int tight = bottom - y < S(580);                 /* a short window: closer rows, so the note fits */
        int lx = x + S(110), fw = cw - S(110) > S(520) ? S(520) : cw - S(110), r = tight ? S(27) : S(30), gap = tight ? S(4) : S(10);
        int yy = y;
        place(hAutoHead[0], x, yy, cw, S(20)); yy += S(24);
        place(hHttp, lx, yy, S(140), S(22));
        place(hHttpLan, lx + S(150), yy, S(190), S(22));
        place(hHttpPortLbl, lx + S(350), yy + S(3), S(34), S(20));
        place(hHttpPort, lx + S(386), yy - S(1), S(64), S(24)); yy += r;
        place(hHttpAddrLbl, x, yy + S(4), S(100), S(20));
        place(hHttpAddr, lx, yy, S(260), S(24));
        place(hHttpCopy, lx + S(268), yy - S(1), S(80), S(26));
        place(hHttpState, lx + S(356), yy + S(4), cw - S(466), S(20)); yy += r + gap;
        place(hAutoHead[1], x, yy, cw, S(20)); yy += S(24);
        place(hUbx, lx, yy, S(140), S(22));
        place(hUbxLan, lx + S(150), yy, S(190), S(22));
        place(hUbxPortLbl, lx + S(350), yy + S(3), S(34), S(20));
        place(hUbxPort, lx + S(386), yy - S(1), S(64), S(24)); yy += r;
        place(hUbxAddrLbl, x, yy + S(4), S(100), S(20));
        place(hUbxAddr, lx, yy, S(260), S(24));
        place(hUbxCopy, lx + S(268), yy - S(1), S(80), S(26));
        place(hUbxState, lx + S(356), yy + S(4), cw - S(466), S(20)); yy += r + gap;
        place(hAutoHead[3], x, yy, cw, S(20)); yy += S(24);
        place(hAutoConn, lx, yy, S(118), S(22));
        place(hSerialLbl, lx + S(120), yy, 0, 0);
        place(hAutoSerial, lx + S(120), yy - S(1), S(90), S(24));
        place(hAutoLoad1, lx + S(216), yy + S(3), S(80), S(20));
        place(hAutoCPath, lx + S(298), yy - S(1), fw - S(386) > S(120) ? fw - S(386) : S(120), S(24));
        place(hAutoCBrowse, lx + S(298) + (fw - S(386) > S(120) ? fw - S(386) : S(120)) + S(8), yy - S(2), S(80), S(26)); yy += r;
        place(hAutoTimeOn, lx, yy, S(118), S(22));
        place(hTimeLbl, lx + S(120), yy, 0, 0);
        place(hAutoTime, lx + S(120), yy - S(1), S(90), S(24));
        place(hAutoLoad2, lx + S(216), yy + S(3), S(80), S(20));
        place(hAutoTPath, lx + S(298), yy - S(1), fw - S(386) > S(120) ? fw - S(386) : S(120), S(24));
        place(hAutoTBrowse, lx + S(298) + (fw - S(386) > S(120) ? fw - S(386) : S(120)) + S(8), yy - S(2), S(80), S(26)); yy += r;
        place(hAutoState, lx, yy, cw - S(110), S(20)); yy += S(26);
        place(hAutoNote, x, yy, cw > S(640) ? S(640) : cw, bottom - yy > S(40) ? bottom - yy : S(40));
        break;
    }
    case PG_ALERTS: alerts_layout(x, y, cw, bottom); break;
    case PG_EVENTS: events_layout(x, y, cw, bottom); break;
    case PG_HIST:
        place_time_row(x, y + S(26));
        place(hRecord, x + S(436), y, S(120), S(26));
        place(hRecLbl, x + S(564), y + S(5), cw - S(564), S(20));
        place(hSats, x, y + S(34), cw, bottom - y - S(34));
        break;
    case PG_FREQ:
        layout_terminal(x, output_place(x, y, cw) + S(8), cw, bottom);
        break;
    case PG_NMEA:
    {
        int lw = S(80), lx = x + lw, fw = cw - lw > S(440) ? S(440) : cw - lw;
        place(hNmea, lx, y, S(120), S(22));
        place(hNmeaLan, lx + S(130), y, S(200), S(22));
        place(hNmeaPortLbl, x, y + S(41), S(70), S(20));
        place(hNmeaPort, lx, y + S(37), S(70), S(24));
        place(hAddrLbl, x, y + S(77), S(70), S(20));
        place(hAddr, lx, y + S(73), S(200), S(24));
        place(hCopy, lx + S(208), y + S(72), S(90), S(26));
        place(hSentLbl, x, y + S(114), S(76), S(20));
        int per = cw - lw >= S(7 * 66) ? 7 : 4;                 /* one row, or two when narrow */
        for (int k = 0; k < NS_COUNT; k++)
            place(hSent[k], lx + (k % per) * S(66), y + S(112) + (k / per) * S(28), S(62), S(22));
        int y2 = y + S(112) + (per == 7 ? S(36) : S(64));
        place(hTalkLbl, x, y2 + S(4), S(76), S(20));
        place(hTalk, lx, y2, S(220), S(200));
        place(hPosLbl, x, y2 + S(40), S(76), S(20));
        place(hPos, lx, y2 + S(36), S(220), S(200));
        place(hNmeaState, lx, y2 + S(76), cw - lw, S(20));
        place(hClientsLbl, x, y2 + S(106), S(76), S(20));
        place(hClients, lx, y2 + S(104), fw, S(84));
        place(hKick, lx, y2 + S(194), S(120), S(26));
        place(hNmeaNote, x, y2 + S(234), cw > S(600) ? S(600) : cw, S(90));
        break;
    }
        break;
    case PG_NTP:
        place(hNtp, x + S(80), y, S(110), S(22));
        place(hNtpLan, x + S(200), y, S(200), S(22));
        place(hNtpPortLbl, x, y + S(41), S(70), S(20));
        place(hNtpPort, x + S(80), y + S(37), S(70), S(24));
        place(hNtpDelayLbl, x, y + S(77), S(76), S(20));
        place(hNtpDelay, x + S(80), y + S(73), S(70), S(24));
        place(hNtpMs, x + S(156), y + S(77), S(200), S(20));
        place(hNtpAddrLbl, x, y + S(113), S(70), S(20));
        place(hNtpAddr, x + S(80), y + S(109), S(200), S(24));
        place(hNtpCopy, x + S(288), y + S(108), S(90), S(26));
        place(hNtpState, x + S(80), y + S(146), cw - S(80), S(40));
        place(hNtpWarn, x, y + S(192), cw > S(640) ? S(640) : cw, S(24));
        place(hNtpNote, x, y + S(220), cw > S(640) ? S(640) : cw, S(250));
        break;
    case PG_TERM:
        layout_terminal(x, y, cw, bottom);
        break;
    case PG_HELP:
        place(hHelp, x, y, cw, bottom - y);
        break;
    case PG_ABOUT:
        place(hAboutCard, x, y, cw, bottom - y);
        break;
    case PG_SETTINGS:
        place(hThemeLbl, x, y + S(5), S(100), S(20));
        place(hTheme, x + S(110), y, S(120), S(28));
        place(hSound, x + S(110), y + S(44), S(120), S(22));
        place(hRunLbl, x, y + S(90), S(100), S(20));
        place(hTray, x + S(110), y + S(88), S(440), S(22));
        place(hStartup, x + S(110), y + S(118), S(440), S(22));
        place(hHistLbl, x, y + S(164), S(100), S(20));
        place(hKeepHist, x + S(110), y + S(162), cw - S(120) > S(520) ? S(520) : cw - S(120), S(22));
        place(hClearHist, x + S(110), y + S(192), S(190), S(26));
        place(hExpLbl, x, y + S(240), S(100), S(20));
        place(hNtpMenu, x + S(110), y + S(238), cw - S(120) > S(520) ? S(520) : cw - S(120), S(22));
        place(hSetNote, x, switches_layout(x, y + S(284), cw), cw > S(640) ? S(640) : cw, S(130));
        break;
    }

    for (HWND c = GetWindow(g_hwnd, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT))
        if (c != hStatus && GetPropA(c, "pass") != (HANDLE)g_pass) ShowWindow(c, SW_HIDE);

    int parts[3] = { w - S(520), w - S(170), -1 };     /* running command, last alert, device type */
    SendMessageA(hStatus, SB_SETPARTS, 3, (LPARAM)parts);
}

static void relayout(void)
{
    RECT cr;
    GetClientRect(g_hwnd, &cr);
    layout(cr.right, cr.bottom);
    RedrawWindow(g_hwnd, NULL, NULL, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN);
}

static void show_page(int page)
{
    g_page = page;
    if (page == PG_HELP || page == PG_ABOUT) g_card_scroll[page == PG_ABOUT] = 0;
    if (page == PG_DASH) g_view = VIEW_DASH;
    else if (page == PG_SKY) g_view = VIEW_SKY;
    else if (page == PG_SATS) g_view = VIEW_SATS;
    else if (page == PG_HIST) g_view = VIEW_HIST;
    else if (page == PG_STAB) g_view = VIEW_STAB;
    else if (page == PG_POS) g_view = VIEW_POS;
    else if (page == PG_XY) g_view = VIEW_XY;
    SetWindowTextA(hTitle, pages[page].name);
    relayout();
    page_shown(page);
    if (!IsWindowVisible(GetFocus()) && GetActiveWindow() == g_hwnd) SetFocus(hNav[page]);
    PostMessageA(g_hwnd, WM_APP_BOTTOM, 0, 0);              /* text added while hidden */
}

/* The PDF sits beside the program, or in docs next to the gui folder. */
static void open_help(void)
{
    static const char *const where[] = { "lbe-mini-gpsdo-control-help.pdf", "..\\docs\\lbe-mini-gpsdo-control-help.pdf" };
    char dir[MAX_PATH], path[MAX_PATH * 2];
    GetModuleFileNameA(NULL, dir, sizeof dir);
    char *slash = strrchr(dir, '\\');
    if (slash) slash[1] = 0;
    for (int i = 0; i < 2; i++) {
        snprintf(path, sizeof path, "%s%s", dir, where[i]);
        if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) {
            ShellExecuteA(g_hwnd, "open", path, NULL, NULL, SW_SHOWNORMAL);
            return;
        }
    }
    MessageBoxA(g_hwnd, "lbe-mini-gpsdo-control-help.pdf was not found beside the program or in the docs folder.",
                "Help", MB_OK | MB_ICONINFORMATION);
}

static devinfo_t g_devs[16];
static int g_ndev;

static void refresh_devices(void)
{
    char prev[64];
    EnterCriticalSection(&g_cs);
    snprintf(prev, sizeof prev, "%s", g_serial);
    LeaveCriticalSection(&g_cs);
    g_ndev = enum_devices(g_devs, 16);
    SendMessageA(hDevice, CB_RESETCONTENT, 0, 0);
    int sel = 0;
    for (int i = 0; i < g_ndev; i++) {
        char t[96];
        snprintf(t, sizeof t, "%s", g_devs[i].serial);
        SendMessageA(hDevice, CB_ADDSTRING, 0, (LPARAM)t);
        if (!strcmp(t, prev)) sel = i;
    }
    if (!g_ndev) SendMessageA(hDevice, CB_ADDSTRING, 0, (LPARAM)"(none found)");
    SendMessageA(hDevice, CB_SETCURSEL, sel, 0);
    char now[64] = "";
    if (g_ndev) snprintf(now, sizeof now, "%s", g_devs[sel].serial);
    EnterCriticalSection(&g_cs);
    int changed = strcmp(now, g_serial) != 0;
    if (changed && now[0] && g_serial[0]) { alert_reset(); tests_other_device(); }
    snprintf(g_serial, sizeof g_serial, "%s", now);
    LeaveCriticalSection(&g_cs);
    if (changed) InterlockedExchange(&g_reconnect, 1);
}

static void freq_clean(const char *raw, char *out, int n)
{
    int k = 0;
    /* Spaces go, and so does a comma between thousands ("10,000,000"). Any other
       comma, such as the decimal comma in "10,5M", stays so that it is refused
       as the CLI refuses it, instead of quietly becoming 105M. */
    for (const char *p = raw; *p && k < n - 1; p++) {
        if (*p == ' ') continue;
        if (*p == ',' && k > 0 && isdigit((unsigned char)out[k - 1]) && isdigit((unsigned char)p[1])
            && isdigit((unsigned char)p[2]) && isdigit((unsigned char)p[3]) && !isdigit((unsigned char)p[4])) continue;
        out[k++] = *p;
    }
    out[k] = 0;
}

static void freq_text(char *out, int n)       /* the Frequency box */
{
    char raw[64];
    win_text(hFreq, raw, sizeof raw);
    freq_clean(raw, out, n);
}

/* Ask for a file, then run the CLI's save or load command on it. */
static void profile_ask(int saving)
{
    char path[MAX_PATH] = "";
    if (saving) snprintf(path, sizeof path, "reference-profile.ini");
    OPENFILENAMEA o = { .lStructSize = sizeof o };
    o.hwndOwner = g_hwnd;
    o.lpstrFilter = "Device profiles (*.ini)\0*.ini\0All files\0*.*\0";
    o.lpstrFile = path;
    o.nMaxFile = sizeof path;
    o.lpstrDefExt = "ini";
    o.lpstrTitle = saving ? "Save the device's settings" : "Load settings into the device";
    o.Flags = OFN_NOCHANGEDIR | OFN_HIDEREADONLY | OFN_PATHMUSTEXIST | (saving ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    if (!(saving ? GetSaveFileNameA(&o) : GetOpenFileNameA(&o))) return;
    char cmd[MAX_PATH + 32];
    /* the dialog has already asked about replacing; load asks before it writes */
    snprintf(cmd, sizeof cmd, saving ? "save \"%s\" -y" : "load \"%s\"", path);
    enqueue(cmd);
}

/* The two sky plot switches; keep remembers them for next time. */
static void sky_choose(int heat, int estimate, int keep)
{
    g_sky_heat = heat;
    g_sky_estimate = estimate;
    SendMessageA(hHeat, BM_SETCHECK, heat ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageA(hEstimate, BM_SETCHECK, estimate ? BST_CHECKED : BST_UNCHECKED, 0);
    EnableWindow(hTrails, !heat);                    /* the heat map takes the trails' place */
    if (keep) {
        menu_state_save("SkyHeat", heat);
        menu_state_save("SkyEstimate", estimate);
    }
    charts_refresh();
}

/* --by-network switches the colouring on for this run only. */
static void sats_load(int by_network)
{
    DWORD v = 0, n = sizeof v;
    if (RegGetValueA(HKEY_CURRENT_USER, THEME_KEY, "SatsByNet", RRF_RT_REG_DWORD, NULL, &v, &n)) v = 0;
    g_by_net = by_network || v;
    SendMessageA(hByNet, BM_SETCHECK, g_by_net ? BST_CHECKED : BST_UNCHECKED, 0);
}

/* --heat and --estimate switch them on for this run only. */
static void sky_load(int heat, int estimate)
{
    DWORD h = 0, e = 0, n = sizeof h;
    if (RegGetValueA(HKEY_CURRENT_USER, THEME_KEY, "SkyHeat", RRF_RT_REG_DWORD, NULL, &h, &n)) h = 0;
    n = sizeof e;
    if (RegGetValueA(HKEY_CURRENT_USER, THEME_KEY, "SkyEstimate", RRF_RT_REG_DWORD, NULL, &e, &n)) e = 0;
    sky_choose(heat || h, estimate || e, 0);
}

static int g_mask_keep = 1;             /* off while the saved or command line text is put in the box */

static void mask_edited(void)
{
    char t[200];
    win_text(hMask, t, sizeof t);
    int ok = mask_parse(t);
    set_text(hMaskNote, ok ? MASK_HINT : "Not understood yet. Examples:  10   or   10, 90-180:35, 300-20:25");
    if (!ok) return;
    if (g_mask_keep) setting_save("Mask", REG_SZ, t, strlen(t) + 1);
    charts_refresh();
}

static void mask_load(const char *from_option)
{
    char t[200] = "";
    DWORD n = sizeof t;
    if (from_option) snprintf(t, sizeof t, "%s", from_option);
    else if (RegGetValueA(HKEY_CURRENT_USER, THEME_KEY, "Mask", RRF_RT_REG_SZ, NULL, t, &n)) t[0] = 0;
    g_mask_keep = 0;
    SetWindowTextA(hMask, t);
    mask_edited();
    g_mask_keep = 1;
}

static int g_ref_keep = 1;              /* off while the saved or command line text is put in the box */

static void ref_edited(void)
{
    char t[100];
    win_text(hRef, t, sizeof t);
    int ok = ref_parse(t);
    set_text(hRefNote, hide_pos() ? POS_HIDDEN_HINT : ok ? REF_HINT : "Not understood yet. Type latitude, longitude, for example  51.47790, -0.00147");
    if (!ok) return;
    if (g_ref_keep) setting_save("Reference", REG_SZ, t, strlen(t) + 1);
    charts_refresh();
}

static void ref_load(const char *from_option)
{
    char t[100] = "";
    DWORD n = sizeof t;
    if (from_option) snprintf(t, sizeof t, "%s", from_option);
    else if (RegGetValueA(HKEY_CURRENT_USER, THEME_KEY, "Reference", RRF_RT_REG_SZ, NULL, t, &n)) t[0] = 0;
    g_ref_keep = 0;
    SetWindowTextA(hRef, t);
    ref_edited();
    g_ref_keep = 1;
}

/* Sets both axes, shows them in the drop-downs and, if asked, remembers them. */
static void xy_choose(int x, int y, int keep)
{
    if (x < 0 || x >= XY_COUNT || y < 0 || y >= XY_COUNT) return;
    g_xy_x = x;
    g_xy_y = y;
    SendMessageA(hXSel, CB_SETCURSEL, x, 0);
    SendMessageA(hYSel, CB_SETCURSEL, y, 0);
    if (keep) {
        menu_state_save("XAxis", x);
        menu_state_save("YAxis", y);
    }
    charts_refresh();
}

/* The remembered axes, unless the command line names others (by key, e.g. "east"). */
static void xy_load(const char *xname, const char *yname)
{
    int axis[2] = { g_xy_x, g_xy_y };
    const char *saved[2] = { "XAxis", "YAxis" }, *given[2] = { xname, yname };
    for (int a = 0; a < 2; a++) {
        DWORD v, n = sizeof v;
        if (!RegGetValueA(HKEY_CURRENT_USER, THEME_KEY, saved[a], RRF_RT_REG_DWORD, NULL, &v, &n) && v < XY_COUNT)
            axis[a] = (int)v;
        for (int i = 0; given[a] && i < XY_COUNT; i++)
            if (!_stricmp(given[a], xy_values[i].key)) axis[a] = i;
    }
    xy_choose(axis[0], axis[1], 0);
}

static void style_choose(int heat, int keep)
{
    g_pos_heat = heat;
    SendMessageA(hStyle, CB_SETCURSEL, heat ? 0 : 1, 0);
    EnableWindow(hPick, heat);
    if (keep) menu_state_save("PositionHeat", heat);
    charts_refresh();
}

/* The remembered style, unless the command line says "heat" or "dots". */
static void style_load(const char *given)
{
    DWORD v = 1, n = sizeof v;
    if (RegGetValueA(HKEY_CURRENT_USER, THEME_KEY, "PositionHeat", RRF_RT_REG_DWORD, NULL, &v, &n)) v = 1;
    if (given) v = _stricmp(given, "dots") != 0;
    style_choose(v != 0, 0);
}

/* Keeps the satellite drop-down listing those in use, plus the chosen one. */
static void pick_refresh(void)
{
    static DWORD last_key;
    const gpsstate_t *g = &g_ui.g;
    if (SendMessageA(hPick, CB_GETDROPPEDSTATE, 0, 0)) return;
    DWORD key = 1;
    for (int i = 0; i < g->nsky; i++)
        if (g->sky[i].used) key = key * 131 + (g->sky[i].sys << 16 | g->sky[i].id);
    if (key == last_key) return;
    last_key = key;
    SendMessageA(hPick, CB_RESETCONTENT, 0, 0);
    SendMessageA(hPick, CB_ADDSTRING, 0, (LPARAM)"Weakest signal");
    int sel = 0;
    for (int i = 0; i < g->nsky; i++) {
        int chosen = g->sky[i].sys == g_pick_sys && g->sky[i].id == g_pick_id;
        if (!g->sky[i].used && !chosen) continue;
        char t[24];
        snprintf(t, sizeof t, "Satellite %c%d", g->sky[i].sys, g->sky[i].id);
        int at = (int)SendMessageA(hPick, CB_ADDSTRING, 0, (LPARAM)t);
        SendMessageA(hPick, CB_SETITEMDATA, at, (LPARAM)(g->sky[i].sys << 16 | g->sky[i].id));
        if (chosen) sel = at;
    }
    if (!sel) g_pick_sys = 0;                    /* the chosen one has left the sky */
    SendMessageA(hPick, CB_SETCURSEL, sel, 0);
}

#define NMEA_TIMER 7
#define COPY_TIMER 8                  /* puts the Copy button's name back */

static nmea_server_t g_nmea;
static nmea_opts_t   g_nopts;                /* sentences, talker and position, from the page */

static int nmea_lan(void) { return SendMessageA(hNmeaLan, BM_GETCHECK, 0, 0) == BST_CHECKED; }

/* The connected programs, refreshed only when the list changes so a selection survives. */
static void nmea_clients(void)
{
    static char shown[NMEA_CLIENTS * 64] = "-";
    char now[sizeof shown] = "";
    for (int i = 0; g_nmea.up && i < NMEA_CLIENTS; i++)
        if (g_nmea.client[i] != INVALID_SOCKET) {
            size_t at = strlen(now);
            nmea_client_text(&g_nmea, i, now + at, sizeof now - at - 1);
            strcat(now, "\n");
        }
    if (!strcmp(now, shown)) return;
    strcpy(shown, now);
    SendMessageA(hClients, LB_RESETCONTENT, 0, 0);
    for (int i = 0; g_nmea.up && i < NMEA_CLIENTS; i++)
        if (g_nmea.client[i] != INVALID_SOCKET) {
            char t[64];
            nmea_client_text(&g_nmea, i, t, sizeof t);
            int row = (int)SendMessageA(hClients, LB_ADDSTRING, 0, (LPARAM)t);
            SendMessageA(hClients, LB_SETITEMDATA, row, i);     /* which slot it is */
        }
    EnableWindow(hKick, FALSE);
}

/* Disconnects the chosen program. It may connect again; untick Allow other computers to keep others out. */
static void nmea_kick(void)
{
    int row = (int)SendMessageA(hClients, LB_GETCURSEL, 0, 0);
    if (row < 0) return;
    int i = (int)SendMessageA(hClients, LB_GETITEMDATA, row, 0);
    if (i >= 0 && i < NMEA_CLIENTS && g_nmea.client[i] != INVALID_SOCKET) nmea_drop(&g_nmea, i);
    nmea_clients();
}

/* Reads the sentence boxes and the two lists into g_nopts; keep remembers them. */
static void nmea_options(int keep)
{
    unsigned mask = 0;
    for (int k = 0; k < NS_COUNT; k++)
        if (SendMessageA(hSent[k], BM_GETCHECK, 0, 0) == BST_CHECKED) mask |= 1u << k;
    g_nopts.sentences = mask;
    g_nopts.talker = (int)SendMessageA(hTalk, CB_GETCURSEL, 0, 0);
    g_nopts.position = (int)SendMessageA(hPos, CB_GETCURSEL, 0, 0);
    if (g_nopts.talker < 0) g_nopts.talker = TALK_AUTO;
    if (g_nopts.position < 0) g_nopts.position = POS_EXACT;
    EnableWindow(hSent[6], g_nopts.position != POS_NONE);   /* GLL is only a position */
    if (keep) {
        menu_state_save("NmeaSentences", mask);
        menu_state_save("NmeaTalker", g_nopts.talker);
        menu_state_save("NmeaPosition", g_nopts.position);
    }
}

/* Runs a few times a second while the server is on: new programs, then any new second of data. */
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
    char port[16], t[200];
    win_text(hNmeaPort, port, sizeof port);
    snprintf(t, sizeof t, "On: %s port %s, %d program%s connected%s", nmea_lan() ? "every network interface," : "127.0.0.1",
             port, n, n == 1 ? "" : "s",
             !g_ui.connected ? " (no device)" : g_paused ? " (paused by the terminal)"
             : !g_nopts.sentences ? " (no sentences ticked)" : "");
    set_text(hNmeaState, t);
    nmea_clients();
}

/* What another program on this PC connects to, kept in step with the port box. */
static void nmea_address(void)
{
    char text[16], t[32] = "";
    win_text(hNmeaPort, text, sizeof text);
    int port = atoi(text);
    int ok = port >= 1 && port <= 65535;
    char host[64] = "127.0.0.1";
    if (g_nmea.up && nmea_lan()) {                     /* what another computer connects to */
        char ips[200];
        lan_addresses(ips, sizeof ips);
        if (*ips) snprintf(host, sizeof host, "%.*s", (int)strcspn(ips, " "), ips);
    }
    if (ok) snprintf(t, sizeof t, "%s:%d", host, port);
    set_text(hAddr, t);
    EnableWindow(hCopy, ok);
}

static int copy_text(const char *s)
{
    size_t n = strlen(s) + 1;
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, n);
    if (!mem) return 0;
    memcpy(GlobalLock(mem), s, n);
    GlobalUnlock(mem);
    if (OpenClipboard(g_hwnd)) {
        EmptyClipboard();
        HANDLE taken = SetClipboardData(CF_TEXT, mem);
        CloseClipboard();
        if (taken) return 1;          /* the clipboard owns the memory now */
    }
    GlobalFree(mem);
    return 0;
}

static void nmea_copy(void)
{
    char t[32];
    win_text(hAddr, t, sizeof t);
    SetWindowTextA(hCopy, copy_text(t) ? "Copied" : "Copy failed");
    SetTimer(g_hwnd, COPY_TIMER, 1500, NULL);
}

/* A port box must hold a whole number from 1 to 65535; if not, t says so. */
static int port_bad(HWND h, char *t, size_t n)
{
    char s[16], *end;
    win_text(h, s, sizeof s);
    long v = strtol(s, &end, 10);
    if (*s && !*end && v >= 1 && v <= 65535) return 0;
    snprintf(t, n, "'%s' is not a port number (1-65535).", s);
    return 1;
}

/* The NTP Correction box must hold a whole number of ms that ntp --delay also accepts; if not,
   t says so and ms is 0. */
static int delay_bad(char *t, size_t n, int *ms)
{
    char s[32], *end;
    win_text(hNtpDelay, s, sizeof s);
    long v = strtol(s, &end, 10);
    *ms = 0;
    if (*s && !*end && v >= -NTP_DELAY_MAX && v <= NTP_DELAY_MAX) { *ms = (int)v; return 0; }
    snprintf(t, n, "'%s' is not a correction (-%d to %d ms).", s, NTP_DELAY_MAX, NTP_DELAY_MAX);
    return 1;
}

/* Starts or stops the server; keep remembers the choice for next time. */
static void nmea_switch(int on, int keep)
{
    char text[16], t[160] = "Off";
    win_text(hNmeaPort, text, sizeof text);
    int port = atoi(text);
    nmea_close(&g_nmea);
    KillTimer(g_hwnd, NMEA_TIMER);
    int lan = nmea_lan();
    if (on && port_bad(hNmeaPort, t, sizeof t)) on = 0;
    else if (on && nmea_open(&g_nmea, port, lan)) {
        snprintf(t, sizeof t, "Cannot use port %d. Is another program using it?", port);
        on = 0;
    }
    SendMessageA(hNmea, BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0);
    EnableWindow(hNmeaPort, !on);
    EnableWindow(hNmeaLan, !on);
    set_text(hNmeaState, t);
    nmea_address();
    nmea_clients();
    if (on) {
        SetTimer(g_hwnd, NMEA_TIMER, 200, NULL);
        nmea_tick();
    }
    if (keep) {
        menu_state_save("NmeaOn", on);
        menu_state_save("NmeaLan", lan);
        if (port >= 1 && port <= 65535) menu_state_save("NmeaPort", port);
    }
}

/* Off unless switched on before; --nmea PORT starts it for this run only. */
static void nmea_load(const char *given)
{
    DWORD on = 0, port = NMEA_PORT, n = sizeof on;
    if (RegGetValueA(HKEY_CURRENT_USER, THEME_KEY, "NmeaOn", RRF_RT_REG_DWORD, NULL, &on, &n)) on = 0;
    n = sizeof port;
    if (RegGetValueA(HKEY_CURRENT_USER, THEME_KEY, "NmeaPort", RRF_RT_REG_DWORD, NULL, &port, &n)) port = NMEA_PORT;
    DWORD lan = saved_number("NmeaLan", 0), mask = saved_number("NmeaSentences", NS_DEFAULT);
    DWORD talker = saved_number("NmeaTalker", TALK_AUTO), position = saved_number("NmeaPosition", POS_EXACT);
    if (given) { port = (DWORD)atoi(given); on = 1; lan = 0; }          /* this PC only, for this run */
    char t[16];
    snprintf(t, sizeof t, "%lu", port);
    SetWindowTextA(hNmeaPort, given ? given : t);           /* as given: a wrong port shows as typed */
    SendMessageA(hNmeaLan, BM_SETCHECK, lan ? BST_CHECKED : BST_UNCHECKED, 0);
    for (int k = 0; k < NS_COUNT; k++) SendMessageA(hSent[k], BM_SETCHECK, (mask >> k) & 1 ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageA(hTalk, CB_SETCURSEL, talker <= TALK_GN ? talker : TALK_AUTO, 0);
    SendMessageA(hPos, CB_SETCURSEL, position <= POS_NONE ? position : POS_EXACT, 0);
    nmea_options(0);
    nmea_switch(on != 0, 0);
}

#define NTP_TIMER      21
#define NTP_COPY_TIMER 22

static int edit_number(HWND h)
{
    char t[16];
    win_text(h, t, sizeof t);
    return atoi(t);
}

/* Several times a second while on: pass on new GPS time and say how things stand. */
static void ntp_tick(void)
{
    if (!g_ntp.up) return;
    char t[400], ips[200] = "", why[160] = "";
    int ok = ntp_time(&g_ntp, mono_100ns(), NULL, NULL), ms;
    LONG n = g_ntp.requests;
    if (delay_bad(why, sizeof why, &ms))                     /* a wrong Correction is not used */
        snprintf(why + strlen(why), sizeof why - strlen(why), " Still using %ld ms. ", (long)g_ntp.delay_ms);
    snprintf(t, sizeof t, "%sOn: %s. %ld request%s answered.", why,
             ok ? "serving GPS time" : !g_ui.connected ? "no device, answering as unsynchronised"
             : g_paused ? "paused by the terminal, answering as unsynchronised"
             : "waiting for GPS time, answering as unsynchronised", n, n == 1 ? "" : "s");
    if (!why[0] && SendMessageA(hNtpLan, BM_GETCHECK, 0, 0) == BST_CHECKED) {    /* a wrong Correction needs the room; Address still shows one */
        static char known[200];
        static DWORD asked;
        if (!*known || GetTickCount() - asked > 10000) { lan_addresses(known, sizeof known); asked = GetTickCount(); }
        snprintf(ips, sizeof ips, "%s", known);
        size_t at = strlen(t);
        snprintf(t + at, sizeof t - at, " This PC: %s", ips);
    }
    set_text(hNtpState, t);
}

/* What another program or computer is given as the time server. */
static void ntp_address(void)
{
    char t[64] = "127.0.0.1";
    int port = edit_number(hNtpPort), ok = port >= 1 && port <= 65535;
    if (g_ntp.up && SendMessageA(hNtpLan, BM_GETCHECK, 0, 0) == BST_CHECKED) {
        char ips[200];
        lan_addresses(ips, sizeof ips);
        if (*ips) snprintf(t, sizeof t, "%.*s", (int)strcspn(ips, " "), ips);
    }
    if (ok && port != NTP_PORT) snprintf(t + strlen(t), sizeof t - strlen(t), ":%d", port);
    set_text(hNtpAddr, ok ? t : "");
    EnableWindow(hNtpCopy, ok);
}

static void ntp_copy(void)
{
    char t[64];
    win_text(hNtpAddr, t, sizeof t);
    SetWindowTextA(hNtpCopy, copy_text(t) ? "Copied" : "Copy failed");
    SetTimer(g_hwnd, NTP_COPY_TIMER, 1500, NULL);
}

/* Starts or stops the server; keep remembers the choices for next time. */
static void ntp_switch(int on, int keep)
{
    char t[160] = "Off", why[160];
    int port = edit_number(hNtpPort), delay, wrong = delay_bad(why, sizeof why, &delay);
    int lan = SendMessageA(hNtpLan, BM_GETCHECK, 0, 0) == BST_CHECKED;
    ntp_close(&g_ntp);
    KillTimer(g_hwnd, NTP_TIMER);
    if (on && port_bad(hNtpPort, t, sizeof t)) on = 0;
    else if (wrong) {                                       /* said whether or not it was switched on */
        snprintf(t, sizeof t, "%s", why);
        on = 0;
    } else if (on && ntp_open(&g_ntp, port, lan, delay)) {
        ntp_port_error(t, sizeof t, port);
        on = 0;
    }
    SendMessageA(hNtp, BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0);
    EnableWindow(hNtpPort, !on);
    EnableWindow(hNtpLan, !on);
    set_text(hNtpState, t);
    ntp_address();
    if (on) {
        SetTimer(g_hwnd, NTP_TIMER, 100, NULL);
        ntp_tick();
    }
    if (keep) {
        menu_state_save("NtpOn", on);
        menu_state_save("NtpLan", lan);
        if (!wrong) menu_state_save("NtpDelay", delay);
        if (port >= 1 && port <= 65535) menu_state_save("NtpPort", port);
    }
}

/* A new Correction applies at once while the server runs; a wrong one is not used, and the
   status line says why, as for a wrong port. */
static void ntp_delay_changed(void)
{
    char why[160];
    int delay, wrong = delay_bad(why, sizeof why, &delay);
    static int shown;                                       /* the status line shows a wrong Correction */
    if (!wrong) {
        InterlockedExchange(&g_ntp.delay_ms, delay);
        clock_correction(delay);
        if (g_ntp.up) menu_state_save("NtpDelay", delay);
    }
    if (g_ntp.up) ntp_tick();
    else if (wrong) set_text(hNtpState, why);
    else if (shown) set_text(hNtpState, "Off");
    shown = wrong;
}

static DWORD saved_number(const char *name, DWORD fallback);
/* ------------------------------------------------------------------ */
/* Automation: status server, UBX bridge, alert actions, profiles       */
/* ------------------------------------------------------------------ */

#define HTTP_TIMER   23
#define UBX_TIMER    24
#define AUTO_TIMER   25
#define DIAG_TIMER   26
#define AUTO_COPY_TIMER 27

static http_server_t g_http;
static nmea_server_t g_ubxs;
static actions_t     g_act;
static long          g_http_seen = -1;   /* requests shown on the page, -1 = nothing shown yet */
static char          g_alert_log[10][160];   /* the latest alerts, for Copy diagnostics */
static int           g_alert_n;
static int           g_auto_loading = 1;     /* until auto_load has filled the page in, changes save nothing */

static void saved_text(const char *name, char *t, DWORD n)
{
    if (RegGetValueA(HKEY_CURRENT_USER, THEME_KEY, name, RRF_RT_REG_SZ, NULL, t, &n)) t[0] = 0;
}

static void save_text(const char *name, HWND h)
{
    char t[2048];                                     /* a 511-character box, at up to 3 bytes each */
    win_text(h, t, sizeof t);
    setting_save(name, REG_SZ, t, strlen(t) + 1);
}

static int checked(HWND h) { return SendMessageA(h, BM_GETCHECK, 0, 0) == BST_CHECKED; }
static void check(HWND h, int on) { SendMessageA(h, BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0); }

static void status_times(status_t *st);      /* ready to use and the computer's clock, in pages-home.c */

/* What the status server and Copy diagnostics report, from the UI thread's copy of the state. */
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

/* host:port another program uses; lan picks this PC's network address once the server is open to others. */
static void server_address(HWND port_box, HWND out, int up, int lan, const char *scheme, const char *path)
{
    char text[16], t[96] = "", host[64] = "127.0.0.1";
    win_text(port_box, text, sizeof text);
    int port = atoi(text);
    if (up && lan) {
        char ips[200];
        lan_addresses(ips, sizeof ips);
        if (*ips) snprintf(host, sizeof host, "%.*s", (int)strcspn(ips, " "), ips);
    }
    if (port >= 1 && port <= 65535) snprintf(t, sizeof t, "%s%s:%d%s", scheme, host, port, path);
    set_text(out, t);
}

static void http_tick(void)
{
    http_poll(&g_http, gui_answer, NULL);
    if (g_http.requests != g_http_seen) {
        char t[96];
        g_http_seen = g_http.requests;
        snprintf(t, sizeof t, "On, %ld request%s answered", g_http.requests, g_http.requests == 1 ? "" : "s");
        set_text(hHttpState, t);
    }
}

static void http_switch(int on, int keep)
{
    int port = edit_number(hHttpPort), lan = checked(hHttpLan);
    http_close(&g_http);
    KillTimer(g_hwnd, HTTP_TIMER);
    const char *state = "Off";
    char t[96];
    if (on && port_bad(hHttpPort, t, sizeof t)) { state = t; on = 0; }
    else if (on && http_open(&g_http, port, lan)) {
        snprintf(t, sizeof t, "Cannot use port %d. Is another program using it?", port);
        state = t;
        on = 0;
    }
    check(hHttp, on);
    EnableWindow(hHttpPort, !on);
    EnableWindow(hHttpLan, !on);
    set_text(hHttpState, state);
    server_address(hHttpPort, hHttpAddr, on, lan, "http://", "/status");
    g_http_seen = -1;
    if (on) { SetTimer(g_hwnd, HTTP_TIMER, 100, NULL); http_tick(); }
    if (keep) {
        menu_state_save("HttpOn", on);
        menu_state_save("HttpLan", lan);
        if (port >= 1 && port <= 65535) menu_state_save("HttpPort", port);
    }
}

static int g_ubx_shown = -1, g_ubx_paused = -1;   /* what the UBX state line says now */
static ubx_framer_t g_ubx_frames;                  /* whole messages only, for the UBX bridge */

static void ubx_tick(void)
{
    static BYTE buf[sizeof g_raw], whole[sizeof g_raw + sizeof g_ubx_frames.buf];
    EnterCriticalSection(&g_cs);
    int n = g_raw_len;
    memcpy(buf, g_raw, n);
    g_raw_len = 0;
    LeaveCriticalSection(&g_cs);
    int clients = nmea_poll(&g_ubxs);
    n = ubx_frames(&g_ubx_frames, buf, n, whole, sizeof whole);
    if (n) nmea_send(&g_ubxs, (const char *)whole, n);
    if (clients != g_ubx_shown || g_paused != g_ubx_paused) {
        char t[120];
        g_ubx_shown = clients; g_ubx_paused = g_paused;
        snprintf(t, sizeof t, "On, %d program%s connected%s", clients, clients == 1 ? "" : "s",
                 g_paused ? " (paused by the terminal)" : "");
        set_text(hUbxState, t);
    }
}

static void ubx_switch(int on, int keep)
{
    int port = edit_number(hUbxPort), lan = checked(hUbxLan);
    nmea_close(&g_ubxs);
    KillTimer(g_hwnd, UBX_TIMER);
    InterlockedExchange(&g_raw_on, 0);
    const char *state = "Off";
    char t[96];
    if (on && hide_pos()) {
        state = "Off: the position is hidden";
        on = 0;
        if (keep) MessageBoxA(g_hwnd, UBX_HIDDEN, "UBX bridge", MB_OK | MB_ICONINFORMATION);
        keep = 0;                                  /* on again, if it was, when the position is shown */
    }
    else if (on && port_bad(hUbxPort, t, sizeof t)) { state = t; on = 0; }
    else if (on && nmea_open(&g_ubxs, port, lan)) {
        snprintf(t, sizeof t, "Cannot use port %d. Is another program using it?", port);
        state = t;
        on = 0;
    }
    check(hUbx, on);
    EnableWindow(hUbxPort, !on);
    EnableWindow(hUbxLan, !on);
    set_text(hUbxState, state);
    server_address(hUbxPort, hUbxAddr, on, lan, "", "");
    if (on) {
        EnterCriticalSection(&g_cs);
        g_raw_len = 0;
        LeaveCriticalSection(&g_cs);
        g_ubx_frames.n = 0;
        InterlockedExchange(&g_raw_on, 1);
        SetTimer(g_hwnd, UBX_TIMER, 100, NULL);
        g_ubx_shown = g_ubx_paused = -1;           /* write the line afresh */
        ubx_tick();
    }
    if (keep) {
        menu_state_save("UbxOn", on);
        menu_state_save("UbxLan", lan);
        if (port >= 1 && port <= 65535) menu_state_save("UbxPort", port);
    }
}

/* The alert actions, read from the page; keep remembers them. */
static void actions_read(int keep)
{
    g_act.event_log = checked(hEvLog);
    /* Text that does not fit is not cut: half a command must never run, nor half an address be called. */
    int cmd_ok = win_text(hRunCmd, g_act.command, sizeof g_act.command);
    int hook_ok = win_text(hHook, g_act.webhook, sizeof g_act.webhook);
    if (!cmd_ok) g_act.command[0] = 0;
    if (!hook_ok) g_act.webhook[0] = 0;
    static int warned;
    if (!cmd_ok || !hook_ok)
        set_text(hActState, !cmd_ok ? "The command is too long (at most 511 bytes), so it is not run. Shorten it, or put it in a .cmd file."
                                    : "The webhook address is too long (at most 511 bytes), so it is not called.");
    else if (warned)
        set_text(hActState, "");                        /* fixed: the warning goes */
    warned = !cmd_ok || !hook_ok;
    if (keep && !g_auto_loading) {
        menu_state_save("ActEventLog", g_act.event_log);
        save_text("ActCommand", hRunCmd);
        save_text("ActWebhook", hHook);
    }
}

/* From the webhook's thread: the answer goes to the UI thread as a message (wParam 1 for Test). */
static void hook_report(int test, int code, const char *err)
{
    char *t = malloc(200);
    if (!t) return;
    const char *what = test ? "Test webhook" : "Alert webhook";
    if (code >= 200 && code <= 299) snprintf(t, 200, "%s sent (answer %d)", what, code);
    else if (code > 0) snprintf(t, 200, "%s refused (answer %d)", what, code);
    else snprintf(t, 200, "%s failed: %s", what, err);
    if (!PostMessageA(g_hwnd, WM_APP_HOOK, test, (LPARAM)t)) free(t);
}
static void hook_done(int code, const char *err) { hook_report(0, code, err); }
static void hook_test_done(int code, const char *err) { hook_report(1, code, err); }

static void hook_test(void)
{
    actions_read(0);
    if (!g_act.webhook[0]) {                       /* empty, or too long: actions_read has said so */
        if (!GetWindowTextLengthW(hHook)) set_text(hActState, "Type a webhook address first.");
        return;
    }
    char line[160];
    alert_text(line, sizeof line, "TEST", "test message from LBE-Mini GPSDO Control");
    set_text(hActState, "Sending...");
    EnableWindow(hHookTest, FALSE);                /* one test at a time, so answers cannot cross */
    webhook_send_as(g_act.format, g_act.webhook, 0, line, hook_test_done);
}

/* Called for every alert and recovery. act: 0 = the program that has the device does it. */
static void alert_actions(int raised, const char *line, int act)
{
    memmove(g_alert_log[1], g_alert_log[0], sizeof g_alert_log - sizeof g_alert_log[0]);
    snprintf(g_alert_log[0], sizeof g_alert_log[0], "%s", line);
    if (g_alert_n < 10) g_alert_n++;
    if (act) alert_act(&g_act, raised, line, g_act.webhook[0] ? hook_done : NULL);
}

/* ---- Automatic profiles ---- */

static void auto_read(int keep)
{
    if (!keep || g_auto_loading) return;
    menu_state_save("AutoConnOn", checked(hAutoConn));
    menu_state_save("AutoTimeOn", checked(hAutoTimeOn));
    save_text("AutoSerial", hAutoSerial);
    save_text("AutoConnProfile", hAutoCPath);
    save_text("AutoTime", hAutoTime);
    save_text("AutoTimeProfile", hAutoTPath);
}

static void auto_apply(const char *why, HWND path_box)
{
    char path[MAX_PATH], cmd[MAX_PATH + 32], t[MAX_PATH + 96];
    if (!win_text(path_box, path, sizeof path)) {
        snprintf(t, sizeof t, "%s: the profile path is too long", why);
        set_text(hAutoState, t);
        return;
    }
    if (!path[0]) return;
    if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) {
        snprintf(t, sizeof t, "%s: profile not found: %s", why, path);
        set_text(hAutoState, t);
        return;
    }
    snprintf(cmd, sizeof cmd, "load \"%s\" -y", path);
    if (!enqueue(cmd)) {
        snprintf(t, sizeof t, "%s: the profile was not loaded; the terminal says why", why);
        set_text(hAutoState, t);
        return;
    }
    SYSTEMTIME now;
    GetLocalTime(&now);
    const char *name = strrchr(path, '\\') ? strrchr(path, '\\') + 1 : path;
    snprintf(t, sizeof t, "%s: loading %s (%02d:%02d); the terminal shows the result", why, name, now.wHour, now.wMinute);
    set_text(hAutoState, t);
}

/* A device has just connected: its own profile, if one is set for it (or for any device). lost: it had been away. */
static void auto_connected(int lost)
{
    static int was_via;
    static char serial[sizeof g_ui.info.serial];
    if (!g_ui.connected) return;
    int before = was_via && !lost && !strcmp(serial, g_ui.info.serial);     /* through another program until now: the app only takes the device over */
    was_via = g_ui.via;
    snprintf(serial, sizeof serial, "%s", g_ui.info.serial);
    if (!checked(hAutoConn)) return;
    char want[64], have[64];
    win_text(hAutoSerial, want, sizeof want);
    snprintf(have, sizeof have, "%.40s", g_ui.info.serial);
    char *w = want;
    while (*w == ' ' || *w == '\t') w++;
    for (size_t e = strlen(w); e && (w[e - 1] == ' ' || w[e - 1] == '\t'); ) w[--e] = 0;
    if (*w && _stricmp(w, have)) return;
    if (g_ui.via) {                                /* it was not connected now, and its owner may have settings of its own */
        char t[160];
        snprintf(t, sizeof t, "Device connected: no profile loaded, because %s has the device.", holder_name());
        set_text(hAutoState, t);
        return;
    }
    if (before) { set_text(hAutoState, "Device taken over from another program: no profile loaded."); return; }
    auto_apply("Device connected", hAutoCPath);
}

/* Every few seconds: the daily profile, once a day, when its time (this PC's local time) has passed
   while the app was running, including during sleep or a clock change. If the device is not there
   then, it is loaded when it connects, the same day. Changing the time or the profile starts afresh. */
static long long g_auto_last = -1;                 /* local time at the last tick, seconds */
static int g_auto_due_day = -1;                    /* a day whose profile is still to be loaded */
static int g_auto_done_day = -1;                   /* the day it was loaded: once, even if the clock goes back */

static void auto_tick(void)
{
    SYSTEMTIME now;
    GetLocalTime(&now);
    FILETIME ft;
    SystemTimeToFileTime(&now, &ft);
    long long secs = (long long)((((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime) / 10000000ULL);
    int day = now.wYear * 400 + now.wMonth * 32 + now.wDay;
    char t[16];
    int hh, mm, ok = 0;
    win_text(hAutoTime, t, sizeof t);
    ok = sscanf(t, "%d:%d", &hh, &mm) == 2 && hh >= 0 && hh <= 23 && mm >= 0 && mm <= 59;
    static int warned;
    if (!ok && checked(hAutoTimeOn)) {
        if (!warned) set_text(hAutoState, "Daily profile: write the time as HH:MM, for example 06:00.");
        warned = 1;
    } else warned = 0;
    if (ok) {
        long long due = secs - (now.wHour * 3600 + now.wMinute * 60 + now.wSecond) + hh * 3600 + mm * 60;
        if (g_auto_last >= 0 && g_auto_last < due && secs >= due && day != g_auto_done_day && checked(hAutoTimeOn)) g_auto_due_day = day;
    }
    g_auto_last = secs;
    if (g_auto_due_day >= 0 && g_auto_due_day != day) g_auto_due_day = -1;     /* missed yesterday: not now */
    if (g_auto_due_day == day && g_ui.connected && !g_ui.via && checked(hAutoTimeOn)) {
        g_auto_due_day = -1; g_auto_done_day = day;
        auto_apply("Daily profile", hAutoTPath);
    }
}

static void auto_browse(HWND path_box)
{
    char path[MAX_PATH];
    if (!win_text(path_box, path, sizeof path)) path[0] = 0;
    OPENFILENAMEA o = { .lStructSize = sizeof o };
    o.hwndOwner = g_hwnd;
    o.lpstrFilter = "Profiles (*.ini)\0*.ini\0All files\0*.*\0";
    o.lpstrFile = path;
    o.nMaxFile = sizeof path;
    o.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    if (GetOpenFileNameA(&o)) { SetWindowTextA(path_box, path); auto_read(1); }
}

/* Off unless switched on before. --http PORT and --ubx PORT start them for this run only, this PC only. */
static void auto_load(const char *http_given, const char *ubx_given)
{
    char t[2048];                                     /* as save_text stores them */
    g_auto_loading = 1;
    int on = (int)saved_number("HttpOn", 0), lan = (int)saved_number("HttpLan", 0), port = (int)saved_number("HttpPort", HTTP_PORT);
    if (http_given) { port = atoi(http_given); on = 1; lan = 0; }
    snprintf(t, sizeof t, "%d", port);
    SetWindowTextA(hHttpPort, http_given ? http_given : t);   /* as given: a wrong port shows as typed */
    check(hHttpLan, lan);
    http_switch(on, 0);
    on = (int)saved_number("UbxOn", 0); lan = (int)saved_number("UbxLan", 0); port = (int)saved_number("UbxPort", UBX_PORT);
    if (ubx_given) { port = atoi(ubx_given); on = 1; lan = 0; }
    snprintf(t, sizeof t, "%d", port);
    SetWindowTextA(hUbxPort, ubx_given ? ubx_given : t);
    check(hUbxLan, lan);
    ubx_switch(on, 0);
    check(hEvLog, (int)saved_number("ActEventLog", 0));
    saved_text("ActCommand", t, sizeof t); SetWindowTextA(hRunCmd, t);
    saved_text("ActWebhook", t, sizeof t); SetWindowTextA(hHook, t);
    actions_read(0);
    check(hAutoConn, (int)saved_number("AutoConnOn", 0));
    check(hAutoTimeOn, (int)saved_number("AutoTimeOn", 0));
    saved_text("AutoSerial", t, sizeof t); SetWindowTextA(hAutoSerial, t);
    saved_text("AutoConnProfile", t, sizeof t); SetWindowTextA(hAutoCPath, t);
    saved_text("AutoTime", t, sizeof t); SetWindowTextA(hAutoTime, t[0] ? t : "06:00");
    saved_text("AutoTimeProfile", t, sizeof t); SetWindowTextA(hAutoTPath, t);
    g_auto_loading = 0;
    SetTimer(g_hwnd, AUTO_TIMER, 5000, NULL);
}

/* ---- Copy diagnostics (About) ---- */

static void diag_copy(void)
{
    static char t[8192];
    int k = diag_system(t, sizeof t);
    status_t st;
    gui_status(&st, 0);
    k += diag_state(&st, t + k, sizeof t - k);
    k += snprintf(t + k, sizeof t - k, "Servers: NMEA %s, NTP %s, status %s, UBX %s\n", g_nmea.up ? "on" : "off",
                  g_ntp.up ? "on" : "off", g_http.up ? "on" : "off", g_ubxs.up ? "on" : "off");
    k += snprintf(t + k, sizeof t - k, "Alert actions: Event Log %s, command %s, webhook %s\n", g_act.event_log ? "on" : "off",
                  g_act.command[0] ? "set" : "none", g_act.webhook[0] ? "set" : "none");
    k += snprintf(t + k, sizeof t - k, "History: %u samples a second, kept %s\n", g_ring[0].n ? 1u : 0u,
                  g_keep_hist ? "on this PC" : "for this run only");
    k += snprintf(t + k, sizeof t - k, "Recent alerts:%s\n", g_alert_n ? "" : " none");
    for (int i = 0; i < g_alert_n && k < (int)sizeof t; i++) k += snprintf(t + k, sizeof t - k, "  %s\n", g_alert_log[i]);
    SetWindowTextA(hDiag, copy_text(t) ? "Copied" : "Copy failed");
    SetTimer(g_hwnd, DIAG_TIMER, 1500, NULL);
}

static DWORD saved_number(const char *name, DWORD fallback)
{
    DWORD v, n = sizeof v;
    return RegGetValueA(HKEY_CURRENT_USER, THEME_KEY, name, RRF_RT_REG_DWORD, NULL, &v, &n) ? fallback : v;
}

/* Off unless switched on before; --ntp PORT starts it for this run only, for this PC only. */
static void ntp_load(const char *given)
{
    int on = (int)saved_number("NtpOn", 0), lan = (int)saved_number("NtpLan", 0);
    int port = (int)saved_number("NtpPort", NTP_PORT), delay = ntp_saved_delay();   /* a saved 20000 gives 10000 */
    if (!g_ntp_menu) on = 0;
    if (given) { port = atoi(given); on = 1; lan = 0; }
    char t[16];
    snprintf(t, sizeof t, "%d", port);
    SetWindowTextA(hNtpPort, given ? given : t);            /* as given: a wrong port shows as typed */
    snprintf(t, sizeof t, "%d", delay);
    SetWindowTextA(hNtpDelay, t);
    SendMessageA(hNtpLan, BM_SETCHECK, lan ? BST_CHECKED : BST_UNCHECKED, 0);
    ntp_switch(on != 0, 0);
}

/* ------------------------------------------------------------------ */
/* The notification area: closing the window can leave the app running */
/* there, and it can start with Windows.                                */
/* ------------------------------------------------------------------ */

#define RUN_KEY   "Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define RUN_VALUE APP_NAME
#define TRAY_ID   1
enum { TRAY_OPEN = 1, TRAY_EXIT };
static int   g_tray_told;                       /* the "still running" notice was shown this run */
static int   g_pop_hidden[VIEW_COUNT];          /* chart windows hidden with the main one */
static UINT  g_taskbar_created;                 /* Explorer restarted: the icon must be added again */
static HICON g_tray_icon;

static int close_to_tray(void) { return SendMessageA(hTray, BM_GETCHECK, 0, 0) == BST_CHECKED; }

static void tray_text(wchar_t *out, int size)
{
    char t[128], gps[40], pll[40];                    /* name + both lights always fit the 128 of a tooltip */
    if (!g_ui.connected) snprintf(t, sizeof t, APP_NAME "\n%s", no_device());
    else {
        win_text(hGps, gps, sizeof gps);
        win_text(hPll, pll, sizeof pll);
        snprintf(t, sizeof t, APP_NAME "\nGPS: %s\nPLL: %s", gps, pll);
    }
    MultiByteToWideChar(CP_ACP, 0, t, -1, out, size);
}

static void tray_add(void)
{
    NOTIFYICONDATAW n = { .cbSize = sizeof n, .hWnd = g_hwnd, .uID = TRAY_ID,
                          .uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE | NIF_SHOWTIP, .uCallbackMessage = WM_APP_TRAY };
    if (!g_tray_icon && FAILED(LoadIconMetric(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1), LIM_SMALL, &g_tray_icon)))
        g_tray_icon = LoadIcon(NULL, IDI_APPLICATION);
    n.hIcon = g_tray_icon;
    tray_text(n.szTip, ARRAYSIZE(n.szTip));
    Shell_NotifyIconW(NIM_ADD, &n);
    n.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &n);
}

static void tray_remove(void)
{
    NOTIFYICONDATAW n = { .cbSize = sizeof n, .hWnd = g_hwnd, .uID = TRAY_ID };
    Shell_NotifyIconW(NIM_DELETE, &n);
}

/* Keeps the icon's tooltip in step with the status lights, only telling Windows when it changes. */
static void tray_tip(void)
{
    static wchar_t last[128];
    NOTIFYICONDATAW n = { .cbSize = sizeof n, .hWnd = g_hwnd, .uID = TRAY_ID, .uFlags = NIF_TIP | NIF_SHOWTIP };
    if (!g_in_tray) return;
    tray_text(n.szTip, ARRAYSIZE(n.szTip));
    if (!wcscmp(n.szTip, last)) return;
    wcscpy(last, n.szTip);
    Shell_NotifyIconW(NIM_MODIFY, &n);
}

/* A Windows notification from the icon; only while the window is hidden. The app's own
   Alert sound setting decides about sound, so the notification is silent. */
static void tray_notify(DWORD icon, const char *title, const char *text)
{
    NOTIFYICONDATAW n = { .cbSize = sizeof n, .hWnd = g_hwnd, .uID = TRAY_ID, .uFlags = NIF_INFO,
                          .dwInfoFlags = icon | NIIF_NOSOUND };
    static HICON big;
    if (!g_in_tray) return;
    if (icon == NIIF_INFO) {                            /* plain notices show the app's own icon */
        if (!big && FAILED(LoadIconMetric(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1), LIM_LARGE, &big))) big = NULL;
        if (big) { n.dwInfoFlags = NIIF_USER | NIIF_LARGE_ICON | NIIF_NOSOUND; n.hBalloonIcon = big; }
    }
    MultiByteToWideChar(CP_ACP, 0, title, -1, n.szInfoTitle, ARRAYSIZE(n.szInfoTitle));
    char one[256], *o = one;                            /* the terminal's column padding, as single spaces */
    for (const char *c = text; *c && o < one + sizeof one - 1; c++)
        if (*c != ' ' || (o > one && o[-1] != ' ')) *o++ = *c;
    *o = 0;
    MultiByteToWideChar(CP_ACP, 0, one, -1, n.szInfo, ARRAYSIZE(n.szInfo));
    Shell_NotifyIconW(NIM_MODIFY, &n);
}

/* Hides the window and any chart windows, leaving the icon. The device, servers and recording carry on. */
static void tray_hide(int tell)
{
    if (g_in_tray) return;
    g_in_tray = 1;
    tray_add();
    for (int v = 0; v < VIEW_COUNT; v++) {
        g_pop_hidden[v] = g_pop[v] && IsWindowVisible(g_pop[v]);
        if (g_pop_hidden[v]) ShowWindow(g_pop[v], SW_HIDE);
    }
    ShowWindow(g_hwnd, SW_HIDE);
    if (tell && !g_tray_told) {
        g_tray_told = 1;
        tray_notify(NIIF_INFO, APP_NAME " is still running",
                    "It keeps watching the device; servers and recording carry on. Click the icon to open it, "
                    "or right-click it to exit.");
    }
}

static void tray_show(void)
{
    if (g_in_tray) {
        g_in_tray = 0;
        tray_remove();
        for (int v = 0; v < VIEW_COUNT; v++)
            if (g_pop_hidden[v] && g_pop[v]) ShowWindow(g_pop[v], SW_SHOWNA);
    }
    ShowWindow(g_hwnd, IsIconic(g_hwnd) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(g_hwnd);
}

static void tray_menu(int x, int y)
{
    HMENU m = CreatePopupMenu();
    AppendMenuA(m, MF_STRING, TRAY_OPEN, "Open " APP_NAME);
    AppendMenuA(m, MF_SEPARATOR, 0, NULL);
    AppendMenuA(m, MF_STRING, TRAY_EXIT, "Exit");
    SetMenuDefaultItem(m, TRAY_OPEN, FALSE);
    SetForegroundWindow(g_hwnd);                        /* so the menu closes when clicked away from */
    int c = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, x, y, 0, g_hwnd, NULL);
    PostMessageA(g_hwnd, WM_NULL, 0, 0);
    DestroyMenu(m);
    if (c == TRAY_OPEN) tray_show();
    else if (c == TRAY_EXIT) PostMessageA(g_hwnd, WM_CLOSE, 0, 0);
}

/* Start with Windows is a value under the Run key, so Windows' own Startup apps list shows it too. */
static int startup_on(void)
{
    return !RegGetValueA(HKEY_CURRENT_USER, RUN_KEY, RUN_VALUE, RRF_RT_REG_SZ, NULL, NULL, NULL);
}

static void startup_set(int on)
{
    if (!on) { RegDeleteKeyValueA(HKEY_CURRENT_USER, RUN_KEY, RUN_VALUE); return; }
    char exe[MAX_PATH], cmd[MAX_PATH + 16];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    snprintf(cmd, sizeof cmd, "\"%s\" --tray", exe);
    RegSetKeyValueA(HKEY_CURRENT_USER, RUN_KEY, RUN_VALUE, REG_SZ, cmd, (DWORD)strlen(cmd) + 1);
}

/* Up to 0.0.32 Start with Windows was stored as "GPSDO Config" with the old program's path, which the
   rename removed. Replace it with this program, under the new name. */
static void startup_migrate(void)
{
    if (RegGetValueA(HKEY_CURRENT_USER, RUN_KEY, "GPSDO Config", RRF_RT_REG_SZ, NULL, NULL, NULL)) return;
    RegDeleteKeyValueA(HKEY_CURRENT_USER, RUN_KEY, "GPSDO Config");
    startup_set(1);
}

static void tray_load(void)
{
    startup_migrate();
    SendMessageA(hTray, BM_SETCHECK, saved_number("CloseToTray", 1) ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageA(hSound, BM_SETCHECK, saved_number("AlertSound", 0) ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageA(hStartup, BM_SETCHECK, startup_on() ? BST_CHECKED : BST_UNCHECKED, 0);
}

#include "pages-dialog.c"
#include "pages-output.c"
#include "pages-tests.c"
#include "pages-home.c"
#include "pages-alerts.c"

static void on_command(int id, int code)
{
    char f[64], t[256];
    if (alerts_command(id, code)) return;
    if (id >= ID_NAV && id < ID_NAV + PG_COUNT) { show_page(id - ID_NAV); return; }
    if (id >= ID_PRESET && id < ID_PRESET + PRESET_COUNT) {
        SetWindowTextA(hFreq, presets[id - ID_PRESET].label);
        on_command(ID_CALC, 0);
        return;
    }
    switch (id) {
    case ID_TRAY: menu_state_save("CloseToTray", close_to_tray()); break;
    case ID_SOUND: menu_state_save("AlertSound", SendMessageA(hSound, BM_GETCHECK, 0, 0) == BST_CHECKED); break;
    case ID_STARTUP:
        startup_set(SendMessageA(hStartup, BM_GETCHECK, 0, 0) == BST_CHECKED);
        SendMessageA(hStartup, BM_SETCHECK, startup_on() ? BST_CHECKED : BST_UNCHECKED, 0);  /* what took */
        break;
    case ID_REFRESH: refresh_devices(); break;
    case ID_DEVICE:
        if (code == CBN_SELCHANGE) {
            int i = (int)SendMessageA(hDevice, CB_GETCURSEL, 0, 0);
            if (i >= 0 && i < g_ndev) {
                EnterCriticalSection(&g_cs);
                snprintf(g_serial, sizeof g_serial, "%s", g_devs[i].serial);
                LeaveCriticalSection(&g_cs);
                alert_reset();
                tests_other_device();
                InterlockedExchange(&g_reconnect, 1);
            }
        }
        break;
    case ID_OUTPUT:
        output_ask();
        break;
    case ID_BLINK:
        if (!enqueue(checked(hBlink) ? "blink on" : "blink off")) check(hBlink, !checked(hBlink));
        break;
    case ID_DRIVE:
        if (code == CBN_SELCHANGE || code == CBN_CLOSEUP) PostMessageA(g_hwnd, WM_APP_DRIVE, 0, 0);
        break;
    case ID_CALC:
        freq_text(f, sizeof f);
        if (!*f) { SetFocus(hFreq); break; }
        snprintf(t, sizeof t, "plan %s", f);
        enqueue(t);
        break;
    case ID_WRITE: write_ask(); break;
    case ID_FACTORY:
        if (read_only_now()) break;
        if (!ask_first("Restore the factory settings?\n\nOutput on, 32 mA drive, 10 MHz.", "Factory defaults")) break;
        {   /* the factory plan itself (VCO 6.1 GHz), loaded as a profile: a search for 10 MHz finds another plan */
            char path[MAX_PATH + 40], job[MAX_PATH + 60];
            DWORD n = GetTempPathA(MAX_PATH, path);
            FILE *pf = NULL;
            if (n && n < MAX_PATH) {
                snprintf(path + n, sizeof path - n, "lbe-mini-gpsdo-control-factory.ini");
                pf = fopen(path, "wb");
            }
            if (!pf) { MessageBoxA(g_hwnd, "Cannot write a file in the temporary folder.", "Factory defaults", MB_OK | MB_ICONWARNING); break; }
            fputs("# The factory settings of the LBE-Mini GPSDO, written by " APP_NAME "\n"
                  "output=on\ndrive=32\nfrequency=10000000\n"
                  "gps_hz=97600\nn31=1\nn2_hs=10\nn2_ls=6250\nn1_hs=5\nnc1_ls=122\nnc2_ls=122\nbw=9\n", pf);
            fclose(pf);
            snprintf(job, sizeof job, "load \"%s\" -y", path);
            change(job);
        }
        break;
    case ID_BURGER:
        g_collapsed = !g_collapsed;
        menu_state_save("Collapsed", g_collapsed);
        SendMessageA(hTip, TTM_ACTIVATE, g_collapsed, 0);
        relayout();
        break;
    case ID_OPENHELP: open_help(); break;
    case ID_WEBSITE: ShellExecuteA(g_hwnd, "open", MINIGPS_DOCS_URL, NULL, NULL, SW_SHOWNORMAL); break;
    case ID_LICENSE: about_open(LINK_LICENSE); break;
    case ID_CMDLIST:
        show_page(PG_TERM);
        enqueue("--help");
        break;
    case ID_ENLARGE: pop_open(g_view); break;
    case ID_MASK:
        if (code == EN_CHANGE) mask_edited();
        break;
    case ID_TRAILS:
        g_show_trails = SendMessageA(hTrails, BM_GETCHECK, 0, 0) == BST_CHECKED;
        charts_refresh();
        break;
    case ID_POS_STYLE:
        if (code == CBN_SELCHANGE) style_choose(SendMessageA(hStyle, CB_GETCURSEL, 0, 0) == 0, 1);
        break;
    case ID_POS_SAT:
        if (code == CBN_SELCHANGE) {
            int i = (int)SendMessageA(hPick, CB_GETCURSEL, 0, 0);
            LRESULT v = i > 0 ? SendMessageA(hPick, CB_GETITEMDATA, i, 0) : 0;
            g_pick_sys = (char)(v >> 16);
            g_pick_id = (int)(v & 0xFFFF);
            charts_refresh();
        }
        break;
    case ID_NMEA_PORT:
        if (code == EN_CHANGE) nmea_address();
        break;
    case ID_NTP:
        ntp_switch(SendMessageA(hNtp, BM_GETCHECK, 0, 0) == BST_CHECKED, 1);
        break;
    case ID_NTP_PORT:
        if (code == EN_CHANGE) ntp_address();
        break;
    case ID_NTP_DELAY:
        if (code == EN_CHANGE) ntp_delay_changed();
        break;
    case ID_NTP_COPY:
        ntp_copy();
        break;
    case ID_NMEA_SENT:
        nmea_options(1);
        break;
    case ID_NMEA_TALK:
    case ID_NMEA_POS:
        if (code == CBN_SELCHANGE) nmea_options(1);
        break;
    case ID_NMEA_LIST:
        if (code == LBN_SELCHANGE) EnableWindow(hKick, SendMessageA(hClients, LB_GETCURSEL, 0, 0) >= 0);
        break;
    case ID_NMEA_KICK:
        nmea_kick();
        break;
    case ID_NMEA_COPY:
        nmea_copy();
        break;
    case ID_NMEA:
        nmea_switch(SendMessageA(hNmea, BM_GETCHECK, 0, 0) == BST_CHECKED, 1);
        break;
    case ID_XY_X:
    case ID_XY_Y:
        if (code == CBN_SELCHANGE)
            xy_choose((int)SendMessageA(hXSel, CB_GETCURSEL, 0, 0), (int)SendMessageA(hYSel, CB_GETCURSEL, 0, 0), 1);
        break;
    case ID_XY_SWAP: xy_choose(g_xy_y, g_xy_x, 1); break;
    case ID_REF:
        if (code == EN_CHANGE) ref_edited();
        break;
    case ID_CLEARPOS:
        pos_clear();
        charts_refresh();
        break;
    case ID_HEAT:
    case ID_ESTIMATE:
        sky_choose(SendMessageA(hHeat, BM_GETCHECK, 0, 0) == BST_CHECKED,
                   SendMessageA(hEstimate, BM_GETCHECK, 0, 0) == BST_CHECKED, 1);
        break;
    case ID_CLEARTRAILS:
        sky_clear(g_hist_dir, sky_may());
        event_later("clear", "trails and signal map of the sky plot cleared");
        charts_refresh();
        break;
    case ID_THEME: theme_menu(); break;
    case ID_TH_SYSTEM:
    case ID_TH_LIGHT:
    case ID_TH_DARK:
    case ID_TH_BLUE:
    case ID_TH_BLACK:
        g_theme = id - ID_TH_SYSTEM;
        theme_save();
        theme_apply();
        break;
    case ID_BYNET:
        g_by_net = SendMessageA(hByNet, BM_GETCHECK, 0, 0) == BST_CHECKED;
        setting_number("SatsByNet", g_by_net);
        charts_refresh();
        break;
    case ID_RANGE:
        if (code == CBN_SELCHANGE) range_choose((int)SendMessageA(hRange, CB_GETCURSEL, 0, 0), 1);
        break;
    case ID_EXPCSV: export_ask(0); break;
    case ID_EXPPDF: export_ask(1); break;
    case ID_KEEPHIST:
        g_keep_hist = SendMessageA(hKeepHist, BM_GETCHECK, 0, 0) == BST_CHECKED;
        menu_state_save("KeepHistory", g_keep_hist);
        if (g_keep_hist) hist_save();
        break;
    case ID_HTTP:
        http_switch(checked(hHttp), 1);
        break;
    case ID_HTTP_PORT:
        if (code == EN_CHANGE) server_address(hHttpPort, hHttpAddr, g_http.up, checked(hHttpLan), "http://", "/status");
        break;
    case ID_UBX:
        ubx_switch(checked(hUbx), 1);
        break;
    case ID_UBX_PORT:
        if (code == EN_CHANGE) server_address(hUbxPort, hUbxAddr, g_ubxs.up, checked(hUbxLan), "", "");
        break;
    case ID_HTTP_COPY:
    case ID_UBX_COPY: {
        char t[96];
        HWND b = id == ID_HTTP_COPY ? hHttpCopy : hUbxCopy;
        win_text(id == ID_HTTP_COPY ? hHttpAddr : hUbxAddr, t, sizeof t);
        SetWindowTextA(b, copy_text(t) ? "Copied" : "Copy failed");
        SetTimer(g_hwnd, AUTO_COPY_TIMER, 1500, NULL);
        break;
    }
    case ID_EVLOG:
        actions_read(1);
        break;
    case ID_RUNCMD:
    case ID_HOOK:
        if (code == EN_KILLFOCUS) actions_read(1);  /* not while typing: an alert must not run half a command */
        break;
    case ID_HOOK_TEST:
        hook_test();
        break;
    case ID_AUTO_CONN:
    case ID_AUTO_TIME_ON:
        auto_read(1);
        if (id == ID_AUTO_CONN && checked(hAutoConn)) auto_connected(0);
        break;
    case ID_AUTO_SERIAL:
    case ID_AUTO_CPATH:
    case ID_AUTO_TIME:
    case ID_AUTO_TPATH:
        if (code == EN_CHANGE) {
            auto_read(1);
            if (id == ID_AUTO_TIME || id == ID_AUTO_TPATH) g_auto_due_day = g_auto_done_day = -1;
        }
        break;
    case ID_AUTO_CBROWSE:
        auto_browse(hAutoCPath);
        break;
    case ID_AUTO_TBROWSE:
        auto_browse(hAutoTPath);
        break;
    case ID_DIAG:
        diag_copy();
        break;
    case ID_NTPMENU:
        g_ntp_menu = SendMessageA(hNtpMenu, BM_GETCHECK, 0, 0) == BST_CHECKED;
        menu_state_save("NtpMenu", g_ntp_menu);
        if (!g_ntp_menu && g_ntp.up) ntp_switch(0, 1);       /* hiding the page also stops the server */
        relayout();
        break;
    case ID_CLEARHIST:
        if (MessageBoxA(g_hwnd, "Delete the saved history and clear the graphs?\n\nThis cannot be undone.", "Clear history",
                        MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES) {
            hist_clear_all();
            event_later("clear", "saved history cleared");
            charts_refresh();
        }
        break;
    case ID_ANTENNA: ant_switch(); break;
    case ID_SAVE: profile_ask(1); break;
    case ID_LOAD: if (!read_only_now()) profile_ask(0); break;
    case ID_RECORD:
        if (g_log) record_stop();
        else record_ask();
        break;
    case ID_RUN: submit_input(); SetFocus(hInput); break;
    case ID_TERMCMDS: enqueue("--help"); SetFocus(hInput); break;   /* the list prints in this pane, on any page */
    case ID_STOP: InterlockedExchange(&g_stop, 1); break;
    }
}

static void create_controls(void)
{
    hDevLbl  = mk(0, "STATIC", "Device", 0, 0, NULL);
    hDevice  = mk(0, "COMBOBOX", "", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, ID_DEVICE, NULL);
    hRefresh = mk(0, "BUTTON", "Refresh", BS_PUSHBUTTON | WS_TABSTOP, ID_REFRESH, NULL);
    hConn    = mk(0, "STATIC", "", SS_LEFTNOWORDWRAP, 0, NULL);
    hTheme   = mk(0, "BUTTON", "    Theme", BS_PUSHBUTTON | WS_TABSTOP, ID_THEME, NULL);

    hOutput   = mk(0, "BUTTON", "Output enabled", BS_AUTOCHECKBOX | WS_TABSTOP, ID_OUTPUT, NULL);
    hDriveLbl = mk(0, "STATIC", "Drive", 0, 0, NULL);
    hDrive    = mk(0, "COMBOBOX", "", CBS_DROPDOWNLIST | WS_TABSTOP, ID_DRIVE, NULL);
    for (int i = 0; i < 4; i++) {
        char t[16];
        snprintf(t, sizeof t, "%d mA %+.1f dBm", drive_ma[i], drive_dbm[i]);
        SendMessageA(hDrive, CB_ADDSTRING, 0, (LPARAM)t);
    }
    hBlink = mk(0, "BUTTON", "Blink LED", BS_AUTOCHECKBOX | WS_TABSTOP, ID_BLINK, NULL);

    hFreqLbl = mk(0, "STATIC", "Frequency", 0, 0, NULL);
    hFreq    = mk(WS_EX_CLIENTEDGE, "EDIT", "10M", ES_AUTOHSCROLL | WS_TABSTOP, ID_FREQ, NULL);
    hCalc    = mk(0, "BUTTON", "Calculate", BS_PUSHBUTTON | WS_TABSTOP, ID_CALC, NULL);
    hWrite   = mk(0, "BUTTON", "Write to device", BS_PUSHBUTTON | WS_TABSTOP, ID_WRITE, NULL);
    hCurPlan = mk(0, "STATIC", "", 0, 0, hFontMono);
    hPreview = mk(0, "STATIC", "Preview\r\n  Enter a frequency such as 10M, 28.8M\r\n  or 1000 and press Calculate.", 0, 0, hFontMono);
    hPresetLbl = mk(0, "STATIC", "Preset", 0, 0, NULL);
    for (int i = 0; i < PRESET_COUNT; i++)      /* a preset only fills the box and previews; it never writes */
        hPreset[i] = mk(0, "BUTTON", presets[i].label, BS_PUSHBUTTON | WS_TABSTOP, ID_PRESET + i, hFontSmall);
    hFactory = mk(0, "BUTTON", "Factory defaults", BS_PUSHBUTTON | WS_TABSTOP, ID_FACTORY, NULL);
    hSave    = mk(0, "BUTTON", "Save profile...", BS_PUSHBUTTON | WS_TABSTOP, ID_SAVE, NULL);
    hLoad    = mk(0, "BUTTON", "Load profile...", BS_PUSHBUTTON | WS_TABSTOP, ID_LOAD, NULL);

    hGpsLbl  = mk(0, "STATIC", "GPS", 0, 0, hFontBold);
    hGps     = mk(0, "STATIC", "-", SS_CENTER | SS_CENTERIMAGE, 0, hFontBold);
    hPllLbl  = mk(0, "STATIC", "PLL", 0, 0, hFontBold);
    hPll     = mk(0, "STATIC", "-", SS_CENTER | SS_CENTERIMAGE, 0, hFontBold);
    hLoss    = mk(0, "STATIC", "", 0, 0, NULL);
    hInfoLbl = mk(0, "STATIC", "Fix\r\nUTC time\r\nPosition\r\nReceiver clock\r\nSatellites", 0, 0, NULL);
    hInfo    = mk(0, "STATIC", "", 0, 0, NULL);
    hSats    = mk(WS_EX_CONTROLPARENT, "MiniGpsSats", "", WS_CLIPCHILDREN, 0, NULL);
    hEnlarge = mk(0, "BUTTON", "Enlarge", BS_PUSHBUTTON | WS_TABSTOP, ID_ENLARGE, NULL);
    SetParent(hEnlarge, hSats);
    hMaskLbl     = mk(0, "STATIC", "Mask", 0, 0, NULL);
    hMask        = mk(WS_EX_CLIENTEDGE, "EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, ID_MASK, NULL);
    hTrails      = mk(0, "BUTTON", "Show trails", BS_AUTOCHECKBOX | WS_TABSTOP, ID_TRAILS, NULL);
    hHeat        = mk(0, "BUTTON", "Heat map", BS_AUTOCHECKBOX | WS_TABSTOP, ID_HEAT, NULL);
    hEstimate    = mk(0, "BUTTON", "Sky estimate", BS_AUTOCHECKBOX | WS_TABSTOP, ID_ESTIMATE, NULL);
    hClearTrails = mk(0, "BUTTON", "Clear trails", BS_PUSHBUTTON | WS_TABSTOP, ID_CLEARTRAILS, NULL);
    hMaskNote    = mk(0, "STATIC", MASK_HINT, 0, 0, hFontSmall);
    SendMessageA(hTrails, BM_SETCHECK, BST_CHECKED, 0);
    hRefLbl   = mk(0, "STATIC", "Reference", 0, 0, NULL);
    hRef      = mk(WS_EX_CLIENTEDGE, "EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, ID_REF, NULL);
    hClearPos = mk(0, "BUTTON", "Clear points", BS_PUSHBUTTON | WS_TABSTOP, ID_CLEARPOS, NULL);
    hRefNote  = mk(0, "STATIC", REF_HINT, 0, 0, hFontSmall);
    hStyleLbl = mk(0, "STATIC", "Show the fixes as", 0, 0, NULL);        /* these four without size: the names of the boxes behind them for a screen reader */
    hStyle = mk(0, "COMBOBOX", "", CBS_DROPDOWNLIST | WS_TABSTOP, ID_POS_STYLE, NULL);
    SendMessageA(hStyle, CB_ADDSTRING, 0, (LPARAM)"Heat map");
    SendMessageA(hStyle, CB_ADDSTRING, 0, (LPARAM)"Dots");
    hPickLbl = mk(0, "STATIC", "Satellite for the error direction", 0, 0, NULL);
    hPick = mk(0, "COMBOBOX", "", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, ID_POS_SAT, NULL);
    SendMessageA(hPick, CB_ADDSTRING, 0, (LPARAM)"Weakest signal");
    SendMessageA(hPick, CB_SETCURSEL, 0, 0);
    hNmea        = mk(0, "BUTTON", "NMEA server", BS_AUTOCHECKBOX | WS_TABSTOP, ID_NMEA, NULL);
    hNmeaPortLbl = mk(0, "STATIC", "Port", 0, 0, NULL);
    hNmeaPort    = mk(WS_EX_CLIENTEDGE, "EDIT", "10110", ES_NUMBER | WS_TABSTOP, ID_NMEA_PORT, NULL);
    hAddrLbl     = mk(0, "STATIC", "Address", 0, 0, NULL);
    hAddr        = mk(WS_EX_CLIENTEDGE, "EDIT", "", ES_READONLY | ES_AUTOHSCROLL | WS_TABSTOP, 0, NULL);
    hCopy        = mk(0, "BUTTON", "Copy", BS_PUSHBUTTON | WS_TABSTOP, ID_NMEA_COPY, NULL);
    hNmeaState   = mk(0, "STATIC", "Off", 0, 0, NULL);
    hNmeaLan     = mk(0, "BUTTON", "Allow other computers", BS_AUTOCHECKBOX | WS_TABSTOP, ID_NMEA_LAN, NULL);
    hSentLbl     = mk(0, "STATIC", "Sentences", 0, 0, NULL);
    for (int k = 0; k < NS_COUNT; k++)
        hSent[k] = mk(0, "BUTTON", nmea_names[k], BS_AUTOCHECKBOX | WS_TABSTOP, ID_NMEA_SENT, NULL);
    hTalkLbl     = mk(0, "STATIC", "Talker ID", 0, 0, NULL);
    hTalk        = mk(0, "COMBOBOX", "", CBS_DROPDOWNLIST | WS_TABSTOP, ID_NMEA_TALK, NULL);
    SendMessageA(hTalk, CB_ADDSTRING, 0, (LPARAM)"Automatic (GP or GN)");
    SendMessageA(hTalk, CB_ADDSTRING, 0, (LPARAM)"Always GP");
    SendMessageA(hTalk, CB_ADDSTRING, 0, (LPARAM)"Always GN");
    hPosLbl      = mk(0, "STATIC", "Position", 0, 0, NULL);
    hPos         = mk(0, "COMBOBOX", "", CBS_DROPDOWNLIST | WS_TABSTOP, ID_NMEA_POS, NULL);
    SendMessageA(hPos, CB_ADDSTRING, 0, (LPARAM)"Exact");
    SendMessageA(hPos, CB_ADDSTRING, 0, (LPARAM)"Rounded to about 1 km");
    SendMessageA(hPos, CB_ADDSTRING, 0, (LPARAM)"Left out (time only)");
    hClientsLbl  = mk(0, "STATIC", "Connected", 0, 0, NULL);
    hClients     = mk(WS_EX_CLIENTEDGE, "LISTBOX", "", LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | WS_VSCROLL | WS_TABSTOP,
                      ID_NMEA_LIST, NULL);
    hKick        = mk(0, "BUTTON", "Disconnect", BS_PUSHBUTTON | WS_TABSTOP, ID_NMEA_KICK, NULL);
    EnableWindow(hKick, FALSE);
    hNmeaNote    = mk(0, "STATIC", "Sends time, position and satellites as NMEA 0183 over TCP. In the other program "
                      "choose a TCP connection to the address above. Changes to the sentences, talker ID and position "
                      "apply at once. Allow other computers lets anyone on your network connect, with no password, "
                      "and they receive what the Position setting gives away; switch the server off to change it. "
                      "Untick GSV if a program is slow or confused by many satellites; choose Always GP for "
                      "older programs that ignore GN sentences.", 0, 0, hFontSmall);
    hNtp         = mk(0, "BUTTON", "NTP server", BS_AUTOCHECKBOX | WS_TABSTOP, ID_NTP, NULL);
    hNtpLan      = mk(0, "BUTTON", "Allow other computers", BS_AUTOCHECKBOX | WS_TABSTOP, ID_NTP_LAN, NULL);
    hNtpPortLbl  = mk(0, "STATIC", "Port", 0, 0, NULL);
    hNtpPort     = mk(WS_EX_CLIENTEDGE, "EDIT", "123", ES_NUMBER | WS_TABSTOP, ID_NTP_PORT, NULL);
    hNtpDelayLbl = mk(0, "STATIC", "Correction", 0, 0, NULL);
    hNtpDelay    = mk(WS_EX_CLIENTEDGE, "EDIT", "0", ES_AUTOHSCROLL | WS_TABSTOP, ID_NTP_DELAY, NULL);
    hNtpMs       = mk(0, "STATIC", "ms added to the time", 0, 0, NULL);
    hNtpAddrLbl  = mk(0, "STATIC", "Address", 0, 0, NULL);
    hNtpAddr     = mk(WS_EX_CLIENTEDGE, "EDIT", "", ES_READONLY | ES_AUTOHSCROLL | WS_TABSTOP, 0, NULL);
    hNtpCopy     = mk(0, "BUTTON", "Copy", BS_PUSHBUTTON | WS_TABSTOP, ID_NTP_COPY, NULL);
    hNtpState    = mk(0, "STATIC", "Off", 0, 0, NULL);
    hNtpWarn     = mk(0, "STATIC", "Experimental: this does not replace a real NTP server.", 0, 0, hFontBold);
    hNtpNote     = mk(0, "STATIC",
                      "Use it to set a PC's clock roughly, on a network you trust. For anything that depends on the "
                      "time, use a proper NTP server or a GPS receiver with a pulse output.\r\n\r\n"
                      "- No pulse signal over USB: the time arrives tens of milliseconds late, and the delay changes "
                      "with the PC, its load and the USB port. The correction is one fixed guess.\r\n"
                      "- It still answers as stratum 1, so clients may trust it more than better servers. Do not "
                      "mix it with other time servers.\r\n"
                      "- About 5 seconds after GPS is lost it stops giving time. It has no holdover.\r\n"
                      "- It runs only while this app is open and the PC is awake. It is not a Windows service.\r\n"
                      "- No authentication and no rate limit. Allow other computers only "
                      "on a network you trust.\r\n"
                      "- Most clients only use port 123, which the Windows Time service usually holds on this PC.\r\n"
                      "- Tested on one PC only. Serving other computers has not been tested.", 0, 0, hFontSmall);
    {
        static const char *const heads[4] = { "Status for monitoring tools", "UBX bridge for u-center and PyGPSClient",
                                              "Alert actions", "Automatic profiles" };
        for (int i = 0; i < 4; i++) hAutoHead[i] = mk(0, "STATIC", heads[i], 0, 0, hFontBold);
    }
    hHttp        = mk(0, "BUTTON", "Status server", BS_AUTOCHECKBOX | WS_TABSTOP, ID_HTTP, NULL);
    hHttpLan     = mk(0, "BUTTON", "Allow other computers", BS_AUTOCHECKBOX | WS_TABSTOP, ID_HTTP_LAN, NULL);
    hHttpPortLbl = mk(0, "STATIC", "Port", 0, 0, NULL);
    hHttpPort    = mk(WS_EX_CLIENTEDGE, "EDIT", "10111", ES_NUMBER | WS_TABSTOP, ID_HTTP_PORT, NULL);
    hHttpAddrLbl = mk(0, "STATIC", "Address", 0, 0, NULL);
    hHttpAddr    = mk(WS_EX_CLIENTEDGE, "EDIT", "", ES_READONLY | ES_AUTOHSCROLL | WS_TABSTOP, 0, NULL);
    hHttpCopy    = mk(0, "BUTTON", "Copy", BS_PUSHBUTTON | WS_TABSTOP, ID_HTTP_COPY, NULL);
    hHttpState   = mk(0, "STATIC", "Off", 0, 0, NULL);
    hUbx         = mk(0, "BUTTON", "UBX bridge", BS_AUTOCHECKBOX | WS_TABSTOP, ID_UBX, NULL);
    hUbxLan      = mk(0, "BUTTON", "Allow other computers", BS_AUTOCHECKBOX | WS_TABSTOP, ID_UBX_LAN, NULL);
    hUbxPortLbl  = mk(0, "STATIC", "Port", 0, 0, NULL);
    hUbxPort     = mk(WS_EX_CLIENTEDGE, "EDIT", "10112", ES_NUMBER | WS_TABSTOP, ID_UBX_PORT, NULL);
    hUbxAddrLbl  = mk(0, "STATIC", "Address", 0, 0, NULL);
    hUbxAddr     = mk(WS_EX_CLIENTEDGE, "EDIT", "", ES_READONLY | ES_AUTOHSCROLL | WS_TABSTOP, 0, NULL);
    hUbxCopy     = mk(0, "BUTTON", "Copy", BS_PUSHBUTTON | WS_TABSTOP, ID_UBX_COPY, NULL);
    hUbxState    = mk(0, "STATIC", "Off", 0, 0, NULL);
    hEvLog       = mk(0, "BUTTON", "Write it to the Windows Event Log (Application)", BS_AUTOCHECKBOX | WS_TABSTOP, ID_EVLOG, NULL);
    hRunLbl2     = mk(0, "STATIC", "Run command", 0, 0, NULL);
    hRunCmd      = mk(WS_EX_CLIENTEDGE, "EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, ID_RUNCMD, NULL);
    hHookLbl     = mk(0, "STATIC", "Webhook URL", 0, 0, NULL);
    hHook        = mk(WS_EX_CLIENTEDGE, "EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, ID_HOOK, NULL);
    hHookTest    = mk(0, "BUTTON", "Test", BS_PUSHBUTTON | WS_TABSTOP, ID_HOOK_TEST, NULL);
    hActState    = mk(0, "STATIC", "", 0, 0, hFontSmall);
    hAutoConn    = mk(0, "BUTTON", "When device", BS_AUTOCHECKBOX | WS_TABSTOP, ID_AUTO_CONN, NULL);
    hSerialLbl   = mk(0, "STATIC", "Serial number of the device", 0, 0, NULL);
    hAutoSerial  = mk(WS_EX_CLIENTEDGE, "EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, ID_AUTO_SERIAL, NULL);
    hAutoLoad1   = mk(0, "STATIC", "connects, load", 0, 0, NULL);
    hAutoCPath   = mk(WS_EX_CLIENTEDGE, "EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, ID_AUTO_CPATH, NULL);
    hAutoCBrowse = mk(0, "BUTTON", "Browse...", BS_PUSHBUTTON | WS_TABSTOP, ID_AUTO_CBROWSE, NULL);
    hAutoTimeOn  = mk(0, "BUTTON", "Every day at", BS_AUTOCHECKBOX | WS_TABSTOP, ID_AUTO_TIME_ON, NULL);
    hTimeLbl     = mk(0, "STATIC", "Time, hours:minutes", 0, 0, NULL);
    hAutoTime    = mk(WS_EX_CLIENTEDGE, "EDIT", "06:00", ES_AUTOHSCROLL | WS_TABSTOP, ID_AUTO_TIME, NULL);
    hAutoLoad2   = mk(0, "STATIC", "load", 0, 0, NULL);
    hAutoTPath   = mk(WS_EX_CLIENTEDGE, "EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, ID_AUTO_TPATH, NULL);
    hAutoTBrowse = mk(0, "BUTTON", "Browse...", BS_PUSHBUTTON | WS_TABSTOP, ID_AUTO_TBROWSE, NULL);
    hAutoState   = mk(0, "STATIC", "", 0, 0, hFontSmall);
    SendMessageA(hAutoSerial, EM_SETCUEBANNER, TRUE, (LPARAM)L"any serial");
    SendMessageA(hAutoCPath, EM_SETCUEBANNER, TRUE, (LPARAM)L"profile .ini file");
    SendMessageA(hAutoTPath, EM_SETCUEBANNER, TRUE, (LPARAM)L"profile .ini file");
    SendMessageA(hRunCmd, EM_SETCUEBANNER, TRUE, (LPARAM)L"e.g. a .cmd file with its full path; the help guide has one that keeps a list");
    SendMessageA(hRunCmd, EM_LIMITTEXT, 511, 0);
    SendMessageA(hHook, EM_LIMITTEXT, 511, 0);
    SendMessageA(hHook, EM_SETCUEBANNER, TRUE, (LPARAM)L"https://...");
    hAutoNote    = mk(0, "STATIC",
                      "The status server answers /status (JSON) and /metrics (Prometheus). The UBX bridge passes on "
                      "the receiver's own messages and ignores anything sent to it, so it cannot change the receiver. "
                      "The status server gives the device's state, never its position; the bridge also passes on your "
                      "exact position. Allow other computers only on a network you trust, and switch a server off to "
                      "change it.\r\n"
                      "Profiles are applied with load -y, without asking, and only while this app is open. "
                      "The daily time is this PC's local time.", 0, 0, hFontSmall);
    hXLbl = mk(0, "STATIC", "X", 0, 0, NULL);
    hXSel = mk(0, "COMBOBOX", "", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, ID_XY_X, NULL);
    hYLbl = mk(0, "STATIC", "Y", 0, 0, NULL);
    hYSel = mk(0, "COMBOBOX", "", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, ID_XY_Y, NULL);
    hSwap = mk(0, "BUTTON", "Swap X and Y", BS_PUSHBUTTON | WS_TABSTOP, ID_XY_SWAP, NULL);
    for (int i = 0; i < XY_COUNT; i++) {
        SendMessageA(hXSel, CB_ADDSTRING, 0, (LPARAM)xy_values[i].name);
        SendMessageA(hYSel, CB_ADDSTRING, 0, (LPARAM)xy_values[i].name);
    }
    hRecord  = mk(0, "BUTTON", "Record log...", BS_PUSHBUTTON | WS_TABSTOP, ID_RECORD, NULL);
    hRecLbl  = mk(0, "STATIC", "", SS_LEFTNOWORDWRAP | SS_PATHELLIPSIS, 0, NULL);
    hRangeLbl = mk(0, "STATIC", "Time range", 0, 0, NULL);
    hRange = mk(0, "COMBOBOX", "", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, ID_RANGE, NULL);
    for (int i = 0; i < RANGE_COUNT; i++) SendMessageA(hRange, CB_ADDSTRING, 0, (LPARAM)ranges[i].name);
    hExpCsv = mk(0, "BUTTON", "Export CSV...", BS_PUSHBUTTON | WS_TABSTOP, ID_EXPCSV, NULL);
    hExpPdf = mk(0, "BUTTON", "Export PDF...", BS_PUSHBUTTON | WS_TABSTOP, ID_EXPPDF, NULL);
    hHistLbl = mk(0, "STATIC", "History", 0, 0, NULL);
    hKeepHist = mk(0, "BUTTON", "Keep history for up to 5 years on this PC", BS_AUTOCHECKBOX | WS_TABSTOP, ID_KEEPHIST, NULL);
    hClearHist = mk(0, "BUTTON", "Clear saved history...", BS_PUSHBUTTON | WS_TABSTOP, ID_CLEARHIST, NULL);
    hExpLbl = mk(0, "STATIC", "Experimental", 0, 0, NULL);
    hNtpMenu = mk(0, "BUTTON", "Show the NTP server page (experimental, unsupported)", BS_AUTOCHECKBOX | WS_TABSTOP, ID_NTPMENU, NULL);
    hSound   = mk(0, "BUTTON", "Alert sound", BS_AUTOCHECKBOX | WS_TABSTOP, ID_SOUND, NULL);
    hAntenna = mk(0, "BUTTON", "Antenna test", BS_PUSHBUTTON | WS_TABSTOP, ID_ANTENNA, NULL);
    hByNet   = mk(0, "BUTTON", "Colour by network", BS_AUTOCHECKBOX | WS_TABSTOP, ID_BYNET, NULL);

    hTermLbl = mk(0, "STATIC", "Terminal: type any lbe-mini-gpsdo-control-cli command (Command list or help shows them). The device controls run their commands here too.",
                  0, 0, NULL);
    hTerm = CreateWindowExW(0, L"RICHEDIT50W", L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE |
                            ES_READONLY | ES_AUTOVSCROLL, 0, 0, S(800), S(200), g_hwnd, NULL, GetModuleHandleA(NULL), NULL);   /* near
                            its real size: text wrapped at a few pixels leaves the pane scrolled past its end when first shown */
    SendMessageW(hTerm, EM_SETBKGNDCOLOR, 0, C_TERM_BG);
    CHARFORMAT2W cf = { .cbSize = sizeof cf, .dwMask = CFM_FACE | CFM_SIZE | CFM_COLOR, .yHeight = 190, .crTextColor = C_TEXT };
    wcscpy(cf.szFaceName, g_monoface);
    SendMessageW(hTerm, EM_SETCHARFORMAT, SCF_ALL, (LPARAM)&cf);
    SendMessageW(hTerm, EM_SETCHARFORMAT, SCF_DEFAULT, (LPARAM)&cf);
    SendMessageW(hTerm, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELONG(S(8), S(8)));

    hBar = CreateWindowExA(WS_EX_CONTROLPARENT, "MiniGpsBar", "", WS_CHILD | WS_VISIBLE, 0, 0, 10, 10,
                           g_hwnd, NULL, GetModuleHandleA(NULL), NULL);
    hPrompt = CreateWindowExA(0, "STATIC", "lbe-mini-gpsdo-control-cli>", WS_CHILD | WS_VISIBLE, 0, 0, 10, 10, hBar, NULL, NULL, NULL);
    hInput  = CreateWindowExA(0, "EDIT", "", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, 0, 0, 10, 10,
                              hBar, (HMENU)ID_INPUT, NULL, NULL);
    SendMessageA(hPrompt, WM_SETFONT, (WPARAM)hFontTerm, FALSE);
    SendMessageA(hInput, WM_SETFONT, (WPARAM)hFontTerm, FALSE);
    SendMessageA(hInput, EM_LIMITTEXT, INPUT_MAX, 0);                /* longer is refused as typed, not cut off later */
    SetWindowSubclass(hInput, edit_sub, 1, 0);
    SetWindowSubclass(hFreq, edit_sub, 2, 0);
    hTermCmds = mk(0, "BUTTON", "Command list", BS_PUSHBUTTON | WS_TABSTOP, ID_TERMCMDS, NULL);
    hRun  = mk(0, "BUTTON", "Run", BS_PUSHBUTTON | WS_TABSTOP, ID_RUN, NULL);
    hStop = mk(0, "BUTTON", "Stop", BS_PUSHBUTTON | WS_TABSTOP | WS_DISABLED, ID_STOP, NULL);
    hStatus = CreateWindowExA(0, STATUSCLASSNAMEA, "Ready", WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP, 0, 0, 0, 0,
                              g_hwnd, NULL, GetModuleHandleA(NULL), NULL);
    SendMessageA(hStatus, WM_SETFONT, (WPARAM)hFontUI, FALSE);

    /* group boxes last and at the bottom of the z-order, so they never paint over their contents */
    hGrpOut  = mk(0, "BUTTON", "Output (dBm: Leo Bodnar's figures at 10 MHz)", BS_GROUPBOX, 0, NULL);
    hGrpFreq = mk(0, "BUTTON", "Frequency plan", BS_GROUPBOX, 0, NULL);
    hGrpStat = mk(0, "BUTTON", "GPS and PLL status", BS_GROUPBOX, 0, NULL);
    SetWindowPos(hGrpOut, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    SetWindowPos(hGrpFreq, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    SetWindowPos(hGrpStat, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    SetWindowSubclass(hGrpOut, group_sub, 3, 0);
    SetWindowSubclass(hGrpFreq, group_sub, 3, 0);
    SetWindowSubclass(hGrpStat, group_sub, 3, 0);
    SetWindowSubclass(hStatus, status_sub, 4, 0);
    SetWindowSubclass(hDevice, combo_sub, 5, 0);
    SetWindowSubclass(hDrive, combo_sub, 5, 0);

    hTitle    = mk(0, "STATIC", "", 0, 0, hFontTitle);
    /* two columns, so the descriptions line up whatever the font */
    hHelp     = mk(WS_EX_CONTROLPARENT, "MiniGpsAbout", "", WS_VSCROLL | WS_CLIPCHILDREN, 0, NULL);
    hAboutCard = mk(WS_EX_CONTROLPARENT, "MiniGpsAbout", "", WS_VSCROLL | WS_CLIPCHILDREN, 0, NULL);
    hSite     = mk(0, "BUTTON", "Visit website", BS_PUSHBUTTON | BS_NOTIFY | WS_TABSTOP, ID_WEBSITE, NULL);
    hLicense  = mk(0, "BUTTON", "View license", BS_PUSHBUTTON | BS_NOTIFY | WS_TABSTOP, ID_LICENSE, NULL);
    hOpenHelp = mk(0, "BUTTON", "Open help guide", BS_PUSHBUTTON | BS_NOTIFY | WS_TABSTOP, ID_OPENHELP, NULL);
    hCmdList  = mk(0, "BUTTON", "Command list", BS_PUSHBUTTON | BS_NOTIFY | WS_TABSTOP, ID_CMDLIST, NULL);
    hDiag     = mk(0, "BUTTON", "Copy diagnostics", BS_PUSHBUTTON | BS_NOTIFY | WS_TABSTOP, ID_DIAG, NULL);
    {
        HWND inside[] = { hSite, hLicense, hDiag, hOpenHelp, hCmdList };
        for (int i = 0; i < 5; i++) SetParent(inside[i], i < 3 ? hAboutCard : hHelp);
        hFontAbout     = about_font(20, FW_SEMIBOLD, 0);
        hFontAboutSub  = about_font(13, FW_NORMAL, 0);
        hFontAboutBody = about_font(10, FW_NORMAL, 0);
        hFontAboutBold = about_font(10, FW_SEMIBOLD, 0);
        hFontAboutLink = about_font(10, FW_NORMAL, 1);
        if (FAILED(LoadIconWithScaleDown(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1), S(160), S(160), &g_logo)))
            g_logo = NULL;
    }
    hThemeLbl = mk(0, "STATIC", "Appearance", 0, 0, NULL);
    hRunLbl   = mk(0, "STATIC", "Running", 0, 0, NULL);
    hTray     = mk(0, "BUTTON", "Keep running in the notification area when the window is closed",
                   BS_AUTOCHECKBOX | WS_TABSTOP, ID_TRAY, NULL);
    hStartup  = mk(0, "BUTTON", "Start with Windows, in the notification area", BS_AUTOCHECKBOX | WS_TABSTOP,
                   ID_STARTUP, NULL);
    hSetNote  = mk(0, "STATIC", "These choices are remembered. Alert sound beeps when an alert is raised: the GPS "
                   "signal, fix, PLL lock or connection is lost. While the app is in the notification area, alerts also show as Windows "
                   "notifications; click its icon to open it, or right-click it to exit. History is saved in your profile "
                   "folder, %LOCALAPPDATA%\\lbe-mini-gpsdo-control, with the average position of your fixes. The NTP "
                   "server is experimental and unsupported: it is not a replacement for a real time server.", 0, 0, NULL);

    alerts_create();
    hTip = CreateWindowExA(0, TOOLTIPS_CLASSA, NULL, WS_POPUP | TTS_ALWAYSTIP, 0, 0, 0, 0, g_hwnd, NULL,
                           GetModuleHandleA(NULL), NULL);
    hBurger = nav_button("Menu", ID_BURGER);
    for (int i = 0; i < PG_COUNT; i++) hNav[i] = nav_button(pages[i].name, ID_NAV + i);
    output_create();
    tests_create();
    home_create();
    SendMessageA(hTip, TTM_ACTIVATE, g_collapsed, 0);          /* names are only needed when icons stand alone */
}

/* Does this terminal line run a command that reads the GPS data itself? only: this one of them, or NULL. */
static int stream_command(const char *line, const char *only)
{
    char w[64];
    int n;
    line = skip_program_name(line);                       /* "minigps status" reads the stream too */
    while (sscanf(line, " %63s%n", w, &n) == 1) {
        line += n;
        if (!strcmp(w, "--sim") || !strcmp(w, "--direct") || !strcmp(w, "--read-only") || !strcmp(w, "--hide-position")) continue;
        if (!strcmp(w, "-s")) {
            if (sscanf(line, " %63s%n", w, &n) == 1) line += n;
            continue;
        }
        if (only) return !strcmp(w, only);
        return !strcmp(w, "status") || !strcmp(w, "log") || !strcmp(w, "watch") || !strcmp(w, "antenna") || !strcmp(w, "sky") ||
               !strcmp(w, "nmea") || !strcmp(w, "ntp") || !strcmp(w, "http") || !strcmp(w, "ubx") || !strcmp(w, "diag");
    }
    return 0;
}

static int reads_stream(const char *line) { return stream_command(line, NULL); }

static LRESULT CALLBACK wnd_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == g_taskbar_created && m) {
        if (g_in_tray) tray_add();
        return 0;
    }
    LRESULT done;
    if (alerts_message(m, w, l)) return 0;
    if (pages_message(m, w, l, &done)) return done;
    switch (m) {
    case WM_SYSCOMMAND:                                  /* the close button, Alt+F4 or the taskbar's Close */
        if ((w & 0xFFF0) == SC_CLOSE && close_to_tray()) { tray_hide(1); return 0; }
        break;
    case WM_APP_TRAY:
        switch (LOWORD(l)) {
        case NIN_SELECT: case NIN_KEYSELECT: case NIN_BALLOONUSERCLICK: tray_show(); break;
        case WM_CONTEXTMENU: tray_menu((short)LOWORD(w), (short)HIWORD(w)); break;
        }
        return 0;
    case WM_APP_SHOW:
        tray_show();
        return 0;
    case WM_ENDSESSION:
        if (w) { record_stop(); alerts_commit(); survey_leave(); alerts_end(); hist_save(); sky_keep(g_hist_dir, g_keep_hist && sky_may(), 1); }           /* Windows is signing out: finish the log and the history */
        return 0;
    case WM_SIZE:
        if (hTerm) layout(LOWORD(l), HIWORD(l));
        return 0;
    case WM_GETMINMAXINFO: {
        MINMAXINFO *mm = (MINMAXINFO *)l;
        mm->ptMinTrackSize.x = S(900);
        mm->ptMinTrackSize.y = S(660);                  /* fits 1280 x 720 (1920 x 1080 at 150 %) above the taskbar */
        return 0;
    }
    case WM_COMMAND:
        on_command(LOWORD(w), HIWORD(w));
        return 0;
    case WM_CTLCOLORSTATIC: {
        HWND c = (HWND)l;
        if (c == hGps || c == hPll) {
            int st = led_state(c);
            SetTextColor((HDC)w, RGB(255, 255, 255));
            SetBkColor((HDC)w, gfx_state[st]);
            return (LRESULT)(st == 1 ? brGood : st == 2 ? brBad : st == 3 ? brHold : st == 4 ? brAcq : brIdle);
        }
        if (c == hNtpWarn) {                       /* amber, like holdover */
            LRESULT br = g_dark ? (SetBkColor((HDC)w, D_BG), (LRESULT)brDkBg) : DefWindowProcA(h, m, w, l);
            SetTextColor((HDC)w, g_dark ? RGB(240, 160, 50) : RGB(176, 80, 0));
            return br;
        }
        if (g_dark) {
            SetTextColor((HDC)w, D_TEXT);
            SetBkColor((HDC)w, D_BG);
            return (LRESULT)brDkBg;
        }
        break;
    }
    case WM_CTLCOLORLISTBOX:
    case WM_CTLCOLOREDIT:
        if (!g_dark) break;
        SetTextColor((HDC)w, D_TEXT);
        SetBkColor((HDC)w, D_EDIT);
        return (LRESULT)brDkEdit;
    case WM_ERASEBKGND: {
        RECT rc;
        GetClientRect(h, &rc);
        if (WindowFromDC((HDC)w) == h)          /* our own erase, not a control asking for what is behind it: */
            for (HWND c = GetWindow(h, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) {   /* leave drawn controls alone */
                char cls[16];
                if (!IsWindowVisible(c)) continue;
                if (GetClassNameA(c, cls, sizeof cls) && !_stricmp(cls, "Button") &&
                    (GetWindowLongA(c, GWL_STYLE) & BS_TYPEMASK) == BS_GROUPBOX) continue;   /* drawn see-through */
                RECT cr;
                GetWindowRect(c, &cr);
                MapWindowPoints(NULL, h, (POINT *)&cr, 2);
                ExcludeClipRect((HDC)w, cr.left, cr.top, cr.right, cr.bottom);
            }
        FillRect((HDC)w, &rc, g_dark ? brDkBg : GetSysColorBrush(COLOR_BTNFACE));
        rc.right = NAV_W;
        FillRect((HDC)w, &rc, g_dark ? brNavDark : brNavLight);
        return 1;
    }
    case WM_DRAWITEM:
        nav_draw((const DRAWITEMSTRUCT *)l);
        return TRUE;
    case WM_NOTIFY: {
        const NMHDR *n = (const NMHDR *)l;
        char cls[16];
        if (n->code == NM_CUSTOMDRAW && GetClassNameA(n->hwndFrom, cls, sizeof cls) && !_stricmp(cls, "Button") &&
            (GetWindowLongA(n->hwndFrom, GWL_STYLE) & BS_TYPEMASK) != BS_OWNERDRAW)
            return button_draw((const NMCUSTOMDRAW *)l);
        break;
    }
    case WM_SETTINGCHANGE:
        if (theme_wants_dark() != g_dark) theme_apply();     /* Windows switched light/dark */
        break;
    case WM_APP_TEXT:
        if (!g_hide_stopped || w != TK_OUT) term_text((int)w, (const char *)l);
        free((void *)l);
        return 0;
    case WM_APP_BOTTOM:
        if (IsWindowVisible(hTerm)) UpdateWindow(hTerm);
        SendMessageA(hTerm, WM_VSCROLL, SB_BOTTOM, 0);
        return 0;
    case WM_APP_STATUS:
    case WM_APP_CONN:
        EnterCriticalSection(&g_cs);
        g_ui = g_sh;
        LeaveCriticalSection(&g_cs);
        if (m == WM_APP_CONN) g_fix_seen = 0;
        if (g_ui.connected && g_ui.g.fix >= 2) g_fix_seen = 1;
        g_paused = g_stream_job && !g_ui.via;
        hide_turn();                                         /* before anything shows or sends the new data */
        holdover_tick();
        if (m == WM_APP_CONN || w) drive_known(m == WM_APP_CONN);
        if (m == WM_APP_CONN) { int lost = g_lost_clock; update_conn(); conn_event(); alert_connection(); if (w) auto_connected(lost); }
        else { if (w) update_config(); trail_collect(); pos_collect(); pick_refresh(); take_sample(); sky_keep(g_hist_dir, g_keep_hist && sky_may(), 0); update_status(); }
        return 0;
    case WM_APP_NOT_DONE:                                    /* the worker dropped a confirmed change, see take_job() */
        result_say("Nothing was changed: the device, or the program that had it, had gone before the change was made. Try again once it is back.", 1);
        return 0;
    case WM_APP_SWITCHES:                                    /* after the state it came with */
        alerts_conn();
        return 0;
    case WM_APP_HISTORY:
        hist_take((BYTE *)l, w);
        return 0;
    case WM_APP_PREVIEW:
        set_text(hPreview, (const char *)l);
        free((void *)l);
        return 0;
    case WM_APP_FREQ:
        SetWindowTextA(hFreq, (const char *)l);
        free((void *)l);
        return 0;
    case WM_APP_HOOK:
        set_text(hActState, (const char *)l);
        free((void *)l);
        if (w) EnableWindow(hHookTest, TRUE);
        return 0;
    case WM_APP_BUSY: {
        char t[600];
        if (w) snprintf(t, sizeof t, "Running: lbe-mini-gpsdo-control-cli %s", (const char *)l);
        else snprintf(t, sizeof t, "Ready");
        SendMessageA(hStatus, SB_SETTEXTA, 0, (LPARAM)t);
        EnableWindow(hStop, (BOOL)w);
        if (!w) hide_job_ended();
        g_stream_job = w && reads_stream((const char *)l);
        g_paused = g_stream_job && !g_ui.via;
        g_job_tells = g_stream_job && (stream_command((const char *)l, "log") || stream_command((const char *)l, "watch"));
        holdover_tick();
        update_status();
        free((void *)l);
        return 0;
    }
    case WM_TIMER:
        if (w == NMEA_TIMER) { nmea_tick(); return 0; }
        if (w == HTTP_TIMER) { http_tick(); return 0; }
        if (w == UBX_TIMER) { ubx_tick(); return 0; }
        if (w == AUTO_TIMER) { auto_tick(); return 0; }
        if (w == DIAG_TIMER) { KillTimer(h, DIAG_TIMER); SetWindowTextA(hDiag, "Copy diagnostics"); return 0; }
        if (w == AUTO_COPY_TIMER) {
            KillTimer(h, AUTO_COPY_TIMER);
            SetWindowTextA(hHttpCopy, "Copy");
            SetWindowTextA(hUbxCopy, "Copy");
            return 0;
        }
        if (w == NTP_TIMER) { ntp_tick(); return 0; }
        if (w == NTP_COPY_TIMER) { KillTimer(h, NTP_COPY_TIMER); SetWindowTextA(hNtpCopy, "Copy"); return 0; }
        if (w == COPY_TIMER) { KillTimer(h, COPY_TIMER); SetWindowTextA(hCopy, "Copy"); return 0; }
        break;
    case WM_CLOSE:
        alerts_commit();
        nmea_close(&g_nmea);
        http_close(&g_http);
        InterlockedExchange(&g_raw_on, 0);
        nmea_close(&g_ubxs);
        ntp_close(&g_ntp);
        InterlockedExchange(&g_quit, 1);
        InterlockedExchange(&g_stop, 1);
        SetEvent(g_job_event);
        if (g_thread) WaitForSingleObject(g_thread, 3000);
        record_stop();
        for (int v = 0; v < VIEW_COUNT; v++)
            if (g_pop[v]) DestroyWindow(g_pop[v]);
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        if (g_in_tray) tray_remove();
        survey_leave();
        alerts_end();
        hist_save();
        sky_keep(g_hist_dir, g_keep_hist && sky_may(), 1);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(h, m, w, l);
}

static int CALLBACK font_cb(const LOGFONTW *lf, const TEXTMETRICW *tm, DWORD type, LPARAM p)
{
    (void)lf; (void)tm; (void)type;
    *(int *)p = 1;
    return 0;
}

static int font_exists(const wchar_t *face)
{
    LOGFONTW lf = { .lfCharSet = DEFAULT_CHARSET };
    int found = 0;
    wcscpy(lf.lfFaceName, face);
    HDC dc = GetDC(NULL);
    EnumFontFamiliesExW(dc, &lf, font_cb, (LPARAM)&found, 0);
    ReleaseDC(NULL, dc);
    return found;
}

static HFONT font(const wchar_t *face, int pt, int weight)
{
    return CreateFontW(-MulDiv(pt, g_dpi, 72), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                       CLEARTYPE_QUALITY, 0, face);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmdline, int show)
{
    (void)prev; (void)cmdline;
    const char *execs[16], *freq = NULL, *logfile = NULL;
    int nexec = 0, popout = 0, page = -1, collapsed = 0;
    const char *mask = NULL, *ref = NULL, *xname = NULL, *yname = NULL, *plot = NULL, *nmea = NULL, *ntp = NULL;
    const char *http_arg = NULL, *ubx_arg = NULL;
    int heat = 0, estimate = 0, tray = 0, by_net = 0, with_pos = 0;
    const char *range_arg = NULL, *hdir_arg = NULL, *csv_arg = NULL, *pdf_arg = NULL;
    double demo_years = 0;
    char bad[300] = "";                                 /* the first option value that is not understood */
    static const lbe_io_t io = { term_out, term_err, term_read_line, term_flush, 1 };
    lbe_set_io(&io);                                  /* the core's output goes to the terminal pane */
    const char *env = getenv("GPSDO_SIM");
    if (env && *env && strcmp(env, "0")) g_sim = 1;
    for (int i = 1; i < __argc; i++) if (!strcmp(__argv[i], "--sim")) g_sim = 1;      /* settings_key() needs to know */
    settings_migrate();                               /* before any setting is read */
    theme_load();
    menu_state_load();
    for (int i = 1; i < __argc; i++) {
        if (!strcmp(__argv[i], "--sim")) g_sim = 1;
        else if (!strcmp(__argv[i], "--exec") && i + 1 < __argc && nexec < 16) execs[nexec++] = __argv[++i];
        else if (!strcmp(__argv[i], "--freq") && i + 1 < __argc) freq = __argv[++i];
        else if (!strcmp(__argv[i], "--log") && i + 1 < __argc) logfile = __argv[++i];
        else if (!strcmp(__argv[i], "--history")) page = PG_HIST;
        else if (!strcmp(__argv[i], "--sky")) page = PG_SKY;
        else if (!strcmp(__argv[i], "--heat")) heat = 1;
        else if (!strcmp(__argv[i], "--estimate")) estimate = 1;
        else if (!strcmp(__argv[i], "--by-network")) by_net = 1;
        else if (!strcmp(__argv[i], "--range") && i + 1 < __argc) range_arg = __argv[++i];
        else if (!strcmp(__argv[i], "--history-dir") && i + 1 < __argc) hdir_arg = __argv[++i];
        else if (!strcmp(__argv[i], "--demo-history") && i + 1 < __argc) {
            const char *v = __argv[++i];
            char *end;
            demo_years = strtod(v, &end);
            if ((end == v || *end || !(demo_years > 0 && demo_years < 1e6)) && !bad[0])   /* 1e999 would hang */
                snprintf(bad, sizeof bad, "--demo-history %s is not a number of years above 0.", v);
        }
        else if (!strcmp(__argv[i], "--export-csv") && i + 1 < __argc) csv_arg = __argv[++i];
        else if (!strcmp(__argv[i], "--export-pdf") && i + 1 < __argc) pdf_arg = __argv[++i];
        else if (!strcmp(__argv[i], "--with-position")) with_pos = 1;
        else if (!strcmp(__argv[i], "--collapsed")) collapsed = 1;
        else if (!strcmp(__argv[i], "--page") && i + 1 < __argc) {
            const char *v = __argv[++i];
            page = -1;
            for (int k = 0; k < PG_COUNT; k++) if (!_stricmp(v, pages[k].key)) page = k;
            if (page < 0 && !bad[0])
                snprintf(bad, sizeof bad, "--page %s is not a page. Use home, dashboard, sky, satellites, history, stability, "
                         "position, xy, frequency, nmea, automation, alerts, events, ntp, terminal, help, about or settings.", v);
        }
        else if (!strcmp(__argv[i], "--window")) popout = 1;
        else if (!strcmp(__argv[i], "--tray")) tray = 1;
        else if (!strcmp(__argv[i], "--mask") && i + 1 < __argc) mask = __argv[++i];
        else if (!strcmp(__argv[i], "--ref") && i + 1 < __argc) ref = __argv[++i];
        else if (!strcmp(__argv[i], "--x") && i + 1 < __argc) xname = __argv[++i];
        else if (!strcmp(__argv[i], "--y") && i + 1 < __argc) yname = __argv[++i];
        else if (!strcmp(__argv[i], "--plot") && i + 1 < __argc) plot = __argv[++i];
        else if (!strcmp(__argv[i], "--nmea") && i + 1 < __argc) nmea = __argv[++i];
        else if (!strcmp(__argv[i], "--ntp") && i + 1 < __argc) ntp = __argv[++i];
        else if (!strcmp(__argv[i], "--http") && i + 1 < __argc) http_arg = __argv[++i];
        else if (!strcmp(__argv[i], "--ubx") && i + 1 < __argc) ubx_arg = __argv[++i];
        else if (!strcmp(__argv[i], "--theme") && i + 1 < __argc) {
            const char *v = __argv[++i];
            g_theme = !_stricmp(v, "black") ? THEME_BLACK : !_stricmp(v, "blue") ? THEME_BLUE : !_stricmp(v, "dark") ? THEME_DARK :
                      !_stricmp(v, "light") ? THEME_LIGHT : THEME_SYSTEM;
            if (g_theme == THEME_SYSTEM && _stricmp(v, "system") && !bad[0])
                snprintf(bad, sizeof bad, "--theme %s is not a theme. Use system, light, dark, blue or black.", v);
        }
        else if (!bad[0]) {                             /* a typo such as --pgae must not pass unnoticed */
            static const char *const valued[] = { "--exec", "--freq", "--log", "--range", "--history-dir", "--demo-history",
                "--export-csv", "--export-pdf", "--page", "--mask", "--ref", "--x", "--y", "--plot", "--nmea", "--ntp",
                "--http", "--ubx", "--theme" };
            int known = 0;
            for (size_t k = 0; k < sizeof valued / sizeof *valued; k++) known |= !strcmp(__argv[i], valued[k]);
            if (!strcmp(__argv[i], "--exec") && i + 1 < __argc)
                snprintf(bad, sizeof bad, "--exec can be given at most 16 times.");
            else if (known)
                snprintf(bad, sizeof bad, "%.100s needs a value.", __argv[i]);
            else
                snprintf(bad, sizeof bad, "%.200s is not an option. See the help guide for the start-up options.", __argv[i]);
        }
    }
    /* A value the app does not know is an error, not quietly the default: a mistyped --range would
       export the wrong data with a success code. */
    if (!bad[0] && range_arg && range_find(range_arg) < 0)
        snprintf(bad, sizeof bad, "--range %s is not a range. Use 5m, 15m, 1h, 6h, 24h, 7d, 30d, 90d, 1y or 5y.", range_arg);
    for (int a = 0; a < 2 && !bad[0]; a++) {
        const char *v = a ? yname : xname;
        int k = 0;
        while (v && k < XY_COUNT && _stricmp(v, xy_values[k].key)) k++;
        if (v && k == XY_COUNT)
            snprintf(bad, sizeof bad, "--%c %s is not an axis. Use time, best, average, used, drift, east, north or alt.", a ? 'y' : 'x', v);
    }
    if (!bad[0] && plot && _stricmp(plot, "heat") && _stricmp(plot, "dots"))
        snprintf(bad, sizeof bad, "--plot %s is not a style. Use heat or dots.", plot);
    if (bad[0]) {
        if (csv_arg || pdf_arg) {                       /* no window for an export: say it on stderr, if there is one */
            HANDLE e = GetStdHandle(STD_ERROR_HANDLE);
            DWORD done;
            if (e && e != INVALID_HANDLE_VALUE) { WriteFile(e, bad, (DWORD)strlen(bad), &done, NULL); WriteFile(e, "\r\n", 2, &done, NULL); }
        } else MessageBoxA(NULL, bad, APP_NAME, MB_OK | MB_ICONWARNING);
        return 2;
    }

    /* Started plainly while a copy is already running (often hidden in the notification area): show that one.
       Any other option means a deliberate second copy. */
    if (__argc == 1 + tray) {
        HWND other = FindWindowA("MiniGpsMain", NULL);
        if (other) {
            DWORD pid;
            GetWindowThreadProcessId(other, &pid);
            AllowSetForegroundWindow(pid);
            if (!tray) PostMessageA(other, WM_APP_SHOW, 0, 0);
            return 0;
        }
    }
    g_taskbar_created = RegisterWindowMessageA("TaskbarCreated");

    INITCOMMONCONTROLSEX icc = { sizeof icc, ICC_STANDARD_CLASSES | ICC_BAR_CLASSES };
    InitCommonControlsEx(&icc);
    LoadLibraryA("Msftedit.dll");
    InitializeCriticalSection(&g_cs);
    g_job_event = CreateEventA(NULL, FALSE, FALSE, NULL);

    HDC sdc = GetDC(NULL);
    g_dpi = GetDeviceCaps(sdc, LOGPIXELSY);
    ReleaseDC(NULL, sdc);
    if (font_exists(L"Cascadia Mono")) wcscpy(g_monoface, L"Cascadia Mono");
    hFontUI    = font(L"Segoe UI", 9, FW_NORMAL);
    hFontBold  = font(L"Segoe UI", 9, FW_SEMIBOLD);
    hFontSmall = font(L"Segoe UI", 8, FW_NORMAL);
    hFontMono  = font(L"Consolas", 9, FW_NORMAL);
    hFontTerm  = font(g_monoface, 9, FW_NORMAL);
    hFontNav   = font(L"Segoe UI", 10, FW_NORMAL);
    hFontTitle = font(L"Segoe UI", 15, FW_SEMIBOLD);
    hFontIcon  = font(font_exists(L"Segoe Fluent Icons") ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets", 12, FW_NORMAL);
    brNavLight = CreateSolidBrush(RGB(228, 228, 228));
    brGood  = CreateSolidBrush(gfx_state[1]);
    brBad   = CreateSolidBrush(gfx_state[2]);
    brIdle  = CreateSolidBrush(gfx_state[0]);
    brHold  = CreateSolidBrush(gfx_state[3]);
    brAcq   = CreateSolidBrush(gfx_state[4]);
    theme_brushes();                    /* nav, input bar and dark brushes; theme_apply makes them again */

    WNDCLASSEXA wc = { .cbSize = sizeof wc };
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hIcon = LoadIconA(inst, MAKEINTRESOURCEA(1));
    if (!wc.hIcon) wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hIconSm = (HICON)LoadImageA(inst, MAKEINTRESOURCEA(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                   GetSystemMetrics(SM_CYSMICON), 0);
    wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    wc.lpszClassName = "MiniGpsMain";
    RegisterClassExA(&wc);
    WNDCLASSEXA sc = { .cbSize = sizeof sc };
    sc.style = CS_DBLCLKS;
    sc.lpfnWndProc = sats_proc;
    sc.hInstance = inst;
    sc.hCursor = LoadCursor(NULL, IDC_ARROW);
    sc.lpszClassName = "MiniGpsSats";
    RegisterClassExA(&sc);
    sc.style = 0;
    sc.lpfnWndProc = about_proc;
    sc.lpszClassName = "MiniGpsAbout";
    RegisterClassExA(&sc);
    sc.style = 0;
    sc.lpfnWndProc = bar_proc;
    sc.lpszClassName = "MiniGpsBar";
    sc.hCursor = LoadCursor(NULL, IDC_IBEAM);
    RegisterClassExA(&sc);

    WNDCLASSEXA pc = wc;                          /* separate chart windows share the icon */
    pc.style = CS_HREDRAW | CS_VREDRAW;
    pc.lpfnWndProc = pop_proc;
    pc.hbrBackground = NULL;
    pc.lpszClassName = "MiniGpsChart";
    RegisterClassExA(&pc);

    int exporting = csv_arg || pdf_arg;                 /* export and quit: no window, no device */
    g_hist_readonly = exporting;
    g_keep_hist = (int)saved_number("KeepHistory", 1);
    g_ntp_menu = (int)saved_number("NtpMenu", 0);
    if (ntp || page == PG_NTP) g_ntp_menu = 1;          /* asked for on the command line: shown for this run */
    g_range = (int)saved_number("HistRange", 2);
    if (g_range < 0 || g_range >= RANGE_COUNT) g_range = 2;
    if (range_arg && range_find(range_arg) >= 0) g_range = range_find(range_arg);
    hist_open(hdir_arg);
    if (!exporting && g_keep_hist) sky_read(g_hist_dir);
    if (demo_years > 0 && g_sim) hist_demo(demo_years);

    RECT r = { 0, 0, S(1000), S(760) };
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    g_hwnd = CreateWindowExA(0, "MiniGpsMain", APP_NAME " v" MINIGPS_VERSION " (" MINIGPS_PLATFORM ")",
                             WS_OVERLAPPEDWINDOW | WS_CLIPSIBLINGS, CW_USEDEFAULT, CW_USEDEFAULT,
                             r.right - r.left, r.bottom - r.top, NULL, NULL, inst, NULL);
    fit_work_area(g_hwnd);
    pages_settings();
    create_controls();
    mask_load(mask);
    sky_load(heat, estimate);
    sats_load(by_net);
    range_choose(g_range, 0);
    SendMessageA(hKeepHist, BM_SETCHECK, g_keep_hist ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageA(hNtpMenu, BM_SETCHECK, g_ntp_menu ? BST_CHECKED : BST_UNCHECKED, 0);
    ref_load(ref);
    xy_load(xname, yname);
    style_load(plot);
    nmea_load(nmea);
    ntp_load(ntp);
    auto_load(http_arg, ubx_arg);
    alerts_load();
    tray_load();
    theme_apply();
    if (collapsed) g_collapsed = 1;                  /* options from the command line are not saved */
    SendMessageA(hTip, TTM_ACTIVATE, g_collapsed, 0);
    if (page < 0) page = freq ? PG_FREQ : nexec ? PG_TERM : PG_HOME;
    if (!exporting) alerts_start();
    show_page(page);
    term_text(TK_DIM, "lbe-mini-gpsdo-control-cli " MINIGPS_VERSION " terminal. Type help for the command list, clear to empty this pane.\n"
                      "Up/Down recall earlier commands; Ctrl+C or Stop ends a running status, log, watch, sky or antenna test.\n\n");
    if (g_hist_note[0]) term_text(TK_ERR, g_hist_note);
    refresh_devices();
    InterlockedExchange(&g_reconnect, 0);
    update_conn();
    if (logfile) record_start(logfile);
    if (exporting) { /* stays hidden */ }
    else if (tray) tray_hide(0);
    else {
        ShowWindow(g_hwnd, show);
        UpdateWindow(g_hwnd);
    }

    if (popout) pop_open(g_view);
    if (!exporting) g_thread = CreateThread(NULL, 0, worker, NULL, 0, NULL);
    if (freq) {
        SetWindowTextA(hFreq, freq);
        on_command(ID_CALC, 0);
    }
    for (int i = 0; i < nexec; i++) enqueue(execs[i]);
    if (exporting) {
        char err[300];
        if (csv_arg && export_csv(csv_arg, with_pos && !hide_pos(), ranges[g_range].secs, NULL)) g_export_bad = 1;
        if (pdf_arg && export_pdf(pdf_arg, ranges[g_range].secs, err, sizeof err)) g_export_bad = 1;
        PostMessageA(g_hwnd, WM_CLOSE, 0, 0);
    }
    if (!tray) SetFocus(IsWindowVisible(hInput) ? hInput : hNav[g_page]);

    MSG msg;
    while (GetMessageA(&msg, NULL, 0, 0) > 0) {
        if (IsDialogMessageA(g_hwnd, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    return g_export_bad;
}
