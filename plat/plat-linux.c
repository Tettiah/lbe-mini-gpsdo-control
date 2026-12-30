/*
 * plat-linux.c - the platform layer (plat.h) for Linux (Raspberry Pi 5 and others)
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../license.txt)
 *
 * Built by ../makefile.linux with hidapi (hidraw backend) and libcurl. Two switches leave a library out;
 * what needs it then fails at run time with a clear message:
 *   -DLBE_NO_HID    no USB: only the simulator (--sim) works
 *   -DLBE_NO_CURL   no webhooks
 * With both, only POSIX calls remain, so the file also compiles with the MSYS2/Cygwin gcc on Windows;
 * ../tests/scripts/phase2 uses that. That is a test of this code, not of Linux.
 *
 * plat_last_error() and plat_sock_error() are errno, which every thread has for itself.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE                             /* accept4, environ, close_range */
#endif
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#ifdef __linux__
#include <sys/timex.h>
#endif
#include <sys/un.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <syslog.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#ifndef LBE_NO_HID
#include <hidapi.h>
#if !defined(HID_API_VERSION) || HID_API_VERSION < HID_API_MAKE_VERSION(0, 14, 0)
#error "hidapi 0.14 or later is needed (Debian 13 / Raspberry Pi OS Trixie: libhidapi-dev)"
#endif
#endif
#ifndef LBE_NO_CURL
#include <curl/curl.h>
#endif

#include "plat.h"

_Static_assert(sizeof(pthread_t) <= sizeof(plat_thread_t), "plat_thread_t must hold a pthread_t");
_Static_assert(PLAT_SOCK_EINVAL == EINVAL, "PLAT_SOCK_EINVAL must be EINVAL");

static volatile long *break_flag;               /* set by plat_console_on_break() */

void plat_set_last_error(unsigned long e) { errno = (int)e; }
unsigned long plat_last_error(void)
{
    return (unsigned long)errno;
}

/* The file, opened and locked with flock(): its descriptor, or -1 (errno EWOULDBLOCK: another program holds it). */
static int open_locked(const char *path, int flags)
{
    int fd = open(path, flags | O_CLOEXEC, 0600);
    if (fd >= 0 && flock(fd, LOCK_EX | LOCK_NB)) {
        int err = errno;
        close(fd);
        errno = err;
        fd = -1;
    }
    return fd;
}

/* ------------------------------------------------------------------ */
/* USB HID                                                              */
/* ------------------------------------------------------------------ */

/* The report sizes as Windows gives them (HidP_GetCaps): the longest input and feature report in bytes,
   plus one for the report ID, also when the device uses no IDs. They come from the device's own report
   descriptor. Returns 1 if the reports are numbered, 0 if not, -1 if the descriptor makes no sense. */
__attribute__((unused))
static int report_sizes(const uint8_t *d, size_t n, uint16_t *in_len, uint16_t *feat_len)
{
    static const uint8_t bytes_of[4] = { 0, 1, 2, 4 };
    struct { uint32_t size, count, id; } g = { 0, 0, 0 }, stack[8];
    uint32_t bits[2][256] = { { 0 } };          /* input, feature; per report ID */
    int depth = 0, numbered = 0;
    for (size_t i = 0; i < n; ) {
        uint8_t p = d[i++];
        if (p == 0xFE) {                        /* long item: size, tag, data */
            if (i + 2 > n) return -1;
            i += 2u + d[i];
            continue;
        }
        size_t len = bytes_of[p & 3];
        if (i + len > n) return -1;
        uint32_t v = 0;
        for (size_t k = 0; k < len; k++) v |= (uint32_t)d[i + k] << (8 * k);
        i += len;
        switch (p & 0xFC) {
        case 0x74: g.size = v; break;
        case 0x94: g.count = v; break;
        case 0x84: g.id = v & 0xFF; numbered = 1; break;
        case 0xA4: if (depth == 8) return -1; stack[depth++] = g; break;
        case 0xB4: if (!depth) return -1; g = stack[--depth]; break;
        case 0x80: case 0xB0:                   /* Input, Feature */
            if (g.size > 4096 || g.count > 65535) return -1;
            bits[(p & 0xFC) == 0xB0][g.id] += g.size * g.count;
            break;
        }
    }
    uint32_t most[2] = { 0, 0 };
    for (int k = 0; k < 2; k++) {
        for (int id = 0; id < 256; id++) if (bits[k][id] > most[k]) most[k] = bits[k][id];
        most[k] = most[k] ? (most[k] + 7) / 8 + 1 : 0;
        if (most[k] > 4097) return -1;
    }
    if (!most[0] || !most[1]) return -1;        /* the device has both */
    *in_len = (uint16_t)most[0];
    *feat_len = (uint16_t)most[1];
    return numbered;
}

#ifdef LBE_NO_HID

const char *plat_hid_unavailable(void)
{
    return "This program was built without USB support (LBE_NO_HID): only the simulator (--sim) works.";
}

int plat_hid_enum(uint16_t vid, uint16_t pid, plat_hid_info_t *out, int max)
{
    (void)vid; (void)pid; (void)out; (void)max;
    return 0;
}

int plat_hid_open(const char *path, plat_hid_t **out, uint16_t *in_len, uint16_t *feat_len)
{
    (void)path; (void)in_len; (void)feat_len;
    *out = NULL;
    errno = ENOSYS;
    return PLAT_HID_OPEN_FAILED;
}

void plat_hid_close(plat_hid_t *d) { (void)d; }
int  plat_hid_own(plat_hid_t *d, const char *path) { (void)d; (void)path; return 0; }
int  plat_hid_set_feature(plat_hid_t *d, const uint8_t *buf, int len, int tries)
{
    (void)d; (void)buf; (void)len; (void)tries;
    errno = ENOSYS;
    return -1;
}
int  plat_hid_get_feature(plat_hid_t *d, uint8_t *buf, int len)
{
    (void)d; (void)buf; (void)len;
    errno = ENOSYS;
    return -1;
}
int  plat_hid_read(plat_hid_t *d, uint8_t *buf, int len, uint32_t ms)
{
    (void)d; (void)buf; (void)len; (void)ms;
    errno = ENOSYS;
    return -1;
}

#else /* hidapi */

struct plat_hid {
    hid_device *h;
    int         numbered;                       /* reports start with a report ID */
    int         lock;                           /* plat_hid_own()'s descriptor, or -1 */
};

const char *plat_hid_unavailable(void) { return NULL; }

/* hidapi's wide strings are UTF-32 on Linux. An empty string if it does not fit. */
static void utf8_from_wide(const wchar_t *w, char *out, size_t n)
{
    size_t k = 0;
    for (; w && *w; w++) {
        uint32_t c = (uint32_t)*w;
        char t[4];
        size_t m = 0;
        if (c < 0x80) t[m++] = (char)c;
        else if (c < 0x800) { t[m++] = (char)(0xC0 | c >> 6); t[m++] = (char)(0x80 | (c & 0x3F)); }
        else if (c < 0x10000) {
            t[m++] = (char)(0xE0 | c >> 12); t[m++] = (char)(0x80 | (c >> 6 & 0x3F)); t[m++] = (char)(0x80 | (c & 0x3F));
        } else {
            t[m++] = (char)(0xF0 | (c >> 18 & 7)); t[m++] = (char)(0x80 | (c >> 12 & 0x3F));
            t[m++] = (char)(0x80 | (c >> 6 & 0x3F)); t[m++] = (char)(0x80 | (c & 0x3F));
        }
        if (k + m + 1 > n) { k = 0; break; }
        memcpy(out + k, t, m);
        k += m;
    }
    out[k] = 0;
}

/* The strings come from sysfs, where the kernel keeps what it read when the device was plugged in, so
   they need no repeated requests as on Windows. A device that may not be opened is listed as well. hidapi's list is for
   one thread at a time (it frees its last error), and in a service several commands can ask at once. */
int plat_hid_enum(uint16_t vid, uint16_t pid, plat_hid_info_t *out, int max)
{
    static plat_rwlock_t one = PLAT_RWLOCK_INIT;
    plat_rwlock_write(&one);
    struct hid_device_info *all = hid_enumerate(vid, pid);
    int n = 0;
    for (const struct hid_device_info *i = all; i && n < max; i = i->next) {
        if (!i->path) continue;
        int seen = 0;                           /* hidapi lists one entry for each usage of a device */
        for (int k = 0; k < n; k++) seen |= !strcmp(out[k].path, i->path);
        if (seen) continue;
        plat_hid_info_t *d = &out[n++];
        memset(d, 0, sizeof *d);
        snprintf(d->path, sizeof d->path, "%s", i->path);
        d->version = i->release_number;
        utf8_from_wide(i->serial_number, d->serial, sizeof d->serial);
        utf8_from_wide(i->product_string, d->product, sizeof d->product);
        if (!d->product[0]) snprintf(d->product, sizeof d->product, "mini GPS Reference Clock");
    }
    hid_free_enumeration(all);
    plat_rwlock_write_done(&one);
    return n;
}

int plat_hid_open(const char *path, plat_hid_t **out, uint16_t *in_len, uint16_t *feat_len)
{
    *out = NULL;
    plat_hid_t *d = calloc(1, sizeof *d);
    if (!d) return PLAT_HID_OPEN_FAILED;
    errno = 0;
    d->h = hid_open_path(path);
    if (!d->h) {
        int err = errno;
        if (access(path, R_OK | W_OK)) err = errno;     /* why, whatever hidapi did after its open() */
        free(d);
        errno = err ? err : EIO;
        return PLAT_HID_OPEN_FAILED;
    }
    unsigned char desc[HID_API_MAX_REPORT_DESCRIPTOR_SIZE];
    int n = hid_get_report_descriptor(d->h, desc, sizeof desc);
    d->lock = -1;
    d->numbered = n > 0 ? report_sizes(desc, (size_t)n, in_len, feat_len) : -1;
    if (d->numbered < 0) {
        hid_close(d->h);
        free(d);
        return PLAT_HID_CAPS_FAILED;
    }
    *out = d;
    return 0;
}

int plat_hid_own(plat_hid_t *d, const char *path)
{
    if (d->lock < 0) d->lock = open_locked(path, O_RDONLY);
    return d->lock < 0 && errno == EWOULDBLOCK ? -1 : 0;
}

void plat_hid_close(plat_hid_t *d)
{
    if (!d) return;
    if (d->lock >= 0) close(d->lock);
    hid_close(d->h);
    free(d);
}

/* Feature reports have the report ID in buf[0] on Linux too (0 for unnumbered reports): the kernel
   leaves the 0 out on the wire and puts it back when reading. */
int plat_hid_set_feature(plat_hid_t *d, const uint8_t *buf, int len, int tries)
{
    /* The device can reject a command that it accepts when sent again (see plat-win.c); every
       command sets a value, so repeating one is harmless. */
    for (int attempt = 1; ; attempt++) {
        errno = 0;
        if (hid_send_feature_report(d->h, buf, (size_t)len) >= 0) break;
        int err = errno ? errno : EIO;
        if (attempt >= tries) { errno = err; return -1; }
        plat_sleep_ms(100u * (uint32_t)attempt);
    }
    plat_sleep_ms(5);
    return 0;
}

int plat_hid_get_feature(plat_hid_t *d, uint8_t *buf, int len)
{
    errno = 0;
    if (hid_get_feature_report(d->h, buf, (size_t)len) >= 0) return 0;
    if (!errno) errno = EIO;
    return -1;
}

/* Input reports differ: Windows always puts the report ID in buf[0], hidraw leaves it out when the
   reports are not numbered. The report then goes to buf + 1, so the caller sees the Windows layout.
   Nothing stays pending: the kernel keeps the reports that come between two calls. */
int plat_hid_read(plat_hid_t *d, uint8_t *buf, int len, uint32_t ms)
{
    int skip = d->numbered ? 0 : 1;
    if (len <= skip) { errno = EINVAL; return -1; }
    errno = 0;
    int n = hid_read_timeout(d->h, buf + skip, (size_t)(len - skip), ms > 0x7FFFFFFF ? 0x7FFFFFFF : (int)ms);
    if (n > 0) {
        if (skip) buf[0] = 0;
        if (n < len - skip) memset(buf + skip + n, 0, (size_t)(len - skip - n));
        return 1;
    }
    if (!n) return 0;
    /* a signal ends the wait inside hidapi: that is Ctrl+C or a hang-up, not a lost device */
    if (errno == EINTR || (break_flag && *break_flag)) return 0;
    if (!errno) errno = ENODEV;                 /* the device was unplugged: poll() sees it, without an errno */
    return -1;
}

#endif /* LBE_NO_HID */

/* ------------------------------------------------------------------ */
/* Time                                                                 */
/* ------------------------------------------------------------------ */

#define EPOCH_1601 116444736000000000LL         /* 1601-01-01 to 1970-01-01 in 100 ns */
#define DAY_100NS  864000000000LL

static int64_t clock_100ns(clockid_t id)
{
    struct timespec t;
    clock_gettime(id, &t);
    return (int64_t)t.tv_sec * 10000000 + t.tv_nsec / 100;
}

uint64_t plat_tick64_ms(void)  { return (uint64_t)clock_100ns(CLOCK_MONOTONIC) / 10000; }
uint32_t plat_tick_ms(void)    { return (uint32_t)plat_tick64_ms(); }
int64_t  plat_mono_100ns(void) { return clock_100ns(CLOCK_MONOTONIC); }
int64_t  plat_utc_100ns(void)  { return clock_100ns(CLOCK_REALTIME) + EPOCH_1601; }

void plat_utc_tm(plat_tm_t *t)
{
    plat_100ns_to_tm(plat_utc_100ns(), t);
}

void plat_local_tm(plat_tm_t *t)
{
    struct timespec now;
    struct tm l;
    clock_gettime(CLOCK_REALTIME, &now);
    time_t s = now.tv_sec;
    if (!localtime_r(&s, &l)) { plat_utc_tm(t); return; }
    t->year = (uint16_t)(l.tm_year + 1900); t->mon = (uint16_t)(l.tm_mon + 1); t->day = (uint16_t)l.tm_mday;
    t->hour = (uint16_t)l.tm_hour; t->min = (uint16_t)l.tm_min; t->sec = (uint16_t)l.tm_sec;
    t->ms = (uint16_t)(now.tv_nsec / 1000000);
}

int plat_clock_synced(void)
{
#ifdef __linux__
    struct timex t = { 0 };
    int r = adjtimex(&t);                      /* asks only; not allowed in the service's unit (ProtectClock=): 0 then */
    return r >= 0 && r != TIME_ERROR && !(t.status & STA_UNSYNC);
#else
    return 1;                                  /* MSYS2: Windows */
#endif
}

int plat_utc_to_local(int64_t t, plat_tm_t *out)
{
    struct tm l;
    time_t s = (time_t)((t - EPOCH_1601) / 10000000);
    if (t < EPOCH_1601 || !localtime_r(&s, &l)) return 0;
    out->year = (uint16_t)(l.tm_year + 1900); out->mon = (uint16_t)(l.tm_mon + 1); out->day = (uint16_t)l.tm_mday;
    out->hour = (uint16_t)l.tm_hour; out->min = (uint16_t)l.tm_min; out->sec = (uint16_t)(l.tm_sec > 59 ? 59 : l.tm_sec);
    out->ms = (uint16_t)((t - EPOCH_1601) / 10000 % 1000);
    return 1;
}

static int leap(int y) { return (y % 4 == 0 && y % 100) || y % 400 == 0; }

/* Days from 1601-01-01, which starts a 400-year cycle, to the first of January of year y. */
static int64_t days_to_year(int64_t y)
{
    y -= 1601;
    return y * 365 + y / 4 - y / 100 + y / 400;
}

static const uint16_t month_start[13] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334, 365 };

int plat_100ns_to_tm(int64_t t, plat_tm_t *out)
{
    if (t < 0) return 0;
    int64_t days = t / DAY_100NS, ms = t % DAY_100NS / 10000;
    int64_t y = 1601 + days * 400 / 146097;                 /* the year, or one beside it */
    while (days_to_year(y + 1) <= days) y++;
    while (days_to_year(y) > days) y--;
    if (y > 30827) return 0;                                /* the last year Windows takes */
    int d = (int)(days - days_to_year(y)), m = 12;
#define START(m) (month_start[(m) - 1] + ((m) > 2 && leap((int)y)))
    while (START(m) > d) m--;
    out->year = (uint16_t)y; out->mon = (uint16_t)m; out->day = (uint16_t)(d - START(m) + 1);
    out->hour = (uint16_t)(ms / 3600000); out->min = (uint16_t)(ms / 60000 % 60);
    out->sec = (uint16_t)(ms / 1000 % 60); out->ms = (uint16_t)(ms % 1000);
#undef START
    return 1;
}

int plat_tm_to_100ns(const plat_tm_t *t, int64_t *out)
{
    if (t->year < 1601 || t->year > 30827 || t->mon < 1 || t->mon > 12 || t->day < 1 ||
        t->hour > 23 || t->min > 59 || t->sec > 59 || t->ms > 999) return 0;
    int lp = leap(t->year), start = month_start[t->mon - 1] + (t->mon > 2 && lp);
    if (t->day > month_start[t->mon] - month_start[t->mon - 1] + (t->mon == 2 && lp)) return 0;
    *out = (days_to_year(t->year) + start + t->day - 1) * DAY_100NS +
           (((int64_t)t->hour * 60 + t->min) * 60 + t->sec) * 10000000 + (int64_t)t->ms * 10000;
    return 1;
}

void plat_sleep_ms(uint32_t ms)
{
    struct timespec t = { (time_t)(ms / 1000), (long)(ms % 1000) * 1000000 };
    while (nanosleep(&t, &t) && errno == EINTR) ;
}

/* ------------------------------------------------------------------ */
/* Threads, lock and atomics                                            */
/* ------------------------------------------------------------------ */

typedef struct { plat_thread_fn fn; void *arg; } start_t;

static void *thread_main(void *p)
{
    start_t s = *(start_t *)p;
    free(p);
    s.fn(s.arg);
    return NULL;
}

int plat_thread_start(plat_thread_t *t, plat_thread_fn fn, void *arg)
{
    pthread_t id;
    *t = NULL;
    start_t *s = malloc(sizeof *s);
    if (!s) return -1;
    s->fn = fn;
    s->arg = arg;
    int err = pthread_create(&id, NULL, thread_main, s);
    if (err) { free(s); errno = err; return -1; }
    *t = (plat_thread_t)(uintptr_t)id;
    return 0;
}

/* Nothing: raising it needs a privilege on Linux. A service can be given a priority as a whole. */
void plat_thread_raise_priority(plat_thread_t t) { (void)t; }

void plat_thread_join(plat_thread_t t)   { pthread_join((pthread_t)(uintptr_t)t, NULL); }
void plat_thread_detach(plat_thread_t t) { pthread_detach((pthread_t)(uintptr_t)t); }

void plat_rwlock_write(plat_rwlock_t *l)      { pthread_rwlock_wrlock(l); }
void plat_rwlock_write_done(plat_rwlock_t *l) { pthread_rwlock_unlock(l); }
void plat_rwlock_read(plat_rwlock_t *l)       { pthread_rwlock_rdlock(l); }
void plat_rwlock_read_done(plat_rwlock_t *l)  { pthread_rwlock_unlock(l); }

long plat_atomic_xchg(volatile long *p, long v) { return __atomic_exchange_n(p, v, __ATOMIC_SEQ_CST); }
long plat_atomic_inc(volatile long *p)          { return __atomic_add_fetch(p, 1, __ATOMIC_SEQ_CST); }
long plat_atomic_dec(volatile long *p)          { return __atomic_sub_fetch(p, 1, __ATOMIC_SEQ_CST); }

/* ------------------------------------------------------------------ */
/* Sockets                                                              */
/* ------------------------------------------------------------------ */

int plat_net_init(void)
{
    signal(SIGPIPE, SIG_IGN);                   /* a client that has gone is an error code, not the end */
    return 0;
}

void plat_net_done(void) { }

static void close_keep_errno(int s)
{
    int err = errno;
    close(s);
    errno = err;
}

/* On Linux a port in use cannot be taken over by a second bind(). SO_REUSEADDR on the TCP listeners only
   allows a restart while old connections are still in TIME_WAIT; on UDP it would let two programs
   share the port, so it is left off there. */
static int bound_socket(int type, int port, int lan)
{
    int s = socket(AF_INET, type | SOCK_CLOEXEC, 0), on = 1;
    if (s < 0) return -1;
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    a.sin_addr.s_addr = htonl(lan ? INADDR_ANY : INADDR_LOOPBACK);
    if ((type == SOCK_STREAM && setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on)) ||
        bind(s, (struct sockaddr *)&a, sizeof a)) {
        close_keep_errno(s);
        return -1;
    }
    return s;
}

plat_sock_t plat_tcp_listen(int port, int lan, int backlog)
{
    int l = bound_socket(SOCK_STREAM, port, lan);
    if (l < 0) return PLAT_SOCK_INVALID;
    if (listen(l, backlog) || fcntl(l, F_SETFL, O_NONBLOCK)) {
        close_keep_errno(l);
        return PLAT_SOCK_INVALID;
    }
    return l;
}

plat_sock_t plat_tcp_accept(plat_sock_t listener, plat_addr_t *from)
{
    struct sockaddr_in a;
    socklen_t alen = sizeof a;
    memset(&a, 0, sizeof a);
    int c = accept4(listener, (struct sockaddr *)&a, &alen, SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (c < 0) return PLAT_SOCK_INVALID;
    if (from) {
        memcpy(from->ip, &a.sin_addr, 4);
        from->port = ntohs(a.sin_port);
    }
    return c;
}

plat_sock_t plat_udp_open(int port, int lan)
{
    return bound_socket(SOCK_DGRAM, port, lan);
}

int plat_sock_recv(plat_sock_t s, void *buf, int len)       { return (int)recv(s, buf, (size_t)len, 0); }
int plat_sock_send(plat_sock_t s, const void *buf, int len) { return (int)send(s, buf, (size_t)len, MSG_NOSIGNAL); }

int plat_sock_recvfrom(plat_sock_t s, void *buf, int len, plat_addr_t *from)
{
    struct sockaddr_in a;
    socklen_t size = sizeof a;
    memset(&a, 0, sizeof a);
    /* not blocking: poll() may report a packet that is then dropped for a bad checksum */
    int n = (int)recvfrom(s, buf, (size_t)len, MSG_DONTWAIT, (struct sockaddr *)&a, &size);
    memcpy(from->ip, &a.sin_addr, 4);
    from->port = ntohs(a.sin_port);
    return n;
}

int plat_sock_sendto(plat_sock_t s, const void *buf, int len, const plat_addr_t *to)
{
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons(to->port);
    memcpy(&a.sin_addr, to->ip, 4);
    return (int)sendto(s, buf, (size_t)len, MSG_NOSIGNAL, (struct sockaddr *)&a, sizeof a);
}

int plat_sock_wait(plat_sock_t s, int ms)
{
    struct pollfd p = { s, POLLIN, 0 };
    return poll(&p, 1, ms);
}

int plat_resolve(const char *host, uint8_t ip[4])
{
    struct addrinfo want, *a = NULL;
    memset(&want, 0, sizeof want);
    want.ai_family = AF_INET;
    want.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(host, NULL, &want, &a) || !a) return -1;
    struct sockaddr_in in;
    memcpy(&in, a->ai_addr, sizeof in);
    memcpy(ip, &in.sin_addr, 4);
    freeaddrinfo(a);
    return 0;
}

int  plat_sock_error(void)                  { return errno; }
int  plat_sock_would_block(void)            { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR; }
void plat_sock_shutdown_send(plat_sock_t s) { shutdown(s, SHUT_WR); }
void plat_sock_close(plat_sock_t s)         { close(s); }

void plat_lan_addresses(char *t, size_t n)
{
    struct ifaddrs *all, *i;
    size_t at = 0;
    if (!n) return;
    *t = 0;
    if (getifaddrs(&all)) return;
    for (i = all; i; i = i->ifa_next) {
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || !(i->ifa_flags & IFF_UP)) continue;
        struct sockaddr_in a;
        char ip[INET_ADDRSTRLEN];
        memcpy(&a, i->ifa_addr, sizeof a);
        if (!inet_ntop(AF_INET, &a.sin_addr, ip, sizeof ip)) continue;
        if (!strncmp(ip, "127.", 4) || !strncmp(ip, "169.254.", 8)) continue;
        if (at + strlen(ip) + 2 > n) break;
        at += (size_t)snprintf(t + at, n - at, "%s%s", at ? " " : "", ip);
    }
    freeifaddrs(all);
}

/* ------------------------------------------------------------------ */
/* Local control channel: a Unix stream socket                          */
/* ------------------------------------------------------------------ */

#define CTL_SYSTEM_DIR "/run/lbe-mini-gpsdo-control"      /* made by systemd (RuntimeDirectory=) */

struct plat_ctl  { int fd, lock, system; char path[sizeof ((struct sockaddr_un *)0)->sun_path]; };
struct plat_conn { int fd; };

/* 1 when d is a folder of this user that nobody else can write to. */
static int private_dir(const char *d)
{
    struct stat s;
    return d && *d == '/' && !stat(d, &s) && S_ISDIR(s.st_mode) && s.st_uid == geteuid() && !(s.st_mode & 022);
}

/* The socket's path; 0 when there is no folder for it, or the path is too long (errno ENAMETOOLONG). No fall-back to /tmp: anybody can put a socket there. */
static int ctl_path(char *t, size_t n, int sim, int system)
{
    char tail[24] = "";
    if (sim) { strcpy(tail, "-sim"); plat_sim_channel(tail + 4, sizeof tail - 4); }
    int k;
    if (system) k = snprintf(t, n, CTL_SYSTEM_DIR "/control%s.sock", tail);
    else {
        const char *d = getenv("XDG_RUNTIME_DIR");
        char run[40];
        snprintf(run, sizeof run, "/run/user/%lu", (unsigned long)geteuid());
        if (!private_dir(d)) d = run;
        if (!private_dir(d)) { errno = ENOENT; return 0; }
        k = snprintf(t, n, "%s/lbe-mini-gpsdo-control%s.sock", d, tail);
    }
    if (k > 0 && k < (int)n) return 1;
    errno = ENAMETOOLONG;
    return 0;
}

static int peer_uid(int fd, uid_t *uid)
{
    struct ucred u;
    socklen_t n = sizeof u;
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &u, &n)) return -1;
    *uid = u.uid;
    return 0;
}

static volatile long *give_up;
void plat_ctl_give_up_on(volatile long *flag) { give_up = flag; }

/* A connected socket, or -1 with errno: ECONNREFUSED = the socket file is there, but nobody listens. */
static int ctl_dial(const char *path)
{
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    struct timeval tv = { 0, 200000 };           /* limits connect() to a service that does not accept: 15 times */
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    snprintf(a.sun_path, sizeof a.sun_path, "%s", path);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    for (int tries = 15; connect(fd, (struct sockaddr *)&a, sizeof a); ) {
        int err = errno;
        if (err == EAGAIN && --tries && !(give_up && *give_up)) continue;
        close(fd);
        errno = err;
        return -1;
    }
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    return fd;
}

int plat_ctl_listen(plat_ctl_t **out, int sim, int system)
{
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    int rc = PLAT_CTL_FAILED, err;
    plat_ctl_t *c = calloc(1, sizeof *c);
    *out = NULL;
    if (!c) return rc;
    c->fd = c->lock = -1;
    c->system = system;
    if (!ctl_path(c->path, sizeof c->path, sim, system)) { int e = errno; free(c); errno = e; return e == ENAMETOOLONG ? PLAT_CTL_FAILED : PLAT_CTL_NO_DIR; }

    /* The lock is held as long as the service runs, so two that start together cannot both take over a
       left-over socket. The lock file stays; removing it would open that gap again. */
    char lock[sizeof c->path + 8];
    snprintf(lock, sizeof lock, "%s.lock", c->path);
    c->lock = open(lock, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (c->lock < 0) goto fail;
    if (flock(c->lock, LOCK_EX | LOCK_NB)) { if (errno == EWOULDBLOCK) rc = PLAT_CTL_BUSY; goto fail; }

    struct stat s;
    if (!lstat(c->path, &s)) {                   /* removed only if it is a socket and nobody answers on it */
        if (!S_ISSOCK(s.st_mode)) { errno = EEXIST; goto fail; }
        int probe = ctl_dial(c->path);
        if (probe >= 0) { close(probe); errno = EADDRINUSE; rc = PLAT_CTL_BUSY; goto fail; }
        if (errno != ECONNREFUSED) goto fail;
        if (unlink(c->path)) goto fail;
    }
    c->fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (c->fd < 0) goto fail;
    snprintf(a.sun_path, sizeof a.sun_path, "%s", c->path);
    /* nobody can connect before listen(), so the mode is right in time; umask() would change other threads' files */
    if (bind(c->fd, (struct sockaddr *)&a, sizeof a)) { close(c->fd); c->fd = -1; goto fail; }
    if (chmod(c->path, system ? 0660 : 0600) || listen(c->fd, 8)) goto fail;
    *out = c;
    return 0;
fail:
    err = errno;
    plat_ctl_close(c);
    errno = err;
    return rc;
}

void plat_ctl_name(const plat_ctl_t *c, char *t, size_t n)
{
    snprintf(t, n, "%s", c->path);
}

static plat_conn_t *conn_new(int fd)
{
    plat_conn_t *k = calloc(1, sizeof *k);
    if (k) k->fd = fd;
    else close(fd);
    return k;
}

plat_conn_t *plat_ctl_accept(plat_ctl_t *c)
{
    int fd = accept4(c->fd, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
    uid_t u;
    if (fd < 0) return NULL;
    /* the user's own service: this user and root; the system service: whoever its group lets in (mode 0660) */
    if (peer_uid(fd, &u) || (!c->system && u != geteuid() && u != 0)) { close(fd); return NULL; }
    return conn_new(fd);
}

void plat_ctl_close(plat_ctl_t *c)
{
    if (!c) return;
    if (c->fd >= 0) { unlink(c->path); close(c->fd); }         /* ours: the lock is still held */
    if (c->lock >= 0) close(c->lock);
    free(c);
}

int plat_ctl_connect(plat_conn_t **out, int sim)
{
    int rc = 0, why = 0;
    *out = NULL;
    for (int system = 0; system < 2; system++) {
        char path[sizeof ((struct sockaddr_un *)0)->sun_path];
        struct stat s;
        uid_t u, want = geteuid();
        if (!ctl_path(path, sizeof path, sim, system) || lstat(path, &s)) {
            if (system && errno == EACCES) { rc = -2; why = EACCES; }           /* there, but this user is not in its group */
            continue;
        }
        int fd = ctl_dial(path);
        if (fd < 0) { if (errno != ECONNREFUSED && errno != ENOENT) { rc = system && errno == EACCES ? -2 : -1; why = errno; } continue; }
        if (system) want = stat(CTL_SYSTEM_DIR, &s) ? 0 : s.st_uid;
        if (peer_uid(fd, &u) || (u != want && u != 0)) { close(fd); errno = EPERM; return -1; }
        return (*out = conn_new(fd)) ? 1 : -1;
    }
    if (rc) errno = why;
    return rc;
}

int plat_conn_recv(plat_conn_t *c, void *buf, int len, uint32_t ms)
{
    struct pollfd p = { c->fd, POLLIN, 0 };
    int r = poll(&p, 1, (int)ms);
    if (!r || (r < 0 && errno == EINTR)) return 0;
    if (r < 0) return -1;
    ssize_t n = recv(c->fd, buf, (size_t)len, 0);
    if (n > 0) return (int)n;
    return n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) ? 0 : -1;
}

int plat_conn_send(plat_conn_t *c, const void *buf, int len, uint32_t ms)
{
    const char *p = buf;
    uint64_t end = plat_tick64_ms() + ms;
    while (len > 0) {
        ssize_t n = send(c->fd, p, (size_t)len, MSG_NOSIGNAL);
        if (n > 0) { p += n; len -= (int)n; continue; }
        if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) return -1;
        uint64_t now = plat_tick64_ms();
        if (now >= end) return -1;
        struct pollfd w = { c->fd, POLLOUT, 0 };
        poll(&w, 1, (int)(end - now));
    }
    return 0;
}

void plat_conn_close(plat_conn_t *c)
{
    if (!c) return;
    close(c->fd);
    free(c);
}

/* What chrony's SOCK driver reads, one datagram per sample. Compared on 2026-12-22 with chrony's
   refclock_sock.c (master): same fields, magic and sign; tried with chronyd on Raspberry Pi OS. chrony drops a datagram of another size or without the magic. */
struct sock_sample {
    struct timeval tv;                           /* system time of the sample */
    double offset;                               /* true time minus system time, s */
    int pulse;                                   /* 0: whole time, not only a second pulse */
    int leap;                                    /* 0 normal, 1 insert, 2 delete a second (NAV-TIMELS) */
    int _pad;
    int magic;                                   /* 0x534f434b, "SOCK" */
};
_Static_assert(sizeof(long) != 8 || sizeof(struct sock_sample) == 40, "chrony's struct has 40 bytes on 64-bit systems");

int plat_refclock_send(const char *path, int64_t utc, double offset, int leap)
{
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    struct sock_sample s;
    int64_t us = (utc - 116444736000000000LL) / 10;           /* since 1970 */
    if (strlen(path) >= sizeof a.sun_path) { errno = ENAMETOOLONG; return -1; }
    snprintf(a.sun_path, sizeof a.sun_path, "%s", path);
    memset(&s, 0, sizeof s);
    s.tv.tv_sec = (time_t)(us / 1000000);
    s.tv.tv_usec = (suseconds_t)(us % 1000000);
    s.offset = offset;
    s.leap = leap;
    s.magic = 0x534f434b;
    int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) return -1;
    /* a socket per sample: chrony makes a new one when it restarts */
    ssize_t n = sendto(fd, &s, sizeof s, MSG_NOSIGNAL, (struct sockaddr *)&a, sizeof a);
    int err = errno;
    close(fd);
    errno = err;
    return n == (ssize_t)sizeof s ? 0 : -1;
}

/* ------------------------------------------------------------------ */
/* Console                                                              */
/* ------------------------------------------------------------------ */

static void on_signal(int sig)
{
    (void)sig;
    if (break_flag) *break_flag = 1;
}

/* SIGINT is Ctrl+C, SIGTERM a service being stopped, SIGHUP a dropped SSH session. A signal that was
   already ignored at the start stays so: that is how nohup, and a script's "&", keep a program running. */
void plat_console_on_break(volatile long *flag)
{
    static const int sigs[3] = { SIGINT, SIGTERM, SIGHUP };
    break_flag = flag;
    signal(SIGPIPE, SIG_IGN);                   /* a closed pipe is found by plat_stdout_pipe_gone() */
    for (int i = 0; i < 3; i++) {
        struct sigaction old, act;
        if (sigs[i] != SIGTERM && !sigaction(sigs[i], NULL, &old) && old.sa_handler == SIG_IGN) continue;
        memset(&act, 0, sizeof act);
        act.sa_handler = on_signal;
        act.sa_flags = SA_RESTART;              /* a log row being written is not cut short */
        sigemptyset(&act.sa_mask);
        sigaction(sigs[i], &act, NULL);
    }
}

/* ssh without a terminal may give a socket pair instead of a pipe. */
int plat_stdout_is_pipe(void)
{
    struct stat s;
    return !fstat(STDOUT_FILENO, &s) && (S_ISFIFO(s.st_mode) || S_ISSOCK(s.st_mode));
}

int plat_stdout_pipe_gone(void)
{
    struct pollfd p = { STDOUT_FILENO, 0, 0 };         /* POLLERR comes unasked: no reader is left */
    return poll(&p, 1, 0) > 0 && (p.revents & (POLLERR | POLLHUP | POLLNVAL));
}

int plat_stdin_is_terminal(void) { return isatty(STDIN_FILENO); }

int plat_file_is_chardev(FILE *f)
{
    struct stat s;
    return !fstat(fileno(f), &s) && S_ISCHR(s.st_mode);
}

void plat_console_utf8(void) { }                /* Linux terminals use UTF-8 */

void plat_beep_warning(void)
{
    if (isatty(STDERR_FILENO) && write(STDERR_FILENO, "\a", 1) < 0) return;
}

/* ---- Full-screen terminal ---- */

static struct termios term_saved;
static int term_raw;
static volatile long *resize_flag;

void plat_term_close(void)
{
    if (!term_raw) return;
    term_raw = 0;
    tcsetattr(STDIN_FILENO, TCSADRAIN, &term_saved);
}

int plat_term_open(void)
{
    static int registered;
    struct termios t;
    if (term_raw) return 0;
    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO) || tcgetattr(STDIN_FILENO, &term_saved)) return -1;
    t = term_saved;
    t.c_iflag &= ~(tcflag_t)(BRKINT | ICRNL | INPCK | ISTRIP | IXON | INLCR | IGNCR);
    t.c_lflag &= ~(tcflag_t)(ECHO | ICANON | IEXTEN | ISIG);
    t.c_cflag |= CS8;
    t.c_cc[VMIN] = 0;
    t.c_cc[VTIME] = 0;
    if (tcsetattr(STDIN_FILENO, TCSADRAIN, &t)) return -1;
    term_raw = 1;
    if (!registered) { registered = 1; atexit(plat_term_close); }
    return 0;
}

int plat_term_size(int *cols, int *rows)
{
    struct winsize w;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &w) || !w.ws_col || !w.ws_row) return 0;
    *cols = w.ws_col;
    *rows = w.ws_row;
    return 1;
}

static void on_winch(int sig) { (void)sig; if (resize_flag) *resize_flag = 1; }

void plat_term_on_resize(volatile long *flag)
{
    struct sigaction act;
    resize_flag = flag;
    memset(&act, 0, sizeof act);
    act.sa_handler = on_winch;
    act.sa_flags = SA_RESTART;
    sigemptyset(&act.sa_mask);
    sigaction(SIGWINCH, &act, NULL);
}

int plat_term_read(char *buf, int n, uint32_t ms)
{
    struct pollfd p = { STDIN_FILENO, POLLIN, 0 };
    int r = poll(&p, 1, (int)ms);
    if (r < 0) return errno == EINTR ? 0 : -1;
    if (!r) return 0;
    if (!(p.revents & POLLIN)) return -1;          /* hung up */
    ssize_t k = read(STDIN_FILENO, buf, (size_t)n);
    if (k < 0) return errno == EINTR || errno == EAGAIN ? 0 : -1;
    return k ? (int)k : -1;                        /* end of input: the terminal is gone */
}

int plat_term_write(const char *buf, int n)
{
    while (n > 0) {
        ssize_t k = write(STDOUT_FILENO, buf, (size_t)n);
        if (k < 0 && errno == EINTR) continue;
        if (k < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {   /* a terminal shared in non-blocking mode */
            struct pollfd p = { STDOUT_FILENO, POLLOUT, 0 };
            int r = poll(&p, 1, 2000);
            if ((r > 0 && (p.revents & POLLOUT)) || (r < 0 && errno == EINTR)) continue;
            return -1;
        }
        if (k <= 0) return -1;
        buf += k;
        n -= (int)k;
    }
    return 0;
}

/* The locale's character set, as setlocale(LC_CTYPE, "") would pick it: LC_ALL, then LC_CTYPE, then LANG. */
int plat_term_utf8(void)
{
    const char *v = getenv("LC_ALL");
    if (!v || !*v) v = getenv("LC_CTYPE");
    if (!v || !*v) v = getenv("LANG");
    return v && (strcasestr(v, "UTF-8") || strcasestr(v, "UTF8"));
}

/* ------------------------------------------------------------------ */
/* Alert actions: syslog, a command, a webhook                          */
/* ------------------------------------------------------------------ */

int plat_event_log(const char *source, int raised, const char *line)
{
    static char ident[64];                      /* openlog() keeps the pointer */
    if (!ident[0]) {
        snprintf(ident, sizeof ident, "%s", source);
        openlog(ident, LOG_PID, LOG_USER);
    }
    syslog(raised ? LOG_WARNING : LOG_INFO, "%s", line);
    return 0;
}

/* The grandchild: a session of its own, so a Ctrl+C or a dropped SSH session here does not end it, no
   input or output, no open files of this program and the usual signal actions. Runs between fork() and
   exec() of a program with threads, so only async-signal-safe calls are used. */
static void alert_child(const char *command, char **env)
{
    char *const argv[] = { (char *)"sh", (char *)"-c", (char *)command, NULL };
    static const int sigs[4] = { SIGINT, SIGTERM, SIGHUP, SIGPIPE };
    sigset_t none;
    setsid();
    int fd = open("/dev/null", O_RDWR);
    for (int i = 0; fd >= 0 && i < 3; i++) dup2(fd, i);
#if defined(__linux__) && defined(__GLIBC__) && (__GLIBC__ > 2 || __GLIBC_MINOR__ >= 34)
    if (close_range(3, ~0u, 0))
#endif
        for (int i = 3; i < 1024; i++) close(i);
    for (int i = 0; i < 4; i++) signal(sigs[i], SIG_DFL);
    sigemptyset(&none);
    sigprocmask(SIG_SETMASK, &none, NULL);
    execve("/bin/sh", argv, env);
    _exit(127);
}

/* Two forks: the child ends at once and is waited for here, so the command never becomes a zombie. */
int plat_run_alert(const char *command, int raised, const char *line)
{
    size_t n = 0, k = 0;
    while (environ[n]) n++;
    char **env = malloc((n + 3) * sizeof *env), *alert = malloc(strlen(line) + 16);
    int rc = -1;
    if (env && alert) {
        sprintf(alert, "GPSDO_ALERT=%s", line);
        for (size_t i = 0; i < n; i++)
            if (strncmp(environ[i], "GPSDO_ALERT=", 12) && strncmp(environ[i], "GPSDO_RAISED=", 13)) env[k++] = environ[i];
        env[k++] = alert;
        env[k++] = (char *)(raised ? "GPSDO_RAISED=1" : "GPSDO_RAISED=0");
        env[k] = NULL;
        pid_t p = fork();
        if (!p) {
            pid_t q = fork();
            if (!q) alert_child(command, env);
            _exit(q < 0);
        }
        int st = 1;
        if (p > 0) {
            while (waitpid(p, &st, 0) < 0) if (errno != EINTR) { st = 1; break; }
            if (!st) rc = 0;
        }
    }
    free(alert);
    free(env);
    return rc;
}

int plat_run_capture(const char *const *argv, char *out, size_t n, uint32_t timeout_ms)
{
    static const int sigs[4] = { SIGINT, SIGTERM, SIGHUP, SIGPIPE };
    int text[2], bad[2], err = 0, st = 0, late = 0;
    size_t at = 0;
    if (!n) { errno = EINVAL; return -1; }
    *out = 0;
    if (pipe2(text, O_CLOEXEC)) return -1;
    if (pipe2(bad, O_CLOEXEC)) { err = errno; close(text[0]); close(text[1]); errno = err; return -1; }
    uint64_t end = plat_tick64_ms() + timeout_ms;
    pid_t p = fork();
    if (!p) {                                               /* only async-signal-safe calls, as in alert_child() */
        sigset_t none;
        int nul = open("/dev/null", O_RDWR);
        dup2(nul, 0);
        dup2(text[1], 1);
        dup2(nul, 2);
        for (int i = 3; i < 1024; i++) if (i != bad[1]) close(i);
        for (int i = 0; i < 4; i++) signal(sigs[i], SIG_DFL);
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, NULL);
        execvp(argv[0], (char *const *)argv);
        err = errno;
        if (write(bad[1], &err, sizeof err) < 0) _exit(126);
        _exit(127);
    }
    err = errno;
    close(text[1]);
    close(bad[1]);
    if (p < 0) { close(text[0]); close(bad[0]); errno = err; return -1; }
    for (;;) {                                              /* reads to the end, or a full pipe would stop the program */
        char rest[4096];
        uint64_t now = plat_tick64_ms();
        struct pollfd w = { text[0], POLLIN, 0 };
        if (now >= end) { late = 1; break; }
        int r = poll(&w, 1, (int)(end - now));
        if (r <= 0) { if (r < 0 && errno != EINTR) break; continue; }
        ssize_t k = at < n - 1 ? read(text[0], out + at, n - 1 - at) : read(text[0], rest, sizeof rest);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) break;
        if (at < n - 1) at += (size_t)k;
    }
    out[at] = 0;
    while (!late && waitpid(p, &st, WNOHANG) == 0) {        /* its output has ended, so it does too, or soon */
        if (plat_tick64_ms() >= end) late = 1;
        else plat_sleep_ms(2);
    }
    if (late) { kill(p, SIGKILL); while (waitpid(p, &st, 0) < 0 && errno == EINTR) ; }
    ssize_t k = read(bad[0], &err, sizeof err);
    close(text[0]);
    close(bad[0]);
    if (k == (ssize_t)sizeof err) { errno = err; return -1; }
    return late ? -2 : WIFEXITED(st) ? WEXITSTATUS(st) : 128;
}

int plat_http_url_ok(const char *url)
{
    const char *h = !strncasecmp(url, "http://", 7) ? url + 7 : !strncasecmp(url, "https://", 8) ? url + 8 : NULL;
    if (!h) return 0;
    for (const unsigned char *p = (const unsigned char *)url; *p; p++) if (*p <= ' ' || *p == 127) return 0;
    size_t len = strcspn(h, "/?#");
    for (size_t i = 0; i < len; i++) if (h[i] == '@') { h += i + 1; len -= i + 1; i = (size_t)-1; }
    size_t host = 0;
    if (*h == '[') {                                        /* [IPv6] */
        while (host < len && h[host] != ']') host++;
        if (host < 2 || host == len) return 0;
        host++;
    } else while (host < len && h[host] != ':') host++;
    if (!host) return 0;
    if (host == len) return 1;
    if (h[host] != ':') return 0;
    long port = 0;
    for (size_t i = host + 1; i < len; i++) {
        if (h[i] < '0' || h[i] > '9' || (port = port * 10 + h[i] - '0') > 65535) return 0;
    }
    return port > 0 || host + 1 == len;
}

#ifdef LBE_NO_CURL

int plat_http_post(const char *url, const char *type, const char *const *headers, const char *body, const char *agent,
                   char *err, size_t errn)
{
    (void)url; (void)type; (void)headers; (void)body; (void)agent;
    snprintf(err, errn, "not sent: this program was built without webhook support (LBE_NO_CURL)");
    return -1;
}

#else

static void curl_start(void) { curl_global_init(CURL_GLOBAL_DEFAULT); }

static size_t drop_body(char *p, size_t size, size_t n, void *ctx)
{
    (void)p; (void)ctx;
    return size * n;
}

/* One more header line; NULL = it has a control character in it, or no memory. */
static struct curl_slist *header_add(struct curl_slist *h, const char *name, const char *value)
{
    char t[512];
    if (snprintf(t, sizeof t, "%s%s", name, value) >= (int)sizeof t) return NULL;
    for (const unsigned char *p = (const unsigned char *)t; *p; p++) if (*p < ' ' || *p == 127) return NULL;
    return curl_slist_append(h, t);
}

/* 3 s to connect, 3 s without any data, 12 s in all: the limits of the Windows version. */
int plat_http_post(const char *url, const char *type, const char *const *headers, const char *body, const char *agent,
                   char *err, size_t errn)
{
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    if (!plat_http_url_ok(url)) {
        snprintf(err, errn, "not an http:// or https:// address");
        return -1;
    }
    pthread_once(&once, curl_start);
    CURL *c = curl_easy_init();
    struct curl_slist *h = c ? header_add(NULL, "Content-Type: ", type) : NULL, *more = h;
    int code = -1;
    for (int i = 0; more && headers && headers[i]; i++) if ((more = header_add(h, headers[i], ""))) h = more;
    if (more) {
        long v = 0;
        curl_easy_setopt(c, CURLOPT_URL, url);
#if LIBCURL_VERSION_NUM >= 0x075500
        curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "http,https");
#else
        curl_easy_setopt(c, CURLOPT_PROTOCOLS, (long)(CURLPROTO_HTTP | CURLPROTO_HTTPS));
#endif
        curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 0L);
        curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);          /* called from a thread */
        curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT_MS, 3000L);
        curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 1L);
        curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 3L);
        curl_easy_setopt(c, CURLOPT_TIMEOUT_MS, 12000L);
        curl_easy_setopt(c, CURLOPT_USERAGENT, agent);
        curl_easy_setopt(c, CURLOPT_HTTPHEADER, h);
        curl_easy_setopt(c, CURLOPT_POSTFIELDS, body);
        curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, drop_body);
        CURLcode r = curl_easy_perform(c);
        /* a status that came before the answer broke off still counts, as on Windows */
        if (!curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &v) && v >= 200) code = (int)v;
        else snprintf(err, errn, "no answer (%s)", curl_easy_strerror(r));
    } else snprintf(err, errn, "a header has a control character in it or is too long, or out of memory");
    curl_slist_free_all(h);
    if (c) curl_easy_cleanup(c);
    return code;
}

#endif /* LBE_NO_CURL */

int plat_http_post_json(const char *url, const char *json, const char *agent, char *err, size_t errn)
{
    return plat_http_post(url, "application/json", NULL, json, agent, err, errn);
}

/* ------------------------------------------------------------------ */
/* Diagnostics and files                                                */
/* ------------------------------------------------------------------ */

/* "Linux 6.12.47+rpt-rpi-2712 aarch64, Raspberry Pi 5 Model B Rev 1.0" */
void plat_os_version(char *t, size_t n)
{
    struct utsname u;
    char model[96] = "";
    if (uname(&u)) { snprintf(t, n, "Linux (version unknown)"); return; }
    FILE *f = fopen("/proc/device-tree/model", "re");
    if (f) {
        size_t k = fread(model, 1, sizeof model - 1, f);    /* ends with a zero byte, no line feed */
        model[k] = 0;
        model[strcspn(model, "\r\n")] = 0;
        fclose(f);
    }
    snprintf(t, n, "%s %s %s%s%s", u.sysname, u.release, u.machine, model[0] ? ", " : "", model);
}

/* XDG_RUNTIME_DIR (private to the user, set by the login session), else TMPDIR, else /tmp. */
const char *plat_sim_channel(char *t, size_t n)
{
    const char *e = getenv("GPSDO_SIM_CHANNEL");
    size_t k = 0;
    *t = 0;
    if (!e || !*e || n < 18) return t;
    t[k++] = '-';
    for (; *e && k < 17; e++)
        if ((*e >= '0' && *e <= '9') || (*e >= 'a' && *e <= 'z') || (*e >= 'A' && *e <= 'Z')) t[k++] = *e;
    t[k > 1 ? k : 0] = 0;
    return t;
}

int plat_data_dir(char *t, size_t n, int system)
{
    const char *d = getenv(system ? "STATE_DIRECTORY" : "XDG_DATA_HOME"), *home = getenv("HOME");
    int k;
    if (system) k = snprintf(t, n, "%.*s", d && *d == '/' ? (int)strcspn(d, ":") : 1000, d && *d == '/' ? d : "/var/lib/lbe-mini-gpsdo-control");
    else if (d && *d == '/') k = snprintf(t, n, "%s/lbe-mini-gpsdo-control", d);
    else if (home && *home == '/') k = snprintf(t, n, "%s/.local/share/lbe-mini-gpsdo-control", home);
    else return 0;
    return k < (int)n;
}

size_t plat_temp_dir(char *p, size_t n)
{
    const char *try[3] = { getenv("XDG_RUNTIME_DIR"), getenv("TMPDIR"), "/tmp" };
    for (int i = 0; i < 3; i++) {
        const char *d = try[i];
        size_t len = d ? strlen(d) : 0;
        if (!len || *d != '/' || len + 2 > n || access(d, W_OK | X_OK)) continue;
        int k = snprintf(p, n, "%s%s", d, d[len - 1] == '/' ? "" : "/");
        return (size_t)k;
    }
    if (n) *p = 0;
    return 0;
}

FILE *plat_fopen(const char *path, const char *mode)
{
    if (*mode != 'w') return fopen(path, mode);
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0640);
    FILE *f = fd < 0 ? NULL : fdopen(fd, mode);
    if (!f && fd >= 0) close(fd);
    return f;
}

int plat_make_dirs(const char *path)
{
    char t[1200];
    struct stat s;
    mode_t mode = 0700;                                /* the group may look where it may look one above, and nobody else */
    if (!*path || strlen(path) >= sizeof t) { errno = *path ? ENAMETOOLONG : ENOENT; return -1; }
    strcpy(t, path);
    for (char *p = t + 1; ; p++) {
        if (*p && *p != '/') continue;
        char c = *p;
        *p = 0;
        if (!stat(t, &s)) mode = 0700 | (s.st_mode & 0007 ? 0 : s.st_mode & 0050);
        else if (mkdir(t, mode) && errno != EEXIST) return -1;
        *p = c;
        if (!c) break;
    }
    if (stat(t, &s)) return -1;
    if (S_ISDIR(s.st_mode)) return 0;
    errno = ENOTDIR;
    return -1;
}

int plat_file_sync(FILE *f)                                { return fflush(f) || fsync(fileno(f)) ? -1 : 0; }
int plat_file_replace(const char *from, const char *to)    { return rename(from, to); }
int plat_file_there(const char *path)                      { struct stat a; return !lstat(path, &a) || errno == EACCES; }
int plat_is_root(void)                                     { return geteuid() == 0; }

/* Root writes into the folder of the service's account, which may put anything there: so nothing that exists is opened or followed. */
int plat_write_private(const char *path, const char *text)
{
    char tmp[1300], dir[1300], *e;
    struct stat a;
    size_t n = strlen(text);
    if (snprintf(tmp, sizeof tmp, "%s.new", path) >= (int)sizeof tmp) { errno = ENAMETOOLONG; return -1; }
    snprintf(dir, sizeof dir, "%s", path);
    if ((e = strrchr(dir, '/'))) e[e == dir] = 0; else strcpy(dir, ".");
    if (stat(dir, &a) || (unlink(tmp) && errno != ENOENT)) return -1;
    int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return -1;
    int bad = write(fd, text, n) != (ssize_t)n || (geteuid() == 0 && fchown(fd, a.st_uid, a.st_gid)) || fsync(fd);
    int err = errno;
    close(fd);
    if (!bad && !rename(tmp, path)) return 0;
    if (!bad) err = errno;
    unlink(tmp);
    errno = err;
    return -1;
}

int plat_boot(char *id, size_t n, double *up_s)
{
    char t[64] = "";
    FILE *f = fopen("/proc/sys/kernel/random/boot_id", "re");
    int ok = f && fgets(t, sizeof t, f);
    if (f) fclose(f);
    t[strcspn(t, " \r\n")] = 0;
    if (!ok || !*t || strlen(t) >= n || !(f = fopen("/proc/uptime", "re"))) return 0;
    ok = fscanf(f, "%lf", up_s) == 1;
    fclose(f);
    if (ok) snprintf(id, n, "%s", t);
    return ok;
}

/* The chip's reset register, as the boot loader found it: bit 12 is set by the power, the low ones by a reset of the chip itself
   (a reboot, a watchdog), which leaves bit 12 as it is. */
int plat_boot_by_power(void)
{
    unsigned char b[4];
    FILE *f = fopen("/proc/device-tree/chosen/bootloader/rsts", "rbe");
    if (!f) return -1;
    size_t k = fread(b, 1, 4, f);
    fclose(f);
    if (k != 4) return -1;
    unsigned v = (unsigned)b[2] << 8 | b[3];
    return (v & 0x1000) && !(v & 0x777);
}

int plat_supply_low(void)
{
    static char path[80];                              /* one thread asks */
    static int looked;
    char t[32];
    FILE *f;
    for (int i = 0; !looked && i < 16; i++) {
        snprintf(path, sizeof path, "/sys/class/hwmon/hwmon%d/name", i);
        if (!(f = fopen(path, "re"))) { *path = 0; continue; }
        int got = fgets(t, sizeof t, f) && !strncmp(t, "rpi_volt", 8);
        fclose(f);
        *path = 0;
        if (got) { snprintf(path, sizeof path, "/sys/class/hwmon/hwmon%d/in0_lcrit_alarm", i); break; }
    }
    looked = 1;
    if (!*path || !(f = fopen(path, "re"))) return -1;
    int v = fgets(t, sizeof t, f) ? *t == '1' : -1;
    fclose(f);
    return v;
}

int plat_random(void *p, size_t n)
{
    for (char *b = p; n; ) {
        ssize_t k = getrandom(b, n, 0);
        if (k < 0 && errno != EINTR) return -1;
        if (k > 0) { b += k; n -= (size_t)k; }
    }
    return 0;
}

int plat_ask_secret(const char *prompt, char *t, size_t n)
{
    struct termios was, now;
    int tty = !tcgetattr(0, &was);
    if (tty) {
        fputs(prompt, stderr);
        now = was;
        now.c_lflag &= ~(tcflag_t)ECHO;
        tcsetattr(0, TCSAFLUSH, &now);
    }
    char *r = fgets(t, (int)n, stdin);
    if (tty) { tcsetattr(0, TCSAFLUSH, &was); fputc('\n', stderr); }
    if (r) t[strcspn(t, "\r\n")] = 0;
    return r ? 0 : -1;
}
int plat_file_remove(const char *path)                     { return unlink(path); }

int plat_dir_list(const char *dir, void (*found)(void *ctx, const char *name, int64_t size, int64_t utc), void *ctx)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    struct stat a;
    int n = 0;
    if (!d) return -1;
    while ((e = readdir(d)))
        if (!fstatat(dirfd(d), e->d_name, &a, AT_SYMLINK_NOFOLLOW) && S_ISREG(a.st_mode)) { found(ctx, e->d_name, a.st_size, a.st_mtime); n++; }
    closedir(d);
    return n;
}

int plat_file_append(const char *path, const char *older, long long max, const char *head, const char *text)
{
    for (int again = 0; again < 5; again++) {
        int fd = open(path, O_RDWR | O_CREAT | O_APPEND | O_CLOEXEC | O_NOFOLLOW, 0640), mine = 0;
        struct stat a, b;
        if (fd < 0) return -1;
        for (int i = 0; i < 100 && !(mine = !flock(fd, LOCK_EX | LOCK_NB)) && (errno == EWOULDBLOCK || errno == EINTR); i++)
            plat_sleep_ms(20);
        if (fstat(fd, &a) || !S_ISREG(a.st_mode)) { int e = errno; close(fd); errno = e ? e : EINVAL; return -1; }
        /* renamed by another program between the opening and the lock: begin again with the new one */
        if (stat(path, &b) || a.st_ino != b.st_ino || a.st_dev != b.st_dev) { close(fd); continue; }
        if (mine && a.st_size > max && again < 4 && !rename(path, older)) { close(fd); continue; }
        char last = '\n';
        if (a.st_size && pread(fd, &last, 1, a.st_size - 1) != 1) last = '\n';
        size_t n = strlen(head) + strlen(text) + 2;
        char *t = malloc(n);
        int k = t ? snprintf(t, n, "%s%s%s", a.st_size ? "" : head, last == '\n' ? "" : "\n", text) : 0;
        int ok = t && write(fd, t, (size_t)k) == k, e = errno;
        free(t);
        close(fd);                                            /* and the lock with it */
        errno = e;
        return ok ? 0 : -1;
    }
    errno = EBUSY;
    return -1;
}

int plat_dir_lock(const char *dir, void **lock)
{
    char p[1200];
    *lock = NULL;
    if (snprintf(p, sizeof p, "%s/history.lock", dir) >= (int)sizeof p) { errno = ENAMETOOLONG; return -1; }
    int fd = open_locked(p, O_RDWR | O_CREAT | O_NOFOLLOW);
    if (fd < 0) return errno == EWOULDBLOCK ? 0 : -1;
    *lock = (void *)(intptr_t)(fd + 1);                       /* NULL is none */
    return 1;
}

void plat_dir_unlock(void *lock)
{
    if (lock) close((int)(intptr_t)lock - 1);                  /* the lock file stays: removing it would race */
}
