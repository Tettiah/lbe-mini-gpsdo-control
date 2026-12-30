/*
 * pages-dialog.c - a small modal window for the Windows app, and what the pages-*.c files share
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../license.txt)
 *
 * Part of lbe-mini-gpsdo-control.c, which #includes it before on_command(): NOT compiled on its own.
 */

/* Control IDs, messages and the timer of pages-output.c, pages-tests.c and pages-home.c */
enum { ID_PLANS = 700, ID_FAV /* ID_FAV + n */, ID_FAV_EDIT = ID_FAV + FAV_MAX, ID_ANT_NAME, ID_ANT_SEC, ID_ANT_LIST, ID_ANT_DELETE,
       ID_SUR_HOURS, ID_SURVEY, ID_SUR_USE, ID_SELFTEST,
       ID_D_LIST, ID_D_TEXT, ID_D_COPY, ID_D_SAVE, ID_D_ROW /* the last: ID_D_ROW + n */ };
enum { WM_APP_DRIVE = WM_APP + 60, WM_APP_JOB /* a command that a page shows: begins, says a line, has ended */,
       WM_APP_PLANS, WM_APP_ANT, WM_APP_SURVEY };
#define PAGES_TIMER 71

/* ---- The window ---- */

typedef struct dialog {
    HWND h;
    int  done;
    void (*message)(struct dialog *d, UINT m, WPARAM w, LPARAM l);      /* WM_COMMAND and the WM_APP_... messages */
    void *ctx;
} dialog_t;

static LRESULT CALLBACK dialog_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    dialog_t *d = (dialog_t *)GetWindowLongPtrA(h, GWLP_USERDATA);
    char cls[16];
    switch (m) {
    case WM_NCCREATE:
        SetWindowLongPtrA(h, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTA *)l)->lpCreateParams);
        break;
    case WM_ERASEBKGND: {
        RECT r;
        GetClientRect(h, &r);
        FillRect((HDC)w, &r, g_dark ? brDkBg : GetSysColorBrush(COLOR_BTNFACE));
        return 1;
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORLISTBOX:
    case WM_CTLCOLOREDIT: {
        if (!g_dark) break;
        int page = m == WM_CTLCOLORSTATIC && GetClassNameA((HWND)l, cls, sizeof cls) && _stricmp(cls, "Edit");
        SetTextColor((HDC)w, D_TEXT);
        SetBkColor((HDC)w, page ? D_BG : D_EDIT);
        return (LRESULT)(page ? brDkBg : brDkEdit);
    }
    case WM_NOTIFY: {
        const NMHDR *n = (const NMHDR *)l;
        if (n->code == NM_CUSTOMDRAW && GetClassNameA(n->hwndFrom, cls, sizeof cls) && !_stricmp(cls, "Button"))
            return button_draw((const NMCUSTOMDRAW *)l);
        break;
    }
    case DM_GETDEFID: {                               /* Enter: the button that has the focus, else OK */
        HWND f = GetFocus();
        int id = f && GetParent(f) == h && (SendMessageA(f, WM_GETDLGCODE, 0, 0) & DLGC_BUTTON) ? GetDlgCtrlID(f) : IDOK;
        return MAKELRESULT(id, DC_HASDEFID);
    }
    case WM_COMMAND:
        if (LOWORD(w) == IDCANCEL) { if (d) d->done = 1; PostMessageA(h, WM_NULL, 0, 0); return 0; }     /* wakes dialog_run() */
        break;
    case WM_CLOSE:
        if (d) d->done = 1;
        PostMessageA(h, WM_NULL, 0, 0);
        return 0;
    }
    if (d && d->h && (m == WM_COMMAND || m >= WM_APP)) { d->message(d, m, w, l); if (m >= WM_APP) return 0; }
    return DefWindowProcA(h, m, w, l);
}

/* The window with a client area of w x ht, over the app's; its controls come next (dialog_item), then dialog_run(). */
static int dialog_open(dialog_t *d, const char *title, int w, int ht)
{
    static int known;
    if (!known) {
        WNDCLASSEXA c = { .cbSize = sizeof c };
        c.lpfnWndProc = dialog_proc;
        c.hInstance = GetModuleHandleA(NULL);
        c.hCursor = LoadCursor(NULL, IDC_ARROW);
        c.lpszClassName = "MiniGpsDialog";
        known = RegisterClassExA(&c) != 0;
    }
    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN, ex = WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT;
    RECT r = { 0, 0, w, ht }, o;
    AdjustWindowRectEx(&r, style, FALSE, ex);
    GetWindowRect(g_hwnd, &o);
    w = r.right - r.left; ht = r.bottom - r.top;
    HWND h = CreateWindowExA(ex, "MiniGpsDialog", title, style, o.left + (o.right - o.left - w) / 2, o.top + (o.bottom - o.top - ht) / 2,
                             w, ht, g_hwnd, NULL, GetModuleHandleA(NULL), d);
    if (!h) return 0;
    fit_work_area(h);
    d->h = h;
    return 1;
}

static HWND dialog_item(dialog_t *d, DWORD ex, const char *cls, const char *text, DWORD style, int id, HFONT f, int x, int y, int w, int ht)
{
    HWND h = CreateWindowExA(ex, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, ht, d->h, (HMENU)(INT_PTR)id, GetModuleHandleA(NULL), NULL);
    SendMessageA(h, WM_SETFONT, (WPARAM)(f ? f : hFontUI), FALSE);
    return h;
}

/* Shows it and returns when it is closed. The app behind it goes on, only its controls wait. 0 = the app is ending. */
static int dialog_run(dialog_t *d, HWND first)
{
    MSG m;
    HWND h = d->h;
    title_theme(h);
    EnumChildWindows(h, theme_child, 0);
    if (g_dark)
        for (HWND c = GetWindow(h, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) {
            char cls[16];
            if (GetClassNameA(c, cls, sizeof cls) && !_stricmp(cls, "Edit") && (GetWindowLongA(c, GWL_STYLE) & WS_VSCROLL))
                SetWindowTheme(c, L"DarkMode_Explorer", NULL);                 /* the scroll bar */
        }
    EnableWindow(g_hwnd, FALSE);
    ShowWindow(h, SW_SHOW);
    SetFocus(first);
    while (!d->done && IsWindow(h)) {
        BOOL got = GetMessageA(&m, NULL, 0, 0);
        if (got <= 0) { PostQuitMessage((int)m.wParam); break; }
        if (IsDialogMessageA(h, &m)) continue;
        TranslateMessage(&m);
        DispatchMessageA(&m);
    }
    d->h = NULL;                                      /* the app was closed with it open: both windows are gone */
    if (!IsWindow(g_hwnd)) return 0;
    EnableWindow(g_hwnd, TRUE);
    if (IsWindow(h)) DestroyWindow(h);
    return 1;
}

/* ---- Small things ---- */

/* "3 h 12 min", "48 s" */
static void span_text(char *t, size_t n, long long s)
{
    if (s < 60) snprintf(t, n, "%lld s", s);
    else if (s < 3600) s % 60 ? snprintf(t, n, "%lld min %lld s", s / 60, s % 60) : snprintf(t, n, "%lld min", s / 60);
    else if (s < 86400) s / 60 % 60 ? snprintf(t, n, "%lld h %lld min", s / 3600, s / 60 % 60) : snprintf(t, n, "%lld h", s / 3600);
    else s / 3600 % 24 ? snprintf(t, n, "%lld d %lld h", s / 86400, s / 3600 % 24) : snprintf(t, n, "%lld d", s / 86400);
}

/* h comes behind after in the order of the Tab key and of a screen reader. */
static void tab_after(HWND h, HWND after) { SetWindowPos(h, after, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE); }

/* A text for a window of this program, from another thread. */
static void post_text(HWND h, UINT m, WPARAM w, const char *s)
{
    char *t = _strdup(s);
    if (t && !PostMessageA(h, m, w, (LPARAM)t)) free(t);
}
