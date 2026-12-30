/*
 * pages-tests.c - the antenna test (Satellites), the position survey (Position) and the self-test (About)
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../license.txt)
 *
 * Part of lbe-mini-gpsdo-control.c, which #includes it before on_command(): NOT compiled on its own.
 *
 * The antenna test and the survey take the data the app receives anyway (tests_report(), called by the worker for
 * every report, its own device's or another owner's), so graphs, alerts and servers go on. Their files are read and written on a thread of their own.
 */

static HWND hAntHead, hAntNameLbl, hAntName, hAntSecLbl, hAntSec, hAntState, hAntCols, hAntList, hAntDel;
static HWND hSurHead, hSurHoursLbl, hSurHours, hSurvey, hSurUse, hSurState;

/* ------------------------------------------------------------------ */
/* What the worker collects                                             */
/* ------------------------------------------------------------------ */

typedef struct {
    int       on, seconds, n;
    ULONGLONG start;
    DWORD     last, seen;
    double    four, used, tracked;                 /* sums over n samples */
} ant_run_t;
typedef struct { int on; long long seconds; ULONGLONG start; survey_t s; } sur_run_t;
typedef struct { ready_t ready; uint32_t tacc; int leap_on; leap_t leap; } live_t;       /* for Home; also while a command pauses the display */

static ant_run_t g_ant;                            /* these three under g_cs */
static sur_run_t g_sur;
static live_t    g_live;
static clock_check_t g_clock;                      /* has a lock of its own */

static void tests_report(const gpsstate_t *g, const ready_t *theirs)
{
    DWORD now = GetTickCount();
    clock_check_feed(&g_clock, g);
    EnterCriticalSection(&g_cs);
    if (theirs) g_live.ready = *theirs;
    else own_ready(&g_live.ready);
    g_live.tacc = tacc_known(g) ? g->tacc_ns : 0;
    g_live.leap_on = leap_state(g, &g_live.leap);
    if (g_sur.on) survey_add(&g_sur.s, g);
    /* one sample a second, as "antenna" takes them */
    if (g_ant.on && now - g_ant.last >= 1000 && g->nsat && g->sat_tick != g_ant.seen && now - g->sat_tick < LOG_STALE_MS) {
        g_ant.last = now;
        g_ant.seen = g->sat_tick;
        g_ant.four += strongest_four(g);
        g_ant.used += g->sats_used;
        g_ant.tracked += g->nsat;
        g_ant.n++;
    }
    LeaveCriticalSection(&g_cs);
}

/* ------------------------------------------------------------------ */
/* Antenna test                                                         */
/* ------------------------------------------------------------------ */

#define ANT_SEC_MIN 10
#define ANT_SEC_MAX 3600

typedef struct {                                   /* one piece of work on antenna.csv, and what came of it */
    enum { ANT_READ, ANT_SAVE, ANT_DELETE } what;
    char   name[124], utc[24];
    int    seconds, number;
    double four, used, received;
    ant_t *list;
    int    n, bad, failed;                         /* failed: what was asked; why says why. The list is read afterwards in any case */
    char   why[1400], list_why[1400];
} ant_work_t;

static ant_t *g_ants;                              /* the saved tests, oldest first, as the file has them */
static int   *g_ant_order;                         /* best first */
static int    g_ants_n, g_ant_busy, g_ant_again;
static ant_work_t g_ant_next;                      /* a result that waits: one change of the file at a time */
static int    g_ant_waits;
static char   g_ant_name[124];                     /* of the test that runs */

static DWORD WINAPI ant_thread(LPVOID arg)
{
    ant_work_t *a = arg;
    if (a->what == ANT_SAVE) a->failed = ant_save(a->name, a->seconds, a->four, a->used, a->received, a->why, sizeof a->why) != 0;
    if (a->what == ANT_DELETE) a->failed = ant_delete(a->number, a->utc, NULL, a->why, sizeof a->why) != 0;
    a->n = ant_load(&a->list, &a->bad, a->list_why, sizeof a->list_why);
    if (!PostMessageA(g_hwnd, WM_APP_ANT, 0, (LPARAM)a)) { free(a->list); free(a); }
    return 0;
}

static int ant_start_work(ant_work_t w)
{
    ant_work_t *a = malloc(sizeof *a);
    if (!a) return 0;
    *a = w;
    g_ant_busy = 1;
    EnableWindow(hAntDel, FALSE);
    HANDLE th = CreateThread(NULL, 0, ant_thread, a, 0, NULL);
    if (th) { CloseHandle(th); return 1; }
    g_ant_busy = 0;
    free(a);
    return 0;
}

static void ant_say(const char *s) { set_text(hAntState, s); }

static int ant_chosen(void)                        /* the index in g_ants, or -1 */
{
    int i = (int)SendMessageA(hAntList, LB_GETCURSEL, 0, 0);
    return i >= 0 && i < g_ants_n && g_ant_order ? g_ant_order[i] : -1;
}

static void ant_fill(void)
{
    char t[400], diff[16];
    int *o = realloc(g_ant_order, (size_t)(g_ants_n + 1) * sizeof *o);
    SendMessageA(hAntList, LB_RESETCONTENT, 0, 0);
    if (!o) { g_ants_n = 0; return; }
    g_ant_order = o;
    for (int i = 0; i < g_ants_n; i++) {           /* best first; equal ones in the order they were made */
        int k = i;
        for (; k > 0 && ant_better(&g_ants[i], &g_ants[o[k - 1]]); k--) o[k] = o[k - 1];
        o[k] = i;
    }
    SendMessageA(hAntList, WM_SETREDRAW, FALSE, 0);
    for (int i = 0; i < g_ants_n; i++) {
        const ant_t *a = &g_ants[o[i]];
        double d = a->four - g_ants[o[0]].four;
        snprintf(diff, sizeof diff, i ? "%+.1f" : "best", fabs(d) < 0.05 ? 0.0 : d);
        snprintf(t, sizeof t, "%7s  %6.1f  %4.1f  %8.1f  %5d s  %.10s %.5s  %s", diff, a->four, a->used, a->received, a->seconds, a->utc, a->utc + 11, a->name);
        SendMessageA(hAntList, LB_ADDSTRING, 0, (LPARAM)t);
    }
    SendMessageA(hAntList, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(hAntList, NULL, TRUE);
}

static void ant_done(ant_work_t *a)                /* back on the window's thread */
{
    char t[1800], keep[24] = "";
    int at = ant_chosen();
    if (at >= 0) snprintf(keep, sizeof keep, "%s", g_ants[at].utc);
    g_ant_busy = 0;
    free(g_ants);
    g_ants = a->list;
    g_ants_n = a->n > 0 ? a->n : 0;
    ant_fill();
    for (int i = 0; i < g_ants_n; i++) if (!strcmp(g_ants[g_ant_order[i]].utc, keep)) SendMessageA(hAntList, LB_SETCURSEL, i, 0);
    EnableWindow(hAntDel, ant_chosen() >= 0);
    int running;
    EnterCriticalSection(&g_cs);
    running = g_ant.on;
    LeaveCriticalSection(&g_cs);
    t[0] = 0;
    if (a->failed) snprintf(t, sizeof t, a->what == ANT_SAVE ? "The result was not saved: %s." : "Nothing was deleted: %s.", a->why);
    else if (a->n < 0) snprintf(t, sizeof t, "The saved tests cannot be listed: %s.", a->list_why);
    else if (a->what == ANT_SAVE) {
        double best = g_ants_n ? g_ants[g_ant_order[0]].four : a->four;
        snprintf(t, sizeof t, "Result over %d s: strongest four %.1f dBHz, %.1f satellites used, %.1f received. Saved; %+.1f dBHz to the best.",
                 a->seconds, a->four, a->used, a->received, fabs(a->four - best) < 0.05 ? 0.0 : a->four - best);
    } else if (a->what == ANT_DELETE) snprintf(t, sizeof t, "Deleted: %s.", a->name);
    else if (a->bad) snprintf(t, sizeof t, "%d line%s of antenna.csv not understood and left out.", a->bad, a->bad == 1 ? " was" : "s were");
    else if (!g_ants_n) {
        char now[8];
        win_text(hAntState, now, sizeof now);
        if (!now[0]) snprintf(t, sizeof t, "No test is saved yet. Leave the antenna still during a test; a test with a name is saved.");
    }
    if (t[0] && (!running || a->failed)) ant_say(t);
    free(a);
    if (g_ant_waits) {                             /* the list is read behind it */
        g_ant_waits = g_ant_again = 0;
        if (!ant_start_work(g_ant_next)) ant_say("The result was not saved: not enough memory.");
    }
    if (g_ant_again) { g_ant_again = 0; ant_start_work((ant_work_t){ .what = ANT_READ }); }
}

static void ant_read(void)
{
    if (g_ant_busy) g_ant_again = 1;
    else ant_start_work((ant_work_t){ .what = ANT_READ });
}

/* Ends the test. why: it was cut off, and is not saved; NULL = the result counts, also after Stop. */
static void ant_finish(const char *why)
{
    ant_run_t r;
    char t[300];
    EnterCriticalSection(&g_cs);
    r = g_ant;
    g_ant.on = 0;
    LeaveCriticalSection(&g_cs);
    SetWindowTextA(hAntenna, "Start test");
    EnableWindow(hAntenna, g_ui.connected);
    EnableWindow(hAntName, TRUE);
    EnableWindow(hAntSec, TRUE);
    if (!r.on) return;
    if (why) { ant_say(why); return; }
    if (r.n < 5) {
        snprintf(t, sizeof t, "Not enough satellite data for a result (%d sample%s). Nothing was saved.", r.n, r.n == 1 ? "" : "s");
        ant_say(t);
        return;
    }
    ant_work_t w = { .what = ANT_SAVE, .seconds = (int)((GetTickCount64() - r.start + 500) / 1000), .four = r.four / r.n, .used = r.used / r.n, .received = r.tracked / r.n };
    snprintf(t, sizeof t, "Result over %d s: strongest four %.1f dBHz, %.1f satellites used, %.1f received.%s", w.seconds, w.four, w.used, w.received,
             g_ant_name[0] ? "" : " Not saved: the test had no name.");
    ant_say(t);
    snprintf(w.name, sizeof w.name, "%s", g_ant_name);
    if (g_ant_name[0] && g_ant_busy) { g_ant_next = w; g_ant_waits = 1; }
    else if (g_ant_name[0] && !ant_start_work(w)) ant_say("The result was not saved: not enough memory.");
}

static void ant_switch(void)                       /* the button: Start test, Stop test */
{
    char t[300], name[400], sec[16], *end;
    int on;
    EnterCriticalSection(&g_cs);
    on = g_ant.on;
    LeaveCriticalSection(&g_cs);
    if (on) { ant_finish(NULL); return; }
    int fits = win_text(hAntName, name, sizeof name);
    char *p = name + strspn(name, " ");
    for (char *e = p + strlen(p); e > p && e[-1] == ' '; ) *--e = 0;
    const char *bad = !*p ? NULL : !fits ? "the name is too long (40 characters at most)" : ant_name_problem(p);
    if (bad) { snprintf(t, sizeof t, "The test was not started: %s.", bad); ant_say(t); SetFocus(hAntName); return; }
    win_text(hAntSec, sec, sizeof sec);
    long s = strtol(sec, &end, 10);
    if (!*sec || *end || s < ANT_SEC_MIN || s > ANT_SEC_MAX) {
        snprintf(t, sizeof t, "The test was not started: the length takes %d to %d seconds.", ANT_SEC_MIN, ANT_SEC_MAX);
        ant_say(t);
        SetFocus(hAntSec);
        return;
    }
    if (!g_ui.connected) { ant_say("The test was not started: no device is connected."); return; }
    if (g_ant_waits) { ant_say("The test was not started: the last result is still being saved."); return; }
    snprintf(g_ant_name, sizeof g_ant_name, "%s", p);
    EnterCriticalSection(&g_cs);
    memset(&g_ant, 0, sizeof g_ant);
    g_ant.on = 1;
    g_ant.seconds = (int)s;
    g_ant.start = GetTickCount64();
    LeaveCriticalSection(&g_cs);
    SetWindowTextA(hAntenna, "Stop test");
    EnableWindow(hAntName, FALSE);
    EnableWindow(hAntSec, FALSE);
    ant_say("The test has begun. Leave the antenna still.");
}

static void ant_tick(void)
{
    ant_run_t r;
    char t[200];
    EnterCriticalSection(&g_cs);
    r = g_ant;
    LeaveCriticalSection(&g_cs);
    if (!r.on) return;
    int s = (int)((GetTickCount64() - r.start) / 1000);
    if (!g_ui.connected) { ant_finish("The device was disconnected: the test was stopped, and nothing was saved."); return; }
    if (s >= r.seconds) { ant_finish(NULL); return; }
    if (r.n) snprintf(t, sizeof t, "%d of %d s: strongest four %.1f dBHz, %.1f satellites used so far", s, r.seconds, r.four / r.n, r.used / r.n);
    else snprintf(t, sizeof t, "%d of %d s: waiting for satellite data", s, r.seconds);
    ant_say(t);
}

static void ant_remove(void)
{
    char t[300];
    int i = ant_chosen();
    if (i < 0 || g_ant_busy) return;
    const ant_t *a = &g_ants[i];
    snprintf(t, sizeof t, "Delete the antenna test \"%s\" of %.10s %.5s UTC?\n\nThis cannot be undone.", a->name, a->utc, a->utc + 11);
    ant_work_t w = { .what = ANT_DELETE, .number = i + 1 };
    memcpy(w.utc, a->utc, sizeof w.utc);
    memcpy(w.name, a->name, sizeof w.name);
    if (MessageBoxA(g_hwnd, t, "Antenna test", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return;
    if (g_ant_busy) ant_say("Nothing was deleted: the list was being read again. Please repeat it.");
    else if (!ant_start_work(w)) ant_say("Nothing was deleted: not enough memory.");
}

static int ant_place(int x, int bottom, int w)
{
    int list = S(66), h = S(34) + S(22) + S(18) + list, y = bottom - h;
    place(hAntHead, x, y + S(12), S(84), S(18));
    place(hAntNameLbl, x + S(88), y + S(12), S(38), S(18));
    place(hAntName, x + S(128), y + S(8), S(180), S(24));
    place(hAntSecLbl, x + S(320), y + S(12), S(66), S(18));
    place(hAntSec, x + S(388), y + S(8), S(48), S(24));
    place(hAntenna, x + S(446), y + S(7), S(90), S(26));
    place(hAntDel, x + S(542), y + S(7), S(80), S(26));
    place(hAntState, x, y + S(37), w, S(18));
    place(hAntCols, x + S(3), y + S(56), w - S(3), S(17));
    place(hAntList, x, y + S(74), w, list);
    return h;
}

/* ------------------------------------------------------------------ */
/* Position survey                                                      */
/* ------------------------------------------------------------------ */

#define SUR_HOURS_MAX 1000

static survey_result_t g_sur_res;                  /* the last result; fixes 0 = none */
static long long g_sur_took;
static char      g_sur_note[1500];                 /* what became of the file, or why it was not started */

static DWORD WINAPI survey_thread(LPVOID arg)      /* arg: a copy of the result; its seconds go in with it */
{
    struct { survey_result_t r; long long s; } *k = arg;
    char why[1400], t[1500];
    if (survey_save(&k->r, k->s, why, sizeof why)) snprintf(t, sizeof t, "Not saved: %s.", why);
    else snprintf(t, sizeof t, "Saved in survey.csv.");
    free(k);
    post_text(g_hwnd, WM_APP_SURVEY, 0, t);
    return 0;
}

static void survey_show(void)
{
    sur_run_t r;
    survey_result_t v;
    char t[2200], a[40], b[40], at[120] = "";
    EnterCriticalSection(&g_cs);
    r = g_sur;
    LeaveCriticalSection(&g_cs);
    int have = r.on ? survey_get(&r.s, &v) : (v = g_sur_res).fixes > 0;
    if (have && !hide_pos()) snprintf(at, sizeof at, " Average %.7f, %.7f, %.1f m above sea level.", v.lat, v.lon, v.alt);
    if (r.on) {
        span_text(a, sizeof a, (long long)(GetTickCount64() - r.start) / 1000);
        span_text(b, sizeof b, r.seconds);
        if (have) snprintf(t, sizeof t, "%s of %s, %lld fixes: spread %.2f m horizontal, %.2f m vertical so far.%s", a, b, v.fixes, v.horizontal, v.vertical, at);
        else snprintf(t, sizeof t, "%s of %s, %lld fixes so far. %s", a, b, r.s.n, g_ui.connected ? "Leave the antenna still." : "Waiting for the device.");
    } else if (have) {
        span_text(a, sizeof a, g_sur_took);
        snprintf(t, sizeof t, "Result over %s, %lld fixes: spread %.2f m horizontal, %.2f m vertical.%s %s", a, v.fixes, v.horizontal, v.vertical, at,
                 hide_pos() ? "The position is hidden and not saved." : g_sur_note);
    } else snprintf(t, sizeof t, "%s", g_sur_note[0] ? g_sur_note :
                    "Averages the 3D fixes for a reference position. It improves the position plots, not the timing. A day or two give a good average.");
    set_text(hSurState, t);
    EnableWindow(hSurUse, !r.on && have && !hide_pos());
}

/* Ends the survey with the result so far. wait: the app is ending, so save it here and now. */
static void survey_end(int wait)
{
    sur_run_t r;
    char why[1400];
    EnterCriticalSection(&g_cs);
    r = g_sur;
    g_sur.on = 0;
    LeaveCriticalSection(&g_cs);
    if (!r.on) return;
    g_sur_took = (long long)(GetTickCount64() - r.start + 500) / 1000;
    int have = survey_get(&r.s, &g_sur_res);
    if (!have) {
        snprintf(g_sur_note, sizeof g_sur_note, "Not enough 3D fixes for a result (%lld; at least %d are needed). Nothing was saved.", r.s.n, SURVEY_FIXES);
        memset(&g_sur_res, 0, sizeof g_sur_res);
    } else if (wait) { survey_save(&g_sur_res, g_sur_took, why, sizeof why); return; }
    else if (!hide_pos()) {
        struct { survey_result_t r; long long s; } *k = malloc(sizeof *k);
        HANDLE th = NULL;
        if (k) { k->r = g_sur_res; k->s = g_sur_took; th = CreateThread(NULL, 0, survey_thread, k, 0, NULL); }
        if (th) CloseHandle(th);
        else free(k);
        snprintf(g_sur_note, sizeof g_sur_note, th ? "Saving..." : "Not saved: not enough memory.");
    } else snprintf(g_sur_note, sizeof g_sur_note, "Not saved: the position was hidden.");
    if (wait) return;
    SetWindowTextA(hSurvey, "Start survey");
    EnableWindow(hSurHours, TRUE);
    survey_show();
}

static void survey_leave(void) { survey_end(1); }

static void survey_switch(void)
{
    char t[24], *end;
    int on;
    EnterCriticalSection(&g_cs);
    on = g_sur.on;
    LeaveCriticalSection(&g_cs);
    if (on) { survey_end(0); return; }
    win_text(hSurHours, t, sizeof t);
    double h = strtod(t, &end);
    end += strspn(end, " ");
    memset(&g_sur_res, 0, sizeof g_sur_res);
    if (!*t || *end || !(h * 3600 >= SURVEY_MIN_S && h <= SUR_HOURS_MAX)) {
        snprintf(g_sur_note, sizeof g_sur_note, "The survey was not started: the length takes 0.02 to %d hours, for example 48.", SUR_HOURS_MAX);
        survey_show();
        SetFocus(hSurHours);
        return;
    }
    g_sur_note[0] = 0;
    EnterCriticalSection(&g_cs);
    memset(&g_sur, 0, sizeof g_sur);
    g_sur.on = 1;
    g_sur.seconds = (long long)(h * 3600 + 0.5);
    g_sur.start = GetTickCount64();
    LeaveCriticalSection(&g_cs);
    SetWindowTextA(hSurvey, "Stop survey");
    EnableWindow(hSurHours, FALSE);
    survey_show();
}

static void survey_tick(void)
{
    int over;
    EnterCriticalSection(&g_cs);
    over = g_sur.on && (long long)(GetTickCount64() - g_sur.start) >= g_sur.seconds * 1000;
    LeaveCriticalSection(&g_cs);
    if (over) survey_end(0);
    else survey_show();
}

static void survey_use(void)
{
    char t[64];
    if (!g_sur_res.fixes || hide_pos()) return;
    snprintf(t, sizeof t, "%.7f, %.7f", g_sur_res.lat, g_sur_res.lon);
    SetWindowTextA(hRef, t);                       /* its change is taken and saved as if typed */
}

static int survey_place(int x, int bottom, int w)
{
    int h = S(80), y = bottom - h;
    place(hSurHead, x, y + S(12), S(50), S(18));
    place(hSurHoursLbl, x + S(54), y + S(12), S(86), S(18));
    place(hSurHours, x + S(142), y + S(8), S(48), S(24));
    place(hSurvey, x + S(200), y + S(7), S(100), S(26));
    place(hSurUse, x + S(308), y + S(7), S(130), S(26));
    place(hSurState, x, y + S(40), w, S(36));      /* two lines */
    return h;
}

/* Another device was chosen: its antenna is another one. */
static void tests_other_device(void)
{
    ant_finish("Another device was chosen: the test was stopped, and nothing was saved.");
    survey_end(0);
}

/* ------------------------------------------------------------------ */
/* Self-test                                                            */
/* ------------------------------------------------------------------ */

static struct { HWND h, hText, hState, hCopy, hSave; int begun, ended; char text[12000]; } g_st;       /* h: its window, NULL = closed */

static void selftest_show(void)
{
    static char t[2 * sizeof g_st.text];
    int k = 0;
    for (const char *p = g_st.text; *p && k < (int)sizeof t - 2; p++) { if (*p == '\n') t[k++] = '\r'; t[k++] = *p; }
    t[k] = 0;
    SetWindowTextA(g_st.hText, t);
    SendMessageA(g_st.hText, EM_LINESCROLL, 0, 1000);
    EnableWindow(g_st.hCopy, g_st.ended);
    EnableWindow(g_st.hSave, g_st.ended);
}

static int g_st_drop;                              /* its window was closed: 1 = it is to end as soon as it begins, 2 = it is ending */

/* The lines of the running self-test (WM_APP_JOB). The report has only its own, as "selftest -o" writes them. */
static void selftest_line(int what, const char *s, int rc)
{
    if (g_st_drop) {
        if (what == JOB_BEGINS) { InterlockedExchange(&g_stop, 1); g_st_drop = 2; }
        if (what == JOB_ENDED) g_st_drop = 0;
        return;
    }
    if (!g_st.h) return;
    if (what == JOB_BEGINS) {
        g_st.begun = 1;
        g_st.ended = 0;
        g_st.text[0] = 0;
        SetWindowTextA(g_st.hState, "The test runs for about 20 seconds. It only reads.");
    } else if (what == JOB_ENDED) {
        g_st.ended = 1;
        SetWindowTextA(g_st.hState, rc == 0 ? "The self-test has passed." : rc == 3 ? "The self-test has found a fault: see the lines with FAIL." :
                       "The self-test did not end as it should; the terminal may say why.");
    } else if (!strncmp(s, "Watching the device", 19)) return;
    else {
        size_t k = strlen(g_st.text);
        snprintf(g_st.text + k, sizeof g_st.text - k, "%s\n", s);
    }
    selftest_show();
}

static void selftest_save(HWND owner)
{
    char path[MAX_PATH] = "lbe-mini-gpsdo-control-selftest.txt", t[MAX_PATH + 100];
    OPENFILENAMEA o = { .lStructSize = sizeof o };
    o.hwndOwner = owner;
    o.lpstrFilter = "Text files (*.txt)\0*.txt\0All files\0*.*\0";
    o.lpstrFile = path;
    o.nMaxFile = sizeof path;
    o.lpstrDefExt = "txt";
    o.lpstrTitle = "Save the self-test report";
    o.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY | OFN_OVERWRITEPROMPT;
    if (!GetSaveFileNameA(&o)) return;
    size_t n = strlen(g_st.text);
    FILE *f = fopen(path, "wb");
    int ok = f && fwrite(g_st.text, 1, n, f) == n;
    if (f && fclose(f)) ok = 0;
    snprintf(t, sizeof t, ok ? "Saved in %s" : "%s could not be written.", path);
    SetWindowTextA(g_st.hState, t);
    if (!ok) MessageBoxA(owner, t, "Self-test", MB_OK | MB_ICONWARNING);
}

static void selftest_message(dialog_t *d, UINT m, WPARAM w, LPARAM l)
{
    (void)l;
    if (m != WM_COMMAND) return;
    if (LOWORD(w) == IDOK) d->done = 1;
    if (LOWORD(w) == ID_D_COPY) SetWindowTextA(g_st.hState, copy_text(g_st.text) ? "Copied." : "The clipboard could not be used; nothing was copied.");
    if (LOWORD(w) == ID_D_SAVE) selftest_save(d->h);
}

/* Takes a command that has not begun out of the queue. 0 = it is no longer there. */
static int unqueue(const char *cmd)
{
    int found = 0;
    EnterCriticalSection(&g_cs);
    for (int i = g_jtail; i != g_jhead; i = (i + 1) % 32) {
        if (strcmp(g_jobs[i], cmd)) continue;
        for (int k = i, next; (next = (k + 1) % 32) != g_jhead; k = next) memcpy(g_jobs[k], g_jobs[next], sizeof g_jobs[0]);
        g_jhead = (g_jhead + 31) % 32;
        found = 1;
        break;
    }
    LeaveCriticalSection(&g_cs);
    return found;
}

static void selftest_run(void)
{
    dialog_t d = { .message = selftest_message };
    int w = S(700), pad = S(14);
    if (g_st.h || !dialog_open(&d, "Self-test", w, S(400))) return;
    memset(&g_st, 0, sizeof g_st);
    g_st.hState = dialog_item(&d, 0, "STATIC", g_busy ? "Waiting for the command in the terminal to end..." : "Starting...", SS_NOPREFIX, 0, NULL,
                              pad, S(12), w - 2 * pad, S(20));
    /* no frame in the dark themes: that of the text box with a dark scroll bar is white */
    g_st.hText = dialog_item(&d, g_dark ? 0 : WS_EX_CLIENTEDGE, "EDIT", "", ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL | WS_TABSTOP, ID_D_TEXT, hFontMono,
                             pad, S(36), w - 2 * pad, S(312));
    g_st.hCopy = dialog_item(&d, 0, "BUTTON", "Copy", BS_PUSHBUTTON | WS_TABSTOP, ID_D_COPY, NULL, w - pad - S(290), S(360), S(90), S(28));
    g_st.hSave = dialog_item(&d, 0, "BUTTON", "Save...", BS_PUSHBUTTON | WS_TABSTOP, ID_D_SAVE, NULL, w - pad - S(190), S(360), S(90), S(28));
    HWND close = dialog_item(&d, 0, "BUTTON", "Close", BS_DEFPUSHBUTTON | WS_TABSTOP, IDCANCEL, NULL, w - pad - S(90), S(360), S(90), S(28));
    EnableWindow(g_st.hCopy, FALSE);
    EnableWindow(g_st.hSave, FALSE);
    g_st.h = d.h;
    int queued = enqueue("selftest");
    if (!queued) SetWindowTextA(g_st.hState, "Not started: too many commands are waiting.");
    dialog_run(&d, close);
    int begun = g_st.begun, ended = g_st.ended;
    g_st.h = NULL;
    if (begun && !ended) { InterlockedExchange(&g_stop, 1); g_st_drop = 2; }     /* closed: the command ends too */
    else if (queued && !begun && !unqueue("selftest") && !g_st_drop) g_st_drop = 1;
}

/* ------------------------------------------------------------------ */
/* The controls                                                         */
/* ------------------------------------------------------------------ */

static void tests_create(void)
{
    HWND *order[] = { &hAntHead, &hAntNameLbl, &hAntName, &hAntSecLbl, &hAntSec, &hAntenna, &hAntState, &hAntCols, &hAntList, &hAntDel,
                      &hSurHead, &hSurHoursLbl, &hSurHours, &hSurvey, &hSurUse, &hSurState };
    char t[120];
    hAntHead     = mk(0, "STATIC", "Antenna test", 0, 0, hFontBold);
    hAntNameLbl  = mk(0, "STATIC", "Name", 0, 0, NULL);
    hAntName     = mk(WS_EX_CLIENTEDGE, "EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, ID_ANT_NAME, NULL);
    hAntSecLbl   = mk(0, "STATIC", "Length (s)", 0, 0, NULL);
    hAntSec      = mk(WS_EX_CLIENTEDGE, "EDIT", "60", ES_NUMBER | WS_TABSTOP, ID_ANT_SEC, NULL);
    SetWindowTextA(hAntenna, "Start test");
    hAntState    = mk(0, "STATIC", "", SS_NOPREFIX | SS_ENDELLIPSIS, 0, NULL);
    snprintf(t, sizeof t, "%7s  %6s  %4s  %8s  %7s  %-16s  %s", "To best", "Signal", "Used", "Received", "Length", "Time (UTC)", "Name");
    hAntCols     = mk(0, "STATIC", t, SS_NOPREFIX, 0, hFontMono);
    hAntList     = mk(WS_EX_CLIENTEDGE, "LISTBOX", "", LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | WS_VSCROLL | WS_TABSTOP, ID_ANT_LIST, hFontMono);
    hAntDel      = mk(0, "BUTTON", "Delete", BS_PUSHBUTTON | WS_TABSTOP, ID_ANT_DELETE, NULL);
    hSurHead     = mk(0, "STATIC", "Survey", 0, 0, hFontBold);
    hSurHoursLbl = mk(0, "STATIC", "Length (hours)", 0, 0, NULL);
    hSurHours    = mk(WS_EX_CLIENTEDGE, "EDIT", "48", ES_AUTOHSCROLL | WS_TABSTOP, ID_SUR_HOURS, NULL);
    hSurvey      = mk(0, "BUTTON", "Start survey", BS_PUSHBUTTON | WS_TABSTOP, ID_SURVEY, NULL);
    hSurUse      = mk(0, "BUTTON", "Use as reference", BS_PUSHBUTTON | WS_TABSTOP, ID_SUR_USE, NULL);
    hSurState    = mk(0, "STATIC", "", SS_NOPREFIX, 0, NULL);
    SendMessageA(hAntName, EM_LIMITTEXT, ANT_NAME_CHARS, 0);
    SendMessageA(hAntSec, EM_LIMITTEXT, 5, 0);
    SendMessageA(hSurHours, EM_LIMITTEXT, 8, 0);
    SendMessageW(hAntName, 0x1501 /* EM_SETCUEBANNER */, TRUE, (LPARAM)L"empty: not saved");
    EnableWindow(hAntDel, FALSE);
    EnableWindow(hSurUse, FALSE);
    HWND last = hSats;                             /* below the chart, and after it in the order of the Tab key */
    for (size_t i = 0; i < sizeof order / sizeof *order; i++) { tab_after(*order[i], last); last = *order[i]; }
    hSelfTest = mk(0, "BUTTON", "Self-test", BS_PUSHBUTTON | BS_NOTIFY | WS_TABSTOP, ID_SELFTEST, NULL);
    SetParent(hSelfTest, hAboutCard);
    tab_after(hSelfTest, hDiag);
}
