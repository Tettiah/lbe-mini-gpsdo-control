/* output-tool.c - helper of output.sh: the functions of core/lbe-mini-gpsdo-control-output.c by themselves; no device, no files.
   output-tool whole COUNT SEED   plan_find() against plan_search() for whole hertz, and its speed
   output-tool find MAX           a frequency per input line: "rc num den ms n anum aden" and the plans, for output-math.py
   output-tool unit               lockoff_update(), the frequency buttons, freq_to_text(), freq_diff() */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "../../../core/lbe-mini-gpsdo-control-core.h"

static int bad;
static void check(int ok, const char *what) { printf("%s  %s\n", ok ? "ok   " : "FAIL ", what); bad |= !ok; }
static double ms_since(int64_t t) { return (double)(plat_mono_100ns() - t) / 1e4; }

static int whole(int count, unsigned seed)
{
    static const unsigned fixed[] = { 365, 366, 400, 997, 1000, 32768, 100000, 720720, 1000000, 5000000, 10000000, 10000019, 28800000, 22579200, 24576000,
        27000000, 66666667, 100000000, 245760000, 735134400, 799999999, 809999999, 810000000, 812499999, 812500000 };
    int nf = (int)(sizeof fixed / sizeof fixed[0]), off = 0;
    double worst = 0, sum = 0;
    unsigned wf = 0;
    for (int i = 0; i < nf + count; i++) {
        seed = seed * 1103515245u + 12345u;
        unsigned r = seed ^ seed >> 13, f = i < nf ? fixed[i] : 365 + r % (i % 3 == 0 ? 812499636u : i % 3 == 1 ? 30000000u : 200000u);
        plan_t a, b[20];
        uint32_t act = 0;
        freq_t want = { f, 1 }, got = { 0, 1 };
        memset(&a, 0, sizeof a);
        memset(b, 0, sizeof b);
        int ra = !plan_search(f, &a, &act), one = plan_find(want, b, 1, &got);
        if (ra != one || (ra && (got.den != 1 || got.num != act || memcmp(&a, &b[0], sizeof a)))) { off++; printf("differs: %u\n", f); }
        plan_t first = b[0];
        int64_t t = plat_mono_100ns();
        int n = plan_find(want, b, 20, &got);
        double ms = ms_since(t);
        if (one && (n < 1 || memcmp(&first, &b[0], sizeof first))) { off++; printf("the list begins with another plan: %u\n", f); }
        sum += ms;
        if (ms > worst) { worst = ms; wf = f; }
    }
    printf("%d frequencies, %d differences; list of 20: mean %.1f ms, slowest %.0f ms (%u Hz)\n", nf + count, off, sum / (nf + count), worst, wf);
#ifdef __aarch64__
    return off != 0 || worst > 1500;      /* a Raspberry Pi 5 took 511 ms */
#else
    return off != 0 || worst > 500;
#endif
}

static int find(int max)
{
    char line[256];
    static plan_t p[2000];
    while (fgets(line, sizeof line, stdin)) {
        line[strcspn(line, "\r\n")] = 0;
        freq_t f = { 0, 0 }, act = { 0, 1 };
        char why[400] = "";
        int rc = freq_check(line, &f, why, sizeof why), n = 0;
        for (char *c = why; *c; c++) if (*c == '\n') *c = ' ';
        int64_t t = plat_mono_100ns();
        if (!rc) n = plan_find(f, p, max, &act);
        char w[64] = "-", a[64] = "-";
        if (f.den) freq_to_text(f, w, sizeof w);
        freq_to_text(act, a, sizeof a);
        printf("=%s\t%d\t%llu\t%llu\t%.1f\t%d\t%llu\t%llu\t%s\t%s\t%s\n", line, rc, (unsigned long long)f.num, (unsigned long long)f.den, ms_since(t), n,
               (unsigned long long)act.num, (unsigned long long)act.den, w, a, why);
        for (int i = 0; i < n; i++)
            printf("\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%d\n", p[i].gps_hz, p[i].n31, p[i].n2_hs, p[i].n2_ls, p[i].n1_hs, p[i].nc1_ls, p[i].nc2_ls, p[i].bw, p[i].pass);
    }
    return 0;
}

/* Runs the rule from t0 for some seconds with these flags, a report every 100 ms; returns when it fired, or 0. */
static DWORD drive_rule(lockoff_t *s, DWORD *now, int seconds, int flags, int minutes)
{
    DWORD at = 0;
    for (int i = 0; i < seconds * 10; i++) { *now += 100; if (lockoff_update(s, flags, *now, minutes)) { if (at) return 1; at = *now; } }
    return at;
}

#define FORMAT "Lab 10 MHz|10M;a\\|b\\;c\\\\d|1000.5;"

static int unit(void)
{
    lockoff_t s = { 0 };
    DWORD now = 4294960000u, t, at;                    /* the tick count wraps round during the test */
    check(!drive_rule(&s, &now, 600, 3, 1), "never locked: the output stays on");
    check(!drive_rule(&s, &now, 10, 0, 1), "locked: nothing");
    t = now; at = drive_rule(&s, &now, 200, 2, 1);
    check(at - t >= 60000 && at - t <= 60200, "lock lost for a minute: once, after a minute");
    check(!drive_rule(&s, &now, 600, 2, 1), "and not a second time in the same loss");
    drive_rule(&s, &now, 1, 0, 1); t = now; at = drive_rule(&s, &now, 100, 3, 1);
    check(at - t >= 60000 && at - t <= 60200, "the next loss counts again");
    drive_rule(&s, &now, 1, 0, 1);
    check(!drive_rule(&s, &now, 55, 2, 1) && !drive_rule(&s, &now, 1, 0, 1) && !drive_rule(&s, &now, 55, 2, 1), "a short return of the lock starts it afresh");
    drive_rule(&s, &now, 1, 0, 1); drive_rule(&s, &now, 30, 2, 1); now += 8 * 3600000u;
    t = now; at = drive_rule(&s, &now, 100, 2, 1);
    check(at - t >= 60000, "a gap in the reports (sleep) does not count as lost lock");
    drive_rule(&s, &now, 1, 0, 0); check(!drive_rule(&s, &now, 5000, 2, 0), "0 minutes: switched off");
    int m = -1;
    check(!lockoff_arg("30", &m) && m == 30 && !lockoff_arg("off", &m) && m == 0 && !lockoff_arg("on", &m) && m == 30 && !lockoff_arg("1", &m) && m == 1 &&
          !lockoff_arg("1440", &m) && m == 1440 && !lockoff_arg("no", &m) && m == 0 && lockoff_arg("1441", &m) && lockoff_arg("-1", &m) && lockoff_arg("x", &m) &&
          lockoff_arg("", &m) && lockoff_arg("30x", &m), "minutes, on and off");

    fav_t f[FAV_MAX + 1], g[FAV_MAX];
    char t1[2000], t2[2000], why[400];
    memset(f, 0, sizeof f);
    strcpy(f[0].name, "Lab 10 MHz"); strcpy(f[0].freq, "10M");
    strcpy(f[1].name, "a|b;c\\d"); strcpy(f[1].freq, "1000.5");
    strcpy(f[2].name, "\xC3\xBC\xC3\xB6\xC3\xA4 Takt"); strcpy(f[2].freq, "100us");
    check(!favs_text(f, 3, t1, sizeof t1) && favs_parse(t1, g) == 3 && !memcmp(f, g, sizeof f[0] * 3) && !favs_text(g, 3, t2, sizeof t2) && !strcmp(t1, t2),
          "buttons: text and back, with escaped characters");
    check(!strncmp(t1, FORMAT, strlen(FORMAT)), "buttons: the format");
    check(favs_parse("", g) == 0 && favs_parse(NULL, g) == 0 && favs_parse("|||;;;\\", g) == 0 && favs_parse("x", g) == 0, "buttons: empty and damaged texts");
    check(favs_parse("a|10M;b|junk;|5M;c|2000000000;d|5M", g) == 2 && !strcmp(g[1].name, "d"), "buttons: only the damaged ones are left out");
    check(favs_parse("1|1M;2|1M;3|1M;4|1M;5|1M;6|1M;7|1M", g) == 6, "buttons: six at most");
    check(favs_parse("abcdefghijklmnopqrstuvwx|1M;abcdefghijklmnopqrstuvwxy|1M", g) == 1, "buttons: 24 characters");
    check(favs_parse("a\xC3|1M;\xBC|1M;\xFF" "b|1M;\xED\xA0\x80|1M;\xF0\x9F\x95|1M;\xE2\x82\xAC|1M", g) == 1 && !strcmp(g[0].name, "\xE2\x82\xAC"), "buttons: only UTF-8");
    memset(t2, 'z', 1500); strcpy(t2 + 1500, "|1M;q|1M"); check(favs_parse(t2, g) == 1, "buttons: a very long name");
    strcpy(t2, "q|"); memset(t2 + 2, '1', 1500); strcpy(t2 + 1502, ";r|1M"); check(favs_parse(t2, g) == 1, "buttons: a very long frequency");
    memset(&f[3], 0, sizeof f[3]); for (int i = 0; i < 24; i++) strcat(f[3].name, "\xF0\x9F\x95\x90");
    strcpy(f[3].freq, "1M"); check(!favs_text(&f[3], 1, t1, sizeof t1) && favs_parse(t1, g) == 1 && !strcmp(g[0].name, f[3].name), "buttons: 24 characters of 4 bytes");
    check(favs_text(f, 3, t1, 30) == -1 && !*t1, "buttons: too small a buffer is reported");
    strcpy(f[0].freq, "junk"); check(!fav_ok(&f[0], why, sizeof why) && strstr(why, "Bad frequency"), "buttons: why one is refused");
    unsigned seed = 7;
    for (int i = 0; i < 20000; i++) {                  /* anything must do for a parser of a setting */
        int n = (int)(seed % 200);
        for (int k = 0; k < n; k++) { seed = seed * 1103515245u + 12345u; t2[k] = "|;\\a1M. \xC3\n"[(seed >> 16) % 10]; }
        t2[n] = 0;
        int c = favs_parse(t2, g);
        if (c < 0 || c > FAV_MAX || favs_text(g, c, t1, sizeof t1)) { check(0, "buttons: random text"); break; }
    }
    static const struct { uint64_t n, d; const char *t; } x[] = { { 10000000, 1, "10000000" }, { 2001, 2, "1000.5" }, { 1000, 3, "about 333.333333333" },
        { 2000, 3, "about 666.666666667" }, { 1, 1000000000, "0.000000001" }, { 9999999999ull, 10000000000ull, "about 1" }, { 0, 1, "0" },
        { 1000000000000000001ull, 1000000000000000000ull, "about 1" } };
    for (size_t i = 0; i < sizeof x / sizeof x[0]; i++) {
        freq_t v = { x[i].n, x[i].d };
        freq_to_text(v, t1, sizeof t1);
        if (strcmp(t1, x[i].t)) { printf("%s, not %s\n", t1, x[i].t); check(0, "freq_to_text"); }
    }
    freq_t a = { 1000000000000000000ull, 999999999999999999ull }, b = { 1, 1 };
    check(fabs(freq_diff(a, b) / 1e-18 - 1) < 1e-9 && fabs(freq_diff(b, a) / -1e-18 - 1) < 1e-9 && freq_diff(a, a) == 0, "freq_diff: a difference of 1e-18");
    return bad;
}

int main(int argc, char **argv)
{
    if (argc == 4 && !strcmp(argv[1], "whole")) return whole(atoi(argv[2]), (unsigned)atoi(argv[3]));
    if (argc == 3 && !strcmp(argv[1], "find")) return find(atoi(argv[2]));
    if (argc == 2 && !strcmp(argv[1], "unit")) return unit();
    fprintf(stderr, "usage: see the top of output-tool.c\n");
    return 2;
}
