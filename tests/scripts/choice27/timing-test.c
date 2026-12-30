/* timing-test.c - unit tests of core/lbe-mini-gpsdo-control-timing.c without a device: ready state, leap second, clock
   comparison, chronyc's output, hiding the position. Built by area-b.sh; includes the core for its static functions. */
#include "../../../core/lbe-mini-gpsdo-control-core.c"
#include <locale.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

static void test_ready(void)
{
    ready_t r = { 0 };
    char t[200];
    ready_text(&r, t, sizeof t); CHECK(strstr(t, "Not known"));
    CHECK(ready_update(&r, 2, 1, 1000, 60) == READY_NO && r.looked);
    CHECK(ready_update(&r, 0, 1, 2000, 60) == READY_SETTLING && !r.from_start && !r.locked_s);
    ULONGLONG now = 2000;
    for (int i = 0; i < 59; i++) ready_update(&r, 0, 1, now += 1000, 60);
    CHECK(r.state == READY_SETTLING && r.locked_s == 59);
    ready_text(&r, t, sizeof t); CHECK(!strcmp(t, "Not ready yet: the PLL has been locked for 59 s; ready in 1 s."));
    CHECK(ready_update(&r, 0, 1, now += 1000, 60) == READY_YES);
    CHECK(ready_update(&r, 1, 1, now += 1000, 60) == READY_YES);              /* no signal, still locked: the rule is the lock */
    CHECK(ready_update(&r, 3, 1, now += 100, 60) == READY_NO && !r.locked_s); /* one report without lock starts again */
    CHECK(ready_update(&r, 0, 1, now += 100, 60) == READY_SETTLING && !r.locked_s && !r.from_start);
    ready_update(&r, 0, 1, now += 9000, 60); CHECK(r.locked_s == 9);
    ready_update(&r, 0, 1, now += 11000, 60); CHECK(!r.locked_s && r.from_start);                /* a gap: not watched */
    ready_text(&r, t, sizeof t); CHECK(strstr(t, "at least 0 s") && strstr(t, "at the latest"));
    ready_update(&r, 0, 1, now += 5000, 60); CHECK(r.locked_s == 5);
    CHECK(ready_update(&r, 0, 0, now, 60) == READY_NO && !r.looked);                             /* unplugged */
    /* longer than 49.7 days, where a 32-bit tick count starts again */
    ready_t s = { 0 };
    for (now = 1; now < 60ull * 86400000; now += 9000) ready_update(&s, 0, 1, now, 900);
    CHECK(s.state == READY_YES && s.locked_s > 59L * 86400);
}

static void test_leap(void)
{
    gpsstate_t g = { 0 };
    leap_t l;
    char t[120];
    BYTE p[24] = { 0 }, q[92] = { 0 };
    CHECK(!leap_state(&g, &l) && !l.indicator);
    /* 2016-12-31 12:00:00: 43201 s to the end of 23:59:60 */
    q[4] = 2016 & 255; q[5] = 2016 >> 8; q[6] = 12; q[7] = 31; q[8] = 12; q[11] = 7; q[20] = 3; q[21] = 1;
    put32(q + 12, 25);
    ubx_message(1, 7, q, 92, &g);
    CHECK(tacc_known(&g) && g.tacc_ns == 25);
    p[9] = 17; p[11] = 1; put32(p + 12, 43201); p[23] = 3;
    ubx_message(1, 0x26, p, 24, &g);
    CHECK(leap_state(&g, &l) && l.change == 1 && l.indicator == 1 && l.in_s == 43201 && g.leap_now == 17);
    leap_text(&l, t, sizeof t); CHECK(strstr(t, "added in 12.0 h"));
    p[11] = 0xFF; put32(p + 12, 43199); ubx_message(1, 0x26, p, 24, &g);
    CHECK(leap_state(&g, &l) && l.change == -1 && l.indicator == 2);
    put32(p + 12, 43200 + 86400); ubx_message(1, 0x26, p, 24, &g);            /* tomorrow: announced, but not on this day */
    CHECK(leap_state(&g, &l) && !l.indicator);
    put32(p + 12, 0); ubx_message(1, 0x26, p, 24, &g); CHECK(!leap_state(&g, &l));
    put32(p + 12, 43201); p[23] = 1; ubx_message(1, 0x26, p, 24, &g); CHECK(!leap_state(&g, &l));       /* not valid */
    p[23] = 3; p[11] = 0; ubx_message(1, 0x26, p, 24, &g); CHECK(!leap_state(&g, &l));                  /* none planned */
    p[11] = 1; ubx_message(1, 0x26, p, 23, &g); CHECK(!leap_state(&g, &l));                             /* too short: left out */
    ubx_message(1, 0x26, p, 24, &g); CHECK(leap_state(&g, &l) && l.indicator == 1);
    g.valid = 0; CHECK(leap_state(&g, &l) && !l.indicator);                   /* no valid time: no indicator */
    put32(q + 12, -1); ubx_message(1, 7, q, 92, &g); CHECK(!tacc_known(&g));
    put32(q + 12, 0); ubx_message(1, 7, q, 92, &g); CHECK(!tacc_known(&g));
    tacc_text(t, sizeof t, 9999); CHECK(!strcmp(t, "9999 ns"));
    tacc_text(t, sizeof t, 4200000); CHECK(!strcmp(t, "4200 us"));
    tacc_text(t, sizeof t, 0xFFFFFFFEu); CHECK(!strcmp(t, "4295 ms"));
}

/* Messages that come 50 ms and more late: the clock then looks 50 ms ahead, and right with delay 50. */
static void test_clock(void)
{
    for (int delay = 0; delay <= 50; delay += 50) {
        clock_check_t c;
        gpsstate_t g = { 0 };
        double off, spread;
        clock_check_start(&c, delay);
        long long mono = mono_100ns(), utc = plat_utc_100ns();
        CHECK(!clock_check_get(&c, &off, &spread));
        for (int i = 0; i < 12; i++) {
            long long late = 500000 + (i % 3) * 100000, m = mono - (11 - i) * 10000000LL;
            plat_tm_t t;
            plat_100ns_to_tm(utc - (11 - i) * 10000000LL - late, &t);
            g.have_pvt = 1; g.fix_ok = 1; g.fix = 3; g.valid = 7;
            g.year = t.year; g.mon = t.mon; g.day = t.day; g.hh = t.hour; g.mm = t.min; g.ss = t.sec;
            g.nano = (int)((utc - (11 - i) * 10000000LL - late) % 10000000 * 100);
            g.pvt_mono = m;
            clock_check_feed(&c, &g);
        }
        CHECK(clock_check_get(&c, &off, &spread) && fabs(off - (50 - delay)) < 20 && fabs(spread - 20) < 0.01);
    }
}

static void test_hide(void)
{
    gpsstate_t g = { 0 };
    nmea_opts_t o = { 127, TALK_AUTO, POS_EXACT };
    char out[NMEA_MAX], line[400];
    g.have_pvt = 1; g.pvt_tick = plat_tick_ms(); g.fix = 3; g.fix_ok = 1; g.valid = 7; g.year = 2026; g.mon = g.day = 1;
    g.lat = 51.4779; g.lon = -0.0014; g.alt = 46;
    for (int how = 0; how < 3; how++) {
        g_hide_pos = how == 1;
        t_hide_pos = how == 2;
        CHECK(hide_pos() == (how > 0));
        out[nmea_build(&g, &o, out)] = 0;
        CHECK(!strstr(out, "5128") == (how > 0) && !strstr(out, "GLL") == (how > 0) && strstr(out, "RMC") && strstr(out, "ZDA"));
        FILE *f = tmpfile();
        CHECK(f != NULL);
        if (!f) continue;
        log_row(f, 0, 0, &g, -1);
        rewind(f);
        CHECK(fgets(line, sizeof line, f) && !strstr(line, "51.477") == (how > 0));
        int commas = 0;
        for (char *p = line; *p; p++) commas += *p == ',';
        CHECK(commas == 15);
        fclose(f);
    }
    g_hide_pos = t_hide_pos = 0;
}

static void test_ntp_parts(void)
{
    BYTE b[8];
    ntp_stamp(b, 39000000001234567LL);
    CHECK(llabs(ntp_from(b) - 39000000001234567LL) <= 1);
    double v[] = { 5, 1, 9, 3 };
    CHECK(median(v, 4) == 4 && median(v, 3) == 3 && median(v, 1) == 1);
    char csv[] = "a,,c\r\n\nx", *p = csv, *f[4];
    CHECK(csv_line(&p, f, 4) == 3 && !*f[1] && !strcmp(f[2], "c") && csv_line(&p, f, 4) == 0 && csv_line(&p, f, 4) == 1 &&
          csv_line(&p, f, 4) == -1);
    const char *none[] = { "no-such-program-here", NULL };
    char t[10];
    CHECK(plat_run_capture(none, t, sizeof t, 1000) == -1);
}

/* The GTK app runs in the user's language, where atof() may want a comma; chronyc always writes a point. */
static void test_num(void)
{
    const char *names[] = { "C", "de_DE.UTF-8", "German" };
    int comma = 0;
    for (int i = 0; i < 3; i++) {
        if (!setlocale(LC_NUMERIC, names[i])) continue;
        comma |= atof("0.5") != 0.5;
        CHECK(fabs(num("0.053210000") - 0.05321) < 1e-12 && fabs(num("-12.345") + 12.345) < 1e-12);
        CHECK(num("4294967295") == 4294967295.0 && num("+3") == 3 && num("") == 0 && num("x") == 0 && num("-") == 0);
    }
    setlocale(LC_NUMERIC, "C");
    if (!comma) printf("note: no language with a decimal comma here\n");
}

/* When the reports stop without an error, the owner's last word must not stay "ready". */
static void test_stale(void)
{
    ready_t r;
    ULONGLONG now = plat_tick64_ms();
    memset(&svc.ready, 0, sizeof svc.ready);
    CHECK(!own_ready(&r));
    ready_update(&svc.ready, 0, 1, now, 0);
    CHECK(own_ready(&r) && r.state == READY_YES);
    svc.ready.last = now - READY_GAP_MS - 1000;
    CHECK(!own_ready(&r) && r.state == READY_NO && !r.looked);
    memset(&svc.ready, 0, sizeof svc.ready);
}

int main(void)
{
    g_sim = 1;
    test_ready();
    test_leap();
    test_clock();
    test_hide();
    test_ntp_parts();
    test_num();
    test_stale();
    printf(fails ? "timing-test: %d FAILED\n" : "timing-test: PASS\n", fails);
    return fails != 0;
}
