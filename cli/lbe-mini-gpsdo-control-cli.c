/*
 * lbe-mini-gpsdo-control-cli - command-line tool for the Leo Bodnar mini GPS reference
 * Version: MINIGPS_VERSION in ../core/lbe-mini-gpsdo-control-core.h
 *
 * Copyright (c) 2026, Martin Niec, Stratuo - https://www.stratuo.com
 * SPDX-License-Identifier: BSD-3-Clause (see ../license.txt)
 *
 * Protocol reverse-engineered from "mini GPS Clock Configuration" v1.10
 * for interoperability. USB HID, VID 0x1DD2 / PID 0x2211.
 *
 * This file is only main(): every command is in the core (../core/lbe-mini-gpsdo-control-core.c),
 * which writes to the console through its default stdio hooks.
 *
 * Build (MSYS2 MINGW64); the resource adds a manifest with the UTF-8 code page, for file names in any letters:
 *   windres lbe-mini-gpsdo-control-cli.rc -O coff -o lbe-mini-gpsdo-control-cli-res.o
 *   gcc -m64 -O2 -Wall -Wextra -o lbe-mini-gpsdo-control-cli.exe lbe-mini-gpsdo-control-cli.c
 *       ../core/lbe-mini-gpsdo-control-core.c ../plat/plat-win.c
 *       lbe-mini-gpsdo-control-cli-res.o -lhid -lsetupapi -lws2_32 -lwinhttp -static
 *
 * Everything that talks to the operating system goes through ../plat/plat.h (Windows: ../plat/plat-win.c).
 * This file uses no Win32 call itself; to check, compile it without any Windows header:
 *   gcc -DLBE_STRICT -fsyntax-only -Wall -Wextra -I.. lbe-mini-gpsdo-control-cli.c
 */
#include "../core/compat.h"
#include "../plat/plat.h"
#include "../core/lbe-mini-gpsdo-control-core.h"

/* The manifest makes argv and file names UTF-8; the console is told so too, so a printed file name
   with Polish or Chinese letters shows as written. Its code page is put back on exit. */
int main(int argc, char **argv)
{
    plat_console_utf8();
    return cli_main(argc, argv);
}
