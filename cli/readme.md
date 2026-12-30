# lbe-mini-gpsdo-control-cli

Command-line tool of **LBE-Mini GPSDO Control**, for the Leo Bodnar **mini Precision GPS Reference Clock** (USB 1DD2:2211).
It replaces the VB6 "mini GPS Clock Configuration" app and speaks the same USB protocol.
On Windows it is one static executable with no runtime to install; for the Raspberry Pi it is in the package `lbe-mini-gpsdo-control`.

Current version: **1.1.1**, released on 30 December 2026. What it corrects, what is new since 1.0.3, and what was not tried, is in [../changelog.md](../changelog.md).

## Build

MSYS2 MINGW64 shell, from this folder. The commands themselves are in the core, `../core/lbe-mini-gpsdo-control-core.c`, and everything that talks to Windows is in the platform layer, `../plat/plat-win.c`; both are compiled in. The core file `#include`s its other parts from the same folder, so the command names only the first: `-output.c` (plans, writing and checking, read-only, output off), `-timing.c` (ready, clock, leap second, chrony, USB delay, hidden position), `-events.c` (event log, messages, reports; it includes `-history.c` and `-histfile.c`, the long-term history), `-survey.c` (antenna tests, survey, self-test), `-service.c` (`serve` and the control channel), `-web.c`, `-webrun.c`, `-webset.c` and `-webdata.c` (the web app and its API; the page is in `-webpage.h`, made from `../web` by `../tools/web-page.py`) and `-tui.c`, each with `lbe-mini-gpsdo-control` in front.

```
windres lbe-mini-gpsdo-control-cli.rc -O coff -o lbe-mini-gpsdo-control-cli-res.o
gcc -m64 -O2 -Wall -Wextra -o lbe-mini-gpsdo-control-cli.exe lbe-mini-gpsdo-control-cli.c ../core/lbe-mini-gpsdo-control-core.c ../plat/plat-win.c lbe-mini-gpsdo-control-cli-res.o -lhid -lsetupapi -lws2_32 -lwinhttp -static
```

The resource adds `lbe-mini-gpsdo-control-cli.manifest` (UTF-8 code page) and the version information.

The Linux build uses `../plat/plat-linux.c` and `../makefile.linux`. On Raspberry Pi OS (Debian 13, 64-bit), in the project folder:

```
sudo apt install build-essential debhelper pkgconf libhidapi-dev libcurl4-openssl-dev libgtk-4-dev
make -f makefile.linux                    the command line program, in build/linux
make -f makefile.linux deb RELEASE=1      the two packages, in build/deb
```

Without `RELEASE=1` the packages get a version such as `1.1.1+dev20261230.1530` and count as a test build. `NO_GTK=1` leaves out the desktop app and `libgtk-4-dev`. The head of `../makefile.linux` lists the other targets.

## Commands

```
lbe-mini-gpsdo-control-cli list                     connected devices (serial, firmware)
lbe-mini-gpsdo-control-cli info                     output on/off, drive, current frequency plan
lbe-mini-gpsdo-control-cli status [-t SEC] [--sats] live GPS fix, UTC, position, PLL lock, receiver clock drift, time accuracy
lbe-mini-gpsdo-control-cli ready [--after MIN] [--wait] [-t SEC]
                                 has the PLL been locked for MIN minutes (default 15)?
lbe-mini-gpsdo-control-cli clock [-t SEC] [--delay MS]
                                 this computer's clock against GPS time (20 s); sets nothing
lbe-mini-gpsdo-control-cli log [-t SEC] [-i SEC] [-o FILE]
                                 record status to CSV (until Ctrl+C by default)
lbe-mini-gpsdo-control-cli watch [-t SEC]           alert on lost GPS signal, fix or PLL lock
lbe-mini-gpsdo-control-cli events [-n N] [--since YYYY-MM-DD] [-o FILE] [-y] [--system]
                                 the event log, the newest 20 by default (UTC)
lbe-mini-gpsdo-control-cli presets                  frequency presets, usable as e.g. 'set rtlsdr'
lbe-mini-gpsdo-control-cli plan 28.8M [--plan N]    compute a plan only (no device needed)
lbe-mini-gpsdo-control-cli plans 28.8M [-n 1..20]   the best plans for a frequency (default 5)
lbe-mini-gpsdo-control-cli set 10M [-y] [--plan N] [--no-wait]
                                 compute, confirm, write, read back and verify, wait for the PLL
lbe-mini-gpsdo-control-cli sky [-t SEC]             sky plot and table of satellite positions
lbe-mini-gpsdo-control-cli antenna [-t SEC] [--name TEXT]
                                 average signal strength to compare antenna positions; --name saves it
lbe-mini-gpsdo-control-cli antenna --list | --delete N
                                 the saved tests, best first; remove one
lbe-mini-gpsdo-control-cli survey [-t SEC]          average position over a long time (default 172800 s, two days; at least 60)
lbe-mini-gpsdo-control-cli selftest [-t SEC] [-o FILE]
                                 check device, reception and computer (20 s), read-only
lbe-mini-gpsdo-control-cli nmea [-t SEC] [-p PORT] [--lan] [--print]
                                 serve NMEA 0183 over TCP (this PC only unless --lan; port 10110)
lbe-mini-gpsdo-control-cli ntp [-t SEC] [-p PORT] [--lan] [--delay MS]
                                 serve GPS time over NTP (this PC only unless --lan; port 123)
lbe-mini-gpsdo-control-cli http [-t SEC] [-p PORT] [--lan]
                                 status for monitoring tools: /status (JSON), /metrics (port 10111);
                                 a page for a browser or phone at /
lbe-mini-gpsdo-control-cli web-password [off] [--lan]
                                 set the password of the web app of 'serve' (port 10114), which is closed without one
lbe-mini-gpsdo-control-cli ubx [-t SEC] [-p PORT] [--lan]
                                 pass the receiver's UBX messages on over TCP, read-only (port 10112)
lbe-mini-gpsdo-control-cli serve [options]          keep the device open for servers, a log, alerts and other commands
lbe-mini-gpsdo-control-cli tui [-t SEC]             full-screen text dashboard for a terminal or SSH, from 80 x 24
lbe-mini-gpsdo-control-cli chrony-status [--clients]
                                 does chrony use this device, and who takes the time from here (Linux)
lbe-mini-gpsdo-control-cli measure-delay [-t SEC] [--server HOST[:PORT]]...
                                 how late GPS time arrives over USB (600 s, at least 30); sets nothing
lbe-mini-gpsdo-control-cli report FILE              reliability and Allan deviation from a log file (no device needed)
lbe-mini-gpsdo-control-cli report --period week|month [--previous] [--history DIR] [--system]
                                 availability, losses and signal from the long-term history
lbe-mini-gpsdo-control-cli diag                     details for a bug report (no position)
lbe-mini-gpsdo-control-cli save FILE [-y]           save the device's settings to a profile file
lbe-mini-gpsdo-control-cli load FILE [-y] [--no-wait]
                                 apply a profile, then read back and verify, wait for the PLL
lbe-mini-gpsdo-control-cli output on|off [-y]
lbe-mini-gpsdo-control-cli drive 8|16|24|32 [-y]
lbe-mini-gpsdo-control-cli blink on|off             identify a device
lbe-mini-gpsdo-control-cli reg ADDR VALUE --force   raw PLL register write (0-255, decimal or 0x hex)
```

Add `-s SERIAL` before or after the command when more than one device is connected; `--sim` works anywhere on the line. So do `--read-only` (refuse every change of frequency, output, drive and registers; `blink` stays), `--hide-position` (leave the position out) and `--direct` (open the device here even when a service has it).
`COMMAND --help` prints the help. Commands, options and values are checked before the device is opened; an option the command does not take, such as `watch -o`, is refused.

Frequencies take `k`, `M` and `G` suffixes and must be from 365 Hz to 812.5 MHz. They are kept exactly, with up to 9 decimal places (`1000.5`, `10.0000005M`); up to 1.0.3 they were rounded to whole Hz. A period with `s`, `ms`, `us` or `ns` works as well (`100us`, `2.5ms`, `40ns`; about 1.231 ns to 2.739 ms). More decimals are refused.
`--plan N` takes number N of the list that `plans` prints (1 to 20) instead of the first.
`output` and `drive` ask first when standard input is a terminal; `-y` skips the question, and scripts are not asked.

Exit codes:

| Code | Meaning |
|---|---|
| 0 | Done. |
| 1 | Failed, for example no device with that serial, a log file that cannot be opened, a profile for `load` that cannot be read, a write that reads back differently, or a change that `--read-only` refused. |
| 2 | Wrong command line: unknown command or option, an option the command does not take, missing or extra word, bad value, or a configuration file for `serve` that is wrong or cannot be read. Nothing is sent to the device. |
| 3 | `watch` saw an alert, or a condition was never good while it watched. `set` or `load` wrote and verified the settings, but the PLL did not lock within 30 s; a check of `selftest` failed; `chrony-status` found chrony running without using this device. |
| 4 | `ready`: not yet. |

The program stops when its output pipe is closed (for example after `| more`), the servers `http`, `ubx` and `nmea` included; with no output at all it keeps running.
When the console window or the terminal of an SSH session closes, the running command ends by itself: it switches the receiver messages off and finishes its file. Without a terminal (`ssh HOST COMMAND`) `log` and `watch` may run on; `ssh -t` avoids it.
File names may use any letters, for example `log -o "log-łś.csv"` or `report "時計.csv"` (Windows 10 version 1903 or later,
through the UTF-8 manifest); the console shows them as typed.

## Differences from the original app

- Overlapped reads wait for completion instead of re-issuing on a timer.
- `status` asks for both NAV-SAT (u-blox M8 and later) and the legacy NAV-SVINFO, so the satellite view works on newer modules.
  It also shows NAV-CLOCK drift and frequency accuracy. All extra messages are switched off again on exit.
- The divider search is exact and computed directly (no 156 KB table, no hardcoded presets), and it takes well under a second.
  It uses the app's two VCO windows (4.85–5.67 GHz first, then 4.2–6.5 GHz). If no exact plan exists it offers the closest value it finds within about a second, with its deviation; up to 1.0.3 that was the nearest integer frequency.
- Writes are confirmed, then read back and verified. Every field of the plan is compared, the first that differs is named, and `set` and `load` wait up to 30 s for the PLL to lock (`--no-wait` leaves the wait out).

## Logging

`log` writes one CSV row every `-i` seconds (default 1) and prints only alerts and recoveries (and a hint if there is no signal or lock after start-up).
Without `-o` the file is `lbe-mini-gpsdo-control-log-<date>-<time>.csv`; an existing file is added to, starting on a new line if its last line was cut off.
A field is left blank when no data has arrived for 5 seconds. Logs contain your position, unless `--hide-position` leaves it out.

## Alerts

`watch` and `log` report lost GPS signal, fix and PLL lock, and recovery. `--hold SEC` (default 3) sets how long a
change must last (0 to 3600); `--beep` adds a sound. On each alert and recovery `--event-log` writes to the Windows Event Log (`--syslog` to the system log on Linux), `--run "COMMAND"` runs a command and `--webhook URL` posts a message. `watch` exits with code 3 after any alert, or if a condition was never good while it watched.

More limits, 0 = off and off unless set: `--min-sats N` (fewer satellites in use, 0 to 50), `--min-signal DBHZ` (mean signal of the satellites in use, 0 to 60) and `--max-holdover MIN` (0 to 10080).
The first two wait while signal or fix is lost and for 30 s after. `--webhook-format auto|json|ntfy` chooses the message: `auto` posts readable text when the host begins with `ntfy.`, JSON to all others.

Test with the simulator: set `GPSDO_SIM_FAULT=12,8` to lose everything 12 s after start, for 8 s.

## Service, web app, event log and reports

`serve` keeps the device open; the commands that need the device then run through it instead of finding it busy (on Windows over a named pipe for this user), and both apps show live data through it. It takes `--nmea`, `--http`, `--ubx` and `--ntp` (a port, `on` or `off`), `-o FILE` with `-i SEC` for a CSV log, `--history DIR|on|off` for the long-term history, `--config FILE` for a file of `key=value` lines (example: `../plat/lbe-mini-gpsdo-control.conf`), and on Linux `--chrony SOCKET` and `--system`. With more than one device it uses the one that `-s` or `serial=` names, else the one chosen in the web app, else the first. On Windows and with `--sim` the history is kept only when a folder is named.

The web app is a page for a browser with every page of the Windows app, and an API: port 10114 (`--web PORT|off`), closed until `web-password` sets a password, for this computer only unless `web-password --lan` was given. It is plain HTTP, for a local network. See [../docs/web-api.md](../docs/web-api.md).

`tui` shows the output frequency with up to 9 decimals. It draws with ASCII characters when the locale is not UTF-8 (on Windows: when `LC_ALL`, `LC_CTYPE` or `LANG` says so, for example `LC_ALL=C`), and without colours when `NO_COLOR` is set.

`serve` also takes these; all of them are off unless given:

| Option | Meaning |
|---|---|
| `--alerts` | Alerts from the service, with the options of `watch` except `--beep`. Clients cannot add actions, and an app beside the service leaves them to it. |
| `--heartbeat HOURS` | A "still running" message through the same actions every 1 to 168 hours, the first after one period. |
| `--report week\|month` | A text file in `reports` in the data folder when a week (from Monday) or month has ended, by local time. Needs the long-term history. |
| `--report-send` | Also send the main figures to the webhook, which must be given. |
| `--output-off-after MIN` | Switch the output off when the PLL has been without lock for 1 to 1440 minutes (`on` is 30) after it had been locked. It is not switched on again. |
| `--read-only`, `--hide-position` | As above, for the clients too. |
| `--nmea-lan`, `--http-lan`, `--ubx-lan`, `--ntp-lan yes\|no` | `--lan` for one server only. |
| `--auto-connect PROFILE`, `--auto-connect-serial SERIAL` | Apply a profile kept by the service when it opens the device; with a serial number only to that device. |
| `--auto-time HH:MM`, `--auto-time-profile PROFILE` | Apply a profile once a day at this local time. |
| `--web-settings no` | The web app shows the settings but cannot change them. |

`--ready-after MIN` (1 to 1440, default 15) sets when the device counts as ready, for `ready` and the status server. `ready` is a rule of time, not a measurement; without a service it counts from its own start.

The data folder is `%LOCALAPPDATA%\lbe-mini-gpsdo-control` (Linux: `~/.local/share/lbe-mini-gpsdo-control`, for the system service `/var/lib/lbe-mini-gpsdo-control`). The program keeps there:

- `events.csv`, the event log: starts and stops of the service and the apps, connections, losses and recoveries, alerts, and changes of frequency, drive, output and registers, also those of single commands. It is always on and holds no position and no web address. Above 4 MB it becomes `events-1.csv`.
- `antenna.csv`, the tests saved with `antenna --name`.
- `survey.csv`, the results of `survey`, with the position. With a hidden position only the spread is shown and nothing is saved.
- `reports`, the reports of the service and the app.
- for the service also the password of the web app (`web.txt`), the settings changed there (`web-settings.conf`), the device chosen there (`web-device.conf`) and the profiles kept there (`profiles`).

With a hidden position `ubx` does not run (exit code 2), because its data contains the position; the long-term history still keeps the average position.

## Profiles

`save` writes the frequency plan, drive and output state to a small text file; `load` shows what will change, asks,
applies it and verifies it, and says what it applied. A profile that gives only `frequency=` keeps the device's plan if that
already makes the frequency exactly. A hand-written profile only needs three lines:

```
output=on
drive=32
frequency=28.8M
```

`frequency=` also takes decimals and periods.

## Antenna test and startup check

`antenna` averages the four strongest signals and the satellites used for 60 s (higher is better). Run it once the PLL
has locked, move the antenna, and run it again. With `--name TEXT` (up to 40 characters) the result is saved, and `--list` shows the saved tests, best first, with the difference to the newest.

Until a GPS signal has been seen, it is shown as acquiring. After 3 minutes without signal or PLL lock, `status`, `log`,
`watch` and the app print a hint. In the simulator, `GPSDO_SIM_ACQUIRE=SECONDS` shortens that wait for testing.

## Holdover

After the GPS signal has been present and is lost, `status`, alerts and logs report how long the device has been in
holdover. This is inferred from the signal flag; the device does not report holdover itself.

## Simulator

`lbe-mini-gpsdo-control-cli --sim COMMAND` (or `GPSDO_SIM=1`) runs every command against a simulated device. It starts at the factory 10 MHz plan, keeps changes in `%TEMP%\lbe-mini-gpsdo-control-sim.dat` (delete it to reset), and `status` replays a cold start with GPS acquisition and PLL lock.
The simulated reports go through the same decoding and UBX parsing as real ones.
The event log, saved antenna tests, surveys and reports of the simulator go to `%TEMP%\lbe-mini-gpsdo-control-sim-data`, or to the folder in `GPSDO_DATA_DIR`, never to the real data folder. `GPSDO_SIM_DEVICES=1..4` simulates several devices. `GPSDO_SIM_RELOCK=SECONDS` sets how long the PLL is unlocked after a new plan (about 3 s), `GPSDO_SIM_LEAP=SECONDS` announces a leap second; the other variables for tests are in [../tests/scripts/choice27/readme.md](../tests/scripts/choice27/readme.md).

## Versions

The version is `MINIGPS_VERSION` in `../core/lbe-mini-gpsdo-control-core.h` (in `lbe-mini-gpsdo-control-cli.c` up to 1.0.2), shared by the CLI and the desktop apps (`lbe-mini-gpsdo-control-cli --version`, the app's title bar).
Up to 0.0.33 every version added one to the last number (0.0.02, 0.0.03, …). Since 0.3.5 the numbers follow semantic versioning: fixes raise the last number, new features the middle one. Each version keeps a frozen copy of the sources and executables. The copies in this table are kept outside this repository:

| Version | Files | Changes |
|---|---|---|
| 1.1.1 | the same files as for 1.1.0, with `-1.1.1` | Fix: when a device was unplugged and plugged in again within a minute, the start time of the PLL lock was for a moment the one from before the unplugging. |
| 1.1.0 | `cli/lbe-mini-gpsdo-control-cli-1.1.0.c/.exe`, `gui/lbe-mini-gpsdo-control-1.1.0.c/.exe`, and `<name>-1.1.0.c/.h` of every other source file in `core`, `plat`, `gui` and `gui/gtk` | First release for the Raspberry Pi: service, web app with API, desktop app, packages. In all programs: shared device, frequencies with decimals and periods, choice of plans, check after a write, read-only, hidden position, event log, alerts from the service, reports, `tui`. |
| 1.0.3 | `cli/lbe-mini-gpsdo-control-cli-1.0.3.c/.exe`, `gui/lbe-mini-gpsdo-control-1.0.3.c/.exe`, `core/lbe-mini-gpsdo-control-core-1.0.3.c/.h`, `core/compat-1.0.3.h`, `plat/plat-1.0.3.h`, `plat/plat-win-1.0.3.c` | Internal structure: a core shared by the CLI and the app (`core/`), a platform layer for Windows (`plat/`) and output callbacks; preparation for Raspberry Pi 5. No change in behaviour. |
| 1.0.2 | `cli/lbe-mini-gpsdo-control-cli-1.0.2.c/.exe`, `gui/lbe-mini-gpsdo-control-1.0.2.c/.exe` | Beta fixes: status server request checks (400, 431, Host), `log` stamps and cut-off last line, impossible dates skipped, webhooks do not follow redirects, options that do not apply refused, servers stop when their reader closes; app: damaged history kept as `.bad`, history lock, Stability counts and newest minutes, decimal comma refused, long text refused, start-up options checked. |
| 1.0.1 | `cli/lbe-mini-gpsdo-control-cli-1.0.1.c/.exe`, `gui/lbe-mini-gpsdo-control-1.0.1.c/.exe` | Fixes: UTF-8 manifest for the CLI (file names in any letters; build runs `windres` first), NTP Correction limited to -10000..10000 ms, first window inside the work area, `report` whole minutes without ".0". |
| 1.0.0 | `cli/lbe-mini-gpsdo-control-cli-1.0.0.c/.exe`, `gui/lbe-mini-gpsdo-control-1.0.0.c/.exe` | Beta fixes: options and values checked (exit code 2), `reg` 0-255 decimal or hex, `http` re-reads every 5 s, NTP stratum 16 before sync, start-up not counted as a loss, report gap rule, factory plan restored, Clear trails, lower CPU in the app. |
| 0.8.0 | `cli/lbe-mini-gpsdo-control-cli-0.8.0.c/.exe`, `gui/lbe-mini-gpsdo-control-0.8.0.c/.exe` | Black theme; Dark in Stratum NTP's colours; UBX bridge passes on whole messages only (no I2C filler bytes). |
| 0.7.0 | `cli/lbe-mini-gpsdo-control-cli-0.7.0.c/.exe`, `gui/lbe-mini-gpsdo-control-0.7.0.c/.exe` | Stability and Automation pages: reliability, Allan deviation, drift histogram; status server (JSON, Prometheus), UBX bridge, alert actions, automatic profiles; Copy diagnostics; PDF page 3. |
| 0.6.0 | `cli/lbe-mini-gpsdo-control-cli-0.6.0.c/.exe`, `gui/lbe-mini-gpsdo-control-0.6.0.c/.exe` | NMEA server: Allow other computers, sentences, talker ID, position privacy, connected list. |
| 0.5.1 | `cli/lbe-mini-gpsdo-control-cli-0.5.1.c/.exe`, `gui/lbe-mini-gpsdo-control-0.5.1.c/.exe` | NTP server is experimental: hidden until ticked on Settings. |
| 0.5.0 | `cli/lbe-mini-gpsdo-control-cli-0.5.0.c/.exe`, `gui/lbe-mini-gpsdo-control-0.5.0.c/.exe` | Dashboard page with every chart on one screen. |
| 0.4.0 | `cli/lbe-mini-gpsdo-control-cli-0.4.0.c/.exe`, `gui/lbe-mini-gpsdo-control-0.4.0.c/.exe` | Time range up to 5 years for the graphs, saved long-term history, CSV and A4 PDF export. |
| 0.3.8 | `cli/lbe-mini-gpsdo-control-cli-0.3.8.c/.exe`, `gui/lbe-mini-gpsdo-control-0.3.8.c/.exe` | Satellites coloured by network (optional). |
| 0.3.7 | `cli/lbe-mini-gpsdo-control-cli-0.3.7.c/.exe`, `gui/lbe-mini-gpsdo-control-0.3.7.c/.exe` | Dark blue less saturated. |
| 0.3.6 | `cli/lbe-mini-gpsdo-control-cli-0.3.6.c/.exe`, `gui/lbe-mini-gpsdo-control-0.3.6.c/.exe` | License back to BSD 3-Clause. |
| 0.3.5 | `cli/lbe-mini-gpsdo-control-cli-0.3.5.c/.exe`, `gui/lbe-mini-gpsdo-control-0.3.5.c/.exe` | Dark blue theme; license changed to CC BY 4.0. |
| 0.0.33 | `cli/lbe-mini-gpsdo-control-cli-0.0.33.c/.exe`, `gui/lbe-mini-gpsdo-control-0.0.33.c/.exe` | Renamed to LBE-Mini GPSDO Control, with new file names and settings key. |
| 0.0.32 | `cli/gpsdo-config-cli-0.0.32.c/.exe`, `gui/gpsdo-config-0.0.32.c/.exe` | Fixes from the real-device write test: NTP correction and warm-up, device name, Frequency box, output and blink messages. |
| 0.0.31 | `cli/gpsdo-config-cli-0.0.31.c/.exe`, `gui/gpsdo-config-0.0.31.c/.exe` | Command list button in the terminal. |
| 0.0.30 | `cli/gpsdo-config-cli-0.0.30.c/.exe`, `gui/gpsdo-config-0.0.30.c/.exe` | Notification area icon and notifications; Start with Windows. |
| 0.0.29 | `cli/gpsdo-config-cli-0.0.29.c/.exe`, `gui/gpsdo-config-0.0.29.c/.exe` | Renamed to GPSDO Config, with new file names. |
| 0.0.28 | `cli/minigps-0.0.28.c/.exe`, `gui/minigps-gui-0.0.28.c/.exe` | Menu hover colour clears properly. |
| 0.0.27 | `cli/minigps-0.0.27.c/.exe`, `gui/minigps-gui-0.0.27.c/.exe` | Satellite labels include the network letter. |
| 0.0.26 | `cli/minigps-0.0.26.c/.exe`, `gui/minigps-gui-0.0.26.c/.exe` | About page split from Help. |
| 0.0.25 | `cli/minigps-0.0.25.c/.exe`, `gui/minigps-gui-0.0.25.c/.exe` | Help page redesigned as an About card with the logo. |
| 0.0.24 | `cli/minigps-0.0.24.c/.exe`, `gui/minigps-gui-0.0.24.c/.exe` | Platform in the title bar; copyright and BSD 3-Clause License. |
| 0.0.23 | `cli/minigps-0.0.23.c/.exe`, `gui/minigps-gui-0.0.23.c/.exe` | App renamed to "GPSDO Sysconfig", with a new logo and icon. |
| 0.0.22 | `cli/minigps-0.0.22.c/.exe`, `gui/minigps-gui-0.0.22.c/.exe` | NTP filter over 30 s; NMEA once a second with true time. |
| 0.0.21 | `cli/minigps-0.0.21.c/.exe`, `gui/minigps-gui-0.0.21.c/.exe` | NTP time server. |
| 0.0.20 | `cli/minigps-0.0.20.c/.exe`, `gui/minigps-gui-0.0.20.c/.exe` | Sky plot heat map and sky visibility estimate. |
| 0.0.19 | `cli/minigps-0.0.19.c/.exe`, `gui/minigps-gui-0.0.19.c/.exe` | NMEA server page with address and Copy button. |
| 0.0.18 | `cli/minigps-0.0.18.c/.exe`, `gui/minigps-gui-0.0.18.c/.exe` | NMEA 0183 TCP server. |
| 0.0.17 | `cli/minigps-0.0.17.c/.exe`, `gui/minigps-gui-0.0.17.c/.exe` | Position heat map with satellite error direction. |
| 0.0.16 | `cli/minigps-0.0.16.c/.exe`, `gui/minigps-gui-0.0.16.c/.exe` | X-Y plot of history values. |
| 0.0.15 | `cli/minigps-0.0.15.c/.exe`, `gui/minigps-gui-0.0.15.c/.exe` | Position scatter plot. |
| 0.0.14 | `cli/minigps-0.0.14.c/.exe`, `gui/minigps-gui-0.0.14.c/.exe` | Sky plot trails coloured by signal strength, and a horizon mask. |
| 0.0.13 | `cli/minigps-0.0.13.c/.exe`, `gui/minigps-gui-0.0.13.c/.exe` | Advanced heading removed from the menu. |
| 0.0.12 | `cli/minigps-0.0.12.c/.exe`, `gui/minigps-gui-0.0.12.c/.exe` | Advanced switch removed from the menu. |
| 0.0.11 | `cli/minigps-0.0.11.c/.exe`, `gui/minigps-gui-0.0.11.c/.exe` | App reorganised into pages with a left-hand menu. |
| 0.0.10 | `cli/minigps-0.0.10.c/.exe`, `gui/minigps-gui-0.0.10.c/.exe` | Charts in separate windows; sky plot colours by network. |
| 0.0.09 | `cli/minigps-0.0.09.c/.exe`, `gui/minigps-gui-0.0.09.c/.exe` | Sky plot and `sky` command. |
| 0.0.08 | `cli/minigps-0.0.08.c/.exe`, `gui/minigps-gui-0.0.08.c/.exe` | Renamed to "mini GPS reference". |
| 0.0.07 | `cli/minigps-0.0.07.c/.exe`, `gui/minigps-gui-0.0.07.c/.exe` | Frequency presets, antenna test, startup check; square-wave icon. |
| 0.0.06 | `cli/minigps-0.0.06.c/.exe`, `gui/minigps-gui-0.0.06.c/.exe` | App light, dark and follow-Windows themes; app icon. |
| 0.0.05 | `cli/minigps-0.0.05.c/.exe`, `gui/minigps-gui-0.0.05.c/.exe` | Settings profiles; holdover time; drive power and range notes. |
| 0.0.04 | `cli/minigps-0.0.04.c/.exe`, `gui/minigps-gui-0.0.04.c/.exe` | Alerts and `watch`; retry for rejected commands. |
| 0.0.03 | `cli/minigps-0.0.03.c/.exe`, `gui/minigps-gui-0.0.03.c/.exe` | `log` command; app history graphs and CSV recording. |
| 0.0.02 | `cli/minigps-0.0.02.c/.exe`, `gui/minigps-gui-0.0.02.c/.exe` | First numbered version: CLI, simulator, Windows app with terminal, help PDF. |

The full list of changes for each version is in [../changelog.md](../changelog.md); add an entry there with every bump.
The working files (`lbe-mini-gpsdo-control-cli.c`, `../gui/lbe-mini-gpsdo-control.c`, and from 1.0.3 the files in `../core` and `../plat`) are always the latest version. From 1.0.3 every source file has a copy of the same version, whose `#include` lines name the other copies, so each snapshot builds on its own; up to 1.0.2 the GUI copy includes the CLI copy of the same version.

## Windows app

[../gui](../gui/readme.md) holds `lbe-mini-gpsdo-control.exe`, a Windows app built on the same core. It links `../core/lbe-mini-gpsdo-control-core.c` and `../plat/plat-win.c` in, and runs `cli_main()` for every command in its terminal pane, so the CLI and the app always behave the same. `../gui/gtk` holds the desktop app for the Raspberry Pi, built the same way.

## Documentation

[../docs/lbe-mini-gpsdo-control-help.pdf](../docs/lbe-mini-gpsdo-control-help.pdf) is the user guide for both programs, with screenshots. It is built in these steps; the capture scripts are not in this repository:

1. Capture the command output into `docs/capture/*.txt`.
2. Run `docs/render-terminal.ps1 docs/capture docs/screenshots` to render the console screenshots (01–09, 16, 17, 19, 22, 24 and 48–51; 52 is the web page of the status server in a browser; 53 is `tui`: `docs/capture-tui.py` writes the screen as a page, and headless Edge makes the PNG with the command at the top of the script).
3. Run `docs/capture-window.ps1 <exe> <png> <seconds> [app options]` for each app screenshot (the `-gui-` pictures from 10 to 47). It starts the app, waits, and has the window draw itself with `PrintWindow`, so other windows never end up in the picture. The commands are listed in [../gui/readme.md](../gui/readme.md). Delete `%TEMP%\lbe-mini-gpsdo-control-sim.dat` before each one.
4. Print `docs/lbe-mini-gpsdo-control-help.html` to PDF with headless Edge (`msedge --headless --print-to-pdf=...`).

## Tested on hardware

Changing settings was tested on a real device with version 0.0.30: output on and off, drive strength, frequency, profiles and factory defaults all read back correctly. Version 0.7.0 was tested with a real device, firmware 1.17, without changing its settings: `list`, `info`, `status`, `diag`, `log` and `report`, the status server and the UBX bridge (command line and app), the webhook test, and both automatic profiles. Alerts were not raised, as the signal never dropped, and u-center itself was not tried with the bridge. Versions 1.0.0 to 1.0.3 were checked only with the simulator.

Version 1.1.0: every function was tested automatically with the simulator, on Windows 11 and on a Raspberry Pi 5 (Raspberry Pi OS 64-bit, Debian 13). On that Raspberry Pi the service ran with one real device, firmware 1.17: web app, history, events, NMEA, status server and time samples for chrony, which only compared them. Changed from the web app and put back: drive (8, 16 and 24 mA), LED blink, output off and on, 10 to 5 MHz and back with a profile, read-only. On Windows 11 the programs of 1.1.0 were used with the same device on 2026-12-30: reading, the servers, all 18 pages of the app and unplugging; drive (16 and 24 mA), LED, output off and on, 12.8 MHz, 10 kHz, 10 MHz and a profile were written, read back and put back. The correction in 1.1.1, its only difference, was tested with the simulator only. Plan maths, report encoding and decoding, and the UBX parser are also checked offline.

## License

Copyright (C) 2026 Martin Niec, Stratuo - [www.stratuo.com](https://www.stratuo.com)

LBE-Mini GPSDO Control (the software, its source code and its documentation) is free, open-source software, licensed under the BSD 3-Clause License (BSD-3-Clause): see [license.txt](license.txt), kept beside the program.

The license covers this project's own work, not Leo Bodnar Electronics' software, files or names. This project is not made or endorsed by Leo Bodnar Electronics.
