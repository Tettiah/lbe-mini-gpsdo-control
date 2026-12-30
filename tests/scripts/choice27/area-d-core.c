/*
 * area-d-core.c - checks of ../../../core/lbe-mini-gpsdo-control-survey.c from inside; built and run by area-d.sh
 *
 *   unit         survey arithmetic, antenna.csv with damaged lines, the largest /status (written to DIR/status64.json)
 *   serve PORT SEC   the status server with 64 satellites and five long alerts, for area-d.py
 *   hide         the command survey with the position hidden (60 s)
 * GPSDO_DATA_DIR and the simulator's variables come from the caller; no device is opened.
 */
#include "../../../core/lbe-mini-gpsdo-control-core.c"

static int bad;
#define OK(c) do { if (!(c)) { bad++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static void t_put(const char *path, const char *text) { FILE *f = fopen(path, "wb"); fputs(text, f); fclose(f); }
static char *t_get(const char *path)
{
    static char b[20000];
    FILE *f = fopen(path, "rb");
    size_t n = f ? fread(b, 1, sizeof b - 1, f) : 0;
    if (f) fclose(f);
    b[n] = 0;
    return b;
}

static const char *t_path(const char *name) { static char p[1200]; keep_path(p, sizeof p, name); return p; }

static gpsstate_t sky64(void)
{
    gpsstate_t g = { 0 };
    g.have_pvt = g.have_clk = g.fix_ok = 1;
    g.fix = 3;
    g.clk_bias_ns = g.clk_drift_nss = -2147483647L;
    g.facc_ps = 4294967295UL;
    g.lat = 51.4779; g.lon = -0.0015; g.alt = 46;
    g.nsat = 64;
    g.pvt_tick = g.clk_tick = g.sat_tick = plat_tick_ms();
    for (int i = 0; i < 64; i++) { g.sat_sys[i] = "GREBSJI?"[i % 8]; g.sat_id[i] = 192 + i; g.sat_cno[i] = 50 - i / 2; g.sat_used_flag[i] = i % 2; }
    g.sats_seen = 64; g.sats_used = 32; g.best_cno = 50;
    return g;
}
static void long_alerts(void)
{
    char t[200];
    memset(t, 1, sizeof t);                    /* every character needs six in JSON */
    t[199] = 0;
    for (int i = 0; i < 6; i++) { t[0] = (char)('0' + i); web_alert(i & 1, t); }
}
static status_t status64(gpsstate_t *g)
{
    status_t s = { .connected = 1, .reports = 9, .holdover_s = 2147483647L, .g = g, .have_plan = 1, .enabled = 1, .drive = 3,
                   .plan = { 97600, 1, 10, 6250, 5, 122, 122, 9, 0 }, .alerts = 4000000000u, .have_day = 1,
                   .day_gps_pct = 100, .day_pll_pct = 100, .day_losses = 4000000000u, .day_longest_s = 86400, .losses = 255 };
    memset(s.serial, 'A', sizeof s.serial - 1);
    return s;
}

static void fix(gpsstate_t *g, double lat, double lon, double alt)
{
    g->have_pvt = g->fix_ok = 1; g->fix = 3; g->pvt_mono++;
    g->lat = lat; g->lon = lon; g->alt = alt; g->height = alt + 45;
}
static void survey_test(void)
{
    survey_t s = { 0 };
    survey_result_t r;
    gpsstate_t g = { 0 };
    OK(!survey_add(&s, &g) && !survey_get(&s, &r));
    /* across 180 degrees, a square of +-1e-5 degrees: mean exactly on the line, spread 1e-5 degrees */
    for (int i = 0; i < 400000; i++) {
        double e = i & 1 ? 1e-5 : -1e-5, n = i & 2 ? 1e-5 : -1e-5;
        fix(&g, 60 + n, e > 0 ? -180 + e : 180 + e, 100 + (i & 4 ? 2 : -2));
        OK(survey_add(&s, &g) == 1);
        OK(survey_add(&s, &g) == 0);           /* the same fix twice counts once */
        if (bad) return;
    }
    g.pvt_mono++; g.fix = 2; OK(!survey_add(&s, &g));          /* 2D */
    g.pvt_mono++; g.fix = 3; g.fix_ok = 0; OK(!survey_add(&s, &g));
    OK(survey_get(&s, &r) && r.fixes == 400000);
    OK(fabs(r.lat - 60) < 1e-10 && fabs(fabs(r.lon) - 180) < 1e-10 && fabs(r.alt - 100) < 1e-9 && fabs(r.height - 145) < 1e-9);
    OK(fabs(r.north - 1.114) < 0.01 && fabs(r.east - 0.558) < 0.01 && fabs(r.vertical - 2) < 1e-9 && fabs(r.horizontal - hypot(r.east, r.north)) < 1e-12);
    survey_t few = { 0 };
    for (int i = 0; i < SURVEY_FIXES - 1; i++) { fix(&g, 1, 1, 1); survey_add(&few, &g); }
    OK(!survey_get(&few, &r));
    char why[1400];
    survey_get(&s, &r);
    g_hide_pos = 1; OK(survey_save(&r, 5, why, sizeof why) == -1);
    OK(survey_file("survey", NULL, "x\n", 2) == 0); g_hide_pos = 0;      /* a service's result, hidden only here */
    char *none = keep_read(t_path("survey.csv"), &(size_t){ 0 }, why, sizeof why);
    OK(!none && !why[0]);
    OK(!survey_save(&r, 5, why, sizeof why));
}

static void antenna_test(const char *dir)
{
    char path[1200], why[1400], name[200];
    ant_t *t, gone;
    int n;
    snprintf(path, sizeof path, "%s/antenna.csv", dir);
    OK(ant_load(&t, &n, why, sizeof why) == 0);
    OK(ant_delete(1, NULL, NULL, why, sizeof why) == -1 && strstr(why, "no antenna test"));
    OK(!ant_save("a \"b\", c", 60, 40.25, 9, 12, why, sizeof why) && !ant_save("Dach \xC3\xBC", 60, 43.0, 10, 13, why, sizeof why));
    OK(ant_save("", 1, 1, 1, 1, why, sizeof why) && ant_save("  ", 1, 1, 1, 1, why, sizeof why) && ant_save("a\nb", 1, 1, 1, 1, why, sizeof why));
    /* not UTF-8: a lone byte of another code page, one cut off, an overlong slash, half a surrogate, a C1 control */
    static const char *const odd[] = { "S\xFC" "d", "\xC3", "\xE2\x82", "\xC0\xAF", "\xE0\x80\xAF", "\xED\xA0\x80", "\xC2\x9B" "2J", "\xF5\x80\x80\x80" };
    for (int i = 0; i < 8; i++) OK(ant_name_problem(odd[i]) != NULL);
    OK(!ant_name_problem("\xC3\xBC \xE2\x82\xAC \xF0\x9F\x93\xA1"));
    memset(name, 'x', sizeof name); name[41] = 0; OK(ant_name_problem(name) != NULL); name[40] = 0; OK(!ant_name_problem(name));
    for (int i = 0; i < 40; i++) memcpy(name + 3 * i, "\xE2\x82\xAC", 3);
    name[120] = 0; OK(!ant_name_problem(name) && !ant_save(name, 60, 1, 1, 1, why, sizeof why));
    OK(ant_load(&t, &n, why, sizeof why) == 3 && !n && !strcmp(t[0].name, "a \"b\", c") && fabs(t[0].four - 40.2) < 0.11 && !strcmp(t[2].name, name));
    OK(ant_better(&t[1], &t[0]) && !ant_better(&t[0], &t[1]));
    OK(ant_delete(2, "2000-01-01T00:00:00Z", NULL, why, sizeof why) == -1 && strstr(why, "changed"));
    OK(!ant_delete(2, t[1].utc, &gone, why, sizeof why) && !strcmp(gone.name, "Dach \xC3\xBC"));
    free(t);
    OK(ant_load(&t, &n, why, sizeof why) == 2); free(t);
    /* damaged lines, no line end at the end, a spreadsheet's file: no crash, left out, and kept by a delete */
    t_put(path, "\xEF\xBB\xBF" "utc,name,seconds,strongest_four_dbhz,satellites_used,satellites_received\r\n"
              "2026-12-23T10:00:00Z,Roof,60,41.0,9.0,12.0\r\n,,,\r\nrubbish\r\n2026-12-23T10:00:00Z,\"open,60,1,1,1\r\n"
              "2026-12-23T10:00:00Z,x,60,nan,1,1\r\n2026-13-23T10:00:00Z,x,60,1,1,1\r\n\r\n2026-12-23T11:00:00Z,\"Attic\",60,42.0,9.0,12.0\r\n"
              "2026-12-23T12:00:00Z,\x1b[2J,60,42.0,9.0,12.0\r\n2026-12-23T12:00:00Z,cut,60,4");
    OK(ant_load(&t, &n, why, sizeof why) == 2 && n == 7 && !strcmp(t[1].name, "Attic")); free(t);
    OK(!ant_save("after", 60, 1, 1, 1, why, sizeof why) && ant_load(&t, &n, why, sizeof why) == 3 && !strcmp(t[2].name, "after")); free(t);
    OK(!ant_delete(1, NULL, NULL, why, sizeof why) && strstr(t_get(path), "rubbish") && !strstr(t_get(path), "Roof"));
    /* another file under that name is not touched */
    t_put(path, "my,own,table\n1,2,3\n");
    OK(ant_load(&t, &n, why, sizeof why) == -1 && ant_save("x", 60, 1, 1, 1, why, sizeof why) == -1 && ant_delete(1, NULL, NULL, why, sizeof why) == -1);
    OK(!strcmp(t_get(path), "my,own,table\n1,2,3\n"));
    t_put(path, ""); OK(!ant_save("x", 60, 1, 1, 1, why, sizeof why) && ant_load(&t, &n, why, sizeof why) == 1); free(t);
}

int main(int argc, char **argv)
{
    g_sim = 1;
    const char *dir = getenv("GPSDO_DATA_DIR");
    if (argc < 2 || !dir) return 2;
    if (!strcmp(argv[1], "hide")) {
        char *v[] = { argv[0], (char *)"--sim", (char *)"survey", (char *)"-t", (char *)"60" };
        g_hide_pos = 1;
        return cli_main(5, v);
    }
    gpsstate_t g = sky64();
    status_t s = status64(&g);
    long_alerts();
    if (!strcmp(argv[1], "serve")) {
        http_server_t h;
        if (http_open(&h, atoi(argv[2]), 0)) return 1;
        for (ULONGLONG end = run_end(atoi(argv[3])); plat_tick64_ms() < end; plat_sleep_ms(20)) {
            g.pvt_tick = g.clk_tick = g.sat_tick = plat_tick_ms();
            http_poll(&h, status_answer, &s);
        }
        http_close(&h);
        return 0;
    }
    char path[1200];
    plat_make_dirs(dir);
    survey_test();
    antenna_test(dir);
    static char o[16384];
    int n = status_json(&s, o, sizeof o);
    OK(n < 14000 && o[n - 2] == '}');
    printf("largest /status: %d bytes, /metrics %d, page %d\n", n, status_metrics(&s, o, sizeof o), (int)strlen(web_page));
    status_json(&s, o, sizeof o);
    snprintf(path, sizeof path, "%s/status64.json", dir);
    t_put(path, o);
    printf(bad ? "FAIL\n" : "PASS core\n");
    return bad != 0;
}
