/*
 * lbe-mini-gpsdo-control-tui - the "tui" command: a full-screen dashboard with a command line
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../license.txt)
 *
 * Part of the core: lbe-mini-gpsdo-control-core.c includes this file after lbe-mini-gpsdo-control-service.c,
 * so it is NOT compiled on its own and no build line names it. The terminal is reached only through
 * plat.h (plat_term_...): plain VT/xterm sequences, no curses. Rules from TermByte (roadmap section 3.4):
 * works in 80 x 24 without any size from the far end, never needs Ctrl+A, Ctrl+V, Ctrl+P, Ctrl+F, Ctrl+T
 * or Ctrl+W, writes only the cells that changed, honours NO_COLOR, ASCII instead of box drawing when the
 * locale is not UTF-8, and the prompt ends in "> ".
 *
 * Where the data comes from:
 *   - nobody has the device: the tui opens it as its owner with the service's own_...() functions, as the
 *     Windows app does, so other commands can use it through the control channel meanwhile. Commands of its
 *     command line run as sessions (own_job_run) on a thread of their own.
 *   - a service or the app has it: one connection runs the hidden command "tui-feed" there, which sends the
 *     state as text once a second; the command line runs commands through the channel (cli_main on a thread).
 * Both paths fill the screen's model from the same text lines, so there is one parser:
 *   S flags losses reports holdover_s acquiring have_pvt fix sv valid Y M D h m s have_clk drift_ns/s fAcc_ps/s tAcc_ns
 *                                     tAcc is new after 1.0.3 and may be missing; 0 = not known
 *   V n  sys+id:cno:used ...          satellites with a signal
 *   K n  sys+id:el:az:cno:used ...    sky positions
 *   P enabled drive fout_hz num den   output settings, every 2 s; num/den is the exact frequency, sent only when the
 *                                     3 decimals of fout_hz would round it
 *   H text                            a start-up hint
 * The position is never sent nor shown.
 * A command's question ("Write this plan to the device? [y/N]") is answered on the screen; output and drive,
 * which the CLI changes without asking, are asked here first.
 */

#define TUI_LOG   400                    /* lines of command output kept */
#define TUI_LW    240                    /* longest line kept */
#define TUI_IN    240                    /* command line */
#define TUI_HIST  50
#define TUI_MAXW  300
#define TUI_MAXH  120

/* ---- The feed: from reports to text lines ---- */

typedef struct {
    ubx_t u; gpsstate_t g; holdover_t ho; startup_t su;
    int flags, losses, reports, acquiring;
    long ho_s;
} feed_t;

static const char *feed_take(feed_t *f, const BYTE *b, int len)
{
    const char *hint;
    f->reports++;
    f->losses = b[1];
    f->flags = b[2];
    f->ho_s = holdover_update(&f->ho, f->flags, plat_tick_ms());
    f->acquiring = startup_update(&f->su, f->flags, plat_tick_ms(), &hint);
    if (f->flags & 0x80) for (int i = 3; i < len; i++) ubx_feed(&f->u, b[i], &f->g);
    return hint;
}

/* The output settings as a P line, without its line end. */
static void feed_config(char *o, size_t n, const plan_t *p, int en, int drv)
{
    freq_t f = plan_freq(p);
    int k = snprintf(o, n, "P %d %d %.3f", en, drv, plan_fout(p));
    if (1000 % f.den) snprintf(o + k, n - k, " %llu %llu", (unsigned long long)f.num, (unsigned long long)f.den);
}

static char feed_sys(char c) { return isalpha((unsigned char)c) ? c : '?'; }

/* Line 0 = S, 1 = V, 2 = K, with its line end. */
static void feed_line(const feed_t *f, int which, char *o, size_t n)
{
    const gpsstate_t *g = &f->g;
    size_t k = 0;
    if (which == 0)
        k = (size_t)snprintf(o, n, "S %d %d %d %ld %d %d %d %d %d %d %d %d %d %d %d %d %ld %lu %lu", f->flags, f->losses,
                             f->reports, f->ho_s, f->acquiring, g->have_pvt, g->fix, g->num_sv, g->valid, g->year, g->mon,
                             g->day, g->hh, g->mm, g->ss, g->have_clk, g->clk_drift_nss, g->facc_ps,
                             tacc_known(g) ? (unsigned long)g->tacc_ns : 0ul);
    else if (which == 1) {
        k = (size_t)snprintf(o, n, "V %d", g->nsat);
        for (int i = 0; i < g->nsat && k < n; i++)
            k += (size_t)snprintf(o + k, n - k, " %c%d:%d:%d", feed_sys(g->sat_sys[i]), g->sat_id[i], g->sat_cno[i],
                                  g->sat_used_flag[i] ? 1 : 0);
    } else {
        k = (size_t)snprintf(o, n, "K %d", g->nsky);
        for (int i = 0; i < g->nsky && k < n; i++)
            k += (size_t)snprintf(o + k, n - k, " %c%d:%d:%d:%d:%d", feed_sys(g->sky[i].sys), g->sky[i].id, g->sky[i].el,
                                  g->sky[i].az, g->sky[i].cno, g->sky[i].used ? 1 : 0);
    }
    if (k + 2 <= n) { o[k] = '\n'; o[k + 1] = 0; }
}

/* The hidden command "tui-feed": what a tui elsewhere shows, once a second, until it is stopped. */
static int cmd_tui_feed(dev_t_ *d, int seconds)
{
    static _Thread_local feed_t f;
    char t[4096];
    memset(&f, 0, sizeof f);
    break_on();
    ubx_enable(d, 0x07, 1);
    ubx_enable(d, 0x22, 1);
    ubx_enable(d, 0x35, 2);
    ubx_enable(d, 0x30, 2);
    ULONGLONG end = run_end(seconds);
    DWORD last = plat_tick_ms(), cfg = 0;
    int rc = 0, first = 1;
    while (running(end)) {
        int r = input_read(d, 100);
        if (r < 0) { io_eprintf("Read error %lu - device unplugged?\n", plat_last_error()); rc = 1; break; }
        if (r == 1) {
            const char *hint = feed_take(&f, d->inbuf, d->in_len);
            if (hint) io_printf("H %s\n", hint);
        }
        if (plat_tick_ms() - last < 1000) continue;
        last = plat_tick_ms();
        if (f.reports)
            for (int i = 0; i < 3; i++) { feed_line(&f, i, t, sizeof t); io_printf("%s", t); }
        if (first || plat_tick_ms() - cfg >= 2000) {
            plan_t p; int en, drv;
            first = 0;
            cfg = plat_tick_ms();
            if (!read_config(d, &p, &en, &drv)) { feed_config(t, sizeof t, &p, en, drv); io_printf("%s\n", t); }
        }
        io_flush();
    }
    ubx_enable(d, 0x07, 0);
    ubx_enable(d, 0x22, 0);
    ubx_enable(d, 0x35, 0);
    ubx_enable(d, 0x30, 0);
    return rc;
}

/* ---- Command output: a ring of lines, filled by the lbe_io_t hooks from any thread ---- */

enum { LK_OUT, LK_ERR, LK_NOTE, LK_ECHO };

static struct {
    plat_rwlock_t lock;
    char line[TUI_LOG][TUI_LW];
    BYTE kind[TUI_LOG];
    int next, count;
    char part[TUI_LW];                   /* the line not yet ended: a question waits there */
    int npart, pkind;
} L = { .lock = PLAT_RWLOCK_INIT };

static int tui_esc;                      /* g_stop was set by Esc, not by a signal */
static volatile long tui_closed;         /* the screen has gone: output is dropped, questions answered no */

static void log_end_line(void)
{
    memcpy(L.line[L.next], L.part, L.npart);
    L.line[L.next][L.npart] = 0;
    L.kind[L.next] = (BYTE)L.pkind;
    L.next = (L.next + 1) % TUI_LOG;
    if (L.count < TUI_LOG) L.count++;
    L.npart = 0;
}

static void log_put(const char *t, int kind)
{
    if (L.npart && L.pkind != kind) log_end_line();
    L.pkind = kind;
    for (; *t; t++) {
        unsigned char c = (unsigned char)*t;
        if (c == '\n') log_end_line();
        else if (c == '\r') L.npart = 0;          /* a progress line writes over itself */
        else if (c == '\t' || c >= 0x20) {
            if (L.npart < TUI_LW - 1) L.part[L.npart++] = c == '\t' ? ' ' : (char)c;
        }
    }
}

static void log_add(const char *t, int kind)
{
    plat_rwlock_write(&L.lock);
    log_put(t, kind);
    plat_rwlock_write_done(&L.lock);
}

/* Whole lines that are not from the command: they go above the line it has not ended, which may be a question. */
static void log_above(const char *t, int kind)
{
    char part[TUI_LW];
    plat_rwlock_write(&L.lock);
    int n = L.npart, k = L.pkind;
    memcpy(part, L.part, n);
    L.npart = 0;
    log_put(t, kind);
    if (L.npart) log_end_line();
    memcpy(L.part, part, n);
    L.npart = n;
    if (n) L.pkind = k;
    plat_rwlock_write_done(&L.lock);
}

LBE_PRINTF(2, 3) static void log_note(int kind, const char *fmt, ...)
{
    char t[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(t, sizeof t, fmt, ap);
    va_end(ap);
    log_above(t, kind);
}

static int tui_out(const char *fmt, va_list ap)
{
    char t[4600];
    int n = vsnprintf(t, sizeof t, fmt, ap);
    if (!tui_closed) log_add(t, LK_OUT);
    return n;
}

static int tui_err(const char *fmt, va_list ap)
{
    char t[4600];
    int n = vsnprintf(t, sizeof t, fmt, ap);
    if (!tui_closed) log_add(t, LK_ERR);
    return n;
}

static void tui_flush(void) { }

/* ---- The screen's state ---- */

typedef struct {
    int flags, losses, reports, acquiring, have_pvt, fix, sv, valid, y, mo, d, h, mi, s, have_clk;
    long ho_s, drift;
    unsigned long facc, tacc;            /* tacc: 0 = not known */
    int nsat; struct { char sys; int id, cno, used; } sat[64];
    int nsky; struct { char sys; int id, el, az, cno, used; } sky[96];
    int have_cfg, en, drv;
    freq_t fout;
    DWORD when;                          /* when the last S line came; 0 = none yet */
} model_t;

typedef struct {
    plat_thread_t th;
    session_t *s;                        /* the owner's session for it, or NULL: cli_main through the channel */
    int argc, rc;
    char *argv[CH_ARGS + 4];
    char buf[TUI_IN + 8], text[TUI_IN];
    volatile long done;
} tui_job_t;

enum { M_NONE, M_OWNER, M_ENDING, M_CLIENT };
enum { K_UP = 256, K_DOWN, K_LEFT, K_RIGHT, K_HOME, K_END, K_DEL, K_INS, K_PGUP, K_PGDN, K_ESC, K_F1 };   /* K_F1 + 0..11 */
enum { A_RED = 1, A_GREEN, A_YELLOW, A_BLUE, A_MAGENTA, A_CYAN, A_GREY, A_BOLD = 8, A_REV = 16, A_DIM = 32 };

typedef struct { char c[4]; BYTE n, a; } cell_t;

static struct {
    volatile long quit, resized, asking;   /* asking: 1 = a command waits for an answer, 2 = answered */
    char answer[16];
    const char *serial;
    int mode, w, h, utf8, color, full, help, cx, cy, cur_on, last_cx, last_cy;
    ULONGLONG end;
    DWORD retry, sent, cfg_at, sized, esc_at;
    feed_t src;                          /* owner: the reports, as tui-feed reads them */
    model_t m;
    unsigned alarms;
    int alarms_known;
    plat_conn_t *feed;                   /* client: the connection that runs tui-feed */
    frames_t fin;
    char fl[4200];
    int nfl;
    tui_job_t *job;
    char in[TUI_IN];
    int nin, pos;
    char hist[TUI_HIST][TUI_IN];
    int nhist, hpos;
    int scroll;                          /* lines of output scrolled back */
    int local;                           /* a write of output or drive waits for y or n */
    char local_q[TUI_IN + 64], local_cmd[TUI_IN];
    char note[200];
    DWORD note_at;
    unsigned char kb[64];
    int nkb;
} T;

static cell_t scr_back[TUI_MAXW * TUI_MAXH], scr_front[TUI_MAXW * TUI_MAXH];
static char ob[1 << 16];
static int obn;

static struct { const char *h, *v, *tl, *tr, *bl, *br, *dot, *blk[9]; } gl;

/* A command's question: waits on its own thread until the screen has the answer. */
static char *tui_read_line(char *buf, int n)
{
    if (tui_closed) return NULL;
    FLAG_SET(&T.asking, 1);
    while (FLAG_GET(&T.asking) == 1 && !tui_closed && !T.quit) plat_sleep_ms(20);
    int ok = FLAG_GET(&T.asking) == 2;
    if (ok) snprintf(buf, n, "%s\n", T.answer);
    FLAG_SET(&T.asking, 0);
    return ok ? buf : NULL;
}

static void note(const char *fmt, ...) LBE_PRINTF(1, 2);
static void note(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(T.note, sizeof T.note, fmt, ap);
    va_end(ap);
    T.note_at = plat_tick_ms() | 1;
}

/* ---- The model, from feed lines ---- */

static void model_line(const char *l)
{
    model_t *m = &T.m;
    int n, at, k;
    if (l[0] == 'S') m->tacc = 0;                      /* an earlier program does not send it */
    if (l[0] == 'S' && sscanf(l + 1, "%d %d %d %ld %d %d %d %d %d %d %d %d %d %d %d %d %ld %lu %lu", &m->flags, &m->losses,
                              &m->reports, &m->ho_s, &m->acquiring, &m->have_pvt, &m->fix, &m->sv, &m->valid, &m->y,
                              &m->mo, &m->d, &m->h, &m->mi, &m->s, &m->have_clk, &m->drift, &m->facc, &m->tacc) >= 18)
        m->when = plat_tick_ms() | 1;
    else if (l[0] == 'V' && sscanf(l + 1, "%d%n", &n, &at) == 1) {
        const char *p = l + 1 + at;
        m->nsat = 0;
        while (m->nsat < 64 && n-- > 0) {
            char c; int id, cno, used;
            if (sscanf(p, " %c%d:%d:%d%n", &c, &id, &cno, &used, &k) != 4) break;
            p += k;
            m->sat[m->nsat].sys = c; m->sat[m->nsat].id = id; m->sat[m->nsat].cno = cno; m->sat[m->nsat].used = used;
            m->nsat++;
        }
    } else if (l[0] == 'K' && sscanf(l + 1, "%d%n", &n, &at) == 1) {
        const char *p = l + 1 + at;
        m->nsky = 0;
        while (m->nsky < 96 && n-- > 0) {
            char c; int id, el, az, cno, used;
            if (sscanf(p, " %c%d:%d:%d:%d:%d%n", &c, &id, &el, &az, &cno, &used, &k) != 6) break;
            p += k;
            m->sky[m->nsky].sys = c; m->sky[m->nsky].id = id; m->sky[m->nsky].el = el; m->sky[m->nsky].az = az;
            m->sky[m->nsky].cno = cno; m->sky[m->nsky].used = used;
            m->nsky++;
        }
    } else if (l[0] == 'P') {
        int en, drv; double f; unsigned long long num, den;
        int got = sscanf(l + 1, "%d %d %lf %llu %llu", &en, &drv, &f, &num, &den);
        if (got >= 3 && drv >= 0 && drv < 4 && f >= 0 && f < 1e12) {
            m->have_cfg = 1; m->en = en; m->drv = drv;
            m->fout = got == 5 && den ? freq_reduced(num, den) : freq_reduced((uint64_t)(f * 1000 + 0.5), 1000);
        }
    } else if (l[0] == 'H' && l[1] == ' ')
        log_note(LK_NOTE, "%s", l + 2);
}

/* Alarms that come or go are written to the output too, with the time. */
static unsigned model_alarms(const char **names)
{
    static const char *const n[5] = { "no data", "GPS signal lost", "PLL unlocked", "no position fix", "holdover" };
    const model_t *m = &T.m;
    unsigned a = 0;
    if (names) for (int i = 0; i < 5; i++) names[i] = n[i];
    if (!m->when || (int)(plat_tick_ms() - m->when) > 3500) return T.mode == M_NONE ? 0 : 1;
    if ((m->flags & 1) && !m->acquiring) a |= 2;
    if (m->flags & 2) a |= 4;
    if (m->have_pvt && m->fix < 2) a |= 8;
    if (m->ho_s >= 0) a |= 16;
    return a;
}

static void alarm_check(void)
{
    const char *names[5];
    unsigned a = model_alarms(names);
    if (!T.m.when) return;
    if (T.alarms_known && a != T.alarms) {
        plat_tm_t t;
        plat_utc_tm(&t);
        for (int i = 0; i < 5; i++) {
            unsigned b = 1u << i;
            if ((a ^ T.alarms) & b) log_note(a & b ? LK_ERR : LK_NOTE, "%02u:%02u:%02u UTC  %s %s", t.hour, t.min, t.sec,
                                              a & b ? "alarm:" : "cleared:", names[i]);
        }
    }
    T.alarms = a;
    T.alarms_known = 1;
}

/* ---- Owner, client or nothing ---- */

static void feed_close(int retry_ms)
{
    if (T.feed) plat_conn_close(T.feed);
    T.feed = NULL;
    T.mode = M_NONE;
    T.m.when = T.m.have_cfg = 0;                       /* no stale output or drive for F2 and F3 */
    T.retry = plat_tick_ms() + (DWORD)retry_ms;
}

/* Runs tui-feed in the service that has the device. 0 = running. */
static int feed_open(void)
{
    static BYTE q[512];
    int type, len, n = 8, count = 0;
    const BYTE *p;
    plat_conn_t *c;
    if (plat_ctl_connect(&c, g_sim) != 1) return -1;
    T.fin.n = T.fin.used = 0;
    if (fr_get(c, &T.fin, CH_MAX, &type, &p, &len, CH_HELLO_MS) != 1 || type != 'H' || len < 6 || memcmp(p, "LBEC", 4) ||
        p[4] != CH_VERSION || p[5] != (BYTE)g_sim) {
        plat_conn_close(c);
        return -1;
    }
    memcpy(q, "LBEC", 4);
    q[4] = CH_VERSION;
    q[5] = (BYTE)g_sim;
    q[7] = 0;
    const char *args[3] = { "-s", T.serial, "tui-feed" };
    for (int i = T.serial ? 0 : 2; i < 3; i++) {
        size_t k = strlen(args[i]) + 1;
        if (n + k > sizeof q) { plat_conn_close(c); return -1; }
        memcpy(q + n, args[i], k);
        n += (int)k;
        count++;
    }
    q[6] = (BYTE)count;
    if (fr_send(c, 'Q', q, n, CH_SEND_MS)) { plat_conn_close(c); return -1; }
    T.feed = c;
    T.nfl = 0;
    return 0;
}

static void feed_poll(void)
{
    int type = 0, len, r;
    const BYTE *p;
    while ((r = fr_get(T.feed, &T.fin, CH_MAX, &type, &p, &len, 0)) == 1) {
        if (type == 'O')
            for (int i = 0; i < len; i++) {
                if (p[i] == '\n') { T.fl[T.nfl] = 0; model_line(T.fl); T.nfl = 0; }
                else if (T.nfl < (int)sizeof T.fl - 1) T.fl[T.nfl++] = (char)p[i];
            }
        else if (type == 'E') { char t[600]; snprintf(t, sizeof t, "%.*s", len < 590 ? len : 590, (const char *)p); log_above(t, LK_ERR); }
        else if (type == 'C') fr_send(T.feed, 'A', NULL, 0, 1000);
        else if (type == 'X' || type == 'R' || type == 'N') { r = -1; break; }
    }
    if (r < 0) {
        log_note(LK_NOTE, "The service has stopped sending; looking for the device again.");
        feed_close(type == 'R' ? 300 : 1000);
    }
}

static void attach(void)
{
    int r = own_open(T.serial, 'T');
    if (!r) {
        memset(&T.src, 0, sizeof T.src);
        own_need(0x07, 1);
        own_need(0x22, 1);
        own_need(0x35, 2);
        own_need(0x30, 2);
        T.mode = M_OWNER;
        T.sent = plat_tick_ms();
        T.cfg_at = 0;
        log_note(LK_NOTE, "Device opened here%s; other commands can use it through the control channel meanwhile.",
                 g_sim ? " (simulator)" : "");
        return;
    }
    if (r == OWN_IN_USE && !feed_open()) {
        T.mode = M_CLIENT;
        int h = own_holder();
        log_note(LK_NOTE, "%s has the device: the screen and the commands go through its control channel.",
                 h == 'S' ? "A service" : h == 'A' ? "The app" : h == 'T' ? "Another tui" : "Another program");
        return;
    }
    if (T.mode != M_NONE || !T.retry) log_note(LK_NOTE, "No device yet; looking again every 2 s.");
    T.mode = M_NONE;
    T.retry = plat_tick_ms() + 2000;
}

static void owner_step(void)
{
    int r = own_round();
    DWORD now = plat_tick_ms();
    char t[4096];
    if (T.mode == M_ENDING) {
        if (own_ended()) { own_close(); T.mode = M_NONE; T.m.when = T.m.have_cfg = 0; T.retry = now + 2000; }
        return;
    }
    if (r < 0) {
        log_note(LK_ERR, "The device is gone; looking for it again every 2 s.");
        own_stop();
        T.mode = M_ENDING;
        return;
    }
    if (r == 1) {
        dev_t_ *d = own_dev();
        const char *hint = feed_take(&T.src, d->inbuf, d->in_len);
        if (hint) log_note(LK_NOTE, "%s", hint);
    }
    int blink;
    if (own_changed(&blink)) T.cfg_at = 0;
    if (now - T.sent >= 1000 && T.src.reports) {
        T.sent = now;
        for (int i = 0; i < 3; i++) {
            feed_line(&T.src, i, t, sizeof t);
            t[strcspn(t, "\n")] = 0;
            model_line(t);
        }
    }
    if ((!T.cfg_at || now - T.cfg_at >= 2000) && own_try_lock()) {
        plan_t p; int en, drv;
        if (!read_config(own_dev(), &p, &en, &drv) && drv >= 0 && drv < 4) {
            T.m.have_cfg = 1; T.m.en = en; T.m.drv = drv; T.m.fout = plan_freq(&p);
        }
        own_unlock();
        T.cfg_at = now | 1;
    }
}

/* ---- Commands of the command line ---- */

PLAT_THREAD_FN(tui_job_thread)
{
    tui_job_t *j = arg;
    j->rc = j->s ? own_job_run(j->s, j->argc, j->argv) : cli_main(j->argc, j->argv);
    FLAG_SET(&j->done, 1);
    return 0;
}

/* Words of a line, with "..." or '...' around a word that has spaces; in place. */
static int split_words(char *s, char **w, int max)
{
    int n = 0;
    while (*s) {
        while (*s == ' ') s++;
        if (!*s) break;
        if (n == max) return -1;
        if (*s == '"' || *s == '\'') {
            char q = *s++;
            w[n++] = s;
            while (*s && *s != q) s++;
        } else {
            w[n++] = s;
            while (*s && *s != ' ') s++;
        }
        if (*s) *s++ = 0;
    }
    return n;
}

static void job_start(const char *line)
{
    tui_job_t *j = calloc(1, sizeof *j);
    if (!j) return;
    snprintf(j->text, sizeof j->text, "%s", line);
    snprintf(j->buf, sizeof j->buf, "%s", line);
    j->argv[j->argc++] = (char *)"lbe-mini-gpsdo-control-cli";
    if (T.serial && !strstr(line, "-s ")) { j->argv[j->argc++] = (char *)"-s"; j->argv[j->argc++] = (char *)T.serial; }
    int n = split_words(j->buf, j->argv + j->argc, CH_ARGS);
    if (n <= 0) { if (n < 0) note("Too many words."); free(j); return; }
    j->argc += n;
    j->argv[j->argc] = NULL;
    log_note(LK_ECHO, "> %s", line);
    if (T.mode == M_OWNER && !(j->s = own_job())) { note("Too many commands at once; try again."); free(j); return; }
    if (plat_thread_start(&j->th, tui_job_thread, j)) {
        if (j->s) FLAG_SET(&j->s->done, 1);
        log_note(LK_ERR, "Cannot start the command.");
        free(j);
        return;
    }
    plat_thread_detach(j->th);
    T.job = j;
    T.scroll = 0;
}

static void job_check(void)
{
    tui_job_t *j = T.job;
    if (!j || !FLAG_GET(&j->done)) return;
    plat_rwlock_write(&L.lock);
    if (L.npart) log_end_line();                       /* output without a last line end */
    plat_rwlock_write_done(&L.lock);
    if (j->rc) log_note(LK_NOTE, "(exit code %d)", j->rc);
    T.job = NULL;
    free(j);
    g_stop = tui_esc = 0;
    plat_console_on_break(&T.quit);                    /* a command that opened the device itself took Ctrl+C over */
    T.cfg_at = 0;
}

static void job_stop(void)
{
    if (!T.job) return;
    /* the owner frees the session once it is done, maybe before the job's thread ends: only one still listed */
    for (int i = 0; T.job->s && i < CH_SESSIONS; i++) if (svc.s[i] == T.job->s) FLAG_SET(&T.job->s->stop, 1);
    g_stop = 1;
    tui_esc = 1;
    note("Stopping %s ...", T.job->text);
}

static void history_add(const char *line)
{
    if (T.nhist && !strcmp(T.hist[(T.nhist - 1) % TUI_HIST], line)) return;
    snprintf(T.hist[T.nhist % TUI_HIST], TUI_IN, "%s", line);
    T.nhist++;
}

static void set_line(const char *s)
{
    snprintf(T.in, sizeof T.in, "%s", s);
    T.nin = T.pos = (int)strlen(T.in);
}

static void ask_local(const char *cmd, const char *fmt, ...) LBE_PRINTF(2, 3);
static void ask_local(const char *cmd, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(T.local_q, sizeof T.local_q, fmt, ap);
    va_end(ap);
    snprintf(T.local_cmd, sizeof T.local_cmd, "%s", cmd);
    T.local = 1;
}

static void run_line(const char *line)
{
    char copy[TUI_IN], *all[CH_ARGS], **w = all;
    snprintf(copy, sizeof copy, "%s", line);
    int n = split_words(copy, all, CH_ARGS);
    if (n == 0) return;
    while (n > 0) {                                    /* "-s X output off" or "--sim drive 8" asks too */
        int skip = n > 1 && !strcmp(w[0], "-s") ? 2 : !strcmp(w[0], "--sim") || !strcmp(w[0], "--direct") || !strcmp(w[0], "--hide-position") ? 1 : 0;
        if (!skip) break;
        n -= skip;
        w += skip;
    }
    if (n > 0 && (!strcmp(w[0], "quit") || !strcmp(w[0], "exit") || !strcmp(w[0], "q"))) { T.quit = 1; return; }
    if (n > 0 && !strcmp(w[0], "clear")) { plat_rwlock_write(&L.lock); L.count = L.npart = 0; plat_rwlock_write_done(&L.lock); return; }
    if (n > 0 && !strcmp(w[0], "tui")) { note("This is the tui already."); return; }
    if (T.job) { note("A command is running: wait, or press Esc to stop it."); return; }
    int asks = n >= 2 && (!strcmp(w[0], "output") || !strcmp(w[0], "drive"));
    for (int i = 1; i < n; i++)
        if (!strcmp(w[i], "--help") || !strcmp(w[i], "-h") || !strcmp(w[i], "-y") || !strcmp(w[i], "--yes")) asks = 0;
    if (asks && !g_read_only) {
        ask_local(line, "Change the device: %s ?", line);
        return;
    }
    job_start(line);
}

static void complete(void)
{
    const char *found = NULL;
    int many = 0;
    char list[160] = "";
    if (T.pos != T.nin || strchr(T.in, ' ') || !T.nin) return;
    for (int i = 0; i < COMMAND_COUNT; i++) {
        if (strncmp(commands[i].name, T.in, T.nin) || strstr(commands[i].name, "-feed")) continue;
        if (found) many = 1;
        found = commands[i].name;
        size_t k = strlen(list);
        snprintf(list + k, sizeof list - k, "%s ", found);
    }
    if (many) note("%s", list);
    else if (found) { char t[64]; snprintf(t, sizeof t, "%s ", found); set_line(t); }
}

static void key(int k)
{
    if (T.help) { T.help = 0; return; }
    if (FLAG_GET(&T.asking) == 1) {                    /* a command asks */
        if (k == 3) { T.quit = 1; return; }
        if (k != 'y' && k != 'Y' && k != 'n' && k != 'N' && k != K_ESC && k != '\r' && k != '\n') return;
        snprintf(T.answer, sizeof T.answer, "%s", k == 'y' || k == 'Y' ? "y" : "n");
        log_add(T.answer, LK_OUT);
        log_add("\n", LK_OUT);
        FLAG_SET(&T.asking, 2);
        return;
    }
    if (T.local) {                                     /* the tui asks before output or drive */
        if (k == 3) { T.quit = 1; return; }
        if (k == 'y' || k == 'Y') {                  /* asked here, so not by the command */
            T.local = 0;
            size_t c = strlen(T.local_cmd);
            snprintf(T.local_cmd + c, sizeof T.local_cmd - c, " -y");
            job_start(T.local_cmd);
        }
        else if (k == 'n' || k == 'N' || k == K_ESC || k == '\r' || k == '\n') { T.local = 0; note("Not changed."); }
        return;
    }
    int rows = T.h > 24 ? T.h - 24 + 3 : 3;
    if (g_read_only && k >= K_F1 + 1 && k <= K_F1 + 3) { note("Read-only: tui was started with --read-only."); return; }
    switch (k) {
    case 3: case K_F1 + 9: T.quit = 1; return;
    case 4: if (!T.nin) T.quit = 1; return;
    case K_F1: T.help = 1; return;
    case K_F1 + 1:
        if (T.job) note("A command is running: wait, or press Esc to stop it.");
        else if (!T.m.have_cfg) note("The output state is not known yet.");
        else ask_local(T.m.en ? "output off" : "output on", "Turn the output %s ?", T.m.en ? "OFF" : "on");
        return;
    case K_F1 + 2:
        if (T.job) note("A command is running: wait, or press Esc to stop it.");
        else if (!T.m.have_cfg) note("The drive setting is not known yet.");
        else {
            int d = (T.m.drv + 1) % 4;
            char c[32];
            snprintf(c, sizeof c, "drive %d", drive_ma[d]);
            ask_local(c, "Set the drive to %d mA (%+.1f dBm at 10 MHz) ?", drive_ma[d], drive_dbm[d]);
        }
        return;
    case K_F1 + 3: set_line("set "); note("Type a frequency or preset (10M, 28.8M, rtlsdr) and press Enter; it asks before writing."); return;
    case K_F1 + 4: case 12: T.full = 1; return;
    case K_ESC: if (T.job) job_stop(); else { set_line(""); T.hpos = T.nhist; } return;    /* Up starts at the last command again */
    case '\r': case '\n': {
        char line[TUI_IN];
        snprintf(line, sizeof line, "%s", T.in);
        if (line[0]) history_add(line);
        T.hpos = T.nhist;
        set_line("");
        run_line(line);
        return;
    }
    case 127: case 8:
        if (T.pos) { memmove(T.in + T.pos - 1, T.in + T.pos, T.nin - T.pos + 1); T.pos--; T.nin--; }
        return;
    case K_DEL: if (T.pos < T.nin) { memmove(T.in + T.pos, T.in + T.pos + 1, T.nin - T.pos); T.nin--; } return;
    case K_LEFT: if (T.pos) T.pos--; return;
    case K_RIGHT: if (T.pos < T.nin) T.pos++; return;
    case K_HOME: T.pos = 0; return;
    case K_END: case 5: T.pos = T.nin; return;
    case 21: set_line(""); return;
    case 11: T.in[T.nin = T.pos] = 0; return;
    case K_UP:
        if (T.hpos > 0 && T.hpos > T.nhist - TUI_HIST) { T.hpos--; set_line(T.hist[T.hpos % TUI_HIST]); }
        return;
    case K_DOWN:
        if (T.hpos < T.nhist) { T.hpos++; set_line(T.hpos < T.nhist ? T.hist[T.hpos % TUI_HIST] : ""); }
        return;
    case K_PGUP: T.scroll += rows; return;
    case K_PGDN: T.scroll -= rows; if (T.scroll < 0) T.scroll = 0; return;
    case '\t': complete(); return;
    default: break;
    }
    if (!T.nin && (k == 'q' || k == 'Q')) { T.quit = 1; return; }
    if (!T.nin && k == '?') { T.help = 1; return; }
    if (k >= 0x20 && k < 0x7F && T.nin < TUI_IN - 1) {
        memmove(T.in + T.pos + 1, T.in + T.pos, T.nin - T.pos + 1);
        T.in[T.pos++] = (char)k;
        T.nin++;
    }
}

/* Key bytes to keys: VT220 and xterm sequences, with and without modifiers, and the Linux console's F1-F5. */
static void keys_take(int waited)
{
    while (T.nkb > 0) {
        unsigned char *b = T.kb;
        int used = 1, k = b[0];
        if (b[0] == 0x1B) {
            if (T.nkb == 1) {
                if (!waited) return;                   /* maybe the start of a sequence: wait a moment */
                k = K_ESC;
            } else if (b[1] == '[' || b[1] == 'O') {
                int i = 2, p = 0;
                if (b[1] == '[' && T.nkb > 2 && b[2] == '[') {          /* Linux console: ESC [ [ A..E */
                    if (T.nkb < 4) { if (!waited) return; T.nkb = 0; return; }
                    k = b[3] >= 'A' && b[3] <= 'E' ? K_F1 + (b[3] - 'A') : -1;
                    used = 4;
                    goto have;
                }
                while (i < T.nkb && (b[i] < 0x40 || b[i] > 0x7E)) i++;
                if (i == T.nkb) {
                    if (!waited && T.nkb < (int)sizeof T.kb) return;
                    T.nkb = 0;                         /* not a sequence that ends */
                    return;
                }
                for (int j = 2; j < i && b[j] >= '0' && b[j] <= '9'; j++) p = p * 10 + (b[j] - '0');
                used = i + 1;
                switch (b[i]) {
                case 'A': k = K_UP; break;     case 'B': k = K_DOWN; break;
                case 'C': k = K_RIGHT; break;  case 'D': k = K_LEFT; break;
                case 'H': k = K_HOME; break;   case 'F': k = K_END; break;
                case 'P': case 'Q': case 'R': case 'S': k = K_F1 + (b[i] - 'P'); break;
                case '~':
                    k = p == 1 || p == 7 ? K_HOME : p == 4 || p == 8 ? K_END : p == 3 ? K_DEL : p == 2 ? K_INS :
                        p == 5 ? K_PGUP : p == 6 ? K_PGDN : p >= 11 && p <= 15 ? K_F1 + p - 11 :
                        p >= 17 && p <= 21 ? K_F1 + 5 + p - 17 : p == 23 || p == 24 ? K_F1 + 10 + p - 23 : -1;
                    break;
                default: k = -1;
                }
            } else k = K_ESC;                          /* Alt+key: the Esc, then the key */
        }
    have:
        memmove(T.kb, T.kb + used, T.nkb - used);
        T.nkb -= used;
        if (k >= 0) key(k);
    }
}

/* ---- Drawing into the back buffer ---- */

static int u8len(const char *s)
{
    unsigned char c = (unsigned char)*s;
    int n = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
    for (int i = 1; i < n; i++) if (!s[i]) return i;
    return n;
}

static int put_right;                      /* not 0: nothing is written from this column on (the end of a box) */

static int put(int x, int y, const char *s, int a)
{
    int right = put_right && put_right < T.w ? put_right : T.w;
    while (*s && x < right) {
        int k = u8len(s);
        if (x >= 0 && y >= 0 && y < T.h) {
            cell_t *c = &scr_back[y * T.w + x];
            if (k > 1 && !T.utf8) { c->c[0] = '?'; c->n = 1; }
            else { memcpy(c->c, s, k); c->n = (BYTE)k; }
            c->a = (BYTE)a;
        }
        s += k;
        x++;
    }
    return x;
}

static int putf(int x, int y, int a, const char *fmt, ...) LBE_PRINTF(4, 5);
static int putf(int x, int y, int a, const char *fmt, ...)
{
    char t[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(t, sizeof t, fmt, ap);
    va_end(ap);
    return put(x, y, t, a);
}

static void fill(int x, int y, int w, const char *g, int a) { for (int i = 0; i < w; i++) put(x + i, y, g, a); }

static void box(int x, int y, int w, int h, const char *title)
{
    put(x, y, gl.tl, A_GREY);
    fill(x + 1, y, w - 2, gl.h, A_GREY);
    put(x + w - 1, y, gl.tr, A_GREY);
    for (int i = 1; i < h - 1; i++) { put(x, y + i, gl.v, A_GREY); put(x + w - 1, y + i, gl.v, A_GREY); }
    put(x, y + h - 1, gl.bl, A_GREY);
    fill(x + 1, y + h - 1, w - 2, gl.h, A_GREY);
    put(x + w - 1, y + h - 1, gl.br, A_GREY);
    if (title) put(x + 2, y, title, A_BOLD);
}

static int fresh(void) { return T.m.when && (int)(plat_tick_ms() - T.m.when) < 3500; }

/* "10 000 000 Hz", "about 142 857.142857143 Hz": up to 9 decimals, as freq_to_text() gives them. The longest, with 9
   digits before the point and "about", is 30 characters; the box has room for 33. */
static void freq_text(char *t, size_t n, freq_t f)
{
    char d[40], o[60];                                 /* also room for a wrong frequency with 20 digits */
    int k = 0, from = 0;
    freq_to_text(f, d, sizeof d);
    while (d[from] && !isdigit((unsigned char)d[from])) from++;
    int end = from + (int)strspn(d + from, "0123456789");
    for (int i = 0; d[i]; i++) {
        if (i > from && i < end && (end - i) % 3 == 0) o[k++] = ' ';
        o[k++] = d[i];
    }
    o[k] = 0;
    snprintf(t, n, "%s Hz", o);
}

static void draw_status(int x, int y)
{
    const model_t *m = &T.m;
    static const char *fx[] = { "none", "DR", "2D", "3D", "GNSS+DR", "time" };
    const char *names[5];
    char t[64];
    if (!fresh()) {
        put(x, y, T.mode == M_NONE ? "No device: looking for it every 2 s." :
                  T.mode == M_ENDING ? "Closing the device ..." : "Waiting for data ...", A_YELLOW);
    } else {
        put(x, y, "GPS", 0);
        put(x + 7, y, !(m->flags & 1) ? "ok" : m->acquiring ? "ACQUIRING" : "NO SIGNAL",
            !(m->flags & 1) ? A_GREEN : m->acquiring ? A_YELLOW : A_RED | A_BOLD);
        put(x + 19, y, "PLL", 0);
        put(x + 24, y, m->flags & 2 ? "UNLOCKED" : "locked", m->flags & 2 ? A_RED | A_BOLD : A_GREEN);
        putf(x + 33, y, 0, "loss %d", m->losses);
        if (m->have_pvt) {
            put(x, y + 1, "Fix", 0);
            putf(x + 7, y + 1, m->fix >= 2 ? A_GREEN : A_RED, "%s", m->fix >= 0 && m->fix < 6 ? fx[m->fix] : "?");
            putf(x + 19, y + 1, 0, "sv %d used", m->sv);
        } else put(x, y + 1, "Fix    no receiver data yet", A_YELLOW);
        if (m->have_pvt && (m->valid & 3) == 3) putf(x, y + 2, 0, "Time   %04d-%02d-%02d %02d:%02d:%02d UTC", m->y, m->mo, m->d, m->h, m->mi, m->s);
        else put(x, y + 2, "Time   not valid yet", A_YELLOW);
        if (m->have_pvt && (m->valid & 3) == 3 && m->tacc) { tacc_text(t, sizeof t, (uint32_t)m->tacc); putf(x + 31, y + 2, A_GREY, "+-%s", t); }
        if (m->have_clk) putf(x, y + 3, 0, "Drift  %ld ns/s   fAcc %lu ps/s", m->drift, m->facc);
        else put(x, y + 3, "Drift  -", 0);
    }
    if (m->have_cfg) {
        put(x, y + 4, "Output", 0);
        put(x + 7, y + 4, m->en ? "on" : "OFF", m->en ? A_GREEN : A_YELLOW | A_BOLD);
        putf(x + 12, y + 4, 0, "drive %d mA (%+.1f dBm)", drive_ma[m->drv], drive_dbm[m->drv]);
        freq_text(t, sizeof t, m->fout);
        putf(x, y + 5, 0, "Freq   %s", t);
    } else { put(x, y + 4, "Output -", 0); put(x, y + 5, "Freq   -", 0); }
    unsigned a = model_alarms(names);
    put(x, y + 6, "Alarm", 0);
    if (!a) put(x + 7, y + 6, T.mode == M_NONE ? "-" : "none", A_GREEN);
    else {
        /* all of them, or in short words when these are too long for the box: "signal, PLL, fix, holdover 16 s" */
        static const char *const brief[5] = { "no data", "signal", "PLL", "fix", "holdover" };
        int cx = x + 7, len = 0;
        for (int i = 0; i < 5; i++) if (a & (1u << i)) len += (int)strlen(names[i]) + 2;
        if (a & 16) len += snprintf(NULL, 0, " %ld s", T.m.ho_s);
        if (len - 2 > put_right - cx) for (int i = 0; i < 5; i++) names[i] = brief[i];
        for (int i = 0; i < 5; i++) {
            if (!(a & (1u << i))) continue;
            if (cx > x + 7) cx = put(cx, y + 6, ", ", A_RED);
            if (i == 4) cx = putf(cx, y + 6, A_YELLOW | A_BOLD, "holdover %ld s", T.m.ho_s);
            else cx = put(cx, y + 6, names[i], A_RED | A_BOLD);
        }
    }
}

static void draw_sky(int x0, int y0, int iw, int ih)
{
    const double rad = 3.14159265358979 / 180;
    int ry = (ih - 1) / 2, rx = ry * 2, cy = y0 + ry, cx = x0 + iw / 2;
    if (rx > iw / 2 - 2) rx = iw / 2 - 2;
    if (ry < 2 || rx < 4) return;
    for (int a = 0; a < 360; a += ry < 5 ? 15 : 6)
        put(cx + (int)lround(rx * sin(a * rad)), cy - (int)lround(ry * cos(a * rad)), gl.dot, A_GREY);
    if (ry >= 4)
        for (int a = 0; a < 360; a += 30)
            put(cx + (int)lround(rx / 2.0 * sin(a * rad)), cy - (int)lround(ry / 2.0 * cos(a * rad)), gl.dot, A_GREY);
    put(cx, cy, "+", A_GREY);
    put(cx, cy - ry, "N", A_BOLD);
    put(cx, cy + ry, "S", A_GREY);
    put(cx + rx + 1, cy, "E", A_GREY);
    put(cx - rx - 1, cy, "W", A_GREY);
    int used = 0, labels = ry >= 5;
    if (!fresh()) return;
    for (int i = 0; i < T.m.nsky; i++) {
        const int el = T.m.sky[i].el, az = T.m.sky[i].az;
        if (el < 0 || el > 90) continue;
        double r = (90 - el) / 90.0;
        int row = cy - (int)lround(r * ry * cos(az * rad)), col = cx + (int)lround(r * rx * sin(az * rad));
        int u = T.m.sky[i].used, a = u ? A_GREEN | A_BOLD : T.m.sky[i].cno > 0 ? A_YELLOW : A_GREY;
        char sys = u ? T.m.sky[i].sys : (char)tolower((unsigned char)T.m.sky[i].sys);
        used += u;
        if (labels) putf(col - 1, row, a, "%c%02d", sys, T.m.sky[i].id % 100);
        else putf(col, row, a, "%c", sys);
    }
    if (cx - rx - 2 - x0 >= 8) {
        putf(x0, y0, 0, "%d seen", T.m.nsky);
        putf(x0, y0 + 1, A_GREEN, "%d used", used);
    }
}

static int sat_cmp(const void *a, const void *b)
{
    const int *x = a, *y = b;                          /* used, cno, index */
    if (x[0] != y[0]) return y[0] - x[0];
    if (x[1] != y[1]) return y[1] - x[1];
    return x[2] - y[2];
}

static void draw_bars(int x0, int y0, int iw, int ih)
{
    int bh = ih - 2, n = T.m.nsat, max = iw / 4, order[64][3];
    if (!fresh() || !n) { put(x0 + 2, y0 + ih / 2, fresh() ? "No satellite signals yet." : "-", A_GREY); return; }
    for (int i = 0; i < n; i++) { order[i][0] = T.m.sat[i].used; order[i][1] = T.m.sat[i].cno; order[i][2] = i; }
    qsort(order, n, sizeof order[0], sat_cmp);
    if (n > max) n = max;
    for (int k = 0; k < n; k++) {
        int i = order[k][2], cno = T.m.sat[i].cno, x = x0 + k * 4 + 1;
        int a = T.m.sat[i].used ? A_GREEN : cno > 0 ? A_YELLOW : A_GREY;
        int level = cno * bh * 8 / 50;
        if (level > bh * 8) level = bh * 8;
        if (cno > 0 && level < 1) level = 1;
        for (int r = 0; r < bh; r++) {
            int v = level - r * 8;
            if (v <= 0) break;
            fill(x, y0 + bh - 1 - r, 3, gl.blk[v >= 8 ? 8 : v], a);
        }
        putf(x, y0 + bh, a, "%3d", cno);
        putf(x, y0 + bh + 1, T.m.sat[i].used ? A_BOLD : 0, "%c%02d", T.m.sat[i].sys, T.m.sat[i].id % 100);
    }
}

static const char *const help_text[] = {
    "Keys",
    "  F1 or ?         this help (? on an empty command line); any key closes it",
    "  F2              output on or off (asks first)",
    "  F3              next drive strength: 8, 16, 24, 32 mA (asks first)",
    "  F4              frequency: type it after \"set \" and press Enter (asks first)",
    "  F5 or Ctrl+L    draw the whole screen again",
    "  Enter           run the command line: info, status -t 5, sky, plan 10M, ...",
    "  Up, Down        command history       Tab  complete a command name",
    "  Left, Right, Home, End (Ctrl+E), Backspace, Delete, Ctrl+U, Ctrl+K: edit",
    "  PgUp, PgDn      scroll the command output",
    "  Esc             stop the running command, answer no, or clear the line",
    "  y, n            answer a question (Enter or Esc = no)",
    "  q, F10, Ctrl+C  quit (q and Ctrl+D on an empty line)",
    "  Typed commands  quit, exit or q: quit; clear: empty the command output",
    "",
    "Screen",
    "  Sky plot: north up, centre overhead, ring = horizon. G R E B S J = GPS,",
    "  GLONASS, Galileo, BeiDou, SBAS, QZSS; capital = used in the fix, small =",
    "  not used. Bars: signal strength in dBHz, used satellites first.",
    "  Live data keeps coming while a command runs. With a service running, the",
    "  tui uses its control channel; otherwise it opens the device itself.",
};

/* The line of a question: one too long for the screen loses its middle, never its end and the keys. */
static void draw_question(int y, const char *q, const char *end)
{
    int n = (int)strlen(q), max = T.w - (int)strlen(end) - 2;
    if (max < 10) max = 10;
    fill(0, y, T.w, " ", A_REV | A_YELLOW);
    if (n <= max) { putf(0, y, A_REV | A_YELLOW | A_BOLD, " %s%s", q, end); return; }
    int head = (max - 3) / 2, tail = n - (max - 3 - head);
    while (head && ((unsigned char)q[head] & 0xC0) == 0x80) head--;      /* whole UTF-8 characters */
    while (((unsigned char)q[tail] & 0xC0) == 0x80) tail++;
    putf(0, y, A_REV | A_YELLOW | A_BOLD, " %.*s...%s%s", head, q, q + tail, end);
}

static void draw(void)
{
    int W = T.w, H = T.h;
    for (int i = 0; i < W * H; i++) { scr_back[i].c[0] = ' '; scr_back[i].n = 1; scr_back[i].a = 0; }
    T.cur_on = 0;
    if (T.help) {
        int n = (int)(sizeof help_text / sizeof help_text[0]), w = W < 82 ? W : 82, h = n + 2 < H ? n + 2 : H;
        box(0, 0, w, h, " Help ");
        for (int i = 0; i < n && i + 1 < h - 1; i++) put(2, i + 1, help_text[i], i == 0 || i == 15 ? A_BOLD : 0);
        return;
    }
    if (W < 80 || H < 24) {
        putf(0, 0, A_YELLOW, "The dashboard needs 80 x 24; this terminal is %d x %d.", W, H);
        put(0, 1, "Commands still run: type one below, q quits.", 0);
    } else {
        int extra = H - 24, top = 9 + extra / 3, sh = 7 + extra / 3, ly = top + 1 + sh;
        plat_tm_t t;
        plat_utc_tm(&t);
        fill(0, 0, W, " ", A_REV);
        put(1, 0, "LBE-Mini GPSDO Control " MINIGPS_VERSION, A_REV | A_BOLD);
        char r[96];
        snprintf(r, sizeof r, "%s%s   %02u:%02u:%02u UTC ", g_sim ? "simulator   " : "",
                 T.mode == M_OWNER ? "device here" : T.mode == M_CLIENT ? "via service" : T.mode == M_ENDING ? "closing" : "no device",
                 t.hour, t.min, t.sec);
        put(W - (int)strlen(r), 0, r, A_REV);
        box(0, 1, 44, top, " Status ");
        put_right = 43;
        draw_status(2, 2);
        put_right = 0;
        box(44, 1, W - 44, top, " Sky ");
        draw_sky(46, 2, W - 48, top - 2);
        int used = 0, best = 0;
        for (int i = 0; i < T.m.nsat; i++) { used += T.m.sat[i].used; if (T.m.sat[i].cno > best) best = T.m.sat[i].cno; }
        char st[96];
        if (fresh()) snprintf(st, sizeof st, " Satellites: %d used, %d with signal, best %d dBHz ", used, T.m.nsat, best);
        else snprintf(st, sizeof st, " Satellites ");
        box(0, top + 1, W, sh, st);
        draw_bars(1, top + 2, W - 2, sh - 2);
        fill(0, ly, W, gl.h, A_GREY);
        put(2, ly, " Output ", A_BOLD);
        /* command output */
        int rows = H - 3 - ly;
        plat_rwlock_write(&L.lock);
        int total = L.count + (L.npart ? 1 : 0);
        if (T.scroll > total - rows) T.scroll = total - rows > 0 ? total - rows : 0;
        if (T.scroll) putf(W - 30, ly, A_YELLOW, " scrolled back %d (PgDn) ", T.scroll);
        for (int i = 0; i < rows; i++) {
            int idx = total - T.scroll - rows + i;            /* 0 = oldest kept */
            if (idx < 0) continue;
            const char *s;
            int kind;
            if (idx == L.count) { L.part[L.npart] = 0; s = L.part; kind = L.pkind; }
            else { int at = (L.next - L.count + idx + TUI_LOG) % TUI_LOG; s = L.line[at]; kind = L.kind[at]; }
            put(1, ly + 1 + i, s, kind == LK_ERR ? A_RED : kind == LK_NOTE ? A_CYAN : kind == LK_ECHO ? A_BOLD : 0);
        }
        plat_rwlock_write_done(&L.lock);
    }
    /* the line of keys, a question or a note */
    int ky = H - 2;
    if (FLAG_GET(&T.asking) == 1) {
        char q[TUI_LW + 1];
        plat_rwlock_write(&L.lock);
        snprintf(q, sizeof q, "%.*s", L.npart, L.part);
        plat_rwlock_write_done(&L.lock);
        draw_question(ky, q, "  y = yes, n = no ");
    } else if (T.local) draw_question(ky, T.local_q, " [y/N]  y = yes, n = no ");
    else if (T.note_at && plat_tick_ms() - T.note_at < 5000) put(1, ky, T.note, A_CYAN);
    else if (T.job) putf(1, ky, A_YELLOW, "Running: %.*s   (Esc stops it; the screen stays live)", W > 80 ? W - 54 : 26, T.job->text);
    else put(1, ky, "F1 Help  F2 Output  F3 Drive  F4 Frequency  PgUp/PgDn Output  F10 Quit", A_GREY);
    /* the command line; its prompt ends in "> " */
    int px = put(0, H - 1, "> ", A_BOLD), room = W - px - 1;
    int from = T.pos > room ? T.pos - room : 0;
    char vis[TUI_IN];
    snprintf(vis, sizeof vis, "%.*s", room, T.in + from);
    put(px, H - 1, vis, 0);
    T.cx = px + T.pos - from;
    T.cy = H - 1;
    T.cur_on = 1;
}

/* ---- Writing the changed cells ---- */

static void out_flush(void)
{
    if (obn && plat_term_write(ob, obn)) T.quit = 2;      /* the terminal has gone (SSH dropped) */
    obn = 0;
}

static void emit(const char *s, int n)
{
    if (obn + n > (int)sizeof ob) out_flush();
    memcpy(ob + obn, s, n);
    obn += n;
}

static void emits(const char *s) { emit(s, (int)strlen(s)); }

static void sgr(int a)
{
    static const int col[8] = { 0, 31, 32, 33, 34, 35, 36, 90 };
    char t[32];
    int k = snprintf(t, sizeof t, "\x1b[0%s%s%s", a & A_BOLD ? ";1" : "", a & A_DIM ? ";2" : "", a & A_REV ? ";7" : "");
    if (T.color && (a & 7)) k += snprintf(t + k, sizeof t - k, ";%d", col[a & 7]);
    snprintf(t + k, sizeof t - k, "m");
    emits(t);
}

static void present(void)
{
    int changed = 0, ca = -1, cx = -1, cy = -1, W = T.w, H = T.h;
    char t[48];
    if (T.full) {
        emits("\x1b[0m\x1b[2J");
        for (int i = 0; i < W * H; i++) scr_front[i].n = 0;
        T.full = 0;
        T.last_cx = -1;
    }
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            if (x == W - 1 && y == H - 1) continue;      /* the last cell would scroll some terminals */
            cell_t *b = &scr_back[y * W + x], *f = &scr_front[y * W + x];
            if (b->n == f->n && b->a == f->a && !memcmp(b->c, f->c, b->n)) continue;
            if (!changed) { emits("\x1b[?25l"); changed = 1; }
            if (cy != y || cx != x) { snprintf(t, sizeof t, "\x1b[%d;%dH", y + 1, x + 1); emits(t); }
            if (ca != b->a) { sgr(b->a); ca = b->a; }
            emit(b->c, b->n);
            cx = x + 1;
            cy = y;
            *f = *b;
        }
    if (changed || T.cx != T.last_cx || T.cy != T.last_cy) {
        if (ca > 0) emits("\x1b[0m");
        snprintf(t, sizeof t, "\x1b[%d;%dH%s", T.cy + 1, T.cx + 1, T.cur_on ? "\x1b[?25h" : "");
        emits(t);
        T.last_cx = T.cx;
        T.last_cy = T.cy;
    }
    out_flush();
}

static void size_check(void)
{
    int c = 80, r = 24;
    if (!plat_term_size(&c, &r)) { c = 80; r = 24; }      /* plink and ssh-raw:// send no size */
    if (c > TUI_MAXW) c = TUI_MAXW;
    if (r > TUI_MAXH) r = TUI_MAXH;
    if (c < 20) c = 20;
    if (r < 5) r = 5;
    if (c != T.w || r != T.h) { T.w = c; T.h = r; T.full = 1; }
    T.sized = plat_tick_ms();
}

/* ---- The command ---- */

static int cmd_tui(const char *serial, int seconds)
{
    if (plat_term_open()) {                            /* not a terminal: status lines instead */
        char t[16], *av[8];
        int n = 0;
        snprintf(t, sizeof t, "%d", seconds < 0 ? 0 : seconds);
        av[n++] = (char *)"lbe-mini-gpsdo-control-cli";
        if (serial) { av[n++] = (char *)"-s"; av[n++] = (char *)serial; }
        av[n++] = (char *)"status";
        av[n++] = (char *)"-t";
        av[n++] = t;
        av[n] = NULL;
        io_eprintf("tui: not a terminal, so status lines instead (as 'status -t %s').\n", t);
        return cli_main(n, av);
    }
    memset(&T, 0, sizeof T);
    tui_closed = 0;
    L.count = L.npart = L.next = 0;
    T.serial = serial;
    T.end = seconds > 0 ? plat_tick64_ms() + (ULONGLONG)seconds * 1000 : 0;
    T.utf8 = plat_term_utf8();
    const char *nc = getenv("NO_COLOR");
    T.color = !(nc && *nc);
    if (T.utf8) {
        static const char *const b[9] = { "", "\xe2\x96\x81", "\xe2\x96\x82", "\xe2\x96\x83", "\xe2\x96\x84",
                                          "\xe2\x96\x85", "\xe2\x96\x86", "\xe2\x96\x87", "\xe2\x96\x88" };
        gl.h = "\xe2\x94\x80"; gl.v = "\xe2\x94\x82"; gl.tl = "\xe2\x94\x8c"; gl.tr = "\xe2\x94\x90";
        gl.bl = "\xe2\x94\x94"; gl.br = "\xe2\x94\x98"; gl.dot = "\xc2\xb7";
        memcpy(gl.blk, b, sizeof b);
    } else {
        static const char *const b[9] = { "", "_", "_", "_", "=", "=", "=", "=", "#" };
        gl.h = "-"; gl.v = "|"; gl.tl = gl.tr = gl.bl = gl.br = "+"; gl.dot = ".";
        memcpy(gl.blk, b, sizeof b);
    }
    lbe_io_t io = { tui_out, tui_err, tui_read_line, tui_flush, 1 };
    lbe_set_io(&io);
    plat_console_on_break(&T.quit);                    /* SIGTERM, SIGHUP (SSH gone), SIGINT from kill */
    plat_term_on_resize(&T.resized);
    emits("\x1b[?1049h\x1b[?7l\x1b[?25l");
    size_check();
    log_note(LK_NOTE, "Type a command (info, status -t 5, sky, plan 10M) and press Enter. F1 shows the keys.");
    attach();
    while (!T.quit) {
        if (T.mode == M_OWNER || T.mode == M_ENDING) owner_step();
        else if (T.mode == M_CLIENT) feed_poll();
        else if ((int)(plat_tick_ms() - T.retry) >= 0) attach();
        int k, more = 64;                              /* a paste is taken whole, not 64 bytes in each round */
        do {
            k = plat_term_read((char *)T.kb + T.nkb, (int)sizeof T.kb - T.nkb, T.mode == M_OWNER || more < 64 ? 0 : 50);
            if (k > 0) { T.nkb += k; T.esc_at = plat_tick_ms(); }
            keys_take(plat_tick_ms() - T.esc_at > 40);
        } while (k > 0 && --more && !T.quit);
        if (k < 0) { T.quit = 2; break; }              /* the terminal has gone */
        if (T.job && g_stop && !tui_esc) T.quit = 1;   /* SIGTERM or SIGHUP while a command had taken them over */
        job_check();
        alarm_check();
        if (T.resized || plat_tick_ms() - T.sized >= 1000) {
            if (T.resized) T.full = 1;                 /* also when the size is the old one again: the terminal cut the screen */
            T.resized = 0;
            size_check();
        }
        if (T.end && plat_tick64_ms() >= T.end) break;
        if (T.quit) break;
        draw();
        present();
    }
    int gone = T.quit == 2;
    tui_closed = 1;
    if (T.job) job_stop();
    if (!gone) { emits("\x1b[0m\x1b[?7h\x1b[?25h\x1b[?1049l"); out_flush(); }
    obn = 0;
    plat_term_close();
    if (T.mode == M_OWNER || T.mode == M_ENDING) {
        own_stop();
        ULONGLONG t0 = plat_tick64_ms();
        while (!own_ended() && plat_tick64_ms() - t0 < CH_STOP_MS) own_round();
        own_close();
    } else if (T.feed) plat_conn_close(T.feed);
    T.feed = NULL;
    for (int i = 0; i < 150 && T.job && !FLAG_GET(&T.job->done); i++) plat_sleep_ms(20);
    if (!T.job || FLAG_GET(&T.job->done)) lbe_set_io(NULL);
    g_stop = 0;
    return gone ? 1 : 0;
}
