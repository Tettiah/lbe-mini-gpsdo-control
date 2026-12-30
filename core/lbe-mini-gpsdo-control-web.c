/*
 * lbe-mini-gpsdo-control-web - the web app: a page and a JSON API, behind a password
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../license.txt)
 *
 * Part of the core: lbe-mini-gpsdo-control-core.c includes this file after the service, whose part "web" it is.
 * docs/web-api.md describes the API. The page is ../web/app.html; tools/web-page.py makes the header below from it.
 *
 * It runs once a password is set ("web-password") and stops when that is taken away; it looks every 5 s. The file web.txt in
 * data_dir() holds one line: "lbe-web 1", lan or here, rounds, salt, key (PBKDF2-HMAC-SHA256), never the password.
 * Whoever knows the password can do what the commands set, output, drive and blink do, in this very way: they run here through
 * cli_main() with -y, so its checks, read-only and the event log count as always.
 * It is plain HTTP. For the way through the internet it belongs behind a VPN, an SSH tunnel or an HTTPS proxy.
 */

#include "lbe-mini-gpsdo-control-webpage.h"             /* web_app_page[] */

#define WEB_CONNS     12
#define WEB_LOGINS    16
#define WEB_IDLE_MS   (24 * 3600000ull)                /* a login ends when it was not used for so long */
#define WEB_ROUNDS    210000
#define WEB_OUT       (192 * 1024)
#define WEB_POINTS    480
#define WEB_BADS      256                              /* addresses with wrong passwords that are remembered, for an hour */
#define WEB_RUSH      40                               /* so many wrong ones from all addresses together, then one every WEB_RUSH_MS */
#define WEB_RUSH_MS   10000
#define WEB_LONG_MS   100                              /* after answers that took so long the device's reports come first */

/* ---- SHA-256, HMAC, PBKDF2 (FIPS 180-4, RFC 2104, RFC 8018) ---- */

typedef struct { uint32_t h[8]; uint64_t len; BYTE b[64]; } sha_t;

static void sha_block(uint32_t *h, const BYTE *p)
{
    static const uint32_t k[64] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,
        0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,
        0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,
        0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2 };
    uint32_t w[64], v[8];
#define ROR(x, n) ((x) >> (n) | (x) << (32 - (n)))
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 64; i++)
        w[i] = w[i - 16] + (ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ w[i - 15] >> 3) + w[i - 7] + (ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ w[i - 2] >> 10);
    memcpy(v, h, sizeof v);
    for (int i = 0; i < 64; i++) {
        uint32_t a = v[7] + (ROR(v[4], 6) ^ ROR(v[4], 11) ^ ROR(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + k[i] + w[i];
        uint32_t b = (ROR(v[0], 2) ^ ROR(v[0], 13) ^ ROR(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
        memmove(v + 1, v, 7 * sizeof *v);
        v[4] += a;
        v[0] = a + b;
    }
#undef ROR
    for (int i = 0; i < 8; i++) h[i] += v[i];
}

static void sha_start(sha_t *s)
{
    static const uint32_t h[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    memset(s, 0, sizeof *s);
    memcpy(s->h, h, sizeof h);
}

static void sha_add(sha_t *s, const void *p, size_t n)
{
    for (const BYTE *b = p; n--; ) {
        s->b[s->len++ & 63] = *b++;
        if (!(s->len & 63)) sha_block(s->h, s->b);
    }
}

static void sha_end(sha_t *s, BYTE out[32])
{
    uint64_t bits = s->len * 8;
    BYTE t[8];
    sha_add(s, "\x80", 1);
    while ((s->len & 63) != 56) sha_add(s, "", 1);
    for (int i = 0; i < 8; i++) t[i] = (BYTE)(bits >> (56 - 8 * i));
    sha_add(s, t, 8);
    for (int i = 0; i < 32; i++) out[i] = (BYTE)(s->h[i / 4] >> (24 - 8 * (i % 4)));
}

static void hmac_start(sha_t *in, sha_t *out, const void *key, size_t n)
{
    BYTE k[64] = { 0 }, x[64];
    if (n > 64) { sha_t t; sha_start(&t); sha_add(&t, key, n); sha_end(&t, k); }
    else memcpy(k, key, n);
    for (int i = 0; i < 64; i++) x[i] = k[i] ^ 0x36;
    sha_start(in); sha_add(in, x, 64);
    for (int i = 0; i < 64; i++) x[i] = k[i] ^ 0x5c;
    sha_start(out); sha_add(out, x, 64);
}

static void hmac_end(sha_t in, sha_t out, BYTE mac[32]) { sha_end(&in, mac); sha_add(&out, mac, 32); sha_end(&out, mac); }

/* The first 32 bytes, which is all this needs. */
static void pbkdf2(const char *pw, const BYTE *salt, size_t sn, int rounds, BYTE key[32])
{
    sha_t in, out, t;
    BYTE u[32];
    hmac_start(&in, &out, pw, strlen(pw));
    t = in;
    sha_add(&t, salt, sn);
    sha_add(&t, "\0\0\0\1", 4);
    hmac_end(t, out, u);
    memcpy(key, u, 32);
    for (int i = 1; i < rounds; i++) {
        t = in;
        sha_add(&t, u, 32);
        hmac_end(t, out, u);
        for (int k = 0; k < 32; k++) key[k] ^= u[k];
    }
}

static int same_bytes(const void *a, const void *b, size_t n)       /* takes as long for every difference */
{
    const BYTE *x = a, *y = b;
    int d = 0;
    while (n--) d |= *x++ ^ *y++;
    return !d;
}

static void to_hex(char *t, const BYTE *b, int n) { for (int i = 0; i < n; i++) snprintf(t + 2 * i, 3, "%02x", b[i]); }
static int from_hex(BYTE *b, const char *t, int n)
{
    if (strlen(t) != 2 * (size_t)n || strspn(t, "0123456789abcdef") != 2 * (size_t)n) return -1;
    for (int i = 0; i < n; i++) { unsigned v; if (sscanf(t + 2 * i, "%2x", &v) != 1) return -1; b[i] = (BYTE)v; }
    return 0;
}

/* ---- The password ---- */

typedef struct { int lan, rounds; BYTE salt[16], key[32]; } web_pw_t;

static int web_file(char *t, size_t n, int system)
{
    char dir[1100];
    if (!data_dir(dir, sizeof dir, system)) return 0;
    hist_path(t, n, dir, "web.txt");
    return 1;
}

/* 1 = there is one, 0 = none, -1 = the file cannot be used. */
static int web_pw_read(web_pw_t *w, int system)
{
    char path[1200], where[8], salt[40], key[72], line[200] = "";
    if (!web_file(path, sizeof path, system)) return 0;
    FILE *f = plat_fopen(path, "rb");
    if (!f) return plat_file_there(path) ? -1 : 0;
    size_t n = fread(line, 1, sizeof line - 1, f);
    fclose(f);
    line[n] = 0;
    memset(w, 0, sizeof *w);
    if (sscanf(line, "lbe-web 1 %7s %d %39s %71s", where, &w->rounds, salt, key) != 4 || w->rounds < 1000 || w->rounds > 5000000 ||
        from_hex(w->salt, salt, 16) || from_hex(w->key, key, 32) || (strcmp(where, "lan") && strcmp(where, "here"))) return -1;
    w->lan = !strcmp(where, "lan");
    return 1;
}

static int web_pw_right(const web_pw_t *w, const char *pw)
{
    BYTE key[32];
    pbkdf2(pw, w->salt, 16, w->rounds, key);
    return same_bytes(key, w->key, 32);
}

/* "web-password [off]": for the service of this user, or of the system (as root, or with --system). */
static int cmd_web_password(const char *arg, int lan, int system)
{
    char path[1200], dir[1100], pw[260], again[260], line[200], salt[40], key[72], ips[200] = "";
    web_pw_t w = { .lan = lan, .rounds = WEB_ROUNDS };
    if (plat_is_root() && !g_sim) system = 1;
#ifdef _WIN32
    const char *own = NULL;
#else
    const char *own = system || g_sim ? NULL : "This was for a service that you start yourself. For the system's service put sudo in front.\n";
#endif
    if (arg && strcmp(arg, "off")) { io_eprintf("web-password takes nothing, or: off\n"); return 2; }
    if (g_io.is_app) { io_eprintf("web-password needs a terminal of its own.\n"); return 2; }
    if (!web_file(path, sizeof path, system)) { io_eprintf("There is no folder to keep the password in.\n"); return 1; }
    data_dir(dir, sizeof dir, system);
    if (arg) {
        int was = plat_file_there(path);
        if (was && remove(path)) { io_eprintf("Cannot remove %s (error %lu).\n", path, plat_last_error()); return 1; }
        io_printf(was ? "The web app is off: it has no password any more.\n" : "There was no password.\n");
        if (own) io_printf("%s", own);
        return 0;
    }
    if (plat_ask_secret("New password for the web app (8 characters or more): ", pw, sizeof pw)) return 1;
    if (strlen(pw) < 8) { io_eprintf("The password is too short.\n"); return 2; }
    if (strlen(pw) > 128) { io_eprintf("The password is too long (128 characters at most).\n"); return 2; }
    if (plat_ask_secret("The same again: ", again, sizeof again)) return 1;
    if (strcmp(pw, again)) { io_eprintf("The two are not the same. Nothing was changed.\n"); return 2; }
    if (plat_random(w.salt, sizeof w.salt)) { io_eprintf("No random numbers from the system.\n"); return 1; }
    pbkdf2(pw, w.salt, 16, w.rounds, w.key);
    memset(pw, 0, sizeof pw);
    memset(again, 0, sizeof again);
    to_hex(salt, w.salt, 16);
    to_hex(key, w.key, 32);
    snprintf(line, sizeof line, "lbe-web 1 %s %d %s %s\n", lan ? "lan" : "here", w.rounds, salt, key);
    if (plat_make_dirs(dir) || plat_write_private(path, line)) {
        io_eprintf("Cannot write %s (error %lu).%s\n", path, plat_last_error(), system && !plat_is_root() ? " Put sudo in front." : "");
        return 1;
    }
    if (lan && !plat_net_init()) { lan_addresses(ips, sizeof ips); plat_net_done(); }
    int k = lan && *ips ? (int)strcspn(ips, " ") : 9;
    io_printf("The password is set. A running service opens the web app within 5 seconds:\n  http://%.*s:%d/%s\n"
              "(another port when web= in the configuration names one)\n", lan && !*ips ? 24 : k,
              lan ? *ips ? ips : "ADDRESS-OF-THIS-COMPUTER" : "127.0.0.1", WEB_PORT, lan ? "" : "   (this computer only; with --lan also from others in your network)");
    if (lan) io_printf("Plain HTTP: for your own network, not for a port opened to the internet.\n");
    if (own) io_printf("%s", own);
    return 0;
}

/* ---- The server ---- */

typedef struct { plat_sock_t s; char who[48]; int len, at, size; DWORD since; char *out; char in[16384]; } web_conn_t;
typedef struct { char token[65]; ULONGLONG used; } web_login_t;
typedef struct { char who[48]; int bad; ULONGLONG last, until; } web_bad_t;

static struct {
    plat_sock_t listener;
    int up, port, have;
    web_pw_t pw;
    web_conn_t c[WEB_CONNS];
    web_login_t login[WEB_LOGINS];
    web_bad_t bad[WEB_BADS];
    int rush, rush_told;                                       /* wrong passwords from everywhere, one less every WEB_RUSH_MS */
    ULONGLONG rush_at;
    char known[8][48];                                 /* addresses with a login: a rush of others does not keep them out */
    status_t st;
    long acquiring_s;                                          /* no signal yet since the start, -1 = not so */
    ubx_t u;
    gpsstate_t g;
} web;

/* The logins, over a change of device (svc_dev.over): the part ends and starts again, and nobody has to log in anew. */
static struct { int on; web_pw_t pw; web_login_t login[WEB_LOGINS]; web_bad_t bad[WEB_BADS]; char known[8][48]; } web_kept;

/* The value of a header line, "" if there is none; -1 when it comes twice or is too long. */
static int web_header(const char *req, const char *name, char *t, size_t n)
{
    size_t k = strlen(name);
    int seen = 0;
    *t = 0;
    for (const char *p = strchr(req, '\n'); p && p[1] && p[1] != '\r' && p[1] != '\n'; p = strchr(p + 1, '\n')) {
        if (strncasecmp(p + 1, name, k) || p[1 + k] != ':') continue;
        const char *v = p + 2 + k;
        v += strspn(v, " \t");
        size_t len = strcspn(v, "\r\n");
        if (seen++ || len >= n) return -1;
        memcpy(t, v, len);
        t[len] = 0;
    }
    return 0;
}

/* The four hex digits of a \uXXXX, or -1. */
static int json_hex(const char *p)
{
    int v = 0;
    for (int i = 0; i < 4; i++) {
        const char *d = p[i] ? strchr("0123456789abcdef0123456789ABCDEF", p[i]) : NULL;
        if (!d) return -1;
        v = v * 16 + (int)(d - "0123456789abcdef0123456789ABCDEF") % 16;
    }
    return v;
}

/* The character of an escape, as UTF-8; *p is at the backslash and is left on the last byte. Returns its length, 0 = not JSON. */
static int json_escaped(const char **p, char t[4])
{
    static const char from[] = "\"\\/bfnrt", to[] = "\"\\/\b\f\n\r\t";
    const char *q = *p + 1, *f = *q ? strchr(from, *q) : NULL;
    if (f) { *t = to[f - from]; *p = q; return 1; }
    if (*q != 'u') return 0;
    int v = json_hex(q + 1), low;
    if (v <= 0 || (v >= 0xDC00 && v < 0xE000)) return 0;
    q += 4;
    if (v >= 0xD800 && v < 0xDC00) {
        if (q[1] != '\\' || q[2] != 'u' || (low = json_hex(q + 3)) < 0xDC00 || low > 0xDFFF) return 0;
        v = 0x10000 + ((v - 0xD800) << 10) + (low - 0xDC00);
        q += 6;
    }
    *p = q;
    if (v < 0x80) { t[0] = (char)v; return 1; }
    int n = v < 0x800 ? 2 : v < 0x10000 ? 3 : 4;
    for (int i = n - 1; i > 0; i--, v >>= 6) t[i] = (char)(0x80 | (v & 63));
    t[0] = (char)((n == 2 ? 0xC0 : n == 3 ? 0xE0 : 0xF0) | v);
    return n;
}

/* The next field of a flat JSON object; *at begins at its text. 1 = key and val, 0 = the end, -1 = not JSON, or it has nested
   values, which are not understood. *quoted: val was a text and not a number, true, false or null as written. */
static int json_next(const char **at, char *key, size_t keyn, char *val, size_t valn, int *quoted)
{
    const char *p = *at + strspn(*at, " \t\r\n");
    int first = *p == '{';
    if (first) p += 1 + strspn(p + 1, " \t\r\n");
    if (*p == '}') { *at = p; return p[1 + strspn(p + 1, " \t\r\n")] ? -1 : 0; }
    if (!first && *p++ != ',') return -1;
    for (int part = 0; part < 2; part++) {
        char *o = part ? val : key;
        size_t max = part ? valn : keyn, k = 0;
        p += strspn(p, " \t\r\n");
        *quoted = *p == '"';
        if (*quoted) {
            for (p++; *p && *p != '"'; p++) {
                char u[4] = { *p };
                int len = 1;
                if ((unsigned char)*p < 32 || (*p == '\\' && !(len = json_escaped(&p, u))) || k + (size_t)len >= max) return -1;
                memcpy(o + k, u, (size_t)len);
                k += (size_t)len;
            }
            if (*p++ != '"') return -1;
        } else if (part) while (*p && strchr("+-.0123456789abcdefghijklmnopqrstuvwxyzE", *p)) { if (k + 1 >= max) return -1; o[k++] = *p++; }
        if (!k && (!part || !*quoted)) return -1;
        o[k] = 0;
        if (utf8_len(o) < 0) return -1;                /* it would be in an answer or a file later */
        p += strspn(p, " \t\r\n");
        if (!part && *p++ != ':') return -1;
    }
    *at = p;
    return *p == ',' || *p == '}' ? 1 : -1;
}

/* A field of a flat JSON object: text without its quotes, or a number, true or false as written. 1 = there. */
static int json_field(const char *p, const char *name, char *t, size_t n)
{
    char key[32];
    static _Thread_local char val[8192];                /* a profile is the longest */
    int found = 0, r, quoted;
    while ((r = json_next(&p, key, sizeof key, val, sizeof val, &quoted)) == 1)
        if (!strcmp(key, name)) { if (found++ || strlen(val) >= n) return 0; strcpy(t, val); }
    return !r && found;
}

static void web_reply(web_conn_t *c, int code, const char *type, const char *more, const char *body, int head_only)
{
    static const struct { int code; const char *text; } names[] = { { 200, "OK" }, { 400, "Bad Request" }, { 401, "Unauthorized" }, { 403, "Forbidden" },
        { 404, "Not Found" }, { 405, "Method Not Allowed" }, { 409, "Conflict" }, { 413, "Content Too Large" }, { 415, "Unsupported Media Type" }, { 429, "Too Many Requests" },
        { 431, "Request Header Fields Too Large" }, { 500, "Internal Server Error" } };
    const char *text = "Error";
    size_t n = strlen(body), max = n + 1200;
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) if (names[i].code == code) text = names[i].text;
    if (!(c->out = malloc(max))) { plat_sock_close(c->s); c->s = PLAT_SOCK_INVALID; return; }
    int k = snprintf(c->out, 1200, "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %d\r\n%s" WEB_POLICY
                     "X-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n",
                     code, text, type, (int)n, more);
    if (!head_only) { memcpy(c->out + k, body, n); k += (int)n; }
    c->size = k;
    c->at = 0;
    c->since = plat_tick_ms();
}

/* {"ok":...,"text":"..."} */
static void web_say(web_conn_t *c, int code, const char *more, const char *text)
{
    char t[600], b[700];
    json_escape(t, sizeof t, text);
    snprintf(b, sizeof b, "{\"ok\":%s,\"text\":\"%s\"}\n", code == 200 ? "true" : "false", t);
    web_reply(c, code, "application/json", more, b, 0);
}

static web_login_t *web_login_of(const char *req)
{
    char t[2048], *p;
    web_login_t *found = NULL;
    ULONGLONG now = plat_tick64_ms();
    if (!web_header(req, "Authorization", t, sizeof t) && !strncasecmp(t, "Bearer ", 7)) p = t + 7;
    else {
        if (web_header(req, "Cookie", t, sizeof t)) return NULL;
        for (p = t; p && strncmp(p, "lbe_web=", 8); ) if ((p = strchr(p, ';'))) p += 1 + strspn(p + 1, " ");
        if (!p) return NULL;
        p += 8;
        p[strcspn(p, "; ")] = 0;
    }
    if (strlen(p) != 64) return NULL;
    for (int i = 0; i < WEB_LOGINS; i++) {
        web_login_t *l = &web.login[i];
        if (l->token[0] && now - l->used > WEB_IDLE_MS) l->token[0] = 0;
        if (l->token[0] && same_bytes(l->token, p, 64)) found = l;
    }
    if (found) found->used = now;
    return found;
}

/* Whom a login counts for: the address, and behind a proxy on this computer the one that the proxy names last. The header is
   believed from nobody else; whoever is on this computer can write it, for which there is web.rush. */
static void web_who(const web_conn_t *c, const char *req, char who[48])
{
    char t[600];
    strcpy(who, c->who);
    if (strncmp(who, "127.", 4)) return;
    strcpy(who, "127.0.0.1");
    if (web_header(req, "X-Forwarded-For", t, sizeof t) || !*t) return;
    char *p = strrchr(t, ',');
    p = p ? p + 1 : t;
    p += strspn(p, " \t");
    p[strcspn(p, " \t")] = 0;
    if (*p && strlen(p) < 48 && strspn(p, "0123456789abcdefABCDEF.:") == strlen(p)) strcpy(who, p);
}

static void web_log_in(web_conn_t *c, const char *req, const char *body)
{
    char pw[260], want[8], proto[16], more[200] = "", b[200], who[48];
    ULONGLONG now = plat_tick64_ms();
    web_bad_t *bad = NULL, *place = &web.bad[0];       /* place: a free one, or the one that was used longest ago */
    int known = 0;
    web_who(c, req, who);
    for (int i = 0; i < WEB_BADS; i++) {
        web_bad_t *q = &web.bad[i];
        if (q->bad && now - q->last > 3600000 && now >= q->until) q->bad = 0;
        if (!q->bad) q->last = 0;
        else if (!strcmp(q->who, who)) bad = q;
        if (q->last < place->last) place = q;
    }
    for (int i = 0; i < 8; i++) known |= !strcmp(web.known[i], who);
    for (; web.rush && now - web.rush_at >= WEB_RUSH_MS; web.rush--) web.rush_at += WEB_RUSH_MS;
    if (!known && web.rush >= WEB_RUSH) { web_say(c, 429, "", "Too many wrong passwords. Try again in 10 s."); return; }
    if (bad && now < bad->until) {
        snprintf(b, sizeof b, "Too many wrong passwords. Try again in %d s.", (int)((bad->until - now) / 1000) + 1);
        web_say(c, 429, "", b);
        return;
    }
    if (!json_field(body, "password", pw, sizeof pw)) { web_say(c, 400, "", "The password is missing."); return; }
    int right = web_pw_right(&web.pw, pw);
    memset(pw, 0, sizeof pw);
    if (!right) {
        if (!web.rush) { web.rush_at = now; web.rush_told = 0; }
        if (web.rush < WEB_RUSH) web.rush++;
        if (web.rush == WEB_RUSH && !web.rush_told++) event_add("web", "many wrong passwords, from several addresses");
        if (!bad) {
            bad = place;
            memset(bad, 0, sizeof *bad);
            strcpy(bad->who, who);
        }
        bad->last = now;
        if (++bad->bad >= 5) {
            bad->until = now + 30000ull * (1u << (bad->bad > 9 ? 5 : bad->bad - 5));       /* 30 s, 1, 2, 4, 8, 16 min */
            if (bad->bad == 5) event_add("web", "5 wrong passwords from %s", who);
        }
        web_say(c, 401, "", "Wrong password.");
        return;
    }
    if (bad) memset(bad, 0, sizeof *bad);
    BYTE r[32];
    web_login_t *l = &web.login[0];
    for (int i = 1; i < WEB_LOGINS; i++) if (!web.login[i].token[0] ? l->token[0] : l->token[0] && web.login[i].used < l->used) l = &web.login[i];
    if (plat_random(r, sizeof r)) { web_say(c, 500, "", "No random numbers from the system."); return; }
    to_hex(l->token, r, 32);
    l->used = now;
    if (!known) { memmove(web.known[1], web.known[0], sizeof web.known - sizeof web.known[0]); strcpy(web.known[0], who); }
    event_add("web", "login from %s", who);
    if (json_field(body, "token", want, sizeof want) && !strcmp(want, "true")) snprintf(b, sizeof b, "{\"ok\":true,\"token\":\"%s\"}\n", l->token);
    else {
        int https = !web_header(req, "X-Forwarded-Proto", proto, sizeof proto) && !strcasecmp(proto, "https");
        snprintf(more, sizeof more, "Set-Cookie: lbe_web=%s; Path=/; HttpOnly; SameSite=Strict; Max-Age=2592000%s\r\n", l->token, https ? "; Secure" : "");
        snprintf(b, sizeof b, "{\"ok\":true}\n");
    }
    web_reply(c, 200, "application/json", more, b, 0);
}

/* An ordinary command, on this thread; its text goes into the answer. */
static void web_command(web_conn_t *c, int argc, const char *const *args)
{
    char *v[8] = { (char *)"lbe-mini-gpsdo-control-cli" };
    static char text[8192], esc[6 * 8192 + 8], b[sizeof esc + 100];
    session_t *s = g_ses;
    for (int i = 0; i < argc; i++) v[i + 1] = (char *)args[i];
    ses_flush();
    s->nout = 0;
    text[0] = 0;
    s->cap = text;
    s->cap_max = sizeof text;
    int locked = s->locked, rc = cli_main(argc + 1, v);
    g_ses = s;
    while (s->locked > locked) ses_lock(0);            /* a command leaves this to the end of its session, which is far off here */
    ses_flush();
    s->cap = NULL;
    json_escape(esc, sizeof esc, text);
    snprintf(b, sizeof b, "{\"ok\":%s,\"exit_code\":%d,\"text\":\"%s\"}\n", rc ? "false" : "true", rc, esc);
    web_reply(c, 200, "application/json", "", b, 0);
}

static void web_change(web_conn_t *c, const char *what, const char *body)
{
    char t[64], why[200];
    freq_t f;
    if (!strcmp(what, "plan") || !strcmp(what, "frequency")) {
        int set = *what == 'f';
        if (!json_field(body, "frequency", t, sizeof t)) web_say(c, 400, "", "Give a frequency: {\"frequency\":\"10M\"}");
        else if (freq_check(t, &f, why, sizeof why)) web_say(c, 400, "", why);
        else if (set) web_command(c, 4, (const char *[]){ "set", t, "-y", "--no-wait" });
        else web_command(c, 2, (const char *[]){ "plan", t });
    } else if (!strcmp(what, "output") || !strcmp(what, "blink")) {
        if (!json_field(body, "on", t, sizeof t) || (strcmp(t, "true") && strcmp(t, "false"))) web_say(c, 400, "", "Give on: true or false");
        else if (*what == 'o') web_command(c, 3, (const char *[]){ "output", *t == 't' ? "on" : "off", "-y" });
        else web_command(c, 2, (const char *[]){ "blink", *t == 't' ? "on" : "off" });
    } else if (!json_field(body, "ma", t, sizeof t) || drive_index(t) < 0) web_say(c, 400, "", "Give ma: 8, 16, 24 or 32");
    else web_command(c, 3, (const char *[]){ "drive", t, "-y" });
}

/* Everything the page shows as it is now: the text of /status, and what that leaves out. */
static void web_live(char *o, int n)
{
    int k = 0, pvt, clk, sat;
    const gpsstate_t *g = &web.g;
#define J(...) do { if (k < n) k += snprintf(o + k, (size_t)(n - k), __VA_ARGS__); } while (0)
    char name[128];
    json_escape(name, sizeof name, svc.dev.info.product);
    status_fresh(&web.st, &pvt, &clk, &sat);
    J("{\"product\":\"%s\",\"firmware\":\"%x.%02x\",\"simulator\":%s,\"read_only\":%s,\"led_blinks\":%s,\"history\":%s,\n"
      "\"build\":\"" MINIGPS_BUILD "\",\"released\":\"" MINIGPS_RELEASED "\",\"platform\":\"" MINIGPS_PLATFORM "\",\n\"status\":", name,
      svc.dev.info.version >> 8, svc.dev.info.version & 0xFF, svc.sim ? "true" : "false", g_read_only ? "true" : "false",
      FLAG_GET(&svc.led) == 1 ? "true" : "false", FLAG_GET(&svc_hist.on) ? "true" : "false");
    if (k < n) k += status_json(&web.st, o + k, (size_t)(n - k));
    if (pvt && g->fix_ok && !hide_pos())
        J(",\"position\":{\"latitude\":%.7f,\"longitude\":%.7f,\"altitude_m\":%.2f,\"height_m\":%.2f,\"speed_ms\":%.2f}", g->lat, g->lon, g->alt, g->height, g->speed);
    else J(",\"position\":null");
    if (web.acquiring_s >= 0) J(",\"acquiring_s\":%ld", web.acquiring_s); else J(",\"acquiring_s\":null");
    if (web.st.have_plan) {
        const plan_t *p = &web.st.plan;
        J(",\"plan\":{\"gps_hz\":%u,\"n31\":%u,\"n2\":[%u,%u],\"n1\":[%u,%u],\"vco_hz\":%.0f,\"bwsel\":%u}", (unsigned)p->gps_hz, (unsigned)p->n31, (unsigned)p->n2_hs,
          (unsigned)p->n2_ls, (unsigned)p->n1_hs, (unsigned)p->nc1_ls, plan_fosc(p), (unsigned)p->bw);
    } else J(",\"plan\":null");
    J(",\"position_hidden\":%s,\"sky\":[", hide_pos() ? "true" : "false");
    if (plat_tick_ms() - g->navsat_tick < 2 * LOG_STALE_MS)
        for (int i = 0; i < g->nsky; i++)
            J("%s{\"system\":\"%c\",\"id\":%d,\"el\":%d,\"az\":%d,\"cno\":%d,\"used\":%s}", i ? "," : "", g->sky[i].sys, g->sky[i].id, g->sky[i].el, g->sky[i].az,
              g->sky[i].cno, g->sky[i].used ? "true" : "false");
    J("]}\n");
}

/* The last seconds of the history, at most WEB_POINTS points. */
static void web_history(char *o, int n, long long span)
{
    int k = 0, t = 0, any = 0, hide = hide_pos();
    long long now = hist_now();
    acc_t a = { 0 };
    sample_t s;
    while (t < TIERS - 1 && (long long)tier_def[t].step * tier_def[t].cap < span) t++;
    unsigned step = tier_def[t].step, wide = (unsigned)((span / WEB_POINTS + step) / step * step);
    J("{\"now\":%lld,\"span_s\":%lld,\"step_s\":%u,\"columns\":[\"utc\",\"seconds\",\"gps_lost_s\",\"pll_unlocked_s\",\"holdover_s\",\"best_cno\",\"mean_cno\","
      "\"used\",\"seen\",\"drift_ns_s\",\"altitude_m\",\"latitude\",\"longitude\","
      "\"cno_gps\",\"cno_glonass\",\"cno_galileo\",\"cno_beidou\",\"cno_sbas\",\"cno_qzss\",\"cno_other\"],\n\"rows\":[", now, span, wide);
    if (FLAG_GET(&svc_hist.on)) {
        plat_rwlock_read(&svc_hist.lock);
        for (unsigned i = 0; i <= g_ring[t].n && k < n - 500; i++) {
            const sample_t *p = i < g_ring[t].n ? ring_at(t, i) : NULL;
            if (p && (p->utc < now - span || p->utc > now + 86400)) continue;
            if (a.n && (!p || p->utc / wide != a.bucket)) {
                acc_finish(&a, wide, &s);
                J("%s[%u,%u,%u,%u,%u,", any++ ? ",\n" : "", s.utc, s.n, s.gps_lost_s, s.pll_unlocked_s, s.holdover_s);
#define V(have, places, v) do { if ((have) && isfinite(v)) J("%.*f,", places, (double)(v)); else J("null,"); } while (0)
                V(s.best >= 0, 1, s.best); V(s.avg >= 0, 1, s.avg); V(s.used >= 0, 1, s.used); V(s.seen >= 0, 1, s.seen); V(s.have_drift, 2, s.drift);
                V(s.have_pos && !hide, 2, s.alt); V(s.have_pos && !hide, 7, s.lat);
                V(s.have_pos && !hide, 7, s.lon);
                for (int q = 0; q < 6; q++) V(s.sys_cno[q] > 0, 1, s.sys_cno[q]);
#undef V
                if (s.sys_cno[6] > 0 && isfinite(s.sys_cno[6])) J("%.1f]", s.sys_cno[6]); else J("null]");
                memset(&a, 0, sizeof a);
            }
            if (!p) break;
            a.bucket = p->utc / wide;
            acc_add(&a, p);
        }
        plat_rwlock_read_done(&svc_hist.lock);
    }
    J("]}\n");
}

static void web_events(char *o, int n, int max)
{
    event_t *e = NULL;
    int k = 0, have = events_read(&e, max, 0, svc_system);
    J("{\"readable\":%s,\"events\":[", have >= 0 ? "true" : "false");
    for (int i = have - 1, first = 1; i >= 0 && k < n - 2000; i--, first = 0) {
        char t[6 * sizeof e->text + 8];
        json_escape(t, sizeof t, e[i].text);
        J("%s{\"utc\":%lld,\"source\":\"%.15s\",\"kind\":\"%.15s\",\"alert\":%s,\"text\":\"%s\"}", first ? "" : ",\n", e[i].utc, e[i].source, e[i].kind,
          event_is_alert(&e[i]) ? "true" : "false", t);
    }
    J("]}\n");
    free(e);
#undef J
}

/* Is this a name for this computer? Any other is refused: it may be a site's own name that now points here (DNS rebinding), whose
   page could then try passwords. An address, a name that only a home network knows, or the one of web_host=. */
static int web_host_ok(const char *h)
{
    static const char *const ends[] = { ".local", ".lan", ".home", ".home.arpa", ".internal", ".localdomain", ".fritz.box" };
    char t[300];
    unsigned a, b, c, d;
    int n = 0;
    if (host_local(h) || (*svc_web.host && host_is(h, svc_web.host))) return 1;
    if (!web.pw.lan) return 0;
    snprintf(t, sizeof t, "%.*s", (int)strcspn(h, "\r\n \t"), h);
    if (*t == '[') return strspn(t + 1, "0123456789abcdefABCDEF:.") == strcspn(t + 1, "]");
    t[strcspn(t, ":")] = 0;
    if (sscanf(t, "%3u.%3u.%3u.%3u%n", &a, &b, &c, &d, &n) == 4 && !t[n]) return a < 256 && b < 256 && c < 256 && d < 256;
    size_t k = strlen(t);
    if (k && t[k - 1] == '.') t[--k] = 0;
    if (!k || t[strspn(t, "0123456789")] == 0) return 0;
    if (!strchr(t, '.')) return 1;
    for (size_t i = 0; i < sizeof ends / sizeof ends[0]; i++) {
        size_t e = strlen(ends[i]);
        if (k > e && !strcasecmp(t + k - e, ends[i])) return 1;
    }
    return 0;
}

/* The rest of the API, in files of their own after this one. A request that none of them knows is a 404; 1 = answered. The
   login, the origin and the content type have been checked. body is NULL for a GET, query what follows the "?" or NULL. */
static int webrun_request(web_conn_t *c, const char *what, const char *query, const char *body, int head);      /* -webrun.c: commands, files, profiles */
static int webset_request(web_conn_t *c, const char *what, const char *query, const char *body, int head);      /* -webset.c: settings, servers */
static int webdata_request(web_conn_t *c, const char *what, const char *query, const char *body, int head);     /* -webdata.c: statistics, sky, fixes, exports */
static void webdata_feed(dev_t_ *d, const gpsstate_t *g, int flags);        /* cmd_web(), after every report */
static int webdata_offset(double *ms);

/* One whole request is in c->in: its header lines end at end, the body follows. */
static void web_answer(web_conn_t *c, int end, const char *body)
{
    char method[16] = "", target[1024] = "", t[1024], host[300], origin[300];
    int major = 0, minor = 0, used = 0, hosts, get, head;
    if (memchr(c->in, 0, (size_t)end) || sscanf(c->in, "%15[A-Z] %1023[^ \r\n] HTTP/%1d.%1d%n", method, target, &major, &minor, &used) != 4 ||
        (c->in[used] != '\r' && c->in[used] != '\n') || target[0] != '/' || web_header(c->in, "Host", host, sizeof host) || !*host) {
        web_say(c, 400, "", "Bad request."); return;
    }
    const char *h = http_host(c->in, &hosts);
    if (!h || !web_host_ok(h)) {
        web_say(c, 403, "", web.pw.lan ? "This name is not known here. Use the address, or set web_host= in the configuration." : "This server answers this computer only.");
        return;
    }
    char *query = strchr(target, '?');
    if (query) *query++ = 0;
    head = !strcmp(method, "HEAD");
    get = head || !strcmp(method, "GET");
    if (!get && strcmp(method, "POST")) { web_say(c, 405, "Allow: GET, HEAD, POST\r\n", "Only GET, HEAD and POST are served."); return; }
    if (!strcmp(target, "/")) {
        if (get) web_reply(c, 200, "text/html; charset=utf-8", "", web_app_page, head); else web_say(c, 405, "Allow: GET, HEAD\r\n", "Only GET.");
        return;
    }
    if (strncmp(target, "/api/v1/", 8)) { web_say(c, 404, "", "Not found. The page is at /, the API below /api/v1/."); return; }
    const char *what = target + 8;
    if (!get) {
        /* JSON only, and only from the page of this server: another site's form or script cannot send that without a question
           that is refused here (CORS) */
        if (web_header(c->in, "Content-Type", t, sizeof t) || strncasecmp(t, "application/json", 16) || (t[16] && !strchr("; ", t[16]))) {
            web_say(c, 415, "", "Content-Type must be application/json."); return;
        }
        if (web_header(c->in, "Origin", origin, sizeof origin)) { web_say(c, 400, "", "Bad request."); return; }
        const char *o = strstr(origin, "://");
        if (*origin && (!o || strcasecmp(o + 3, host))) { web_say(c, 403, "", "Not from this page."); return; }
        if (!strcmp(what, "login")) { web_log_in(c, c->in, body); return; }
    }
    web_login_t *l = web_login_of(c->in);
    if (!l) { web_say(c, 401, "", "Log in first."); return; }
    if (!get) {
        static const char *const names[] = { "plan", "frequency", "output", "drive", "blink" };
        if (!strcmp(what, "logout")) {
            memset(l, 0, sizeof *l);
            web_say(c, 200, "Set-Cookie: lbe_web=; Path=/; HttpOnly; SameSite=Strict; Max-Age=0\r\n", "Logged out.");
            return;
        }
        /* the page says which device it shows: what was meant for that one must not reach another that has taken its place */
        if (web_header(c->in, "X-LBE-Device", t, sizeof t) || (*t && strcmp(t, svc.dev.info.serial))) {
            web_say(c, 409, "", "The service has another device now. Nothing was changed.");
            return;
        }
        plat_rwlock_read(&svc_dev.lock);
        int leaving = svc_dev.want[0] != 0;
        plat_rwlock_read_done(&svc_dev.lock);
        if (leaving && strcmp(what, "device")) { web_say(c, 409, "", "The service is changing over to another device. Nothing was changed."); return; }
        for (int i = 0; i < 5; i++) if (!strcmp(what, names[i])) { web_change(c, what, body); return; }
    } else {
        static char o[WEB_OUT];
        long long span = 3600;
        o[0] = 0;
        if (!strcmp(what, "live")) web_live(o, sizeof o);
        else if (!strcmp(what, "events")) web_events(o, sizeof o, 200);
        else if (!strcmp(what, "presets")) {
            int k = snprintf(o, sizeof o, "{\"presets\":[");
            for (int i = 0; i < PRESET_COUNT; i++) k += snprintf(o + k, sizeof o - k, "%s{\"frequency\":\"%s\",\"use\":\"%s\"}", i ? "," : "", presets[i].label, presets[i].use);
            snprintf(o + k, sizeof o - k, "]}\n");
        } else if (!strcmp(what, "history")) {
            if (query && (sscanf(query, "seconds=%lld", &span) != 1 || span < 60 || span > 158000000)) { web_say(c, 400, "", "seconds is 60 to 158000000 (5 years)."); return; }
            web_history(o, sizeof o, span);
        }
        if (o[0]) { web_reply(c, 200, "application/json", "", o, head); return; }
    }
    if (webrun_request(c, what, query, get ? NULL : body, head) || webset_request(c, what, query, get ? NULL : body, head) ||
        webdata_request(c, what, query, get ? NULL : body, head)) return;
    web_say(c, 404, "", "Not found.");
}

static void web_drop(web_conn_t *c)
{
    if (c->s != PLAT_SOCK_INVALID) plat_sock_close(c->s);
    free(c->out);
    c->out = NULL;
    c->s = PLAT_SOCK_INVALID;
}

static void web_poll(void)
{
    static int turn;                                   /* whose request comes first, when the last round was cut short */
    DWORD t0 = plat_tick_ms();
    int from_i = turn;
    turn = 0;
    plat_addr_t from;
    plat_sock_t s;
    while (web.up && (s = plat_tcp_accept(web.listener, &from)) != PLAT_SOCK_INVALID) {
        int i = 0, old = 0;
        for (; i < WEB_CONNS && web.c[i].s != PLAT_SOCK_INVALID; i++) if (plat_tick_ms() - web.c[i].since > plat_tick_ms() - web.c[old].since) old = i;
        if (i == WEB_CONNS) {                          /* all busy: the one that has been silent longest goes */
            if (plat_tick_ms() - web.c[old].since < 250) { plat_sock_close(s); continue; }
            web_drop(&web.c[i = old]);
        }
        web_conn_t *c = &web.c[i];
        c->s = s; c->len = 0; c->since = plat_tick_ms();
        snprintf(c->who, sizeof c->who, "%u.%u.%u.%u", from.ip[0], from.ip[1], from.ip[2], from.ip[3]);
    }
    for (int k = 0; k < WEB_CONNS; k++) {
        int i = (from_i + k) % WEB_CONNS;
        web_conn_t *c = &web.c[i];
        if (c->s == PLAT_SOCK_INVALID) continue;
        if (plat_tick_ms() - t0 >= WEB_LONG_MS) { turn = i; return; }
        if (!c->out) {
            char t[32];
            int r = plat_sock_recv(c->s, c->in + c->len, (int)sizeof c->in - 1 - c->len);
            if (r > 0) c->len += r;
            else if (!r || !plat_sock_would_block()) { web_drop(c); continue; }
            c->in[c->len] = 0;
            int end = http_head_end(c->in, c->len), full = c->len >= (int)sizeof c->in - 1, want = 0;
            if (end) {
                char keep = c->in[end];
                c->in[end] = 0;
                if (web_header(c->in, "Transfer-Encoding", t, sizeof t) || *t) want = -1;
                else if (web_header(c->in, "Content-Length", t, sizeof t) || (*t && int_arg(t, 0, INT_MAX, &want))) want = -1;
                c->in[end] = keep;
                if (want < 0) web_say(c, 400, "", "Bad request.");
                else if (want > (int)sizeof c->in - 1 - end) web_say(c, 413, "", "The request is too long.");
                else if (c->len >= end + want) {
                    char body[sizeof c->in];
                    memcpy(body, c->in + end, (size_t)want);
                    body[want] = 0;
                    c->in[end] = 0;
                    web_answer(c, end, body);
                }
            } else if (full) web_say(c, 431, "", "The request is too long.");
            if (!c->out) { if (c->s != PLAT_SOCK_INVALID && plat_tick_ms() - c->since > 5000) web_drop(c); continue; }
        }
        for (int r = 1; r > 0 && c->at < c->size; ) {
            r = plat_sock_send(c->s, c->out + c->at, c->size - c->at);
            if (r > 0) { c->at += r; c->since = plat_tick_ms(); }
            else if (!plat_sock_would_block()) c->at = c->size;
        }
        if (c->at >= c->size) { plat_sock_shutdown_send(c->s); web_drop(c); }
        else if (plat_tick_ms() - c->since > 20000) web_drop(c);
    }
}

static void web_close(void)
{
    if (!web.up) return;
    for (int i = 0; i < WEB_CONNS; i++) web_drop(&web.c[i]);
    plat_sock_close(web.listener);
    plat_net_done();
    memset(web.login, 0, sizeof web.login);
    web.up = 0;
}

/* The service's part "http" lists the alerts for /status; without it this does. */
static void web_heard(int raised, const char *line) { if (!FLAG_GET(&svc_web.http)) web_alert(raised, line); }

/* The service's part "web". It never ends by itself: a port that is taken is reported and tried again. asked: it was named in the
   options, so it says what it waits for. */
static int cmd_web(dev_t_ *d, int port, int asked)
{
    static const int need[5][2] = { { 0x07, 1 }, { 0x22, 1 }, { 0x04, 1 }, { 0x35, 2 }, { 0x30, 2 } };
    monitor_t mon = { 0 };
    holdover_t ho = { 0 };
    startup_t su = { 0 };
    int rc = 0, flags = 0, losses = 0, reports = 0, told = 0;
    long cfg = -1;
    DWORD looked = plat_tick_ms() - 5000, cfg_try = looked;
    memset(&web, 0, sizeof web);
    web.acquiring_s = -1;
    for (int i = 0; i < WEB_CONNS; i++) web.c[i].s = PLAT_SOCK_INVALID;
    while (running(0)) {
        if (plat_tick_ms() - looked >= 5000) {
            web_pw_t w;
            int have = web_pw_read(&w, svc_system);
            looked = plat_tick_ms();
            if (web.up && (have != 1 || memcmp(&w, &web.pw, sizeof w))) {
                web_close();
                for (int i = 0; i < 5; i++) ubx_enable(d, need[i][0], 0);
                io_printf(have == 1 ? "The password has changed: everybody has to log in again.\n" : "The web app is off: it has no password any more.\n");
            }
            if (have == 1 && !web.up) {
                web.pw = w;
                if (web_kept.on && !memcmp(&web_kept.pw, &w, sizeof w)) {
                    memcpy(web.login, web_kept.login, sizeof web.login);
                    memcpy(web.bad, web_kept.bad, sizeof web.bad);
                    memcpy(web.known, web_kept.known, sizeof web.known);
                }
                memset(&web_kept, 0, sizeof web_kept);
                web.listener = tcp_listen(port, w.lan);
                if (web.listener != PLAT_SOCK_INVALID) {
                    web.up = 1;
                    told = 0;
                    for (int i = 0; i < 5; i++) ubx_enable(d, need[i][0], need[i][1]);
                    io_printf("The web app is on port %d, %s.\n", port, w.lan ? "for every computer in the network" : "for this computer only");
                } else if (told != 2) { told = 2; io_eprintf("Port %d cannot be opened (error %lu). It is tried again.\n", port, plat_last_error()); }
            } else if (have < 0 && told != 3) { told = 3; io_eprintf("The file with the password (web.txt) cannot be used. Set it again with web-password.\n"); }
            else if (!have && asked && !told) { told = 1; io_printf("It waits for a password: web-password sets one.\n"); }
        }
        int r = input_read(d, web.up ? 20 : 500);
        if (r < 0) { rc = 1; break; }
        if (r == 1) {
            reports++;
            losses = d->inbuf[1];
            flags = d->inbuf[2];
            const char *hint;
            web.acquiring_s = startup_update(&su, flags, plat_tick_ms(), &hint) ? (long)((plat_tick_ms() - su.start) / 1000) : -1;
            if (flags & 0x80) for (int i = 3; i < d->in_len; i++) ubx_feed(&web.u, d->inbuf[i], &web.g);
            monitor_update(&mon, flags, &web.g, ALERT_HOLD_S, web_heard);
            webdata_feed(d, &web.g, flags);
            if (ses_waiting()) continue;               /* the queue holds a few seconds: nothing of it may be lost to long answers */
        }
        if (!web.up) continue;
        long now = FLAG_GET(&svc.cfg_gen);
        if (now != cfg && plat_tick_ms() - cfg_try >= 1000) {
            plan_t p;
            int en, drv;
            cfg_try = plat_tick_ms();
            if (!read_config(d, &p, &en, &drv)) { cfg = now; cfg_try -= 1000; web.st.plan = p; web.st.enabled = en; web.st.drive = drv; web.st.have_plan = 1; }
        }
        status_fill(&web.st, d, reports, flags, losses, holdover_update(&ho, flags, plat_tick_ms()), &web.g, &mon);
        web.st.have_ready = own_ready(&web.st.ready);
        own_lock_since(&web.st.lock, &web.st.ready);
        web.st.have_offset = webdata_offset(&web.st.computer_offset_ms);
        web_poll();
    }
    if (web.up && FLAG_GET(&svc_dev.over)) {
        web_kept.on = 1;
        web_kept.pw = web.pw;
        memcpy(web_kept.login, web.login, sizeof web.login);
        memcpy(web_kept.bad, web.bad, sizeof web.bad);
        memcpy(web_kept.known, web.known, sizeof web.known);
    }
    web_close();
    for (int i = 0; i < 5; i++) ubx_enable(d, need[i][0], 0);
    return rc;
}
