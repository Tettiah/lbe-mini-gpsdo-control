/*
 * w32-names.h - the three Windows calls the shared chart code (../charts-*.c) still uses, for Linux
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../../license.txt)
 *
 * The chart code was moved out of the Windows app unchanged (phase 7), so it keeps GetTickCount(),
 * GetSystemTimeAsFileTime() and _stricmp(); DWORD comes from ../../core/compat.h. On Windows they are
 * the real ones (compat.h includes <windows.h>); elsewhere, and with -DLBE_STRICT, they are made here from
 * plat.h and the C library, with the same meaning.
 */
#ifndef LBE_W32_NAMES_H
#define LBE_W32_NAMES_H

#if !defined(_WIN32) || defined(LBE_STRICT)      /* LBE_STRICT: the Windows check that no other Windows name is used */
#include <strings.h>

static inline DWORD GetTickCount(void) { return (DWORD)plat_tick_ms(); }

typedef struct { DWORD dwLowDateTime, dwHighDateTime; } FILETIME;   /* 100 ns since 1601-01-01 */
static inline void GetSystemTimeAsFileTime(FILETIME *ft)
{
    uint64_t t = (uint64_t)plat_utc_100ns();
    ft->dwLowDateTime = (DWORD)(t & 0xFFFFFFFFu);
    ft->dwHighDateTime = (DWORD)(t >> 32);
}

#define _stricmp strcasecmp
#endif

#endif /* LBE_W32_NAMES_H */
