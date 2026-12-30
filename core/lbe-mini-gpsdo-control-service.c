/*
 * lbe-mini-gpsdo-control-service - one device for several commands: "serve", the control channel, its clients
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../license.txt)
 *
 * Part of the core: lbe-mini-gpsdo-control-core.c includes this file just before cli_main(), so it is NOT
 * compiled on its own and no build line names it.
 *
 * One thread owns the device: the one that runs cmd_serve(), or the app's worker thread through the
 * own_...() functions. It alone reads reports and sends commands, and it never waits for a session.
 * Everything else runs in a session, a thread that executes one ordinary command of the CLI through
 * cli_main(). The service's own servers and CSV log are sessions, so are the commands of the app's
 * terminal, and so is every client. A session has g_ses set, and then the core's lowest layer works differently:
 *   input_read()         takes the reports from a queue the owner fills (the oldest are dropped when full)
 *   feat_set/feat_get    are done by the owner thread on request, one at a time
 *   ubx_enable()         counts who needs a message, and only the last one switches it off
 *   io_printf() etc.     go to the client, or line by line to the service's own output (the app's: to its terminal)
 * dev_lock() keeps one session's commands together: a settings read, or a write and its check.
 *
 * Protocol, version 1. Frames: type, 0, payload length (16 bit, low byte first), payload.
 *   service  H  "LBEC", version, 1 = simulator, program version, 0, serial number       first frame of every connection
 *               then 0, the owner's kind 'S' 'A' 'T', and (after 1.0.3) 'R' = read-only or 'W'
 *   client   Q  "LBEC", version, 1 = simulator, argument count, 1 = file follows, arguments (each ends with 0), file
 *   service  O E  standard output, standard error;  F  bytes for the client's file (log -o, save)
 *            B  warning beep;  C  the question is out, send the answer
 *            N  not the device asked for, open it yourself
 *            R  the service is ending and has done nothing: ask again, until nobody answers any more
 *            X  exit code (32 bit), the last frame
 *   client   A  the answer line, empty = none;  S  stop the command (Ctrl+C)
 * File names in the arguments are only printed: a service neither reads nor writes a file for a client. The same goes
 * for the commands of the web app (-webrun.c), which are sessions too, without a channel.
 *
 * The command app-feed (for programs, not in --help; sub_...() below is its client, both apps its users) sends
 * what a program beside the owner needs to show the device as if it had opened it. It is an ordinary session: it
 * switches its messages on through ubx_enable() like every other, it reads the settings with read_config(), and it
 * sends no other command. All it takes from its client is S; a write is a request of its own, on a connection of
 * its own, with its own question. Its data goes in F frames, one record each: a type byte, then, low byte first,
 *   I  feed version (1), 1 = the owner keeps a history and it will come, firmware (16 bit), product name, 0     first
 *   R  reports, each: when it arrived (64 bit, mono_100ns()), length, the bytes as the device sent them
 *   P  output, drive, then gps_hz n31 n2_hs n2_ls n1_hs nc1_ls nc2_ls bw pass (32 bit each)     at first and when changed
 *   B  the LED blinks: 1, or no longer: 0                                                         when changed
 *   h  length (32 bit) of the history that follows;  H  a piece of it: together the bytes of history.bin. It
 *      comes once, and again if the owner reads its file later (then it replaces the first)
 *   S  the owner's switches, bit 0 = the position is to be hidden, bit 1 = read-only: it refuses changes (an app's
 *      user can switch both at any time)                             at first and when changed
 *   L  "ready to use": looked, locked, from_start, 0, limit in s (32 bit), since (64 bit, plat_tick64_ms(), the same
 *      in every program of this computer); see ready_t                      at first and when changed
 *   A  nothing new, still here (every 2 s without another record)
 * A type a client does not know is left out. The position is in the reports, as in status and in the ubx server, also
 * when it is to be hidden: this is for the same user's apps, which are told so (S) and hide it themselves. An owner
 * without this command answers "Unknown command" and X 2: such a client asks no more, and the protocol stays 1.
 * The feed's own thread sends, with a copy of the history: a slow client loses its oldest reports (CH_REPORTS)
 * and is dropped after CH_SEND_MS; neither the owner thread nor the history waits for it.
 *
 * The service's history (serve --history DIR|on|off) is a part of its own too, cmd_history(): it takes a sample a
 * second, in the app's format and in the same tiers, and writes history.bin while it holds the folder's lock.
 * So are "alerts" (it always runs: the event log needs it too) and "reports", in lbe-mini-gpsdo-control-events.c.
 */

#define CH_VERSION   1
#define CH_MAX       12000               /* longest payload */
#define CH_ARGS      40
#define CH_CLIENTS   16
#define CH_SESSIONS  (CH_CLIENTS + 16)
#define CH_REPORTS   64                  /* reports waiting per session: several seconds */
#define CH_HELLO_MS  5000                /* for the greeting and for the request */
#define CH_SEND_MS   5000                /* a client that does not read for so long is dropped */
#define CH_ANSWER_MS 300000              /* for the answer to a question */
#define CH_RETRY_MS  15000               /* a client waits so long for an ending service to be gone */
#define CH_STOP_MS   10000               /* the sessions' time to end */

/* The history's samples and file are in lbe-mini-gpsdo-control-history.c and -histfile.c, which lbe-mini-gpsdo-control-events.c
   includes: its reports need them too. */

static struct {                          /* the service's history; the rings are guarded by lock */
    plat_rwlock_t lock;
    long on, gen;                        /* gen: 0 = not there yet, counts up each time it was read from the file */
    char base[1100];                     /* the folder that was named last; a device's own may be one in it: history_of() */
    long writer, clear, cleared;         /* writer: 1 the part runs, 2 it saves; clear: 1 delete the history, 2 the sky's map;
                                            cleared: the first was done: 1 with its file, 2 no file is ours, -1 not the file */
    long shift;                          /* seconds from this computer's clock to the time of the samples, see hist_dated() */
} svc_hist = { .lock = PLAT_RWLOCK_INIT };

typedef struct { int n, used; BYTE b[CH_MAX + 4]; } frames_t;

typedef struct webjob webjob_t;          /* a command of the web app: these four are in -webrun.c */
static void webrun_out(webjob_t *j, const char *text, int len);
static int  webrun_file(webjob_t *j, const char *text);
static int  webrun_run(session_t *s);
static void webrun_ended(session_t *s);

struct session {
    plat_thread_t thread;                /* NULL: the app's own */
    const char   *name;                  /* of the service's own part, else NULL */
    plat_conn_t  *conn;                  /* a client's, else NULL */
    webjob_t     *web;                   /* the web app's, else NULL */
    int           argc, rc;
    char         *argv[CH_ARGS + 1];
    char         *text;                  /* the arguments and the file, or NULL */
    const char   *file;                  /* the client's file (load), or NULL */
    long          stop, done, started;
    int           late, refused;         /* came while the service was ending; is told so */
    int           gone, declined, locked, asking, kind, nout;
    char          answer[16];
    int           answered;
    char          out[4096];
    char         *cap;                   /* the web app: its output is collected here, whole up to cap_max */
    size_t        cap_max;
    char          why[240];              /* of the service's own part: its last error line */
    char          known[240];            /* an error that has been told already: it is only tried again */
    BYTE          rate[256];             /* UBX messages this session has on */
    struct { int len; long long mono; BYTE b[256]; } q[CH_REPORTS];     /* guarded by svc.queue */
    int           head, count;
    long long     rx_mono;               /* when the report being worked on arrived */
    long          job;                   /* 1 = asked, 2 = done by the owner */
    int           job_set, job_rc;
    int           told;                  /* it knows that the device is gone */
    unsigned long job_err;
    BYTE          job_buf[256];
    frames_t      in;
};

static struct {
    dev_t_        dev;
    plat_ctl_t   *ctl;                   /* NULL = no channel */
    int           sim, stopping;
    int           kind, holder;          /* who has the device: 'S' service, 'A' app, 'T' tui; holder: of another, 0 = not known */
    int           denied;                /* it is the system service, and this user is not in its group */
    volatile long *quit;                 /* own_give_up_on() */
    session_t    *s[CH_SESSIONS];        /* only the owner thread uses the list */
    long          dead;                  /* the device is gone */
    unsigned long dead_err;              /* and its error, for the sessions' messages */
    volatile long lock;                  /* 1 = somebody works with the settings: ses_lock(), own_try_lock() */
    BYTE          rate[256];             /* what the device was last told; guarded by lock, like the next two */
    BYTE          own[256];              /* what the owner itself needs */
    BYTE          users[CH_SESSIONS + 1][256];     /* how many sessions want a message at rate 1, 2, ... */
    plat_rwlock_t queue, print;          /* the report queues; the service's output */
    int           changed, blink;        /* a client has changed a setting; the LED: 1 on, 0 off, -1 = not changed */
    ready_t       ready;                 /* guarded by queue */
    const char   *known;                 /* for the next session_start() of an own part, see there */
    long          cfg_gen, led;          /* for app-feed: counts changes by any session; the LED as last set, -1 = never */
    struct {                             /* which messages arrive, see svc_watch() */
        int       state, id, left, pos, fix;
        int       fixed;                 /* there has been a fix since the device was opened */
        ULONGLONG round, last[256], next[256];     /* of a message: last seen; not switched on again before */
        BYTE      ever[256];
        DWORD     pause[256];
    } w;
    struct { lockoff_t s; int due, told; DWORD next; } off;    /* own_lockoff() */
} svc = { .queue = PLAT_RWLOCK_INIT, .print = PLAT_RWLOCK_INIT };

/* Which device "serve" has, when several are connected. want and why are guarded by lock; the rest is only changed while no
   part runs. The choice of the web app is kept in web-device.conf, see -webset.c. */
static struct {
    plat_rwlock_t lock;
    char want[192];                      /* the web app asks for this one: the owner thread changes over */
    char why[300];                       /* why the last change did not work, or empty */
    char chosen[192];                    /* the web app's choice, empty = none was made */
    int  fixed;                          /* serial= or -s names it: no choice in the web app */
    int  several;                        /* more than one is known here: an automatic profile has to name its device */
    int  quiet;                          /* changed over in the web app: that applies no profile for "device connected" */
    int  unkept;                         /* the choice could not be saved */
    char first[192];                     /* the one before the first choice: files that were there before are about it */
    int  noted;                          /* first is in the file, or nothing may be written there at the start */
    ULONGLONG look;                      /* when to look for the chosen one again, and the pause before that */
    DWORD pause;
    int  other;                          /* the chosen one is not connected, this one stands in for it */
    long over;                           /* 1 = the parts end because of a change of device */
} svc_dev = { .lock = PLAT_RWLOCK_INIT };

#define FLAG_GET(p)    __atomic_load_n((p), __ATOMIC_ACQUIRE)
#define FLAG_SET(p, v) __atomic_store_n((p), (v), __ATOMIC_RELEASE)

/* ---- Frames ---- */

static int fr_send(plat_conn_t *c, int type, const void *p, int len, DWORD ms)
{
    BYTE b[CH_MAX + 4] = { (BYTE)type, 0, (BYTE)len, (BYTE)(len >> 8) };
    if (len < 0 || len > CH_MAX) return -1;
    if (len) memcpy(b + 4, p, len);
    return plat_conn_send(c, b, len + 4, ms);
}

/* The next whole frame within ms: 1 = there, 0 = not yet, -1 = closed, -2 = not our protocol.
   *p is valid until the next call. */
static int fr_get(plat_conn_t *c, frames_t *f, int max, int *type, const BYTE **p, int *len, DWORD ms)
{
    DWORD t0 = plat_tick_ms();
    if (f->used) { memmove(f->b, f->b + f->used, f->n - f->used); f->n -= f->used; f->used = 0; }
    for (;;) {
        if (f->n >= 4) {
            int l = f->b[2] | f->b[3] << 8;
            if (f->b[1] || l > max) return -2;
            if (f->n >= l + 4) {
                *type = f->b[0]; *p = f->b + 4; *len = l;
                f->used = l + 4;
                return 1;
            }
        }
        DWORD gone = plat_tick_ms() - t0;
        int r = plat_conn_recv(c, f->b + f->n, (int)sizeof f->b - f->n, gone < ms ? ms - gone : 0);
        if (r < 0) return -1;
        if (!r) return 0;
        f->n += r;
    }
}

/* ---- Session: what the core's lowest layer calls (g_ses is set) ---- */

static void ses_flush(void)
{
    session_t *s = g_ses;
    if (!s->nout) return;
    if (s->web) { webrun_out(s->web, s->out, s->nout); s->nout = 0; return; }
    if (s->cap) {
        size_t k = strlen(s->cap);
        snprintf(s->cap + k, s->cap_max - k, "%.*s", s->nout, s->out);
        s->nout = 0;
        return;
    }
    if (s->conn) {
        if (!s->gone && fr_send(s->conn, s->kind, s->out, s->nout, CH_SEND_MS)) s->gone = 1;
        s->nout = 0;
        return;
    }
    /* the service's own part: whole lines, with its name; progress lines (ending in CR) are left out */
    int from = 0;
    for (int i = 0; i < s->nout; i++) {
        if (s->out[i] == '\r') from = i + 1;
        if (s->out[i] != '\n') continue;
        int again = 0;
        if (s->kind == 'E' && i > from) {
            snprintf(s->why, sizeof s->why, "%.*s", i - from, s->out + from);
            again = !strcmp(s->known, s->why);
        }
        if (i > from && !again) {
            session_t *me = g_ses;
            plat_rwlock_write(&svc.print);
            g_ses = NULL;
            (s->kind == 'E' ? io_eprintf : io_printf)("%s: %.*s\n", s->name, i - from, s->out + from);
            io_flush();
            g_ses = me;
            plat_rwlock_write_done(&svc.print);
        }
        from = i + 1;
    }
    s->nout -= from;
    memmove(s->out, s->out + from, s->nout);
    if (s->nout == sizeof s->out) s->nout = 0;         /* a line without end */
}

static int ses_print(int kind, const char *fmt, va_list ap)
{
    session_t *s = g_ses;
    char few[4500], *t = few;                          /* enough for all but the list of commands */
    va_list again;
    va_copy(again, ap);
    int n = vsnprintf(few, sizeof few, fmt, ap);
    if (n >= (int)sizeof few) {
        if ((t = malloc((size_t)n + 1))) vsnprintf(t, (size_t)n + 1, fmt, again);
        else { t = few; n = sizeof few - 1; }
    }
    va_end(again);
    if (n < 0) return n;
    if (s->kind != kind) { ses_flush(); s->nout = 0; }
    s->kind = kind;
    for (int i = 0; i < n; ) {
        int k = (int)sizeof s->out - s->nout;
        if (k > n - i) k = n - i;
        memcpy(s->out + s->nout, t + i, k);
        s->nout += k;
        i += k;
        if (s->nout == sizeof s->out) ses_flush();
    }
    if (t != few) free(t);
    return n;
}

/* Reads what the client sent meanwhile. */
static void ses_listen(DWORD ms)
{
    session_t *s = g_ses;
    int type, len;
    const BYTE *p;
    while (s->conn && !s->gone) {
        int r = fr_get(s->conn, &s->in, 64, &type, &p, &len, ms);
        if (!r) return;
        if (r > 0 && type == 'S') { s->stop = 1; return; }
        if (r > 0 && type == 'A' && s->asking && len < (int)sizeof s->answer) {
            memcpy(s->answer, p, len);
            s->answer[len] = 0;
            s->answered = 1;
            return;
        }
        s->gone = 1;                                   /* closed, or it does not speak the protocol */
    }
}

/* 1 when the session's command should end; the running() of a session. */
static int ses_ended(void)
{
    ses_listen(0);
    return g_ses->gone || FLAG_GET(&g_ses->stop) || (g_app_job && g_stop);
}

static char *ses_ask(char *buf, int n)
{
    session_t *s = g_ses;
    if (!s->conn) return NULL;
    ses_flush();
    s->answered = 0;
    s->asking = 1;
    if (!s->gone && fr_send(s->conn, 'C', NULL, 0, CH_SEND_MS)) s->gone = 1;
    DWORD t0 = plat_tick_ms();
    while (!s->answered && !s->gone && !FLAG_GET(&s->stop) && plat_tick_ms() - t0 < CH_ANSWER_MS) ses_listen(200);
    s->asking = 0;
    if (!s->answered || !s->answer[0]) return NULL;
    snprintf(buf, n, "%s", s->answer);
    return buf;
}

/* 1 when files belong to somebody else: the client at the other end of the channel, or the web app's user. */
static int ses_remote(void) { return g_ses && (g_ses->conn || g_ses->web); }
static int ses_web(void)    { return g_ses && g_ses->web; }

/* 1 when a profile is not read from a file here: the client has sent it, or it is one of the kept ones (cmd_auto()). */
static int ses_has_profile(void) { return ses_remote() || (g_ses && g_ses->file); }

/* A piece of the client's file. */
static int ses_file(const char *text)
{
    session_t *s = g_ses;
    ses_flush();
    if (s->web) return webrun_file(s->web, text);
    if (!s->gone && fr_send(s->conn, 'F', text, (int)strlen(text), CH_SEND_MS)) s->gone = 1;
    return s->gone ? -1 : 0;
}

/* The profile the client has sent along, as profile_text() reads one. */
static int ses_profile_text(char *text)
{
    const char *f = g_ses->file;
    size_t n = f ? strlen(f) : 0;
    if (!f || n > 4095) { io_eprintf("The service reads no files: the client has to send the profile.\n"); return -1; }
    memcpy(text, f, n + 1);
    return (int)n;
}

static void ses_beep(void)
{
    if (g_ses->conn && !g_ses->gone) fr_send(g_ses->conn, 'B', NULL, 0, CH_SEND_MS);
}

static void ses_lock(int on)
{
    if (on) { if (!g_ses->locked++) while (plat_atomic_xchg(&svc.lock, 1)) plat_sleep_ms(2); }
    else if (!--g_ses->locked) plat_atomic_xchg(&svc.lock, 0);
}

/* Has the owner thread send (set) or read a feature report. */
static int ses_feature(int set, BYTE *buf, int len, unsigned long *err)
{
    session_t *s = g_ses;
    ses_lock(1);
    memcpy(s->job_buf, buf, len);
    s->job_set = set;
    FLAG_SET(&s->job, 1);
    while (FLAG_GET(&s->job) != 2) plat_sleep_ms(2);
    if (!set) memcpy(buf, s->job_buf, len);
    *err = s->job_err;
    ses_lock(0);
    return s->job_rc;
}

/* The device sends a message as often as the one that needs it most often wants it: a session, or the owner. */
static int ses_ubx_enable(dev_t_ *d, int id, int rate)
{
    int want = 0, rc = 0;
    BYTE (*users)[256] = svc.users;
    ses_lock(1);
    BYTE *mine = &g_ses->rate[id & 255];
    if (rate > CH_SESSIONS) rate = CH_SESSIONS;
    if (*mine) users[*mine][id & 255]--;
    *mine = (BYTE)rate;
    if (rate) users[rate][id & 255]++;
    for (int r = 1; r <= CH_SESSIONS && !want; r++) if (users[r][id & 255] || svc.own[id & 255] == r) want = r;
    if (want != svc.rate[id & 255]) {
        rc = ubx_rate(d, id, want);
        if (!rc) svc.rate[id & 255] = (BYTE)want;      /* else the next session tries again */
    }
    ses_lock(0);
    return rc;
}

static int ses_open(dev_t_ *d)
{
    memset(d, 0, sizeof *d);
    d->info = svc.dev.info;
    d->in_len = svc.dev.in_len;
    d->feat_len = svc.dev.feat_len;
    d->inbuf = calloc(1, 256);
    return d->inbuf ? 0 : -1;
}

static int ses_input(dev_t_ *d, DWORD ms)
{
    session_t *s = g_ses;
    DWORD t0 = plat_tick_ms();
    ses_flush();
    FLAG_SET(&s->started, 1);
    for (;;) {
        int got = 0;
        plat_rwlock_write(&svc.queue);
        if (s->count) {
            memcpy(d->inbuf, s->q[s->head].b, s->q[s->head].len);
            s->rx_mono = s->q[s->head].mono;
            s->head = (s->head + 1) % CH_REPORTS;
            s->count--;
            got = 1;
        }
        plat_rwlock_write_done(&svc.queue);
        if (got) return 1;
        if (FLAG_GET(&svc.dead)) { s->told = 1; plat_set_last_error(svc.dead_err); return -1; }
        if (plat_tick_ms() - t0 >= ms || FLAG_GET(&s->stop) || (g_app_job && g_stop)) return 0;
        plat_sleep_ms(10);
    }
}

static long long ses_rx_mono(void) { return g_ses->rx_mono; }

/* 1 when more reports wait: input_read() gives one at a time. */
static int ses_waiting(void)
{
    plat_rwlock_read(&svc.queue);
    int n = g_ses->count;
    plat_rwlock_read_done(&svc.queue);
    return n > 0;
}

/* ---- The chrony feed ---- */

#define NTP_EPOCH 94354848000000000LL              /* 1601 to 1900 in 100 ns: ntp_time() counts from 1900 */

/* Samples for chrony's "refclock SOCK", once a second while the time is valid by the NTP server's rule. */
static int cmd_chrony(dev_t_ *d, const char *path, int delay_ms)
{
    static ntp_server_t t;                             /* the NTP server's filter, without its socket */
    ubx_t u = { 0 };
    gpsstate_t g = { 0 };
    memset(&t, 0, sizeof t);
    t.delay_ms = delay_ms;
    t.up = 1;
    ubx_enable(d, 0x07, 1);
    ubx_enable(d, LEAP_MSG, LEAP_RATE);
    io_printf("Samples for chrony go to %s. Waiting for GPS time.\n", path);
    DWORD last = plat_tick_ms();
    long long used = 0;
    int synced = 0, ok_before = -1, rc = 0;
    while (running(0)) {
        int r = input_read(d, 100);
        if (r < 0) { rc = 1; break; }
        if (r == 1 && (d->inbuf[2] & 0x80))
            for (int i = 3; i < d->in_len; i++) ubx_feed(&u, d->inbuf[i], &g);
        ntp_feed(&t, &g);
        long long m0 = mono_100ns(), sys = plat_utc_100ns(), m1 = mono_100ns(), now;
        int ok = ntp_time(&t, m0 + (m1 - m0) / 2, &now, NULL);
        if (ok != synced) {
            synced = ok;
            io_printf(ok ? "GPS time is valid.\n" : "GPS time lost: no samples.\n");
        }
        if (!ok || t.last_mono == used || plat_tick_ms() - last < 1000) continue;
        last = plat_tick_ms();
        used = t.last_mono;
        int sent = !plat_refclock_send(path, sys, (double)(now + NTP_EPOCH - sys) / 1e7, (int)t.leap);
        if (sent != ok_before) {
            ok_before = sent;
            if (sent) io_printf("The chrony socket accepts the samples.\n");
            else io_eprintf("Cannot send to %s (error %lu): is chronyd running with this refclock, and may this user write there?\n",
                            path, plat_last_error());
        }
    }
    ubx_enable(d, 0x07, 0);
    ubx_enable(d, LEAP_MSG, 0);
    t.up = 0;
    return rc;
}

/* ---- The service's history ---- */

static long long hist_utc(void) { return plat_utc_100ns() / 10000000 - 11644473600LL; }

/* Now, by the clock that the samples of the service's history go by: GPS time when this computer's clock is wrong. */
static long long hist_now(void)
{
    long long t = hist_utc();
    hist_sim_clock(&t);
    return t + FLAG_GET(&svc_hist.shift);
}

/* Where the history goes when no folder is named: 1 = t. The simulator has none, and neither has Windows, where
   the folder of the Windows app is that app's. */
static int history_dir(char *t, size_t n, int sim, int system)
{
#ifdef _WIN32
    (void)t; (void)n; (void)sim; (void)system;
    return 0;
#else
    const char *d = getenv(system ? "STATE_DIRECTORY" : "XDG_DATA_HOME"), *home = getenv("HOME");
    if (sim) return 0;
    if (system) snprintf(t, n, "%.*s", d && *d == '/' ? (int)strcspn(d, ":") : 1000,        /* systemd's StateDirectory= */
                         d && *d == '/' ? d : "/var/lib/lbe-mini-gpsdo-control");
    else if (d && *d == '/') snprintf(t, n, "%s/lbe-mini-gpsdo-control", d);
    else if (home && *home == '/') snprintf(t, n, "%s/.local/share/lbe-mini-gpsdo-control", home);      /* the GTK app's */
    else return 0;
    return 1;
#endif
}

/* Writes the history to its file. The rings are locked only while they are copied. */
static int history_save(const char *dir)
{
    size_t n = 0;
    plat_rwlock_read(&svc_hist.lock);
    BYTE *b = hist_pack(&n);
    plat_rwlock_read_done(&svc_hist.lock);
    int bad = !b || hist_write(dir, b, n);
    free(b);
    return bad;
}

static void websky_load(const char *dir);              /* -webdata.c: the sky plot's map, saved with the history */
static void websky_save(const char *dir);
static void websky_forget(const char *dir);

/* The service's part "history": a sample a second, saved every 5 minutes and at the end. It never ends by
   itself: a folder that cannot be used is reported and tried again. */
static int history_of(char *dir, size_t n, const char *serial, int claim);

/* base: the folder that was named; dir is the one in it for this device. */
static int svc_gone(void);

static int cmd_history(dev_t_ *d, const char *base)
{
    char dir[1100];
    static ubx_t u;
    static gpsstate_t g;
    static hdate_t when;
    static char note[2600];
    holdover_t ho = { 0 };
    startup_t su = { 0 };
    void *lock = NULL;
    int rc = 0, flags = 0, told = 0, failed = 0, keep_file = 0, any = 0;
    long ho_s = -1;
    long long last = 0, told_off = 0;
    int off_s = 0, dated = 0, sky = 0;
    DWORD t0 = plat_tick_ms(), got = 0, tried = 0, wait = 0, saved = t0;
    memset(&u, 0, sizeof u);
    memset(&g, 0, sizeof g);
    memset(&when, 0, sizeof when);
    ubx_enable(d, 0x07, 1);
    ubx_enable(d, 0x22, 1);
    ubx_enable(d, 0x35, 2);
    ubx_enable(d, 0x30, 2);
    snprintf(dir, sizeof dir, "%s", base);
    int ours = history_of(dir, sizeof dir, d->info.serial, 1);         /* the folder may come later: decided anew then */
    io_printf("The history is kept in %s.\n", dir);
    FLAG_SET(&svc_hist.clear, 0);
    FLAG_SET(&svc_hist.writer, 1);
    while (running(0)) {
        if (!lock && plat_tick_ms() - tried >= wait) {
            if (!ours) {
                snprintf(dir, sizeof dir, "%s", base);
                ours = !plat_make_dirs(base) && history_of(dir, sizeof dir, d->info.serial, 1);
            }
            int r = !ours || plat_make_dirs(dir) ? -1 : plat_dir_lock(dir, &lock);
            tried = plat_tick_ms();
            wait = r < 0 ? 30000 : 1000;
            if (r == 1) {
                note[0] = 0;
                plat_rwlock_write(&svc_hist.lock);
                keep_file = hist_read(dir, 1, note, sizeof note);
                if (keep_file < 2) keep_file = 0;
                plat_rwlock_write_done(&svc_hist.lock);
                if (note[0]) io_eprintf("%s", note);
                if (keep_file == 3) io_eprintf("It is tried again every minute.\n");
                if (told && !keep_file) io_printf("The history file is free now: saved again from here on.\n");
                saved = plat_tick_ms();
                FLAG_SET(&svc_hist.gen, svc_hist.gen + 1);
            } else if (!told) {
                told = 1;
                if (r < 0) io_eprintf("Cannot use the folder %s (error %lu): no history is saved. It is tried again.\n", dir, plat_last_error());
                else io_eprintf("Another program writes the history in %s. It is saved here once that has ended.\n", dir);
            }
        }
        if (lock && keep_file == 3 && plat_tick_ms() - tried >= 60000) {       /* perhaps its rights have been mended */
            tried = plat_tick_ms();
            plat_rwlock_write(&svc_hist.lock);
            keep_file = hist_read(dir, 1, note, sizeof note);
            plat_rwlock_write_done(&svc_hist.lock);
            if (keep_file < 3) {
                if (keep_file) io_eprintf("%s", note);
                if (keep_file == 1) keep_file = 0;
                io_printf("The history file can be read now%s.\n", keep_file ? "" : ": saved again from here on");
                saved = tried;
                FLAG_SET(&svc_hist.gen, svc_hist.gen + 1);
            }
        }
        if (lock && svc_hist.writer == 1) FLAG_SET(&svc_hist.writer, 2);
        if (lock && !sky && dated) { websky_load(dir); sky = 1; }      /* how old its trails are is only known now */
        if (FLAG_GET(&svc_hist.clear)) {       /* from the web app */
            long what = plat_atomic_xchg(&svc_hist.clear, 0);
            if (what & 1) {
                char path[1200];
                plat_rwlock_write(&svc_hist.lock);
                hist_reset();
                plat_rwlock_write_done(&svc_hist.lock);
                when.nheld = 0;
                hist_path(path, sizeof path, dir, "history.bin");
                int bad = lock && plat_file_there(path) && plat_file_remove(path);
                if (lock && !bad) keep_file = 0;
                FLAG_SET(&svc_hist.gen, svc_hist.gen + 1);         /* the apps beside this service get the empty one */
                FLAG_SET(&svc_hist.cleared, bad ? -1 : lock ? 1 : 2);
            }
            if (lock && what & 2) websky_forget(dir);
        }
        if (!lock && !svc_hist.gen && plat_tick_ms() - t0 > 5000) FLAG_SET(&svc_hist.gen, 1);     /* clients get what is there */
        int r = input_read(d, 100);
        if (r < 0) { rc = 1; break; }
        if (r == 1) {
            const char *hint;
            any = 1;
            got = plat_tick_ms();
            flags = d->inbuf[2];
            ho_s = holdover_update(&ho, flags, got);
            startup_update(&su, flags, got, &hint);
            if (flags & 0x80) for (int i = 3; i < d->in_len; i++) ubx_feed(&u, d->inbuf[i], &g);
        }
        long long utc = hist_utc();
        int off = hist_sim_clock(&utc);
        if (any && utc != last && plat_tick_ms() - got < 2000) {
            sample_t s;
            last = utc;
            hist_sample(&s, 0, plat_tick_ms(), &g, flags, &su, ho_s);
            plat_rwlock_write(&svc_hist.lock);
            hist_dated(&when, &s, utc, plat_tick64_ms(), &g, !off && plat_clock_synced());
            plat_rwlock_write_done(&svc_hist.lock);
            FLAG_SET(&svc_hist.shift, (long)when.shift);
            dated = !when.nheld;
            /* not at once: at the start something may still set the clock */
            off_s = when.shift ? off_s + 1 : 0;
            if (off_s == 120 && llabs(when.shift - told_off) > 60) {
                told_off = when.shift;
                io_printf("This computer's clock is %lld s %s. The history goes by GPS time.\n", llabs(when.shift), when.shift > 0 ? "slow" : "fast");
            }
        }
        if (lock && !keep_file && plat_tick_ms() - saved >= 300000) {
            saved = plat_tick_ms();
            int bad = history_save(dir);
            if (bad && !failed) io_eprintf("Cannot write the history in %s (error %lu). It is tried again.\n", dir, plat_last_error());
            if (!bad && failed) io_printf("The history is saved again.\n");
            failed = bad;
            if (sky) websky_save(dir);
        }
    }
    /* The device went away: a second without lock as the last sample. systemd may start the service again only after the
       device has locked again, and the history must not join that lock to the one from before. It counts as a start-up,
       not as a loss. */
    if (any && svc_gone() && hist_newest()) {
        sample_t s = { .utc = hist_newest() + 1, .n = 1, .pll_unlocked_s = 1, .startup = 2, .edge = EDGE_KNOWN, .best = -1, .avg = -1, .used = -1, .seen = -1 };
        plat_rwlock_write(&svc_hist.lock);
        hist_feed(&s);
        plat_rwlock_write_done(&svc_hist.lock);
    }
    if (lock && !keep_file && history_save(dir))
        io_eprintf("Cannot write the history in %s (error %lu).\n", dir, plat_last_error());
    if (lock && !keep_file && sky) websky_save(dir);
    FLAG_SET(&svc_hist.writer, 0);
    FLAG_SET(&svc_hist.shift, 0);
    plat_dir_unlock(lock);
    ubx_enable(d, 0x07, 0);
    ubx_enable(d, 0x22, 0);
    ubx_enable(d, 0x35, 0);
    ubx_enable(d, 0x30, 0);
    return rc;
}

/* For the reports: the rings may be read. */
static void svc_hist_read(int on) { if (on) plat_rwlock_read(&svc_hist.lock); else plat_rwlock_read_done(&svc_hist.lock); }
static int  svc_hist_there(void)  { return FLAG_GET(&svc_hist.gen) > 0; }
static int  svc_gone(void)        { return FLAG_GET(&svc.dead) != 0; }

/* ---- app-feed: the owner's reports, settings and history for another program ---- */

static BYTE *put_le(BYTE *p, uint64_t v, int bytes)
{
    while (bytes--) { *p++ = (BYTE)v; v >>= 8; }
    return p;
}
static uint64_t get_le(const BYTE *p, int bytes)
{
    uint64_t v = 0;
    while (bytes--) v = v << 8 | p[bytes];
    return v;
}

#define FEED_VERSION 1
#define FEED_PLAN(p) uint32_t *const plan[9] = { &(p)->gps_hz, &(p)->n31, &(p)->n2_hs, &(p)->n2_ls, &(p)->n1_hs, \
                                                 &(p)->nc1_ls, &(p)->nc2_ls, &(p)->bw, NULL }    /* the order of record P */

static int cmd_app_feed(dev_t_ *d)
{
    static const int need[6][2] = { { 0x07, 1 }, { 0x22, 1 }, { 0x04, 1 }, { 0x35, 2 }, { 0x30, 2 }, { LEAP_MSG, LEAP_RATE } };    /* as the app itself */
    session_t *s = g_ses;
    BYTE *b = malloc(CH_MAX), *hist = NULL, *p;
    size_t size = 0, at = 0;
    long cfg = -1, led = -1, gen = 0;
    int sw = -1;                                       /* always sent once: the greeting is older */
    ready_t ready = { 0 }, told = { 0 };
    DWORD sent, cfg_try = plat_tick_ms() - 2000;
    int rc = 0, r;
    if (!b) return 1;
#define FEED_SEND(end) do { ses_flush(); sent = plat_tick_ms(); \
                            if (!s->gone && fr_send(s->conn, 'F', b, (int)((end) - b), CH_SEND_MS)) s->gone = 1; } while (0)
    for (int i = 0; i < 6; i++) ubx_enable(d, need[i][0], need[i][1]);
    b[0] = 'I';
    b[1] = FEED_VERSION;
    b[2] = (BYTE)FLAG_GET(&svc_hist.on);
    p = put_le(b + 3, d->info.version, 2);
    FEED_SEND(p + snprintf((char *)p, 500, "%s", d->info.product) + 1);
    while (running(0)) {
        long now = FLAG_GET(&svc.cfg_gen);
        if (now != cfg && plat_tick_ms() - cfg_try >= 1000) {
            plan_t q;
            int en, drv;
            cfg_try = plat_tick_ms();
            if (!read_config(d, &q, &en, &drv)) {      /* waits while a session is in the middle of a change */
                FEED_PLAN(&q);
                cfg = now;
                cfg_try -= 1000;
                b[0] = 'P'; b[1] = (BYTE)en; b[2] = (BYTE)drv;
                p = b + 3;
                for (int i = 0; i < 8; i++) p = put_le(p, *plan[i], 4);
                FEED_SEND(put_le(p, (uint32_t)q.pass, 4));
            }
        }
        if ((now = FLAG_GET(&svc.led)) != led) { led = now; b[0] = 'B'; b[1] = (BYTE)led; FEED_SEND(b + 2); }
        int on = (hide_pos() != 0) | (g_read_only != 0) << 1;
        if (on != sw) { sw = on; b[0] = 'S'; b[1] = (BYTE)sw; FEED_SEND(b + 2); }
        if (own_ready(&ready) && (!told.looked || ready.locked != told.locked || ready.since != told.since || ready.limit_s != told.limit_s)) {
            told = ready;
            b[0] = 'L'; b[1] = 1; b[2] = (BYTE)ready.locked; b[3] = (BYTE)ready.from_start; b[4] = 0;
            FEED_SEND(put_le(put_le(b + 5, (uint64_t)ready.limit_s, 4), ready.since, 8));
        }
        if (!hist && FLAG_GET(&svc_hist.on) && FLAG_GET(&svc_hist.gen) != gen) {
            gen = FLAG_GET(&svc_hist.gen);
            plat_rwlock_read(&svc_hist.lock);
            hist = hist_pack(&size);
            plat_rwlock_read_done(&svc_hist.lock);
            at = 0;
            if (hist) { b[0] = 'h'; FEED_SEND(put_le(b + 1, size, 4)); }
        }
        if (hist) {
            size_t k = size - at < CH_MAX - 1 ? size - at : CH_MAX - 1;
            b[0] = 'H';
            memcpy(b + 1, hist + at, k);
            FEED_SEND(b + 1 + k);
            if ((at += k) == size) { free(hist); hist = NULL; }
        }
        b[0] = 'R';
        p = b + 1;
        r = input_read(d, hist ? 0 : 100);
        while (r == 1) {
            p = put_le(p, (uint64_t)ses_rx_mono(), 8);
            *p++ = (BYTE)d->in_len;
            memcpy(p, d->inbuf, d->in_len);
            p += d->in_len;
            if (p - b + 9 + d->in_len > CH_MAX) break;
            r = input_read(d, 0);
        }
        if (p > b + 1) FEED_SEND(p);
        if (r < 0) { rc = 1; break; }
        if (plat_tick_ms() - sent >= 2000) { b[0] = 'A'; FEED_SEND(b + 1); }
    }
#undef FEED_SEND
    for (int i = 0; i < 6; i++) ubx_enable(d, need[i][0], 0);
    free(hist);
    free(b);
    return rc;
}

/* ---- Session threads ---- */

static int cmd_web(dev_t_ *d, int port, int asked);    /* lbe-mini-gpsdo-control-web.c */
static struct { int http; char host[128]; } svc_web;   /* for it: is there a part "http" (it can come and go), and web_host= */
static int cmd_auto(dev_t_ *d);                        /* these two: lbe-mini-gpsdo-control-webset.c */
static int part_ended(const session_t *s);

/* Reads the client's request into s->argv. 1 = done. */
static int ses_request(session_t *s)
{
    BYTE h[256] = { 'L', 'B', 'E', 'C', CH_VERSION, (BYTE)svc.sim };
    int hl = 6 + snprintf((char *)h + 6, sizeof h - 6, "%s%c%s%c%c%c", MINIGPS_VERSION, 0, svc.dev.info.serial, 0,
                          svc.kind ? svc.kind : 'S', g_read_only ? 'R' : 'W'), type, len;     /* version, serial, the owner kind */
    const BYTE *p;
    if (fr_send(s->conn, 'H', h, hl, CH_HELLO_MS)) { s->gone = 1; return 0; }
    DWORD t0 = plat_tick_ms();
    int r;
    do r = fr_get(s->conn, &s->in, CH_MAX, &type, &p, &len, 200);
    while (!r && plat_tick_ms() - t0 < CH_HELLO_MS && !FLAG_GET(&s->stop));
    if (r >= 0 && FLAG_GET(&s->stop)) { s->refused = 1; return 0; }
    if (r <= 0 && r != -2) { s->gone = 1; return 0; }          /* silent or vanished */
    s->rc = 2;
    if (r < 0 || type != 'Q' || len < 8 || memcmp(p, "LBEC", 4) || p[4] != CH_VERSION || p[5] != (BYTE)svc.sim ||
        !p[6] || p[6] >= CH_ARGS || !(s->text = malloc(len + 1))) {
        io_eprintf("The service does not understand this request.\n");
        return 0;
    }
    memcpy(s->text, p, len);
    s->text[len] = 0;
    char *a = s->text + 8, *end = s->text + len;
    s->argv[0] = (char *)"lbe-mini-gpsdo-control-cli";
    s->argc = 1;
    for (int i = 0; i < s->text[6]; i++) {
        size_t k = a < end ? strnlen(a, end - a) : 0;
        if (a + k >= end) { io_eprintf("The service does not understand this request.\n"); return 0; }
        s->argv[s->argc++] = a;
        a += k + 1;
    }
    if (s->text[7]) s->file = a;                       /* ends with the 0 added above */
    return 1;
}

/* What a command may leave behind: the lock, messages it had on, output. */
static void ses_tidy(void)
{
    session_t *s = g_ses;
    dev_t_ d;
    while (s->locked) ses_lock(0);
    if (!ses_open(&d)) {
        for (int i = 0; i < 256; i++) if (s->rate[i]) ses_ubx_enable(&d, i, 0);
        dev_close(&d);
    }
    ses_flush();
}

/* Which of the servers run, for the web app. */
#define SVC_PARTS 4
static struct { const char *name, *what; long on; } svc_parts[SVC_PARTS] = { { "nmea", "NMEA", 0 }, { "ntp", "NTP", 0 }, { "http", "status", 0 }, { "ubx", "UBX", 0 } };

static void svc_part_runs(const char *name, long by)
{
    for (int i = 0; name && i < SVC_PARTS; i++) if (!strcmp(name, svc_parts[i].name)) __atomic_fetch_add(&svc_parts[i].on, by, __ATOMIC_ACQ_REL);
}

PLAT_THREAD_FN(session_thread)
{
    session_t *s = arg;
    dev_t_ d;
    g_ses = s;
    int own = !s->conn && !s->web;
    int chrony = own && !strcmp(s->argv[1], "chrony"), history = own && !strcmp(s->argv[1], "history");
    int alerts = own && !strcmp(s->argv[1], "alerts"), reports = own && !strcmp(s->argv[1], "reports");
    int webapp = own && !strcmp(s->argv[1], "web"), profiles = own && !strcmp(s->argv[1], "auto");
    svc_part_runs(s->name, 1);
    if (s->conn ? !ses_request(s) : 0) ;
    else if (s->web) s->rc = webrun_run(s);
    else if (!chrony && !history && !alerts && !reports && !webapp && !profiles) s->rc = cli_main(s->argc, s->argv);
    else if (!(s->rc = ses_open(&d))) {
        s->rc = profiles ? cmd_auto(&d) : webapp ? cmd_web(&d, atoi(s->argv[2]), atoi(s->argv[3])) : alerts ? cmd_alerts(&d) : reports ? cmd_reports(&d) : chrony ? cmd_chrony(&d, s->argv[2], atoi(s->argv[3])) : cmd_history(&d, s->argv[2]);
        dev_close(&d);
    }
    svc_part_runs(s->name, -1);
    ses_tidy();
    if (s->refused) {
        const BYTE *p;
        int type, len, r = fr_send(s->conn, 'R', NULL, 0, 1000);
        /* the request may still be on its way: it is read, or the client could lose the answer */
        for (DWORD t0 = plat_tick_ms(); r >= 0 && plat_tick_ms() - t0 < 2000; )
            r = fr_get(s->conn, &s->in, CH_MAX, &type, &p, &len, 100);
        plat_conn_close(s->conn);
    } else if (s->conn) {
        BYTE x[4] = { (BYTE)s->rc, (BYTE)(s->rc >> 8), (BYTE)(s->rc >> 16), (BYTE)(s->rc >> 24) };
        if (!s->gone && fr_send(s->conn, s->declined ? 'N' : 'X', x, 4, CH_SEND_MS)) s->gone = 1;
        for (DWORD t0 = plat_tick_ms(); !s->gone && plat_tick_ms() - t0 < 2000; ) ses_listen(100);   /* it closes first */
        plat_conn_close(s->conn);
    } else if (s->web) webrun_ended(s);
    FLAG_SET(&s->done, 1);
    return 0;
}

/* Owner thread. 0 = started. An own part (name) gets a copy of its arguments: the settings they come from may be replaced
   by the web app while it runs. */
static int session_start_as(plat_conn_t *conn, webjob_t *web, const char *name, int argc, char **argv)
{
    int i = 0;
    while (i < CH_SESSIONS && svc.s[i]) i++;
    session_t *s = i < CH_SESSIONS ? calloc(1, sizeof *s) : NULL;
    if (!s) return -1;
    s->conn = conn;
    s->web = web;
    s->stop = s->late = svc.stopping;
    s->name = name;
    s->argc = argc;
    s->rc = 1;
    if (name && svc.known) snprintf(s->known, sizeof s->known, "%s", svc.known);
    size_t room = 1;
    for (int k = 0; k < argc; k++) room += strlen(argv[k]) + 1;
    char *copy = argc ? s->text = malloc(room) : NULL;
    if (argc && !copy) { free(s); return -1; }
    for (int k = 0; k < argc; k++, copy += strlen(copy) + 1) s->argv[k] = strcpy(copy, argv[k]);
    if (plat_thread_start(&s->thread, session_thread, s)) { free(s->text); free(s); return -1; }
    svc.s[i] = s;
    return 0;
}
static int session_start(plat_conn_t *conn, const char *name, int argc, char **argv) { return session_start_as(conn, NULL, name, argc, argv); }

/* ---- serve ---- */

typedef struct {
    int nmea, http, ubx, ntp;                          /* ports, 0 = not wanted */
    const char *web_host;                              /* one more name that the web app answers to */
    int web, web_named;                                /* its port; named in the options: else it is on, and silent without a password */
    int lan, delay, interval, system;
    int off_after;                                     /* minutes, 0 = never */
    const char *log, *chrony, *sentences, *talker, *position, *history;
    int ready_min;                                     /* 0 = the usual time */
    alert_opts_t al;
    int part_lan[4];                                   /* nmea, http, ubx, ntp: 1 = for the network, 2 = not, 0 = as lan says */
    const char *auto_connect, *auto_serial, *auto_time, *auto_time_profile;        /* automatic profiles, NULL = none */
    int no_web_settings, hide, ro;                     /* web_settings=no; --hide-position and --read-only as given */
} serve_t;

/* The sessions' requests to the device. */
static void svc_jobs(void)
{
    for (int i = 0; i < CH_SESSIONS; i++) {
        session_t *s = svc.s[i];
        if (!s || FLAG_GET(&s->job) != 1) continue;
        const BYTE *b = s->job_buf;
        s->job_rc = svc.dead ? -1 : feat_raw(&svc.dev, s->job_set, s->job_buf);
        s->job_err = !s->job_rc ? 0 : !svc.dead ? plat_last_error() : s->told ? 0 : svc.dead_err;    /* 0: no message */
        if (svc.dead) s->told = 1;                     /* one message is enough */
        if (s->job_set && b[1] == CMD_UBX_MSG) svc.w.last[b[7]] = plat_tick64_ms();
        if (s->job_set && !s->job_rc) {
            if (b[1] == CMD_OUTPUT_EN || b[1] == CMD_DRIVE || b[1] == CMD_SET_PLAN) FLAG_SET(&svc.cfg_gen, svc.cfg_gen + 1);
            if (b[1] == CMD_BLINK) FLAG_SET(&svc.led, b[2] & 1);
        }
        if (s->job_set && s->conn && !s->job_rc) {
            if (b[1] == CMD_OUTPUT_EN || b[1] == CMD_DRIVE || b[1] == CMD_SET_PLAN) svc.changed = 1;
            if (b[1] == CMD_BLINK) svc.blink = b[2] & 1;
        }
        FLAG_SET(&s->job, 2);
    }
}

/* Another program that opened the device beside this one (--direct, an earlier version) switches the
   messages off when it ends. A needed message that has been arriving and is missing for 3 s and its
   interval is switched on again; if that does not help, once more after 10 s, 20 s, up to 5 minutes. */
static void svc_watch(int got)
{
    ULONGLONG now = plat_tick64_ms();
    if (now - svc.w.round > 2000)                      /* the first round, or the computer slept: nothing is missing yet */
        for (int i = 0; i < 256; i++) svc.w.last[i] = now;
    svc.w.round = now;
    for (int i = 3; got && (svc.dev.inbuf[2] & 0x80) && i < svc.dev.in_len; i++) {     /* finds the messages' headers */
        BYTE c = svc.dev.inbuf[i];
        switch (svc.w.state) {
        case 0: svc.w.state = c == 0xB5; break;
        case 1: svc.w.state = c == 0x62 ? 2 : c == 0xB5; break;
        case 2: svc.w.state = c == 0x01 ? 3 : 0; break;
        case 3: svc.w.id = c; svc.w.state = 4; break;
        case 4: svc.w.left = c; svc.w.state = 5; break;
        case 5:
            svc.w.left += c * 256;
            svc.w.state = svc.w.left <= 1024 ? 6 : 0;
            if (!svc.w.state) break;
            svc.w.last[svc.w.id] = now;
            svc.w.ever[svc.w.id] = 1;
            svc.w.pause[svc.w.id] = 0;
            svc.w.left += 2;                           /* the checksum */
            svc.w.pos = 0;
            break;
        default:
            if (svc.w.id == 0x07 && svc.w.pos == 20) { svc.w.fix = c; if (c >= 2) svc.w.fixed = 1; }
            svc.w.pos++;
            if (!--svc.w.left) svc.w.state = 0;
        }
    }
    if (svc.w.fix < 2) svc.w.last[0x04] = now;         /* NAV-DOP is only expected with a fix */
    for (int id = 0; id < 256; id++) {
        if (!svc.rate[id] || (!svc.w.ever[id] && id != 0x07)) continue;       /* NAV-PVT: every receiver has it */
        if (now - svc.w.last[id] < 3000 + 1000u * svc.rate[id] || now < svc.w.next[id] || !own_try_lock()) continue;
        BYTE b[256] = { 0, CMD_UBX_MSG, 0x06, 0x01, 0x08, 0x00, 0x01, (BYTE)id, svc.rate[id] };
        if (svc.rate[id]) feat_raw(&svc.dev, 1, b);
        own_unlock();
        svc.w.pause[id] = svc.w.pause[id] ? svc.w.pause[id] * 2 : 10000;
        if (svc.w.pause[id] > 300000) svc.w.pause[id] = 300000;
        svc.w.next[id] = now + svc.w.pause[id];
    }
}

/* One round of the owner thread: a report, and meanwhile the sessions' requests. 1 = there is a report
   in svc.dev.inbuf, 0 = none came, -1 = the device is gone. */
static int svc_round(void)
{
    DWORD t0 = plat_tick_ms();
    int r = 0;
    if (svc.dead) { svc_jobs(); plat_sleep_ms(10); return -1; }
    if (svc.sim) {                                     /* a report every 100 ms */
        while (plat_tick_ms() - t0 < 100) { svc_jobs(); plat_sleep_ms(5); }
        r = input_read(&svc.dev, 0);
    } else
        do { svc_jobs(); r = input_read(&svc.dev, 10); } while (!r && plat_tick_ms() - t0 < 50);
    if (r < 0) {
        svc.dead_err = plat_last_error();
        FLAG_SET(&svc.dead, 1);
        plat_rwlock_write(&svc.queue);
        ready_update(&svc.ready, 0, 0, plat_tick64_ms(), g_ready_limit_s);
        plat_rwlock_write_done(&svc.queue);
        return -1;
    }
    svc_watch(r == 1);
    if (r == 1) {
        long long mono = mono_100ns();
        int len = svc.dev.in_len < 256 ? svc.dev.in_len : 256;
        plat_rwlock_write(&svc.queue);
        ready_update(&svc.ready, svc.dev.inbuf[2], 1, plat_tick64_ms(), g_ready_limit_s);
        for (int i = 0; i < CH_SESSIONS; i++) {
            session_t *s = svc.s[i];
            if (!s) continue;
            if (s->count == CH_REPORTS) { s->head = (s->head + 1) % CH_REPORTS; s->count--; }
            int at = (s->head + s->count++) % CH_REPORTS;
            memcpy(s->q[at].b, svc.dev.inbuf, len);
            s->q[at].len = len;
            s->q[at].mono = mono;
        }
        plat_rwlock_write_done(&svc.queue);
    }
    svc_jobs();
    return r;
}

/* Clears up ended sessions. Returns how many run; *failed gets the name of an own part that has ended. */
static int svc_reap(int *clients, int *starting, const char **failed)
{
    int n = 0;
    *clients = *starting = 0;
    for (int i = 0; i < CH_SESSIONS; i++) {
        session_t *s = svc.s[i];
        if (!s) continue;
        if (FLAG_GET(&s->done)) {
            if (s->thread) plat_thread_join(s->thread);
            if (s->name && !part_ended(s)) *failed = s->name;
            free(s->text);
            free(s);
            svc.s[i] = NULL;
            continue;
        }
        n++;
        if (s->conn) ++*clients;
        else if (!s->web && !FLAG_GET(&s->started)) ++*starting;       /* a web command has no name either: its end is no failure of a part */
    }
    return n;
}

/* Takes the waiting clients, up to CH_CLIENTS. While the service ends they get the answer R. */
static void svc_accept(int clients)
{
    plat_conn_t *c;
    for (; svc.ctl && clients < CH_CLIENTS && (c = plat_ctl_accept(svc.ctl)); clients++)
        if (session_start(c, NULL, 0, NULL)) plat_conn_close(c);
}

/* The device in svc.dev has just been opened. */
static void svc_begin(void)
{
    svc.sim = g_sim;
    svc.stopping = svc.changed = 0;
    svc.blink = svc.led = -1;
    svc.cfg_gen = 0;
    svc.lock = 0;
    FLAG_SET(&svc.dead, 0);
    memset(svc.rate, 0, sizeof svc.rate);
    memset(svc.own, 0, sizeof svc.own);
    memset(svc.users, 0, sizeof svc.users);
    memset(&svc.w, 0, sizeof svc.w);
    memset(&svc.off, 0, sizeof svc.off);
    memset(&svc.ready, 0, sizeof svc.ready);
}

/* ---- The owner's functions, for cmd_serve() and for the app (see the core's header) ---- */

void own_stop(void)
{
    svc.stopping = 1;
    for (int i = 0; i < CH_SESSIONS; i++) if (svc.s[i]) FLAG_SET(&svc.s[i]->stop, 1);
}

int own_ended(void)
{
    int clients, starting, busy = 0;
    const char *failed;
    if (!svc_reap(&clients, &starting, &failed)) return 1;
    for (int i = 0; i < CH_SESSIONS; i++) if (svc.s[i] && !svc.s[i]->late) busy = 1;
    if (busy) svc_accept(clients);                     /* not for the late ones alone, or this might never end */
    return 0;
}

void own_close(void)
{
    for (int i = 0; i < 256 && !svc.dead; i++) if (svc.rate[i]) ubx_rate(&svc.dev, i, 0);
    dev_close(&svc.dev);
    plat_ctl_close(svc.ctl);
    svc.ctl = NULL;
}

void own_give_up_on(volatile long *flag)
{
    svc.quit = flag;
    plat_ctl_give_up_on(flag);
}

/* The serial number of the device a running owner has, and its kind in svc.holder. 1 = got the number, 0 = there is
   no owner, -1 = there is one, but it does not say. */
static int channel_serial(char *t, size_t n)
{
    static frames_t in;
    plat_conn_t *c;
    int type, len, ok = -1, r;
    const BYTE *p;
    svc.holder = svc.denied = 0;
    if ((r = plat_ctl_connect(&c, g_sim)) != 1) {
        if (r == -2) { svc.denied = 1; svc.holder = 'S'; }
        return r ? -1 : 0;
    }
    in.n = in.used = 0;
    DWORD t0 = plat_tick_ms();
    do r = fr_get(c, &in, CH_MAX, &type, &p, &len, 100);
    while (!r && plat_tick_ms() - t0 < CH_HELLO_MS && !(svc.quit && *svc.quit));
    if (r == 1 && type == 'H' && len > 6) {
        int at = 6 + (int)strnlen((const char *)p + 6, len - 6) + 1;
        if (at < len) {
            int sl = (int)strnlen((const char *)p + at, len - at);
            snprintf(t, n, "%.*s", sl, (const char *)p + at);
            ok = 1;
            if (at + sl + 1 < len && strchr("SAT", p[at + sl + 1])) svc.holder = p[at + sl + 1];
        }
    }
    plat_conn_close(c);
    return ok;
}

int own_holder(void) { return svc.holder; }
int own_denied(void) { return svc.denied; }

/* 1 when another owner has the device that is now open, without a channel that this program could see. */
static int owned_elsewhere(void) { return !g_sim && plat_hid_own(svc.dev.hid, svc.dev.info.path); }

int own_open(const char *serial, int kind)
{
    devinfo_t list[16];
    int n = enum_devices(list, 16), r;
    char have[192];
    svc.kind = kind;
    svc.holder = svc.denied = 0;
    if (!n) return OWN_NONE;
    if (!serial && n == 1) serial = list[0].serial;
    /* asked first: the system service has a socket of its own, so this user's being free says nothing about it.
       Several devices and none chosen: dev_open() below says so. */
    r = serial ? channel_serial(have, sizeof have) : 0;
    if (r < 0 || (r && !strcasecmp(have, serial))) return OWN_IN_USE;
    svc.holder = 0;
    /* busy: the owner that answered has another device, and this one goes without a channel; or one has just started */
    if (plat_ctl_listen(&svc.ctl, g_sim, 0) == PLAT_CTL_BUSY && !r) return serial ? OWN_IN_USE : OWN_NONE;
    if ((r = dev_open(&svc.dev, serial)) || owned_elsewhere()) {
        if (!r) dev_close(&svc.dev);
        plat_ctl_close(svc.ctl);
        svc.ctl = NULL;
        return r ? OWN_NONE : OWN_IN_USE;
    }
    svc_begin();
    return 0;
}

dev_t_ *own_dev(void) { return &svc.dev; }

int own_ready(ready_t *r)
{
    plat_rwlock_read(&svc.queue);
    *r = svc.ready;
    plat_rwlock_read_done(&svc.queue);
    if (!ready_fresh(r)) memset(r, 0, sizeof *r);
    return r->looked;
}

void own_lock_since(lock_since_t *l, const ready_t *r)
{
    int how = SINCE_AT_LEAST;
    long long start = 0;
    /* Else the ready state knows it. Before the first fix the device may just have been plugged in: its first reports
       say "locked" too, and the history from before that is about another lock. */
    if (r->looked && r->locked && r->from_start && (svc.w.fixed || !svc.rate[0x07])) {
        plat_rwlock_read(&svc_hist.lock);
        start = hist_lock_start(hist_now(), &how);
        plat_rwlock_read_done(&svc_hist.lock);
        if (start) start -= hist_now() - hist_utc();   /* shown by this computer's clock, as in the Windows app */
    }
    lock_since(l, r, start, how);
}

void own_need(int id, int rate)
{
    svc.own[id & 255] = (BYTE)rate;
    if (!ubx_rate(&svc.dev, id, rate)) svc.rate[id & 255] = (BYTE)rate;
}

int own_round(void)
{
    int clients, starting, r = svc_round();
    const char *failed;
    if (r >= 0 && !svc.stopping) {
        svc_reap(&clients, &starting, &failed);
        svc_accept(clients);
    }
    return r;
}

int  own_try_lock(void) { return !plat_atomic_xchg(&svc.lock, 1); }
void own_unlock(void)   { plat_atomic_xchg(&svc.lock, 0); }

static int svc_kind(void) { return svc.kind; }

/* Switches the output off once the PLL has been without lock for so many minutes; never on again. It waits neither for
   a session that is in the middle of a change nor for the device: then a later round does it. */
int own_lockoff(int minutes, char *text, size_t n)
{
    DWORD now = plat_tick_ms();
    int flags = svc.dev.inbuf[2], en, drv, rc = LOCKOFF_NONE;
    plan_t p;
    if (svc.dead) return LOCKOFF_NONE;
    if (lockoff_update(&svc.off.s, flags, now, minutes)) { svc.off.due = 1; svc.off.told = 0; svc.off.next = now; }
    if (minutes <= 0 || !(flags & 2)) svc.off.due = 0;             /* the lock is back */
    if (!svc.off.due || (int)(now - svc.off.next) < 0 || !own_try_lock()) return LOCKOFF_NONE;
    g_quiet = 1;
    int bad = read_config(&svc.dev, &p, &en, &drv);
    if (!bad && !en) svc.off.due = 0;                              /* off already */
    else if (!bad && g_read_only) {
        svc.off.due = 0;
        rc = LOCKOFF_READ_ONLY;
        snprintf(text, n, "The PLL has been without lock for %d min. The output stays on: read-only.", minutes);
    } else {
        BYTE b[2] = { CMD_OUTPUT_EN, 0 };
        bad = bad || feat_set(&svc.dev, b, 2) || read_config(&svc.dev, &p, &en, &drv) || en;
        svc.off.due = bad;
        if (!bad) {
            rc = LOCKOFF_DONE;
            svc.changed = 1;
            FLAG_SET(&svc.cfg_gen, svc.cfg_gen + 1);
            snprintf(text, n, "Output switched off: the PLL has been without lock for %d min. It stays off until somebody switches it on.", minutes);
        } else {
            svc.off.next = now + 10000;
            if (!svc.off.told) rc = LOCKOFF_FAILED;
            svc.off.told = 1;
            snprintf(text, n, "The PLL has been without lock for %d min, but the output could not be switched off. It is tried again.", minutes);
        }
    }
    g_quiet = 0;
    own_unlock();
    return rc;
}

int own_changed(int *blink)
{
    int c = svc.changed;
    *blink = svc.blink;
    svc.changed = 0;
    svc.blink = -1;
    return c;
}

session_t *own_job(void)
{
    int i = 0;
    while (i < CH_SESSIONS && svc.s[i]) i++;
    return i < CH_SESSIONS ? svc.s[i] = calloc(1, sizeof(session_t)) : NULL;
}

int own_job_run(session_t *s, int argc, char **argv)
{
    g_ses = s;
    g_app_job = 1;
    int rc = cli_main(argc, argv);
    g_ses = s;                                         /* cli_main() leaves the session for another device */
    ses_tidy();
    g_ses = NULL;
    g_app_job = 0;
    FLAG_SET(&s->done, 1);                             /* the owner thread frees it */
    return rc;
}

/* May other computers use this server? */
static int serve_lan(const serve_t *o, const char *name)
{
    int own = o->part_lan[!strcmp(name, "nmea") ? 0 : !strcmp(name, "http") ? 1 : !strcmp(name, "ubx") ? 2 : 3];
    return own ? own == 1 : o->lan;
}

static _Thread_local serve_t *t_serve_check;           /* cli_main() only reads the options of serve into it and starts nothing */

/* The name of a profile kept by the service: never a path. */
static int profile_name_ok(const char *v)
{
    size_t k = strlen(v);
    return k && k <= 40 && *v != '.' && strspn(v, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 -_.") == k;
}

/* The options of serve for the web app: servers one by one, automatic profiles, whether settings may be changed there. 1 = it
   is one of them; why: what is wrong, else empty. */
static int serve_more(const char *a, const char *v, serve_t *o, char *why, size_t n)
{
    static const char *const lan[] = { "--nmea-lan", "--http-lan", "--ubx-lan", "--ntp-lan" };
    int hh, mm, end = 0, on = yes_or_no(v);
    size_t k = strlen(v);
    why[0] = 0;
    for (int i = 0; i < 4; i++) if (!strcmp(a, lan[i])) {
        if (on < 0) snprintf(why, n, "%s takes yes or no", a);
        o->part_lan[i] = on ? 1 : 2;
        return 1;
    }
    if (!strcmp(a, "--web-settings")) {
        if (on < 0) snprintf(why, n, "%s takes yes or no", a);
        o->no_web_settings = !on;
    } else if (!strcmp(a, "--auto-connect-serial")) {
        if (!k || k > 120) snprintf(why, n, "%s takes the serial number that 'list' shows", a);
        o->auto_serial = v;
    } else if (!strcmp(a, "--auto-connect") || !strcmp(a, "--auto-time-profile")) {
        if (!profile_name_ok(v)) snprintf(why, n, "%s takes the name of a profile kept by the service", a);
        *(a[6] == '-' && a[7] == 'c' ? &o->auto_connect : &o->auto_time_profile) = v;
    } else if (!strcmp(a, "--auto-time")) {
        if (sscanf(v, "%2d:%2d%n", &hh, &mm, &end) != 2 || v[end] || hh < 0 || hh > 23 || mm < 0 || mm > 59)
            snprintf(why, n, "%s takes the time as HH:MM, for example 06:00", a);
        o->auto_time = v;
    } else return 0;
    return 1;
}

/* The CSV log: a device other than the first has its serial number in the name, gpsdo-SERIAL.csv. */
static void device_tag(char *t, size_t n);
static char *log_name(char *t, size_t n, const char *name)
{
    char tag[100];
    device_tag(tag, sizeof tag);
    const char *end = name + strlen(name), *dot = strrchr(name, '.');
    if (!strncmp(name, "/dev/", 5) && strncmp(name, "/dev/shm/", 9)) *tag = 0;       /* no file; /dev/shm is a disk in memory */
    if (!dot || strpbrk(dot, "/\\")) dot = end;
    if (*tag) snprintf(t, n, "%.*s-%s%s", (int)(dot - name), name, tag, dot);
    else snprintf(t, n, "%s", name);
    return t;
}

/* Starts one of the service's own parts: an ordinary command with these arguments. */
static int serve_part(const serve_t *o, const char *name, int port)
{
    char file[1200];
    char num[2][16];
    int k = 0;
    char *v[CH_ARGS] = { (char *)"lbe-mini-gpsdo-control-cli", (char *)name };
    int n = 2;
    snprintf(num[k], sizeof num[0], "%d", port);
    if (!strcmp(name, "chrony")) { v[n++] = (char *)o->chrony; v[n++] = num[k++]; }
    else if (!strcmp(name, "history")) v[n++] = (char *)o->history;
    else if (!strcmp(name, "web")) { v[n++] = num[k++]; v[n++] = (char *)(o->web_named ? "1" : "0"); }
    else if (!strcmp(name, "alerts") || !strcmp(name, "reports") || !strcmp(name, "auto")) ;   /* they read svc_al and wauto */
    else if (!strcmp(name, "log")) { v[n++] = (char *)"-i"; v[n++] = num[k++]; v[n++] = (char *)"-o"; v[n++] = log_name(file, sizeof file, o->log); }
    else {
        v[n++] = (char *)"-p"; v[n++] = num[k++];
        if (serve_lan(o, name)) v[n++] = (char *)"--lan";
        if (!strcmp(name, "ntp")) {
            snprintf(num[k], sizeof num[0], "%d", o->delay);
            v[n++] = (char *)"--delay"; v[n++] = num[k++];
        }
        if (!strcmp(name, "nmea")) {
            if (o->sentences) { v[n++] = (char *)"--sentences"; v[n++] = (char *)o->sentences; }
            if (o->talker) { v[n++] = (char *)"--talker"; v[n++] = (char *)o->talker; }
            if (o->position) { v[n++] = (char *)"--position"; v[n++] = (char *)o->position; }
        }
    }
    return session_start(NULL, name, n, v);
}

/* 1 = on or yes, 0 = off or no, -1 = neither. */
static int yes_or_no(const char *v) { return !strcasecmp(v, "yes") ? 1 : !strcasecmp(v, "no") ? 0 : onoff(v); }

/* A serial number as a part of a file name. */
static void serial_name(char *t, size_t n, const char *serial)
{
    size_t k = 0;
    for (const char *p = serial; *p && k + 1 < n; p++) t[k++] = isalnum((unsigned char)*p) || *p == '-' || *p == '_' ? *p : '_';
    t[k] = 0;
}

/* Every device has a history of its own. The one that a folder was first used for keeps it, history-device.txt names that one;
   others have a folder device-SERIAL in it, and dir becomes that. claim: this is the time to write the note. A history from
   before there were notes is given to nobody while there are several devices: it could be any one's. "?" in the note keeps it
   that way, whatever is connected later. 0 = not known whose the folder is, so it must not be used. */
static int history_of(char *dir, size_t n, const char *serial, int claim)
{
    char path[1300], own[1200], owner[192], safe[100], line[200];
    serial_name(safe, sizeof safe, serial);
    if (!*safe) return 1;
    if (strlen(dir) + strlen(safe) + 9 >= n || strlen(dir) + strlen(safe) + 9 >= sizeof own) return 0;
    snprintf(own, sizeof own, "%s/device-%s", dir, safe);
    if (history_owner(owner, sizeof owner, dir)) {
        if (!*owner) return 0;
        if (!strcasecmp(owner, serial)) return 1;
        memcpy(dir, own, strlen(own) + 1);             /* its length was asked above */
        return 1;
    }
    hist_path(path, sizeof path, dir, "history.bin");
    int old = plat_file_there(path), nobody = old && svc_dev.several && !svc_dev.fixed;
    hist_path(path, sizeof path, own, "history.bin");
    if (plat_file_there(path)) nobody = 1;             /* it has one of its own already */
    if (claim && (old || !nobody)) {
        snprintf(line, sizeof line, "%s\n", nobody ? "?" : serial);
        if (plat_make_dirs(dir) || hist_write_as(dir, "history-device.txt", (const BYTE *)line, strlen(line))) return 0;
        if (nobody) io_printf("The history in %s is from before there were several devices. It is left as it is; write the serial number\n"
                              "of its device into history-device.txt there to go on with it.\n", dir);
    }
    if (nobody) memcpy(dir, own, strlen(own) + 1);
    return 1;
}

static void webdevice_read(void);                      /* svc_dev.chosen and .first from and to its file */
static int  webdevice_write(void);

/* "report" on the command line: the history of the device that is meant, in place of the folder's own. named: the folder was
   given, perhaps a copy from another computer. 0 = it is not known whose the history is. */
static int report_folder(char *dir, size_t n, const char *serial, int system, int named)
{
    char have[192] = "", root[1100], path[1200];
    devinfo_t list[16];
    int all = enum_devices(list, 16);
    if (serial) snprintf(have, sizeof have, "%s", serial);
    else if (channel_serial(have, sizeof have) != 1) {
        svc_system = system;
        webdevice_read();
        snprintf(have, sizeof have, "%s", svc_dev.chosen);
        if (!*have && all == 1) snprintf(have, sizeof have, "%s", list[0].serial);
    }
    for (int i = 0; i < all; i++) if (!strcasecmp(list[i].serial, have)) snprintf(have, sizeof have, "%s", list[i].serial);      /* as the folder is spelled */
    history_owner(period_dev, sizeof period_dev, dir);
    if (!strcmp(period_dev, "?")) period_dev[0] = 0;
    snprintf(root, sizeof root, "%s", dir);
    if (!*have) return 1;
    if (!history_of(dir, n, have, 0)) return 0;
    if (!strcmp(dir, root)) return 1;
    hist_path(path, sizeof path, dir, "history.bin");
    int own = plat_file_there(path);
    hist_path(path, sizeof path, root, "history.bin");
    if (named && !serial && !own && plat_file_there(path)) snprintf(dir, n, "%s", root);
    else snprintf(period_dev, sizeof period_dev, "%s", have);
    return 1;
}

/* For the files that cannot say which device a line is about: empty for the first one, or the serial number. */
static void device_tag(char *t, size_t n)
{
    *t = 0;
    if (*svc_dev.first && strcasecmp(svc_dev.first, svc.dev.info.serial)) serial_name(t, n, svc.dev.info.serial);
}

/* The one that the files from before are about: as was written down once, or whose the history is. Else device_first_now(). */
static const char *serve_history(const serve_t *o);
static void device_first(const serve_t *o)
{
    char owner[192] = "";
    webdevice_read();
    if (*svc_dev.first) return;
    if (serve_history(o)) history_owner(owner, sizeof owner, svc_hist.base);
    if (strcmp(owner, "?")) snprintf(svc_dev.first, sizeof svc_dev.first, "%s", owner);
}

/* The first start: the device in use is the first one. Written down only where it matters. */
static void device_first_now(const serve_t *o)
{
    if (!*svc_dev.first) snprintf(svc_dev.first, sizeof svc_dev.first, "%s", svc.dev.info.serial);
    if (!svc_dev.noted && (svc_dev.several || o->log)) webdevice_write();
}

/* The folder for --history: NULL and "on" the usual one, "off" none ("yes", "1", "no" and "0" as well, as for lan=). */
static const char *serve_history(const serve_t *o)
{
    static char dir[1100];
    const char *h = o->history;
    int on = !h ? 1 : yes_or_no(h);
    if (!on) return NULL;
    if (on > 0 && !history_dir(dir, sizeof dir, g_sim, o->system)) {
        if (h) io_eprintf("No history is kept: there is no usual folder for it here. Name one with --history DIR.\n");
        return NULL;
    }
    if (on < 0) {
        if (strlen(h) >= sizeof dir) { io_eprintf("No history is kept: the name of its folder is too long.\n"); return NULL; }
        snprintf(dir, sizeof dir, "%s", h);
        size_t n = strlen(dir);                        /* without a separator at the end, as the apps name it */
        while (n > 3 && (dir[n - 1] == '/' || dir[n - 1] == '\\')) dir[--n] = 0;
    }
    snprintf(svc_hist.base, sizeof svc_hist.base, "%s", dir);
    if (hist_alloc()) return dir;
    io_eprintf("No history is kept: not enough memory.\n");
    return NULL;
}

static void webrun_owner(void);                        /* -webrun.c and -webset.c: what only the owner thread may do, every round */
static void webset_owner(serve_t *o);
static void serve_now(serve_t *o, const serve_t *given);       /* the settings in force, with the folder of this device's history */
static int parts_begin(const serve_t *o);              /* starts the service's own parts; 0 = done */
static void parts_forget(void);                        /* ... and what they left behind, before another device */
static int  webdevice_write(void);

static int serial_cmp(const void *a, const void *b) { return strcasecmp(((const devinfo_t *)a)->serial, ((const devinfo_t *)b)->serial); }

/* Is a device with this serial number connected? all: how many there are. */
static int device_there(const char *serial, int *all)
{
    devinfo_t list[16];
    int n = enum_devices(list, 16), there = 0;
    for (int i = 0; i < n; i++) there |= !strcasecmp(list[i].serial, serial);
    if (all) *all = n;
    return there;
}

/* The device to serve when none was named: the web app's choice; the only one; else the first by its serial number, so that the
   web app can be reached and another one chosen. 0 = t has it, 1 = no need to name it, or there is none. */
static int device_free(const char *serial);
static int device_pick(char *t, size_t n)
{
    devinfo_t list[16];
    int all, i = 0;
    svc_dev.other = 0;
    svc_dev.several = *svc_dev.chosen != 0;            /* a choice is only made between two */
    if (*svc_dev.chosen) {
        /* at the start of the computer they do not come all at once */
        ULONGLONG until = plat_tick64_ms() + 3000;     /* less than a client waits for an answer */
        while (!device_there(svc_dev.chosen, &all) && all && plat_tick64_ms() < until && !g_stop) plat_sleep_ms(500);
        if (device_there(svc_dev.chosen, &all) && (all == 1 || device_free(svc_dev.chosen))) {
            snprintf(t, n, "%s", svc_dev.chosen);
            return 0;
        }
        svc_dev.other = 1;
        svc_dev.pause = 5000;
        svc_dev.look = plat_tick64_ms() + svc_dev.pause;
    }
    if ((all = enum_devices(list, 16)) < 1) return 1;
    if (all == 1 && !*svc_dev.chosen) {
        svc_dev.several = *svc_dev.first && strcasecmp(svc_dev.first, list[0].serial);         /* another one was here before */
        return 1;
    }
    qsort(list, (size_t)all, sizeof *list, serial_cmp);
    if (all > 1) svc_dev.several = 1;
    if (svc_dev.other && all > 1 && !strcasecmp(list[0].serial, svc_dev.chosen)) i = 1;       /* there, but another program has it */
    if (svc_dev.other) io_printf("The device that was chosen in the web app is not connected, or another program has it. Another one is used until it is back.\n");
    else if (all > 1) io_printf("%d devices are connected and none is named: the first one is used. The web app can change to another, or serial= names one.\n", all);
    snprintf(t, n, "%s", list[i].serial);
    return 0;
}

/* For tests: another program has this one. */
static int sim_busy(const char *serial)
{
    const char *t = getenv("GPSDO_SIM_BUSY");
    char has[100] = "";
    FILE *f = g_sim && t && *t ? fopen(t, "r") : NULL;
    if (!f) return 0;
    has[fread(has, 1, sizeof has - 1, f)] = 0;
    fclose(f);
    return strstr(has, serial) != NULL;
}

/* Can it be opened, and does no other program have it? Asked before the one in use is given up for it. */
static int device_free(const char *serial)
{
    devinfo_t list[16];
    int n = enum_devices(list, 16), i = 0;
    while (i < n && strcasecmp(list[i].serial, serial)) i++;
    if (i == n || g_sim) return i < n && !sim_busy(serial);
    plat_hid_t *h = NULL;
    uint16_t in, feat;
    if (plat_hid_open(list[i].path, &h, &in, &feat)) return 0;
    int free_ = !plat_hid_own(h, list[i].path);
    plat_hid_close(h);
    return free_;
}

/* Lets go of the device without closing the control channel. */
static void device_close(void)
{
    for (int i = 0; i < 256 && !svc.dead; i++) if (svc.rate[i]) ubx_rate(&svc.dev, i, 0);
    dev_close(&svc.dev);
}

/* 0 = svc.dev is this one now. */
static int device_open(const char *serial, char *why, size_t n)
{
    int there = device_there(serial, NULL), rc = dev_open(&svc.dev, serial);
    if (!rc && (owned_elsewhere() || sim_busy(serial))) { dev_close(&svc.dev); rc = 1; snprintf(why, n, "Another program uses the device %.40s. Close it first.", serial); }
    else if (rc) snprintf(why, n, there ? "The device %.40s cannot be opened." : "The device %.40s is not connected.", serial);
    return rc;
}

/* All parts have ended: from one device to the one the web app wants, or back when that does not work. 0 = one is open. */
static int device_change(void)
{
    char was[192], want[192], why[300] = "";
    snprintf(was, sizeof was, "%s", svc.dev.info.serial);
    plat_rwlock_write(&svc_dev.lock);
    snprintf(want, sizeof want, "%s", svc_dev.want);
    svc_dev.want[0] = 0;
    plat_rwlock_write_done(&svc_dev.lock);
    device_close();
    svc.dev.inbuf = NULL;
    int by_itself = svc_dev.other && !strcasecmp(want, svc_dev.chosen);
    int bad = device_open(want, why, sizeof why);
    if (!bad) {
        if (!*svc_dev.first) snprintf(svc_dev.first, sizeof svc_dev.first, "%s", was);
        svc_dev.other = svc_dev.unkept = 0;
        svc_dev.several = 1;                           /* there were two, or one stood in for another */
        svc_dev.quiet = !by_itself;
        snprintf(svc_dev.chosen, sizeof svc_dev.chosen, "%s", svc.dev.info.serial);
        if (!by_itself && webdevice_write()) {
            svc_dev.unkept = 1;
            io_eprintf("The choice of the device cannot be saved (error %lu): it ends with the service.\n", plat_last_error());
            event_add("setting", "the choice of the device cannot be saved, it ends with the service");
        }
        event_add("connected", "changed over to the device %.40s, firmware %x.%02x", svc.dev.info.serial, svc.dev.info.version >> 8, svc.dev.info.version & 0xFF);
        io_printf("Changed over to another device.\n");
    } else {
        event_add("setting", "%s", why);
        io_eprintf("%s\n", why);
        if (by_itself) {                               /* not again and again: everything stops for it each time */
            svc_dev.pause = svc_dev.pause < 60000 ? 60000 : svc_dev.pause < 900000 ? svc_dev.pause * 2 : 1800000;
            svc_dev.look = plat_tick64_ms() + svc_dev.pause;
        }
        svc_dev.quiet = 1;
        char again[300];
        if (device_open(was, again, sizeof again)) { svc.dev.inbuf = NULL; return 1; }
    }
    plat_rwlock_write(&svc_dev.lock);
    snprintf(svc_dev.why, sizeof svc_dev.why, "%s", why);
    plat_rwlock_write_done(&svc_dev.lock);
    parts_forget();
    return 0;
}

static int cmd_serve(const serve_t *given, const char *serial, int seconds)
{
    serve_t with = *given;
    const serve_t *o = &with;
    if (g_hide_pos && o->ubx) { io_eprintf("%s\n", UBX_HIDDEN); return 2; }
    if (o->al.report && !serve_history(given)) {       /* 2: a mistake in the configuration, found before anything starts */
        io_eprintf("--report needs the long-term history, which is off here. Name its folder with --history DIR.\n");
        return 2;
    }
    int rc = plat_ctl_listen(&svc.ctl, g_sim, o->system);
    svc.kind = 'S';
    svc_system = o->system;
    if (rc == PLAT_CTL_BUSY) {
        io_eprintf("Another service is already running%s, or the app is using the device.\n", g_sim ? " with the simulator" : "");
        return 1;
    }
    if (rc == PLAT_CTL_NO_DIR) {
        io_eprintf("No private folder for the control socket: set XDG_RUNTIME_DIR to a folder only you can write to\n"
                   "(a login session does that), or use --system in a system service.\n");
        return 1;
    }
    if (rc) { io_eprintf("Cannot open the control channel (error %lu).\n", plat_last_error()); return 1; }
    char now[192];
    svc_dev.fixed = serial != NULL;
    device_first(given);
    if (serial) { snprintf(now, sizeof now, "%s", serial); svc_dev.other = svc_dev.several = 0; }
    if (dev_open(&svc.dev, serial || !device_pick(now, sizeof now) ? now : NULL)) { plat_ctl_close(svc.ctl); return 1; }
    if (owned_elsewhere() || sim_busy(svc.dev.info.serial)) {
        io_eprintf("Another program has the device: the app, tui, or a service of another account. Close it first.\n");
        dev_close(&svc.dev);
        plat_ctl_close(svc.ctl);
        return 1;
    }
    device_first_now(given);
    if (serial) svc_dev.chosen[0] = 0;                 /* the configuration wins; the file keeps the choice */
    plat_console_on_break(&g_stop);
    event_open("service", o->system);
    event_add("start", "service started, version %s", MINIGPS_VERSION);
    event_add("connected", "device connected, firmware %x.%02x", svc.dev.info.version >> 8, svc.dev.info.version & 0xFF);
    snprintf(svc_web.host, sizeof svc_web.host, "%s", o->web_host ? o->web_host : "");
    ULONGLONG end = run_end(seconds);
    const char *failed = NULL;

again:                                                 /* once for each device: the web app can change over to another */
    svc_begin();
    svc_hist.gen = 0;
    serve_now(&with, given);
    rc = parts_begin(o);
    FLAG_SET(&svc_dev.over, 0);
    if (rc) { io_eprintf("Cannot start a thread.\n"); rc = 1; }

    int clients, starting, ready = 0, over = 0;
    /* a closed output pipe does not end a service: the log program may only be restarting */
    while (!rc && !g_stop && (!end || plat_tick64_ms() < end)) {
        char news[200];
        int got = svc_round();
        if (got < 0) {
            io_eprintf("Read error %lu - device unplugged?\n", plat_last_error());
            rc = 1;
            break;
        }
        if (got && own_lockoff(o->off_after, news, sizeof news)) {
            char line[320];
            alert_text(line, sizeof line, "ALERT", news);
            plat_rwlock_write(&svc.print);
            if (!svc_al.on) io_printf("%s\n", news);
            svc_alert(1, line);                        /* the event log, and the alert's actions if they are wanted */
            io_flush();
            plat_rwlock_write_done(&svc.print);
        }
        svc_reap(&clients, &starting, &failed);
        if (failed && !g_stop) {                       /* after Ctrl+C they end by themselves */
            io_eprintf("The service stops, because its part '%s' has ended.\n", failed);
            rc = 1;
            break;
        }
        if (!ready && !starting) {
            char name[300];
            plat_ctl_name(svc.ctl, name, sizeof name);
            ready = 1;
            plat_rwlock_write(&svc.print);
            if (g_read_only) io_printf("Read-only: frequency, output, drive and registers cannot be changed through this service.\n");
            if (o->off_after) io_printf("The output is switched off when the PLL has been without lock for %d min.\n", o->off_after);
            io_printf("Service ready on %s. Press Ctrl+C to stop.\n", name);
            io_flush();
            plat_rwlock_write_done(&svc.print);
        }
        svc_accept(clients);
        webrun_owner();
        webset_owner(&with);
        if (svc_dev.other && plat_tick64_ms() >= svc_dev.look) {       /* the chosen one is back? */
            svc_dev.look = plat_tick64_ms() + svc_dev.pause;
            if (device_free(svc_dev.chosen)) {
                plat_rwlock_write(&svc_dev.lock);
                snprintf(svc_dev.want, sizeof svc_dev.want, "%s", svc_dev.chosen);
                plat_rwlock_write_done(&svc_dev.lock);
            }
        }
        plat_rwlock_write(&svc_dev.lock);
        over = svc_dev.want[0] != 0;
        plat_rwlock_write_done(&svc_dev.lock);
        if (over) break;
    }

    /* let every session switch its messages off and say goodbye */
    int longer = over && !rc && !g_stop;               /* nobody waits for the end of a change: a slow network gets its time */
    ULONGLONG limit = plat_tick64_ms() + (longer ? 25000 : CH_STOP_MS);
    own_stop();
    int all_ended;
    FLAG_SET(&svc_dev.over, over && !rc && !g_stop);
    while (!(all_ended = own_ended()) && plat_tick64_ms() < limit) {
        if (longer && g_stop) { longer = 0; if (plat_tick64_ms() + CH_STOP_MS < limit) limit = plat_tick64_ms() + CH_STOP_MS; }
        svc_round();
    }
    if (FLAG_GET(&svc_dev.over) && !g_stop) {
        if (all_ended && !svc.dead) {
            if (!(rc = device_change())) goto again;
        } else {                                       /* a new start of the service sorts it out */
            if (!svc.dead) io_eprintf("A part of the service did not end in time: the device was not changed.\n");
            rc = 1;
        }
    }
    if (svc.dev.inbuf) own_close(); else { plat_ctl_close(svc.ctl); svc.ctl = NULL; }
    event_add("stop", "service stopped%s", failed ? ", because a part of it has ended" : "");
    plat_rwlock_write(&svc.print);
    io_printf("Service stopped.\n");
    io_flush();
    plat_rwlock_write_done(&svc.print);
    return rc;
}

/* "10110", "on" for the usual port, "off". 0 = understood. */
static int port_or_on(const char *v, int usual, int *port)
{
    if (!strcasecmp(v, "on") || !strcasecmp(v, "off")) { *port = strcasecmp(v, "on") ? 0 : usual; return 0; }
    return int_arg(v, 1, 65535, port);
}

/* The keys that take yes or no instead of a value to pass on. */
static int conf_is_switch(const char *key)
{
    static const char *const names[] = { "lan", "system", "readonly", "hide_position", "alerts", "syslog", "report_send" };
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) if (!strcmp(key, names[i])) return 1;
    return 0;
}

/* The option that a key of the configuration stands for, NULL = no such key. */
static const char *conf_option(const char *key)
{
    static const struct { const char *key, *opt; } keys[] = {
        { "nmea", "--nmea" }, { "http", "--http" }, { "ubx", "--ubx" }, { "ntp", "--ntp" }, { "web", "--web" }, { "web_host", "--web-host" }, { "chrony", "--chrony" },
        { "sentences", "--sentences" }, { "talker", "--talker" }, { "position", "--position" }, { "delay", "--delay" },
        { "log", "-o" }, { "interval", "-i" }, { "serial", "-s" }, { "history", "--history" },
        { "hold", "--hold" }, { "run", "--run" }, { "webhook", "--webhook" }, { "webhook_format", "--webhook-format" },
        { "min_sats", "--min-sats" }, { "min_signal", "--min-signal" }, { "max_holdover", "--max-holdover" },
        { "heartbeat", "--heartbeat" }, { "report", "--report" },
        { "output_off_after", "--output-off-after" }, { "ready_after", "--ready-after" },
        { "nmea_lan", "--nmea-lan" }, { "http_lan", "--http-lan" }, { "ubx_lan", "--ubx-lan" }, { "ntp_lan", "--ntp-lan" }, { "web_settings", "--web-settings" },
        { "auto_connect", "--auto-connect" }, { "auto_connect_serial", "--auto-connect-serial" }, { "auto_time", "--auto-time" }, { "auto_time_profile", "--auto-time-profile" },
        /* these take yes or no, see conf_is_switch(): the option is there or not */
        { "alerts", "--alerts" }, { "syslog", "--event-log" }, { "report_send", "--report-send" },
        { "lan", "--lan" }, { "system", "--system" }, { "readonly", "--read-only" }, { "hide_position", "--hide-position" },
    };
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++) if (!strcmp(key, keys[i].key)) return keys[i].opt;
    return NULL;
}

/* serve --config FILE: its key=value lines become options in front of those on the command line, which
   therefore win. Runs cli_main() again with them. */
static int serve_config(const char *path, int argc, char **argv, int at)
{
    static char text[32770];
    static char *v[256];
    int n = 0, line_no = 0;
    FILE *f = fopen(path, "rb");
    if (!f) { io_eprintf("Cannot read %s.\n", path); return 2; }    /* 2: systemd does not try again */
    size_t len = fread(text, 1, sizeof text - 1, f);
    fclose(f);
    text[len] = 0;
    if (len > 32768) { io_eprintf("%s is too large to be a configuration file.\n", path); return 2; }
    for (int i = 0; i < at && n < 100; i++) v[n++] = argv[i];          /* up to and with "serve" */
    char *line = strncmp(text, "\xEF\xBB\xBF", 3) ? text : text + 3;
    while (line) {
        char *next = strchr(line, '\n');
        if (next) *next++ = 0;
        line_no++;
        char *key = trim(line), *val = strchr(key, '=');
        line = next;
        if (!*key || *key == '#') continue;
        const char *opt = NULL;
        if (val) {
            *val++ = 0;
            key = trim(key);
            val = trim(val);
            opt = conf_option(key);
        }
        int flag = val && conf_is_switch(key);         /* yes or no */
        int on = !flag || !val ? 1 : yes_or_no(val);
        if (!val || !*val || !opt || n > 180 || on < 0) {
            io_eprintf("%s: line %d is not understood.\n", path, line_no);
            return 2;
        }
        if (!on) continue;
        v[n++] = (char *)opt;
        if (!flag) v[n++] = val;
    }
    for (int i = at; i < argc && n < 255; i++) {
        if (!strcmp(argv[i], "--config")) { i++; continue; }
        v[n++] = argv[i];
    }
    v[n] = NULL;
    return cli_main(n, v);
}

/* ---- Client ---- */

/* A piece of the service's output, line by line: the app's terminal takes no more than 4 kB at once,
   and its question box wants the question by itself. */
static void channel_text(int type, const char *p, int len)
{
    while (len > 0) {
        const char *e = memchr(p, '\n', len);
        int n = e ? (int)(e - p) + 1 : len;
        if (type == 'O') io_printf("%.*s", n, p);
        else io_eprintf("%.*s", n, p);
        p += n;
        len -= n;
    }
}

#define CHANNEL_AGAIN -2                 /* the service is ending */
#define CHANNEL_ASKED -3                 /* a question was answered here: the owner no longer waits for the request */

/* 1 when an owner up to 1.0.3 understands this frequency as it is meant: it rounds fractions without a word and knows
   no periods. What nobody understands is left to it. */
static int freq_old(const char *s)
{
    freq_t f;
    uint32_t hz;
    return parse_freq_ex(s, &f) || (f.den == 1 && !parse_freq(s, &hz));
}

/* The same for a profile, which counts only when it has no divider lines. */
static int profile_old(const char *text)
{
    char t[4097], *line = t, *next;
    int old = 1;
    snprintf(t, sizeof t, "%s", strncmp(text, "\xEF\xBB\xBF", 3) ? text : text + 3);
    for (; line; line = next) {
        if ((next = strchr(line, '\n'))) *next++ = 0;
        char *val = strchr(line, '=');
        if (!val) continue;
        *val++ = 0;
        const char *key = trim(line);
        if (!strcmp(key, "gps_hz")) return 1;
        if (!strcmp(key, "frequency")) old = freq_old(trim(val));
    }
    return old;
}

static void ask_newer(plat_conn_t *c)
{
    io_eprintf("The running program that has the device is an older one, which only knows whole hertz. Restart it with\n"
               "this version, or use --direct.\n");
    plat_conn_close(c);
}

/* Runs the command in the service, if there is one. Returns its exit code, or -1: open the device here.
   *yes is set once save's question has been answered here, so it is not asked twice. */
static char ch_first[192];                             /* the device of the first greeting: it can change while a command waits */

static int channel_try(const char *cmd, int live, int argc, char **argv, const char *serial, const char *outfile,
                       const char *path, int *yes)
{
    static frames_t in;                                /* one command at a time */
    static BYTE q[CH_MAX];
    plat_conn_t *c;
    int type, len, r, rc = 1, saving = !strcmp(cmd, "save"), logging = !strcmp(cmd, "log");
    const BYTE *p;
    r = plat_ctl_connect(&c, g_sim);
    if (!r) return -1;
    if (r == -2) {
        io_eprintf("The system service has the device, but this user may not use it: add the user to the group lbe-mini\n"
                   "(sudo usermod -aG lbe-mini USER) and log in again. --direct opens the device without the service.\n");
        return 1;
    }
    if (r < 0) {
        io_eprintf("The service cannot be reached (error %lu). --direct opens the device without it.\n", plat_last_error());
        return 1;
    }
    in.n = in.used = 0;
    r = fr_get(c, &in, CH_MAX, &type, &p, &len, CH_HELLO_MS + 1000);
    if (r == -1) { plat_conn_close(c); return CHANNEL_AGAIN; }         /* it ended before it saw this client */
    if (r != 1 || type != 'H' || len < 6 || memcmp(p, "LBEC", 4)) {
        io_eprintf("The service does not answer. --direct opens the device without it.\n");
        plat_conn_close(c);
        return 1;
    }
    if (p[4] != CH_VERSION || p[5] != (BYTE)g_sim) {
        io_eprintf("The running service (%.*s) does not go with this program (%s). Restart it, or use --direct.\n",
                   len - 6, (const char *)p + 6, MINIGPS_VERSION);
        plat_conn_close(c);
        return 1;
    }

    DWORD greeted = plat_tick_ms();
    int asking = !*yes;
    int at = 6 + (int)strnlen((const char *)p + 6, len - 6) + 1;
    int sl = at < len ? (int)strnlen((const char *)p + at, len - at) : 0;      /* the serial; the owner kind follows */
    if (!*ch_first) snprintf(ch_first, sizeof ch_first, "%.*s", sl, (const char *)p + at);
    else if ((int)strlen(ch_first) != sl || strncasecmp(ch_first, (const char *)p + at, sl)) {
        io_eprintf("The service has another device now (%.*s). Nothing was done. Try again if that one is meant.\n", sl, (const char *)p + at);
        plat_conn_close(c);
        return 1;
    }
    if (serial && at < len && ((int)strlen(serial) != sl || strncasecmp(serial, (const char *)p + at, sl))) {
        plat_conn_close(c);                            /* another device; known before anything is asked */
        return -1;
    }
    int news = at + sl + 2 < len, ro = news && p[at + sl + 2] == 'R';          /* an owner up to 1.0.3 does not say */
    int quick = !strcmp(cmd, "output") || !strcmp(cmd, "drive");
    if (!news && !strcmp(cmd, "set") && !freq_old(path)) { ask_newer(c); return 1; }
    if (quick && !ro) {                                /* asked on this side: the owner asks no client */
        if (!ask_change(cmd, path, *yes)) { plat_conn_close(c); return 1; }
        *yes = 1;
    }

    /* files are opened here, with this user's rights and in this folder */
    char def[64], text[4097];
    FILE *f = NULL;
    int nfile = -1;
    if (saving && !save_ok(path, *yes)) { plat_conn_close(c); return 1; }
    if (saving) *yes = 1;
    /* the owner waits CH_HELLO_MS for the request, a user may think longer: a new connection, which asks nothing again */
    if (asking && *yes && plat_tick_ms() - greeted > 1000) { plat_conn_close(c); return CHANNEL_ASKED; }
    if (!strcmp(cmd, "load") && (nfile = profile_text(path, text)) < 0) { plat_conn_close(c); return 1; }
    if (nfile > 0 && !news && !profile_old(text)) { ask_newer(c); return 1; }
    if (logging && !outfile) { log_default_name(def, sizeof def); outfile = def; }

    int n = 8, count = 0;
    memcpy(q, "LBEC", 4);
    q[4] = CH_VERSION;
    q[5] = (BYTE)g_sim;
    q[7] = nfile >= 0;
    /* hidden for this whole program (its switch, or tui --hide-position): the service cannot know that. Only the
       commands that show a position say so, as a service of an earlier version does not know the option. */
    if (g_hide_pos && (logging || !strcmp(cmd, "status") || !strcmp(cmd, "survey"))) {
        n += snprintf((char *)q + n, 20, "--hide-position") + 1;
        count++;
    }
    for (int i = 1; i <= argc + 2; i++) {
        const char *a = i < argc ? argv[i] : !logging || outfile != def ? NULL : i == argc ? "-o" : i == argc + 1 ? def : NULL;
        if (!a || !strcmp(a, "--sim") || !strcmp(a, "--direct") || !strcmp(a, "--read-only")) continue;
        if (quick && (!strcmp(a, "-y") || !strcmp(a, "--yes"))) continue;      /* an owner up to 1.0.3 refuses it */
        if (!news && !strcmp(a, "--no-wait")) continue;                        /* and never waits */
        size_t k = strlen(a) + 1;
        if (n + k > 7000 || ++count >= CH_ARGS) { io_eprintf("The command line is too long.\n"); plat_conn_close(c); return 2; }
        memcpy(q + n, a, k);
        n += (int)k;
    }
    q[6] = (BYTE)count;
    if (nfile > 0) { memcpy(q + n, text, nfile); n += nfile; }
    if (live && !g_io.is_app) plat_console_on_break(&g_stop);          /* the others end at once, as without a service */
    if (fr_send(c, 'Q', q, n, CH_SEND_MS)) len = -1;

    int stopping = 0, failed = 0;
    DWORD asked = 0;
    for (;;) {
        if (!stopping && (g_stop || out_closed() || failed)) {
            stopping = 1;
            asked = plat_tick_ms();
            fr_send(c, 'S', NULL, 0, 1000);
        }
        r = fr_get(c, &in, CH_MAX, &type, &p, &len, 100);
        if (!r && !(stopping && plat_tick_ms() - asked > 10000)) continue;
        if (r <= 0) {
            fflush(stdout);
            io_eprintf("The service ended before the command did.\n");
            break;
        }
        if (logging && !f && (type == 'O' || type == 'F') && !(f = log_open(outfile))) {   /* not refused: now the file */
            io_eprintf("Cannot write %s: %s.\n", outfile, log_why);
            break;
        }
        if (type == 'O') { channel_text(type, (const char *)p, len); io_flush(); }
        else if (type == 'E') { io_flush(); channel_text(type, (const char *)p, len); }
        else if (type == 'B') plat_beep_warning();
        else if (type == 'C') {
            char line[16];
            if (!io_read_line(line, sizeof line)) line[0] = 0;
            fr_send(c, 'A', line, (int)strlen(line), CH_SEND_MS);
        } else if (type == 'F' && logging && !failed) {
            if (fwrite(p, 1, len, f) != (size_t)len || fflush(f)) { io_eprintf("Write to %s failed.\n", outfile); failed = 1; }
        } else if (type == 'F' && saving) {
            f = fopen(path, "w");
            int ok = f && fwrite(p, 1, len, f) == (size_t)len;
            if (f && fclose(f)) ok = 0;
            f = NULL;
            if (!ok) { io_eprintf("Cannot write %s.\n", path); break; }
        } else if (type == 'F' && survey_file(cmd, outfile, (const char *)p, len) > 0) failed = 1;
        else if (type == 'N') { rc = -1; break; }
        else if (type == 'R') { rc = CHANNEL_AGAIN; break; }
        else if (type == 'X' && len == 4) {
            rc = (int)((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24);
            break;
        }
    }
    if (f && fclose(f) && !rc) rc = 1;
    plat_conn_close(c);
    return failed ? 1 : rc;
}

static int channel_client(const char *cmd, int live, int argc, char **argv, const char *serial, const char *outfile,
                          const char *path, int *yes)
{
    DWORD t0 = plat_tick_ms();
    int rc;
    ch_first[0] = 0;
    while ((rc = channel_try(cmd, live, argc, argv, serial, outfile, path, yes)) == CHANNEL_AGAIN || rc == CHANNEL_ASKED) {
        if (g_stop) return 1;
        if (rc == CHANNEL_ASKED) { t0 = plat_tick_ms(); continue; }
        if (plat_tick_ms() - t0 > CH_RETRY_MS) {
            io_eprintf("The service is ending. Try again in a moment; --direct opens the device without it.\n");
            return 1;
        }
        plat_sleep_ms(200);                            /* once it is gone, the device is opened here */
    }
    return rc;
}

/* ---- A program beside the owner: the client of app-feed (see the core's header) ---- */

struct subscription {
    plat_conn_t *c;
    int          greeted, holder, info, read_only;
    DWORD        since;                  /* the last sign of life */
    char         serial[192];
    const char  *want;                   /* only this device, or NULL */
    char         want_text[192];
    BYTE        *hist;                   /* the history while it comes */
    size_t       size, at;
    int          rep, reps;              /* in the record R that is being handed out */
    const BYTE  *r;
    frames_t     in;
};

sub_t *sub_open(const char *serial)
{
    plat_conn_t *c;
    if (plat_ctl_connect(&c, g_sim) != 1) return NULL;
    sub_t *s = calloc(1, sizeof *s);
    if (!s) { plat_conn_close(c); return NULL; }
    s->c = c;
    s->since = plat_tick_ms();
    if (serial && *serial) { snprintf(s->want_text, sizeof s->want_text, "%s", serial); s->want = s->want_text; }
    return s;
}

void sub_close(sub_t *s)
{
    if (!s) return;
    plat_conn_close(s->c);
    free(s->hist);
    free(s);
}

/* The greeting: who has the device; then the request. 0 = sent, or SUB_END, SUB_OLD. */
static int sub_greet(sub_t *s, const BYTE *p, int len)
{
    BYTE q[300] = { 'L', 'B', 'E', 'C', CH_VERSION, (BYTE)g_sim, 1, 0 };
    if (len < 6 || memcmp(p, "LBEC", 4) || p[5] != (BYTE)g_sim) return SUB_END;
    int at = 6 + (int)strnlen((const char *)p + 6, len - 6) + 1;
    int sl = at < len ? (int)strnlen((const char *)p + at, len - at) : 0, n = 8;
    if (at < len) snprintf(s->serial, sizeof s->serial, "%.*s", sl, (const char *)p + at);
    if (at + sl + 1 < len && strchr("SAT", p[at + sl + 1])) s->holder = p[at + sl + 1];
    s->read_only = at + sl + 2 < len && p[at + sl + 2] == 'R';
    if (p[4] != CH_VERSION) return SUB_OLD;
    if (s->want) {
        q[6] = 3;
        n += snprintf((char *)q + n, 4, "-s") + 1;
        n += snprintf((char *)q + n, sizeof s->want_text, "%s", s->want) + 1;
    }
    n += snprintf((char *)q + n, 16, "app-feed") + 1;
    s->greeted = 1;
    return fr_send(s->c, 'Q', q, n, 1000) ? SUB_END : 0;
}

/* One record. 1 = *e is filled in, 0 = nothing to hand out, SUB_END = not understood. */
static int sub_record(sub_t *s, sub_event_t *e, const BYTE *p, int len)
{
    int type = *p++;
    len--;
    if (type == 'I' && len >= 5 && !p[len - 1]) {
        s->info = 1;
        e->type = SUB_INFO;
        e->holder = s->holder;
        e->has_history = p[1];
        e->read_only = s->read_only;
        memset(&e->info, 0, sizeof e->info);
        e->info.version = (uint16_t)get_le(p + 2, 2);
        snprintf(e->info.product, sizeof e->info.product, "%s", (const char *)p + 4);
        snprintf(e->info.serial, sizeof e->info.serial, "%s", s->serial);
        return 1;
    }
    if (!s->info) return SUB_END;                      /* I comes first */
    if (type == 'R') { s->r = p; s->rep = 0; s->reps = len; return 0; }
    if (type == 'P' && len >= 38 && p[1] < 4) {
        FEED_PLAN(&e->plan);
        e->type = SUB_CONFIG;
        e->enabled = p[0];
        e->drive = p[1];
        for (int i = 0; i < 8; i++) *plan[i] = (uint32_t)get_le(p + 2 + 4 * i, 4);
        e->plan.pass = (int)get_le(p + 34, 4);
        return 1;
    }
    if (type == 'B' && len >= 1) { e->type = SUB_BLINK; e->blink = p[0] & 1; return 1; }
    if (type == 'S' && len >= 1) { e->type = SUB_SWITCHES; e->hide_pos = p[0] & 1; e->read_only = p[0] >> 1 & 1; return 1; }
    if (type == 'L' && len >= 16) {
        ready_t *r = &e->ready;
        e->type = SUB_READY;
        memset(r, 0, sizeof *r);
        r->looked = p[0];
        r->locked = p[1];
        r->from_start = p[2];
        r->since = get_le(p + 8, 8);
        r->last = plat_tick64_ms();
        ready_update(r, r->locked ? 0 : 2, 1, r->last, (int)get_le(p + 4, 4));
        return 1;
    }
    if (type == 'h' && len >= 4) {
        size_t n = (size_t)get_le(p, 4);
        free(s->hist);
        s->hist = n && n <= HIST_FILE_MAX ? malloc(n) : NULL;        /* else it is left out */
        s->size = n;
        s->at = 0;
        return 0;
    }
    if (type == 'H' && s->hist) {
        if ((size_t)len > s->size - s->at) return SUB_END;
        memcpy(s->hist + s->at, p, len);
        s->at += (size_t)len;
        if (s->at < s->size) return 0;
        e->type = SUB_HISTORY;                         /* the caller's now */
        e->data = s->hist;
        e->len = s->size;
        s->hist = NULL;
        return 1;
    }
    return 0;
}

int sub_next(sub_t *s, sub_event_t *e, DWORD ms)
{
    int type, len, r;
    const BYTE *p;
    for (;;) {
        if (s->rep + 9 <= s->reps) {                   /* the next report of the last record */
            const BYTE *q = s->r + s->rep;
            int n = q[8];
            s->rep += 9 + n;
            if (n < 3 || s->rep > s->reps) return SUB_END;
            e->type = SUB_REPORT;
            e->mono = (long long)get_le(q, 8);
            long long now = mono_100ns();
            if ((uint64_t)now - (uint64_t)e->mono > 100000000u) e->mono = now;     /* later than now, or 10 s old: not from this computer's counter */
            e->data = (BYTE *)q + 9;
            e->len = (size_t)n;
            return 1;
        }
        s->rep = s->reps = 0;
        r = fr_get(s->c, &s->in, CH_MAX, &type, &p, &len, ms);
        if (r < 0) return SUB_END;
        if (!r) return plat_tick_ms() - s->since > (s->greeted ? 10000 : CH_HELLO_MS) ? SUB_END : 0;
        s->since = plat_tick_ms();
        if (!s->greeted) {
            if (type != 'H') return SUB_END;
            if ((r = sub_greet(s, p, len))) return r;
        } else if (type == 'F' && len) {
            if ((r = sub_record(s, e, p, len))) return r;
        } else if (type == 'X')
            return !s->info && len == 4 && p[0] == 2 ? SUB_OLD : SUB_END;       /* it does not know the command */
        else if (type == 'N' || type == 'R') return SUB_END;
        /* O, E: a message of the command; nothing to show */
        ms = 0;
    }
}
