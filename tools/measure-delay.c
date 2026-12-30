/* Copyright (c) 2026, Martin Niec, Stratuo. SPDX-License-Identifier: BSD-3-Clause */
/* How late does GPS time arrive over USB? Times every NAV-PVT message from the real device and
   asks internet NTP servers for the time, both against the PC's steady counter.
   Switches NAV-PVT on while running and off at the end; changes nothing else.

   gcc -m64 -O2 -Wall -Wno-unused-function -I../cli -o measure-delay.exe measure-delay.c -lhid -lsetupapi -lws2_32 -static
   measure-delay [seconds] > samples.csv

   Output, times in 100 ns:
     G,counter,utc_minus_counter,fix,valid,satellites,reports,utc_minus_counter_at_first_report
     N,counter,utc_minus_counter,round_trip,server  */
#define MINIGPS_NO_MAIN
#include "lbe-mini-gpsdo-control-cli.c"

#define NTP_EVERY 10000          /* ms between rounds; polite to public servers */

static const char *const servers[] = { "time.cloudflare.com", "time.google.com", "pool.ntp.org", "time.windows.com" };

static long long from_stamp(const unsigned char *p)
{
    uint32_t sec = (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
    uint32_t frac = (uint32_t)p[4] << 24 | (uint32_t)p[5] << 16 | (uint32_t)p[6] << 8 | p[7];
    return (long long)sec * 10000000 + (long long)(((unsigned long long)frac * 10000000) >> 32);
}

static void ask(const char *host)
{
    struct hostent *h = gethostbyname(host);
    if (!h || h->h_addrtype != AF_INET) { fprintf(stderr, "no address for %s\n", host); return; }
    struct sockaddr_in a = { 0 };
    a.sin_family = AF_INET;
    a.sin_port = htons(123);
    memcpy(&a.sin_addr, h->h_addr_list[0], 4);
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    DWORD timeout = 1000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof timeout);
    unsigned char q[48] = { 0x23 }, r[48];                     /* version 4 client */
    if (!connect(s, (struct sockaddr *)&a, sizeof a)) {
        long long t1 = mono_100ns();
        /* a random-looking stamp, echoed back, ties the reply to this request */
        memcpy(q + 40, &t1, 8);
        if (send(s, (const char *)q, 48, 0) == 48 && recv(s, (char *)r, 48, 0) == 48) {
            long long t4 = mono_100ns();
            if ((r[0] & 7) == 4 && r[0] >> 6 != 3 && r[1] >= 1 && r[1] <= 15 && !memcmp(r + 24, q + 40, 8)) {
                long long t2 = from_stamp(r + 32), t3 = from_stamp(r + 40);
                printf("N,%lld,%lld,%lld,%s\n", (t1 + t4) / 2, ((t2 - t1) + (t3 - t4)) / 2,
                       (t4 - t1) - (t3 - t2), host);
            }
        }
    }
    closesocket(s);
}

static DWORD WINAPI ntp_asker(void *arg)
{
    (void)arg;
    while (!g_stop) {
        for (int i = 0; i < (int)(sizeof servers / sizeof servers[0]) && !g_stop; i++) { ask(servers[i]); Sleep(200); }
        for (int i = 0; i < NTP_EVERY / 100 && !g_stop; i++) Sleep(100);
    }
    return 0;
}

int main(int argc, char **argv)
{
    int seconds = argc > 1 ? atoi(argv[1]) : 300;
    WSADATA w;
    WSAStartup(MAKEWORD(2, 2), &w);
    setvbuf(stdout, NULL, _IOLBF, 4096);
    dev_t_ d;
    if (dev_open(&d, NULL)) return 1;
    SetConsoleCtrlHandler(on_ctrl, TRUE);
    SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);
    if (ubx_enable(&d, 0x07, 1)) { dev_close(&d); return 1; }
    HANDLE asker = CreateThread(NULL, 0, ntp_asker, NULL, 0, NULL);

    ubx_t u = { 0 };
    gpsstate_t g = { 0 };
    long long seen = 0, first = 0;
    int reports = 0, rc = 0;
    DWORD start = GetTickCount();
    while (!g_stop && GetTickCount() - start < (DWORD)seconds * 1000) {
        int r = input_read(&d, 100);
        if (r < 0) { fprintf(stderr, "Read error %lu\n", GetLastError()); rc = 1; break; }
        if (r != 1 || !(d.inbuf[2] & 0x80)) continue;
        long long arrived = mono_100ns();
        if (u.state) reports++;                                /* continues a message */
        for (int i = 3; i < d.in_len; i++) {
            int idle = !u.state;
            ubx_feed(&u, d.inbuf[i], &g);
            if (idle && u.state) { first = arrived; reports = 1; }
            if (g.pvt_mono != seen) {
                seen = g.pvt_mono;
                SYSTEMTIME st = { 0 };
                FILETIME ft;
                st.wYear = (WORD)g.year; st.wMonth = (WORD)g.mon; st.wDay = (WORD)g.day;
                st.wHour = (WORD)g.hh; st.wMinute = (WORD)g.mm; st.wSecond = (WORD)g.ss;
                if (!SystemTimeToFileTime(&st, &ft)) continue;
                long long utc = (long long)((unsigned long long)ft.dwHighDateTime << 32 | ft.dwLowDateTime)
                                - NTP_1900 + g.nano / 100;
                printf("G,%lld,%lld,%d,%d,%d,%d,%lld\n", g.pvt_mono, utc - g.pvt_mono, g.fix_ok ? g.fix : 0,
                       g.valid, g.num_sv, reports, utc - first);
            }
        }
    }
    InterlockedExchange(&g_stop, 1);
    WaitForSingleObject(asker, 5000);
    ubx_enable(&d, 0x07, 0);
    dev_close(&d);
    WSACleanup();
    return rc;
}
