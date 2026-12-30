/* clock-test.c - unit tests of hist_dated() (core/lbe-mini-gpsdo-control-histfile.c): a computer clock that is wrong at the
   start, for good, or jumps. A made-up run of seconds, no device, no waiting. Built by clock.sh; -DOLD_RULE puts the rule from
   before 2026-12-25 in its place, which has to fail. */
#include "../../../core/lbe-mini-gpsdo-control-core.c"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

#define T0 1798761600LL                    /* 2027-01-01 00:00:00 UTC */
static hdate_t c;
static gpsstate_t g;
static uint64_t boot;                      /* tick at second 0 */

/* The state of the receiver at that true time, with a GPS time or without */
static void gps_at(long long utc, uint64_t tick, int on)
{
    plat_tm_t t;
    plat_100ns_to_tm((utc + 11644473600LL) * 10000000, &t);
    if (!on) return;                       /* the old one stays, as in the programs */
    g.have_pvt = 1; g.valid = 7; g.pvt_tick = (uint32_t)tick - 150;
    plat_100ns_to_tm((utc + 11644473600LL) * 10000000 - 1500000, &t);      /* it came 150 ms ago */
    g.year = t.year; g.mon = t.mon; g.day = t.day; g.hh = t.hour; g.mm = t.min; g.ss = t.sec;
}

static int feed_one(const sample_t *s, long long clock, uint64_t tick, int synced)
{
#ifdef OLD_RULE
    plat_tm_t t = { (uint16_t)g.year, (uint16_t)g.mon, (uint16_t)g.day, (uint16_t)g.hh, (uint16_t)g.mm, (uint16_t)g.ss, 0 };
    int64_t gps;
    int ok = (unsigned)clock > hist_newest();
    if (g.have_pvt && (g.valid & 3) == 3 && (uint32_t)tick - g.pvt_tick < LOG_STALE_MS && plat_tm_to_100ns(&t, &gps))
        ok = llabs(gps / 10000000 - 11644473600LL - clock) < 60;
    (void)synced; (void)c;
    sample_t x = *s; x.utc = (unsigned)clock;
    if (ok) hist_feed(&x);
    return ok;
#else
    return hist_dated(&c, s, clock, tick, &g, synced);
#endif
}

/* Seconds from..to of a run (true time T0 + i): the clock is off by off, GPS time and "synchronised" as told. */
static void run(int from, int to, long long off, int gps, int synced)
{
    for (int i = from; i < to; i++) {
        sample_t s;
        memset(&s, 0, sizeof s);
        s.n = 1; s.best = s.avg = s.used = s.seen = -1;
        s.drift = (float)i; s.have_drift = 1;                              /* which second it really was */
        uint64_t tick = boot + (uint64_t)i * 1000 + (uint64_t)(i * 7 % 40);        /* never quite on time */
        gps_at(T0 + i, tick, gps);
        feed_one(&s, T0 + i + off, tick, synced);
    }
}

static void anew(void) { hist_reset(); memset(&c, 0, sizeof c); memset(&g, 0, sizeof g); }
static void restart(void) { memset(&c, 0, sizeof c); memset(&g, 0, sizeof g); }

/* Every sample has its true time (within slack) and they are in order; returns how many. */
static int right(int slack)
{
    int ok = 1;
    for (unsigned i = 0; i < g_ring[0].n; i++) {
        const sample_t *s = ring_at(0, i);
        if (llabs((long long)s->utc - T0 - (long long)s->drift) > slack) ok = 0;
        if (i && s->utc <= ring_at(0, i - 1)->utc) ok = 0;
    }
    for (int t = 1; t < TIERS; t++) for (unsigned i = 1; i < g_ring[t].n; i++) if (ring_at(t, i)->utc <= ring_at(t, i - 1)->utc) ok = 0;
    return ok ? (int)g_ring[0].n : -1;
}

int main(void)
{
    if (!hist_alloc()) return 2;
    for (int b = 0; b < 2; b++) {
        boot = b ? 0xFFFFFFFFull - 20000 : 5000;       /* the second time the 32-bit tick count starts again on the way */
        /* all as it should be: every second, at once */
        anew(); run(0, 100, 0, 1, 1); CHECK(right(0) == 100);
        anew(); run(0, 100, 0, 0, 1); CHECK(right(0) == 100);             /* no antenna, clock set by the network */
        /* a Pi after a power cut: empty history, clock 8500 s slow for 11 s, GPS time after 40 s */
        anew(); run(0, 11, -8500, 0, 0); run(11, 40, 0, 0, 0); run(40, 100, 0, 1, 0); CHECK(right(1) >= 98);
        anew(); run(0, 11, -8500, 0, 0); run(11, 100, 0, 0, 1); CHECK(right(1) >= 98);        /* the network was first */
        anew(); run(0, 5, -8500, 0, 0); run(5, 11, -8500, 1, 0); run(11, 100, 0, 1, 0); CHECK(right(1) >= 98);    /* GPS was first */
        /* the history ended before the old time the Pi starts with */
        anew(); run(0, 50, 0, 1, 0); restart(); run(20000, 20011, -8500, 0, 0); run(20011, 20100, 0, 1, 0); CHECK(right(1) >= 148);
        /* the history is newer than it */
        anew(); run(0, 50, 0, 1, 0); restart(); run(300, 311, -8500, 0, 0); run(311, 400, 0, 1, 0); CHECK(right(1) >= 148);
        /* a clock that is fast at the start */
        anew(); run(0, 11, 86400, 0, 0); run(11, 100, 0, 1, 0); CHECK(right(1) >= 98);
        /* nothing ever sets the clock: GPS time dates all of it, also while the signal is lost */
        anew(); run(0, 20, -8500, 0, 0); run(20, 200, -8500, 1, 0); run(200, 900, -8500, 0, 0); run(900, 1000, -8500, 1, 0);
        CHECK(right(1) >= 996);
        anew(); run(0, 300, 90, 1, 1); CHECK(right(1) >= 298);            /* "synchronised", but GPS says otherwise */
        /* no GPS and no network: after five minutes the clock has to do, in order; GPS time puts it right later */
        anew(); run(0, 299, -8500, 0, 0); CHECK(!g_ring[0].n);
        run(299, 400, -8500, 0, 0); CHECK(g_ring[0].n >= 399 && ring_at(0, 0)->utc == (unsigned)(T0 - 8500));
        unsigned n = g_ring[0].n;
        run(400, 500, -8500, 1, 0); CHECK(g_ring[0].n >= n + 98 && llabs((long long)hist_newest() - T0 - 499) <= 1);
        /* the same with a history that is newer than the clock: nothing goes in before it */
        anew(); run(0, 50, 0, 1, 0); restart(); run(100, 500, -8500, 0, 0); CHECK(right(1) == 50);
        /* small corrections: no second twice, at most the size of the step is left out */
        anew(); run(0, 50, 0, 1, 1); run(50, 100, -5, 1, 1); CHECK(right(5) >= 94);
        anew(); run(0, 100, 59, 1, 1); run(100, 200, 61, 1, 1); run(200, 300, 59, 1, 1); CHECK(right(61) >= 170);
        /* a receiver that gives a time from years ago counts as none */
        anew();
        for (int i = 0; i < 50; i++) {
            sample_t s; memset(&s, 0, sizeof s); s.n = 1; s.have_drift = 1; s.drift = (float)i;
            gps_at(T0 + i - 619315200LL, boot + (uint64_t)i * 1000, 1);
            feed_one(&s, T0 + i, boot + (uint64_t)i * 1000, 1);
        }
        CHECK(right(0) == 50);
    }
    printf("clock-test: %s (%d failed)\n", fails ? "FAIL" : "PASS", fails);
    return fails != 0;
}
