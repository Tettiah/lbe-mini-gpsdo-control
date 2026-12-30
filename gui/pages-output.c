/*
 * pages-output.c - the Frequency page: questions before a change, its result, other plans, own frequency buttons
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../license.txt)
 *
 * Part of lbe-mini-gpsdo-control.c, which #includes it before on_command(): NOT compiled on its own.
 *
 * Every change still runs as a command in the terminal. The question is asked here and -y goes with the command, so
 * the core does not ask again; its check and its wait for the lock run on the command's own thread, and the result
 * line shows what they say as it comes.
 */

static HWND hResult, hPlans, hFavLbl, hFav[FAV_MAX], hFavEdit, hFavTip;
static fav_t g_fav[FAV_MAX];
static int   g_nfav;

/* ------------------------------------------------------------------ */
/* What a command says, line by line                                    */
/* ------------------------------------------------------------------ */

enum { TAP_NONE, TAP_CHANGE, TAP_SELFTEST };       /* the result line; the self-test's window */
enum { JOB_BEGINS, JOB_LINE, JOB_ERROR, JOB_ENDED };
#define JOB_W(tap, what) ((WPARAM)((tap) << 8 | (what)))      /* wParam of WM_APP_JOB; lParam: the line, or the exit code */
static struct { int tap; DWORD thread; int len; char line[512]; } g_tap;       /* the command's thread only */

static void job_begins(const char *cmd)
{
    g_tap.tap = !strcmp(cmd, "set") || !strcmp(cmd, "load") || !strcmp(cmd, "output") || !strcmp(cmd, "drive") ? TAP_CHANGE :
                !strcmp(cmd, "selftest") ? TAP_SELFTEST : TAP_NONE;
    g_tap.thread = GetCurrentThreadId();
    g_tap.len = 0;
    if (g_tap.tap) post_text(g_hwnd, WM_APP_JOB, JOB_W(g_tap.tap, JOB_BEGINS), cmd);
}

static void job_says(const char *s, int err)
{
    if (g_tap.thread != GetCurrentThreadId() || !g_tap.tap) return;
    for (; *s; s++) {
        if (*s != '\n') { if (g_tap.len < (int)sizeof g_tap.line - 1) g_tap.line[g_tap.len++] = *s; continue; }
        g_tap.line[g_tap.len] = 0;
        g_tap.len = 0;
        post_text(g_hwnd, WM_APP_JOB, JOB_W(g_tap.tap, err ? JOB_ERROR : JOB_LINE), g_tap.line);
    }
}

static void job_ends(int rc)
{
    if (g_tap.tap) PostMessageA(g_hwnd, WM_APP_JOB, JOB_W(g_tap.tap, JOB_ENDED), rc);
    g_tap.tap = TAP_NONE;
}

/* ---- The result line ---- */

static char g_res_head[200], g_res_tail[600];      /* "Written and verified ...", and the last word */
static int  g_res_bad;
static int  g_drive_over;                          /* the command of g_drive_on has ended: the settings read next count again */
static int  g_res_waits;                           /* the command has written, and only waits for the lock */

static void result_show(void)
{
    char t[sizeof g_res_head + sizeof g_res_tail];
    snprintf(t, sizeof t, "%s%s%s", g_res_head, g_res_head[0] && g_res_tail[0] ? " " : "", g_res_tail);
    set_text(hResult, t);
    InvalidateRect(hResult, NULL, TRUE);           /* the colour may have changed alone */
}

static void result_say(const char *s, int bad)
{
    g_res_head[0] = 0;
    g_res_bad = bad;
    snprintf(g_res_tail, sizeof g_res_tail, "%s", s);
    result_show();
}

/* Does a confirmed change wait behind the running command? */
static int change_queued(void)
{
    int yes = 0;
    EnterCriticalSection(&g_cs);
    for (int i = g_jtail; i != g_jhead; i = (i + 1) % 32) yes |= g_job_change[i];
    LeaveCriticalSection(&g_cs);
    return yes;
}

/* Of a change's output only the check and the lock: the plan itself is in the boxes below. */
static void result_line(int what, const char *s, int rc)
{
    size_t n = s ? strlen(s) : 0, k = strlen(g_res_tail);
    g_res_waits = what == JOB_LINE && (g_res_waits || !strncmp(s, "Waiting for the PLL", 19));
    if (g_res_waits && change_queued()) InterlockedExchange(&g_stop, 1);
    static int drive;                              /* the command is one of the drive */
    if (what == JOB_BEGINS) {
        drive = !strcmp(s, "drive");
        result_say(!strcmp(s, "set") ? "Writing the frequency plan..." : !strcmp(s, "load") ? "Loading the settings..." : "Writing the setting...", 0);
        return;
    }
    if (what == JOB_ENDED) {
        if (drive) g_drive_over = 1;
        if (rc && !g_res_bad) {
            g_res_bad = 1;
            if (k > 3 && !strcmp(g_res_tail + k - 3, "...")) snprintf(g_res_tail, sizeof g_res_tail, "Not done; the terminal says why.");
        }
        result_show();
        return;
    }
    if (!n) return;
    if (what == JOB_ERROR) {
        /* a second line of one message goes on behind the first */
        size_t at = g_res_bad ? strlen(g_res_tail) : 0;
        snprintf(g_res_tail + at, sizeof g_res_tail - at, "%s%s", at ? " " : "", s);
        g_res_bad = 1;
    } else if (g_res_bad) return;                  /* what follows a fault is its detail */
    else if (strstr(s, "verified.")) {
        snprintf(g_res_head, sizeof g_res_head, "%s", s);
        g_res_tail[0] = 0;
    } else if (strstr(s, "not locked yet")) snprintf(g_res_tail, sizeof g_res_tail, "Waiting for the PLL to lock, %s.", s + strspn(s, " "));
    else if (*s == ' ' || s[n - 1] == ':') return;
    else snprintf(g_res_tail, sizeof g_res_tail, "%s", s);
    result_show();
}

/* A change that the user has confirmed. It ends the wait of the one before for the lock, up to 30 s: that has been
   written and checked, and an output that is to go off must not stay on for so long. 1 = it will run. */
static int change(const char *cmd)
{
    if (g_res_waits) InterlockedExchange(&g_stop, 1);
    g_res_waits = 0;
    if (enqueue_as(cmd, 1)) return 1;
    result_say(strlen(cmd) < sizeof g_jobs[0] ? "Not done: too many commands are waiting." : "Not done: the command is too long.", 1);
    return 0;
}

/* 1 = the program that has the device refuses every change. */
static int their_ro(void) { return g_ui.via && g_ui.their_ro; }

/* 1 = read-only is on, here or there, and the page says so. */
static int read_only_now(void)
{
    if (!g_read_only && their_ro()) {
        char t[160];
        snprintf(t, sizeof t, "Read-only: nothing was changed. %c%s refuses every change of the device.", toupper((unsigned char)holder_name()[0]), holder_name() + 1);
        result_say(t, 1);
        return 1;
    }
    if (!g_read_only) return 0;
    result_say("Read-only: nothing was changed. Switch it off on the Settings page.", 1);
    return 1;
}

/* ------------------------------------------------------------------ */
/* Questions                                                            */
/* ------------------------------------------------------------------ */

/* The question before a change. 1 = Yes. Beside another owner of the device it says whom the change goes through, and a
   Yes does not count once that owner has gone (a service that is only restarting would find the device taken) or the
   device was exchanged for another. */
static int ask_first(const char *text, const char *title)
{
    char t[600], serial[sizeof g_ui.info.serial];
    int via = g_ui.via;
    snprintf(serial, sizeof serial, "%s", g_ui.info.serial);
    if (via) snprintf(t, sizeof t, "%s\n\nThe change goes through %s, which has the device.", text, holder_name());
    if (MessageBoxA(g_hwnd, via ? t : text, title, MB_YESNO | MB_ICONQUESTION) != IDYES) return 0;
    if (via && !g_ui.connected) {
        result_say("Nothing was changed: the program that had the device has ended. Try again once the device is back.", 1);
        return 0;
    }
    if ((!via && !g_ui.via) || !strcmp(serial, g_ui.info.serial)) return 1;
    result_say("Nothing was changed: another device is in use than when the question came up.", 1);
    return 0;
}

static void output_ask(void)
{
    int on = checked(hOutput);
    if (read_only_now() || (g_ui.have_cfg && on == (g_ui.enabled != 0)) ||
        !ask_first(on ? "Turn the output on?" : "Turn the output OFF?\n\nThe signal at the output stops straight away.", "Output")) {
        check(hOutput, g_ui.enabled);
        return;
    }
    if (!change(on ? "output on -y" : "output off -y")) check(hOutput, g_ui.enabled);
}

/* The device's settings have been read, or it has come or gone. */
static void drive_known(int conn)
{
    if (g_drive_over || conn) g_drive_on = -1;
    g_drive_over = 0;
}

/* Posted after a choice: with the list open the arrow keys only move through it, and closing it is the choice. */
static void drive_ask(void)
{
    static int asking;
    char t[120];
    int i = (int)SendMessageA(hDrive, CB_GETCURSEL, 0, 0), shown = g_drive_on >= 0 ? g_drive_on : g_ui.drive;
    if (asking || SendMessageA(hDrive, CB_GETDROPPEDSTATE, 0, 0) || i < 0 || i > 3 ||
        ((g_drive_on >= 0 || g_ui.have_cfg) && i == shown)) return;
    asking = 1;
    snprintf(t, sizeof t, "Set the drive to %d mA (%+.1f dBm at 10 MHz)?", drive_ma[i], drive_dbm[i]);
    int yes = !read_only_now() && ask_first(t, "Drive");
    asking = 0;
    if (!yes) { SendMessageA(hDrive, CB_SETCURSEL, shown, 0); return; }
    snprintf(t, sizeof t, "drive %d -y", drive_ma[i]);
    if (!change(t)) { SendMessageA(hDrive, CB_SETCURSEL, shown, 0); return; }
    g_drive_on = i;
    g_drive_over = 0;
}

/* The box's text and its value. 1 = fine; else the focus is in the box, and a message has said what is wrong. */
static int freq_take(char *f, int n, freq_t *v, const char *title)
{
    char why[400];
    freq_text(f, n);
    if (*f && !freq_check(f, v, why, sizeof why)) return 1;
    if (*f) MessageBoxA(g_hwnd, why, title, MB_OK | MB_ICONWARNING);
    SetFocus(hFreq);
    return 0;
}

static void write_ask(void)
{
    char f[64], hz[64], t[400];
    freq_t v;
    if (read_only_now() || !freq_take(f, sizeof f, &v, "Write frequency plan")) return;
    freq_to_text(v, hz, sizeof hz);
    int outside = freq_hz(v) < PUB_MIN || freq_diff(v, (freq_t){ PUB_MAX, 1 }) > 0;
    snprintf(t, sizeof t, "Write a frequency plan for %s (%s Hz) to the device?\n\nThe output changes frequency straight away.%s", f, hz,
             outside ? "\nThis is outside the published 400 Hz - 810 MHz." : "");
    if (!ask_first(t, "Write frequency plan")) return;
    snprintf(t, sizeof t, "set %s -y", f);
    change(t);
}

/* ------------------------------------------------------------------ */
/* Other plans                                                          */
/* ------------------------------------------------------------------ */

#define PLANS_SHOWN 10
typedef struct {
    volatile LONG refs;                            /* the search and the window; the last one frees it */
    HWND   to;
    char   arg[64];
    freq_t want, actual;
    plan_t plan[PLANS_SHOWN];
    int    n;
    HWND   hHead, hCols, hList, hNote, hWrite, hClose;       /* the window's side */
    int    chosen;
} plans_t;

static void plans_drop(plans_t *p) { if (!InterlockedDecrement(&p->refs)) free(p); }

static DWORD WINAPI plans_search(LPVOID arg)       /* up to a second or two when there is no exact plan */
{
    plans_t *p = arg;
    p->n = plan_find(p->want, p->plan, PLANS_SHOWN, &p->actual);
    PostMessageA(p->to, WM_APP_PLANS, 0, 0);
    plans_drop(p);
    return 0;
}

static int plan_runs(const plan_t *a)              /* it is the one in the device */
{
    const plan_t *b = &g_ui.plan;
    return g_ui.connected && g_ui.have_cfg && a->gps_hz == b->gps_hz && a->n31 == b->n31 && a->n2_hs == b->n2_hs && a->n2_ls == b->n2_ls &&
           a->n1_hs == b->n1_hs && a->nc1_ls == b->nc1_ls && a->nc2_ls == b->nc2_ls && a->bw == b->bw;
}

static void plans_fill(plans_t *p)
{
    char t[400], w[64], a[64], c[4][32], who[80] = "";
    int runs = -1;
    freq_to_text(p->want, w, sizeof w);
    freq_to_text(p->actual, a, sizeof a);
    if (!p->n) snprintf(t, sizeof t, "No plan was found near %s Hz.", w);
    else if (freq_same(p->want, p->actual)) snprintf(t, sizeof t, "%s for %s Hz, best first:", p->n == 1 ? "The only plan" : "Plans", w);
    else snprintf(t, sizeof t, "%s Hz is not available. Plans for the closest, %s Hz (%+.4g Hz), best first:", w, a, freq_diff(p->actual, p->want));
    SetWindowTextA(p->hHead, t);
    for (int i = 0; i < p->n; i++) {
        const plan_t *q = &p->plan[i];
        if (plan_runs(q)) runs = i;
        snprintf(c[0], sizeof c[0], "%u Hz", q->gps_hz);
        snprintf(c[1], sizeof c[1], "%u x %u", q->n2_hs, q->n2_ls);
        snprintf(c[2], sizeof c[2], "%u x %u", q->n1_hs, q->nc1_ls);
        snprintf(c[3], sizeof c[3], "%.6f GHz", plan_fosc(q) / 1e9);
        snprintf(t, sizeof t, "%c %2d  %-14s %-13s %-13s %-14s %s", runs == i ? '*' : ' ', i + 1, c[0], c[1], c[2], c[3], q->pass == 1 ? "in-spec" : "extended");
        SendMessageA(p->hList, LB_ADDSTRING, 0, (LPARAM)t);
    }
    if (p->n) SendMessageA(p->hList, LB_SETCURSEL, runs > 0 ? runs : 0, 0);
    int may = p->n && g_ui.connected && !g_read_only && !their_ro();
    if (may && g_ui.via) snprintf(who, sizeof who, " It goes through %s.", holder_name());
    snprintf(t, sizeof t, "%s%s%s", runs >= 0 ? "* is the plan in the device. " : "",
             !p->n ? "" : g_read_only ? "Read-only is on (Settings): no plan can be written." : !g_ui.connected ? "No device is connected: no plan can be written."
             : their_ro() ? "The program that has the device is read-only: no plan can be written."
             : "Write to device writes the chosen plan; the output changes straight away.", who);
    SetWindowTextA(p->hNote, t);
    EnableWindow(p->hWrite, may);
    if (p->n) SetFocus(p->hList);
}

static void plans_message(dialog_t *d, UINT m, WPARAM w, LPARAM l)
{
    plans_t *p = d->ctx;
    (void)l;
    if (m == WM_APP_PLANS) plans_fill(p);
    else if (m == WM_COMMAND && LOWORD(w) == IDOK && IsWindowEnabled(p->hWrite)) {
        p->chosen = (int)SendMessageA(p->hList, LB_GETCURSEL, 0, 0) + 1;
        d->done = 1;
    }
}

static void plans_ask(void)
{
    char f[64], t[120];
    freq_t v;
    if (!freq_take(f, sizeof f, &v, "Other plans")) return;
    plans_t *p = calloc(1, sizeof *p);
    dialog_t d = { .message = plans_message, .ctx = p };
    int w = S(590), pad = S(14);
    if (!p || !dialog_open(&d, "Other plans", w, S(330))) { free(p); return; }
    p->refs = 1;
    p->want = v;
    p->to = d.h;
    snprintf(t, sizeof t, "Searching the plans for %s...", f);
    p->hHead = dialog_item(&d, 0, "STATIC", t, 0, 0, NULL, pad, S(12), w - 2 * pad, S(34));
    snprintf(t, sizeof t, "  No  %-14s %-13s %-13s %-14s %s", "GPS reference", "N2", "N1", "Fosc", "VCO range");
    p->hCols = dialog_item(&d, 0, "STATIC", t, 0, 0, hFontMono, pad + S(3), S(50), w - 2 * pad, S(18));
    p->hList = dialog_item(&d, WS_EX_CLIENTEDGE, "LISTBOX", "", LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | WS_VSCROLL | WS_TABSTOP, ID_D_LIST, hFontMono,
                           pad, S(70), w - 2 * pad, S(166));
    p->hNote = dialog_item(&d, 0, "STATIC", "", 0, 0, NULL, pad, S(244), w - 2 * pad, S(34));
    p->hWrite = dialog_item(&d, 0, "BUTTON", "Write to device", BS_DEFPUSHBUTTON | WS_TABSTOP, IDOK, NULL, w - pad - S(230), S(290), S(130), S(28));
    p->hClose = dialog_item(&d, 0, "BUTTON", "Close", BS_PUSHBUTTON | WS_TABSTOP, IDCANCEL, NULL, w - pad - S(90), S(290), S(90), S(28));
    EnableWindow(p->hWrite, FALSE);
    InterlockedIncrement(&p->refs);
    HANDLE th = CreateThread(NULL, 0, plans_search, p, 0, NULL);
    if (th) CloseHandle(th);
    else { plans_drop(p); SetWindowTextA(p->hHead, "The search could not be started."); }
    int stays = dialog_run(&d, p->hClose);
    if (stays && p->chosen > 0 && !read_only_now()) {      /* chosen and written in one step: no second question */
        snprintf(t, sizeof t, "set %s --plan %d -y", f, p->chosen);
        change(t);
    }
    plans_drop(p);
}

/* ------------------------------------------------------------------ */
/* My frequencies                                                       */
/* ------------------------------------------------------------------ */

/* The name as it fits on its button; a longer one ends with "...", and the tip shows it all. */
static void fav_caption(const char *name, char *t, size_t n)
{
    HDC dc = GetDC(g_hwnd);
    HGDIOBJ old = SelectObject(dc, hFontSmall);
    SIZE z;
    size_t k = strlen(name);
    snprintf(t, n, "%.*s", (int)k, name);
    while (k && GetTextExtentPoint32A(dc, t, (int)strlen(t), &z) && z.cx > S(118)) {
        do k--; while (k && ((unsigned char)name[k] & 0xC0) == 0x80);      /* whole UTF-8 characters */
        snprintf(t, n, "%.*s...", (int)k, name);
    }
    SelectObject(dc, old);
    ReleaseDC(g_hwnd, dc);
}

static void favs_show(void)
{
    for (int i = 0; i < FAV_MAX; i++) {
        char t[2 * sizeof g_fav[0].name + 8], fits[sizeof g_fav[0].name + 4], tip[sizeof g_fav[0].name + 48];
        int k = 0;
        TOOLINFOA ti = { .cbSize = TTTOOLINFOA_V2_SIZE, .uFlags = TTF_IDISHWND | TTF_SUBCLASS, .hwnd = g_hwnd, .uId = (UINT_PTR)hFav[i], .lpszText = tip };
        if (i >= g_nfav) { SetWindowTextA(hFav[i], ""); SendMessageA(hFavTip, TTM_DELTOOLA, 0, (LPARAM)&ti); continue; }
        fav_caption(g_fav[i].name, fits, sizeof fits);
        for (const char *p = fits; *p; p++) { if (*p == '&') t[k++] = '&'; t[k++] = *p; }       /* && shows as & */
        t[k] = 0;
        SetWindowTextA(hFav[i], t);
        snprintf(tip, sizeof tip, "%.110s: %.31s", g_fav[i].name, g_fav[i].freq);
        SendMessageA(hFavTip, TTM_DELTOOLA, 0, (LPARAM)&ti);
        SendMessageA(hFavTip, TTM_ADDTOOLA, 0, (LPARAM)&ti);
    }
    SetWindowTextA(hFavLbl, "My frequencies");
}

typedef struct { HWND hName[FAV_MAX], hFreq[FAV_MAX], hNote; int saved; } favs_t;

static void favs_message(dialog_t *d, UINT m, WPARAM w, LPARAM l)
{
    favs_t *v = d->ctx;
    fav_t f[FAV_MAX];
    char t[1200], why[400], raw[100];
    int n = 0;
    (void)l;
    if (m != WM_COMMAND || LOWORD(w) != IDOK) return;
    memset(f, 0, sizeof f);
    for (int i = 0; i < FAV_MAX; i++) {
        win_text(v->hName[i], f[n].name, sizeof f[n].name);
        win_text(v->hFreq[i], raw, sizeof raw);
        freq_clean(raw, f[n].freq, sizeof f[n].freq);
        char *q = f[n].name + strspn(f[n].name, " ");
        memmove(f[n].name, q, strlen(q) + 1);
        for (char *e = f[n].name + strlen(f[n].name); e > f[n].name && e[-1] == ' '; ) *--e = 0;
        if (!f[n].name[0] && !f[n].freq[0]) continue;                      /* an empty line: no button */
        if (!fav_ok(&f[n], why, sizeof why)) {
            snprintf(t, sizeof t, "Line %d: %s", i + 1, !f[n].freq[0] ? "the frequency is missing." : why);
            SetWindowTextA(v->hNote, t);
            fav_t only = f[n];
            snprintf(only.freq, sizeof only.freq, "10M");                  /* which of the two is wrong? */
            SetFocus(fav_ok(&only, why, sizeof why) ? v->hFreq[i] : v->hName[i]);
            return;
        }
        n++;
    }
    int rc = favs_text(f, n, t, sizeof t);
    if (!rc) rc = (int)RegSetKeyValueA(HKEY_CURRENT_USER, THEME_KEY, "Favourites", REG_SZ, t, (DWORD)strlen(t) + 1);
    if (rc) {
        snprintf(t, sizeof t, "The buttons could not be saved in the registry (error %d).", rc);
        SetWindowTextA(v->hNote, t);
        return;
    }
    memcpy(g_fav, f, sizeof g_fav);
    g_nfav = n;
    d->done = v->saved = 1;
}

static void favs_edit(void)
{
    favs_t v = { 0 };
    dialog_t d = { .message = favs_message, .ctx = &v };
    int w = S(500), pad = S(14), y = S(54);
    if (!dialog_open(&d, "My frequencies", w, S(312))) return;
    dialog_item(&d, 0, "STATIC", "Up to six buttons. Frequency: as in the Frequency box, such as 10M, 1000.5 or 100us. An empty line makes no button.",
                0, 0, NULL, pad, S(12), w - 2 * pad, S(36));
    for (int i = 0; i < FAV_MAX; i++, y += S(30)) {
        char t[24];
        snprintf(t, sizeof t, "Name %d", i + 1);
        dialog_item(&d, 0, "STATIC", t, 0, 0, NULL, pad, y + S(4), S(50), S(18));
        v.hName[i] = dialog_item(&d, WS_EX_CLIENTEDGE, "EDIT", i < g_nfav ? g_fav[i].name : "", ES_AUTOHSCROLL | WS_TABSTOP, ID_D_ROW + 2 * i, NULL,
                                 pad + S(54), y, S(186), S(24));
        dialog_item(&d, 0, "STATIC", "Frequency", 0, 0, NULL, pad + S(252), y + S(4), S(64), S(18));
        v.hFreq[i] = dialog_item(&d, WS_EX_CLIENTEDGE, "EDIT", i < g_nfav ? g_fav[i].freq : "", ES_AUTOHSCROLL | WS_TABSTOP, ID_D_ROW + 2 * i + 1, NULL,
                                 pad + S(320), y, S(152), S(24));
        SendMessageA(v.hName[i], EM_LIMITTEXT, FAV_NAME, 0);
        SendMessageA(v.hFreq[i], EM_LIMITTEXT, sizeof g_fav[0].freq - 1, 0);
    }
    v.hNote = dialog_item(&d, 0, "STATIC", "", 0, 0, NULL, pad, S(238), w - 2 * pad, S(32));
    dialog_item(&d, 0, "BUTTON", "Save", BS_DEFPUSHBUTTON | WS_TABSTOP, IDOK, NULL, w - pad - S(190), S(272), S(90), S(28));
    dialog_item(&d, 0, "BUTTON", "Cancel", BS_PUSHBUTTON | WS_TABSTOP, IDCANCEL, NULL, w - pad - S(90), S(272), S(90), S(28));
    if (!dialog_run(&d, v.hName[0]) || !v.saved) return;
    favs_show();
    relayout();
    SetFocus(hFavEdit);
}

/* A click fills the box and calculates, as a preset does; it never writes. */
static void fav_use(int i)
{
    if (i >= g_nfav) return;
    SetWindowTextA(hFreq, g_fav[i].freq);
    SendMessageA(g_hwnd, WM_COMMAND, ID_CALC, 0);
}

/* ------------------------------------------------------------------ */
/* The page                                                             */
/* ------------------------------------------------------------------ */

static void output_create(void)
{
    char t[2048];
    hPlans = mk(0, "BUTTON", "Other plans...", BS_PUSHBUTTON | WS_TABSTOP, ID_PLANS, NULL);
    hResult = mk(0, "STATIC", "", SS_NOPREFIX, 0, NULL);
    hFavLbl = mk(0, "STATIC", "My frequencies", 0, 0, NULL);
    HWND last = hPreset[PRESET_COUNT - 1];
    tab_after(hPlans, hWrite);
    tab_after(hResult, hPlans);
    tab_after(hFavLbl, last);
    last = hFavLbl;
    for (int i = 0; i < FAV_MAX; i++, last = hFav[i - 1]) {
        hFav[i] = mk(0, "BUTTON", "", BS_PUSHBUTTON | WS_TABSTOP, ID_FAV + i, hFontSmall);
        tab_after(hFav[i], last);
    }
    hFavEdit = mk(0, "BUTTON", "Edit...", BS_PUSHBUTTON | WS_TABSTOP, ID_FAV_EDIT, NULL);
    tab_after(hFavEdit, last);
    hFavTip = CreateWindowExA(0, TOOLTIPS_CLASSA, NULL, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, 0, 0, 0, 0, g_hwnd, NULL, GetModuleHandleA(NULL), NULL);
    saved_text("Favourites", t, sizeof t);
    g_nfav = favs_parse(t, g_fav);
    favs_show();
}

/* The two boxes of the Frequency page; returns the y below them. */
static int output_place(int x, int y, int w)
{
    int L = w < S(620) ? w : S(620), ho = S(60), half = (L - S(40)) / 2;
    place(hGrpOut, x, y, L, ho);
    place(hOutput, x + S(14), y + S(26), S(120), S(22));
    place(hDriveLbl, x + S(140), y + S(29), S(36), S(20));
    place(hDrive, x + S(176), y + S(25), S(164), S(200));
    place(hBlink, x + S(356), y + S(26), S(94), S(22));
    int y1 = y + ho + S(8), lx = x + S(112), yy = y1 + S(26);
    place(hFreqLbl, x + S(14), yy + S(4), S(70), S(20));
    place(hFreq, x + S(84), yy, S(136), S(24));
    place(hCalc, x + S(228), yy - S(1), S(90), S(26));
    place(hWrite, x + S(326), yy - S(1), S(122), S(26));
    place(hPlans, x + S(456), yy - S(1), S(110), S(26));
    yy += S(32);
    place(hResult, x + S(14), yy, L - S(28), S(34));       /* two lines */
    yy += S(40);
    place(hCurPlan, x + S(14), yy, half, S(92));
    place(hPreview, x + S(26) + half, yy, half, S(92));
    yy += S(98);
    place(hPresetLbl, x + S(14), yy + S(4), S(96), S(18));
    for (int i = 0; i < PRESET_COUNT; i++) place(hPreset[i], lx + i * S(64), yy, S(60), S(24));
    yy += S(30);
    place(hFavLbl, x + S(14), yy + S(4), S(96), S(18));
    for (int i = 0; i < g_nfav; i++) place(hFav[i], lx + (i % 3) * S(132), yy + (i / 3) * S(28), S(128), S(24));
    place(hFavEdit, lx + (g_nfav ? S(396) : 0), yy - S(1), S(80), S(26));
    yy += g_nfav > 3 ? S(64) : S(36);
    place(hFactory, x + S(14), yy, S(130), S(26));
    place(hSave, x + S(152), yy, S(108), S(26));
    place(hLoad, x + S(268), yy, S(108), S(26));
    yy += S(36);
    place(hGrpFreq, x, y1, L, yy - y1);
    return yy;
}
