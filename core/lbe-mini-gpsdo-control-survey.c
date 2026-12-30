/*
 * lbe-mini-gpsdo-control-survey.c - saved antenna tests, self-test, position survey and the web page
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../license.txt)
 *
 * Part of the core: lbe-mini-gpsdo-control-core.c includes this file, so it is NOT compiled on its own and no
 * build line names it.
 *
 * antenna.csv and survey.csv are in data_dir(), one line per result, added at the end. When a command runs in a
 * service, its line goes to the client as a piece of a file (record F of the control channel) and the client writes it:
 * the files belong to the user who gave the command, not to the service. A command of the web app has no such user:
 * its results are the service's own.
 */

#ifndef LBE_HIDE_POS_DEFINED
#define LBE_HIDE_POS_DEFINED
int g_hide_pos;
#endif

static void hist_path(char *p, size_t n, const char *dir, const char *name);      /* folder and file name, in histfile.c */
static int selftest_write(const char *path, const char *text, size_t n);
static int svc_system;                   /* this program is the system's service (serve --system) */

/* ---- The files ---- */

#define KEEP_MAX (4 << 20)               /* a file of results larger than this is not one of ours */

static const char ant_header[] = "utc,name,seconds,strongest_four_dbhz,satellites_used,satellites_received\n";
static const char survey_header[] = "utc,seconds,fixes,latitude,longitude,altitude_m,height_ellipsoid_m,"
                                    "spread_east_m,spread_north_m,spread_vertical_m\n";

/* The whole path of a file of ours. 1 = done. */
static int keep_path(char *path, size_t n, const char *name)
{
    char dir[1100];
    if (!data_dir(dir, sizeof dir, svc_system)) return 0;
    hist_path(path, n, dir, name);
    return 1;
}

/* 1 when the text starts with this header line; a byte order mark and either line ending are allowed. */
static int keep_header_ok(const char *b, size_t n, const char *header)
{
    size_t h = strlen(header) - 1;
    if (n >= 3 && !memcmp(b, "\xEF\xBB\xBF", 3)) { b += 3; n -= 3; }
    return n > h && !memcmp(b, header, h) && (b[h] == '\n' || (n > h + 1 && b[h] == '\r' && b[h + 1] == '\n'));
}

/* The file's bytes with a 0 behind them, for the caller to free(). NULL with *why empty: there is none, or it is empty. */
static char *keep_read(const char *path, size_t *n, char *why, size_t whyn)
{
    char *b = NULL;
    *n = 0;
    why[0] = 0;
    errno = 0;
    FILE *f = plat_fopen(path, "rb");
    if (!f) {
        if (errno != ENOENT) snprintf(why, whyn, "%s cannot be read (%s)", path, strerror(errno));
        return NULL;
    }
    if (!(b = malloc(KEEP_MAX + 1))) snprintf(why, whyn, "not enough memory");
    else {
        *n = fread(b, 1, KEEP_MAX + 1, f);
        if (ferror(f)) snprintf(why, whyn, "%s cannot be read", path);
        else if (*n > KEEP_MAX) snprintf(why, whyn, "%s is too large to be a file of this program", path);
    }
    fclose(f);
    if (why[0] || !*n) { free(b); return NULL; }
    b[*n] = 0;
    return b;
}

/* Adds a line to one of our files, with the header first in a new one. A file with other columns is left alone.
   0 = done, else why says what is wrong. */
static int keep_add_now(const char *name, const char *header, const char *line, char *why, size_t whyn)
{
    char dir[1100], path[1200], text[800];
    size_t n;
    if (!data_dir(dir, sizeof dir, svc_system)) { snprintf(why, whyn, "there is no folder for the program's own files"); return -1; }
    if (plat_make_dirs(dir)) { snprintf(why, whyn, "the folder %s cannot be made (error %lu)", dir, plat_last_error()); return -1; }
    hist_path(path, sizeof path, dir, name);
    char *old = keep_read(path, &n, why, whyn);
    if (!old && why[0]) return -1;
    if (old && !keep_header_ok(old, n, header)) {
        free(old);
        snprintf(why, whyn, "%s has different columns (damaged, or another program wrote it); move it away", path);
        return -1;
    }
    /* a last line cut off (a full disk, a power cut) must not swallow the new one */
    snprintf(text, sizeof text, "%s%s", !old ? header : old[n - 1] != '\n' ? "\n" : "", line);
    free(old);
    errno = 0;
    FILE *f = plat_fopen(path, "ab");
    int ok = f && fputs(text, f) >= 0 && !plat_file_sync(f);
    if (f && fclose(f)) ok = 0;
    if (!ok) snprintf(why, whyn, "%s cannot be written (%s)", path, errno ? strerror(errno) : "unknown error");
    return ok ? 0 : -1;
}

/* In a service several commands of the web app and its list can want these files at once. */
static plat_rwlock_t keep_lock = PLAT_RWLOCK_INIT;

static int keep_add(const char *name, const char *header, const char *line, char *why, size_t whyn)
{
    plat_rwlock_write(&keep_lock);
    int r = keep_add_now(name, header, line, why, whyn);
    plat_rwlock_write_done(&keep_lock);
    return r;
}

/* The utc column. */
static void keep_utc(char *t, size_t n) { utc_now_text(t, n); }

/* 1 when the text can go into a file, to a terminal and into an app's list: UTF-8 without control characters. */
static int text_clean(const char *s)
{
    for (const unsigned char *p = (const unsigned char *)s; *p; ) {
        if (*p < 0x80) { if (*p < 32 || *p == 127) return 0; p++; continue; }
        int more = *p >= 0xC2 && *p < 0xE0 ? 1 : (*p & 0xF0) == 0xE0 ? 2 : *p >= 0xF0 && *p < 0xF5 ? 3 : 0;
        if (!more) return 0;
        unsigned long c = *p++ & (0x3Fu >> more);
        for (; more; more--, p++) {
            if ((*p & 0xC0) != 0x80) return 0;
            c = c << 6 | (*p & 0x3F);
        }
        if (c < 0xA0 || (c >= 0xD800 && c < 0xE000) || c > 0x10FFFF) return 0;
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* Saved antenna tests                                                  */
/* ------------------------------------------------------------------ */

#define ANT_FILE "antenna.csv"

/* NULL, or what is wrong with the name of a test. */
const char *ant_name_problem(const char *name)
{
    int chars = 0;
    for (const char *p = name; *p; p++) chars += ((unsigned char)*p & 0xC0) != 0x80;       /* UTF-8 */
    if (name[strspn(name, " \t")] == 0) return "the name is empty";
    if (chars > ANT_NAME_CHARS || strlen(name) >= sizeof ((ant_t *)0)->name) return "the name is too long (40 characters at most)";
    if (!text_clean(name)) return "the name has a control character, or it is not UTF-8";
    return NULL;
}

static void ant_line(char *o, size_t n, const ant_t *t)
{
    char q[2 * sizeof t->name + 1];
    size_t k = 0;
    for (const char *p = t->name; *p; p++) { if (*p == '"') q[k++] = '"'; q[k++] = *p; }
    q[k] = 0;
    snprintf(o, n, "%s,\"%s\",%d,%.1f,%.1f,%.1f\n", t->utc, q, t->seconds, t->four, t->used, t->received);
}

/* One line of the file, without its end. 1 = understood. */
static int ant_parse(const char *s, size_t len, ant_t *t)
{
    char line[400];
    if (len >= sizeof line) return 0;
    memcpy(line, s, len);
    line[len] = 0;
    if (strlen(line) != len || !text_clean(line)) return 0;
    char *p = strchr(line, ',');
    if (!p || p - line >= (int)sizeof t->utc) return 0;
    *p++ = 0;
    if (parse_utc(line) < 0) return 0;
    memset(t, 0, sizeof *t);
    snprintf(t->utc, sizeof t->utc, "%.23s", line);
    size_t k = 0;
    int quoted = *p == '"';                            /* a spreadsheet writes the quotes only where they are needed */
    if (quoted) p++;
    for (;; p++) {
        if (!*p) return 0;
        if (quoted && *p == '"') { if (p[1] != '"') { p++; break; } p++; }
        else if (!quoted && *p == ',') break;
        if (k + 1 >= sizeof t->name) return 0;
        t->name[k++] = *p;
    }
    int used = 0;
    if (sscanf(p, ",%d,%lf,%lf,%lf%n", &t->seconds, &t->four, &t->used, &t->received, &used) != 4 || p[used]) return 0;
    return t->seconds >= 0 && t->four >= 0 && t->four <= 99 && t->used >= 0 && t->used <= 255 && t->received >= 0 && t->received <= 255;
}

/* The next line from *p to end; the result's length is without the line end, and *p is then behind it. */
static const char *keep_line(const char **p, const char *end, size_t *len)
{
    const char *s = *p, *e = memchr(s, '\n', (size_t)(end - s));
    *p = e ? e + 1 : end;
    *len = (size_t)((e ? e : end) - s);
    if (*len && s[*len - 1] == '\r') --*len;
    return s;
}

int ant_load(ant_t **list, int *bad, char *why, size_t whyn)
{
    char path[1200];
    size_t n, len;
    int count = 0, room = 0;
    *list = NULL;
    *bad = 0;
    why[0] = 0;
    if (!keep_path(path, sizeof path, ANT_FILE)) { snprintf(why, whyn, "there is no folder for the program's own files"); return -1; }
    char *b = keep_read(path, &n, why, whyn);
    if (!b) return why[0] ? -1 : 0;
    if (!keep_header_ok(b, n, ant_header)) {
        free(b);
        snprintf(why, whyn, "%s has different columns (damaged, or another program wrote it)", path);
        return -1;
    }
    const char *p = b, *s;
    keep_line(&p, b + n, &len);
    while (p < b + n) {
        ant_t t;
        s = keep_line(&p, b + n, &len);
        if (!len) continue;
        if (!ant_parse(s, len, &t)) { ++*bad; continue; }
        if (count == room) {
            ant_t *more = realloc(*list, (size_t)(room += 64) * sizeof *more);
            if (!more) { free(b); free(*list); *list = NULL; snprintf(why, whyn, "not enough memory"); return -1; }
            *list = more;
        }
        (*list)[count++] = t;
    }
    free(b);
    return count;
}

int ant_save(const char *name, int seconds, double four, double used, double received, char *why, size_t whyn)
{
    ant_t t = { .seconds = seconds, .four = four, .used = used, .received = received };
    char line[400];
    const char *problem = ant_name_problem(name);
    if (problem) { snprintf(why, whyn, "%s", problem); return -1; }
    keep_utc(t.utc, sizeof t.utc);
    snprintf(t.name, sizeof t.name, "%s", name);
    ant_line(line, sizeof line, &t);
    return keep_add(ANT_FILE, ant_header, line, why, whyn);
}

/* Lines that are not understood stay in the file as they are. */
static int ant_delete_now(int number, const char *utc, ant_t *gone, char *why, size_t whyn)
{
    char path[1200], tmp[1210];
    size_t n, len;
    int count = 0, found = 0;
    ant_t t;
    why[0] = 0;
    if (!keep_path(path, sizeof path, ANT_FILE)) { snprintf(why, whyn, "there is no folder for the program's own files"); return -1; }
    char *b = keep_read(path, &n, why, whyn);
    if (!b && why[0]) return -1;
    if (b && !keep_header_ok(b, n, ant_header)) {
        free(b);
        snprintf(why, whyn, "%s has different columns (damaged, or another program wrote it)", path);
        return -1;
    }
    const char *p = b, *s = b;
    if (b) keep_line(&p, b + n, &len);
    while (b && p < b + n && !found) {
        s = keep_line(&p, b + n, &len);
        if (len && ant_parse(s, len, &t)) found = ++count == number;
    }
    if (!found) {
        free(b);
        if (count) snprintf(why, whyn, "there is no test number %d; 'antenna --list' shows the numbers", number);
        else snprintf(why, whyn, "no antenna test is saved");
        return -1;
    }
    if (utc && strcmp(utc, t.utc)) { free(b); snprintf(why, whyn, "the list has changed meanwhile"); return -1; }
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = plat_fopen(tmp, "wb");
    size_t head = (size_t)(s - b), tail = (size_t)(b + n - p);
    int ok = f && fwrite(b, 1, head, f) == head && fwrite(p, 1, tail, f) == tail && !plat_file_sync(f);
    if (f && fclose(f)) ok = 0;
    free(b);
    if (!ok || plat_file_replace(tmp, path)) {
        snprintf(why, whyn, "%s cannot be written (error %lu)", path, plat_last_error());
        plat_file_remove(tmp);
        return -1;
    }
    if (gone) *gone = t;
    return 0;
}

int ant_delete(int number, const char *utc, ant_t *gone, char *why, size_t whyn)
{
    plat_rwlock_write(&keep_lock);
    int r = ant_delete_now(number, utc, gone, why, whyn);
    plat_rwlock_write_done(&keep_lock);
    return r;
}

int ant_better(const ant_t *a, const ant_t *b) { return a->four != b->four ? a->four > b->four : a->used > b->used; }

/* "antenna --list" */
static int cmd_ant_list(void)
{
    char why[1400], diff[24];
    ant_t *t;
    int bad, n = ant_load(&t, &bad, why, sizeof why);
    if (n < 0) { io_eprintf("Cannot list the antenna tests: %s.\n", why); return 1; }
    if (bad) io_eprintf("%d line%s of the file not understood and left out.\n", bad, bad == 1 ? " was" : "s were");
    if (!n) { io_printf("No antenna test is saved. 'antenna --name TEXT' makes one.\n"); free(t); return 0; }
    int *order = malloc((size_t)n * sizeof *order);
    if (!order) { free(t); io_eprintf("Not enough memory.\n"); return 1; }
    for (int i = 0; i < n; i++) {                      /* best first; equal ones in the order they were made */
        int k = i;
        for (; k > 0 && ant_better(&t[i], &t[order[k - 1]]); k--) order[k] = order[k - 1];
        order[k] = i;
    }
    io_printf("Saved antenna tests, best first. Signal: average of the strongest four satellites, dBHz.\n"
              "        No  Signal  To newest  Used  Received  Seconds  Time (UTC)        Name\n");
    for (int i = 0; i < n; i++) {
        const ant_t *a = &t[order[i]];
        double d = a->four - t[n - 1].four;
        if (order[i] == n - 1) snprintf(diff, sizeof diff, "newest");
        else snprintf(diff, sizeof diff, "%+.1f", fabs(d) < 0.05 ? 0 : d);
        io_printf("%-4s  %4d  %6.1f  %9s  %4.1f  %8.1f  %7d  %.10s %.5s  %s\n", i ? "" : "best", order[i] + 1, a->four, diff, a->used,
                  a->received, a->seconds, a->utc, a->utc + 11, a->name);
    }
    if (n > 1) io_printf("The satellites in view change over the hours: compare tests made soon after each other.\n");
    free(order);
    free(t);
    return 0;
}

/* "antenna --delete N" */
static int cmd_ant_delete(int number)
{
    char why[1400];
    ant_t t;
    if (ant_delete(number, NULL, &t, why, sizeof why)) { io_eprintf("Nothing was deleted: %s.\n", why); return 1; }
    io_printf("Deleted test %d: %s, %.1f dBHz, %.1f satellites used, made %.10s %.5s UTC. Later tests move up by one number.\n",
              number, t.name, t.four, t.used, t.utc, t.utc + 11);
    return 0;
}

/* Keeps a line where the user is: here, or at the client's end. cmd names the file. 0 = done. */
static int keep_here(const char *cmd, const char *line)
{
    char why[1400];
    int ant = !strcmp(cmd, "antenna");
    if (keep_add(ant ? ANT_FILE : "survey.csv", ant ? ant_header : survey_header, line, why, sizeof why)) {
        io_eprintf("The result was not saved: %s.\n", why);
        return -1;
    }
    char path[1200];
    keep_path(path, sizeof path, ant ? ANT_FILE : "survey.csv");
    if (ant) io_printf("Saved. 'antenna --list' compares it with the others.\n");
    else io_printf("Saved in %s.\n", path);
    return 0;
}
static int keep_result(const char *cmd, const char *line) { return ses_remote() && !ses_web() ? ses_file(line) : keep_here(cmd, line); }

/* A piece of a file from the service, for a command of this file. -1 = not one of them, 0 = done, 1 = failed. */
static int survey_file(const char *cmd, const char *outfile, const char *p, int len)
{
    char line[800];
    if (!strcmp(cmd, "selftest")) return selftest_write(outfile, p, (size_t)len);
    if (strcmp(cmd, "antenna") && strcmp(cmd, "survey")) return -1;
    if (hide_pos() && !strcmp(cmd, "survey")) return 0;            /* hidden here only: the service cannot know that */
    if (len >= (int)sizeof line) return 1;
    memcpy(line, p, (size_t)len);
    line[len] = 0;
    return keep_here(cmd, line) != 0;
}

/* What cmd_antenna() does with a result that has a name. Returns the exit code. */
static int ant_keep(const char *name, int seconds, double four, double used, double received)
{
    ant_t t = { .seconds = seconds, .four = four, .used = used, .received = received };
    char line[400];
    keep_utc(t.utc, sizeof t.utc);
    snprintf(t.name, sizeof t.name, "%s", name);
    ant_line(line, sizeof line, &t);
    return keep_result("antenna", line) != 0;
}

/* ------------------------------------------------------------------ */
/* Position survey                                                      */
/* ------------------------------------------------------------------ */

/* Length of one degree of latitude and of longitude, in metres, on the WGS84 ellipsoid (as in ../gui/charts-sky.c). */
static void degree_metres(double lat, double *north, double *east)
{
    double f = lat * 3.14159265358979 / 180;
    *north = 111132.92 - 559.82 * cos(2 * f) + 1.175 * cos(4 * f);
    *east = 111412.84 * cos(f) - 93.5 * cos(3 * f);
}

/* Running mean and sum of squares (Welford) of the differences from the first fix, so that days of fixes lose no
   digits and 180 degrees of longitude is no special place. */
int survey_add(survey_t *s, const gpsstate_t *g)
{
    if (!g->have_pvt || g->pvt_mono == s->last) return 0;
    s->last = g->pvt_mono;
    if (!g->fix_ok || (g->fix != 3 && g->fix != 4)) return 0;      /* 4: 3D with dead reckoning */
    double v[4] = { g->lat, g->lon, g->alt, g->height };
    if (!s->n) memcpy(s->first, v, sizeof v);
    s->n++;
    for (int i = 0; i < 4; i++) {
        double x = i == 1 ? remainder(v[1] - s->first[1], 360) : v[i] - s->first[i], d = x - s->mean[i];
        s->mean[i] += d / (double)s->n;
        s->sq[i] += d * (x - s->mean[i]);
    }
    return 1;
}

int survey_get(const survey_t *s, survey_result_t *r)
{
    double kn, ke;
    memset(r, 0, sizeof *r);
    r->fixes = s->n;
    if (s->n < SURVEY_FIXES) return 0;
    r->lat = s->first[0] + s->mean[0];
    r->lon = remainder(s->first[1] + s->mean[1], 360);
    r->alt = s->first[2] + s->mean[2];
    r->height = s->first[3] + s->mean[3];
    degree_metres(r->lat, &kn, &ke);
    r->north = sqrt(s->sq[0] / (double)s->n) * kn;
    r->east = sqrt(s->sq[1] / (double)s->n) * ke;
    r->horizontal = hypot(r->north, r->east);
    r->vertical = sqrt(s->sq[2] / (double)s->n);
    return 1;
}

static void survey_line(char *o, size_t n, const survey_result_t *r, long long seconds)
{
    char utc[32];
    keep_utc(utc, sizeof utc);
    snprintf(o, n, "%s,%lld,%lld,%.7f,%.7f,%.2f,%.2f,%.2f,%.2f,%.2f\n", utc, seconds, r->fixes, r->lat, r->lon, r->alt, r->height,
             r->east, r->north, r->vertical);
}

int survey_save(const survey_result_t *r, long long seconds, char *why, size_t whyn)
{
    char line[400];
    if (hide_pos()) { snprintf(why, whyn, "the position is hidden"); return -1; }
    survey_line(line, sizeof line, r, seconds);
    return keep_add("survey.csv", survey_header, line, why, whyn);
}

static DWORD survey_progress_ms(void)
{
    const char *e = g_sim ? getenv("GPSDO_SIM_PROGRESS") : NULL;       /* seconds, for tests */
    return e && atoi(e) > 0 ? (DWORD)atoi(e) * 1000 : 600000;
}

/* "survey" */
static int cmd_survey(dev_t_ *d, int seconds)
{
    if (seconds < 0) seconds = SURVEY_S;
    static const int wanted[] = { 0x07 };
    ubx_t u = { 0 };
    gpsstate_t g = { 0 };
    survey_t s = { 0 };
    survey_result_t r;
    char t[32];
    int rc = 0;
    break_on();
    ubx_enable(d, wanted[0], 1);
    dur_text(t, sizeof t, seconds);
    io_printf("Position survey for %s. Leave the antenna still. Press Ctrl+C to end early with the result so far.\n", t);
    if (hide_pos()) io_printf("The position is hidden: only the spread is shown, and nothing is saved.\n");
    io_flush();
    ULONGLONG start = plat_tick64_ms(), end = run_end(seconds), said = start;
    DWORD every = survey_progress_ms();
    while (running(end)) {
        int k = input_read(d, 100);
        if (k < 0) { io_eprintf("Read error %lu - device unplugged? The result so far:\n", plat_last_error()); rc = 1; break; }
        if (k == 1 && (d->inbuf[2] & 0x80))
            for (int i = 3; i < d->in_len; i++) { ubx_feed(&u, d->inbuf[i], &g); survey_add(&s, &g); }
        if (plat_tick64_ms() - said >= every) {
            said += (plat_tick64_ms() - said) / every * every;     /* one line after a sleep of the computer */
            dur_text(t, sizeof t, (long long)(said - start) / 1000);
            if (!survey_get(&s, &r)) io_printf("  %s: %lld fixes so far\n", t, s.n);
            else if (hide_pos()) io_printf("  %s: %lld fixes, spread %.2f m horizontal, %.2f m vertical\n", t, s.n, r.horizontal, r.vertical);
            else io_printf("  %s: %lld fixes, average %.7f, %.7f, %.1f m, spread %.2f m horizontal, %.2f m vertical\n", t, s.n,
                           r.lat, r.lon, r.alt, r.horizontal, r.vertical);
            io_flush();
        }
    }
    long long took = (long long)(plat_tick64_ms() - start + 500) / 1000;
    ubx_enable(d, wanted[0], 0);
    if (!survey_get(&s, &r)) {
        io_printf("Not enough 3D fixes for a result (%lld; at least %d are needed). Nothing was saved.\n", s.n, SURVEY_FIXES);
        return 1;
    }
    dur_text(t, sizeof t, took);
    io_printf("Result over %s, %lld fixes:\n", t, r.fixes);
    if (!hide_pos())
        io_printf("  Latitude             %.7f\n  Longitude            %.7f\n"
                  "  Altitude             %.1f m above sea level (%.1f m above the ellipsoid)\n", r.lat, r.lon, r.alt, r.height);
    io_printf("  Horizontal spread    %.2f m (%.2f m east-west, %.2f m north-south)\n  Vertical spread      %.2f m\n",
              r.horizontal, r.east, r.north, r.vertical);
    if (took < 86400) io_printf("The errors change with the satellites in view: a day or more gives a better average.\n");
    if (hide_pos()) return rc;
    io_printf("Reference position for the app's Position page:\n  %.7f, %.7f\n"
              "It improves the position plots, not the timing: nothing is sent to the device.\n", r.lat, r.lon);
    char line[400];
    survey_line(line, sizeof line, &r, took);
    return keep_result("survey", line) ? 1 : rc;
}

/* ------------------------------------------------------------------ */
/* Self-test                                                            */
/* ------------------------------------------------------------------ */

#define SELFTEST_S    20
#define SELFTEST_WEAK 30                 /* dBHz: the strongest four below this are a warning */

static const char selftest_title[] = "LBE-Mini GPSDO Control self-test";

/* NULL, or why the report cannot go to this file: it is there and is no such report. */
static const char *selftest_file_problem(const char *path)
{
    char t[sizeof selftest_title] = "";
    FILE *f = plat_fopen(path, "rb");
    if (!f) return NULL;
    size_t n = plat_file_is_chardev(f) ? 0 : fread(t, 1, sizeof t - 1, f);
    fclose(f);
    return n && strcmp(t, selftest_title) ? "is there already and is no self-test report; choose another name" : NULL;
}

static int selftest_write(const char *path, const char *text, size_t n)
{
    errno = 0;
    FILE *f = path ? plat_fopen(path, "wb") : NULL;
    int ok = f && fwrite(text, 1, n, f) == n;
    if (f && fclose(f)) ok = 0;
    if (ok) io_printf("Report written to %s.\n", path);
    else io_eprintf("Cannot write %s (%s).\n", path ? path : "the report", errno ? strerror(errno) : "unknown error");
    return !ok;
}

enum { ST_PASS, ST_WARN, ST_FAIL, ST_SKIP };
typedef struct { char text[8000]; int len, n[4]; } selftest_t;

LBE_PRINTF(2, 3) static void st_text(selftest_t *s, const char *fmt, ...)
{
    char t[500];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(t, sizeof t, fmt, ap);
    va_end(ap);
    io_printf("%s", t);
    io_flush();
    s->len += snprintf(s->text + s->len, sizeof s->text - (size_t)s->len, "%s", t);
    if (s->len >= (int)sizeof s->text) s->len = sizeof s->text - 1;
}

LBE_PRINTF(4, 5) static void st_line(selftest_t *s, int kind, const char *what, const char *fmt, ...)
{
    static const char *const names[] = { "PASS", "WARN", "FAIL", "SKIP" };
    char t[400];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(t, sizeof t, fmt, ap);
    va_end(ap);
    s->n[kind]++;
    st_text(s, "%s  %-20s %s\n", names[kind], what, t);
}

/* Signal or lock is good at the end; drops: how often it went meanwhile. */
static void st_state(selftest_t *s, const char *what, const char *good, int drops)
{
    if (drops) st_line(s, ST_WARN, what, "%s, but it was lost %d time%s during the test", good, drops, drops == 1 ? "" : "s");
    else st_line(s, ST_PASS, what, "%s", good);
}

/* The folder of the program's own files, or the service's when the service runs the test. */
static void st_folder(selftest_t *s)
{
    char dir[1100], path[1200];
    const char *what = ses_remote() ? "Service's folder" : "Data folder";
    if (!data_dir(dir, sizeof dir, ses_remote() && svc_system)) { st_line(s, ST_FAIL, what, "there is none for this user"); return; }
    if (plat_make_dirs(dir)) {
        st_line(s, ST_FAIL, what, "cannot be made (error %lu); saved tests and events need it", plat_last_error());
        return;
    }
    hist_path(path, sizeof path, dir, "selftest.tmp");
    FILE *f = plat_fopen(path, "wb");
    int ok = f && fputs("test\n", f) >= 0;
    if (f && fclose(f)) ok = 0;
    if (f) plat_file_remove(path);
    if (ok) st_line(s, ST_PASS, what, "can be written");             /* its name holds the user's: not in a report */
    else st_line(s, ST_FAIL, what, "cannot be written (error %lu): check its rights and the free space", plat_last_error());
}

static int cmd_selftest(const char *serial, int seconds, const char *outfile)
{
    static const int wanted[] = { 0x07, 0x22, 0x04, 0x35, 0x30 };      /* PVT, CLOCK, DOP, SAT, SVINFO */
    selftest_t *s = calloc(1, sizeof *s);
    gpsstate_t g = { 0 };
    ubx_t u = { 0 };
    dev_t_ d;
    devinfo_t list[16];
    char t[200];
    int open = 0, i;
    if (!s) { io_eprintf("Not enough memory.\n"); return 1; }
    break_on();
    utc_now_text(t, sizeof t);
    st_text(s, "%s, %s\n", selftest_title, t);
    plat_os_version(t, sizeof t);
    st_line(s, ST_PASS, "Program and system", "version %s (%s), %s%s", MINIGPS_VERSION, MINIGPS_PLATFORM, t, g_sim ? ", simulated device" : "");

    int n = enum_devices(list, 16);
    const char *none = plat_hid_unavailable();
    if (!n && !g_ses) st_line(s, ST_FAIL, "Device found", "%s", none ? none : "no: check the USB cable, or try another port");
    else if (n > 1 && !serial && !g_ses) st_line(s, ST_FAIL, "Device found", "%d of them: choose one with -s SERIAL ('list' shows them)", n);
    else if (dev_open(&d, serial)) st_line(s, ST_FAIL, "Device found", "it could not be opened, see the message");
    else {
        open = 1;
        st_line(s, ST_PASS, "Device found", "%s, serial %.40s", d.info.product, d.info.serial);
    }

    if (!open) {
        static const char *const rest[] = { "Firmware", "Settings", "Output frequency", "Reports", "GPS signal", "PLL lock", "GPS fix",
                                            "Satellites", "Receiver messages", "Time accuracy", "Computer clock" };
        for (i = 0; i < (int)(sizeof rest / sizeof rest[0]); i++) st_line(s, ST_SKIP, rest[i], "no device");
        goto folder;
    }
    int v = d.info.version;
    if (v == 0x0117) st_line(s, ST_PASS, "Firmware", "1.17, the one this program was tried with");
    else st_line(s, ST_WARN, "Firmware", "%x.%02x: this program was tried with 1.17 only", v >> 8, v & 0xFF);

    plan_t p;
    int en = 1, drv = 0, have = !read_config(&d, &p, &en, &drv);
    const char *bad = have && (!p.n31 || !p.n1_hs || !p.nc1_ls) ? "dividers" : have ? plan_problem(&p) : NULL;
    if (!have) st_line(s, ST_FAIL, "Settings", "they cannot be read");
    else if (bad) st_line(s, ST_FAIL, "Settings", "the %s read back is not plausible; compare with 'info'", bad);
    else st_line(s, ST_PASS, "Settings", "read; the dividers are plausible, output %s, %d mA", en ? "on" : "off", drive_ma[drv & 3]);
    if (!have || bad) st_line(s, ST_SKIP, "Output frequency", "no usable settings");
    else {
        double f = plan_fout(&p);
        char hz[48];
        int in = f >= PUB_MIN - 0.5 && f <= PUB_MAX + 0.5;
        st_line(s, in ? ST_PASS : ST_WARN, "Output frequency", "%s Hz%s", plan_hz_text(&p, hz, sizeof hz), in ? "" : ", outside the published range of 400 Hz to 810 MHz");
    }

    for (i = 0; i < 5; i++) ubx_enable(&d, wanted[i], 1);
    io_printf("Watching the device for %d s...\n", seconds);
    io_flush();
    ULONGLONG start = plat_tick64_ms(), end = run_end(seconds), last = start, gap = 0;
    int reports = 0, flags = 0, seen = 0, drops[2] = { 0 }, dead = 0;
    unsigned long tacc = 0;
    long long pvt = 0;
    double off = 0;
    int have_off = 0;
    while (running(end)) {
        int r = input_read(&d, 100);
        if (r < 0) { dead = 1; io_eprintf("Read error %lu - device unplugged?\n", plat_last_error()); break; }
        ULONGLONG now = plat_tick64_ms();
        if (now - last > gap) gap = now - last;
        if (r != 1) continue;
        last = now;
        reports++;
        flags = d.inbuf[2];
        for (i = 0; i < 2; i++) {                      /* good before and bad now: it dropped */
            if (!(flags & 1 << i)) seen |= 1 << i;
            else if (seen & 1 << i) { seen &= ~(1 << i); drops[i]++; }
        }
        for (i = 3; (flags & 0x80) && i < d.in_len; i++) {
            ubx_feed(&u, d.inbuf[i], &g);
            if (!g.have_pvt || g.pvt_mono == pvt) continue;
            pvt = g.pvt_mono;                          /* a new NAV-PVT, still in u.payload */
            tacc = (uint32_t)le32(u.payload + 12);
            long long utc;
            have_off = (g.valid & 3) == 3 && pvt_utc(&g, &utc);
            if (have_off) off = (double)(plat_utc_100ns() - (mono_100ns() - pvt) - (utc + NTP_1900)) / 1e7;
        }
    }
    double took = (double)(plat_tick64_ms() - start) / 1000;
    for (i = 0; i < 5; i++) ubx_enable(&d, wanted[i], 0);
    dev_close(&d);
    DWORD now = plat_tick_ms();
#define FRESH(tick) ((tick) && now - (tick) < LOG_STALE_MS)
    int fresh_pvt = g.have_pvt && FRESH(g.pvt_tick), fix = fresh_pvt && g.fix_ok && g.fix >= 2;

    if (!reports) st_line(s, ST_FAIL, "Reports", "none came in %.0f s%s", took, dead ? ": the device was unplugged" : "");
    else st_line(s, dead ? ST_FAIL : gap > 2000 ? ST_WARN : ST_PASS, "Reports", "%.1f a second, longest pause %.1f s%s", reports / (took > 0.1 ? took : 0.1),
                 (double)gap / 1000, dead ? "; then the device was unplugged" : "");
    if (!reports) { st_line(s, ST_SKIP, "GPS signal", "no reports"); st_line(s, ST_SKIP, "PLL lock", "no reports"); }
    else {
        if (flags & 1) st_line(s, ST_FAIL, "GPS signal", "none: check the antenna and its cable, and give it a clear view of the sky");
        else st_state(s, "GPS signal", "yes", drops[0]);
        if (!(flags & 2)) st_state(s, "PLL lock", "locked", drops[1]);
        else if (flags & 1) st_line(s, ST_SKIP, "PLL lock", "not locked: it cannot be judged without GPS signal");
        else if (!en) st_line(s, ST_SKIP, "PLL lock", "not locked: it cannot be judged while the output is off");
        else st_line(s, ST_FAIL, "PLL lock", "not locked; just after power-on, try again in some minutes");
    }
    if (!fresh_pvt) st_line(s, ST_SKIP, "GPS fix", "the receiver does not report it");
    else st_line(s, !fix ? ST_FAIL : g.fix == 2 ? ST_WARN : ST_PASS, "GPS fix", "%s%s", fix_name(g.fix), g.fix >= 2 && !g.fix_ok ? ", which the receiver calls not usable" : "");
    if (!FRESH(g.sat_tick)) st_line(s, ST_SKIP, "Satellites", "the receiver does not report them");
    else {
        double four = strongest_four(&g);
        int kind = g.sats_used < 4 ? ST_FAIL : four < SELFTEST_WEAK ? ST_WARN : ST_PASS;
        st_line(s, kind, "Satellites", "%d used, %d with a signal, the strongest four %.1f dBHz%s", g.sats_used, g.sats_seen, four,
                g.sats_used < 4 ? "; a fix needs 4" : four < SELFTEST_WEAK ? ": weak, try another place ('antenna --name' compares)" : "");
    }
    t[0] = 0;
    int missing = 0;
#define MISSING(cond, name) do { if (cond) { missing++; snprintf(t + strlen(t), sizeof t - strlen(t), "%s%s", *t ? ", " : "", name); } } while (0)
    MISSING(!fresh_pvt, "NAV-PVT");
    MISSING(!FRESH(g.clk_tick), "NAV-CLOCK");
    MISSING(fix && !FRESH(g.dop_tick), "NAV-DOP");
    MISSING(!FRESH(g.sat_tick), "NAV-SAT");
    if (missing) st_line(s, ST_FAIL, "Receiver messages", "missing: %s", t);
    else st_line(s, ST_PASS, "Receiver messages", "NAV-PVT, NAV-CLOCK, %s%s", fix ? "NAV-DOP, " : "", g.navsat_tick ? "NAV-SAT" : "NAV-SVINFO");
    if (!fresh_pvt || !tacc || tacc == 0xFFFFFFFFul) st_line(s, ST_SKIP, "Time accuracy", "the receiver gives no estimate");
    else st_line(s, tacc > 1000 ? ST_WARN : ST_PASS, "Time accuracy", "%lu ns, the receiver's estimate, without the delay of USB", tacc);
    if (!have_off || !fresh_pvt) st_line(s, ST_SKIP, "Computer clock", "no GPS time to compare with");
    else if (fabs(off) <= 2) st_line(s, ST_PASS, "Computer clock", "within 2 s of GPS time (%+.1f s)", fabs(off) < 0.05 ? 0 : off);
    else st_line(s, ST_FAIL, "Computer clock", "%.0f s %s of GPS time: check this computer's time setting", fabs(off), off > 0 ? "ahead" : "behind");
#undef MISSING
#undef FRESH
folder:
    st_folder(s);
    st_text(s, "Result: %s. %d passed, %d warning%s, %d failed, %d skipped.\n", s->n[ST_FAIL] ? "FAIL" : "PASS", s->n[ST_PASS], s->n[ST_WARN],
            s->n[ST_WARN] == 1 ? "" : "s", s->n[ST_FAIL], s->n[ST_SKIP]);
    int rc = s->n[ST_FAIL] ? 3 : 0;
    if (outfile && (ses_remote() ? ses_file(s->text) : selftest_write(outfile, s->text, strlen(s->text)))) rc = 1;
    free(s);
    return rc;
}

typedef struct { const char *name; int list, del; } survey_opt_t;      /* --name, --list, --delete */

/* What cli_main() checks and does for the commands of this file before a service or the device is asked.
   Returns an exit code, or -1: go on. */
static int survey_args(const char *cmd, const survey_opt_t *o, int secs, const char *outfile)
{
    if (!strcmp(cmd, "antenna")) {
        if (o->list + (o->del > 0) + (o->name != NULL) > 1) { io_eprintf("antenna takes only one of --name, --list and --delete.\n"); return 2; }
        if ((o->list || o->del) && secs >= 0) { io_eprintf("-t goes with a test, not with --list or --delete.\n"); return 2; }
        if ((o->list || o->del) && ses_remote() && !ses_web()) { io_eprintf("The saved tests are the client's, not the service's.\n"); return 2; }
        if (o->list) return cmd_ant_list();
        if (o->del) return cmd_ant_delete(o->del);
        const char *problem = o->name ? ant_name_problem(o->name) : NULL;
        if (problem) { io_eprintf("--name: %s.\n", problem); return 2; }
    }
    if (!strcmp(cmd, "survey") && secs >= 0 && secs < SURVEY_MIN_S) {
        io_eprintf("survey: -t takes at least %d seconds; a day (86400) or two give a good average.\n", SURVEY_MIN_S);
        return 2;
    }
    if (!strcmp(cmd, "selftest")) {
        if (secs >= 0 && (secs < 5 || secs > 3600)) { io_eprintf("selftest: -t takes 5 to 3600 seconds.\n"); return 2; }
        const char *problem = outfile && !ses_remote() ? selftest_file_problem(outfile) : NULL;
        if (problem) { io_eprintf("%s %s.\n", outfile, problem); return 2; }
    }
    return -1;
}

/* ------------------------------------------------------------------ */
/* Web page                                                             */
/* ------------------------------------------------------------------ */

/* The last alerts and recoveries, for /status and the page. Any thread. */
static struct { plat_rwlock_t lock; int n; struct { int raised; char line[128]; } a[WEB_ALERTS]; } web_last = { .lock = PLAT_RWLOCK_INIT };

void web_alert(int raised, const char *line)
{
    plat_rwlock_write(&web_last.lock);
    memmove(&web_last.a[1], &web_last.a[0], sizeof web_last.a[0] * (WEB_ALERTS - 1));       /* newest first */
    web_last.a[0].raised = raised != 0;
    snprintf(web_last.a[0].line, sizeof web_last.a[0].line, "%s", line);
    if (web_last.n < WEB_ALERTS) web_last.n++;
    plat_rwlock_write_done(&web_last.lock);
}

static void web_alerts_forget(void)
{
    plat_rwlock_write(&web_last.lock);
    web_last.n = 0;
    plat_rwlock_write_done(&web_last.lock);
}

/* The satellites with a signal and the last alerts, for status_json(): k bytes are in o already. Returns the new k. */
static int status_more(const status_t *s, int sat, char *o, int k, int n)
{
#define J(...) do { if (k < n) k += snprintf(o + k, (size_t)(n - k), __VA_ARGS__); } while (0)
    const gpsstate_t *g = s->g;
    if (!sat) J("  \"satellites\": null,\n");
    else {
        J("  \"satellites\": [");
        for (int i = 0; i < g->nsat; i++)
            J("%s\n    { \"system\": \"%c\", \"id\": %d, \"cno\": %d, \"used\": %s }", i ? "," : "", g->sat_sys[i], g->sat_id[i], g->sat_cno[i],
              g->sat_used_flag[i] ? "true" : "false");
        J("\n  ],\n");
    }
    J("  \"last_alerts\": [");
    plat_rwlock_read(&web_last.lock);
    for (int i = 0; i < web_last.n; i++) {
        char t[6 * sizeof web_last.a[0].line + 8];
        json_escape(t, sizeof t, web_last.a[i].line);
        J("%s\n    { \"raised\": %s, \"text\": \"%s\" }", i ? "," : "", web_last.a[i].raised ? "true" : "false", t);
    }
    J("%s],\n", web_last.n ? "\n  " : "");
    plat_rwlock_read_done(&web_last.lock);
#undef J
    return k;
}

/* 1 when the request's Accept lines name text/html, as every browser's do; others (curl) get the plain text. */
static int web_wanted(const char *req)
{
    for (const char *p = strchr(req, '\n'); p && p[1] && p[1] != '\r' && p[1] != '\n'; p = strchr(p + 1, '\n'))
        if (!strncasecmp(p + 1, "Accept:", 7))
            for (const char *v = p + 8; *v && *v != '\r' && *v != '\n'; v++)
                if (!strncasecmp(v, "text/html", 9)) return 1;
    return 0;
}

/* It loads nothing from elsewhere, and no other page may show it in a frame. */
#define WEB_POLICY "Content-Security-Policy: default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; " \
                   "connect-src 'self'; img-src data:; base-uri 'none'; form-action 'none'; frame-ancestors 'none'\r\n"

/* The page at /. It asks /status every 2 s; it changes nothing and knows no position. */
static const char web_page[] =
    "<!DOCTYPE html>\n"
    "<html lang=\"en\">\n"
    "<head>\n"
    "<meta charset=\"utf-8\">\n"
    "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n"
    "<meta name=\"color-scheme\" content=\"light dark\">\n"
    "<title>LBE-Mini GPSDO Control</title>\n"
    "<link rel=\"icon\" href=\"data:,\">\n"
    "<style>\n"
    ":root { color-scheme: light dark; --bg: #f1f5f9; --card: #fff; --line: #d5dce5; --text: #0f172a; --dim: #526073;\n"
    "  --ok: #15803d; --bad: #b91c1c; --warn: #b45309; --off: #64748b; --track: #e2e8f0;\n"
    "  --G: #16a34a; --R: #2563eb; --E: #9333ea; --B: #db2777; --S: #b45309; --J: #0d9488; }\n"
    "@media (prefers-color-scheme: dark) { :root { --bg: #0b1120; --card: #172033; --line: #2b3a52; --text: #e8edf5; --dim: #a3b1c6;\n"
    "  --ok: #4ade80; --bad: #f87171; --warn: #fbbf24; --off: #94a3b8; --track: #26344b;\n"
    "  --G: #4ade80; --R: #38bdf8; --E: #c084fc; --B: #f472b6; --S: #fbbf24; --J: #2dd4bf; } }\n"
    "* { box-sizing: border-box; }\n"
    "body { margin: 0; background: var(--bg); color: var(--text); font: 16px/1.4 system-ui, \"Segoe UI\", Roboto, sans-serif; }\n"
    "main { max-width: 1080px; margin: 0 auto; padding: 14px; }\n"
    "h1 { font-size: 1.05rem; margin: 0; }\n"
    "h2 { font-size: 1rem; margin: 0 0 8px; }\n"
    ".dim { color: var(--dim); font-size: .875rem; }\n"
    "#say { margin: 4px 0 12px; font-size: 1.05rem; }\n"
    "#lost { background: var(--bad); color: var(--bg); padding: 10px 12px; border-radius: 10px; margin: 0 0 12px; font-weight: 600; }\n"
    ".card { background: var(--card); border: 1px solid var(--line); border-radius: 12px; padding: 12px; min-width: 0; }\n"
    ".lights { display: grid; grid-template-columns: 1fr 1fr; gap: 10px; }\n"
    ".light { text-align: center; }\n"
    ".lamp { width: 72px; height: 72px; border-radius: 50%; margin: 2px auto 8px; background: var(--off); border: 5px solid var(--card);\n"
    "  outline: 2px solid var(--off); }\n"
    ".light b { display: block; font-size: 1.25rem; }\n"
    ".ok .lamp { background: var(--ok); outline-color: var(--ok); } .ok b { color: var(--ok); }\n"
    ".bad .lamp { background: var(--card); border: 14px solid var(--bad); outline-color: var(--bad); } .bad b { color: var(--bad); }\n"
    "dl { display: grid; grid-template-columns: repeat(auto-fit, minmax(148px, 1fr)); gap: 10px; margin: 10px 0; }\n"
    "dt { color: var(--dim); font-size: .875rem; }\n"
    "dd { margin: 0; font-size: 1.15rem; font-weight: 600; overflow-wrap: anywhere; }\n"
    "dd small { display: block; font-size: .8125rem; font-weight: 400; color: var(--dim); }\n"
    ".two { display: grid; gap: 10px; }\n"
    ".two section:last-child { order: -1; }\n"
    "ul { list-style: none; margin: 0; padding: 0; }\n"
    "#sats li { display: grid; grid-template-columns: 6.6em 1fr 2.2em 4.6em; gap: 8px; align-items: center; margin: 5px 0; font-size: .9375rem;\n"
    "  font-variant-numeric: tabular-nums; }\n"
    ".bar { height: 14px; background: var(--track); border-radius: 4px; overflow: hidden; }\n"
    ".bar i { display: block; height: 100%; border-radius: 4px; border: 2px solid var(--c); }\n"
    ".used .bar i { background: var(--c); }\n"
    "#sats li span:nth-child(3) { text-align: right; }\n"
    "#alerts li { padding: 6px 0; border-top: 1px solid var(--line); overflow-wrap: anywhere; }\n"
    "#alerts li:first-child { border-top: 0; }\n"
    "#alerts .raised { color: var(--bad); font-weight: 600; }\n"
    "footer { margin: 12px 2px; }\n"
    "[hidden] { display: none !important; }\n"
    "@media (min-width: 720px) { main { padding: 22px; } .two { grid-template-columns: 3fr 2fr; align-items: start; }\n"
    "  .two section:last-child { order: 0; }\n"
    "  .lamp { width: 92px; height: 92px; } }\n"
    "</style>\n"
    "</head>\n"
    "<body>\n"
    "<main>\n"
    "<header>\n"
    "<h1>LBE-Mini GPSDO Control</h1>\n"
    "<p id=\"say\" role=\"status\">Reading the state...</p>\n"
    "</header>\n"
    "<p id=\"lost\" role=\"alert\" hidden></p>\n"
    "<div class=\"lights\">\n"
    "<section class=\"card light\" id=\"gps\" aria-label=\"GPS signal\"><div class=\"lamp\" aria-hidden=\"true\"></div>GPS signal<b>Unknown</b><span class=\"dim\"></span></section>\n"
    "<section class=\"card light\" id=\"pll\" aria-label=\"PLL lock\"><div class=\"lamp\" aria-hidden=\"true\"></div>PLL<b>Unknown</b><span class=\"dim\"></span></section>\n"
    "</div>\n"
    "<dl id=\"tiles\"></dl>\n"
    "<div class=\"two\">\n"
    "<section class=\"card\"><h2>Satellites</h2><p class=\"dim\" id=\"satnote\"></p><ul id=\"sats\"></ul></section>\n"
    "<section class=\"card\"><h2>Last alerts</h2><p class=\"dim\" id=\"alertnote\"></p><ul id=\"alerts\"></ul></section>\n"
    "</div>\n"
    "<footer class=\"dim\" id=\"foot\"></footer>\n"
    "<noscript><p>This page needs JavaScript. The same data: <a href=\"/status\">/status</a> (JSON), <a href=\"/metrics\">/metrics</a>.</p></noscript>\n"
    "</main>\n"
    "<script>\n"
    "'use strict';\n"
    "(function () {\n"
    "var $ = function (id) { return document.getElementById(id); }, seen = null, timer = 0, busy = false;\n"
    "var nets = { G: 'GPS', R: 'GLONASS', E: 'Galileo', B: 'BeiDou', S: 'SBAS', J: 'QZSS', I: 'IMES' };\n"
    "function put(e, t) { t = String(t); if (e.textContent !== t) e.textContent = t; }\n"
    "function el(tag, cls, text) { var e = document.createElement(tag); if (cls) e.className = cls; if (text !== undefined) e.textContent = text; return e; }\n"
    "function known(v) { return v !== null && v !== undefined; }\n"
    "function trim(v, n) { var t = v.toFixed(n); return t.indexOf('.') < 0 ? t : t.replace(/\\.?0+$/, ''); }\n"
    "function hz(f) { return f >= 1e6 ? trim(f / 1e6, 9) + ' MHz' : f >= 1e3 ? trim(f / 1e3, 6) + ' kHz' : trim(f, 9) + ' Hz'; }\n"
    "function span(s) { return s < 120 ? Math.floor(s) + ' s' : s < 7200 ? Math.floor(s / 60) + ' min' : s < 172800 ? trim(s / 3600, 1) + ' h' : trim(s / 86400, 1) + ' days'; }\n"
    "function light(id, state, good, bad, note) {\n"
    "  var e = $(id);\n"
    "  e.className = 'card light' + (state === true ? ' ok' : state === false ? ' bad' : '');\n"
    "  put(e.querySelector('b'), state === true ? good : state === false ? bad : 'Unknown');\n"
    "  put(e.querySelector('span'), note || '');\n"
    "}\n"
    "function tile(box, name, value, note) {\n"
    "  var c = el('div', 'card'), d = el('dd', '', value);\n"
    "  c.appendChild(el('dt', '', name));\n"
    "  if (note) d.appendChild(el('small', '', note));\n"
    "  c.appendChild(d);\n"
    "  box.appendChild(c);\n"
    "}\n"
    "function satellites(s) {\n"
    "  var box = $('sats'), list = (s.satellites || []).slice();\n"
    "  list.sort(function (a, b) { return (b.used - a.used) || (b.cno - a.cno); });\n"
    "  box.textContent = '';\n"
    "  put($('satnote'), !s.satellites ? 'No satellite data.' : s.gps.satellites_used + ' used, ' + s.gps.satellites_seen + ' with a signal. Signal in dBHz; a filled bar is used in the fix.');\n"
    "  list.forEach(function (q) {\n"
    "    var li = el('li', q.used ? 'used' : ''), bar = el('span', 'bar'), i = el('i');\n"
    "    li.appendChild(el('span', '', (nets[q.system] || 'Other') + ' ' + q.id));\n"
    "    li.style.setProperty('--c', 'var(--' + (/^[GREBSJ]$/.test(q.system) ? q.system : 'off') + ')');\n"
    "    i.style.width = Math.max(3, Math.min(100, q.cno / 55 * 100)) + '%';\n"
    "    bar.setAttribute('aria-hidden', 'true');\n"
    "    bar.appendChild(i);\n"
    "    li.appendChild(bar);\n"
    "    li.appendChild(el('span', '', q.cno));\n"
    "    li.appendChild(el('span', 'dim', q.used ? 'used' : 'not used'));\n"
    "    box.appendChild(li);\n"
    "  });\n"
    "}\n"
    "function show(s) {\n"
    "  var on = s.device.connected, g = s.gps, box = $('tiles'), r = s.ready, a = s.last_alerts || [], o = s.output, say;\n"
    "  light('gps', on ? g.signal : null, 'OK', 'Lost', known(g.fix) ? 'fix ' + g.fix : '');\n"
    "  light('pll', on ? s.pll.locked : null, 'Locked', 'Unlocked', '');\n"
    "  if (!on) say = 'The device is not connected.';\n"
    "  else if (!known(g.signal)) say = 'Waiting for the device.';\n"
    "  else if (!g.signal) say = known(s.holdover_s) ? 'No GPS signal: the device runs on without it (holdover).' : 'No GPS signal yet.';\n"
    "  else if (!s.pll.locked) say = 'GPS signal is there, the output PLL is not locked yet.';\n"
    "  else say = 'GPS signal and PLL lock are good.';\n"
    "  put($('say'), say);\n"
    "  put($('lost'), '');\n"
    "  $('lost').hidden = true;\n"
    "  box.textContent = '';\n"
    "  if (r) {\n"
    "    var yes = r.state === 'yes' || r.state === 'ready', set = r.state === 'settling';\n"
    "    tile(box, 'Ready to use', yes ? 'Yes' : set ? 'Settling' : 'No', known(r.locked_s) && (yes || set) ? 'locked for ' + span(r.locked_s) +\n"
    "      (known(r.limit_s) ? ', ready after ' + span(r.limit_s) : '') : '');\n"
    "  }\n"
    "  tile(box, 'Output', o ? hz(o.frequency_hz) : 'Unknown', o ? (o.enabled ? 'on' : 'OFF') + ', ' + o.drive_ma + ' mA' : '');\n"
    "  tile(box, 'Holdover', known(s.holdover_s) ? span(s.holdover_s) : 'No', known(s.holdover_s) ? 'without GPS signal' : '');\n"
    "  if (s.time && known(s.time.accuracy_ns)) tile(box, 'Time accuracy', s.time.accuracy_ns < 10000 ? s.time.accuracy_ns + ' ns' : trim(s.time.accuracy_ns / 1000, 1) + ' \\u00b5s', \"the receiver's estimate\");\n"
    "  tile(box, 'Satellites used', known(g.satellites_used) ? g.satellites_used : 'Unknown', known(g.best_cno_dbhz) ? 'best signal ' + g.best_cno_dbhz + ' dBHz' : '');\n"
    "  tile(box, 'Signal losses', known(s.signal_losses) ? s.signal_losses : 'Unknown', s.last_24h ? 'signal ' + s.last_24h.gps_signal_pct + ' % of 24 h' : 'counted by the device');\n"
    "  satellites(s);\n"
    "  put($('alertnote'), a.length ? '' : 'None since the program started.');\n"
    "  $('alerts').textContent = '';\n"
    "  a.forEach(function (x) { $('alerts').appendChild(el('li', x.raised ? 'raised' : '', x.text)); });\n"
    "  put($('foot'), 'Version ' + s.version + '. Updated ' + s.time_utc.replace('T', ' ').replace('Z', ' UTC') + '. This page only shows the state; it changes nothing.');\n"
    "}\n"
    "function lost() {\n"
    "  light('gps', null); light('pll', null);\n"
    "  put($('say'), 'The state is not known.');\n"
    "  put($('lost'), 'Connection lost. ' + (seen ? 'The figures below are from ' + seen.toLocaleTimeString() + '. ' : '') + 'Trying again.');\n"
    "  $('lost').hidden = false;\n"
    "}\n"
    "function next(ms) { clearTimeout(timer); timer = setTimeout(ask, ms); }\n"
    "function ask() {\n"
    "  if (busy) return;\n"
    "  busy = true;\n"
    "  var c = new AbortController(), t = setTimeout(function () { c.abort(); }, 5000);\n"
    "  fetch('/status', { cache: 'no-store', credentials: 'omit', signal: c.signal }).then(function (r) {\n"
    "    if (!r.ok) throw new Error();\n"
    "    return r.json();\n"
    "  }).then(function (s) { show(s); seen = new Date(); }).catch(lost).then(function () { clearTimeout(t); busy = false; next(2000); });\n"
    "}\n"
    "document.addEventListener('visibilitychange', function () {\n"
    "  if (document.hidden) return;\n"
    "  if (seen && Date.now() - seen > 10000) { light('gps', null); light('pll', null); put($('say'), 'Reading the state...'); }\n"
    "  ask();\n"
    "});\n"
    "ask();\n"
    "})();\n"
    "</script>\n"
    "</body>\n"
    "</html>\n";

static const char *web_page_text(void) { return web_page; }
static const char *web_policy(void) { return WEB_POLICY; }
