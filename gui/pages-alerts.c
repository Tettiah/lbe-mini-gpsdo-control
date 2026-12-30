/*
 * pages-alerts.c - the Alerts and Events pages, and what the app does as the owner of the device
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../license.txt)
 *
 * #included (not compiled on its own) by lbe-mini-gpsdo-control.c (Windows). The rules are the core's
 * (lbe-mini-gpsdo-control-events.c and -output.c); here are the controls, the settings and when to call them. Who
 * acts: the program that has the device. While that is a service or another copy of the app, this one still shows
 * alerts by its own limits, but it runs no action, writes no event of the device, sends no message, makes no report
 * and leaves the output alone (owner_acts()). The text screen (tui) does none of this itself, so beside it the app
 * goes on acting, except for the output.
 *   - alerts with limits, the still-running message, the report of a week or month, output off after a long
 *     loss of lock
 *   - the event log: what the app writes and the page that shows it
 *   - on Settings: read-only, hide the position, ready after so many minutes
 * Files are read and written on a thread of their own (task_thread), so a slow disk never holds the window up.
 */

/* numbers of their own, apart from those in the main file and in pages-dialog.c */
enum { WM_APP_NEWS = WM_APP + 70 /* own_lockoff() has something to say */, WM_APP_TASK /* a task has ended */ };
#define ALERTS_TIMER 61
enum { ID_AL_FORMAT = 760, ID_AL_BEAT, ID_AL_REPORT, ID_AL_REPORT_SEND, ID_AL_REPORT_NOW, ID_AL_OFF, ID_EV_LIST, ID_EV_REFRESH,
       ID_EV_EXPORT, ID_EV_FOLDER, ID_SET_READONLY, ID_SET_HIDE, ID_NUM /* ID_NUM + n; keep last */ };

static HWND hAlHead[4], hFormatLbl, hFormat, hAlAlways, hBeat, hBeatEnd, hReportLbl, hReport, hReportSend, hReportNow, hOff, hOffEnd, hOffNote,
            hEvLbl, hAlState, hAlNote, hEvList, hEvRefresh, hEvExport, hEvFolder, hEvState, hSwLbl, hReadOnly, hRoNote, hHidePos, hSwState;

/* The boxes that hold a number, each with the words before and after it. */
enum { N_HOLD, N_SATS, N_CNO, N_HOLDOVER, N_BEAT, N_OFF, N_READY, N_COUNT };
static struct { const char *name, *before, *after; int lo, hi, val; HWND lbl, box, end; } g_num[N_COUNT] = {
    [N_HOLD]     = { "AlertHold",     "A change must last",   "s",                 0, ALERT_HOLD_MAX,     ALERT_HOLD_S, 0, 0, 0 },
    [N_SATS]     = { "AlertSats",     "Fewer than",           "satellites in use", 0, ALERT_SATS_MAX,     0, 0, 0, 0 },
    [N_CNO]      = { "AlertSignal",   "Mean signal below",    "dBHz",              0, ALERT_CNO_MAX,      0, 0, 0, 0 },
    [N_HOLDOVER] = { "AlertHoldover", "Holdover longer than", "min",               0, ALERT_HOLDOVER_MAX, 0, 0, 0, 0 },
    [N_BEAT]     = { NULL,            NULL,                   "hours",             1, HEARTBEAT_MAX,      24, 0, 0, 0 },
    [N_OFF]      = { "LockOffMin",    NULL,                   "minutes",           LOCKOFF_MIN, LOCKOFF_MAX, LOCKOFF_DEFAULT, 0, 0, 0 },
    [N_READY]    = { "ReadyAfter",    "Ready after",          "minutes of lock",   1, 1440,               READY_LIMIT_S / 60, 0, 0, 0 },
};

/* ------------------------------------------------------------------ */
/* Tasks: work with files, one after the other, on a thread of its own  */
/* ------------------------------------------------------------------ */

enum { T_EVENT, T_ALERT, T_READ, T_EXPORT, T_PERIOD, T_REPORT };
typedef struct task {
    struct task *next;
    int what, raised, kind, n;               /* n: the result */
    unsigned long err;
    char name[16], text[320], path[MAX_PATH + 40], brief[256];
    ring_t ring[TIERS];                      /* T_PERIOD, T_REPORT: a copy of the history; the window goes on writing its own */
    event_t *ev;
} task_t;

#define EV_SHOWN 500
static CRITICAL_SECTION g_task_cs;
static task_t *g_task_first, **g_task_last = &g_task_first;
static HANDLE g_task_event, g_task_thread;
static int g_task_end;                       /* under g_task_cs */
static period_state_t g_period;              /* the task's while g_period_busy, else the window's */
static int g_period_busy, g_ev_reading, g_ev_exporting, g_report_busy;    /* window only: such a task is on its way */

static void task_free(task_t *t)
{
    for (int i = 0; i < TIERS; i++) free(t->ring[i].a);
    free(t->ev);
    free(t);
}

static long long utc_now(void) { return hist_utc(); }

/* The period so far, to the file the user has named. 1 = done, 0 = nothing seen of it, -1 = not written. */
static int report_write(task_t *t)
{
    static char text[4096];
    period_t p;
    long long now = utc_now();
    period_at(&p, t->kind, now);
    if (!period_report(t->ring, &p, now, 0, text, sizeof text, t->brief, sizeof t->brief)) return 0;
    FILE *f = plat_fopen(t->path, "wb");
    int ok = f && fputs(text, f) >= 0;
    t->err = GetLastError();
    if (f && fclose(f)) ok = 0;
    return ok ? 1 : -1;
}

static void task_do(task_t *t)
{
    switch (t->what) {
    case T_EVENT: event_add(t->name, "%s", t->text); break;
    case T_ALERT: event_alert(t->raised, t->text); break;
    case T_READ:  t->n = events_read(&t->ev, EV_SHOWN, 0, 0); break;
    case T_EXPORT:
        t->n = events_read(&t->ev, 0, 0, 0);
        if (t->n > 0 && events_export(t->path, t->ev, t->n)) t->n = -3;
        break;
    case T_PERIOD:
        t->n = period_run(&g_period, t->kind, t->ring, 0, t->path, sizeof t->path, t->brief, sizeof t->brief);
        t->err = GetLastError();
        break;
    case T_REPORT: t->n = report_write(t); break;
    }
}

static DWORD WINAPI task_thread(LPVOID arg)
{
    (void)arg;
    for (;;) {
        EnterCriticalSection(&g_task_cs);
        task_t *t = g_task_first;
        int end = g_task_end;
        if (t && !(g_task_first = t->next)) g_task_last = &g_task_first;
        LeaveCriticalSection(&g_task_cs);
        if (!t) {
            if (end) return 0;                       /* all that was waiting is written */
            WaitForSingleObject(g_task_event, INFINITE);
            continue;
        }
        if (end && t->what != T_EVENT && t->what != T_ALERT) { task_free(t); continue; }
        task_do(t);
        if (t->what == T_EVENT || t->what == T_ALERT || end || !PostMessageA(g_hwnd, WM_APP_TASK, 0, (LPARAM)t)) task_free(t);
    }
}

/* 1 = it will be done; the task is no longer the caller's either way. */
static int task_add(task_t *t)
{
    if (!t) return 0;
    if (!g_task_thread) { task_free(t); return 0; }           /* an export without a window, or the app is closing */
    EnterCriticalSection(&g_task_cs);
    *g_task_last = t;
    g_task_last = &t->next;
    LeaveCriticalSection(&g_task_cs);
    SetEvent(g_task_event);
    return 1;
}

static task_t *task_new(int what)
{
    task_t *t = calloc(1, sizeof *t);
    if (t) t->what = what;
    return t;
}

/* A line for the event log. */
LBE_PRINTF(2, 3) static void event_later(const char *kind, const char *fmt, ...)
{
    task_t *t = task_new(T_EVENT);
    if (!t) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(t->text, sizeof t->text, fmt, ap);
    va_end(ap);
    snprintf(t->name, sizeof t->name, "%s", kind);
    task_add(t);
}

/* The history for a report; a few megabytes at most, copied in some milliseconds. 1 = done. */
static int ring_copy(task_t *t)
{
    for (int i = 0; i < TIERS; i++) {
        t->ring[i] = g_ring[i];
        t->ring[i].a = NULL;
        if (!g_ring[i].a || !g_ring[i].n) { t->ring[i].n = 0; continue; }
        if (!(t->ring[i].a = malloc(g_ring[i].n * sizeof(sample_t)))) return 0;
        memcpy(t->ring[i].a, g_ring[i].a, g_ring[i].n * sizeof(sample_t));    /* not full yet: they lie from 0 on */
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* Alerts, still running, reports, output off                           */
/* ------------------------------------------------------------------ */

static ULONGLONG g_alert_at, g_app_since;    /* the last alert, 0 = none; when the app began */
static volatile LONG g_lockoff_min;          /* 0 = off; the device thread reads it */
static volatile LONG g_dev_flags, g_dev_at;  /* the newest report, also while a terminal command reads the data */
static int g_beat_hours, g_report_kind;      /* 0 = off */

/* 1 = the program that has the device does what an alert, a message or a report is for. */
static int owner_acts(void)
{
    int k = g_ui.via ? g_ui.via : g_ui.in_use;
    return k && k != 'T';
}

static int alert_ours(void) { return !owner_acts() && !g_lost_theirs; }

/* From alert_show(): every alert and recovery of the app, for the event log (if log) and the status server's page. */
static void alert_record(int raised, const char *line, int log)
{
    task_t *t = log ? task_new(T_ALERT) : NULL;
    if (t) {
        t->raised = raised;
        snprintf(t->text, sizeof t->text, "%s", line);
        task_add(t);
    }
    web_alert(raised, line);
    if (raised) g_alert_at = GetTickCount64();
}

static gpsstate_t g_job_gps;                 /* under g_cs: the newest data, also while a terminal command pauses the display */

/* The device thread, after every report, its own device's or another owner's. */
static void dev_seen(const gpsstate_t *g, int flags)
{
    InterlockedExchange(&g_dev_flags, flags);
    InterlockedExchange(&g_dev_at, (LONG)GetTickCount());
    EnterCriticalSection(&g_cs);
    g_job_gps = *g;
    LeaveCriticalSection(&g_cs);
}

/* The device thread, after every report of the device it has open. */
static void lockoff_round(void)
{
    char t[200];
    if (own_lockoff((int)g_lockoff_min, t, sizeof t) == LOCKOFF_NONE) return;
    char *s = _strdup(t);
    if (s && !PostMessageA(g_hwnd, WM_APP_NEWS, 0, (LPARAM)s)) free(s);
}

/* A command in the terminal, such as log or http, can run for days and pauses the display: the app goes on watching.
   log and watch print the alerts themselves, so alert_show() leaves that to them. */
static void job_watch(void)
{
    gpsstate_t g;
    if (!g_paused || !g_ui.connected || g_released || GetTickCount() - (DWORD)g_dev_at > LOG_STALE_MS) return;
    EnterCriticalSection(&g_cs);
    g = g_job_gps;
    LeaveCriticalSection(&g_cs);
    g_alert_told = g_job_tells;
    monitor_check(&g_mon, (int)g_dev_flags, &g, &g_alert_cfg, alert_show);
    g_alert_told = 0;
}

/* Before alert_connection(), which reports a loss and the return after it. Only for a device of this app's own: another
   owner writes its own events. */
static void conn_event(void)
{
    static int on;
    static char serial[sizeof g_ui.info.serial];
    const devinfo_t *i = &g_ui.info;
    int own = g_ui.connected && !g_ui.via;
    if (own && on && g_released) {                             /* let go and open again before the window had its turn */
        event_later("disconnected", "device released after another one was chosen");
        on = 0;
    }
    if (own && (!on || strcmp(serial, i->serial))) {
        if (!g_lost_clock || g_lost_theirs) event_later("connected", "device connected, firmware %x.%02x", i->version >> 8, i->version & 0xFF);
        snprintf(serial, sizeof serial, "%s", i->serial);
    } else if (!own && on && (!g_mon.last || g_lost_clock || g_ui.via))     /* " after " tells event_is_alert() that this is no fault */
        event_later("disconnected", g_released ? "device released after another one was chosen" : "device disconnected");
    if (g_ui.connected) g_released = 0;
    on = own;
}

/* A message that is no alert: in the terminal and through the alert actions. */
static void app_say(const char *line)
{
    char t[340];
    snprintf(t, sizeof t, "%s\n", line);
    term_post(TK_OUT, t);
    alert_act(&g_act, 0, line, g_act.webhook[0] ? hook_done : NULL);
}

static void beat_tick(void)
{
    static heartbeat_t beat;
    if (!g_asked) return;                                                  /* it is open who has the device */
    if (!heartbeat_due(&beat, owner_acts() || g_ui.in_use ? 0 : g_beat_hours)) return;     /* another program has it: its business */
    status_t st;
    char line[320];
    ULONGLONG now = GetTickCount64();
    gui_status(&st, 0);
    st.reports = GetTickCount() - (DWORD)g_dev_at < LOG_STALE_MS;
    st.flags = (int)g_dev_flags;
    heartbeat_text(line, sizeof line, &st, g_alert_at ? (long long)(now - g_alert_at) / 1000 : -1, (long long)(now - g_app_since) / 1000);
    app_say(line);
}

/* Has a week or month ended without a report? Another copy of the app that keeps the same history writes it itself. */
static void period_tick(void)
{
    period_t p;
    if (!g_report_kind || g_period_busy || !g_asked || owner_acts() || g_ui.in_use || (g_hist_dir[0] && !g_hist_owner) || GetTickCount64() < g_period.next) return;
    period_at(&p, g_report_kind, utc_now() - 10);
    period_before(&p);
    if (!strcmp(g_period.done, p.name)) return;
    task_t *t = task_new(T_PERIOD);
    if (!t) return;
    t->kind = g_report_kind;
    if (!ring_copy(t)) { task_free(t); return; }
    g_period_busy = task_add(t);
}

static void period_done(const task_t *t)
{
    char s[MAX_PATH + 160], line[320];
    g_period_busy = 0;
    if (!t->n) return;
    if (t->n < 0) snprintf(s, sizeof s, "Cannot write the report %s (error %lu). It is tried again.", t->path, t->err);
    else snprintf(s, sizeof s, "Report written: %s", t->path);
    set_text(hAlState, s);
    strcat(s, "\n");
    term_post(t->n < 0 ? TK_ERR : TK_DIM, s);
    if (t->n < 0 || !checked(hReportSend) || !g_act.webhook[0]) return;
    alert_text(line, sizeof line, "REPORT", t->brief);
    webhook_send_as(g_act.format, g_act.webhook, 0, line, hook_done);
}

/* "Report now...": the chosen kind, or the month while the reports are off. */
static void report_now(void)
{
    char path[MAX_PATH];
    period_t p;
    int kind = g_report_kind ? g_report_kind : PERIOD_MONTH;
    period_at(&p, kind, utc_now());
    snprintf(path, sizeof path, "report-%s.txt", p.name);
    OPENFILENAMEA o = { .lStructSize = sizeof o };
    o.hwndOwner = g_hwnd;
    o.lpstrFilter = "Text files (*.txt)\0*.txt\0All files\0*.*\0";
    o.lpstrFile = path;
    o.nMaxFile = sizeof path;
    o.lpstrDefExt = "txt";
    o.lpstrTitle = kind == PERIOD_WEEK ? "Report of this week so far" : "Report of this month so far";
    o.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY | OFN_OVERWRITEPROMPT;
    if (!GetSaveFileNameA(&o)) return;
    task_t *t = task_new(T_REPORT);
    if (!t || !ring_copy(t)) {
        if (t) task_free(t);
        set_text(hAlState, "Not enough memory for the report.");
        return;
    }
    t->kind = kind;
    snprintf(t->path, sizeof t->path, "%s", path);
    set_text(hAlState, "Writing the report...");
    g_report_busy = task_add(t);
    EnableWindow(hReportNow, !g_report_busy);
}

static void report_done(const task_t *t)
{
    char s[MAX_PATH + 100];
    g_report_busy = 0;
    EnableWindow(hReportNow, TRUE);
    if (t->n > 0) snprintf(s, sizeof s, "Report written: %s", t->path);
    else if (!t->n) snprintf(s, sizeof s, "The history has nothing of this %s yet. No file was written.", t->kind == PERIOD_WEEK ? "week" : "month");
    else snprintf(s, sizeof s, "Cannot write %s (error %lu).", t->path, t->err);
    set_text(hAlState, s);
}

/* ------------------------------------------------------------------ */
/* Settings                                                             */
/* ------------------------------------------------------------------ */

/* Keeps a number for the next start; a failure is said in the page's own line. */
static void keep_number(const char *name, int value, HWND state)
{
    DWORD v = (DWORD)value;
    LSTATUS r = RegSetKeyValueA(HKEY_CURRENT_USER, THEME_KEY, name, REG_DWORD, &v, sizeof v);
    if (!r) return;
    char t[120];
    snprintf(t, sizeof t, "The setting could not be saved (error %ld). It counts until the app is closed.", (long)r);
    set_text(state, t);
}

static HWND num_state(int i) { return i == N_READY ? hSwState : hAlState; }

/* Puts the settings of the page into use. */
static void alerts_apply(void)
{
    g_alert_cfg = (alert_cfg_t){ g_num[N_HOLD].val, g_num[N_SATS].val, g_num[N_CNO].val, g_num[N_HOLDOVER].val };
    g_beat_hours = checked(hBeat) ? g_num[N_BEAT].val : 0;
    g_report_kind = (int)SendMessageA(hReport, CB_GETCURSEL, 0, 0);
    if (g_report_kind < 0) g_report_kind = PERIOD_OFF;
    InterlockedExchange(&g_lockoff_min, checked(hOff) ? g_num[N_OFF].val : 0);
    g_ready_limit_s = g_num[N_READY].val * 60;
    EnableWindow(hReportSend, g_report_kind && !owner_acts());
}

/* A box has been left, or Enter was pressed: its number counts from now on. Not while typing: "30" minutes must not
   be 3 on the way. A wrong number stays in the box, is not used, and the line below says so. */
static void num_edited(int i)
{
    char t[16], *end;
    win_text(g_num[i].box, t, sizeof t);
    long v = strtol(t, &end, 10);
    static int warned[N_COUNT];
    if (!*t || *end || v < g_num[i].lo || v > g_num[i].hi) {
        char s[160];
        snprintf(s, sizeof s, "'%s' is not a whole number from %d to %d: %d is still used.", t, g_num[i].lo, g_num[i].hi, g_num[i].val);
        set_text(num_state(i), s);
        warned[i] = 1;
        return;
    }
    if (warned[i]) set_text(num_state(i), "");
    warned[i] = 0;
    if (v == g_num[i].val) return;
    g_num[i].val = (int)v;
    if (g_num[i].name) keep_number(g_num[i].name, (int)v, num_state(i));
    else if (checked(hBeat)) keep_number("Heartbeat", (int)v, hAlState);
    alerts_apply();
}

/* What is still in a box when the window closes. */
static void alerts_commit(void)
{
    for (int i = 0; i < N_COUNT; i++) num_edited(i);
}

#define OUT_TITLE "Output (dBm: Leo Bodnar's figures at 10 MHz)"

/* After every change of the connection or of read-only: which controls can be used. */
static void alerts_conn(void)
{
    int k = g_ui.via ? g_ui.via : g_ui.in_use, en = g_ui.connected && !g_read_only && !their_ro();
    int acts = owner_acts(), limits = !acts || g_ui.via;       /* with live data they count for what this app shows */
    int off = !acts && k != 'T';                               /* only the owner can switch the output */
    char t[160];
    HWND theirs[] = { hEvLog, hRunCmd, hHook, hHookTest, hFormat, hBeat, hReport, hOff };
    static int was = -1, was_ro = -1;
    HWND change[] = { hOutput, hDrive, hWrite, hFactory, hLoad };
    for (int i = 0; i < 5; i++) EnableWindow(change[i], en);
    int ro = g_read_only ? -1 : their_ro() ? k : 0;            /* the window text is drawn anew only when it changes */
    snprintf(t, sizeof t, "Output (read-only: %s refuses changes)", holder_name());
    set_text(hGrpOut, g_read_only ? "Output (read-only is switched on, see Settings)" : ro ? t : OUT_TITLE);
    if (ro != was_ro) InvalidateRect(hGrpOut, NULL, TRUE);
    was_ro = ro;
    int now = k << 1 | (g_ui.via != 0);
    if (now == was) return;
    was = now;
    for (int i = 0; i < 7; i++) EnableWindow(theirs[i], !acts);
    for (int i = 0; i < N_READY; i++) EnableWindow(g_num[i].box, i == N_OFF ? off : i == N_BEAT ? !acts : limits);
    EnableWindow(hOff, off);
    snprintf(t, sizeof t, "%s%s", k == 'S' ? "The service that has the device does this. See its configuration file." :
             k == 'A' ? "The copy of the app that has the device does this." : "The program that has the device does this.",
             g_ui.via ? " The limits count for what this app shows." : "");
    set_text(hAlState, acts ? t : !off ? "The text screen (tui) has the device: this app cannot switch the output off." : "");
    alerts_apply();
}

/* What a command has printed already comes before what is said now. */
static void term_catch_up(void)
{
    MSG m;
    while (PeekMessageA(&m, g_hwnd, WM_APP_TEXT, WM_APP_TEXT, PM_REMOVE)) DispatchMessageA(&m);
}

/* 1 = the running command prints the position in the program that has the device, which does not know this app's switch. */
static int prints_there(void)
{
    static const char *const names[] = { "status", "log", "survey" };
    if (!g_busy || g_job.ses || !(g_ui.via || g_ui.in_use)) return 0;
    for (int i = 0; i < 3; i++) if (stream_command(g_job.line, names[i])) return 1;
    return 0;
}

/* The command that the switch has stopped is over. */
static void hide_job_ended(void)
{
    if (!g_hide_stopped) return;
    term_catch_up();
    g_hide_stopped = 0;
    term_text(TK_DIM, "The command was stopped: it began before the position was hidden.\n");
}

/* The position switched on or off: everything that shows or sends it follows at once. The Position page leaves the
   reference's box out, for that is a position too. */
static void hide_apply(void)
{
    static int was, up;                                        /* off at the start: auto_load() has seen to the bridge */
    EnableWindow(hPos, !g_hide_pos);                           /* the NMEA server leaves the position out in any case */
    g_ref_keep = 0;
    ref_edited();                                              /* the note under the box */
    g_ref_keep = 1;
    survey_show();
    if (g_hide_pos) {
        if (!was) up = g_ubxs.up;                              /* with --ubx it runs without the setting */
        if (g_ubxs.up) ubx_switch(1, 0);                       /* it refuses, and says why */
    } else if (was && !g_ubxs.up) {
        if (up || saved_number("UbxOn", 0)) ubx_switch(1, 0);  /* as the user had left it */
        else set_text(hUbxState, "Off");
    }
    was = g_hide_pos;
    if (g_page == PG_POS) relayout();
    update_status();
    charts_refresh();
}

/* 1 = the program that this app gets the device's data from hides the position, or did so until its connection ended:
   that holds until a device is there again, or a restart of the service would show the position for a moment. */
static int hidden_theirs(void)
{
    static int known;
    if (g_ui.connected && !(g_ui.via && g_ui.their_hide < 0)) known = g_ui.via && g_ui.their_hide;
    return known;
}

/* With every new state: has the owner of the device begun or ceased to hide the position? */
static void hide_turn(void)
{
    static int was;
    int theirs = hidden_theirs(), on = theirs || checked(hHidePos);
    if (theirs != was) set_text(hSwState, theirs ? "The program that has the device hides the position, so it is hidden here too." : "");
    was = theirs;
    if (on == g_hide_pos) return;
    g_hide_pos = on;
    hide_apply();
    if (on) term_text(TK_DIM, "The program that has the device hides the position, so it is hidden here too. Text that is already in this "
                              "pane can still contain it; clear empties the pane.\n");
}

static void alerts_load(void)
{
    DWORD beat = saved_number("Heartbeat", 0), kind = saved_number("Report", PERIOD_OFF), format = saved_number("HookFormat", HOOK_AUTO);
    for (int i = 0; i < N_COUNT; i++) {
        DWORD v = g_num[i].name ? saved_number(g_num[i].name, (DWORD)g_num[i].val) : beat ? beat : (DWORD)g_num[i].val;
        if (v >= (DWORD)g_num[i].lo && v <= (DWORD)g_num[i].hi) g_num[i].val = (int)v;     /* else the usual one */
        char t[16];
        snprintf(t, sizeof t, "%d", g_num[i].val);
        SetWindowTextA(g_num[i].box, t);
    }
    check(hReadOnly, g_read_only != 0);            /* these two were read by pages_settings(), before any server began */
    check(hHidePos, g_hide_pos);
    check(hBeat, beat != 0);
    check(hReportSend, saved_number("ReportSend", 0) != 0);
    check(hOff, saved_number("LockOff", 0) != 0);
    SendMessageA(hReport, CB_SETCURSEL, kind <= PERIOD_MONTH ? kind : PERIOD_OFF, 0);
    SendMessageA(hFormat, CB_SETCURSEL, format <= HOOK_NTFY ? format : HOOK_AUTO, 0);
    g_act.format = format <= HOOK_NTFY ? (int)format : HOOK_AUTO;
    alerts_apply();
    hide_apply();
}

/* Once the window is there; not for an export. */
static void alerts_start(void)
{
    InitializeCriticalSection(&g_task_cs);
    g_task_event = CreateEventA(NULL, FALSE, FALSE, NULL);
    g_task_thread = CreateThread(NULL, 0, task_thread, NULL, 0, NULL);
    g_app_since = GetTickCount64();
    event_open("app", 0);
    event_later("start", "app started, version %s", MINIGPS_VERSION);
    SetTimer(g_hwnd, ALERTS_TIMER, 1000, NULL);
}

/* The app is closing, or Windows is: what is waiting for the event log is written first. */
static void alerts_end(void)
{
    if (!g_task_thread) return;
    event_later("stop", "app stopped");
    KillTimer(g_hwnd, ALERTS_TIMER);
    EnterCriticalSection(&g_task_cs);
    g_task_end = 1;
    LeaveCriticalSection(&g_task_cs);
    SetEvent(g_task_event);
    WaitForSingleObject(g_task_thread, 3000);
    CloseHandle(g_task_thread);
    g_task_thread = NULL;
}

/* ------------------------------------------------------------------ */
/* Events page                                                          */
/* ------------------------------------------------------------------ */

static event_t *g_ev;                        /* as shown: the newest first */
static int g_ev_n;
static WIN32_FILE_ATTRIBUTE_DATA g_ev_file;  /* the file as it was at the last reading */

static int events_path(char *t, size_t n, int file)
{
    char dir[MAX_PATH * 2];
    return data_dir(dir, sizeof dir, 0) && snprintf(t, n, file ? "%s\\events.csv" : "%s", dir) < (int)n;
}

static void events_refresh(void)
{
    char path[MAX_PATH * 2 + 16];
    if (g_ev_reading) return;
    memset(&g_ev_file, 0, sizeof g_ev_file);
    if (events_path(path, sizeof path, 1) && !GetFileAttributesExA(path, GetFileExInfoStandard, &g_ev_file)) memset(&g_ev_file, 0, sizeof g_ev_file);
    g_ev_reading = task_add(task_new(T_READ));
    if (!g_ev_reading) set_text(hEvState, "The event log could not be read: not enough memory.");
}

/* While the page is shown: has any program added a line? */
static void events_tick(void)
{
    char path[MAX_PATH * 2 + 16];
    WIN32_FILE_ATTRIBUTE_DATA a = { 0 };
    if (g_page != PG_EVENTS || g_in_tray || IsIconic(g_hwnd) || g_ev_reading || !events_path(path, sizeof path, 1)) return;
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &a)) memset(&a, 0, sizeof a);
    if (a.nFileSizeLow != g_ev_file.nFileSizeLow || CompareFileTime(&a.ftLastWriteTime, &g_ev_file.ftLastWriteTime)) events_refresh();
}

static void events_insert(int row, const event_t *e)
{
    char t[40];
    time_t at = (time_t)e->utc;
    const struct tm *g = gmtime(&at);
    if (g) snprintf(t, sizeof t, "%04d-%02d-%02d %02d:%02d:%02d", g->tm_year + 1900, g->tm_mon + 1, g->tm_mday, g->tm_hour, g->tm_min, g->tm_sec);
    else snprintf(t, sizeof t, "?");
    LVITEMA it = { .mask = LVIF_TEXT, .iItem = row, .pszText = t };
    SendMessageA(hEvList, LVM_INSERTITEMA, 0, (LPARAM)&it);
    it.iSubItem = 1; it.pszText = (char *)e->source;
    SendMessageA(hEvList, LVM_SETITEMTEXTA, row, (LPARAM)&it);
    it.iSubItem = 2; it.pszText = (char *)e->text;
    SendMessageA(hEvList, LVM_SETITEMTEXTA, row, (LPARAM)&it);
}

/* The last column takes the room that is left, or what the longest text needs. */
static void events_columns(void)
{
    RECT r;
    GetClientRect(hEvList, &r);
    int rest = r.right;
    for (int i = 0; i < 2; i++) rest -= (int)SendMessageA(hEvList, LVM_GETCOLUMNWIDTH, i, 0);
    SendMessageA(hEvList, LVM_SETCOLUMNWIDTH, 2, LVSCW_AUTOSIZE);
    if ((int)SendMessageA(hEvList, LVM_GETCOLUMNWIDTH, 2, 0) < rest) SendMessageA(hEvList, LVM_SETCOLUMNWIDTH, 2, rest);
}

/* The new list: only what was added is put in, so the selection and the place in the list stay. */
static void events_show(task_t *t)
{
    char s[80];
    g_ev_reading = 0;
    if (t->n < 0) {
        set_text(hEvState, t->n == -2 ? "The event log cannot be read. May this user read its folder?" : "Not enough memory for the event log.");
        return;
    }
    for (int a = 0, b = t->n - 1; a < b; a++, b--) { event_t e = t->ev[a]; t->ev[a] = t->ev[b]; t->ev[b] = e; }
    int add = !g_ev_n ? t->n : t->n > g_ev_n ? t->n - g_ev_n : 0;     /* what stays must be the end of the old list or all of it */
    for (; add < t->n; add++) {
        int same = t->n - add < g_ev_n ? t->n - add : g_ev_n;
        if (!memcmp(&t->ev[add], g_ev, (size_t)same * sizeof *g_ev)) break;
    }
    SendMessageA(hEvList, WM_SETREDRAW, FALSE, 0);
    if (add == t->n) SendMessageA(hEvList, LVM_DELETEALLITEMS, 0, 0);
    for (int i = add - 1; i >= 0; i--) events_insert(0, &t->ev[i]);
    if (add == t->n && !g_ev_n && t->n) SendMessageA(hEvList, LVM_ENSUREVISIBLE, 0, FALSE);
    for (int i = (int)SendMessageA(hEvList, LVM_GETITEMCOUNT, 0, 0) - 1; i >= t->n; i--) SendMessageA(hEvList, LVM_DELETEITEM, i, 0);
    if (add || t->n != g_ev_n) events_columns();
    SendMessageA(hEvList, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(hEvList, NULL, TRUE);
    free(g_ev);
    g_ev = t->ev;
    g_ev_n = t->n;
    t->ev = NULL;
    if (!g_ev_n) snprintf(s, sizeof s, "No events yet.");
    else if (g_ev_n >= EV_SHOWN) snprintf(s, sizeof s, "The newest %d events", EV_SHOWN);
    else snprintf(s, sizeof s, "%d event%s", g_ev_n, g_ev_n == 1 ? "" : "s");
    if (!g_ev_exporting) set_text(hEvState, s);
}

/* Export...: the whole log, not only what the list shows. */
static void events_export_ask(void)
{
    char path[MAX_PATH] = "lbe-mini-gpsdo-control-events.csv";
    OPENFILENAMEA o = { .lStructSize = sizeof o };
    o.hwndOwner = g_hwnd;
    o.lpstrFilter = "CSV files (*.csv)\0*.csv\0All files\0*.*\0";
    o.lpstrFile = path;
    o.nMaxFile = sizeof path;
    o.lpstrDefExt = "csv";
    o.lpstrTitle = "Export the event log as CSV";
    o.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY | OFN_OVERWRITEPROMPT;
    if (!GetSaveFileNameA(&o)) return;
    char log[MAX_PATH * 2 + 16], full[MAX_PATH * 2 + 16], to[MAX_PATH * 2 + 16];          /* never over the log itself */
    for (int i = 0; i < 2; i++) {
        if (!events_path(log, sizeof log, 0) || strlen(log) + 16 > sizeof log) break;
        strcat(log, i ? "\\events-1.csv" : "\\events.csv");       /* the second one: its older part */
        if (GetFullPathNameA(log, sizeof full, full, NULL) && GetFullPathNameA(path, sizeof to, to, NULL) && !_stricmp(full, to)) {
            set_text(hEvState, "That is the event log itself. Choose another file.");
            return;
        }
    }
    task_t *t = task_new(T_EXPORT);
    if (t) snprintf(t->path, sizeof t->path, "%s", path);
    g_ev_exporting = task_add(t);
    set_text(hEvState, g_ev_exporting ? "Writing the file..." : "Not enough memory for the event log.");
    EnableWindow(hEvExport, !g_ev_exporting);
}

static void events_exported(const task_t *t)
{
    char s[MAX_PATH + 100];
    g_ev_exporting = 0;
    EnableWindow(hEvExport, TRUE);
    if (t->n > 0) snprintf(s, sizeof s, "%d event%s written to %s", t->n, t->n == 1 ? "" : "s", t->path);
    else if (!t->n) snprintf(s, sizeof s, "No events yet. No file was written.");
    else if (t->n == -3) snprintf(s, sizeof s, "Cannot write %s.", t->path);
    else snprintf(s, sizeof s, t->n == -2 ? "The event log cannot be read. May this user read its folder?" : "Not enough memory for the event log.");
    set_text(hEvState, s);
}

static void events_folder(void)
{
    char dir[MAX_PATH * 2 + 16];
    if (!events_path(dir, sizeof dir, 0) || GetFileAttributesA(dir) == INVALID_FILE_ATTRIBUTES)
        set_text(hEvState, "There is no folder yet: it is made with the first event.");
    else if ((INT_PTR)ShellExecuteA(g_hwnd, "open", dir, NULL, NULL, SW_SHOWNORMAL) <= 32)
        set_text(hEvState, "The folder could not be opened.");
}

/* The header is drawn here in the dark themes; Windows has no colours of its own for it that fit them. */
static LRESULT CALLBACK events_sub(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref)
{
    (void)id; (void)ref;
    const NMHDR *n = (const NMHDR *)l;
    if (m == WM_NOTIFY && g_dark && n->code == NM_CUSTOMDRAW && n->hwndFrom == (HWND)SendMessageA(h, LVM_GETHEADER, 0, 0)) {
        const NMCUSTOMDRAW *cd = (const NMCUSTOMDRAW *)l;
        if (cd->dwDrawStage == CDDS_PREPAINT) {
            RECT all;
            GetClientRect(n->hwndFrom, &all);
            fill_dc(cd->hdc, all.left, all.top, all.right, all.bottom, dk(RGB(56, 56, 56)));
            return CDRF_NOTIFYITEMDRAW;
        }
        if (cd->dwDrawStage != CDDS_ITEMPREPAINT) return CDRF_DODEFAULT;
        char t[40] = "";
        HDITEMA it = { .mask = HDI_TEXT, .pszText = t, .cchTextMax = sizeof t };
        SendMessageA(n->hwndFrom, HDM_GETITEMA, cd->dwItemSpec, (LPARAM)&it);
        RECT r = cd->rc;
        fill_dc(cd->hdc, r.left, r.top, r.right, r.bottom, dk(RGB(56, 56, 56)));
        fill_dc(cd->hdc, r.right - 1, r.top + S(3), r.right, r.bottom - S(3), D_BORDER);
        r.left += S(4);
        SetBkMode(cd->hdc, TRANSPARENT);
        SetTextColor(cd->hdc, D_TEXT);
        DrawTextA(cd->hdc, t, -1, &r, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        return CDRF_SKIPDEFAULT;
    }
    return DefSubclassProc(h, m, w, l);
}

/* From theme_apply(): the list's own colours. */
static void events_theme(void)
{
    COLORREF bk = g_dark ? D_EDIT : GetSysColor(COLOR_WINDOW);
    SetWindowTheme(hEvList, g_dark ? L"DarkMode_Explorer" : L"Explorer", NULL);
    SendMessageA(hEvList, LVM_SETBKCOLOR, 0, bk);
    SendMessageA(hEvList, LVM_SETTEXTBKCOLOR, 0, bk);
    SendMessageA(hEvList, LVM_SETTEXTCOLOR, 0, g_dark ? D_TEXT : GetSysColor(COLOR_WINDOWTEXT));
}

/* ------------------------------------------------------------------ */
/* The controls                                                         */
/* ------------------------------------------------------------------ */

static void num_create(int i)
{
    char t[16];
    if (g_num[i].before) g_num[i].lbl = mk(0, "STATIC", g_num[i].before, 0, 0, NULL);
    g_num[i].box = mk(WS_EX_CLIENTEDGE, "EDIT", "", ES_NUMBER | ES_AUTOHSCROLL | WS_TABSTOP, ID_NUM + i, NULL);
    g_num[i].end = mk(0, "STATIC", g_num[i].after, 0, 0, NULL);
    SendMessageA(g_num[i].box, EM_LIMITTEXT, (WPARAM)snprintf(t, sizeof t, "%d", g_num[i].hi), 0);
}

static void alerts_create(void)
{
    static const char *const heads[4] = { "What is reported", "Still running", "Reports", "Output off after a long loss of lock" };
    static const char *const formats[] = { "Automatic", "JSON", "Text for ntfy" }, *const kinds[] = { "Off", "Every week", "Every month" };
    INITCOMMONCONTROLSEX icc = { sizeof icc, ICC_LISTVIEW_CLASSES };
    InitCommonControlsEx(&icc);
    hFormatLbl = mk(0, "STATIC", "Message format", 0, 0, NULL);
    hFormat    = mk(0, "COMBOBOX", "", CBS_DROPDOWNLIST | WS_TABSTOP, ID_AL_FORMAT, NULL);
    for (int i = 0; i < 3; i++) SendMessageA(hFormat, CB_ADDSTRING, 0, (LPARAM)formats[i]);
    hAlHead[0] = mk(0, "STATIC", heads[0], 0, 0, hFontBold);
    hAlAlways  = mk(0, "STATIC", "GPS signal, GPS fix and PLL lock are always reported. 0 switches one of the limits off.", 0, 0, hFontSmall);
    for (int i = N_HOLD; i <= N_HOLDOVER; i++) num_create(i);
    hAlHead[1] = mk(0, "STATIC", heads[1], 0, 0, hFontBold);
    hBeat      = mk(0, "BUTTON", "Send a message every", BS_AUTOCHECKBOX | WS_TABSTOP, ID_AL_BEAT, NULL);
    hBeatEnd   = mk(0, "STATIC", "Hours between the messages", 0, 0, NULL);       /* without size: the box's name for a screen reader */
    num_create(N_BEAT);
    hAlHead[2] = mk(0, "STATIC", heads[2], 0, 0, hFontBold);
    hReportLbl = mk(0, "STATIC", "Reports", 0, 0, NULL);                          /* the same, for the list */
    hReport    = mk(0, "COMBOBOX", "", CBS_DROPDOWNLIST | WS_TABSTOP, ID_AL_REPORT, NULL);
    for (int i = 0; i < 3; i++) SendMessageA(hReport, CB_ADDSTRING, 0, (LPARAM)kinds[i]);
    hReportSend = mk(0, "BUTTON", "Send the main figures as a message", BS_AUTOCHECKBOX | WS_TABSTOP, ID_AL_REPORT_SEND, NULL);
    hReportNow  = mk(0, "BUTTON", "Report now...", BS_PUSHBUTTON | WS_TABSTOP, ID_AL_REPORT_NOW, NULL);
    hAlHead[3] = mk(0, "STATIC", heads[3], 0, 0, hFontBold);
    hOff       = mk(0, "BUTTON", "Switch the output off when the PLL has had no lock for", BS_AUTOCHECKBOX | WS_TABSTOP, ID_AL_OFF, NULL);
    hOffEnd    = mk(0, "STATIC", "Minutes without lock", 0, 0, NULL);             /* the same */
    num_create(N_OFF);
    hOffNote   = mk(0, "STATIC", "The output stays off until you switch it on again.", 0, 0, hFontSmall);
    hAlState   = mk(0, "STATIC", "", SS_NOPREFIX, 0, NULL);
    hAlNote    = mk(0, "STATIC",
                    "The command runs without a window and without waiting; GPSDO_ALERT holds the alert and GPSDO_RAISED is 1 for an "
                    "alert, 0 for a recovery and other messages. Give files a full path. The webhook gets a JSON post with \"text\" and "
                    "\"content\", which Slack, Discord, Mattermost and Home Assistant accept, or plain text with a title for an ntfy "
                    "topic; Automatic chooses by the address. A report is a text file in the folder of the event log.", 0, 0, hFontSmall);

    hEvRefresh = mk(0, "BUTTON", "Refresh", BS_PUSHBUTTON | WS_TABSTOP, ID_EV_REFRESH, NULL);
    hEvExport  = mk(0, "BUTTON", "Export...", BS_PUSHBUTTON | WS_TABSTOP, ID_EV_EXPORT, NULL);
    hEvFolder  = mk(0, "BUTTON", "Open folder", BS_PUSHBUTTON | WS_TABSTOP, ID_EV_FOLDER, NULL);
    hEvState   = mk(0, "STATIC", "", SS_NOPREFIX | SS_ENDELLIPSIS, 0, NULL);
    hEvLbl     = mk(0, "STATIC", "Events", 0, 0, NULL);                           /* without size: the list's name for a screen reader */
    hEvList    = mk(WS_EX_CLIENTEDGE, "SysListView32", "Events", LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_NOSORTHEADER | WS_TABSTOP, ID_EV_LIST, NULL);
    SendMessageA(hEvList, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
    static const struct { const char *name; int w; } cols[] = { { "Time (UTC)", 136 }, { "Source", 80 }, { "Event", 300 } };
    for (int i = 0; i < 3; i++) {
        LVCOLUMNA c = { .mask = LVCF_TEXT | LVCF_WIDTH, .cx = S(cols[i].w), .pszText = (char *)cols[i].name };
        SendMessageA(hEvList, LVM_INSERTCOLUMNA, i, (LPARAM)&c);
    }
    SetWindowSubclass(hEvList, events_sub, 7, 0);

    hSwLbl    = mk(0, "STATIC", "Device", 0, 0, NULL);
    hReadOnly = mk(0, "BUTTON", "Read-only", BS_AUTOCHECKBOX | WS_TABSTOP, ID_SET_READONLY, NULL);
    hRoNote   = mk(0, "STATIC", "No change of frequency, output, drive or registers can be made from this app.", 0, 0, hFontSmall);
    hHidePos  = mk(0, "BUTTON", "Hide the position", BS_AUTOCHECKBOX | WS_TABSTOP, ID_SET_HIDE, NULL);
    num_create(N_READY);
    hSwState  = mk(0, "STATIC", "", SS_NOPREFIX, 0, hFontSmall);
}

/* The width of a control's one-line text. */
static int text_width(HWND h)
{
    char t[200];
    win_text(h, t, sizeof t);
    HDC dc = GetDC(h);
    HGDIOBJ old = SelectObject(dc, (HFONT)SendMessageA(h, WM_GETFONT, 0, 0));
    SIZE z = { 0, 0 };
    GetTextExtentPoint32A(dc, t, (int)strlen(t), &z);
    SelectObject(dc, old);
    ReleaseDC(h, dc);
    return z.cx;
}

/* These place one part of a row and return where the next one begins, so that nothing is cut at any scale. */
static int put_text(HWND h, int x, int y) { int w = text_width(h) + S(2); place(h, x, y + S(4), w, S(20)); return x + w + S(6); }
static int put_check(HWND h, int x, int y) { int w = text_width(h) + S(26); place(h, x, y + S(1), w, S(22)); return x + w; }
static int put_num(int i, int x, int y)
{
    if (g_num[i].lbl) x = put_text(g_num[i].lbl, x, y);
    place(g_num[i].box, x, y, S(48), S(24));
    return put_text(g_num[i].end, x + S(54), y);
}

static void alerts_layout(int x, int y, int cw, int bottom)
{
    int tight = bottom - y < S(590);                 /* a short window: closer rows, so the note fits */
    int lx = x + S(110), fw = cw - S(110) > S(520) ? S(520) : cw - S(110), r = tight ? S(27) : S(30), gap = tight ? S(4) : S(12);
    place(hAutoHead[2], x, y, cw, S(20)); y += S(24);
    place(hEvLog, lx, y, fw, S(22)); y += r;
    place(hRunLbl2, x, y + S(4), S(106), S(20));
    place(hRunCmd, lx, y, fw, S(24)); y += r;
    place(hHookLbl, x, y + S(4), S(106), S(20));
    place(hHook, lx, y, fw - S(88), S(24));
    place(hHookTest, lx + fw - S(80), y - S(1), S(80), S(26)); y += r;
    place(hFormatLbl, x, y + S(4), S(106), S(20));
    place(hFormat, lx, y, S(130), S(200));
    place(hActState, lx + S(140), y + S(5), cw - S(250), S(20)); y += r + gap;

    place(hAlHead[0], x, y, cw, S(20)); y += S(22);
    place(hAlAlways, x + S(14), y, cw - S(14), S(16)); y += S(20);
    int half = cw / 2 < S(290) ? cw / 2 : S(290);
    put_num(N_HOLD, x + S(14), y);
    put_num(N_SATS, x + half, y); y += r;
    put_num(N_CNO, x + S(14), y);
    put_num(N_HOLDOVER, x + half, y); y += r + gap;

    place(hAlHead[1], x, y, cw, S(20)); y += S(22);
    place(hBeatEnd, x, y, 0, 0);
    put_num(N_BEAT, put_check(hBeat, x + S(14), y) + S(4), y); y += r + gap;

    place(hAlHead[2], x, y, cw, S(20)); y += S(22);
    place(hReportLbl, x, y, 0, 0);
    place(hReport, x + S(14), y, S(110), S(200));
    place(hReportNow, put_check(hReportSend, x + S(138), y) + S(10), y - S(1), S(110), S(26)); y += r + gap;

    place(hAlHead[3], x, y, cw, S(20)); y += S(22);
    place(hOffEnd, x, y, 0, 0);
    put_num(N_OFF, put_check(hOff, x + S(14), y) + S(4), y); y += S(26);
    place(hOffNote, x + S(14), y, cw - S(14), S(16)); y += S(18) + gap;

    place(hAlState, x, y, cw, S(20)); y += S(22);
    place(hAlNote, x, y, cw > S(720) ? S(720) : cw, bottom - y > S(28) ? bottom - y : S(28));
}

static void events_layout(int x, int y, int cw, int bottom)
{
    place(hEvRefresh, x, y, S(90), S(26));
    place(hEvExport, x + S(98), y, S(90), S(26));
    place(hEvFolder, x + S(196), y, S(100), S(26));
    place(hEvState, x + S(308), y + S(5), cw - S(308), S(20));
    place(hEvLbl, x, y, 0, 0);
    place(hEvList, x, y + S(34), cw, bottom - y - S(34));
    events_columns();
}

/* The rows of the Settings page that are this file's; returns the y after them. */
static int switches_layout(int x, int y, int cw)
{
    int lx = x + S(110);
    place(hSwLbl, x, y + S(3), S(100), S(20));
    place(hReadOnly, lx, y + S(1), S(100), S(22));
    place(hRoNote, lx + S(104), y + S(5), cw - S(214), S(16));
    place(hHidePos, lx, y + S(29), S(160), S(22));
    int after = put_num(N_READY, lx, y + S(58));
    place(hSwState, after + S(8), y + S(63), x + cw - after - S(8) > S(40) ? x + cw - after - S(8) : S(40), S(16));
    return y + S(100);
}

/* ------------------------------------------------------------------ */
/* What the main window passes on                                       */
/* ------------------------------------------------------------------ */

/* 1 = the command was for this file. */
static int alerts_command(int id, int code)
{
    if (id == IDOK) { alerts_commit(); return 1; }             /* Enter in a box */
    if (id >= ID_NUM && id < ID_NUM + N_COUNT) {
        if (code == EN_KILLFOCUS) num_edited(id - ID_NUM);
        return 1;
    }
    switch (id) {
    case ID_AL_FORMAT:
        if (code != CBN_SELCHANGE) break;
        g_act.format = (int)SendMessageA(hFormat, CB_GETCURSEL, 0, 0);
        keep_number("HookFormat", g_act.format, hAlState);
        break;
    case ID_AL_BEAT:
        num_edited(N_BEAT);
        alerts_apply();
        keep_number("Heartbeat", g_beat_hours, hAlState);
        break;
    case ID_AL_REPORT:
        if (code != CBN_SELCHANGE) break;
        alerts_apply();
        keep_number("Report", g_report_kind, hAlState);
        break;
    case ID_AL_REPORT_SEND:
        keep_number("ReportSend", checked(hReportSend), hAlState);
        if (checked(hReportSend) && !g_act.webhook[0]) set_text(hAlState, "The figures go to the webhook: type its address above.");
        break;
    case ID_AL_REPORT_NOW: report_now(); break;
    case ID_AL_OFF:
        num_edited(N_OFF);
        alerts_apply();
        keep_number("LockOff", checked(hOff), hAlState);
        break;
    case ID_EV_REFRESH: events_refresh(); break;
    case ID_EV_EXPORT: events_export_ask(); break;
    case ID_EV_FOLDER: events_folder(); break;
    case ID_SET_READONLY:
        InterlockedExchange(&g_read_only, checked(hReadOnly));
        keep_number("ReadOnly", checked(hReadOnly), hSwState);
        alerts_conn();
        break;
    case ID_SET_HIDE:
        keep_number("HidePosition", checked(hHidePos), hSwState);
        if (g_hide_pos == (checked(hHidePos) || hidden_theirs())) break;        /* its owner hides it all the same */
        g_hide_pos = !g_hide_pos;
        hide_apply();
        if (!g_hide_pos) break;
        term_catch_up();
        term_text(TK_DIM, "The position is hidden from now on. Text that is already in this pane can still contain it; clear empties the pane.\n");
        if (prints_there()) { g_hide_stopped = 1; InterlockedExchange(&g_stop, 1); }
        break;
    default: return 0;
    }
    return 1;
}

/* 1 = the message was for this file. */
static int alerts_message(UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_TIMER && w == ALERTS_TIMER) { job_watch(); if (g_was_via) alert_connection(); beat_tick(); period_tick(); events_tick(); return 1; }
    if (m == WM_APP_NEWS) {                                    /* the output was switched off, or could not be */
        char line[320];
        alert_text(line, sizeof line, "ALERT", (const char *)l);
        free((void *)l);
        alert_show(1, line);
        return 1;
    }
    if (m == WM_APP_TASK) {
        task_t *t = (task_t *)l;
        if (t->what == T_READ) events_show(t);
        else if (t->what == T_EXPORT) events_exported(t);
        else if (t->what == T_PERIOD) period_done(t);
        else if (t->what == T_REPORT) report_done(t);
        task_free(t);
        return 1;
    }
    return 0;
}
