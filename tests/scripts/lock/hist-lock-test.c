/*
 * hist-lock-test.c - checks hist_lock_start(): since when the PLL is locked, from the history
 *
 * gcc -std=gnu11 -Wall -Wextra -Wno-unused -I../../../core -o hist-lock-test hist-lock-test.c && ./hist-lock-test
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
enum { SINCE_EXACT, SINCE_ABOUT, SINCE_AT_LEAST };
#include "../../../core/lbe-mini-gpsdo-control-history.c"

static const char *const name[] = { "exact", "about", "at least" };
static int bad;

static void feed(long long from, long long to, int unlocked)
{
    for (long long u = from; u < to; u++) {
        sample_t s = { 0 };
        s.utc = (unsigned)u; s.n = 1; s.pll_unlocked_s = (unsigned)unlocked;
        s.best = s.avg = s.used = s.seen = -1;
        hist_feed(&s);
    }
}

static void check(const char *what, long long now, long long want, int want_how, long long within)
{
    int how;
    long long got = hist_lock_start(now, &how);
    int ok = llabs(got - want) <= within && how == want_how;
    printf("%s  %s: %lld (wanted %lld, within %lld), %s\n", ok ? "ok  " : "FAIL", what, got, want, within, name[how]);
    bad += !ok;
}

int main(void)
{
    const long long T = 1798484400;                    /* on a whole 5 minutes and hour */
    for (int t = 0; t < TIERS; t++) g_ring[t].a = calloc(tier_def[t].cap, sizeof(sample_t));
    check("no history", T, 0, SINCE_AT_LEAST, 0);
    feed(T, T + 50, 1); feed(T + 50, T + 1000, 0);
    check("locked a quarter of an hour ago", T + 1000, T + 50, SINCE_EXACT, 0);
    check("nobody looked for the last 2 minutes", T + 1120, 0, SINCE_AT_LEAST, 0);
    feed(T + 1030, T + 1500, 0);
    check("a restart of 30 s in between", T + 1500, T + 50, SINCE_EXACT, 0);
    feed(T + 1500, T + 6 * 3600, 0);
    check("6 hours ago, from the 10-second samples", T + 6 * 3600, T + 50, SINCE_EXACT, 10);
    feed(T + 6 * 3600, T + 3 * 86400, 0);
    check("3 days ago, from the 5-minute samples", T + 3 * 86400, T + 50, SINCE_ABOUT, 300);
    long long a = T + 3 * 86400;
    feed(a + 200, a + 900, 0);
    check("a hole of 200 s", a + 900, a + 200, SINCE_AT_LEAST, 0);
    feed(a + 900, a + 8 * 3600, 0);
    check("the same hole 8 hours later", a + 8 * 3600, a + 200, SINCE_AT_LEAST, 10);
    feed(a + 8 * 3600, a + 8 * 3600 + 5, 1);
    check("not locked now", a + 8 * 3600 + 4, 0, SINCE_EXACT, 0);
    hist_reset();
    feed(T, T + 40 * 86400, 0);
    check("locked since before the history began", T + 40 * 86400, T, SINCE_AT_LEAST, 3600);
    printf(bad ? "%d FAILED\n" : "all ok\n", bad);
    return bad != 0;
}
