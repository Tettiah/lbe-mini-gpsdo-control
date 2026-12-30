/*
 * pages-home.c - Home: ready to use, time accuracy, computer clock, leap second; the settings that count from the start
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../license.txt)
 *
 * Part of lbe-mini-gpsdo-control.c, which #includes it before on_command(): NOT compiled on its own.
 */

enum { ROW_READY, ROW_LOCK, ROW_ACCURACY, ROW_CLOCK, ROW_LEAP, HOME_ROWS };
static HWND hRowLbl[HOME_ROWS], hRow[HOME_ROWS];
static int  g_leap_shown;                          /* the row is there only while a leap second is announced */

static void live_get(live_t *v)
{
    EnterCriticalSection(&g_cs);
    *v = g_live;
    LeaveCriticalSection(&g_cs);
}

/* Computer minus GPS, with the NTP page's Correction. 1 = known. */
static int clock_offset(double *ms) { return g_ui.connected && clock_check_get(&g_clock, ms, NULL); }

static void clock_correction(int ms) { InterlockedExchange(&g_clock.t.delay_ms, ms); }

/* Since when the PLL is locked, from the live state and this window's history. The history counts only after the first
   fix since the device connected: a device that has just been plugged in says "locked" in its first reports too, and
   the lock in the history is then the one from before it was unplugged. */
static int g_fix_seen;                             /* set with every new state, in WM_APP_STATUS */

static void lock_now(lock_since_t *l)
{
    live_t v;
    int how = SINCE_AT_LEAST;
    long long start = 0;
    live_get(&v);
    memset(l, 0, sizeof *l);
    if (!g_ui.connected || !g_ui.reports) return;        /* no report since it connected: v is from before */
    if (v.ready.locked && v.ready.from_start && g_fix_seen) {
        start = hist_lock_start(hist_utc() + g_hist_shift, &how);
        if (start) start -= g_hist_shift;
    }
    lock_since(l, &v.ready, start, how);
}

static void status_times(status_t *st)
{
    live_t v;
    live_get(&v);
    st->have_ready = g_ui.connected && ready_fresh(&v.ready);
    if (st->have_ready) st->ready = v.ready;
    lock_now(&st->lock);
    st->have_offset = clock_offset(&st->computer_offset_ms);
}

static void home_tick(void)
{
    char t[200], span[40];
    live_t v;
    double ms;
    live_get(&v);
    const ready_t *r = &v.ready;
    if (!g_ui.connected || !g_ui.reports || !ready_fresh(r)) snprintf(t, sizeof t, "-");
    else if (r->state == READY_NO) snprintf(t, sizeof t, "No: the PLL is not locked");
    else if (r->state == READY_YES) {
        span_text(span, sizeof span, r->locked_s < 3600 ? r->locked_s - r->locked_s % 60 : r->locked_s);
        snprintf(t, sizeof t, "Yes: locked for %s%s", r->from_start ? "at least " : "", span);
    } else
        snprintf(t, sizeof t, "Settling, ready in %ld min%s", (r->limit_s - r->locked_s + 59) / 60, r->from_start ? " at the latest" : "");
    set_text(hRow[ROW_READY], t);

    lock_since_t l;
    lock_now(&l);
    if (l.known) {
        char when[64];
        lock_since_parts(&l, when, sizeof when, span, sizeof span);
        snprintf(t, sizeof t, "%s, for %s (epoch %lld)", when, span, l.utc);
        t[0] = (char)toupper((unsigned char)t[0]);
    } else
        snprintf(t, sizeof t, g_ui.connected && g_ui.reports ? "Not locked" : "-");
    set_text(hRow[ROW_LOCK], t);

    if (g_ui.connected && v.tacc) { tacc_text(span, sizeof span, v.tacc); snprintf(t, sizeof t, "%s (receiver's estimate)", span); }
    else snprintf(t, sizeof t, "-");
    set_text(hRow[ROW_ACCURACY], t);

    long corr = g_clock.t.delay_ms;
    if (!clock_offset(&ms)) snprintf(t, sizeof t, "-");
    else if (corr) snprintf(t, sizeof t, "%+.1f ms against GPS time (with the correction of %ld ms)", ms, corr);
    else snprintf(t, sizeof t, "%+.1f ms against GPS time (includes the USB delay)", ms);
    set_text(hRow[ROW_CLOCK], t);

    int leap = g_ui.connected && v.leap_on;
    if (leap) {
        char full[200];
        leap_text(&v.leap, full, sizeof full);
        const char *p = strchr(full, ':');         /* "Leap second: one second is ..." */
        p = p ? p + 1 + strspn(p + 1, " ") : full;
        snprintf(t, sizeof t, "%c%s", toupper((unsigned char)*p), p + 1);
        set_text(hRow[ROW_LEAP], t);
    }
    if (leap != g_leap_shown) {
        g_leap_shown = leap;
        if (g_page == PG_HOME) relayout();
    }
}

static int home_line(void)                         /* the line height of the table above the rows */
{
    TEXTMETRICA tm = { 0 };
    HDC dc = GetDC(g_hwnd);
    HGDIOBJ old = SelectObject(dc, hFontUI);
    GetTextMetricsA(dc, &tm);
    SelectObject(dc, old);
    ReleaseDC(g_hwnd, dc);
    return tm.tmHeight;
}

static int home_rows_height(void) { return (HOME_ROWS - 1 + g_leap_shown) * home_line(); }

/* The table under the GPS and PLL lights: ready, the five lines of the receiver, the clock lines. */
static void home_rows(int x, int y, int w)
{
    int lh = home_line();
    place(hRowLbl[ROW_READY], x, y, S(100), lh);
    place(hRow[ROW_READY], x + S(102), y, w - S(102), lh);
    y += lh;
    place(hRowLbl[ROW_LOCK], x, y, S(100), lh);
    place(hRow[ROW_LOCK], x + S(102), y, w - S(102), lh);
    y += lh + S(4);
    place(hInfoLbl, x, y, S(100), 5 * lh);
    place(hInfo, x + S(102), y, w - S(102), 5 * lh);
    y += 5 * lh;
    for (int i = ROW_ACCURACY; i < HOME_ROWS - !g_leap_shown; i++, y += lh) {
        place(hRowLbl[i], x, y, S(100), lh);
        place(hRow[i], x + S(102), y, w - S(102), lh);
    }
}

static void home_create(void)
{
    static const char *const names[HOME_ROWS] = { "Ready to use", "PLL locked", "Time accuracy", "Computer clock", "Leap second" };
    for (int i = 0; i < HOME_ROWS; i++) {
        hRowLbl[i] = mk(0, "STATIC", names[i], SS_NOPREFIX, 0, NULL);
        hRow[i] = mk(0, "STATIC", "-", SS_NOPREFIX | SS_ENDELLIPSIS, 0, i == ROW_READY ? hFontBold : NULL);
    }
    tab_after(hRowLbl[ROW_READY], hLoss);
    tab_after(hRow[ROW_READY], hRowLbl[ROW_READY]);
    tab_after(hRowLbl[ROW_LOCK], hRow[ROW_READY]);
    tab_after(hRow[ROW_LOCK], hRowLbl[ROW_LOCK]);
    for (int i = ROW_ACCURACY, k = 0; i < HOME_ROWS; i++) {
        tab_after(hRowLbl[i], k++ ? hRow[i - 1] : hInfo);
        tab_after(hRow[i], hRowLbl[i]);
    }
    clock_check_start(&g_clock, ntp_saved_delay());
    SetTimer(g_hwnd, PAGES_TIMER, 500, NULL);
}

/* ------------------------------------------------------------------ */
/* What all the pages-*.c files need from the window                    */
/* ------------------------------------------------------------------ */

/* The Settings page (pages-alerts.c) writes these; they count before any server or command starts. */
static void pages_settings(void)
{
    DWORD min = saved_number("ReadyAfter", READY_LIMIT_S / 60);
    g_hide_pos = saved_number("HidePosition", 0) != 0;
    InterlockedExchange(&g_read_only, saved_number("ReadOnly", 0) != 0);
    if (min >= 1 && min <= 1440) g_ready_limit_s = (int)min * 60;
}

static void page_shown(int page)
{
    if (page == PG_SATS) ant_read();               /* the command line may have added a test */
    if (page == PG_EVENTS) events_refresh();
}

/* The messages of these pages. 1 = done, and *r is the answer. */
static int pages_message(UINT m, WPARAM w, LPARAM l, LRESULT *r)
{
    int id = LOWORD(w), code = HIWORD(w);
    *r = 0;
    switch (m) {
    case WM_TIMER:
        if (w != PAGES_TIMER) return 0;
        home_tick();
        ant_tick();
        survey_tick();
        return 1;
    case WM_APP_DRIVE: drive_ask(); return 1;
    case WM_APP_ANT:   ant_done((ant_work_t *)l); return 1;
    case WM_APP_SURVEY:
        snprintf(g_sur_note, sizeof g_sur_note, "%s", (const char *)l);
        free((void *)l);
        survey_show();
        return 1;
    case WM_APP_JOB: {
        int tap = (int)w >> 8, what = (int)w & 255;
        const char *s = what == JOB_ENDED ? NULL : (const char *)l;
        if (tap == TAP_CHANGE) result_line(what, s, s ? 0 : (int)l);
        else selftest_line(what, s ? s : "", s ? 0 : (int)l);
        free((void *)s);
        return 1;
    }
    case WM_CTLCOLORSTATIC:
        if ((HWND)l != hResult || !g_res_bad) return 0;
        *r = g_dark ? (LRESULT)brDkBg : DefWindowProcA(g_hwnd, m, w, l);
        if (g_dark) SetBkColor((HDC)w, D_BG);
        SetTextColor((HDC)w, g_dark ? RGB(255, 120, 125) : RGB(180, 20, 40));
        return 1;
    case WM_COMMAND:
        if (id >= ID_FAV && id < ID_FAV + FAV_MAX) { fav_use(id - ID_FAV); return 1; }
        switch (id) {
        case ID_PLANS:      plans_ask(); return 1;
        case ID_FAV_EDIT:   favs_edit(); return 1;
        case ID_ANT_LIST:   if (code == LBN_SELCHANGE) EnableWindow(hAntDel, !g_ant_busy && ant_chosen() >= 0); return 1;
        case ID_ANT_DELETE: ant_remove(); return 1;
        case ID_SURVEY:     survey_switch(); return 1;
        case ID_SUR_USE:    survey_use(); return 1;
        case ID_SELFTEST:   selftest_run(); return 1;
        }
        return 0;
    }
    return 0;
}
