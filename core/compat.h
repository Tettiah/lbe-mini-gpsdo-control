/*
 * compat.h - fixed-size and helper types for the portable code of LBE-Mini GPSDO Control
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../license.txt)
 *
 * The core still uses a few Windows type names (DWORD, BYTE, ...). On a normal Windows build they
 * come from the Windows headers, as before. With -DLBE_STRICT (or on any other system) no Windows
 * header is included and the names are defined here with the same sizes, so the core can be
 * checked for Win32 use:  gcc -DLBE_STRICT -fsyntax-only ... lbe-mini-gpsdo-control-core.c
 * New code should use the <stdint.h> types instead.
 */
#ifndef LBE_COMPAT_H
#define LBE_COMPAT_H

#if defined(_WIN32) && !defined(LBE_STRICT)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <windows.h>

#else /* LBE_STRICT or not Windows: no Windows header at all */

#include <stdint.h>

#ifdef _WIN32
typedef unsigned long      DWORD;      /* 32 bits on Windows, also on x64 (LLP64) */
#else
typedef uint32_t           DWORD;      /* tick counts wrap at 32 bits, as GetTickCount() */
#endif
typedef long               LONG;       /* the plat_atomic_* functions and printf("%ld") take long */
typedef unsigned char      BYTE;
typedef int                BOOL;
typedef unsigned short     USHORT;
typedef unsigned short     WORD;
typedef unsigned int       UINT;
typedef unsigned long long ULONGLONG;

#ifndef MAX_PATH
#define MAX_PATH 260
#endif
#ifndef TRUE
#define TRUE  1
#define FALSE 0
#endif

#endif /* LBE_STRICT */

#include <stdint.h>
#include <string.h>

/* Case-insensitive compare: the C library's own names on Windows, as the code used before. */
#ifdef _WIN32
#ifndef strcasecmp
#define strcasecmp  _stricmp
#endif
#ifndef strncasecmp
#define strncasecmp _strnicmp
#endif
#else
#include <strings.h>
#endif

#endif /* LBE_COMPAT_H */
