/*
 * plat-win.c - the platform layer (plat.h) for Windows
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../license.txt)
 *
 * Moved from ../cli/lbe-mini-gpsdo-control-cli.c 1.0.2 with the same Win32 calls, order and timings.
 * Compiled on its own and linked with the CLI and with the app (MSYS2 MINGW64):
 *   gcc -m64 -O2 -Wall -Wextra ... ../plat/plat-win.c ... -lhid -lsetupapi -lws2_32 -lwinhttp
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <winhttp.h>
#include <aclapi.h>
#include <sddl.h>
#include <setupapi.h>
#include <hidsdi.h>
#include <hidpi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <io.h>

#include "plat.h"

_Static_assert(sizeof(plat_rwlock_t) == sizeof(SRWLOCK), "plat_rwlock_t must hold an SRWLOCK");
_Static_assert(sizeof(plat_sock_t) == sizeof(SOCKET), "plat_sock_t must hold a SOCKET");
_Static_assert(PLAT_SOCK_INVALID == INVALID_SOCKET, "PLAT_SOCK_INVALID must be INVALID_SOCKET");
_Static_assert(PLAT_SOCK_EINVAL == WSAEINVAL, "PLAT_SOCK_EINVAL must be WSAEINVAL");
_Static_assert(sizeof(long) == sizeof(LONG), "the atomics work on LONG");
_Static_assert(sizeof(unsigned long) == sizeof(DWORD), "thread functions return a DWORD");

void plat_set_last_error(unsigned long e) { SetLastError(e); }
unsigned long plat_last_error(void)
{
    return GetLastError();
}

/* ------------------------------------------------------------------ */
/* USB HID                                                              */
/* ------------------------------------------------------------------ */

struct plat_hid {
    HANDLE     h;
    OVERLAPPED ov;
    int        read_pending;
};

/* UTF-16 to UTF-8; an empty string if it does not fit (it always does: 3 bytes per UTF-16 unit) */
static void utf8_from_wide(const wchar_t *w, char *out, int n)
{
    if (!WideCharToMultiByte(CP_UTF8, 0, w, -1, out, n, NULL, NULL)) out[0] = 0;
}

int plat_hid_enum(uint16_t vid, uint16_t pid, plat_hid_info_t *out, int max)
{
    GUID g;
    HidD_GetHidGuid(&g);
    HDEVINFO set = SetupDiGetClassDevsA(&g, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return 0;

    int n = 0;
    SP_DEVICE_INTERFACE_DATA ifd = { .cbSize = sizeof ifd };
    for (DWORD i = 0; n < max && SetupDiEnumDeviceInterfaces(set, NULL, &g, i, &ifd); i++) {
        DWORD need = 0;
        SetupDiGetDeviceInterfaceDetailA(set, &ifd, NULL, 0, &need, NULL);
        SP_DEVICE_INTERFACE_DETAIL_DATA_A *det = malloc(need);
        if (!det) break;
        det->cbSize = sizeof *det;
        if (SetupDiGetDeviceInterfaceDetailA(set, &ifd, det, need, NULL, NULL)) {
            HANDLE h = CreateFileA(det->DevicePath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                   NULL, OPEN_EXISTING, 0, NULL);
            if (h != INVALID_HANDLE_VALUE) {
                HIDD_ATTRIBUTES a = { .Size = sizeof a };
                if (HidD_GetAttributes(h, &a) && a.VendorID == vid && a.ProductID == pid) {
                    plat_hid_info_t *d = &out[n++];
                    memset(d, 0, sizeof *d);
                    snprintf(d->path, sizeof d->path, "%s", det->DevicePath);
                    d->version = a.VersionNumber;
                    /* the strings come as UTF-16; the rest of the program uses UTF-8 */
                    wchar_t ws[64] = L"", wp[128] = L"";
                    /* the string requests can fail while the device is busy after a write */
                    for (int t = 0; t < 3 && !HidD_GetSerialNumberString(h, ws, sizeof ws - 2); t++) Sleep(20);
                    for (int t = 0; t < 3 && !HidD_GetProductString(h, wp, sizeof wp - 2); t++)
                        Sleep(20);
                    if (!wp[0]) wcscpy(wp, L"mini GPS Reference Clock");
                    utf8_from_wide(ws, d->serial, sizeof d->serial);
                    utf8_from_wide(wp, d->product, sizeof d->product);
                }
                CloseHandle(h);
            }
        }
        free(det);
    }
    SetupDiDestroyDeviceInfoList(set);
    return n;
}

int plat_hid_open(const char *path, plat_hid_t **out, uint16_t *in_len, uint16_t *feat_len)
{
    *out = NULL;
    plat_hid_t *d = calloc(1, sizeof *d);
    if (!d) { SetLastError(ERROR_NOT_ENOUGH_MEMORY); return PLAT_HID_OPEN_FAILED; }
    d->h = CreateFileA(path, GENERIC_READ | GENERIC_WRITE,
                       FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                       FILE_FLAG_OVERLAPPED, NULL);
    if (d->h == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        free(d);
        SetLastError(err);                          /* for the caller's message */
        return PLAT_HID_OPEN_FAILED;
    }
    PHIDP_PREPARSED_DATA pp;
    HIDP_CAPS caps;
    if (!HidD_GetPreparsedData(d->h, &pp)) {
        CloseHandle(d->h);
        free(d);
        return PLAT_HID_CAPS_FAILED;
    }
    HidP_GetCaps(pp, &caps);
    HidD_FreePreparsedData(pp);
    *in_len = caps.InputReportByteLength;
    *feat_len = caps.FeatureReportByteLength;
    d->ov.hEvent = CreateEventA(NULL, TRUE, FALSE, NULL);
    *out = d;
    return 0;
}

/* The control channel's pipe already keeps two owners of one user apart. */
int plat_hid_own(plat_hid_t *d, const char *path) { (void)d; (void)path; return 0; }

void plat_hid_close(plat_hid_t *d)
{
    if (!d) return;
    if (d->read_pending) {
        DWORD got;
        CancelIo(d->h);
        GetOverlappedResult(d->h, &d->ov, &got, TRUE);
    }
    if (d->ov.hEvent) CloseHandle(d->ov.hEvent);
    if (d->h && d->h != INVALID_HANDLE_VALUE) CloseHandle(d->h);
    free(d);
}

int plat_hid_set_feature(plat_hid_t *d, const uint8_t *buf, int len, int tries)
{
    /* A real clock has rejected a command (error 31) that it accepted when sent again,
       so try a few times. Every command sets a value, so repeating one is harmless. */
    for (int attempt = 1; !HidD_SetFeature(d->h, (PVOID)buf, len); attempt++) {
        if (attempt >= tries) return -1;            /* GetLastError() still holds the reason */
        Sleep(100 * attempt);
    }
    Sleep(5);
    return 0;
}

int plat_hid_get_feature(plat_hid_t *d, uint8_t *buf, int len)
{
    return HidD_GetFeature(d->h, buf, len) ? 0 : -1;
}

int plat_hid_read(plat_hid_t *d, uint8_t *buf, int len, uint32_t ms)
{
    DWORD got = 0;
    if (!d->read_pending) {
        ResetEvent(d->ov.hEvent);
        if (ReadFile(d->h, buf, len, &got, &d->ov)) return 1;
        if (GetLastError() != ERROR_IO_PENDING) return -1;
        d->read_pending = 1;
    }
    if (WaitForSingleObject(d->ov.hEvent, ms) != WAIT_OBJECT_0) return 0;
    d->read_pending = 0;
    return GetOverlappedResult(d->h, &d->ov, &got, FALSE) ? 1 : -1;
}

/* ------------------------------------------------------------------ */
/* Time                                                                 */
/* ------------------------------------------------------------------ */

uint32_t plat_tick_ms(void)   { return GetTickCount(); }
uint64_t plat_tick64_ms(void) { return GetTickCount64(); }

int64_t plat_mono_100ns(void)
{
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return c.QuadPart / f.QuadPart * 10000000 + c.QuadPart % f.QuadPart * 10000000 / f.QuadPart;
}

int64_t plat_utc_100ns(void)
{
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return (int64_t)((ULONGLONG)ft.dwHighDateTime << 32 | ft.dwLowDateTime);
}

static void tm_from_st(const SYSTEMTIME *s, plat_tm_t *t)
{
    t->year = s->wYear; t->mon = s->wMonth; t->day = s->wDay;
    t->hour = s->wHour; t->min = s->wMinute; t->sec = s->wSecond; t->ms = s->wMilliseconds;
}

void plat_utc_tm(plat_tm_t *t)
{
    SYSTEMTIME s;
    GetSystemTime(&s);
    tm_from_st(&s, t);
}

void plat_local_tm(plat_tm_t *t)
{
    SYSTEMTIME s;
    GetLocalTime(&s);
    tm_from_st(&s, t);
}

int plat_100ns_to_tm(int64_t t, plat_tm_t *out)
{
    FILETIME ft = { (DWORD)(ULONGLONG)t, (DWORD)((ULONGLONG)t >> 32) };
    SYSTEMTIME s;
    if (!FileTimeToSystemTime(&ft, &s)) return 0;
    tm_from_st(&s, out);
    return 1;
}

int plat_clock_synced(void) { return 1; }

int plat_utc_to_local(int64_t t, plat_tm_t *out)
{
    FILETIME ft = { (DWORD)(ULONGLONG)t, (DWORD)((ULONGLONG)t >> 32) };
    SYSTEMTIME u, l;
    if (!FileTimeToSystemTime(&ft, &u) || !SystemTimeToTzSpecificLocalTime(NULL, &u, &l)) return 0;
    tm_from_st(&l, out);
    return 1;
}

int plat_tm_to_100ns(const plat_tm_t *t, int64_t *out)
{
    SYSTEMTIME st = { 0 };
    FILETIME ft;
    st.wYear = (WORD)t->year; st.wMonth = (WORD)t->mon; st.wDay = (WORD)t->day;
    st.wHour = (WORD)t->hour; st.wMinute = (WORD)t->min; st.wSecond = (WORD)t->sec;
    st.wMilliseconds = (WORD)t->ms;
    if (!SystemTimeToFileTime(&st, &ft)) return 0;
    *out = (int64_t)((ULONGLONG)ft.dwHighDateTime << 32 | ft.dwLowDateTime);
    return 1;
}

void plat_sleep_ms(uint32_t ms) { Sleep(ms); }

/* ------------------------------------------------------------------ */
/* Threads, lock and atomics                                            */
/* ------------------------------------------------------------------ */

int plat_thread_start(plat_thread_t *t, plat_thread_fn fn, void *arg)
{
    *t = CreateThread(NULL, 0, (LPTHREAD_START_ROUTINE)fn, arg, 0, NULL);
    return *t ? 0 : -1;
}

void plat_thread_raise_priority(plat_thread_t t) { SetThreadPriority(t, THREAD_PRIORITY_ABOVE_NORMAL); }

void plat_thread_join(plat_thread_t t)
{
    WaitForSingleObject(t, INFINITE);
    CloseHandle(t);
}

void plat_thread_detach(plat_thread_t t) { CloseHandle(t); }

void plat_rwlock_write(plat_rwlock_t *l)      { AcquireSRWLockExclusive((PSRWLOCK)l); }
void plat_rwlock_write_done(plat_rwlock_t *l) { ReleaseSRWLockExclusive((PSRWLOCK)l); }
void plat_rwlock_read(plat_rwlock_t *l)       { AcquireSRWLockShared((PSRWLOCK)l); }
void plat_rwlock_read_done(plat_rwlock_t *l)  { ReleaseSRWLockShared((PSRWLOCK)l); }

long plat_atomic_xchg(volatile long *p, long v) { return InterlockedExchange(p, v); }
long plat_atomic_inc(volatile long *p)          { return InterlockedIncrement(p); }
long plat_atomic_dec(volatile long *p)          { return InterlockedDecrement(p); }

/* ------------------------------------------------------------------ */
/* Sockets                                                              */
/* ------------------------------------------------------------------ */

int plat_net_init(void)
{
    WSADATA w;
    return WSAStartup(MAKEWORD(2, 2), &w);
}

void plat_net_done(void) { WSACleanup(); }

/* socket(), exclusive use of the port, bind() to loopback or every interface. */
static SOCKET bound_socket(int type, int proto, int port, int lan)
{
    SOCKET s = socket(AF_INET, type, proto);
    struct sockaddr_in a = { 0 };
    a.sin_family = AF_INET;
    a.sin_port = htons((u_short)port);
    a.sin_addr.s_addr = htonl(lan ? INADDR_ANY : INADDR_LOOPBACK);
    BOOL alone = TRUE;                                    /* nobody else may take over the port */
    if (s == INVALID_SOCKET ||
        setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&alone, sizeof alone) ||
        bind(s, (struct sockaddr *)&a, sizeof a)) {
        int err = WSAGetLastError();
        if (s != INVALID_SOCKET) closesocket(s);
        WSASetLastError(err);
        return INVALID_SOCKET;
    }
    return s;
}

plat_sock_t plat_tcp_listen(int port, int lan, int backlog)
{
    SOCKET l = bound_socket(SOCK_STREAM, IPPROTO_TCP, port, lan);
    u_long nonblocking = 1;
    if (l == INVALID_SOCKET) return PLAT_SOCK_INVALID;
    if (listen(l, backlog) || ioctlsocket(l, FIONBIO, &nonblocking)) {
        int err = WSAGetLastError();
        closesocket(l);
        WSASetLastError(err);
        return PLAT_SOCK_INVALID;
    }
    return l;
}

plat_sock_t plat_tcp_accept(plat_sock_t listener, plat_addr_t *from)
{
    struct sockaddr_in a;
    int alen = sizeof a;
    SOCKET c = from ? accept(listener, (struct sockaddr *)&a, &alen) : accept(listener, NULL, NULL);
    if (c == INVALID_SOCKET) return PLAT_SOCK_INVALID;
    u_long nonblocking = 1;
    ioctlsocket(c, FIONBIO, &nonblocking);
    if (from) {
        memcpy(from->ip, &a.sin_addr, 4);
        from->port = ntohs(a.sin_port);
    }
    return c;
}

plat_sock_t plat_udp_open(int port, int lan)
{
    return bound_socket(SOCK_DGRAM, IPPROTO_UDP, port, lan);
}

int plat_sock_recv(plat_sock_t s, void *buf, int len)       { return recv(s, buf, len, 0); }
int plat_sock_send(plat_sock_t s, const void *buf, int len) { return send(s, buf, len, 0); }

int plat_sock_recvfrom(plat_sock_t s, void *buf, int len, plat_addr_t *from)
{
    struct sockaddr_in a = { 0 };
    int size = sizeof a;
    int n = recvfrom(s, buf, len, 0, (struct sockaddr *)&a, &size);
    memcpy(from->ip, &a.sin_addr, 4);
    from->port = ntohs(a.sin_port);
    return n;
}

int plat_sock_sendto(plat_sock_t s, const void *buf, int len, const plat_addr_t *to)
{
    struct sockaddr_in a = { 0 };
    a.sin_family = AF_INET;
    a.sin_port = htons(to->port);
    memcpy(&a.sin_addr, to->ip, 4);
    return sendto(s, buf, len, 0, (struct sockaddr *)&a, sizeof a);
}

int plat_resolve(const char *host, uint8_t ip[4])
{
    struct addrinfo want = { 0 }, *a = NULL;
    want.ai_family = AF_INET;
    want.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(host, NULL, &want, &a) || !a) return -1;
    memcpy(ip, &((struct sockaddr_in *)a->ai_addr)->sin_addr, 4);
    freeaddrinfo(a);
    return 0;
}

int plat_sock_wait(plat_sock_t s, int ms)
{
    fd_set ready;
    struct timeval wait = { ms / 1000, (ms % 1000) * 1000 };
    FD_ZERO(&ready);
    FD_SET(s, &ready);
    return select(0, &ready, NULL, NULL, &wait);
}

int  plat_sock_error(void)                 { return WSAGetLastError(); }
int  plat_sock_would_block(void)           { return WSAGetLastError() == WSAEWOULDBLOCK; }
void plat_sock_shutdown_send(plat_sock_t s) { shutdown(s, SD_SEND); }
void plat_sock_close(plat_sock_t s)        { closesocket(s); }

void plat_lan_addresses(char *t, size_t n)
{
    char name[256];
    size_t at = 0;
    *t = 0;
    if (gethostname(name, sizeof name)) return;
    struct hostent *h = gethostbyname(name);
    for (int i = 0; h && h->h_addrtype == AF_INET && h->h_addr_list[i]; i++) {
        struct in_addr a;
        memcpy(&a, h->h_addr_list[i], sizeof a);
        const char *ip = inet_ntoa(a);
        if (!strncmp(ip, "127.", 4) || !strncmp(ip, "169.254.", 8)) continue;
        if (at + strlen(ip) + 2 > n) break;
        at += snprintf(t + at, n - at, "%s%s", at ? " " : "", ip);
    }
}

/* ------------------------------------------------------------------ */
/* Local control channel: a named pipe for this user only               */
/* ------------------------------------------------------------------ */

#define CTL_BUF 16384
#define CTL_INSTANCES 32

struct plat_ctl  { wchar_t name[256]; PSECURITY_DESCRIPTOR sd; HANDLE h; OVERLAPPED ov; };
struct plat_conn { HANDLE h, rd, wr; };          /* the pipe, and an event for each direction */

/* The SID of the user this program runs as; free with LocalFree(). NULL on failure. */
static wchar_t *user_sid_text(void)
{
    HANDLE t;
    union { TOKEN_USER u; BYTE b[256]; } tu;
    DWORD n;
    wchar_t *text = NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &t)) return NULL;
    if (!GetTokenInformation(t, TokenUser, &tu, sizeof tu, &n) || !ConvertSidToStringSidW(tu.u.User.Sid, &text)) text = NULL;
    CloseHandle(t);
    return text;
}

static int ctl_pipe_name(wchar_t *t, size_t n, const wchar_t *sid, int sim)
{
    char ch[20] = "";
    if (sim) plat_sim_channel(ch, sizeof ch);
    return swprintf(t, n, L"\\\\.\\pipe\\lbe-mini-gpsdo-control-%ls%ls%hs", sid, sim ? L"-sim" : L"", ch) > 0;
}

/* Makes the next pipe instance and starts waiting for a client on it. */
static int ctl_instance(plat_ctl_t *c, int first)
{
    SECURITY_ATTRIBUTES sa = { sizeof sa, c->sd, FALSE };
    HANDLE h = CreateNamedPipeW(c->name, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | (first ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0),
                                PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                                CTL_INSTANCES, CTL_BUF, CTL_BUF, 0, &sa);
    if (h == INVALID_HANDLE_VALUE) return -1;
    HANDLE ev = c->ov.hEvent;
    memset(&c->ov, 0, sizeof c->ov);
    c->ov.hEvent = ev;
    ResetEvent(ev);
    if (!ConnectNamedPipe(h, &c->ov)) {
        DWORD err = GetLastError();
        if (err == ERROR_PIPE_CONNECTED) SetEvent(ev);
        else if (err != ERROR_IO_PENDING) { CloseHandle(h); SetLastError(err); return -1; }
    }
    c->h = h;
    return 0;
}

int plat_ctl_listen(plat_ctl_t **out, int sim, int system)
{
    (void)system;
    int rc = PLAT_CTL_FAILED;
    wchar_t sddl[512];
    wchar_t *sid = user_sid_text();
    plat_ctl_t *c = calloc(1, sizeof *c);
    *out = NULL;
    if (sid && c && ctl_pipe_name(c->name, 256, sid, sim)) {
        /* owner and only entry: this user, so also an elevated program's pipe is seen as the user's own */
        swprintf(sddl, 512, L"O:%lsD:P(A;;GA;;;%ls)", sid, sid);
        if (ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &c->sd, NULL) &&
            (c->ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL))) {
            if (!ctl_instance(c, 1)) rc = 0;
            else if (GetLastError() == ERROR_ACCESS_DENIED || GetLastError() == ERROR_PIPE_BUSY) rc = PLAT_CTL_BUSY;
        }
    }
    DWORD err = GetLastError();
    if (sid) LocalFree(sid);
    if (rc) { plat_ctl_close(c); SetLastError(err); }
    else *out = c;
    return rc;
}

/* A short name for messages: the real one holds the user's SID, which is kept out of the output. */
void plat_ctl_name(const plat_ctl_t *c, char *t, size_t n)
{
    int sim = wcsstr(c->name, L"-sim") != NULL;
    snprintf(t, n, "pipe lbe-mini-gpsdo-control%s (this user only)", sim ? "-sim" : "");
}

static plat_conn_t *conn_new(HANDLE h)
{
    plat_conn_t *k = calloc(1, sizeof *k);
    if (k) {
        k->h = h;
        k->rd = CreateEventW(NULL, TRUE, FALSE, NULL);
        k->wr = CreateEventW(NULL, TRUE, FALSE, NULL);
        if (k->rd && k->wr) return k;
        if (k->rd) CloseHandle(k->rd);
        if (k->wr) CloseHandle(k->wr);
        free(k);
    }
    CloseHandle(h);
    return NULL;
}

plat_conn_t *plat_ctl_accept(plat_ctl_t *c)
{
    if (!c->h) { ctl_instance(c, 0); return NULL; }          /* the last try to make one failed */
    if (WaitForSingleObject(c->ov.hEvent, 0) != WAIT_OBJECT_0) return NULL;
    HANDLE h = c->h;
    c->h = NULL;
    ctl_instance(c, 0);                          /* before h can be closed: the name is never free */
    return conn_new(h);                          /* a client already gone again shows at the first read */
}

void plat_ctl_close(plat_ctl_t *c)
{
    if (!c) return;
    if (c->h) {
        DWORD n;
        if (CancelIoEx(c->h, &c->ov)) GetOverlappedResult(c->h, &c->ov, &n, TRUE);
        CloseHandle(c->h);
    }
    if (c->ov.hEvent) CloseHandle(c->ov.hEvent);
    if (c->sd) LocalFree(c->sd);
    free(c);
}

/* 1 when the pipe belongs to this user: another account cannot pose as the service. */
static int pipe_is_mine(HANDLE h, const wchar_t *sid)
{
    PSID owner = NULL;
    PSECURITY_DESCRIPTOR sd = NULL;
    wchar_t *text = NULL;
    int ok = GetSecurityInfo(h, SE_KERNEL_OBJECT, OWNER_SECURITY_INFORMATION, &owner, NULL, NULL, NULL, &sd) == ERROR_SUCCESS &&
             owner && ConvertSidToStringSidW(owner, &text) && !wcscmp(text, sid);
    if (text) LocalFree(text);
    if (sd) LocalFree(sd);
    return ok;
}

static volatile long *give_up;
void plat_ctl_give_up_on(volatile long *flag) { give_up = flag; }

int plat_ctl_connect(plat_conn_t **out, int sim)
{
    wchar_t name[256];
    wchar_t *sid = user_sid_text();
    int rc = 0;
    *out = NULL;
    if (!sid) return 0;
    ctl_pipe_name(name, 256, sid, sim);
    for (int i = 0; i < 20 && !(i && give_up && *give_up); i++) {
        HANDLE h = CreateFileW(name, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
                               FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL);
        if (h != INVALID_HANDLE_VALUE) {
            if (!pipe_is_mine(h, sid)) { CloseHandle(h); SetLastError(ERROR_ACCESS_DENIED); rc = -1; }
            else rc = (*out = conn_new(h)) ? 1 : -1;
            break;
        }
        DWORD err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND) { rc = 0; break; }
        rc = -1;
        if (err != ERROR_PIPE_BUSY) break;       /* busy: the service makes the next instance within 0.1 s */
        WaitNamedPipeW(name, 200);
        SetLastError(err);
    }
    DWORD err = GetLastError();
    LocalFree(sid);
    SetLastError(err);
    return rc;
}

int plat_conn_recv(plat_conn_t *c, void *buf, int len, uint32_t ms)
{
    ULONGLONG t0 = GetTickCount64();
    for (;;) {
        DWORD n = 0;
        if (!PeekNamedPipe(c->h, NULL, 0, NULL, &n, NULL)) return -1;
        if (n) {                                 /* something is there, so the read ends at once */
            OVERLAPPED ov = { .hEvent = c->rd };
            if (!ReadFile(c->h, buf, (DWORD)len, NULL, &ov) && GetLastError() != ERROR_IO_PENDING) return -1;
            return GetOverlappedResult(c->h, &ov, &n, TRUE) && n ? (int)n : -1;
        }
        if (GetTickCount64() - t0 >= ms) return 0;
        Sleep(10);
    }
}

int plat_conn_send(plat_conn_t *c, const void *buf, int len, uint32_t ms)
{
    OVERLAPPED ov = { .hEvent = c->wr };
    DWORD n = 0;
    if (!WriteFile(c->h, buf, (DWORD)len, NULL, &ov)) {
        if (GetLastError() != ERROR_IO_PENDING) return -1;
        if (WaitForSingleObject(c->wr, ms) != WAIT_OBJECT_0) CancelIoEx(c->h, &ov);
    }
    return GetOverlappedResult(c->h, &ov, &n, TRUE) && n == (DWORD)len ? 0 : -1;
}

void plat_conn_close(plat_conn_t *c)
{
    if (!c) return;
    CloseHandle(c->h);
    CloseHandle(c->rd);
    CloseHandle(c->wr);
    free(c);
}

int plat_refclock_send(const char *path, int64_t utc, double offset, int leap)
{
    (void)path; (void)utc; (void)offset; (void)leap;
    SetLastError(ERROR_NOT_SUPPORTED);
    return -1;
}

/* ------------------------------------------------------------------ */
/* Console                                                              */
/* ------------------------------------------------------------------ */

static volatile long *break_flag;

/* When the console closes (its window, or the SSH session it belongs to), Windows ends the program as soon as this
   returns, so it does not: the program gets the time to end by itself, and Windows ends it after 5 s at the latest. */
static BOOL WINAPI on_ctrl(DWORD t)
{
    if (break_flag) InterlockedExchange(break_flag, 1);
    if (t == CTRL_CLOSE_EVENT || t == CTRL_LOGOFF_EVENT || t == CTRL_SHUTDOWN_EVENT) Sleep(INFINITE);
    return TRUE;
}

void plat_console_on_break(volatile long *flag)
{
    static int registered;
    break_flag = flag;
    /* once: a second call would wait for on_ctrl(), which does not return while the console closes */
    if (!registered) registered = SetConsoleCtrlHandler(on_ctrl, TRUE);
}

int plat_stdout_is_pipe(void)
{
    return GetFileType(GetStdHandle(STD_OUTPUT_HANDLE)) == FILE_TYPE_PIPE;
}

/* A command that prints nothing for a while (a server, a quiet watch) would never notice from
   ferror() alone, so the pipe is asked with a write of no bytes, which fails once the reader has gone. */
int plat_stdout_pipe_gone(void)
{
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD w;
    return !WriteFile(h, "", 0, &w, NULL) && (GetLastError() == ERROR_NO_DATA || GetLastError() == ERROR_BROKEN_PIPE);
}

int plat_stdin_is_terminal(void)
{
    DWORD mode;
    return GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), &mode) != 0;
}

int plat_file_is_chardev(FILE *f)
{
    return GetFileType((HANDLE)_get_osfhandle(_fileno(f))) == FILE_TYPE_CHAR;
}

static UINT g_console_cp;
static void console_cp_restore(void) { SetConsoleOutputCP(g_console_cp); }

/* The manifest makes argv and file names UTF-8; the console is told so too, so a printed file name
   with Polish or Chinese letters shows as written. Its code page is put back on exit. */
void plat_console_utf8(void)
{
    g_console_cp = GetConsoleOutputCP();
    if (g_console_cp && g_console_cp != CP_UTF8 && SetConsoleOutputCP(CP_UTF8)) atexit(console_cp_restore);
}

void plat_beep_warning(void) { MessageBeep(MB_ICONWARNING); }

/* ---- Full-screen terminal: the console in virtual-terminal mode ---- */

#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#endif
#ifndef DISABLE_NEWLINE_AUTO_RETURN
#define DISABLE_NEWLINE_AUTO_RETURN 0x0008
#endif
#ifndef ENABLE_VIRTUAL_TERMINAL_INPUT
#define ENABLE_VIRTUAL_TERMINAL_INPUT 0x0200
#endif

static DWORD term_in_mode, term_out_mode;
static UINT term_in_cp;
static int term_raw;
static volatile long *resize_flag;

void plat_term_close(void)
{
    if (!term_raw) return;
    term_raw = 0;
    SetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), term_in_mode);
    SetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), term_out_mode);
    if (term_in_cp) SetConsoleCP(term_in_cp);
}

/* A console on both ends; output that is a pipe (MSYS2's mintty, a redirection) is not one. */
int plat_term_open(void)
{
    static int registered;
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE), out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (term_raw) return 0;
    if (!GetConsoleMode(in, &term_in_mode) || !GetConsoleMode(out, &term_out_mode)) return -1;
    if (!SetConsoleMode(out, term_out_mode | ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING |
                        DISABLE_NEWLINE_AUTO_RETURN)) return -1;   /* older than Windows 10 */
    if (!SetConsoleMode(in, ENABLE_WINDOW_INPUT | ENABLE_VIRTUAL_TERMINAL_INPUT | ENABLE_EXTENDED_FLAGS)) {
        SetConsoleMode(out, term_out_mode);
        return -1;
    }
    term_in_cp = GetConsoleCP();
    SetConsoleCP(CP_UTF8);
    term_raw = 1;
    if (!registered) { registered = 1; atexit(plat_term_close); }
    return 0;
}

int plat_term_size(int *cols, int *rows)
{
    CONSOLE_SCREEN_BUFFER_INFO b;
    if (!GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &b)) return 0;
    *cols = b.srWindow.Right - b.srWindow.Left + 1;
    *rows = b.srWindow.Bottom - b.srWindow.Top + 1;
    return *cols > 0 && *rows > 0;
}

void plat_term_on_resize(volatile long *flag) { resize_flag = flag; }

/* Key events as UTF-8; in virtual-terminal input mode arrows and function keys come as escape sequences. An event is
   taken from the console only when there is room for it, and a key that repeats goes on in the next call. */
int plat_term_read(char *buf, int n, uint32_t ms)
{
    static WCHAR c;
    static WORD rep;                                   /* how often c is still to be given */
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    int k = 0;
    if (!rep) {
        DWORD w = WaitForSingleObject(in, ms);
        if (w == WAIT_TIMEOUT) return 0;
        if (w != WAIT_OBJECT_0) return -1;
    }
    while (k + 4 <= n) {
        INPUT_RECORD r;
        DWORD got = 0;
        if (rep) {
            k += WideCharToMultiByte(CP_UTF8, 0, &c, 1, buf + k, n - k, NULL, NULL);
            rep--;
            continue;
        }
        if (!GetNumberOfConsoleInputEvents(in, &got)) return -1;
        if (!got) break;
        if (!ReadConsoleInputW(in, &r, 1, &got)) return -1;
        if (r.EventType == WINDOW_BUFFER_SIZE_EVENT && resize_flag) InterlockedExchange(resize_flag, 1);
        if (r.EventType != KEY_EVENT || !r.Event.KeyEvent.bKeyDown || !r.Event.KeyEvent.uChar.UnicodeChar) continue;
        c = r.Event.KeyEvent.uChar.UnicodeChar;
        rep = r.Event.KeyEvent.wRepeatCount ? r.Event.KeyEvent.wRepeatCount : 1;
    }
    return k;
}

int plat_term_write(const char *buf, int n)
{
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    while (n > 0) {
        DWORD w;
        if (!WriteFile(out, buf, (DWORD)n, &w, NULL) || !w) return -1;
        buf += w;
        n -= (int)w;
    }
    return 0;
}

/* The console itself always takes UTF-8 here (plat_console_utf8()), whatever terminal is behind it. A locale variable
   that names another character set (LC_ALL=C, LANG=pl_PL.ISO-8859-2) asks for ASCII; LANG=de alone says nothing. */
int plat_term_utf8(void)
{
    const char *v = getenv("LC_ALL");
    if (!v || !*v) v = getenv("LC_CTYPE");
    if (!v || !*v) v = getenv("LANG");
    if (v && (!strcmp(v, "C") || !strcmp(v, "POSIX"))) return 0;
    const char *set = v ? strchr(v, '.') : NULL;
    if (set && _strnicmp(set, ".UTF-8", 6) && _strnicmp(set, ".UTF8", 5)) return 0;
    return GetConsoleOutputCP() == CP_UTF8;
}

/* ------------------------------------------------------------------ */
/* Alert actions: Windows Event Log, a command, a webhook               */
/* ------------------------------------------------------------------ */

/* Without a registered message file Event Viewer adds a note before the text; the text itself is there. */
int plat_event_log(const char *source, int raised, const char *line)
{
    HANDLE h = RegisterEventSourceA(NULL, source);
    if (!h) return -1;
    const char *strings[1] = { line };
    BOOL ok = ReportEventA(h, raised ? EVENTLOG_WARNING_TYPE : EVENTLOG_INFORMATION_TYPE, 0, raised ? 1 : 2,
                           NULL, 1, 0, strings, NULL);
    DeregisterEventSource(h);
    return ok ? 0 : -1;
}

/* Runs the command through cmd.exe without a window and without waiting. The alert is in the
   environment: GPSDO_ALERT (the line), GPSDO_RAISED (1 for an alert, 0 for a recovery).
   cmd.exe is named by its full path, so a cmd.exe in the current folder is never run, and /s keeps
   the user's quotes as typed. The two variables go into the child's own copy of the environment,
   so two threads raising alerts at once cannot swap them. */
int plat_run_alert(const char *command, int raised, const char *line)
{
    char sys[MAX_PATH], exe[MAX_PATH + 16], cmd[800];
    UINT sl = GetSystemDirectoryA(sys, sizeof sys);
    if (!sl || sl >= sizeof sys) return -1;
    snprintf(exe, sizeof exe, "%s\\cmd.exe", sys);
    snprintf(cmd, sizeof cmd, "\"%s\" /d /s /c \"%s\"", exe, command);

    char *env = GetEnvironmentStringsA(), *blk = NULL;
    size_t have = 0;
    if (env) { const char *e = env; while (*e) e += strlen(e) + 1; have = (size_t)(e - env); }
    blk = malloc(have + strlen(line) + 64);
    if (!blk) { if (env) FreeEnvironmentStringsA(env); return -1; }
    size_t k = 0;
    for (const char *e = env; e && *e; e += strlen(e) + 1)
        if (_strnicmp(e, "GPSDO_ALERT=", 12) && _strnicmp(e, "GPSDO_RAISED=", 13)) { strcpy(blk + k, e); k += strlen(e) + 1; }
    k += sprintf(blk + k, "GPSDO_ALERT=%s", line) + 1;
    k += sprintf(blk + k, "GPSDO_RAISED=%s", raised ? "1" : "0") + 1;
    blk[k] = 0;
    if (env) FreeEnvironmentStringsA(env);

    STARTUPINFOA si = { 0 };
    si.cb = sizeof si;
    PROCESS_INFORMATION pi;
    BOOL ok = CreateProcessA(exe, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, blk, NULL, &si, &pi);
    free(blk);
    if (!ok) return -1;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}

int plat_run_capture(const char *const *argv, char *out, size_t n, uint32_t timeout_ms)
{
    char cmd[2000];
    size_t k = 0, at = 0;
    if (!n) { SetLastError(ERROR_INVALID_PARAMETER); return -1; }
    *out = 0;
    for (int i = 0; argv[i]; i++) {
        size_t len = strlen(argv[i]);
        if (strchr(argv[i], '"') || k + len + 4 > sizeof cmd) { SetLastError(ERROR_INVALID_PARAMETER); return -1; }
        k += (size_t)sprintf(cmd + k, strpbrk(argv[i], " \t") || !len ? "%s\"%s\"" : "%s%s", i ? " " : "", argv[i]);
    }
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    HANDLE rd, wr, nul;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return -1;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    nul = CreateFileA("NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);
    STARTUPINFOA si = { 0 };
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = si.hStdError = nul;
    si.hStdOutput = wr;
    PROCESS_INFORMATION pi;
    ULONGLONG end = GetTickCount64() + timeout_ms;
    BOOL ok = CreateProcessA(NULL, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    DWORD err = GetLastError(), code = 0;
    CloseHandle(wr);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if (!ok) { CloseHandle(rd); SetLastError(err); return -1; }
    int late = 0;
    for (;;) {                                             /* reads to the end, or a full pipe would stop the program */
        char part[4096];
        DWORD have = 0, got = 0;
        int ended = WaitForSingleObject(pi.hProcess, 0) == WAIT_OBJECT_0;      /* asked first: then nothing more comes */
        if (PeekNamedPipe(rd, NULL, 0, NULL, &have, NULL) && have) {
            if (!ReadFile(rd, part, have < sizeof part ? have : sizeof part, &got, NULL)) break;
            if (got > n - 1 - at) got = (DWORD)(n - 1 - at);
            memcpy(out + at, part, got);
            at += got;
            continue;
        }
        if (ended) break;
        if (GetTickCount64() >= end) { late = 1; break; }
        Sleep(5);
    }
    out[at] = 0;
    if (late) TerminateProcess(pi.hProcess, 1);
    else GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(rd);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return late ? -2 : (int)code;
}

/* Splits a webhook address into its parts. 0 when it is an http:// or https:// address. */
static int webhook_url(const char *url, URL_COMPONENTS *u, wchar_t host[256], wchar_t path[512])
{
    wchar_t wurl[600], extra[512] = L"";
    MultiByteToWideChar(CP_ACP, 0, url, -1, wurl, 600);    /* typed in the edit box or on the command line */
    memset(u, 0, sizeof *u);
    u->dwStructSize = sizeof *u;
    u->lpszHostName = host; u->dwHostNameLength = 256;
    u->lpszUrlPath = path; u->dwUrlPathLength = 512;
    u->lpszExtraInfo = extra; u->dwExtraInfoLength = 512;
    if (!WinHttpCrackUrl(wurl, 0, 0, u) || (u->nScheme != INTERNET_SCHEME_HTTP && u->nScheme != INTERNET_SCHEME_HTTPS) ||
        !host[0]) return -1;
    wcsncat(path, extra, 511 - wcslen(path));
    return 0;
}

int plat_http_url_ok(const char *url)
{
    URL_COMPONENTS u;
    wchar_t host[256], path[512];
    return !webhook_url(url, &u, host, path);
}

/* A redirect is not followed: WinHTTP would repeat the post as a GET without the alert, so a 3xx
   answer is returned as it is. */
int plat_http_post(const char *url, const char *type, const char *const *headers, const char *body, const char *agent,
                   char *err, size_t errn)
{
    wchar_t host[256], path[512], wagent[128], whead[2048];
    URL_COMPONENTS u;
    if (webhook_url(url, &u, host, path)) {
        snprintf(err, errn, "not an http:// or https:// address");
        return -1;
    }
    size_t a = 0;
    for (; agent[a] && a + 1 < sizeof wagent / sizeof wagent[0]; a++) wagent[a] = (unsigned char)agent[a];   /* ASCII */
    wagent[a] = 0;
    size_t k = 0;
    for (int i = -1; i < 0 || (headers && headers[i]); i++) {              /* the header lines, with their line ends */
        const char *parts[2] = { i < 0 ? "Content-Type: " : headers[i], i < 0 ? type : "" };
        for (int j = 0; j < 2; j++)
            for (const unsigned char *p = (const unsigned char *)parts[j]; *p; p++) {
                if (*p < ' ' || *p == 127 || k + 4 > sizeof whead / sizeof whead[0]) {
                    snprintf(err, errn, "a header has a control character in it, or is too long");
                    return -1;
                }
                whead[k++] = *p;
            }
        whead[k++] = L'\r';
        whead[k++] = L'\n';
    }
    whead[k] = 0;
    int code = -1;
    HINTERNET s = WinHttpOpen(wagent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                              WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (s) WinHttpSetTimeouts(s, 3000, 3000, 3000, 3000);    /* before the handles below copy them */
    HINTERNET c = s ? WinHttpConnect(s, host, u.nPort, 0) : NULL;
    HINTERNET r = c ? WinHttpOpenRequest(c, L"POST", path[0] ? path : L"/", NULL, WINHTTP_NO_REFERER,
                                         WINHTTP_DEFAULT_ACCEPT_TYPES, u.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0) : NULL;
    DWORD never = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if (r) WinHttpSetOption(r, WINHTTP_OPTION_REDIRECT_POLICY, &never, sizeof never);
    if (r && WinHttpSendRequest(r, whead, (DWORD)-1, (void *)body, (DWORD)strlen(body),
                                (DWORD)strlen(body), 0) && WinHttpReceiveResponse(r, NULL)) {
        DWORD v = 0, len = sizeof v;
        if (WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &v, &len, NULL)) code = (int)v;
    }
    if (code < 0) snprintf(err, errn, "no answer (Windows error %lu)", GetLastError());
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    if (s) WinHttpCloseHandle(s);
    return code;
}

int plat_http_post_json(const char *url, const char *json, const char *agent, char *err, size_t errn)
{
    return plat_http_post(url, "application/json", NULL, json, agent, err, errn);
}

/* ------------------------------------------------------------------ */
/* Diagnostics and files                                                */
/* ------------------------------------------------------------------ */

void plat_os_version(char *t, size_t n)
{
    typedef LONG (WINAPI *rtl_t)(OSVERSIONINFOW *);
    OSVERSIONINFOW v = { 0 };
    v.dwOSVersionInfoSize = sizeof v;
    rtl_t f = (rtl_t)(void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "RtlGetVersion");
    if (f && !f(&v)) snprintf(t, n, "Windows %lu.%lu build %lu", v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber);
    else snprintf(t, n, "Windows (version unknown)");
}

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
    (void)system;
    const char *d = getenv("LOCALAPPDATA");
    return d && *d && snprintf(t, n, "%s\\lbe-mini-gpsdo-control", d) < (int)n;
}

size_t plat_temp_dir(char *p, size_t n)
{
    return GetTempPathA((DWORD)n, p);
}

/* A path for the ...W functions: UTF-8, or the system's code page when it is not valid UTF-8. 1 = done. */
static int wide_path(const char *p, wchar_t *w, int n)
{
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, p, -1, w, n)) return 1;
    return MultiByteToWideChar(CP_ACP, 0, p, -1, w, n) > 0;
}

FILE *plat_fopen(const char *path, const char *mode)
{
    wchar_t w[1200], m[8];
    return wide_path(path, w, 1200) && wide_path(mode, m, 8) ? _wfopen(w, m) : NULL;
}

int plat_make_dirs(const char *path)
{
    wchar_t w[1200];
    if (!*path || !wide_path(path, w, 1200)) { SetLastError(ERROR_PATH_NOT_FOUND); return -1; }
    for (wchar_t *p = w + 1; ; p++) {
        if (*p && *p != L'\\' && *p != L'/') continue;
        wchar_t c = *p;
        *p = 0;
        CreateDirectoryW(w, NULL);                            /* a drive or an existing folder: fails, which is fine */
        *p = c;
        if (!c) break;
    }
    DWORD a = GetFileAttributesW(w);
    if (a == INVALID_FILE_ATTRIBUTES) return -1;
    if (a & FILE_ATTRIBUTE_DIRECTORY) return 0;
    SetLastError(ERROR_DIRECTORY);
    return -1;
}

int plat_file_sync(FILE *f) { return fflush(f) ? -1 : 0; }

int plat_file_replace(const char *from, const char *to)
{
    wchar_t a[1200], b[1200];
    return wide_path(from, a, 1200) && wide_path(to, b, 1200) &&
           MoveFileExW(a, b, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) ? 0 : -1;
}

int plat_file_there(const char *path)
{
    wchar_t w[1200];
    return wide_path(path, w, 1200) && GetFileAttributesW(w) != INVALID_FILE_ATTRIBUTES;
}

int plat_write_private(const char *path, const char *text)       /* the folder is in this user's profile, which others cannot read */
{
    char tmp[1300];
    snprintf(tmp, sizeof tmp, "%s.new", path);
    FILE *f = plat_fopen(tmp, "wb");
    if (!f) return -1;
    int bad = fputs(text, f) < 0;
    if (fclose(f) || bad || plat_file_replace(tmp, path)) { DWORD e = GetLastError(); plat_file_remove(tmp); SetLastError(e); return -1; }
    return 0;
}

int plat_is_root(void) { return 0; }

BOOLEAN NTAPI SystemFunction036(PVOID, ULONG);                     /* RtlGenRandom, advapi32 */
int plat_random(void *p, size_t n) { return SystemFunction036(p, (ULONG)n) ? 0 : -1; }

int plat_ask_secret(const char *prompt, char *t, size_t n)
{
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    DWORD was;
    int tty = GetConsoleMode(in, &was);
    if (tty) {
        fputs(prompt, stderr);
        SetConsoleMode(in, was & ~(DWORD)ENABLE_ECHO_INPUT);
    }
    char *r = NULL;
    if (tty) {                                                     /* as UTF-8, like the browser, not in the console's code page */
        wchar_t w[300];
        DWORD got = 0;
        if (ReadConsoleW(in, w, 299, &got, NULL)) {
            w[got] = 0;
            int k = WideCharToMultiByte(CP_UTF8, 0, w, -1, t, (int)n, NULL, NULL);
            if (k) r = t;
        }
        SecureZeroMemory(w, sizeof w);
        SetConsoleMode(in, was);
        fputc('\n', stderr);
    } else r = fgets(t, (int)n, stdin);
    if (r) t[strcspn(t, "\r\n")] = 0;
    return r ? 0 : -1;
}

int plat_file_remove(const char *path)
{
    wchar_t w[1200];
    return wide_path(path, w, 1200) && DeleteFileW(w) ? 0 : -1;
}

int plat_dir_list(const char *dir, void (*found)(void *ctx, const char *name, int64_t size, int64_t utc), void *ctx)
{
    char all[1200], name[MAX_PATH * 3];
    wchar_t w[1200];
    WIN32_FIND_DATAW f;
    int n = 0;
    snprintf(all, sizeof all, "%s\\*", dir);
    HANDLE h = wide_path(all, w, 1200) ? FindFirstFileW(w, &f) : INVALID_HANDLE_VALUE;
    if (h == INVALID_HANDLE_VALUE) return -1;
    do {
        if (f.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        if (!WideCharToMultiByte(CP_UTF8, 0, f.cFileName, -1, name, sizeof name, NULL, NULL)) continue;
        int64_t t = (int64_t)f.ftLastWriteTime.dwHighDateTime << 32 | f.ftLastWriteTime.dwLowDateTime;
        found(ctx, name, (int64_t)f.nFileSizeHigh << 32 | f.nFileSizeLow, t / 10000000 - 11644473600LL);
        n++;
    } while (FindNextFileW(h, &f));
    FindClose(h);
    return n;
}

int plat_file_append(const char *path, const char *older, long long max, const char *head, const char *text)
{
    wchar_t w[1200], o[1200];
    char name[96], last = '\n';
    unsigned h = 2166136261u;
    if (!wide_path(path, w, 1200) || !wide_path(older, o, 1200)) { SetLastError(ERROR_PATH_NOT_FOUND); return -1; }
    for (const char *s = path; *s; s++) h = (h ^ (unsigned char)((*s == '/' ? '\\' : *s) | 0x20)) * 16777619u;
    snprintf(name, sizeof name, "Local\\lbe-mini-gpsdo-control-append-%08x", h);
    HANDLE m = CreateMutexA(NULL, FALSE, name), f = INVALID_HANDLE_VALUE;
    DWORD r = m ? WaitForSingleObject(m, 2000) : WAIT_FAILED, err = 0;
    int mine = r == WAIT_OBJECT_0 || r == WAIT_ABANDONED, ok = 0;
    LARGE_INTEGER size = { 0 };
    for (int again = 0; again < 2; again++) {
        /* FILE_APPEND_DATA alone (no FILE_WRITE_DATA): every write goes to the end, whoever else writes */
        f = CreateFileW(w, FILE_APPEND_DATA | GENERIC_READ | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (f == INVALID_HANDLE_VALUE || !GetFileSizeEx(f, &size)) break;
        if (again || !mine || size.QuadPart <= max) break;
        CloseHandle(f);
        MoveFileExW(w, o, MOVEFILE_REPLACE_EXISTING);
    }
    if (f != INVALID_HANDLE_VALUE) {
        DWORD got = 0;
        OVERLAPPED at = { 0 };
        size_t n = strlen(head) + strlen(text) + 2;
        char *b = malloc(n);
        if (size.QuadPart > 0) {
            at.Offset = (DWORD)(ULONGLONG)(size.QuadPart - 1);
            at.OffsetHigh = (DWORD)((ULONGLONG)(size.QuadPart - 1) >> 32);
            if (!ReadFile(f, &last, 1, &got, &at) || !got) last = '\n';
        }
        if (b) {
            int k = snprintf(b, n, "%s%s%s", size.QuadPart ? "" : head, last == '\n' ? "" : "\n", text);
            ok = WriteFile(f, b, (DWORD)k, &got, NULL) && got == (DWORD)k;
        }
        err = GetLastError();
        free(b);
        CloseHandle(f);
    } else err = GetLastError();
    if (mine) ReleaseMutex(m);
    if (m) CloseHandle(m);
    SetLastError(err);
    return ok ? 0 : -1;
}

typedef struct { HANDLE m[2]; } dir_lock_t;

/* The full path of dir with backslashes, in dir's own encoding, so that a full path comes out as it is. */
static void full_dir(const char *dir, char *out, int n)
{
    wchar_t w[1200], full[1200];
    UINT cp = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, dir, -1, w, 1200) ? CP_UTF8 : CP_ACP;
    DWORD k = wide_path(dir, w, 1200) ? GetFullPathNameW(w, 1200, full, NULL) : 0;
    if (!k || k >= 1200 || !WideCharToMultiByte(cp, 0, full, -1, out, n, NULL, NULL)) snprintf(out, (size_t)n, "%s", dir);
    size_t e = strlen(out);
    while (e > 3 && out[e - 1] == '\\') out[--e] = 0;
}

/* Two mutexes: the Windows app names its own after the text it was given, whatever that is; the full path makes
   different spellings one folder. They are usually the same one, which its owner may take twice. */
int plat_dir_lock(const char *dir, void **lock)
{
    char full[3600];
    dir_lock_t *l = calloc(1, sizeof *l);
    int rc = l ? 1 : -1;
    *lock = NULL;
    full_dir(dir, full, sizeof full);
    for (int i = 0; i < 2 && rc == 1; i++) {
        unsigned h = 2166136261u;                              /* the app's hash_str(): both name the same mutex */
        char name[96];
        for (const char *s = i ? full : dir; *s; s++) h = (h ^ (unsigned char)(*s | 0x20)) * 16777619u;
        snprintf(name, sizeof name, "Local\\lbe-mini-gpsdo-control-history-%08x", h);
        HANDLE m = CreateMutexA(NULL, FALSE, name);
        DWORD r = m ? WaitForSingleObject(m, 0) : WAIT_FAILED;
        if (r == WAIT_OBJECT_0 || r == WAIT_ABANDONED) l->m[i] = m;
        else {
            DWORD err = GetLastError();
            if (m) CloseHandle(m);
            rc = r == WAIT_TIMEOUT ? 0 : -1;
            SetLastError(err);
        }
    }
    if (rc == 1) *lock = l;
    else { DWORD err = GetLastError(); plat_dir_unlock(l); SetLastError(err); }
    return rc;
}

void plat_dir_unlock(void *lock)
{
    dir_lock_t *l = lock;
    for (int i = 0; l && i < 2; i++) if (l->m[i]) { ReleaseMutex(l->m[i]); CloseHandle(l->m[i]); }
    free(l);
}

/* Only a Raspberry Pi says these. */
int plat_boot(char *id, size_t n, double *up_s) { (void)id; (void)n; (void)up_s; return 0; }
int plat_boot_by_power(void) { return -1; }
int plat_supply_low(void) { return -1; }
