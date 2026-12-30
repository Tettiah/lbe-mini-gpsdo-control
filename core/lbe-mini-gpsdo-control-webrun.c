/*
 * lbe-mini-gpsdo-control-webrun - the web app: commands with their output, files, profiles, saved antenna tests
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../license.txt)
 *
 * Part of the core: lbe-mini-gpsdo-control-core.c includes this file after lbe-mini-gpsdo-control-web.c.
 * docs/web-api.md describes the API.
 *
 * A command from the web app is a session of the service, a thread that runs cli_main(), as a client's is. Its place in wr.j
 * goes round: the web thread fills it (JOB_WAITING), the owner thread starts the session (JOB_RUNNING), the session ends it
 * (JOB_DONE), and the web thread empties it again (JOB_FREE). Whose turn it is may write to it; output and file have a lock,
 * which the owner thread never takes. The words of the user never name a file of this computer: what a command writes stays in
 * memory for a download, what it reads has come with the request or is a kept profile.
 * With the simulator GPSDO_SIM_WEB_FILE=BYTES makes the largest file smaller, for tests.
 */

#define WR_RUN      4                                  /* at once */
#define WR_KEEP     12                                 /* finished ones that can still be read */
#define WR_JOBS     (WR_RUN + WR_KEEP + 1)             /* one to take a request apart in, when all others are in use */
#define WR_LINE     500                                /* as the Windows app's terminal */
#define WR_PARTS    36
#define WR_OUT      (256 * 1024)
#define WR_PIECE    (32 * 1024)
#define WR_FILE     (16 << 20)
#define WR_FILES    (64 << 20)                         /* all files together: beyond it the oldest finished one goes */
#define WR_PROFILES 50
#define WR_NAME     40

enum { JOB_FREE, JOB_WAITING, JOB_RUNNING, JOB_DONE };

struct webjob {
    long      state, stop;
    int       id, argc, rc, unstarted;
    int       where, open[2];                          /* it can write the position; which was not hidden at the last piece of output, of the file */
    long long utc;
    char      command[WR_LINE + 8], args[WR_LINE + 8], given[WR_NAME + 8], def[64], name[84];
    char     *argv[CH_ARGS + 1];
    char     *profile;                                 /* what load reads */
    char     *out, *file;                              /* these and the next lines: guarded by wr.lock */
    size_t    n, room, fn, froom;
    long long base;                                    /* bytes that came before out[0] and are gone */
    int       has_file, file_where;                    /* the file has rows from while the position was not hidden */
    long long shown;                                   /* so has the output up to this byte, 0 = none */
};

static struct { plat_rwlock_t lock; int last; DWORD up; webjob_t j[WR_JOBS]; } wr = { .lock = PLAT_RWLOCK_INIT };

/* ---- Text that grows ---- */

typedef struct { char *p; size_t n, room; int bad; } wr_text_t;

static char *wr_more(wr_text_t *t, size_t k)           /* room for k bytes and a 0 */
{
    if (t->bad) return NULL;
    if (t->n + k + 1 > t->room) {
        size_t room = (t->n + k + 1) * 3 / 2 + 256;
        char *p = realloc(t->p, room);
        if (!p) { t->bad = 1; return NULL; }
        t->p = p;
        t->room = room;
    }
    return t->p + t->n;
}

LBE_PRINTF(2, 3) static void wr_add(wr_text_t *t, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int k = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    char *p = k < 0 ? NULL : wr_more(t, (size_t)k);
    if (!p) return;
    va_start(ap, fmt);
    vsnprintf(p, (size_t)k + 1, fmt, ap);
    va_end(ap);
    t->n += (size_t)k;
}

/* The bytes of a character of UTF-8 at p: 0 = it is none, -1 = it goes on behind the end. */
static int wr_char(const unsigned char *p, size_t n)
{
    int k = *p < 0x80 ? 1 : *p >= 0xC2 && *p < 0xE0 ? 2 : (*p & 0xF0) == 0xE0 ? 3 : *p >= 0xF0 && *p < 0xF5 ? 4 : 0;
    for (int i = 1; i < k; i++) {
        if ((size_t)i >= n) return -1;
        if ((p[i] & 0xC0) != 0x80) return 0;
    }
    if ((k == 3 && ((*p == 0xE0 && p[1] < 0xA0) || (*p == 0xED && p[1] > 0x9F))) || (k == 4 && ((*p == 0xF0 && p[1] < 0x90) || (*p == 0xF4 && p[1] > 0x8F)))) return 0;
    return k;
}

/* "..." as JSON; what is no UTF-8 becomes a question mark. */
static void wr_quote(wr_text_t *t, const char *s, size_t n)
{
    wr_add(t, "\"");
    for (size_t i = 0; i < n; ) {
        int k = wr_char((const unsigned char *)s + i, n - i);
        char *p = wr_more(t, 8);
        if (!p) return;
        if (k <= 0) { *p = '?'; t->n++; i++; continue; }
        if (k == 1 && (s[i] == '"' || s[i] == '\\')) { p[0] = '\\'; p[1] = s[i]; t->n += 2; }
        else if (k == 1 && ((unsigned char)s[i] < 32 || s[i] == 127)) t->n += (size_t)snprintf(p, 8, "\\u%04x", (unsigned char)s[i]);
        else { memcpy(p, s + i, (size_t)k); t->n += (size_t)k; }
        i += (size_t)k;
    }
    wr_add(t, "\"");
}

static void wr_send(web_conn_t *c, int code, wr_text_t *t, int head)
{
    if (t->bad) web_say(c, 500, "", "Not enough memory.");
    else web_reply(c, code, "application/json", "", t->p, head);
    free(t->p);
}

/* {"ok":...,"text":"...", more}; more: a further field, or "". */
static void wr_say(web_conn_t *c, int code, int ok, const char *more, const char *text)
{
    wr_text_t t = { 0 };
    wr_add(&t, "{\"ok\":%s,\"text\":", ok ? "true" : "false");
    wr_quote(&t, text, strlen(text));
    wr_add(&t, "%s%s}\n", *more ? "," : "", more);
    wr_send(c, code, &t, 0);
}
static void wr_wrong(web_conn_t *c, const char *text) { wr_say(c, 400, 0, "", text); }
static void wr_no(web_conn_t *c, const char *text)    { wr_say(c, 200, 0, "", text); }     /* understood, but not done */

/* What the core says between these two goes into t, as one line. */
static void wr_catch(char *t, size_t n)
{
    ses_flush();
    g_ses->nout = 0;
    t[0] = 0;
    g_ses->cap = t;
    g_ses->cap_max = n;
}
static void wr_caught(char *t)
{
    ses_flush();
    g_ses->cap = NULL;
    size_t k = strlen(t);
    while (k && t[k - 1] == '\n') t[--k] = 0;
    for (char *p = t; *p; p++) if (*p == '\n') *p = ' ';
}

/* A field of the query, decoded. 1 = there, 0 = not, -1 = twice, too long or no UTF-8. */
static int wr_query(const char *q, const char *name, char *t, size_t n)
{
    size_t len = strlen(name);
    int found = 0;
    t[0] = 0;
    for (; q && *q; q = *q ? q + 1 : q) {
        const char *end = q + strcspn(q, "&");
        if ((size_t)(end - q) > len && !strncmp(q, name, len) && q[len] == '=') {
            size_t k = 0;
            if (found++) return -1;
            for (const char *p = q + len + 1; p < end; p++) {
                char h[3] = { 0 };
                unsigned v = (unsigned char)*p;
                if (*p == '+') v = ' ';
                else if (*p == '%') {
                    if (end - p < 3 || !isxdigit((unsigned char)p[1]) || !isxdigit((unsigned char)p[2])) return -1;
                    h[0] = p[1]; h[1] = p[2];
                    v = (unsigned)strtoul(h, NULL, 16);
                    p += 2;
                }
                if (!v || k + 1 >= n) return -1;
                t[k++] = (char)v;
            }
            t[k] = 0;
            if (!text_clean(t)) return -1;
        }
        q = end;
    }
    return found;
}

/* ---- What a command writes ---- */

static int wr_grow(char **p, size_t *room, size_t want)
{
    if (want <= *room) return 1;
    size_t r = *room ? *room * 2 : 4096;
    while (r < want) r *= 2;
    char *q = realloc(*p, r);
    if (!q) return 0;
    *p = q;
    *room = r;
    return 1;
}

/* The command's thread, for a piece that is kept: can it hold the position? The setting can change at any time, also between
   writing a line and this, so the piece after the change counts as well. */
static int wr_where(webjob_t *j, int file)
{
    int was = j->open[file];
    j->open[file] = !hide_pos();
    return j->where && (was || j->open[file]);
}

static void webrun_out(webjob_t *j, const char *text, int len)
{
    size_t k = (size_t)len;
    plat_rwlock_write(&wr.lock);
    if (j->n + k > WR_OUT) {                           /* a little more than needed, so that not every line moves all of it */
        size_t gone = j->n + k - WR_OUT + WR_OUT / 16;
        if (gone > j->n) gone = j->n;
        memmove(j->out, j->out + gone, j->n - gone);
        j->n -= gone;
        j->base += (long long)gone;
    }
    if (wr_grow(&j->out, &j->room, j->n + k)) { memcpy(j->out + j->n, text, k); j->n += k; }
    else j->base += (long long)k;
    if (wr_where(j, 0)) j->shown = j->base + (long long)j->n;
    plat_rwlock_write_done(&wr.lock);
}

/* A piece of the command's file. When it is full the command is told to end, in its own way. */
static int webrun_file(webjob_t *j, const char *text)
{
    size_t k = strlen(text), most = (size_t)sim_number("GPSDO_SIM_WEB_FILE"), head = 0;
    if (!most || most > WR_FILE) most = WR_FILE;
    plat_rwlock_write(&wr.lock);
    if (!j->has_file && !strcmp(j->argv[0], "log")) head = sizeof log_header - 1;      /* argv[0]: the command, see wr_run() */
    int ok = j->fn + head + k <= most && wr_grow(&j->file, &j->froom, j->fn + head + k + 1);
    if (ok) {
        memcpy(j->file + j->fn, log_header, head);
        memcpy(j->file + j->fn + head, text, k + 1);
        j->fn += head + k;
        j->has_file = 1;
        j->file_where |= wr_where(j, 1);
    }
    int full = j->fn + 1000 > most;                    /* longer than any row: this one is still whole */
    plat_rwlock_write_done(&wr.lock);
    if (!ok) io_eprintf("The file is too large to be kept, or there is not enough memory.\n");
    else if (full && !FLAG_GET(&j->stop)) {
        io_eprintf("The file has reached the most that is kept (%lu kB): the command is stopped. Download it and start again.\n", (unsigned long)(most / 1000));
        FLAG_SET(&j->stop, 1);
        FLAG_SET(&g_ses->stop, 1);
    }
    return ok ? 0 : -1;
}

static int webrun_run(session_t *s)
{
    if (FLAG_GET(&s->web->stop) || FLAG_GET(&s->stop)) { io_eprintf("Stopped before it began.\n"); return 1; }
    s->file = s->web->profile;
    return cli_main(s->argc, s->argv);
}

static void webrun_ended(session_t *s)
{
    s->web->rc = s->rc;
    FLAG_SET(&s->web->state, JOB_DONE);
}

/* The owner thread, every round. It never waits here. */
static void webrun_owner(void)
{
    DWORD now = plat_tick_ms();
    if (FLAG_GET(&web.up)) wr.up = now;
    int off = now - wr.up > 10000;                     /* the password was taken away: nobody could stop them any more */
    for (int i = 0; i < WR_JOBS; i++) {
        webjob_t *j = &wr.j[i];
        long state = FLAG_GET(&j->state);
        if (off && (state == JOB_WAITING || state == JOB_RUNNING)) FLAG_SET(&j->stop, 1);
        if (state != JOB_WAITING) continue;
        FLAG_SET(&j->state, JOB_RUNNING);              /* before the thread is there: it may end at once */
        char *v[CH_ARGS + 1];
        memcpy(v, j->argv, sizeof v);
        v[0] = (char *)"lbe-mini-gpsdo-control-cli";
        if (session_start_as(NULL, j, NULL, j->argc, v)) { j->rc = 1; j->unstarted = 1; FLAG_SET(&j->state, JOB_DONE); }
    }
    for (int i = 0; i < CH_SESSIONS; i++) if (svc.s[i] && svc.s[i]->web && FLAG_GET(&svc.s[i]->web->stop)) FLAG_SET(&svc.s[i]->stop, 1);
}

/* Another device comes. A command that was accepted for the one before and has not begun must not reach this one. No part runs. */
static void webrun_forget(void)
{
    static const char none[] = "Not started: the service has changed over to another device.\n";
    for (int i = 0; i < WR_JOBS; i++) {
        webjob_t *j = &wr.j[i];
        if (FLAG_GET(&j->state) != JOB_WAITING) continue;
        webrun_out(j, none, sizeof none - 1);
        j->rc = 1;
        FLAG_SET(&j->state, JOB_DONE);
    }
}

/* ---- The web thread: the list ---- */

static void wr_drop_file(webjob_t *j) { free(j->file); j->file = NULL; j->fn = j->froom = 0; j->has_file = j->file_where = 0; }

static void wr_drop(webjob_t *j)
{
    plat_rwlock_write(&wr.lock);
    wr_drop_file(j);
    free(j->out);
    free(j->profile);
    memset(j, 0, sizeof *j);
    plat_rwlock_write_done(&wr.lock);
}

/* Room for new ones: of the finished only the last WR_KEEP stay. */
static void wr_tidy(void)
{
    static const char none[] = "The command could not be started: too many run at once.\n";
    for (;;) {
        webjob_t *old = NULL, *big = NULL;
        size_t files = 0;
        int done = 0;
        for (int i = 0; i < WR_JOBS; i++) {
            webjob_t *j = &wr.j[i];
            if (FLAG_GET(&j->state) != JOB_DONE) continue;
            if (j->unstarted) { j->unstarted = 0; webrun_out(j, none, sizeof none - 1); }
            free(j->profile);
            j->profile = NULL;
            done++;
            files += j->fn;
            if (!old || j->id < old->id) old = j;
            if (j->fn && (!big || j->id < big->id)) big = j;
        }
        if (done > WR_KEEP) wr_drop(old);
        else if (files > WR_FILES && big) { plat_rwlock_write(&wr.lock); wr_drop_file(big); plat_rwlock_write_done(&wr.lock); }
        else return;
    }
}

static webjob_t *wr_find(const char *id)
{
    int n;
    if (int_arg(id, 1, INT_MAX, &n)) return NULL;
    for (int i = 0; i < WR_JOBS; i++) if (FLAG_GET(&wr.j[i].state) != JOB_FREE && wr.j[i].id == n) return &wr.j[i];
    return NULL;
}

/* 1 = there is a file and it may be had: not one from while the position could be seen, when now it is hidden. */
static int wr_file_there(const webjob_t *j) { return j->has_file && !(j->file_where && hide_pos()); }

/* "exit_code":...,"file":... of a job; under the lock. */
static void wr_state(wr_text_t *t, const webjob_t *j)
{
    int done = FLAG_GET(&j->state) == JOB_DONE;
    wr_add(t, "\"id\":%d,\"command\":", j->id);
    wr_quote(t, j->command, strlen(j->command));
    wr_add(t, ",\"running\":%s,\"exit_code\":", done ? "false" : "true");
    if (done) wr_add(t, "%d", j->rc); else wr_add(t, "null");
    wr_add(t, ",\"started_utc\":%lld,\"file\":", j->utc);
    if (wr_file_there(j)) wr_add(t, "{\"name\":\"%s\",\"bytes\":%lu}", j->name, (unsigned long)j->fn);
    else wr_add(t, "null");
}

static void wr_job(web_conn_t *c, const char *query, int head)
{
    char id[16], from[24];
    long long at = 0;
    char *e = from;
    int r = wr_query(query, "id", id, sizeof id), f = wr_query(query, "from", from, sizeof from);
    if (f > 0) at = strtoll(from, &e, 10);
    if (r != 1 || f < 0 || (f && (!isdigit((unsigned char)*from) || *e || at == LLONG_MAX))) { wr_wrong(c, "Give the number of a command, and where to go on: job?id=7&from=0"); return; }
    webjob_t *j = wr_find(id);
    if (!j) { wr_say(c, 404, 0, "", "This command is not known any more."); return; }
    static const char hidden[] = "The position is hidden now. The output from before is not shown.\n";
    wr_text_t t = { 0 };
    plat_rwlock_read(&wr.lock);
    wr_add(&t, "{");
    wr_state(&t, j);                                   /* first: what has ended has written all */
    const char *b = j->out;
    size_t n = j->n;
    long long base = j->base;
    if (at < j->shown && hide_pos()) {                 /* one sentence stands for all of it; what follows is read as usual */
        wr_add(&t, ",\"from\":%lld,\"next\":%lld,\"lost\":true,\"text\":", at, j->shown);
        wr_quote(&t, hidden, sizeof hidden - 1);
        plat_rwlock_read_done(&wr.lock);
        wr_add(&t, "}\n");
        wr_send(c, 200, &t, head);
        return;
    }
    int lost = at < base;
    size_t i = lost ? 0 : at - base > (long long)n ? n : (size_t)(at - base), end;
    for (int k = 0; k < 3 && i && i < n && (b[i] & 0xC0) == 0x80; k++) i++;                /* not in the middle of a character */
    for (int k = 0; k < 3 && lost && i < n && (b[i] & 0xC0) == 0x80; k++) i++;
    end = n - i > WR_PIECE ? i + WR_PIECE : n;
    if (end < n || FLAG_GET(&j->state) != JOB_DONE)
        for (size_t k = 1; k <= 3 && k <= end - i; k++)
            if ((b[end - k] & 0xC0) == 0xC0) { if (wr_char((const unsigned char *)b + end - k, k) < 0) end -= k; break; }
    wr_add(&t, ",\"from\":%lld,\"next\":%lld,\"lost\":%s,\"text\":", base + (long long)i, base + (long long)end, lost ? "true" : "false");
    wr_quote(&t, n ? b + i : "", end - i);
    plat_rwlock_read_done(&wr.lock);
    wr_add(&t, "}\n");
    wr_send(c, 200, &t, head);
}

static void wr_jobs(web_conn_t *c, int head)
{
    wr_text_t t = { 0 };
    wr_add(&t, "{\"jobs\":[");
    plat_rwlock_read(&wr.lock);
    for (int below = INT_MAX, first = 1; ; first = 0) {        /* the newest first */
        const webjob_t *j = NULL;
        for (int i = 0; i < WR_JOBS; i++) if (FLAG_GET(&wr.j[i].state) != JOB_FREE && wr.j[i].id < below && (!j || wr.j[i].id > j->id)) j = &wr.j[i];
        if (!j) break;
        below = j->id;
        wr_add(&t, first ? "{" : ",\n{");
        wr_state(&t, j);
        wr_add(&t, "}");
    }
    plat_rwlock_read_done(&wr.lock);
    wr_add(&t, "]}\n");
    wr_send(c, 200, &t, head);
}

/* name: plain characters only, see wr_file_name(). */
static void wr_attach(web_conn_t *c, const char *name, const char *text, int head)
{
    char more[200];
    size_t k = strlen(name);
    snprintf(more, sizeof more, "Content-Disposition: attachment; filename=\"%s\"\r\n", name);
    web_reply(c, 200, k > 4 && !strcasecmp(name + k - 4, ".csv") ? "text/csv; charset=utf-8" : "text/plain; charset=utf-8", more, text, head);
}

static void wr_jobfile(web_conn_t *c, const char *query, int head)
{
    char id[16];
    webjob_t *j = wr_query(query, "id", id, sizeof id) == 1 ? wr_find(id) : NULL;
    if (!j) { wr_say(c, 404, 0, "", "This command is not known any more."); return; }
    plat_rwlock_read(&wr.lock);
    int there = wr_file_there(j);
    if (there) wr_attach(c, j->name, j->file, head);
    plat_rwlock_read_done(&wr.lock);
    if (!there) wr_say(c, 404, 0, "", "This command has no file.");
}

/* A name for the browser's download: the last part of what was typed, with nothing in it that a header or a system could mistake. */
static void wr_file_name(char *t, size_t n, const char *given, const char *usual)
{
    size_t k = 0;
    for (const char *p = given; *p; p++) if (strchr("/\\:", *p)) given = p + 1;
    for (const char *p = given; *p && k + 1 < n; p++) {
        if (((unsigned char)*p & 0xC0) == 0x80) continue;          /* one _ for a whole character */
        t[k++] = isalnum((unsigned char)*p) || strchr(" -_.()", *p) ? *p : '_';
    }
    while (k && (t[k - 1] == ' ' || t[k - 1] == '.')) k--;
    t[k] = 0;
    if (!k) snprintf(t, n, "%s", usual);
    else if (*t == '.') *t = '_';
}

/* ---- Profiles that the service keeps ---- */

#define WR_NAME_RULE "The name of a profile has 1 to 40 letters, digits, spaces or - _ . and does not begin with a dot."

/* The name as it is kept: without spaces around it, in lower case, without .ini. 0 = it can be used. */
static int wr_name(char t[WR_NAME + 8], const char *given)
{
    static const char *const taken[] = { "con", "prn", "aux", "nul" };            /* Windows' devices, also with something behind a dot */
    given += strspn(given, " ");
    size_t n = strlen(given);
    while (n && given[n - 1] == ' ') n--;
    if (n > 4 && !strncasecmp(given + n - 4, ".ini", 4)) n -= 4;
    while (n && given[n - 1] == ' ') n--;
    if (!n || n > WR_NAME || *given == '.') return -1;
    for (size_t i = 0; i < n; i++) {
        char ch = given[i];
        if (ch >= 'A' && ch <= 'Z') ch = (char)(ch - 'A' + 'a');
        if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || strchr(" -_.", ch))) return -1;
        t[i] = ch;
    }
    t[n] = 0;
    size_t stem = strcspn(t, ".");
    while (stem && t[stem - 1] == ' ') stem--;
    for (int i = 0; i < 4; i++) if (stem == 3 && !strncmp(t, taken[i], 3)) return -1;
    return stem == 4 && (!strncmp(t, "com", 3) || !strncmp(t, "lpt", 3)) && isdigit((unsigned char)t[3]) ? -1 : 0;
}

static int wr_folder(char *t, size_t n)
{
    char dir[1100];
    if (!data_dir(dir, sizeof dir, svc_system)) return 0;
    hist_path(t, n, dir, "profiles");
    return 1;
}
static int wr_path(char *t, size_t n, const char *name)            /* name: from wr_name() */
{
    char dir[1200], file[WR_NAME + 16];
    if (!wr_folder(dir, sizeof dir)) return 0;
    snprintf(file, sizeof file, "%s.ini", name);
    hist_path(t, n, dir, file);
    return 1;
}

/* The text of a kept profile. 0 = read. Any thread. */
static int profile_kept(const char *name, char *text, size_t n)
{
    char path[1300], t[WR_NAME + 8];
    if (wr_name(t, name) || !wr_path(path, sizeof path, t)) return -1;
    FILE *f = plat_fopen(path, "rb");
    if (!f) return -1;
    size_t k = fread(text, 1, n, f);
    int bad = ferror(f) || k >= n;
    fclose(f);
    text[bad ? 0 : k] = 0;
    return bad || strlen(text) != k ? -1 : 0;
}

/* 10 MHz, 8 mA, output on */
static void wr_profile_text(char *t, size_t n, const profile_t *pr)
{
    char hz[64];
    hz_text(hz, sizeof hz, pr->freq_only ? pr->freq : plan_freq(&pr->plan));
    snprintf(t, n, "%s, %d mA, output %s", hz, drive_ma[pr->drive], pr->enabled ? "on" : "off");
}

/* Takes the text of a profile apart. deep: also whether the device can make a frequency that stands there alone, a search.
   0 = good, else why (one line). */
static int wr_profile(const char *name, const char *text, int deep, profile_t *pr, char *why, size_t n)
{
    char t[4097];
    if (strlen(text) > 4095) { snprintf(why, n, "%s is too large to be a profile.", name); return -1; }
    strcpy(t, text);
    wr_catch(why, n);
    int bad = profile_parse(name, t, pr) || (pr->freq_only && (deep || !pr->freq.num) && profile_plan(name, pr));
    wr_caught(why);
    return bad;
}

typedef struct { int n; struct { char name[WR_NAME + 8]; long long utc; } a[4 * WR_PROFILES]; } wr_list_t;

static void wr_found(void *ctx, const char *file, int64_t size, int64_t utc)
{
    wr_list_t *l = ctx;
    char t[WR_NAME + 8];
    size_t k = strlen(file);
    (void)size;
    if (l->n == 4 * WR_PROFILES || k < 5 || strcmp(file + k - 4, ".ini") || wr_name(t, file) || strlen(t) != k - 4 || strncmp(t, file, k - 4)) return;     /* not ours */
    strcpy(l->a[l->n].name, t);
    l->a[l->n++].utc = utc;
}
static int wr_by_name(const void *a, const void *b) { return strcmp(a, b); }       /* the name comes first in it */

static void wr_all(wr_list_t *l)
{
    char dir[1200];
    l->n = 0;
    if (wr_folder(dir, sizeof dir)) plat_dir_list(dir, wr_found, l);
    qsort(l->a, (size_t)l->n, sizeof l->a[0], wr_by_name);
}

static void wr_profiles(web_conn_t *c, int head)
{
    static wr_list_t l;
    wr_text_t t = { 0 };
    wr_all(&l);
    wr_add(&t, "{\"profiles\":[");
    for (int i = 0; i < l.n; i++) {
        char text[4097], say[700];
        profile_t pr;
        int bad = profile_kept(l.a[i].name, text, sizeof text);
        if (bad) snprintf(say, sizeof say, "The file cannot be read, or it is too large to be a profile.");
        else if (!(bad = wr_profile(l.a[i].name, text, 0, &pr, say, sizeof say))) wr_profile_text(say, sizeof say, &pr);
        wr_add(&t, "%s{\"name\":\"%s\",\"saved_utc\":%lld,", i ? ",\n" : "", l.a[i].name, l.a[i].utc);
        if (bad) wr_add(&t, "\"frequency_hz\":null,\"output\":null,\"drive_ma\":null,\"text\":");
        else wr_add(&t, "\"frequency_hz\":%.10g,\"output\":%s,\"drive_ma\":%d,\"text\":", pr.freq_only ? freq_hz(pr.freq) : plan_fout(&pr.plan),
                    pr.enabled ? "true" : "false", drive_ma[pr.drive]);
        wr_quote(&t, say, strlen(say));
        wr_add(&t, "}");
    }
    wr_add(&t, "]}\n");
    wr_send(c, 200, &t, head);
}

static void wr_profile_get(web_conn_t *c, const char *query, int head)
{
    char given[200], name[WR_NAME + 8], file[WR_NAME + 16], text[4097];
    if (wr_query(query, "name", given, sizeof given) != 1 || wr_name(name, given)) { wr_wrong(c, WR_NAME_RULE); return; }
    if (profile_kept(name, text, sizeof text)) { wr_say(c, 404, 0, "", "There is no profile with this name."); return; }
    snprintf(file, sizeof file, "%s.ini", name);
    wr_attach(c, file, text, head);
}

static void wr_profile_keep(web_conn_t *c, const char *name, const char *text, int replace, const profile_t *pr)
{
    static wr_list_t l;
    char dir[1200], path[1300], say[300], more[80], what[160];
    snprintf(more, sizeof more, "\"name\":\"%s\"", name);
    if (!wr_folder(dir, sizeof dir) || !wr_path(path, sizeof path, name)) { wr_no(c, "The service has no folder for profiles."); return; }
    int there = plat_file_there(path);
    if (there && !replace) {
        snprintf(say, sizeof say, "There is a profile %s already.", name);
        strcat(more, ",\"exists\":true");
        wr_say(c, 200, 0, more, say);
        return;
    }
    wr_all(&l);
    if (!there && l.n >= WR_PROFILES) { snprintf(say, sizeof say, "%d profiles are kept, which is the most. Delete one first.", l.n); wr_no(c, say); return; }
    if (plat_make_dirs(dir) || plat_write_private(path, text)) {
        snprintf(say, sizeof say, "The profile could not be saved (error %lu).", plat_last_error());
        wr_no(c, say);
        return;
    }
    wr_profile_text(what, sizeof what, pr);
    snprintf(say, sizeof say, "Saved %s as %s.", what, name);
    event_add("web", "profile %s saved: %s", name, what);
    wr_say(c, 200, 1, more, say);
}

static int wr_true(const char *body, const char *field)
{
    char t[8];
    return json_field(body, field, t, sizeof t) && !strcmp(t, "true");
}

static void wr_profile_post(web_conn_t *c, const char *what, const char *body)
{
    static char given[8192], text[8192];
    char name[WR_NAME + 8], path[1300], why[700];
    profile_t pr;
    if (!json_field(body, "name", given, sizeof given) || wr_name(name, given)) { wr_wrong(c, WR_NAME_RULE); return; }
    if (!strcmp(what, "profile-delete")) {
        if (!wr_path(path, sizeof path, name) || !plat_file_there(path)) { wr_say(c, 404, 0, "", "There is no profile with this name."); return; }
        if (plat_file_remove(path)) { snprintf(why, sizeof why, "The profile could not be deleted (error %lu).", plat_last_error()); wr_no(c, why); return; }
        event_add("web", "profile %s deleted", name);
        snprintf(why, sizeof why, "Deleted %s.", name);
        wr_say(c, 200, 1, "", why);
        return;
    }
    if (!strcmp(what, "profile")) {
        if (!json_field(body, "text", text, sizeof text)) { wr_wrong(c, "The text of the profile is missing, or it is too large."); return; }
        if (wr_profile(name, text, 1, &pr, why, sizeof why)) { wr_wrong(c, why); return; }
    } else {
        dev_t_ d;
        if (ses_open(&d)) { wr_no(c, "Not enough memory."); return; }
        memset(&pr, 0, sizeof pr);
        wr_catch(why, sizeof why);
        int bad = read_config(&d, &pr.plan, &pr.enabled, &pr.drive);
        wr_caught(why);
        dev_close(&d);
        if (bad) { wr_no(c, *why ? why : "The device's settings cannot be read."); return; }
        const char *odd = plan_problem(&pr.plan);
        if (odd) { snprintf(why, sizeof why, "The device reports an unexpected %s; nothing saved.", odd); wr_no(c, why); return; }
        profile_make(&pr.plan, pr.enabled, pr.drive, text, sizeof text);
    }
    wr_profile_keep(c, name, text, wr_true(body, "replace"), &pr);
}

/* ---- Saved antenna tests and surveys ---- */

static const ant_t *wr_ants;                           /* for wr_ant_order(): only this thread */
static int wr_ant_order(const void *a, const void *b)
{
    int x = *(const int *)a, y = *(const int *)b;
    return ant_better(&wr_ants[x], &wr_ants[y]) ? -1 : ant_better(&wr_ants[y], &wr_ants[x]) ? 1 : x - y;
}

static void wr_antenna(web_conn_t *c, int head)
{
    char why[1400];
    ant_t *a;
    int bad;
    plat_rwlock_read(&keep_lock);
    int n = ant_load(&a, &bad, why, sizeof why);
    plat_rwlock_read_done(&keep_lock);
    if (n < 0) { wr_no(c, why); return; }
    int *order = malloc((size_t)(n + 1) * sizeof *order);
    if (!order) { free(a); web_say(c, 500, "", "Not enough memory."); return; }
    for (int i = 0; i < n; i++) order[i] = i;
    wr_ants = a;
    qsort(order, (size_t)n, sizeof *order, wr_ant_order);
    wr_text_t t = { 0 };
    wr_add(&t, "{\"tests\":[");
    for (int i = 0; i < n; i++) {
        const ant_t *p = &a[order[i]];
        wr_add(&t, "%s{\"number\":%d,\"utc\":", i ? ",\n" : "", order[i] + 1);
        wr_quote(&t, p->utc, strlen(p->utc));
        wr_add(&t, ",\"name\":");
        wr_quote(&t, p->name, strlen(p->name));
        wr_add(&t, ",\"seconds\":%d,\"four\":%.1f,\"used\":%.1f,\"received\":%.1f}", p->seconds, p->four, p->used, p->received);
    }
    wr_add(&t, "]}\n");
    free(order);
    free(a);
    wr_send(c, 200, &t, head);
}

static void wr_antenna_delete(web_conn_t *c, const char *body)
{
    char num[16], utc[40], why[1400], say[300];
    int number;
    ant_t gone;
    if (!json_field(body, "number", num, sizeof num) || int_arg(num, 1, 9999999, &number) || !json_field(body, "utc", utc, sizeof utc) || !*utc) {
        wr_wrong(c, "Give the number and the time of a test, as in the list: {\"number\":3,\"utc\":\"...\"}");
        return;
    }
    if (ant_delete(number, utc, &gone, why, sizeof why)) {
        char t[1450];
        snprintf(t, sizeof t, "Nothing was deleted: %s.", why);
        wr_no(c, t);
        return;
    }
    snprintf(say, sizeof say, "Deleted %s, %.1f dBHz.", gone.name, gone.four);
    event_add("web", "antenna test deleted: %s", gone.name);
    wr_say(c, 200, 1, "", say);
}

static void wr_surveys(web_conn_t *c, int head)
{
    enum { MOST = 1000 };                              /* the newest */
    char path[1200], why[1400];
    const char **at = calloc(MOST, sizeof *at), *p, *end;
    size_t size = 0, len;
    int n = 0, some = 0;
    char *b = NULL;
    if (at && !hide_pos() && keep_path(path, sizeof path, "survey.csv")) {
        plat_rwlock_read(&keep_lock);
        b = keep_read(path, &size, why, sizeof why);
        plat_rwlock_read_done(&keep_lock);
        if ((!b && *why) || (b && !keep_header_ok(b, size, survey_header))) {
            if (b) snprintf(why, sizeof why, "The file with the surveys has different columns (damaged, or another program wrote it)");
            strcat(why, ".");
            free(b); free(at);
            wr_no(c, why);
            return;
        }
    }
    for (p = b, end = b ? b + size : NULL; b && p < end; ) { const char *s = keep_line(&p, end, &len); if (len) at[n++ % MOST] = s; }
    wr_text_t t = { 0 };
    wr_add(&t, "{\"surveys\":[");
    for (int i = n - 1; i >= 0 && i >= n - MOST; i--) {
        char line[400], utc[32];
        long long s, fixes;
        double v[7];
        int used = 0, fine = 1;
        p = at[i % MOST];
        const char *q = keep_line(&p, end, &len);
        if (len >= sizeof line) continue;
        memcpy(line, q, len);
        line[len] = 0;
        if (sscanf(line, "%31[0-9TZ:.-],%lld,%lld,%lf,%lf,%lf,%lf,%lf,%lf,%lf%n", utc, &s, &fixes, v, v + 1, v + 2, v + 3, v + 4, v + 5, v + 6, &used) != 10 ||
            line[used] || parse_utc(utc) < 0) continue;            /* the header, or damage */
        for (int k = 0; k < 7; k++) fine = fine && fabs(v[k]) < 1e9;             /* no NaN either */
        if (!fine) continue;
        wr_add(&t, "%s{\"utc\":\"%s\",\"seconds\":%lld,\"fixes\":%lld,\"latitude\":%.7f,\"longitude\":%.7f,\"altitude_m\":%.2f,"
                   "\"spread_horizontal_m\":%.2f,\"spread_vertical_m\":%.2f}", some++ ? ",\n" : "", utc, s, fixes, v[0], v[1], v[2], hypot(v[4], v[5]), v[6]);
    }
    wr_add(&t, "]}\n");
    free(b);
    free(at);
    wr_send(c, 200, &t, head);
}

/* ---- Running a command ---- */

/* The line in parts, as the Windows app's terminal takes it apart. 0 = done, else what is wrong. */
static const char *wr_split(webjob_t *j)
{
    static const char *const names[] = { "lbe-mini-gpsdo-control-cli", "gpsdo-config-cli", "minigps" };      /* optional, as there */
    char *p = j->args;
    snprintf(j->args, sizeof j->args, "%s", j->command);
    p += strspn(p, " ");
    if (!*p) return "Type a command. help lists them.";
    for (int i = 0; i < 3; i++) {
        size_t n = strlen(names[i]);
        if (strncasecmp(p, names[i], n) || (p[n] && p[n] != ' ')) continue;
        p += n;
        p += strspn(p, " ");
        break;
    }
    j->argc = 1;
    while (*(p += strspn(p, " "))) {
        if (j->argc > WR_PARTS) return "The command has too many parts. Nothing was run.";
        char end = *p == '"' ? *p++ : ' ';
        j->argv[j->argc++] = p;
        while (*p && *p != end) p++;
        if (*p) *p++ = 0;
    }
    if (j->argc == 1) j->argv[j->argc++] = (char *)"help";
    return NULL;
}

static int wr_has(const webjob_t *j, int from, const char *a, const char *b)
{
    for (int i = from; i < j->argc; i++) if (!strcmp(j->argv[i], a) || (b && !strcmp(j->argv[i], b))) return i;
    return 0;
}

static int wr_is_option(const char *a) { return a[0] == '-' && (isalpha((unsigned char)a[1]) || a[1] == '-'); }

/* What does not belong here. 1 = refused, why says it. at: the command. cli_main() refuses most of it once more. */
static int wr_refused(const webjob_t *j, int at, char *why, size_t n)
{
    static const struct { const char *name, *text; } cmds[] = {
        { "nmea", "The NMEA server has a page of its own: NMEA server." }, { "ntp", "The NTP server has a page of its own: NTP server." },
        { "http", "The status server is on the page Automation." }, { "ubx", "The UBX bridge is on the page Automation." },
        { "web-password", "The password is set on the service's computer: sudo lbe-mini-gpsdo-control-cli web-password" },
        { "serve", "The service runs already: this is its web app." },
        { "tui", "tui needs a terminal of its own." }, { "tui-feed", "tui-feed is for programs." }, { "app-feed", "app-feed is for programs." } };
    static const struct { const char *name; int why; } opts[] = {
        { "--run", 0 }, { "--webhook", 0 }, { "--webhook-format", 0 }, { "--event-log", 0 }, { "--syslog", 0 },
        { "--direct", 1 }, { "--sim", 1 }, { "-s", 1 }, { "--config", 2 }, { "--system", 2 }, { "--history", 2 } };
    static const char *const whys[] = {
        "%s does not work in the web app: a command here has no alert actions. Those of the service are on the page Alerts and in its configuration.",
        "%s does not work in the web app, which belongs to the one device of its service.",
        "%s does not work in the web app, which works with the service's own files and settings." };
    for (int i = 1; i < j->argc; i++)
        for (size_t k = 0; k < sizeof opts / sizeof opts[0]; k++) if (!strcmp(j->argv[i], opts[k].name)) { snprintf(why, n, whys[opts[k].why], opts[k].name); return 1; }
    const char *cmd = j->argv[at];
    for (size_t k = 0; k < sizeof cmds / sizeof cmds[0]; k++) if (!strcmp(cmd, cmds[k].name)) { snprintf(why, n, "%s", cmds[k].text); return 1; }
    if (!strcmp(cmd, "events") && wr_has(j, at + 1, "-o", NULL)) { snprintf(why, n, "events -o would write a file on the service's computer. Use Export on the page Events."); return 1; }
    for (int i = at + 1; !strcmp(cmd, "report") && i < j->argc; i++) {
        if (!strcmp(j->argv[i], "--period")) { i++; continue; }
        if (wr_is_option(j->argv[i])) continue;
        snprintf(why, n, "report cannot read a file of the service's computer. Use the page History, or report --period week.");
        return 1;
    }
    return 0;
}

/* The question before a change, in the words of the Windows app. 0 = there is something wrong with the command: it will say
   so itself, and it runs read-only. */
static int wr_question(const webjob_t *j, int at, const profile_t *pr, char *q, size_t n)
{
    const char *cmd = j->argv[at], *pos[2] = { NULL, NULL };
    char hz[64], other[64], why[400];
    int ci = 0, np = 0, nth = 0;
    freq_t f, act;
    double out = 0;
    while (ci < COMMAND_COUNT && strcmp(cmd, commands[ci].name)) ci++;
    for (int i = at + 1; i < j->argc; i++) {
        const char *a = j->argv[i];
        uint64_t bit = option_bit(a);
        if (bit & ~commands[ci].opts) return 0;
        if (bit & O_PLAN) { if (++i == j->argc || int_arg(j->argv[i], 1, PLANS_MAX, &nth)) return 0; }
        else if (bit || !strcmp(a, "--hide-position")) continue;
        else if (wr_is_option(a) || np == commands[ci].max) return 0;
        else pos[np++] = a;
    }
    if (np < commands[ci].min) return 0;
    if (!strcmp(cmd, "set")) {
        plan_t list[PLANS_MAX];
        if (freq_check(pos[0], &f, why, sizeof why)) return 0;
        int found = plan_find(f, list, nth ? nth : 1, &act);
        hz_text(hz, sizeof hz, f);
        if (!found) act = f;
        hz_text(other, sizeof other, act);
        if (!freq_same(f, act)) snprintf(q, n, "%s is not available. Write the closest, %s, to the device?", hz, other);
        else if (nth) snprintf(q, n, "Write plan %d for %s to the device?", nth, hz);
        else snprintf(q, n, "Write %s to the device?", hz);
        out = freq_hz(act);
    } else if (!strcmp(cmd, "load")) {
        char what[160];
        wr_profile_text(what, sizeof what, pr);
        snprintf(q, n, "Apply %s to the device?", what);
        out = pr->freq_only ? freq_hz(pr->freq) : plan_fout(&pr->plan);
    } else if (!strcmp(cmd, "reg")) {
        BYTE a, v;
        if (byte_arg(pos[0], &a) || byte_arg(pos[1], &v) || !wr_has(j, at + 1, "--force", NULL)) return 0;
        snprintf(q, n, "Write %u (0x%02X) to register %u? Raw register writes can upset the PLL.", v, v, a);
    } else {
        if (strcmp(cmd, "drive") ? onoff(pos[0]) < 0 : drive_index(pos[0]) < 0) return 0;
        change_question(cmd, pos[0], q, n);
    }
    if (out && (out < PUB_MIN - 0.5 || out > PUB_MAX + 0.5)) snprintf(q + strlen(q), n - strlen(q), " It is outside the published range of 400 Hz to 810 MHz.");
    return 1;
}

/* load: the profile has come with the request, or it is a kept one, by the field "profile" or by the name in the command. */
static const char *wr_source(webjob_t *j, int at, const char *body, char *why, size_t n)
{
    static char text[8192], kept[8192];
    const char *arg = NULL, *from = NULL;
    char shown[WR_LINE + 8];
    int file = json_field(body, "file", text, sizeof text) && strcmp(text, "null");
    int named = !file && json_field(body, "profile", kept, sizeof kept) && strcmp(kept, "null");
    for (int i = at + 1; i < j->argc && !arg; i++) if (!wr_is_option(j->argv[i])) arg = j->argv[i];
    if (!file) {
        from = named ? kept : arg;
        if (!from) return "load needs a profile: choose a file, or give the name of a kept one.";
        if (profile_kept(from, text, sizeof text)) {
            snprintf(why, n, "There is no kept profile %.60s, and no file has come with the command.", from);
            return why;
        }
    }
    if (!arg) {
        if (!named || wr_name(j->given, kept) || *j->given == '-') strcpy(j->given, "profile");        /* only for its messages; -y would be an option */
        j->argv[j->argc++] = j->given;
        arg = j->given;
    }
    snprintf(shown, sizeof shown, "%s", arg);
    profile_t pr;
    if (wr_profile(shown, text, 1, &pr, why, n)) return why;
    return (j->profile = strdup(text)) ? NULL : "Not enough memory.";
}

static void wr_run(web_conn_t *c, const char *body)
{
    static char line[8192];
    char why[800], q[400];
    webjob_t *j = NULL;
    int busy = 0, at = 1, ro = 0, yes = wr_true(body, "yes");
    if (!json_field(body, "command", line, sizeof line)) { wr_wrong(c, "Give a command: {\"command\":\"status -t 10\"}"); return; }
    for (char *p = line; *p; p++) if (*p == '\t') *p = ' ';
    if (strlen(line) > WR_LINE) { wr_wrong(c, "The command is too long (500 characters at most). Nothing was run."); return; }
    if (!text_clean(line)) { wr_wrong(c, "The command has a character that cannot be used. Nothing was run."); return; }
    for (int i = 0; i < WR_JOBS; i++) {
        long state = FLAG_GET(&wr.j[i].state);
        busy += state == JOB_WAITING || state == JOB_RUNNING;
        if (state == JOB_FREE) j = &wr.j[i];
    }
    if (!j) { wr_no(c, "Too many commands run at once. Stop one, or wait for it to end."); return; }
    memset(j, 0, sizeof *j);
    strcpy(j->command, line);
    const char *bad = wr_split(j);
    if (bad) { wr_wrong(c, bad); return; }
    for (; at < j->argc && (!strcmp(j->argv[at], "--read-only") || !strcmp(j->argv[at], "--hide-position")); at++) ;
    if (at == j->argc) at--;                           /* an option alone: the core lists the commands */
    const char *cmd = j->argv[at];
    if (wr_refused(j, at, why, sizeof why)) { wr_wrong(c, why); return; }
    int help = wr_has(j, at, "--help", "-h");
    if (changes_device(cmd) && !help) {
        profile_t pr = { 0 };
        if (g_read_only) { wr_catch(why, sizeof why); ro_say(); wr_caught(why); wr_no(c, why); return; }
        if (!strcmp(cmd, "load")) {
            if ((bad = wr_source(j, at, body, why, sizeof why))) { wr_wrong(c, bad); return; }
            wr_profile("profile", j->profile, 0, &pr, why, sizeof why);
        }
        int typed = wr_has(j, at + 1, "-y", "--yes");
        if (!typed && !yes && !wr_has(j, 1, "--read-only", NULL)) {
            if (wr_question(j, at, &pr, q, sizeof q)) {
                wr_text_t t = { 0 };
                free(j->profile);
                memset(j, 0, sizeof *j);
                wr_add(&t, "{\"ok\":false,\"confirm\":");
                wr_quote(&t, q, strlen(q));
                wr_add(&t, "}\n");
                wr_send(c, 200, &t, 0);
                return;
            }
            ro = 1;
        }
        if (yes && !typed && strcmp(cmd, "reg")) j->argv[j->argc++] = (char *)"-y";
    }
    if (busy >= WR_RUN) {
        free(j->profile);
        memset(j, 0, sizeof *j);
        wr_no(c, "4 commands are running, which is the most. Stop one, or wait for it to end.");
        return;
    }
    if (!strcmp(cmd, "log") || !strcmp(cmd, "selftest")) {
        int o = wr_has(j, at + 1, "-o", NULL);
        if (!o && *cmd == 'l' && !help) {
            log_default_name(j->def, sizeof j->def);
            j->argv[j->argc++] = (char *)"-o";
            j->argv[j->argc++] = j->def;
            o = j->argc - 2;
        }
        if (o && o + 1 < j->argc) wr_file_name(j->name, sizeof j->name, j->argv[o + 1], *cmd == 'l' ? "log.csv" : "selftest.txt");
    } else if (!strcmp(cmd, "save"))
        for (int i = at + 1; i < j->argc; i++) if (!wr_is_option(j->argv[i])) { wr_file_name(j->name, sizeof j->name, j->argv[i], "profile.ini"); break; }
    if (ro) { memmove(j->argv + 2, j->argv + 1, (size_t)(j->argc - 1) * sizeof j->argv[0]); j->argv[1] = (char *)"--read-only"; j->argc++; }
    j->argv[0] = (char *)cmd;                          /* for webrun_file(); the session gets the program's name there */
    j->argv[j->argc] = NULL;
    j->where = !strcmp(cmd, "status") || !strcmp(cmd, "log") || !strcmp(cmd, "survey");
    j->open[0] = j->open[1] = !hide_pos() && !wr_has(j, 1, "--hide-position", NULL);
    j->utc = unix_now();
    j->id = ++wr.last;
    char more[40];
    snprintf(more, sizeof more, "\"job\":%d", j->id);
    FLAG_SET(&j->state, JOB_WAITING);
    wr_say(c, 200, 1, more, "Started.");
}

static void wr_stop(web_conn_t *c, const char *body)
{
    char id[16];
    webjob_t *j;
    if (!json_field(body, "job", id, sizeof id)) { wr_wrong(c, "Give the number of a command: {\"job\":7}"); return; }
    if (!(j = wr_find(id))) { wr_say(c, 404, 0, "", "This command is not known any more."); return; }
    int done = FLAG_GET(&j->state) == JOB_DONE;
    if (!done) FLAG_SET(&j->stop, 1);
    wr_say(c, 200, 1, "", done ? "It has ended already." : "It is told to stop.");
}

static int webrun_request(web_conn_t *c, const char *what, const char *query, const char *body, int head)
{
    wr_tidy();
    if (body) {
        if (!strcmp(what, "run")) wr_run(c, body);
        else if (!strcmp(what, "stop")) wr_stop(c, body);
        else if (!strcmp(what, "profile") || !strcmp(what, "profile-save") || !strcmp(what, "profile-delete")) wr_profile_post(c, what, body);
        else if (!strcmp(what, "antenna-delete")) wr_antenna_delete(c, body);
        else return 0;
    } else if (!strcmp(what, "job")) wr_job(c, query, head);
    else if (!strcmp(what, "jobs")) wr_jobs(c, head);
    else if (!strcmp(what, "jobfile")) wr_jobfile(c, query, head);
    else if (!strcmp(what, "profiles")) wr_profiles(c, head);
    else if (!strcmp(what, "profile")) wr_profile_get(c, query, head);
    else if (!strcmp(what, "antenna")) wr_antenna(c, head);
    else if (!strcmp(what, "surveys")) wr_surveys(c, head);
    else return 0;
    return 1;
}
