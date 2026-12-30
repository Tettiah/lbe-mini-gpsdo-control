/*
 * lbe-mini-gpsdo-control-histfile.c - one history sample from the receiver's state, and the history as a file
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../license.txt)
 *
 * #included, not compiled on its own, after lbe-mini-gpsdo-control-history.c: by lbe-mini-gpsdo-control-service.c
 * and by ../gui/gtk/gtk-history.c. (The Windows app has the same code for its file in its own source, older than this
 * one; from here it takes only hist_replace(), for a history that comes through the control channel.)
 *
 * history.bin is the Windows app's format: hist_head_t, then per tier step, count, 1 = a running average follows
 * that is in use, that average, and the samples, oldest first. Little-endian with the same structure sizes on
 * x64 and arm64 (the static asserts), so a file goes from Windows to the Pi and back. The control channel sends
 * exactly these bytes (app-feed). hist_pack() and hist_unpack() work in memory, so nothing is locked while a
 * file or a client is slow.
 *
 * One program writes a folder: the one that holds plat_dir_lock() there. A file that cannot be read whole is
 * kept as history-YYYYMMDD-HHMMSS.bad by the writer; one that is there but cannot be opened is never written over. Files are written beside the old one and put in its place.
 */

typedef struct { char magic[8]; unsigned sample_size, acc_size, tiers; } hist_head_t;
_Static_assert(sizeof(hist_head_t) == 20, "hist_head_t is the start of history.bin: its size must not change");

#define HIST_FILE_MAX (sizeof(hist_head_t) + TIERS * (12 + sizeof(acc_t)) + (3600 + 8640 + 8640 + 43830) * sizeof(sample_t))

/* The rings' memory. 1 = there. */
static int hist_alloc(void)
{
    int ok = 1;
    for (int t = 0; t < TIERS; t++) {
        if (!g_ring[t].a) g_ring[t].a = calloc(tier_def[t].cap, sizeof(sample_t));
        if (!g_ring[t].a) ok = 0;
    }
    return ok;
}

/* The place of a network in sample_t.sys_cno: the order of the apps' gnss[] table (../gui/charts-sky.c), others last. */
static int hist_net(char sys)
{
    static const char order[] = "GREBSJ";
    const char *p = sys ? strchr(order, sys) : NULL;
    return p ? (int)(p - order) : 6;
}

/* The sample for this second, as the Windows app's take_sample() makes it. now is plat_tick_ms(). */
static void hist_sample(sample_t *s, unsigned utc, DWORD now, const gpsstate_t *g, int flags, const startup_t *su, long ho_s)
{
    int sat = g->nsat && now - g->sat_tick < LOG_STALE_MS, count[7] = { 0 };
    double avg = sat ? avg_used_cno(g) : 0;
    memset(s, 0, sizeof *s);
    s->utc = utc;
    s->n = 1;
    s->best = sat ? (float)g->best_cno : -1;
    s->avg = avg > 0 ? (float)avg : -1;
    s->have_drift = g->have_clk && now - g->clk_tick < LOG_STALE_MS;
    s->drift = (float)g->clk_drift_nss;
    s->gps_lost_s = (flags & 1) != 0;
    s->pll_unlocked_s = (flags & 2) != 0;
    s->startup = (unsigned char)(((flags & 1) && !su->seen_signal) | ((flags & 2) && !su->seen_lock) << 1);
    /* bits 2 and 3, a real loss, as the averaged samples carry them */
    if (s->gps_lost_s && !(s->startup & 1)) s->startup |= 4;
    if (s->pll_unlocked_s && !(s->startup & 2)) s->startup |= 8;
    s->gps_losses = (s->startup & 4) != 0;
    s->pll_losses = (s->startup & 8) != 0;
    s->edge = EDGE_KNOWN | (s->gps_losses ? EDGE_GPS_FIRST | EDGE_GPS_LAST : 0) | (s->pll_losses ? EDGE_PLL_FIRST | EDGE_PLL_LAST : 0);
    s->holdover_s = ho_s >= 0;
    s->used = sat ? (float)g->sats_used : -1;
    s->seen = sat ? (float)g->sats_seen : -1;
    for (int i = 0; sat && i < g->nsat; i++)
        if (g->sat_cno[i] > 0) {
            int n = hist_net(g->sat_sys[i]);
            s->sys_cno[n] += (float)g->sat_cno[i];
            count[n]++;
        }
    for (int n = 0; n < 7; n++) if (count[n]) s->sys_cno[n] /= (float)count[n];
    s->have_pos = g->have_pvt && now - g->pvt_tick < LOG_STALE_MS && (g->fix == 3 || g->fix == 4);
    s->lat = g->lat; s->lon = g->lon; s->alt = (float)g->alt;
}

/* The time of the newest one-second sample, 0 = none. */
static unsigned hist_newest(void) { return g_ring[0].n ? ring_at(0, g_ring[0].n - 1)->utc : 0; }

/* ---- Which time a sample gets ----
   A Pi without a battery starts with the time of its last run, hours or days old, until something sets it; without a
   network that may be never. So GPS time decides: a clock that is a minute or more off is corrected by it. As long as
   nothing tells the time (no GPS time in this run, and the system does not call its clock synchronised), the samples
   are held, for HOLD_MAX seconds at most, and get their time afterwards, counted back with the tick counter. */

#define HOLD_MAX   300                     /* then the computer's clock has to do, if it is later than the history */
#define CLOCK_OFF  60                      /* seconds: smaller differences are left as they are */
#define GPS_OLDEST 1767225600000LL         /* 2026-01-01 in ms: an earlier GPS time is a receiver's fault (week rollover) */

typedef struct {
    int       gps, gave_up, nheld;         /* gps = base is known */
    long long base;                        /* UTC in ms since 1970 minus the tick counter, by GPS */
    long long shift;                       /* seconds to add to the computer's clock */
    uint64_t  tick[HOLD_MAX];
    sample_t  held[HOLD_MAX];
} hdate_t;

/* Adds one sample with its time. sure = by GPS or a synchronised clock: only a second that is there already is left
   out; else everything that is not later than the history. */
static int hist_put(sample_t *s, long long utc, int sure)
{
    long long newest = hist_newest();
    if (utc <= newest && (!sure || newest - utc < CLOCK_OFF)) return 0;
    s->utc = (unsigned)utc;
    hist_feed(s);
    return 1;
}

/* A sample taken now: clock = the computer's UTC in s, tick = plat_tick64_ms(), synced = plat_clock_synced(). The
   caller holds the lock of the rings. Returns how many samples were added: 0 = held or left out. */
static int hist_dated(hdate_t *c, const sample_t *raw, long long clock, uint64_t tick, const gpsstate_t *g, int synced)
{
    plat_tm_t t = { (uint16_t)g->year, (uint16_t)g->mon, (uint16_t)g->day, (uint16_t)g->hh, (uint16_t)g->mm, (uint16_t)g->ss, 0 };
    int64_t gps;
    uint32_t age = (uint32_t)tick - (uint32_t)g->pvt_tick;
    int fresh = 0, n = 0;
    if (g->have_pvt && (g->valid & 3) == 3 && age < LOG_STALE_MS && plat_tm_to_100ns(&t, &gps)) {
        long long ms = gps / 10000 - 11644473600000LL + age;
        if (ms >= GPS_OLDEST) { fresh = c->gps = 1; c->base = ms - (long long)tick; }
    }
    if (!fresh && synced) c->shift = 0;                /* the GPS time of this run is old: the clock may be the better one */
    else if (c->gps) {
        long long off = (c->base + (long long)tick) / 1000 - clock;
        if (llabs(off) < CLOCK_OFF) c->shift = 0;
        else if (llabs(off - c->shift) > 1) c->shift = off;        /* not at every rounding: no second twice, none left out */
    }
    int sure = c->gps || synced;
    if (!sure && !c->gave_up) {
        c->tick[c->nheld] = tick;
        c->held[c->nheld++] = *raw;
        if (c->nheld < HOLD_MAX) return 0;
        c->gave_up = 1;
    }
    long long now = clock + c->shift;
    for (int i = 0; i < c->nheld; i++) n += hist_put(&c->held[i], now - (long long)((tick - c->tick[i] + 500) / 1000), sure);
    int last_held = c->nheld && c->tick[c->nheld - 1] == tick;     /* this one was among them */
    c->nheld = 0;
    if (last_held) return n;
    sample_t s = *raw;
    return n + hist_put(&s, now, sure);
}

/* Only for tests, with the simulator: GPSDO_SIM_CLOCK=OFF:SEC, the clock is OFF seconds off for the first SEC seconds of
   the run (0 = always) and does not count as synchronised in that time. 1 = off now. */
static int hist_sim_clock(long long *clock)
{
    static uint64_t t0;
    const char *e = g_sim ? getenv("GPSDO_SIM_CLOCK") : NULL, *k = e ? strchr(e, ':') : NULL;
    if (!t0) t0 = plat_tick64_ms();
    if (!k || (atoi(k + 1) > 0 && plat_tick64_ms() - t0 >= (uint64_t)atoi(k + 1) * 1000)) return 0;
    *clock += strtoll(e, NULL, 10);
    return 1;
}

/* The history as the bytes of history.bin, *len of them; the caller frees it. NULL = no memory. */
static BYTE *hist_pack(size_t *len)
{
    hist_head_t h = { { 'L', 'B', 'E', 'H', 'I', 'S', 'T', '1' }, sizeof(sample_t), sizeof(acc_t), TIERS };
    size_t n = sizeof h;
    for (int t = 0; t < TIERS; t++) n += 12 + sizeof(acc_t) + g_ring[t].n * sizeof(sample_t);
    BYTE *b = malloc(n), *p = b;
    if (!b) return NULL;
    memcpy(p, &h, sizeof h);
    p += sizeof h;
    for (int t = 0; t < TIERS; t++) {
        unsigned hd[3] = { tier_def[t].step, g_ring[t].n, g_acc[t].n != 0 };
        memcpy(p, hd, 12);
        memcpy(p + 12, &g_acc[t], sizeof(acc_t));
        p += 12 + sizeof(acc_t);
        for (unsigned i = 0; i < g_ring[t].n; i++, p += sizeof(sample_t)) memcpy(p, ring_at(t, i), sizeof(sample_t));
    }
    *len = n;
    return b;
}

/* Reads such bytes into the rings. -1 = all of it; else the number of tiers that were whole (0 to 3): the
   others start empty. */
static int hist_unpack(const BYTE *b, size_t n)
{
    hist_head_t h;
    int ok = n >= sizeof h, t = 0;
    if (ok) {
        memcpy(&h, b, sizeof h);
        ok = !memcmp(h.magic, "LBEHIST1", 8) && h.sample_size == sizeof(sample_t) && h.acc_size == sizeof(acc_t) && h.tiers == TIERS;
        b += sizeof h;
        n -= sizeof h;
    }
    hist_reset();
    for (; ok && t < TIERS; t++) {
        unsigned hd[3];
        ok = n >= 12 + sizeof(acc_t);
        if (!ok) break;
        memcpy(hd, b, 12);
        size_t size = 12 + sizeof(acc_t);
        ok = hd[0] == tier_def[t].step && hd[1] <= tier_def[t].cap && g_ring[t].a && n - size >= hd[1] * sizeof(sample_t);
        if (!ok) break;
        memcpy(&g_acc[t], b + 12, sizeof(acc_t));
        memcpy(g_ring[t].a, b + size, hd[1] * sizeof(sample_t));
        g_ring[t].n = hd[1];
        g_ring[t].next = hd[1] % tier_def[t].cap;
        size += hd[1] * sizeof(sample_t);
        b += size;
        n -= size;
    }
    return ok ? -1 : t;
}

/* The same, but the samples this program took meanwhile (the last hour at most) and that are newer than those
   bytes are added again behind them. */
static int hist_replace(const BYTE *b, size_t n)
{
    unsigned have = g_ring[0].n;
    sample_t *mine = have ? malloc(have * sizeof *mine) : NULL;
    for (unsigned i = 0; mine && i < have; i++) mine[i] = *ring_at(0, i);
    int rc = hist_unpack(b, n);
    unsigned last = hist_newest();
    for (unsigned i = 0; mine && i < have; i++) if (mine[i].utc > last) { last = mine[i].utc; hist_feed(&mine[i]); }
    free(mine);
    return rc;
}

static void hist_path(char *p, size_t n, const char *dir, const char *name)
{
    size_t k = strlen(dir);
#ifdef _WIN32
    const char *sep = k && (dir[k - 1] == '\\' || dir[k - 1] == '/') ? "" : "\\";
#else
    const char *sep = k && dir[k - 1] == '/' ? "" : "/";
#endif
    snprintf(p, n, "%s%s%s", dir, sep, name);
}

/* Writes the bytes as dir/name. 0 = done; else the old file is still there. */
static int hist_write_as(const char *dir, const char *name, const BYTE *b, size_t n)
{
    char path[1200], tmp[1210];
    hist_path(path, sizeof path, dir, name);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = plat_fopen(tmp, "wb");
    if (!f) return 1;
    int ok = fwrite(b, 1, n, f) == n;
    ok = plat_file_sync(f) == 0 && ok;         /* on the disk before it replaces the old file (power cuts on a Pi) */
    ok = fclose(f) == 0 && ok;
    if (ok) ok = plat_file_replace(tmp, path) == 0;
    if (!ok) { unsigned long e = plat_last_error(); plat_file_remove(tmp); plat_set_last_error(e); }
    return !ok;
}
static int hist_write(const char *dir, const BYTE *b, size_t n) { return hist_write_as(dir, "history.bin", b, n); }

/* The device that a folder's own history.bin belongs to. 1 = there is a note of it (owner may be empty: it cannot be read;
   "?": of none that is known). */
static int history_owner(char *owner, size_t n, const char *dir)
{
    char path[1200];
    owner[0] = 0;
    hist_path(path, sizeof path, dir, "history-device.txt");
    FILE *f = plat_fopen(path, "rb");
    if (!f) return plat_file_there(path) != 0;
    if (!fgets(owner, (int)n, f)) owner[0] = 0;
    fclose(f);
    owner[strcspn(owner, "\r\n")] = 0;
    return 1;
}

/* Reads dir/history.bin into the rings, as hist_replace(). own: this program writes the folder, so a damaged
   file is renamed. 0 = read, or there is none; 1 = damaged, note says what happened. 2 and 3: it must not be
   overwritten; 2 = damaged and it could not be renamed, 3 = there, but it could not be opened or read (its rights,
   a passing error): the rings are as before, and it can be tried again. */
static int hist_read(const char *dir, int own, char *note, size_t noten)
{
    char path[1200], bad[1200], name[64];
    hist_path(path, sizeof path, dir, "history.bin");
    errno = 0;
    FILE *f = plat_fopen(path, "rb");
    if (!f && errno == ENOENT) return 0;
    BYTE *b = f ? malloc(HIST_FILE_MAX + 1) : NULL;
    size_t n = b ? fread(b, 1, HIST_FILE_MAX + 1, f) : 0;
    if (!f || (b && ferror(f))) {
        snprintf(note, noten, "The history file %s cannot be read (%s). It is left as it is, and no history is saved.\n",
                 path, errno ? strerror(errno) : "unknown error");
        if (f) fclose(f);
        free(b);
        return 3;
    }
    fclose(f);
    if (!b) { snprintf(note, noten, "Not enough memory for the history file %s.\n", path); return 2; }
    int kept = hist_replace(b, n);
    free(b);
    if (kept < 0) return 0;
    if (!own) {
        snprintf(note, noten, "The history file %s could not be read in full (damaged, or from another version).\n", path);
        return 1;
    }
    plat_tm_t t;
    plat_local_tm(&t);
    snprintf(name, sizeof name, "history-%04u%02u%02u-%02u%02u%02u.bad", t.year, t.mon, t.day, t.hour, t.min, t.sec);
    hist_path(bad, sizeof bad, dir, name);
    int moved = plat_file_replace(path, bad) == 0;
    snprintf(note, noten, "The history file %s could not be read in full (damaged, or from another version). %s%s%s%s\n",
             path, kept ? "What could be read is kept. " : "The history starts empty. ",
             moved ? "The old file is kept as " : "The old file could not be renamed, so history is not saved this run.",
             moved ? bad : "", moved ? "." : "");
    return moved ? 1 : 2;
}
