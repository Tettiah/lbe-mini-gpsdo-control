/*
 * plat.h - platform layer of LBE-Mini GPSDO Control
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../license.txt)
 *
 * Everything the core (../core/lbe-mini-gpsdo-control-core.c) needs from the operating system:
 * USB HID, clocks, sleep, threads, a reader-writer lock, atomics, sockets, the console, the
 * alert actions and diagnostics. plat-win.c implements it with the Win32 code the core used
 * up to 1.0.2: the same calls, in the same order, with the same timings. plat-linux.c implements it
 * for Linux.
 *
 * Not a public interface. This header includes no system header beyond the C library, so a
 * file that uses only it and compat.h can be compiled with -DLBE_STRICT (no Windows header).
 *
 * Error reporting: no function here prints anything (the core's output goes through its lbe_io_t
 * hooks, to the console or the app's terminal). A function that fails leaves the system's
 * error number for plat_last_error() or plat_sock_error(), as GetLastError() did before.
 */
#ifndef LBE_PLAT_H
#define LBE_PLAT_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/* ---- Errors ---- */

unsigned long plat_last_error(void);            /* the error of the last failed call (GetLastError) */
void plat_set_last_error(unsigned long e);      /* for this thread: an error another thread has seen */

/* ---- USB HID ---- */

typedef struct {
    char     path[512];                         /* what plat_hid_open() takes */
    char     serial[192];                       /* as the device reports it, in UTF-8 */
    char     product[384];                      /* in UTF-8; "mini GPS Reference Clock" if the device gives none */
    uint16_t version;                           /* firmware, 0x0117 = 1.17 */
} plat_hid_info_t;

typedef struct plat_hid plat_hid_t;             /* an open device */

/* Fills out[] with the present devices with this vendor and product ID; returns how many (up to max).
   The product string is asked for up to three times, 20 ms apart: it can fail while the device is
   busy after a write. */
int  plat_hid_enum(uint16_t vid, uint16_t pid, plat_hid_info_t *out, int max);

/* Why this build has no USB support at all (-DLBE_NO_HID, plat-linux.c), else NULL. */
#ifdef _WIN32
#define plat_hid_unavailable() ((const char *)NULL)
#else
const char *plat_hid_unavailable(void);
#endif

enum { PLAT_HID_OPEN_FAILED = -1,               /* the device cannot be opened: plat_last_error() says why */
       PLAT_HID_CAPS_FAILED = -2 };             /* opened, but its report sizes cannot be read */

/* Opens a device for reading and writing (shared). *in_len and *feat_len get the input and feature
   report sizes in bytes, report ID included. Returns 0 or one of the codes above. */
int  plat_hid_open(const char *path, plat_hid_t **out, uint16_t *in_len, uint16_t *feat_len);

/* For a program that keeps the device open for others (a service, the app, tui), once it is open: 0 = no other such
   program has it, -1 = another one has. Held until plat_hid_close(). Linux: flock() on a second descriptor of path,
   because hidraw lets any number of programs open the device and the control channels of two accounts do not see each
   other; a command that opens the device by itself (--direct) does not ask. Windows: always 0. */
int  plat_hid_own(plat_hid_t *h, const char *path);

/* Cancels a pending read and waits for it, then closes. NULL is allowed. */
void plat_hid_close(plat_hid_t *h);

/* Sends a feature report (buf[0] = report ID). A failed send is repeated, up to tries times in all,
   after 100 ms, 200 ms, ...; after a send that worked it waits 5 ms. 0 = sent, -1 = failed. */
int  plat_hid_set_feature(plat_hid_t *h, const uint8_t *buf, int len, int tries);

/* Reads a feature report into buf (len bytes, report ID in buf[0]). 0 = read, -1 = failed. */
int  plat_hid_get_feature(plat_hid_t *h, uint8_t *buf, int len);

/* Waits up to ms for one input report into buf. 1 = got one, 0 = timeout, -1 = error.
   A read that times out stays pending and is completed by the next call, which must pass the
   same buffer: the report lands in it as soon as it comes. */
int  plat_hid_read(plat_hid_t *h, uint8_t *buf, int len, uint32_t ms);

/* ---- Time ---- */

uint32_t plat_tick_ms(void);                    /* ms since start-up; wraps after 49.7 days (GetTickCount) */
uint64_t plat_tick64_ms(void);                  /* the same without the wrap */
int64_t  plat_mono_100ns(void);                 /* steady counter in 100 ns; never jumps with the time of day */
int64_t  plat_utc_100ns(void);                  /* UTC now in 100 ns since 1601-01-01 (a Windows FILETIME) */

/* Broken-down time; 16-bit fields as a Windows SYSTEMTIME (a value stored in it is cut to 16 bits). */
typedef struct { uint16_t year, mon, day, hour, min, sec, ms; } plat_tm_t;

void plat_utc_tm(plat_tm_t *t);                 /* UTC now, broken down */
void plat_local_tm(plat_tm_t *t);               /* local time now, broken down */
int  plat_100ns_to_tm(int64_t t, plat_tm_t *out);          /* 100 ns since 1601 -> date; 1 = done */
int  plat_tm_to_100ns(const plat_tm_t *t, int64_t *out);   /* date -> 100 ns since 1601; 0 if not a date */

int  plat_clock_synced(void);                  /* 1 = the system calls its clock right (Linux: set by NTP or the like;
                                                  0 also if that may not be asked); Windows: always 1 */
int  plat_utc_to_local(int64_t t, plat_tm_t *out);         /* 100 ns since 1601 in UTC -> local time then, with the
                                                              daylight saving of that day; 1 = done */

void plat_sleep_ms(uint32_t ms);

/* ---- Threads, lock and atomics ---- */

#ifdef _WIN32
#define PLAT_THREAD_CALL __stdcall
#else
#define PLAT_THREAD_CALL
#endif
/* A thread function: PLAT_THREAD_FN(name) { ...; return 0; } */
typedef unsigned long (PLAT_THREAD_CALL *plat_thread_fn)(void *arg);
#define PLAT_THREAD_FN(name) static unsigned long PLAT_THREAD_CALL name(void *arg)

typedef void *plat_thread_t;

int  plat_thread_start(plat_thread_t *t, plat_thread_fn fn, void *arg);   /* 0 = started */
void plat_thread_raise_priority(plat_thread_t t);   /* a little above normal, for time stamps */
void plat_thread_join(plat_thread_t t);             /* waits for it to end, then releases it */
void plat_thread_detach(plat_thread_t t);           /* releases it; it runs on by itself */

#ifdef _WIN32
typedef struct { void *opaque; } plat_rwlock_t;     /* an SRWLOCK */
#define PLAT_RWLOCK_INIT { 0 }
#else
#include <pthread.h>
typedef pthread_rwlock_t plat_rwlock_t;
#define PLAT_RWLOCK_INIT PTHREAD_RWLOCK_INITIALIZER
#endif

void plat_rwlock_write(plat_rwlock_t *l);
void plat_rwlock_write_done(plat_rwlock_t *l);
void plat_rwlock_read(plat_rwlock_t *l);
void plat_rwlock_read_done(plat_rwlock_t *l);

long plat_atomic_xchg(volatile long *p, long v);    /* returns the old value */
long plat_atomic_inc(volatile long *p);             /* returns the new value */
long plat_atomic_dec(volatile long *p);             /* returns the new value */

/* ---- Sockets (IPv4) ---- */

#ifdef _WIN32
typedef uintptr_t plat_sock_t;                      /* a SOCKET */
#define PLAT_SOCK_INVALID (~(plat_sock_t)0)          /* INVALID_SOCKET */
#define PLAT_SOCK_EINVAL  10022                      /* WSAEINVAL */
#else
typedef int plat_sock_t;
#define PLAT_SOCK_INVALID (-1)
#define PLAT_SOCK_EINVAL  22                         /* EINVAL */
#endif

typedef struct { uint8_t ip[4]; uint16_t port; } plat_addr_t;   /* ip in network order, port in host order */

int  plat_net_init(void);                           /* 0, or the error; pair each 0 with plat_net_done() */
void plat_net_done(void);

/* Listening TCP socket on 127.0.0.1, or on every interface when lan is set; nonblocking. No other
   program may take the port over while it is open (exclusive use on Windows). PLAT_SOCK_INVALID on
   failure, with the error kept for plat_sock_error(). */
plat_sock_t plat_tcp_listen(int port, int lan, int backlog);

/* A waiting connection, made nonblocking; PLAT_SOCK_INVALID when there is none. from may be NULL. */
plat_sock_t plat_tcp_accept(plat_sock_t listener, plat_addr_t *from);

/* UDP socket bound like plat_tcp_listen() (blocking; use plat_sock_wait()). */
plat_sock_t plat_udp_open(int port, int lan);

int  plat_sock_recv(plat_sock_t s, void *buf, int len);         /* bytes, 0 = closed, -1 = error */
int  plat_sock_send(plat_sock_t s, const void *buf, int len);   /* bytes sent, -1 = error */
int  plat_sock_recvfrom(plat_sock_t s, void *buf, int len, plat_addr_t *from);
int  plat_sock_sendto(plat_sock_t s, const void *buf, int len, const plat_addr_t *to);
int  plat_sock_wait(plat_sock_t s, int ms);         /* > 0 when there is something to read */
int  plat_resolve(const char *host, uint8_t ip[4]); /* a name or address to IPv4; 0 = done. Can take seconds */
int  plat_sock_error(void);                         /* the error of the last failed socket call */
int  plat_sock_would_block(void);                   /* 1 when that error only means "nothing yet" */
void plat_sock_shutdown_send(plat_sock_t s);
void plat_sock_close(plat_sock_t s);

/* This computer's IPv4 addresses, separated by spaces, without loopback and link-local ones.
   Call only between plat_net_init() and plat_net_done(). */
void plat_lan_addresses(char *t, size_t n);

/* ---- Local control channel ---- */

/* A stream between programs of the same user on this computer: a Unix socket on Linux, a named pipe on
   Windows. The simulator (sim) has a name of its own, so simulated and real programs never meet.
     Linux    $XDG_RUNTIME_DIR/lbe-mini-gpsdo-control[-sim].sock, mode 0600; for the system service
              /run/lbe-mini-gpsdo-control/control[-sim].sock, mode 0660 with the service's group
     Windows  \\.\pipe\lbe-mini-gpsdo-control-<user SID>[-sim], this user and this computer only */
typedef struct plat_ctl plat_ctl_t;             /* the service's end, waiting for clients */
typedef struct plat_conn plat_conn_t;           /* one connection, either end */

enum { PLAT_CTL_BUSY = -1,                      /* another service answers there */
       PLAT_CTL_FAILED = -2,                    /* plat_last_error() says why */
       PLAT_CTL_NO_DIR = -3 };                  /* no private folder for the socket (Linux) */

int  plat_ctl_listen(plat_ctl_t **out, int sim, int system);        /* 0 or a code above */
void plat_ctl_name(const plat_ctl_t *c, char *t, size_t n);         /* its name, for messages */
plat_conn_t *plat_ctl_accept(plat_ctl_t *c);    /* a waiting client, NULL when there is none; never blocks */
void plat_ctl_close(plat_ctl_t *c);             /* NULL is allowed */

/* Client: 1 = connected, 0 = no service is running, -1 = one is there but cannot be used, -2 = the system service is
   there, but this user is not in its group (Linux). Waits up to 4 s for one that is too busy to take the connection. */
int  plat_ctl_connect(plat_conn_t **out, int sim);
void plat_ctl_give_up_on(volatile long *flag);  /* that wait ends as soon as *flag is set */

/* Waits up to ms: bytes read, 0 = nothing yet, -1 = closed or error. */
int  plat_conn_recv(plat_conn_t *c, void *buf, int len, uint32_t ms);
/* Sends all of buf within ms: 0 = sent, -1 = closed, or the other end does not read (then close it). */
int  plat_conn_send(plat_conn_t *c, const void *buf, int len, uint32_t ms);
void plat_conn_close(plat_conn_t *c);

/* One sample for chrony's "refclock SOCK": at system time utc (100 ns since 1601) the true time was offset
   seconds later. leap: 0 none, 1 a second is added at the end of this UTC day, 2 one is left out. 0 = sent,
   -1 = not (plat_last_error(); always on Windows). */
int  plat_refclock_send(const char *path, int64_t utc, double offset, int leap);

/* Runs a program without a shell and takes its standard output (NUL-terminated, cut at n - 1 bytes; standard error is
   dropped). argv ends with NULL; no argument may hold a quotation mark. Returns its exit code, -1 = not started
   (plat_last_error()), -2 = it took longer than timeout_ms and was ended. */
int  plat_run_capture(const char *const *argv, char *out, size_t n, uint32_t timeout_ms);

/* ---- Console ---- */

void plat_console_on_break(volatile long *flag);    /* Ctrl+C, Ctrl+Break, closing (Linux: SIGINT, SIGTERM,
                                                       SIGHUP): set *flag to 1 */
int  plat_stdout_is_pipe(void);
int  plat_stdout_pipe_gone(void);                   /* 1 once the pipe's reader has ended */
int  plat_stdin_is_terminal(void);                  /* a person can answer: not a pipe, a file or NUL */
int  plat_file_is_chardev(FILE *f);                 /* CON, NUL and the like */
void plat_console_utf8(void);                       /* console output in UTF-8, put back at exit */
void plat_beep_warning(void);

/* ---- Full-screen terminal (the tui command) ---- */

/* Plain VT/xterm sequences, no curses. plat_term_open() needs a terminal on both standard input and
   output: Linux puts it in raw mode (termios: no echo, no line editing, no signals from keys, so
   Ctrl+C arrives as byte 3); Windows switches the console to virtual-terminal input and output. It
   registers plat_term_close() with atexit(). 0 = done, -1 = not a terminal (nothing changed). */
int  plat_term_open(void);
void plat_term_close(void);                     /* puts the terminal back as it was; safe to call again */
int  plat_term_size(int *cols, int *rows);      /* 1 = known (ioctl, console buffer), 0 = not known */
void plat_term_on_resize(volatile long *flag);  /* SIGWINCH or a console size event: set *flag to 1 */
/* Waits up to ms for key bytes (escape sequences as the terminal sends them): count, 0 = none, -1 = gone. */
int  plat_term_read(char *buf, int n, uint32_t ms);
int  plat_term_write(const char *buf, int n);   /* all of it: 0 = written, -1 = the terminal is gone */
int  plat_term_utf8(void);                      /* 1 when the terminal takes UTF-8 (the locale says so; Windows: unless it says otherwise) */

/* ---- Alert actions ---- */

/* Writes line to the system log (Windows Event Log, syslog) under source: a warning when raised, else
   information. 0 = done. */
int  plat_event_log(const char *source, int raised, const char *line);

/* Starts command through the system shell, without a window and without waiting, with GPSDO_ALERT
   (the line) and GPSDO_RAISED (1 or 0) in its environment. 0 = started. */
int  plat_run_alert(const char *command, int raised, const char *line);

/* 1 when url is an http:// or https:// address with a host. */
int  plat_http_url_ok(const char *url);

/* Posts body to url and waits for the answer (about 12 s at most); redirects are not followed.
   type is the Content-Type; headers: more lines "Name: value", ended by NULL (NULL = none); one with a control
   character in it (a line break) is refused. agent is the User-Agent (ASCII).
   Returns the HTTP status code, or -1 with err filled in. */
int  plat_http_post(const char *url, const char *type, const char *const *headers, const char *body, const char *agent,
                    char *err, size_t errn);
/* The same with type application/json and no other headers. */
int  plat_http_post_json(const char *url, const char *json, const char *agent, char *err, size_t errn);

/* ---- Diagnostics and files ---- */

void   plat_os_version(char *t, size_t n);          /* e.g. "Windows 10.0 build 26100"; on Linux the
                                                       kernel and the board, up to about 150 characters */
size_t plat_temp_dir(char *p, size_t n);            /* the temporary folder with a trailing separator;
                                                       returns its length (as GetTempPath), 0 = none */

/* The folder for the program's own files, without a separator at the end, not created: Windows
   %LOCALAPPDATA%\lbe-mini-gpsdo-control; Linux $XDG_DATA_HOME or ~/.local/share, system: the service's
   StateDirectory, else /var/lib/lbe-mini-gpsdo-control. 0 = none. */
int    plat_data_dir(char *t, size_t n, int system);

/* GPSDO_SIM_CHANNEL (letters and digits, up to 16) gives a simulator run a control channel of its own, so tests can
   run side by side; never used with a real device. Returns "" or "-NAME". */
const char *plat_sim_channel(char *t, size_t n);

/* The history file's needs. Paths are UTF-8 (Windows: or, when they are not valid UTF-8, the system's code page). */
FILE *plat_fopen(const char *path, const char *mode);         /* Linux: a new file is not readable for others (0640).
                                                                 NULL = failed, errno says why on both */
int  plat_make_dirs(const char *path);              /* with its parents, new ones for this user only; 0 = it is there */
int  plat_file_sync(FILE *f);                       /* flushed; on Linux also on the disk (fsync). 0 = done */
int  plat_file_there(const char *path);             /* 1 = something has this name, readable or not */
int  plat_write_private(const char *path, const char *text);       /* in one step; for the owner of the folder only (Linux: 0600) */
int  plat_is_root(void);                            /* Linux: this is root */
/* This start of the computer: a name that no other start has, and the seconds since then. 0 = not known (Windows). */
int  plat_boot(char *id, size_t n, double *up_s);
int  plat_boot_by_power(void);                      /* Raspberry Pi: 1 = it started because its power came on, 0 = another reset, -1 = not known */
int  plat_supply_low(void);                         /* Raspberry Pi: 1 = the supply voltage is or was just now too low, 0 = no, -1 = not known */
int  plat_random(void *p, size_t n);                /* for keys; 0 = done */
int  plat_ask_secret(const char *prompt, char *t, size_t n);       /* not shown while it is typed; a pipe gives a line. 0 = done */
int  plat_file_replace(const char *from, const char *to);      /* renames, over an existing file; 0 = done */
int  plat_file_remove(const char *path);
/* The ordinary files of a folder: found() gets name, size and when it was last written (UTC, seconds since 1970), in no
   order. Returns how many, -1 = the folder is not there or cannot be read. */
int  plat_dir_list(const char *dir, void (*found)(void *ctx, const char *name, int64_t size, int64_t utc), void *ctx);
/* Adds text to a file in one piece, also while other threads and programs do. head goes first into a new file; a last
   line that was cut off is ended first. A file longer than max bytes is renamed to older (over an earlier one) and a
   new one begun; if that cannot be done now, the file grows on. 0 = written. */
int  plat_file_append(const char *path, const char *older, long long max, const char *head, const char *text);

/* The right to write the history in a folder, for one program at a time, until it is given back or the program
   ends. Linux: flock() on DIR/history.lock (the file stays); Windows: the Windows app's named mutex for that
   folder, named after the text as given and after the folder's full path, so C:/x and C:\x are one folder. It
   belongs to the calling thread: give it back on the same one. 1 = got it, 0 = another program has it, -1 = not
   possible (plat_last_error()). */
int  plat_dir_lock(const char *dir, void **lock);
void plat_dir_unlock(void *lock);                   /* NULL is allowed */

#endif /* LBE_PLAT_H */
