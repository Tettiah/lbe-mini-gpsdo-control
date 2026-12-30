# Changelog

All notable changes to **LBE-Mini GPSDO Control for Leo Bodnar Mini Precision GPS Reference Clock**: the Windows app `lbe-mini-gpsdo-control` and the command-line tool `lbe-mini-gpsdo-control-cli`. They were called **GPSDO Config** (`gpsdo-config`, `gpsdo-config-cli`) from 0.0.29 to 0.0.32, and **minigps-gui** (shown as GPSDO Sysconfig from 0.0.23) and **minigps** up to 0.0.28; entries below keep the names in use at the time.
Both programs share one version number, `MINIGPS_VERSION` in [core/lbe-mini-gpsdo-control-core.h](core/lbe-mini-gpsdo-control-core.h) (in `cli/lbe-mini-gpsdo-control-cli.c` up to 1.0.2). Each version keeps frozen copies of its sources and executables (`cli/lbe-mini-gpsdo-control-cli-<version>.c/.exe`, `gui/lbe-mini-gpsdo-control-<version>.c/.exe`, and from 1.0.3 `core/lbe-mini-gpsdo-control-core-<version>.c/.h`, `core/compat-<version>.h`, `plat/plat-<version>.h` and `plat/plat-win-<version>.c`; `gpsdo-config-cli-<version>` and `gpsdo-config-<version>` from 0.0.29 to 0.0.32, `minigps-<version>` and `minigps-gui-<version>` up to 0.0.28).

## Unreleased (planned 1.1.0 to 1.7.0)

Written and checked with the simulator only: on Windows, with MSYS2's POSIX gcc, and since 2026-12-24 on a Raspberry Pi 5 (build, core tests, packages, service, chrony). The real device was read there, and on 2026-12-29 its settings were changed from the web app: drive, LED, output off and on, 10 to 5 MHz and back with a profile. chrony got its GPS time (only compared); over one hour it arrived 53.4 ms late (51.1 to 58.6 ms, `measure-delay`), in an earlier run of 13 minutes 67.2 ms (53.4 to 69.2 ms). Not tried on the Pi: 32 mA, factory defaults, chrony following the device, and the desktop app on a real screen. Parts marked "untested" are from before that day. They were compared with the sources and manuals of Debian 13 on 2026-12-24. `MINIGPS_VERSION` is still 1.0.3. Planned versions, as in `docs/roadmap-raspberry-pi-5.md`: 1.1.0 the Linux command line, 1.2.0 the service, the control channel and chrony, 1.3.0 `tui`, 1.4.0 the `.deb` packages, 1.4.1 the drawing layer, 1.5.0 and 1.6.0 the Pi desktop app, 1.7.0 the 26 functions chosen on 2026-12-23 (`docs/design-chosen-functions.md`).

### Added
- Web app: several devices on one computer. *Device* at the top of every page shows the one in use (serial number, model, firmware, state) and changes the service over to another, in a few seconds and without a new login. Nothing is written to either device by that. The choice is kept over a restart; if that device is missing then, another is used until it is back, or until *Keep using this one*. A change ends running commands, antenna tests and recordings; the question names them. Each device has its own history, reports and CSV log (all but the first with the serial number in the name). What was meant for one device is refused once the service has another, on the command line too. API: `GET devices`, `POST device`, header `X-LBE-Device`. `serial=` in the configuration still wins. `serve` no longer refuses to start with several devices and none named.
- Web app: *Appearance* at the top of every page, as in Stratuo Docs: text size, width (Standard or Wide), color, and colors for color blindness (red-green, blue-yellow, high contrast). *Full screen* on every page, without the menu; the menu can also be hidden altogether. All of it is kept in the browser. Web interface 0.4.0.
- With several devices, an automatic profile is only loaded into the device whose serial number is given for it (`auto_connect_serial`).
- `report --period` reads the history of the device that is meant: `-s SERIAL`, else the one the service has or that was chosen in the web app. The report names it.
- A `history.bin` from before this version is given to no device while several are connected and none is named by `serial=`: it stays as it is, and a line in the log says how to assign it.
- Simulator: `GPSDO_SIM_DEVICES=1..4` for several devices (SIM0001, SIM0002, ...), each with its own settings.
- Web app: every page of the Windows app. New are Dashboard, Stability, X-Y plot, NMEA server, Automation, Alerts, NTP server, Terminal, Help and About; Sky plot, Satellites, History, Position, Frequency, Events and Settings have the functions of the Windows pages (trails, heat map, sky estimate and mask, antenna test, log, CSV and PDF export, survey, reference, other plans, own frequencies, profiles). Not in the browser: notification area, start with Windows and *Open folder*. Simulator only.
- Web app: *About* shows two versions, that of the Raspberry Pi package (such as `1.0.3+dev20261230.0120`, with *test build* or the release date) and that of the web interface, which has a number of its own from now on: 0.3.1 (`webVersion` in `web/output.js`). API: `build`, `released` and `platform` in `live`.
- *Visit website* on *About* opens the page of the program in Stratuo Docs, in the Windows app, the Pi desktop app and the web app (it was www.stratuo.com, which the company line still opens).
- Web app: the appearance is Black until another one is chosen on *Settings* (it was System).
- Web app: the page *NTP server* is in the menu from the start and can be hidden on *Settings* (in the Windows and Pi apps it is still hidden until it is ticked). The server itself stays off until it is switched on.
- Web app and API: commands of the command line run in the service, up to four at once, with their output while they run, a question before a change, *Stop*, and the files of `log`, `save` and `selftest -o` as downloads. Profiles kept by the service (up to 50: from a file, from the device's settings, load, download, delete), the saved antenna tests and the surveys. Commands from the web read and write no file named by the user, run no other program for alerts and start no server. Simulator only.
- Web app and API: settings of the service that work at once and without a restart (servers, each for this computer or the network, NMEA sentences, alerts, webhook with a test message, history, reports, read-only, hidden position), the programs connected to the NMEA and UBX servers with *Disconnect*, automatic profiles when the device connects and once a day, and favourites, horizon mask and reference position for all browsers. Kept in `web-settings.conf` and `web-prefs.conf` in the data folder. New options and keys of `serve`: `nmea_lan`, `http_lan`, `ubx_lan`, `ntp_lan`, `auto_connect`, `auto_connect_serial`, `auto_time`, `auto_time_profile`, `web_settings=no`. The alert command (`run`) cannot be set from the web. Simulator only.
- Since when the PLL is locked: date, time (UTC), epoch and duration on Home and on the Dashboard of both apps and on Home of the web app; `locked_since`, `locked_since_unix`, `locked_for_s` and `since_is` (`exact`, `about`, `at least`) under `pll` in `/status`, `gpsdo_pll_locked_since_seconds` in `/metrics`. When the PLL was locked before the program started, the start comes from the saved history. The restart was tried on a Raspberry Pi 5 with the simulator.
- Power problems in the event log of the service on Linux: *power was off from about ... to ... UTC* after a start without an orderly stop (on a Raspberry Pi told apart from a crash or reset by the chip's reset register), *service was cut off* when only the service had ended, and *supply voltage too low* with its end (Raspberry Pi). The service writes the time into `alive.txt` in its data folder every minute. They are alerts: also for webhook, command and system log if alerts are on.
- Web app: a menu with icons that can be made smaller (kept in the browser), with *Log out*; on *Events* a filter by type (power, GPS, PLL, changes, logins, service, alerts) and sorting by a click on a heading. Cut off runs in logs of earlier versions are shown as well.
- Web app of the service (`serve`, port 10114): a page for any browser on a PC, tablet or phone, and an API for programs (`docs/web-api.md`). Home (a dashboard: state, UTC, output, accuracy, a small sky plot, satellites by system, signal, drift and satellites of the last hour, lock over 24 hours, last alerts), sky plot, satellites, history (15 minutes to 5 years), position, frequency, output, drive, events. It is closed until `web-password` sets a password; `--lan` opens it to the network. Frequency, drive and *Output off* ask first; changes go through the same commands and checks as in the terminal and are in the event log. Logins with a cookie or a token, a lock after five wrong passwords, no other site can use it. Appearance as in the window app: System, Light, Dark (grey), Dark blue, Black. Plain HTTP, for a home network. `--web PORT|off`, `web=` in the configuration file.
- Pi desktop app: a layout for touch screens, made for the Raspberry Pi Touch Display 2 (7 inch, 1280 x 720, turned): full screen, pages chosen from a menu of tiles, larger controls and text, scrolling with a finger, the desktop's on-screen keyboard. It comes by itself when the screen is a touch screen; `--set touch=0|1|2` (automatic, on, off), `--set full-screen=0|1`. Tried on a virtual screen with a virtual finger only.
- Linux command line (first run on a Raspberry Pi 5 on 2026-12-24, simulator only): `plat/plat-linux.c` with hidapi (hidraw back end, 0.14 or later), libcurl for webhooks and the system log, and `makefile.linux` for a native build on Raspberry Pi OS (Debian 13 "Trixie"): `make -f makefile.linux`, then `test`, `install`, `uninstall`, `install-service`, `uninstall-service` and `clean`. `NO_HID=1` builds a program for the simulator only, `NO_CURL=1` one without webhooks. A `dockerfile` is an untested extra.
- udev rule `plat/70-lbe-mini.rules`: the device without root, for the user at the desktop and, through the group `plugdev`, over SSH (untested).
- `--syslog` for `log` and `watch` on Linux: alerts and recoveries go to the system log; `--event-log` does the same there. On Windows `--syslog` is refused with a pointer to `--event-log`.
- Linux messages: a device the account may not open (udev rule, `plugdev`), a port below 1024 (root or `cap_net_bind_service`), and port 123 held by a time server such as chrony or ntpsec (untested).
- `serve`: one process keeps the device open and runs the chosen servers (`--nmea`, `--http`, `--ubx`, `--ntp`: a port, `on` or `off`), a CSV log (`-o FILE`, `-i SEC`) and, on Linux, samples for chrony (`--chrony SOCKET`). `--config FILE` reads `key=value` lines; options on the command line win. `--system` (Linux) uses the system service's socket. `serve` also runs on Windows, without `--chrony` and `--system`.
- Control channel: while `serve`, the app or `tui` has the device, the other commands of the program run through it instead of meeting a busy device. Linux: a Unix socket, `$XDG_RUNTIME_DIR/lbe-mini-gpsdo-control.sock` for a user's own service and `/run/lbe-mini-gpsdo-control/control.sock` (group `lbe-mini`) for the system service (untested); Windows: a named pipe for the user. The simulator has its own, with `-sim` in its name. Questions such as "Write this plan to the device?" are asked, and files (`log -o`, `save`, `load`) read and written, on the client's side.
- `--direct`: open the device here even when a service has it.
- systemd unit `plat/lbe-mini-gpsdo-control.service`, example configuration `plat/lbe-mini-gpsdo-control.conf` and chrony snippet `plat/chrony-lbe-mini.conf`. `sudo make -f makefile.linux install-service` installs them and makes the account `lbe-mini`; it starts nothing (untested). chrony's socket belongs to root: the snippet names the line for chrony's unit that gives it to the account `lbe-mini`. Not to the group, whose members could then set the computer's clock.
- Debian packages for the Raspberry Pi (built, installed and purged on a Pi 5 on 2026-12-24): `make -f makefile.linux deb` makes `lbe-mini-gpsdo-control` (command line program, udev rule, service, configuration, examples; recommends chrony) and `lbe-mini-gpsdo-control-gtk` (desktop app) in `build/deb`. `NO_GTK=1` makes only the first. Installing neither enables nor starts the service; an upgrade restarts it if it runs; purge removes its configuration and history, but keeps the history while the unit of an earlier `make install-service` is there. Files of an earlier `make install` are named at the installation and left alone. A test build is named `1.0.3+dev<date>.<time>`; `RELEASE=1` uses the plain version number.
- Manual pages for both Linux programs (`docs/man`), in the packages and with `sudo make -f makefile.linux install-man`.
- `tui [-t SEC]`: a full-screen text dashboard for a terminal or SSH, from 80 x 24: status and alarms, satellite bars, sky plot, output and frequency, and a command line with history. F1 or `?` help, F2 output, F3 drive, F4 frequency, Esc stops a command, q, F10 or Ctrl+C quit. It uses a running service, or opens the device and shares it. The frequency has up to 9 decimals ("about" when even those round it). `NO_COLOR` leaves the colours out, `LC_ALL=C` draws with ASCII characters, on Windows too. Not a terminal: status lines, as `status -t SEC`.
- Windows app: while it has the device open it offers the control channel, so commands in a console window work beside it, and its pages follow a change made there.
- Windows app beside a service, another copy of the app or `tui`: every page shows live data; Home and the status bar say through whom. It goes on recording its own `history.bin`; only a copy that writes no history shows the service's.
- Both apps beside another program that has the device:
  - Output, drive, frequency, profiles and factory defaults go through that program, after the usual question, which says so. The controls are grey while it is read-only, and follow at once when that is switched. If it ends before the Yes, in the same moment, or while the change waits behind a command in the terminal, nothing is changed and the app says so.
  - The position is hidden while that program hides it. A CSV export leaves it out also when it was hidden while the question about it was open.
  - Alert actions, the still-running message, reports and *Output off* are up to a service or another copy of the app, so nothing is reported twice. Beside `tui` the app goes on with them, except for *Output off*. The program that reported a lost device also reports its return, whoever has the device then.
  - When a service ends, the app waits 8 s for it to come back (a restart; if the device was unplugged, up to 70 s after it is back) and then opens the device itself; after another copy of the app or `tui` at once. Such a takeover does not load the profile for a connected device, unless the device was unplugged meanwhile.
- `serve` keeps the long-term history itself, in `history.bin` in the Windows app's format: `--history DIR`, `on` or `off`, or `history=` in the configuration file. On Linux it is on unless switched off, in `/var/lib/lbe-mini-gpsdo-control` for the system service and in `~/.local/share/lbe-mini-gpsdo-control` for a user's own (untested there); on Windows and with `--sim` only when a folder is named. It is saved every 5 minutes and at the end. One program writes a folder; the service waits while another has it and then adds what it recorded meanwhile. A `history.bin` that cannot be opened is reported and never written over, by the service (which tries it again every minute) and by the Pi desktop app.
- Pi desktop app beside a service (or beside another copy of the app, or `tui`): every page shows live data, and the graphs show the service's history. This includes the system service of another account, whose socket the app and `tui` ask first; a user who is not in the group `lbe-mini` is told so. On Linux a lock on the device keeps two owners apart (untested there); `--direct` still opens it beside them.
- Pi desktop app `lbe-mini-gpsdo-control-gtk` (GTK 4; roadmap phases 7 and 8, planned 1.5.0 and 1.6.0; checked on Windows with MSYS2 UCRT64 and, on a Pi 5 without a monitor, page by page on a virtual screen; simulator only. On Linux it draws with GTK's cairo renderer unless `GSK_RENDERER` is set: with Vulkan the window stayed black on the Pi 5): every page of the Windows app (Home with the device selector, Dashboard, Sky plot, Satellites, History, Stability, Position, X-Y plot, Frequency, NMEA server, Automation, Alerts, Events, NTP server, Terminal, Help, About, Settings), drawn by the same chart code through a cairo/Pango back end (`gui/draw-cairo.c`). Device changes are confirmed in a dialog; files go through the desktop's file dialog; CSV and A4 PDF exports (cairo), Record log, Enlarge windows; the NMEA, NTP and status servers, the UBX bridge, alert actions (command, webhook, system log) and automatic profiles behave as in the Windows app. Settings in `~/.config/lbe-mini-gpsdo-control/gtk.ini` (`--set NAME=VALUE`), history in `~/.local/share/lbe-mini-gpsdo-control/history.bin` (the Windows file format; one writer, held with `flock`). No tray icon: desktop notifications for alerts, `serve` to keep watching with the window closed; *Start with the desktop* writes an XDG autostart entry. Same options as the Windows app apart from `--tray` and `--collapsed`, plus `--size` and `--set`; as there, a start without options while a copy runs brings that copy forward.
- `plat/com.stratuo.lbe-mini-gpsdo-control.desktop` and `.svg` (the app's launcher and icon), and `make -f makefile.linux gui`, `install-gui` and `uninstall-gui` (untested).

Planned as 1.7.0. In the command line and in both apps unless the entry says otherwise; tried with the simulator only. Alerts, limits, messages, reports and switches are off until they are switched on; the event log and the sky map are kept from the start.

- Fractions of a hertz and periods: `plan`, `plans`, `set`, a profile's `frequency=` line and the Frequency page take up to 9 decimal places (`1000.5`, `10.0000005M`) and a period (`100us`, `2.5ms`, `40ns`; 1.231 ns to 2.739 ms). The value is kept as an exact fraction. Without an exact plan the closest value is offered, with its deviation.
- `plans FREQ [-n 1..20]`: the best plans for a frequency (5 unless `-n` is given) with GPS reference, dividers, oscillator frequency and VCO range; the one in the device is marked. `plan` and `set` take `--plan N`. Apps: *Other plans...* lists up to 10 and writes the chosen one.
- My frequencies (apps): up to six buttons with a name (24 characters) and a frequency on the Frequency page. A button fills in the frequency and calculates; it writes nothing.
- Check after a write: `set` and `load` compare every field that is read back, name the first that differs, and wait up to 30 s for the PLL to lock. `--no-wait` leaves the wait out. The apps show this in the result line and stay usable meanwhile.
- Read-only: `--read-only` in front of a command, `serve --read-only`, `readonly=yes`, or *Read-only* on the Settings page. Changes of frequency, output, drive and registers are refused (exit code 1), also for the clients of a service; reading and `blink` stay possible.
- Output off after a long loss of lock: `serve --output-off-after MIN|on|off`, `output_off_after=`, or the Alerts page (1 to 1440 minutes, usually 30). It acts once per loss, only after there has been a lock, and only in the program that has the device; the output stays off until it is switched on by hand. Read-only wins: then there is only a message.
- `ready [--after MIN] [--wait] [-t SEC]`: has the PLL been locked for 15 minutes? A rule of time, not a measurement. Exit code 0 ready, 4 not yet. The service counts from its start (`--ready-after`, `ready_after=`); without one the command counts from its own start and says so. Also on Home, in `/status` (`ready`) and `/metrics` (`gpsdo_ready`).
- The receiver's estimate of its time accuracy (NAV-PVT tAcc) in `status`, `tui`, on Home, in `/status` and as `gpsdo_time_accuracy_ns` in `/metrics`. The delay over USB is not in it.
- `clock [-t SEC] [--delay MS]`: this computer's clock against GPS time. The delay over USB stays in the result unless `--delay` takes it out. It sets nothing. Also on Home and in `/status` (`computer_offset_ms`).
- `measure-delay [-t SEC] [--server HOST[:PORT]]...`: how late GPS time arrives over USB, against up to 8 time servers (none that is not named) or, on Linux, chrony's estimate. It prints the `delay=` line and changes nothing.
- Leap seconds (NAV-TIMELS): `status`, Home and `/status` name an announced one. On the last UTC day before it, the NTP server and the samples for chrony carry the leap warning.
- `chrony-status [--clients]` (Linux; chrony group on the NTP server page of the Pi desktop app): does chrony run and use this device, and if not, why. Exit code 0 used, 3 not used, 1 chrony not reached, or `--clients` without root, 2 not on Linux.
- `--clients` and the same group list the computers that take their time from chrony here. chrony tells that only root; for others the message has the command with `sudo`.
- Guide `docs/pi5-pps.md` and `plat/chrony-pps.conf`: a second receiver with a pulse per second on a GPIO pin of the Raspberry Pi 5. Documents only, nothing of it tried.
- Hide the position: `--hide-position` in front of a command, `hide_position=yes`, or *Hide the position* on the Settings page. Status, log, NMEA, survey and exports go without it, and the plots show metres from the average. `ubx` and the UBX bridge do not run then (exit code 2), and a running one ends, because their data contains the position.
- Alerts from the service: `serve --alerts` or `alerts=yes`, with the actions of `watch` (`--run`, `--webhook`, `--syslog` or `--event-log`, `--hold`). It also reports that alerts are on and that the device was unplugged. Clients cannot add actions.
- Event log `events.csv` (UTC) in the data folder, on by default: starts and stops, connections, losses and recoveries, alerts, changes of frequency, drive, output and registers. No position and no web address. `events [-n N] [--since YYYY-MM-DD] [-o FILE] [-y] [--system]` and the new Events page (newest 500, export) show it. Above 4 MB it becomes `events-1.csv`. Data folder: `%LOCALAPPDATA%\lbe-mini-gpsdo-control`, `~/.local/share/lbe-mini-gpsdo-control`, or `/var/lib/lbe-mini-gpsdo-control` for the system service.
- More alerts for `watch`, `log`, `serve` and the Alerts page: `--min-sats N`, `--min-signal DBHZ` (mean of the satellites used), `--max-holdover MIN`; 0 is off. The first two wait while signal or fix is lost and for 30 s after. The apps can set how long a change must last.
- Readable messages for ntfy: one sentence with title, priority and tag. `--webhook-format auto|json|ntfy`, `webhook_format=`, or *Message format*. Automatic takes text when the host begins with `ntfy.`, JSON for all others.
- Still-running message: `serve --heartbeat HOURS|off`, `heartbeat=`, or the Alerts page (1 to 168 hours): signal, lock, output and the time since the last alert, through the same actions. The first comes after one period.
- Reports: `serve --report week|month|off` or the Alerts page writes a text file into `reports` in the data folder when a week (from Monday) or month has ended, by local time: availability, losses, satellites, signal, alerts. `--report-send` sends the main figures to the webhook. `report --period week|month [--previous] [--history DIR] [--system]` or *Report now...* makes one at any time. All need the long-term history; `serve --report` without it, or `--report-send` without a webhook, ends with exit code 2.
- Saved antenna tests: `antenna --name TEXT`, `--list` (best first, with the difference to the newest; the apps show it to the best) and `--delete N`; in the apps on the Satellites page. Kept in `antenna.csv`.
- `survey [-t SEC]` and *Survey* on the Position page: average position (two days unless told otherwise, at least 60 s) with its spread, for the reference position of the plots. It does not improve the timing. Each result goes to `survey.csv`, which contains the position; with a hidden position only the spread is shown and nothing is saved.
- `selftest [-t SEC] [-o FILE]` and *Self-test* on the About page: device, reception and computer in 20 s, read-only, one line per check with PASS, WARN, FAIL or SKIP; exit code 3 when a check failed. No position in it.
- Both apps keep the sky plot's signal map and trails in `sky.bin` in the history folder: read at the start, saved every 5 minutes and at closing, removed by *Clear trails*. A damaged file is renamed `sky.bin.bad`.
- Web page at `/` of the status server, from 360 px width, light and dark: GPS and PLL lights, ready state, output, holdover, satellites, last alerts; refreshed every 2 s. It only shows, has no position and loads nothing from elsewhere. `/status` also has `satellites` and `last_alerts`.

Documents:

- Help guide: new chapters *Headless Pi* (installation, groups, service and configuration, event log, alerts, web page, chrony, updating and removing) and *Remote control over SSH* (key log-in, TermByte, single commands, `tui`, tmux, status page through `ssh -L`, read-only). *Technical notes* and *License* are now sections 13 and 14. The PDF has not been printed again yet.
- `docs/pi5-first-day.md`: check list for the first day with the Raspberry Pi 5 (command, expected result, what to do if it differs), with the sources of each finding.

### Changed
- Alert actions (apps): moved from Automation to the new Alerts page. The settings are kept.
- Contrast in every theme, both apps: text at least 4.5:1, greyed out controls about 3:1. Lighter hints in empty boxes in the dark themes, and lighter greyed out controls and terminal grey; darker green, amber and grey behind the GPS and PLL states; chart words in a readable shade of their line's colour; dark or white letters on the satellite dots.
- Output and drive ask before they change anything: `output` and `drive` when they run in a terminal (`-y` skips the question; scripts are not asked), the Windows app always, as the Pi desktop app does.
- `set` and `load` print two more lines and take up to 30 s longer. New exit code 3: written and verified, but the PLL did not lock. Exit code 1 now also when N31, NC2_LS or BWSEL differ on read-back, and for `drive` when its value does.
- Fractions are no longer rounded to whole hertz without a word: `set 1000.5` gives 1000.5 Hz, not 1001 Hz. `364.6` is refused instead of becoming 365 Hz, and so are more than 9 decimal places.
- Output frequencies that need more than 3 decimals are printed with up to 9, or as "about ..."; `/status` and `/metrics` give 9 decimals then (`1000.062500000`). All others look as before.
- `status` has `tAcc 25 ns` behind the position, and one more line when a leap second is announced. `/status` has the new objects `time` and `ready`. A client of the status server that accepts `text/html` gets the page at `/`; others get the old text.
- Webhooks to hosts that begin with `ntfy.` get text instead of JSON; `--webhook-format json` keeps the old form.
- Commands that change the device add a line to the event log. If it cannot be written, that is said once on standard error, and the command goes on.
- The configuration file of the service may be 32 KB long (8 KB before).
- The service, the app and `tui` switch a receiver message on again when another program (for example one run with `--direct`) has switched it off.
- Internal: the chart code moved out of `gui/lbe-mini-gpsdo-control.c` into `gui/charts-history.c`, `charts-demo.c`, `charts-history-draw.c`, `charts-sky.c`, `charts-bars.c` and `charts-stab.c`, which both apps `#include`; the Windows app built from them was byte for byte the same exe. Since then two calls in `charts-sky.c` pass their text through `"%s"`, as Debian's compiler flags ask (same text on the screen).
- Internal: the chart painters draw through a small drawing layer (`gui/draw.h`, GDI back end `gui/draw-gdi.c`), to prepare a GUI for the Pi. No visible change: every page with a chart, the CSV and the PDF export compared with 1.0.3 picture by picture.
- Internal: fixes in the core for 64-bit Linux (LP64).
- Internal: the history samples and tiers moved from `gui/charts-history.c` to `core/lbe-mini-gpsdo-control-history.c`, and reading and writing `history.bin` for the service and the GTK app is in `core/lbe-mini-gpsdo-control-histfile.c`. The control channel stays version 1; it has one more command, for programs, `app-feed` (described at the top of `core/lbe-mini-gpsdo-control-service.c`).
- Found while documenting (2026-12-22): the owner's greeting on the control channel now names the kind of owner (service, app, `tui`), and the app and `tui` say which one has the device instead of always "the background service"; `serve --chrony` says *The chrony socket accepts the samples.* (not that chrony takes them); the `tui` help lists the typed commands `quit`, `exit`, `q`, `clear` and Ctrl+E for End; on Windows *Service ready on* shows the short name *pipe lbe-mini-gpsdo-control (this user only)* instead of the pipe name with the user's SID; the systemd unit waits longer and longer between restarts, from 5 s up to 1 min (`RestartSteps`, untested); the example configuration has `interval=1` active, the same default as `log`; `makefile.linux` rebuilds when the `tui` source changes and has an `uninstall` target (program and udev rule; never configuration, logs or data; `uninstall-service` keeps the account `lbe-mini`, and with `DESTDIR` set it no longer calls `systemctl`). `serve --config` with a file that is missing, unreadable or too large ends with exit code 2 instead of 1, so systemd does not try it again and again. The Linux message for a device the account may not open names the group `plugdev` first and no longer says to put the udev rule in `/etc`. The Pi desktop app's `--help` names `act-system-log`. The configuration's `lan` and `system` take `yes`, `on`, `1`, `no`, `off` or `0`.

### Fixed
- Beside a service, `output`, `drive` and `save` failed with "The service ended before the command did" when their question was answered after more than 5 seconds. The command now waits for the answer.
- Web API: `status.time.computer_offset_ms` in `live` was always null; it now has the same figure as `/status`.
- `tests/scripts/chrony/chrony-real.sh use` took a delay with decimals, which the service refuses at its start. It takes whole milliseconds only.
- Frequency plans (`plan`, `set`, the app's preview and *Write to device*): the search stopped after 256 possible plans, so the plan with the highest GPS reference was often missed. 1 kHz now uses 990 kHz instead of 50.6 kHz, 10 MHz 984.375 kHz instead of 980 kHz. Of 459 frequencies checked, 134 get a higher reference and none a lower one; the output frequency is the same as before for all. A device keeps its present plan until a frequency is written again. Whether the output gets cleaner has not been measured, and the new plans have not been tried on a real device. Test: `tests/scripts/plan-rank`.
- Windows app: alerts were not raised while a command ran in the app's terminal (`log` and `watch` only printed their own). The app now goes on watching.
- Windows app: the terminal on the Frequency page could be empty, or stand at its oldest lines, when it was first shown.
- Windows app: lists had a white border in the dark themes.
- Windows app: *device released after another one was chosen* was missing from the event log when the other device opened very quickly.
- Windows app: a setting that Windows does not let the app save is said once in the terminal, and a command that is too long or one too many (`--exec`, profiles with a long path) is refused with a message. Both were ignored without a word.
- Windows app: the satellite box (Position), the serial number and the time (Automation) had no name for a screen reader, or a wrong one.
- A deviation from the asked frequency under 0.05 ppb was printed as 0.0 ppb.
- Windows: closing the console window (or the SSH session) ended the program at once. Now the running command ends by itself first: the receiver messages are switched off and `log` finishes its file. Windows allows 5 s.

- History of the service and of the Pi desktop app: a computer clock that is wrong no longer spoils the dates. A Pi without a battery starts hours behind until something sets its clock. The samples of that time are held and dated afterwards, by GPS time or a synchronised clock (after 5 minutes without either, by the clock as it is, if that is later than the history). A clock that stays a minute or more off is corrected by GPS time; the service used to record nothing then and did not say so, now it names the error once after two minutes. The Pi app had no check at all. The Windows app is unchanged. Tests: `tests/scripts/clock`.

### Known limitations
- On the Raspberry Pi 5 (since 2026-12-24) these are still untested: receiving nothing for hours, unplugging the real device under the service, ports below 1024, webhooks to a real server and `make install-service` (the packages were used). Other computers than the Pi 5 were not tried.
- chrony took the service's samples on a Pi 5 with the simulator (`noselect`), never yet with real GPS time. Accuracy is in milliseconds: no pulse per second over USB, and no real value of the USB delay is known yet (`measure-delay`).
- `tui` was tested in the Windows console (through a pseudo-console) and in a Cygwin pseudo-terminal, and by the owner over SSH in TermByte on a Pi 5, with the simulator. Through a service of an earlier build it shows the frequency with 3 decimals.
- `log` and `watch` without a terminal (`ssh HOST COMMAND`) ran on after the reader had gone, in a test on Windows with the POSIX build; to be checked on Linux. `ssh -t` avoids it.
- With a real device on a Pi 5 only a few changes were tried, all from the web app: drive, LED, output off and on, 5 MHz and a profile.
- The Debian packages (1.4.0) were built, installed, upgraded, removed and purged on a Pi 5 with Debian 13 (lintian: 2 warnings, no error). The Maintainer address in them is support@stratuo.com. chrony, which apt installs with them unless told not to, takes the place of systemd-timesyncd. The account `lbe-mini` stays after a purge. If `/etc/lbe-mini-gpsdo-control.conf` of an earlier `make install-service` differs from the package's, dpkg asks which to keep, and stops there without a terminal; a purge removes that file too.
- The Pi desktop app (1.5.0, 1.6.0) was run on a Pi 5 only on a virtual screen, without input. Not tried there: a real monitor, clicks and keys, with GTK 4.18 of Trixie, Wayland and labwc, fonts, `flock`, syslog, desktop notifications, the autostart entry, `install-gui` and start-up time on the Pi are untested.
- Both apps beside another program that has the device: automatic profiles stay off (a daily one that is due is loaded when the app takes the device over); `--export-csv` and `--export-pdf` without a window read only the app's own folder and follow only its own *Hide the position*; a service of an earlier version gives no live data (the app says so) until it is restarted. Once the app has the device, a service started later is refused until the app is closed. Tried with the simulator's one device only, never with a second one.
- Windows app: a copy that found its history folder taken at the start records no history until it is restarted, also after it has taken the device over. Pi desktop app: *Clear saved history* does not clear the service's.
- The app beside the system service of another account is untested on the Pi.
- Real device (1.7.0): not known are whether it returns N31, NC2_LS and BWSEL exactly as written (if not, `set` and `load` report a difference and end with exit code 1 although the plan is in), how long it takes to lock after a write, whether its receiver sends NAV-TIMELS, and how it behaves when the output is switched off without a person.
- Linux and the Pi (1.7.0): `chrony-status`, `--clients` and `measure-delay` with chrony were tried with made-up output of `chronyc` only, the leap warning never with chronyd, and the PPS guide not at all. The reports folder of the system service is readable only for its own account; `report --period ... --system` is meant for the others.
- Messages were sent only to test servers on 127.0.0.1, never to ntfy or another real service. `measure-delay` was never tried against a real time server; it uses IPv4 only.
- Long times were shortened in the tests: a still-running message after hours, the end of a real week or month, 30 minutes without lock, a survey of more than about a minute. Only the latest week or month that ended while the program was off gets its report afterwards.
- The apps' new pages were not tried with a screen reader, with Windows' high-contrast themes or, for the Pi desktop app, with a display scale (at 150 % four pages were looked at on a virtual screen of 1920 x 1200).
- With a hidden position `history.bin` still keeps the average position; `history=off` (service) or *Keep history* off (apps) prevents that. Text that is already in the Windows app's terminal stays until `clear`.
- For about 10 s around an added leap second the program's own NTP server (`ntp`, apps) answers as not synchronised.

## [1.0.3] - 2026-12-18

### Changed
- Internal structure: the device, protocol and server code is now one core shared by the command-line tool and the app (`core/`), everything that talks to Windows is in a platform layer (`plat/`), and the core writes its output through callbacks, to the console or to the app's terminal. This prepares a Raspberry Pi 5 version. No change in behaviour: commands, options, messages, pages, files and settings are as in 1.0.2.

### Documentation
- Build commands in the READMEs, the help guide and the source ZIP list the new files. Pictures that show the version number are taken again with 1.0.3.

### Known limitations
- Event Log entries show Windows' "description not found" line before the text, as the app installs no message file.
- Commands run for alerts are not waited for, so two can run at the same time. They run in the folder the app was started from, which is the Windows folder when it starts with Windows: give files a full path.
- Webhooks post one JSON format; services that want their own, such as ntfy, show it as raw text.
- Automatic profiles work only while the app is running, and apply without asking.
- No password for the status server and the UBX bridge; the bridge passes on the exact position.
- The Allan deviation and drift histogram are of the GPS receiver's clock, not of the output signal. The receiver reports its drift in whole nanoseconds per second, so the deviation at a few seconds stays at a few parts in 10^10 on a real device.
- The NTP server is experimental: tens of milliseconds of error, no holdover and no security.

## [1.0.2] - 2026-12-13

### Fixed
- Status server: a very long request could get past the check that only this PC is answered. Over-long requests are now refused ("431"), and HTTP/1.1 requests must name the host.
- Status server: requests in the absolute form (`http://127.0.0.1:10111/status`) are answered, and malformed requests get "400 Bad Request".
- `log`: adding to a log whose last line was cut off no longer loses the first new row.
- `log`: time stamps no longer repeat a second and then skip one, which had shortened the Allan deviation in `report`.
- `report`: impossible dates such as 31 April or 29 February 2026, and negative times, are now skipped.
- `report` and `log` accept a log saved by Excel as "CSV UTF-8".
- Webhooks: an address that redirects is reported as such instead of being counted as sent; the alert had been lost.
- `--webhook`: a wrong address is reported at once with exit code 2, not at the first alert.
- NMEA and UBX servers keep sending to a program that has finished sending its own data (for example `nc -N`).
- NTP server: version 1 requests are answered.
- `http`, `ubx`, `nmea`, `watch` and `log` now stop when the program reading their output closes.
- `log -o CON` writes to the console instead of waiting for the keyboard.
- An option that does not belong to the command (for example `watch -o`) is refused instead of being ignored (exit code 2).
- Profiles: `drive=` is read as strictly as the `drive` command, and a later bad `drive=` line is no longer ignored. A frequency out of range gets a clear message. `load` exits with code 1 for a profile that cannot be read.
- Messages: "1 row written", "1 satellite"; `-s` without a serial number gets a clear message; `--help` explains `watch`'s exit code 3 in full.
- App: a damaged history file, or one from another version, is no longer silently replaced. What can be read is kept, the old file is kept as `history-DATE-TIME.bad`, and the terminal says so.
- App: when the first copy closes while a second copy is open, the next copy started saves the history again. An `--export-csv` or `--export-pdf` run no longer stops the app from saving history.
- Stability and the PDF report count GPS losses and PLL unlocks the same way on every row. Separate losses close together are no longer merged on 7 days and longer, and a loss straight after a pause in sampling now counts on short ranges.
- Stability, the PDF report and the CSV export now include the newest minutes. 7 days and longer no longer show "no history" or less than 24 hours.
- Graphs on long time ranges show new data as it arrives, not up to hours later.
- The Frequency box no longer turns a decimal comma into a frequency ten times higher. "10,5M" is refused, as on the command line; "10,000,000" still works.
- A terminal line, alert command or webhook address that is too long is refused with a message. It is no longer cut short, or run with other text stuck to it. Non-English text is handled correctly.
- App: unknown start-up options, and options missing their value, are now reported (exit code 2).
- The terminal under the Frequency page shows the newest lines, not a blank pane.
- Enlarged windows can no longer be made so small that Dashboard labels overlap or Stability charts are cut off.
- The Run command hint on the Automation page no longer suggests a command that can lose lines.

### Documentation
- Help guide, manual, brochure, READMEs and the Docs page updated for 1.0.2: the new checks and messages, the history `.bad` file, the status server's IPv4-only address and its /status fields, the Run command example, and the closed-pipe limitation removed. The READMEs list every command, page and start-up option. Pictures that show the version number or a changed page are taken again with 1.0.2.

### Known limitations
- Event Log entries show Windows' "description not found" line before the text, as the app installs no message file.
- Commands run for alerts are not waited for, so two can run at the same time. They run in the folder the app was started from, which is the Windows folder when it starts with Windows: give files a full path.
- Webhooks post one JSON format; services that want their own, such as ntfy, show it as raw text.
- Automatic profiles work only while the app is running, and apply without asking.
- No password for the status server and the UBX bridge; the bridge passes on the exact position.
- The Allan deviation and drift histogram are of the GPS receiver's clock, not of the output signal. The receiver reports its drift in whole nanoseconds per second, so the deviation at a few seconds stays at a few parts in 10^10 on a real device.
- The NTP server is experimental: tens of milliseconds of error, no holdover and no security.

## [1.0.1] - 2026-12-13

### Fixed
- Command line: `lbe-mini-gpsdo-control-cli` now has a UTF-8 manifest (new `cli/lbe-mini-gpsdo-control-cli.rc` and `.manifest`), so file and folder names in any letters work on the command line (Windows 10 version 1903 or later), and the console shows them. The CLI build now runs `windres` first.
- NTP page: the **Correction** must be a whole number from -10000 to 10000 ms, as for `ntp --delay`. A wrong value is not used or saved, and the line under **Address** says why. A larger value saved by an older version is limited to that range.
- The app's first window opens fully inside the work area of its monitor, not under the taskbar.
- `report`: durations that round to whole minutes print without ".0" (299 s is "5 min", 3599 s is "60 min").

### Documentation
- Help guide, manual, brochure, READMEs and the Docs page updated for 1.0.1: the CLI build with its resource file, the Correction range, and the file-name limitation removed. Pictures that show the version number are taken again with 1.0.1.

### Known limitations
- Event Log entries show Windows' "description not found" line before the text, as the app installs no message file.
- Commands run for alerts are not waited for, so two can run at the same time. They run in the folder the app was started from, which is the Windows folder when it starts with Windows: give files a full path.
- Webhooks post one JSON format; services that want their own, such as ntfy, show it as raw text.
- Automatic profiles work only while the app is running, and apply without asking.
- No password for the status server and the UBX bridge; the bridge passes on the exact position.
- The Allan deviation and drift histogram are of the GPS receiver's clock, not of the output signal. The receiver reports its drift in whole nanoseconds per second, so the deviation at a few seconds stays at a few parts in 10^10 on a real device.
- The NTP server is experimental: tens of milliseconds of error, no holdover and no security.
- `log` and `watch` notice a closed output pipe only when they next print a line, which for them is the next alert.

## [1.0.0] - 2026-12-13

### Changed
- Command line: commands, options and values are checked before the device is opened. An unknown command or option, a missing or extra word, a missing value, or a value that is not a whole number in range (`-t`, `-i`, `-p`, `--hold`, `--delay`) is refused with a clear message and exit code 2. `help`, `plan`, `report`, `list`, `presets` and `diag` never open a device, and `COMMAND --help` prints the help.
- Command line: `--sim` works anywhere on the line, and `-s SERIAL` may also come after the command.
- `reg` takes addresses and values from 0 to 255, in decimal or as `0x` hex (`010` is ten, not octal), and says what it wrote. `load -y` says what it applied.
- `http` reads the output, drive and frequency again every 5 seconds, so changes made elsewhere show. 405 answers name the allowed methods.
- The NTP server answers with stratum 16 (unsynchronised) before GPS sync, instead of 0.
- Charts are redrawn only when something shown has changed, about once a second, and long ranges move every few seconds: the Dashboard drops from about 20 % of a CPU core to under 2 %.
- The window fits a 1280 x 720 screen at 150 % (minimum height 660 instead of 700), and the first window is never larger than the screen.
- **Alert sound** is remembered.
- The Sky plot's **Clear history** button is now **Clear trails**, as it also starts the heat map and estimate again.
- **Factory defaults** restores the real factory 10 MHz plan (VCO 6.1 GHz), as the device came, not a newly calculated one.
- App: unknown values for `--range`, `--page`, `--theme`, `--x`, `--y` and `--plot` are reported with exit code 2; with `--export-csv` or `--export-pdf` the message goes to the error output and no file is written.
- App: confirmation boxes no longer show the console's "[y/N]"; terminal lines can be up to 500 characters.
- Start-up (finding the signal and locking after the app starts or the device connects) no longer counts as a GPS loss or PLL unlock on Stability, in the PDF or in `/status` and `/metrics`, and `report` no longer gives a cold start at the beginning of a log as the longest loss. The time without signal still counts.
- `report`: a jump of more than three logging intervals counts as unrecorded time (one interval in the previous state), not as time in the last state. Times under 2 hours that are not whole minutes show one decimal (128 s reads 2.1 min).

### Fixed
- The status server checked the Host header loosely; it now needs exactly `127.0.0.1`, `localhost` or `[::1]` (with an optional port), so a look-alike name cannot get in by DNS rebinding. When all 8 connections are taken, the longest-waiting idle one is dropped for a new request.
- `report`, `diag` and `nmea --print` now print in the app's terminal.
- Profiles with odd low-speed dividers are refused; a profile of exactly 4095 bytes is accepted.
- In the app, file and folder names with letters outside the Windows code page work (Windows 10 version 1903 or later).
- The daily automatic profile loads only once a day, even when the PC's clock is set back.
- A RECOVERED line could be lost from the terminal.
- A device handle leaked each time the device was unplugged.
- `report` says when it runs out of memory on a very large log, and that the figures then cover only its start.
- The command line ends when its output pipe is closed (for example after `| more`), but a run with no output at all keeps running.
- A negative NTP **Correction** from the NTP page now works in a typed `ntp` command.
- On long ranges, start-up time inside an averaged history bucket no longer hides a real loss in the same bucket.
- `-t` runs of 50 days or more no longer stop early.
- `drive 8abc` is refused; `plan` and `set` refuse `nan`, `inf` and `0x10M`; `10mhz` is accepted like `10MHz`.
- `load` with a profile that gives only `frequency=` no longer rewrites a plan that already makes that frequency exactly.
- Recovery lines round the outage length (an 8-second loss reads 8 s, not 7 s).
- `report` explains a log with different columns (perhaps from an older version) and skips impossible dates.
- Webhook errors give the HTTP status code.
- Frequency page: a negative entry shows as wrong in the Preview, and **Write to device** checks the entry before asking. Bad port numbers on NMEA, NTP, status server and UBX bridge get a clear message.
- The terminal hint, also on Frequency, no longer cuts off.
- PDF: no "-0 ns/s", and an empty X-Y plot says "No history yet".
- Simulator: counts each simulated outage as a signal loss, and two copies at once keep each other's settings.

### Documentation
- Help guide, manual and READMEs updated for the beta fixes: exit codes, `COMMAND --help`, `reg` numbers, the http refresh, NTP stratum 16 before sync, how `report` counts gaps and start-up, the share of frequencies without an exact plan, a `--run` example that keeps every alert line, Factory defaults, terminal line length, file names, and new troubleshooting rows. Pictures 08 and 19 (command line) and 23 and 31 (Sky plot, now with **Clear trails**) are retaken, also in the manual and the brochure; the manual is still 51 pages.
- Copy review of the brochure, manual, help guide and Docs page: the device's full name (Leo Bodnar Mini Precision GPS Reference Clock), Leo Bodnar's configuration app named at first mention, how long the GPS signal usually takes, a note that Windows notifications make no sound of their own (**Alert sound** decides), what keeps running when the window is closed to the notification area, and that 1.0.0 was checked only with the simulator. Picture 14 (writing a profile) is retaken, and the pictures that show the version number are taken again with 1.0.0.

### Known limitations
- Event Log entries show Windows' "description not found" line before the text, as the app installs no message file.
- Commands run for alerts are not waited for, so two can run at the same time. They run in the folder the app was started from, which is the Windows folder when it starts with Windows: give files a full path.
- Webhooks post one JSON format; services that want their own, such as ntfy, show it as raw text.
- Automatic profiles work only while the app is running, and apply without asking.
- No password for the status server and the UBX bridge; the bridge passes on the exact position.
- The Allan deviation and drift histogram are of the GPS receiver's clock, not of the output signal. The receiver reports its drift in whole nanoseconds per second, so the deviation at a few seconds stays at a few parts in 10^10 on a real device.
- The NTP server is experimental: tens of milliseconds of error, no holdover and no security.
- The command-line program has no UTF-8 manifest, so file and folder names with letters outside the Windows code page do not work there; the app handles them.
- `log` and `watch` notice a closed output pipe only when they next print a line, which for them is the next alert.

## [0.8.0] - 2026-12-12

### Added
- **Black** theme: the dark theme on true black (title bar, menu, pages and terminal), with nearly black cards and boxes; text and buttons as in Dark. Its colours match Stratum NTP's Black theme. Choose it with **Theme** on **Settings**, or `--theme black` for one run.

### Changed
- **Dark** uses Stratum NTP's Dark colours: page #1C1C1E, cards #2C2C2E, borders and outlines #3A3A3C, text #F5F5F7 and dim text near #98989D, each grey with a touch of blue; the other dark greys keep their order between these. On Windows 11 the title bar takes the page colour.
- All three dark themes use Stratum NTP's accent, #0A84FF, for ticks, focus and the selected page; Black's text and buttons follow the new Dark. Light is unchanged, pixel for pixel.

### Fixed
- The UBX bridge passed on the filler bytes (0xFF) that the receiver's I2C port sends between messages, and a program that connected mid-message got half a message first. It now passes on only whole messages with a good checksum. Found when testing 0.7.0 on a real device.

### Documentation
- A two-page brochure and an annotated user manual (51 pages, with numbered markers on 15 pictures), as PDFs on the Docs page; their sources are in `docs/brochure` and `docs/manual`.
- The help guide now lists `--theme`, says that Ctrl+C and **Stop** also end `watch`, `sky` and `antenna`, names all the pages that share the time range, and describes pictures 29 and 39 as they are.

### Tested on a real device
- 0.7.0 with a mini GPS Reference Clock, firmware 1.17: `list`, `info`, `status`, `diag`, `log` and `report`, the status server and the UBX bridge (command line and app), the webhook **Test**, and both automatic profiles (with a profile equal to the device's settings, so nothing was written). Alerts were not raised, as the signal never dropped.

### Known limitations
- Event Log entries show Windows' "description not found" line before the text, as the app installs no message file.
- Commands run for alerts are not waited for, so two can run at the same time. They run in the folder the app was started from, which is the Windows folder when it starts with Windows: give files a full path.
- Webhooks post one JSON format; services that want their own, such as ntfy, show it as raw text.
- Automatic profiles work only while the app is running, and apply without asking.
- No password for the status server and the UBX bridge; the bridge passes on the exact position.
- The Allan deviation and drift histogram are of the GPS receiver's clock, not of the output signal. The receiver reports its drift in whole nanoseconds per second, so the deviation at a few seconds stays at a few parts in 10^10 on a real device.
- The NTP server is experimental: tens of milliseconds of error, no holdover and no security.

## [0.7.0] - 2026-12-12

### Added
- **Status server** for monitoring tools: `/status` as JSON and `/metrics` for Prometheus, port 10111, on the new **Automation** page or with `lbe-mini-gpsdo-control-cli http`. Never includes the position. `--http PORT` starts it for one run.
- **Alert actions**: each alert and recovery can be written to the Windows Event Log, run a command (with `GPSDO_ALERT` and `GPSDO_RAISED` set) or be posted as JSON to a webhook, with a **Test** button. Command line: `--event-log`, `--run "COMMAND"` and `--webhook URL` for `log` and `watch`.
- **Stability** page: reliability for the last 24 hours, 7 days, 30 days, 1 year and 5 years (GPS signal and PLL lock share, losses, longest loss, holdover, unlocks, largest drift), the Allan deviation of the receiver clock and a drift histogram. `lbe-mini-gpsdo-control-cli report FILE` gives the reliability figures and the Allan deviation of a log file.
- The PDF report has a third page with the Stability table and charts.
- **UBX bridge**: the receiver's UBX messages over TCP for u-center and PyGPSClient, port 10112, read-only. `lbe-mini-gpsdo-control-cli ubx`, or `--ubx PORT` for one run.
- **Copy diagnostics** on the About page: versions, device, state, servers, actions and the last 10 alerts, without the position. `lbe-mini-gpsdo-control-cli diag` prints the versions, device, state and plan.
- **Automatic profiles**: load a profile when a device (or any device) connects, and once a day at a set time; a time missed while the PC slept is caught up when the device is back, the same day.
- `--page stability` and `--page automation`.

### Fixed
- Pages with many controls, Automation in the dark theme most of all, could be left half drawn when the window first opened.

### Known limitations
- Event Log entries show Windows' "description not found" line before the text, as the app installs no message file.
- Commands run for alerts are not waited for, so two can run at the same time. They run in the folder the app was started from, which is the Windows folder when it starts with Windows: give files a full path.
- Webhooks post one JSON format; services that want their own, such as ntfy, show it as raw text.
- Automatic profiles work only while the app is running, and apply without asking.
- No password for the status server and the UBX bridge; the bridge passes on the exact position.
- The Allan deviation and drift histogram are of the GPS receiver's clock, not of the output signal.
- The NTP server is experimental: tens of milliseconds of error, no holdover and no security.

## [0.6.0] - 2026-12-11

### Added
- **NMEA server**: **Allow other computers** tick box, as on the NTP page; until now only `nmea --lan` on the command line could do it.
- **NMEA server**: choose the **Sentences** to send. VTG (course and speed) and GLL (position) are new; RMC, GGA, ZDA, GSA and GSV stay on at first. Command line: `--sentences RMC,GGA,...`.
- **NMEA server**: **Talker ID**: automatic (GP or GN, as before), always GP or always GN. Command line: `--talker auto|gp|gn`.
- **NMEA server**: **Position**: exact, rounded to about 1 km, or left out for time only. Command line: `--position exact|rounded|none`.
- **NMEA server**: a **Connected** list with each program's address and connection time, and a **Disconnect** button. The command line prints the addresses when programs connect or leave.

### Changed
- The About page's privacy note mentions that the NMEA position can be left out.

### Known limitations
- No password or address list for the NMEA server; Disconnect does not stop a program from connecting again.
- Left out position still sends the satellites in view, which hint at the region.
- The NTP server is experimental: tens of milliseconds of error, no holdover and no security.

## [0.5.1] - 2026-12-11

### Changed
- The **NTP server** is now an experimental, unsupported feature. Its page is left out of the menu until you tick **Show the NTP server page (experimental, unsupported)** on **Settings**, under a new **Experimental** heading. Unticking it stops the server and hides the page. A server that was left on starts again only while the page is shown. `--ntp PORT` and `--page ntp` show the page for that run only.
- The Help page in the app lists the Dashboard, and marks the NTP server as experimental.
- The **NTP server** page now warns, in amber, that the server is experimental and does not replace a real NTP server, and lists its limits: no pulse signal over USB, stratum 1 claimed, no holdover, runs only while the app runs, no authentication or rate limit, port 123 held by Windows Time, and little testing. The help guide has the same list.

### Known limitations
- The NTP server is experimental: tens of milliseconds of error, no holdover and no security. Serving other computers has not been tested.
- Dashboard charts leave out their keys, and their text gets small in a small window.
- The Home, Frequency, NMEA, NTP and Settings pages, the buttons and the menus keep the older look.

## [0.5.0] - 2026-12-10

### Added
- **Dashboard** page: GPS and PLL status and the signal loss count, with the sky plot, position scatter, X-Y plot, signal bars, history, satellite visibility and signal by network on one screen, with the time range and export buttons. Click a chart to open its page; **Enlarge** opens the whole Dashboard in its own window. `--page dashboard` starts there.

### Changed
- A newer look for the charts: each is a rounded card on a plain page, with a bold title and rounded signal bars.
- The controls of Sky plot, Satellites, History, Position and X-Y plot moved from below the chart to a toolbar above it. In a narrow window the Satellites toolbar takes a second row.

### Known limitations
- Dashboard charts leave out their keys, and their text gets small in a small window.
- The Home, Frequency, NMEA, NTP and Settings pages, the buttons and the menus look as before.

## [0.4.0] - 2026-12-06

### Added
- **Time range** for every graph on **Satellites**, **History** and **X-Y plot**: one drop-down under the chart, with the same setting on all three pages and in the charts' own windows. Choices: 5 minutes, 15 minutes, 1 hour (the default), 6 hours, 24 hours, 7 days, 30 days, 90 days, 1 year and 5 years. The choice is remembered. The time axes show UTC times for short ranges and dates for long ones.
- **Long-term history.** The app keeps one-second samples for an hour and averages them into coarser copies: 10 seconds for 24 hours, 5 minutes for 30 days and 1 hour for 5 years. A graph reads the finest copy that covers its range. The copies are saved in `%LOCALAPPDATA%\lbe-mini-gpsdo-control\history.bin` every 5 minutes and when the app closes, and loaded at the next start; about 6 MB when full. GPS, PLL and holdover faults are kept as exact seconds, so short faults still show on long ranges.
- On **Settings**: **Keep history for up to 5 years on this PC** (on) and **Clear saved history...**. The saved file includes the average position of your fixes, which the X-Y plot needs for East, North and Altitude.
- Only the first copy of the app writes the history file; a second copy only reads it.
- **Export CSV...** on the three pages: the chosen range, one row per sample at the finest resolution that covers it (1 second to 1 hour), with the seconds of each fault, signal strengths, satellites seen and used, the signal of each network and the clock drift. After the file name the app asks whether to include latitude, longitude and altitude; the default answer is No.
- **Export PDF...** on the three pages: an A4 report of the chosen range with a summary, the History, satellite visibility and SNR graphs and the X-Y plot as chosen in the app. It never contains the position. It uses Windows' **Microsoft Print to PDF** printer and the same chart drawing as the screen, always in light colours.
- App options `--range KEY` (`5m`, `15m`, `1h`, `6h`, `24h`, `7d`, `30d`, `90d`, `1y`, `5y`), `--history-dir DIR`, `--demo-history YEARS` (simulator only: made-up history to try long ranges), and `--export-csv FILE`, `--export-pdf FILE` and `--with-position`, which write the file from the saved history without a window or a device and then quit.

### Changed
- Every graph's time axis now covers exactly the chosen range, so with the default of 1 hour a new start shows a short line at the right edge. Before, the History page stretched to the data it held.
- The X-Y plot's time axis counts seconds, minutes, hours or days before now, whichever fits the range.
- GPS and PLL fault marks on the History graph are at least a few pixels wide, so a short fault shows on a long range.
- The satellite-count axis fits the data (it no longer goes up to 50 for 30 satellites).
- The charts on the three pages are a little shorter, to make room for a row with the time range and the two export buttons.
- Building the app needs `-lwinspool` (the printer functions).
- About page: the privacy text now says the history is saved on this PC.

### Known limitations
- **Export PDF** needs the **Microsoft Print to PDF** printer, which Windows 10 and 11 usually include but which can be switched off. It was tried on one Windows 11 PC only.
- A power cut or crash loses up to 5 minutes of history.
- Older history is averaged, so brief spikes in signal strength or drift do not show on long ranges.
- Times come from the PC's clock. If the clock is changed, the graphs can show a gap or overlap.
- The Position page still covers only the last hour of fixes.
- Tested with the simulator and made-up history, not yet over days with a real device.
- Menus, message boxes and file dialogs keep Windows' own look in Dark blue, as in Dark; the navy title bar needs Windows 11.

## [0.3.8] - 2026-11-30

The project folder is now `lbe-mini-gpsdo-control` (it was `leo-bodnar-gps`). If **Start with Windows** is ticked after moving the folder, untick and tick it again.

### Changed
- **New satellite network colours**, in light and dark versions: GPS green, GLONASS blue, Galileo purple, BeiDou pink, SBAS gold, QZSS teal. Used on the sky plot, the coloured signal bars and the SNR graph.
- The **sky plot** sits on its own disc: pale blue-grey in the light theme, black in the dark themes. Lettering on solid dots is dark or white, whichever reads better.

### Added
- **Colour by network** on the **Satellites** page: each bar takes its satellite network's colour, the same as on the sky plot (GPS, GLONASS, Galileo, BeiDou, SBAS, QZSS). Satellites used in the fix are solid; tracked ones are pale with an outline. A key lists the networks in view. The choice is remembered and also applies to the chart's own window.
- App option `--by-network`: the same for one run, without saving it.
- **Satellite visibility history (seen vs active)** under the signal bars on **Satellites**, and in the chart's own window: satellites with a signal (line) against satellites used in the fix (filled area) over the last hour, with UTC times and the latest counts.
- **Satellite SNR by constellation** below it: the average C/N0 of each network's tracked satellites over the last hour, in the network colours, each line ending in the network's letter, with the latest averages in the key.

### Known limitations
- The SNR graph is left out when the window is shorter, and both graphs when it is shorter still.
- The visibility history starts empty each run, shows at most the last hour, and takes its times from the PC clock.
- In network colours, a satellite used in the fix and one only tracked differ in fill (solid or pale), not in hue.
- Menus, message boxes and file dialogs keep Windows' own look in Dark blue, as in Dark; the navy title bar needs Windows 11.

## [0.3.7] - 2026-11-30

### Changed
- **Dark blue** is less saturated: a muted slate navy instead of a strong blue, at about the same lightness. Status, satellite-system and signal colours are unchanged.

### Known limitations
- Menus, message boxes and file dialogs keep Windows' own look in Dark blue, as in Dark; the navy title bar needs Windows 11.

## [0.3.6] - 2026-11-30

### Changed
- **License**: back to the **BSD 3-Clause License** (BSD-3-Clause), replacing the CC BY 4.0 license of 0.3.5. Restored in `license.md`, the source file headers, `--version`, the program's file properties, the About page and its **View license** fallback link, the readmes and the help guide.
- The About page calls the app open source again.

### Added
- `license.txt`, the BSD 3-Clause License as a plain text file, in the project folder and beside both programs (`cli/license.txt`, `gui/license.txt`). Keep it with the programs when you copy them elsewhere. **View license** now opens it (it opened `license.md` before; that file stays, with the same text).

### Known limitations
- Copies of 0.3.5 that were already given out keep the CC BY 4.0 license they came with.
- Menus, message boxes and file dialogs keep Windows' own look in Dark blue, as in Dark; the navy title bar needs Windows 11.

## [0.3.5] - 2026-11-30

The version jumps from 0.0.33 to 0.3.5.

### Added
- **Dark blue** theme: the dark theme in navy, from the **Theme** button on **Settings** or `--theme blue`. The title bar, menu, pages, charts, buttons and terminal turn blue; status, satellite-system and signal colours stay as in the other themes so they keep their meaning. The title bar colour needs Windows 11; on Windows 10 it stays dark grey.

### Changed
- **License**: from this version LBE-Mini GPSDO Control is licensed under the [Creative Commons Attribution 4.0 International license](https://creativecommons.org/licenses/by/4.0/) (CC BY 4.0) instead of the BSD 3-Clause License. You may share and adapt it, also commercially, if you give credit. Updated: `license.md`, the source file headers (`SPDX-License-Identifier: CC-BY-4.0`), `--version`, the About page and its **View license** fallback link, the readmes and the help guide. Versions up to 0.0.33 keep the BSD 3-Clause License.
- The About page no longer calls the app open source, since CC BY 4.0 is not an open-source software license.

### Known limitations
- Creative Commons advises against its licenses for software: CC BY 4.0 does not mention source code or grant patent rights.
- Menus, message boxes and file dialogs keep Windows' own look in Dark blue, as in Dark.

## [0.0.33] - 2026-11-30

### Changed
- Renamed to **LBE-Mini GPSDO Control**; the long name is **LBE-Mini GPSDO Control for Leo Bodnar Mini Precision GPS Reference Clock**. The name GPSDO Config was already used by another Leo Bodnar tool on GitHub (mhx/gpsdo-config).
- New file names: the app is `gui/lbe-mini-gpsdo-control.exe` (source `lbe-mini-gpsdo-control.c`, `.rc`, `.manifest`, `.ico`), the command-line tool is `cli/lbe-mini-gpsdo-control-cli.exe` (source `lbe-mini-gpsdo-control-cli.c`), and the guide is `docs/lbe-mini-gpsdo-control-help.html` and `.pdf`.
- The command is now `lbe-mini-gpsdo-control-cli`. In the app's terminal, typing `gpsdo-config-cli` or `minigps` before a command still works, and so does the program name on its own (it shows the command list).
- Settings move to `HKEY_CURRENT_USER\Software\lbe-mini-gpsdo-control`. On first start the app copies them from `Software\gpsdo-config` (or, if that is missing, `Software\minigps`); the old key is left in place.
- If **Start with Windows** was on, the app replaces the old `GPSDO Config` start-up entry, which pointed at the removed `gpsdo-config.exe`, with one for itself named `LBE-Mini GPSDO Control`. This happens the first time the new app is started by hand.
- The simulator's saved state is `%TEMP%\lbe-mini-gpsdo-control-sim.dat`, so the simulator starts afresh once. Default log files are named `lbe-mini-gpsdo-control-log-<date>-<time>.csv`; profiles start `# LBE-Mini GPSDO Control profile`. Older profiles still load.

### Not renamed
- Frozen copies of earlier versions, the `MINIGPS_` and `GPSDO_SIM` names, and the internal window class names.
- Dated documents: the recommendations and the hardware test report of 2026-11-30 keep the name they were written under.

## [0.0.32] - 2026-11-30

Fixes from the first write test on a real device ([tests/hardware/hardware-test-2026-11-30.md](tests/hardware/hardware-test-2026-11-30.md)).

### Fixed
- `ntp` typed in the app's terminal now uses the **Correction** saved on the NTP page, and says so, unless the line gives its own `--delay`. Before, it served time without any correction: 69 ms out on the test device instead of about 4 ms.
- The NTP server waits until it has 10 s of GPS time, not 3 s, before it answers as synchronised. On the real device its first answers were up to 15 ms out while the estimate settled.
- The device name no longer goes blank after a write. Reading it can fail while the device is busy; it is now tried three times, and the known name is shown if it still fails.
- A `plan` or `set` typed in the terminal now also fills in the **Frequency** box, so the box matches the device and the preview.

### Changed
- `output on|off` now reads the setting back and says `Output on, verified.`; a mismatch is an error.
- `blink on|off` now says what it did, and that the device cannot report it.

## [0.0.31] - 2026-11-30

### Added
- A **Command list** button beside **Run** and **Stop** in the terminal, on both the **Terminal** and **Frequency** pages. It prints the full `gpsdo-config-cli` command list in that terminal without leaving the page, the same as typing `help`.

### Changed
- The terminal's heading mentions the new button.

## [0.0.30] - 2026-11-29

### Added
- Closing the window keeps the app running in the notification area (the hidden icons by the clock). The device, NMEA and NTP servers and recording carry on. The first time in each run, a Windows notification says so.
- Click the icon to open the app again; right-click it for **Open** and **Exit**. Its tooltip shows the GPS and PLL state.
- While the app is in the notification area, alerts and recoveries also show as Windows notifications. They are silent; **Alert sound** still decides about beeping.
- On **Settings**, under **Running**: **Keep running in the notification area when the window is closed** (on by default) and **Start with Windows, in the notification area**.
- **Start with Windows** adds `"<path>\gpsdo-config.exe" --tray` to `HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Run`, so it also appears in Windows' Startup apps list. Unticking it removes the value.
- App option `--tray`: start in the notification area without showing the window.
- Starting the app again with no options, while it is already running, shows the running copy instead of opening a second one.

### Changed
- If the recording is running when Windows signs out, the log file is closed properly.

### Known limitations
- Start with Windows stores the path of the program it was ticked in. If the program is moved, or the tick was made in a frozen copy, untick and tick it again in the copy you want.
- If Start with Windows is switched off in Windows' Startup apps list, the box on Settings still shows it ticked.
- The icon's menu keeps Windows' own light look in the dark theme.
- Only a plain start is passed to the running copy; starting with any option, such as `--sim`, opens a second copy.

## [0.0.29] - 2026-11-29

### Changed
- Renamed to **GPSDO Config**; the long name is **GPSDO Config for Leo Bodnar Mini Precision GPS Reference Clock**.
- New file names: the app is `gui/gpsdo-config.exe` (source `gpsdo-config.c`, `.rc`, `.manifest`), the command-line tool is `cli/gpsdo-config-cli.exe` (source `gpsdo-config-cli.c`), and the guide is `docs/gpsdo-config-help.html` and `.pdf`.
- The command is now `gpsdo-config-cli`. In the app's terminal, typing `minigps` before a command still works. The prompt in front of the typing line is sized to fit the longer name.
- Settings move to `HKEY_CURRENT_USER\Software\gpsdo-config`. On first start the app copies them from `Software\minigps`, which is left in place.
- Simulator settings are `GPSDO_SIM`, `GPSDO_SIM_FAULT`, `GPSDO_SIM_ORBIT` and `GPSDO_SIM_ACQUIRE`; its saved state is `%TEMP%\gpsdo-config-sim.dat`, so the simulator starts afresh once.
- Default log files are named `gpsdo-config-log-<date>-<time>.csv`; profiles start `# GPSDO Config profile`. Older profiles still load.

### Not renamed
- Frozen copies of earlier versions, the `MINIGPS_` names inside the source code and the internal window class names.

## [0.0.28] - 2026-11-29

### Fixed
- Menu buttons no longer stay in their hover colour after the mouse moves across the menu, in both themes. When the mouse went straight from one button to the next, the first was never repainted.

## [0.0.27] - 2026-11-29

### Fixed
- Satellites are labelled with their network letter as well as their number (G14 for GPS, R14 for GLONASS) on the **Satellites** chart and in `status --sats`. GPS and GLONASS reuse numbers, so on a real device the same number appeared twice.
- `status --sats` and the Satellites chart no longer switch between two numbering schemes from one second to the next: the older NAV-SVINFO list is ignored while NAV-SAT is arriving, as the sky plot already did.
- In a narrow window the chart puts the letter above the number so labels do not run together.

## [0.0.26] - 2026-11-28

### Added
- **About** in the menu, between Help and Settings: logo, version, description, credits, license, privacy, **Visit website** and **View license**.
- App option `--page about`.

### Changed
- **Help** now holds only the page guide, with **Open help guide** and **Command list**.

### Known limitations
- The 0.0.25 limitations about the drawn text and links now apply to the About and Help pages.

## [0.0.25] - 2026-11-28

### Changed
- The Help page is now a spacious, scrolling About card: logo, name and version, description, **Credits**, **License**, **Privacy**, **Pages**, and buttons **Visit website**, **View license**, **Open help guide** and **Command list**.
- The layout follows the About page of Stratum NTP.

### Known limitations
- The card's text and links are drawn by the app, so screen readers do not read them and the links cannot be reached with Tab; the buttons below do the same jobs.
- **View license** opens `license.md` in Notepad if it is beside the program or one folder up, otherwise the license on opensource.org. The web links and this button were not clicked in testing.

## [0.0.24] - 2026-11-28

### Added
- Title bar shows the version and platform: `GPSDO Sysconfig v0.0.24 (x64)`.
- Copyright (C) 2026 Martin Niec, Stratuo, www.stratuo.com: on the Help page (with a button to the website), in `--version` and the command list, the file properties, readmes and help guide.
- BSD 3-Clause License: `license.md`, source file headers, readmes and a License section in the help guide.

### Changed
- `--version` now prints three lines: version and platform, copyright, license.

### Not covered
- `nmea-reader/` has no license notice yet.

## [0.0.23] - 2026-11-28

### Changed
- The Windows app is now **GPSDO Sysconfig**, long name **GPSDO Sysconfig for Leo Bodnar Mini Precision GPS Reference Clock**. The long name heads the Help page, help guide, readme and the program's file properties.
- New logo (`gui/applogo.svg`) and icon (`gui/favicon.ico`).

### Unchanged
- File names (`minigps-gui.exe`, `minigps.exe`, `minigps-help.pdf`), the `minigps` commands and saved settings.

## [0.0.22] - 2026-11-28

### Fixed
- NTP: the filter now covers the last 30 seconds of messages (it covered about 3 on the real device), and waits 3 seconds before serving.
- NTP in the app: every device message now reaches the server, not only about 4 of 12 a second.
- NMEA: one set of sentences a second, stamped with the true time to 10 ms. Before, the real device's messages went out about 12 times a second with the time cut to whole seconds.

### Measured on one real device (firmware 1.17)
- With `ntp --delay 53`, over 5 minutes against internet NTP servers, the served time was a median 0.1 ms early, 90 % of the time between 1.4 ms early and 10.9 ms late (worst 14.2 ms late).
- NMEA gave 26 sentence sets in 25 seconds, each in a different second.

### Known limitations
- The 53 ms correction comes from that one device and PC. It is not built in: set **Correction** or `--delay` yourself.
- Internet time used as the reference can itself be a few milliseconds out.
- The app's NTP and NMEA pages were retested with the simulator only; the real device was tested with the commands.
- The other 0.0.21 limitations (port 123, leap seconds, no real NTP client or other computer tried) still apply.

## [0.0.21] - 2026-11-28

### Added
- **NTP time server**: command `ntp [-t SEC] [-p PORT] [--lan] [--delay MS]` and an **NTP server** page in the app with a switch, **Allow other computers**, port, correction, address and **Copy**.
- App options `--page ntp` and `--ntp PORT`.

### Behaviour
- Off, and for this PC only, unless switched on. The app remembers the choice.
- Until it has had 4 GPS time messages, and 5 seconds after they stop, it answers as unsynchronised (stratum 0), so clients do not use it.
- Only client requests are answered, with 48 bytes.

### Known limitations
- No pulse signal reaches the PC over USB. Measured on one real device (firmware 1.17, 9 minutes, against internet NTP servers, `tools/measure-delay.c`): the served time was a median 53 ms late (90 % of the time 52 to 70 ms). **Correction** / `--delay` 53 offsets the typical part. The simulator figure was 108 ms.
- The real device sends its time message about 12 times a second, so the 32-message window covers about 3 s, not 32, and the NMEA server sends more than once a second with the time cut to whole seconds.
- Port 123, which most clients require, is usually held by the Windows Time service, so on such a PC it cannot be used while that service runs.
- Leap seconds are not announced.
- Tested with the simulator and a small test client on another port. Not tried with Windows' or any other real NTP client, from another computer, or on the real device.
- With `--sim` the time served is this PC's own time.

## [NMEA reader 0.0.01] - 2026-11-28

### Added
- New separate app in `nmea-reader/`: shows NMEA 0183 from a TCP server, serial port or log file in plain words, with a satellite table and an explanation of each sentence.

### Known limitations
- Serial reading has not been tried with a real receiver. See `nmea-reader/readme.md`.

## [0.0.20] - 2026-11-28

### Added
- **Heat map** switch on the Sky plot page: the sky in cells of 10 degrees of azimuth by 5 of elevation, coloured red through yellow to green by average signal strength.
- **Sky estimate** switch: an estimated skyline in each direction and the share of the sky that is open above it.
- App options `--heat` and `--estimate`.

### Changed
- **Clear trails** is now **Clear history** and also empties the heat map.

### Method of the estimate
- A satellite counts as clear when its signal is at least 20 dB-Hz at the horizon, rising to 30 dB-Hz at 45 degrees and above; otherwise as blocked. A cell is clear when at least half its samples are.
- In each direction the skyline is the elevation that disagrees with the fewest cells. Directions with fewer than 3 observed cells are left out, and no figure is given until 18 of 36 are judged.
- The open share is weighted by area on the sky dome.
- The idea of estimating sky visibility from which satellites are seen follows Xu, Hsu, Lu and Cai, *GPS Solutions* 24, 59 (2020). Only the paper's abstract could be read, so this is not their algorithm, which uses machine learning.

### Known limitations
- The thresholds are chosen by hand and have not been checked against a real antenna.
- The figure leans high: where no satellite has passed behind the upper part of an obstruction, that part is assumed open.
- Weak signals from a poor antenna or cable look the same as obstructions. Reflected signals can make blocked sky look clear.
- Samples are collected only with a 3D fix, and only while the app is running; nothing is saved to disk.
- The red to green scale is hard to read with red-green colour blindness.
- Tried with the simulator, whose building it put at about 90 % open sky against a true 86 %, and with made-up data.

## [0.0.19] - 2026-11-28

### Added
- **NMEA server** page in the app's menu, with the server switch, port, the address to connect to (`127.0.0.1:10110`) and a **Copy** button.
- App option `--page nmea`.

### Changed
- The NMEA switch and port moved from the **Settings** page to the new page. Saved choices still apply.

### Known limitations
- The address shown is for programs on this PC. For other computers, use the command `nmea --lan` and this PC's network address.
- The address is shown even while the server is off; the line under it says whether it is on.
- Tested only with the simulator.
- The 0.0.18 limitations still apply.

## [0.0.18] - 2026-11-28

### Added
- NMEA 0183 server over TCP, port 10110 by default: RMC, GGA, ZDA, GSA and GSV once a second.
- Command `nmea [-t SEC] [-p PORT] [--lan] [--print]`.
- **NMEA server** switch and port on the app's **Settings** page, off until switched on; the choice is remembered. App option `--nmea PORT`.
- The app and `nmea` now ask the receiver for its dilution of precision (UBX NAV-DOP).
- Building now needs `-lws2_32`.

### Security
- The server listens only on this PC (127.0.0.1). Only the command's `--lan` option opens it to other computers, which can then read your position. There is no password or encryption.

### Known limitations
- The sentences are built by minigps from the receiver's binary data; they are not the receiver's own NMEA.
- Not for setting a clock precisely: data arrives over USB with a delay that has not been measured.
- Output stops while a terminal command is reading the receiver, including `nmea` typed in the app's terminal.
- GSA and GSV follow NMEA 4.0 numbering without signal or system identifiers; VTG, GLL and magnetic variation are not sent.
- At most eight programs at once. A program that stops reading is disconnected.
- Tested only with the simulator and a test client, not with a real device or mapping software.
- The 0.0.17 limitations still apply.

## [0.0.17] - 2026-11-28

### Added
- **Heat map** style on the Position page, laid out like figure 4 of Fan and Ma, *GPS Solutions* 18 (2014): fixes on an east/north grid with three rings and eight spokes, coloured by how crowded their neighbourhood is (yellow densest, then green, red and blue).
- Satellites in use drawn as stars at their sky positions, with one highlighted: the weakest signal, or one chosen from a list.
- A line showing the direction in which a range error on the highlighted satellite would move the position, how far 1 m of range error moves it, and an HDOP estimate, all worked out from satellite geometry.
- App option `--plot heat|dots`.

### Changed
- The Position page opens as a heat map. The earlier dot plot is the **Dots** style, and the choice is remembered.

### Known limitations
- Colours rank the fixes into quarters, so they compare fixes with each other and say nothing about absolute density.
- The figure in the paper colours simulated runs by the size of an injected satellite error. A receiver cannot report that, so colour here means density.
- The line and HDOP give every satellite equal weight and ignore the separate clocks of different networks; the receiver's own solution is weighted differently.
- The line comes from the satellites in use now, while the cloud covers up to an hour.
- The simulator's position noise is not tied to any satellite, so its cloud does not follow the line.
- Tried only with the simulator. The line's maths was checked against a separate position solve on 200 random skies.
- The 0.0.16 limitations still apply.

## [0.0.16] - 2026-11-28

### Added
- **X-Y plot** page: plot any two of time, best signal, average signal in use, satellites used, receiver clock drift, east, north and altitude from the last hour. **Swap X and Y** exchanges the axes; both choices are remembered. The plot can be opened in its own window.
- App options `--page xy`, `--x NAME` and `--y NAME`.

### Known limitations
- Each axis is scaled to its own data, so east against north is stretched; the **Position** page keeps equal scales.
- Samples are taken once a second and kept only while the app runs. A CSV log cannot be opened in the plot.
- No pointing at a dot to read its values, and no fitted line or correlation figure.
- Identical samples sit on top of each other, so a dot can stand for many.
- Tried only with the simulator, whose signal strength and satellite count barely change.
- The 0.0.15 limitations still apply.

## [0.0.15] - 2026-11-28

### Added
- **Position** page: a scatter plot of position fixes in metres east and north, with circles holding 50% and 95% of them, the latest fix, east and north spread, and altitude.
- Optional **Reference** box for a known latitude and longitude, remembered between runs. Without it, fixes are compared with their average. **Clear points** starts again. The plot can be opened in its own window.
- App options `--page position` and `--ref TEXT`.

### Changed
- The simulator's position now wanders by about a metre in a random pattern instead of tracing a small circle, and its altitude varies.

### Known limitations
- Without a reference position the plot shows how much the fixes wander, not how wrong they are.
- The reference's accuracy limits the error figures, and altitude is not compared with a reference.
- Only 3D fixes from the last hour are kept, only while the app runs. They are not saved or added to the CSV log.
- Fixes are not collected while a terminal command is reading the receiver.
- One far-off fix widens the scale until it is an hour old or the points are cleared.
- Tried only with the simulator.
- The 0.0.14 limitations still apply.

## [0.0.14] - 2026-11-28

### Added
- Satellite trails on the sky plot, showing where each satellite has been in the last three hours.
- Trails are coloured by signal strength (C/N0) in five bands: no signal, under 25, 25 to 34, 35 to 41, 42 dBHz and over.
- Horizon mask for modelling obstructions: a minimum elevation all round and higher sectors, for example `10, 90-180:35`. The masked sky is shaded, satellites behind it get a dotted ring, and the key counts how many of those the receiver is using. The mask is remembered.
- **Show trails** and **Clear trails** on the Sky plot page, and the app option `--mask TEXT`.
- Simulator: `MINIGPS_SIM_ORBIT=N` moves the satellites N times faster than real ones, with a made-up building to the south-east.

### Known limitations
- The mask only changes the sky plot. It is not sent to the receiver and does not affect the fix, the Satellites chart or the `sky` command.
- Trails are collected only while the app is running and are not saved or recorded in the CSV log.
- Trails are not collected while a terminal command is reading the receiver.
- Real satellites move about half a degree a minute, so trails take several minutes to appear. Positions are whole degrees, so trails look slightly jagged.
- The mask is typed by hand; the app does not work it out from the trails.
- Trails and mask have been tried only with the simulator.
- The 0.0.13 limitations still apply.

## [0.0.13] - 2026-11-28

### Removed
- The **Advanced** heading in the menu. All page names are now one list.

### Known limitations
- The 0.0.12 limitations still apply.

## [0.0.12] - 2026-11-28

### Removed
- The **Advanced** switch in the menu. **Satellites**, **History**, **Frequency** and **Terminal** are now always shown, still under the **Advanced** heading.

### Known limitations
- The 0.0.11 limitations still apply, except the one about the **Advanced** switch and screen readers.

## [0.0.11] - 2026-11-28

### Added
- Left-hand menu with icons: **Home**, **Sky plot**; an **Advanced** group with **Satellites**, **History**, **Frequency** and **Terminal**; and **Help** and **Settings** at the bottom.
- **Advanced** switch that shows or hides the Advanced group, and a menu button that shrinks the menu to icons. Both are remembered.
- **Help** page with buttons for the help guide and the command list.
- App options `--page NAME` and `--collapsed`.

### Changed
- The app is split into pages instead of showing everything at once. Theme and alert sound moved to **Settings**.
- The terminal has its own page and also appears under **Frequency**, where changes are written. **Antenna test** switches to the terminal to show its report.
- The chart button that cycled between views is gone; each view is a menu item.
- The chart on a page grows with the window.
- The window starts smaller (1000 x 760 at 100% scaling).

### Known limitations
- Alerts and terminal output are not shown on other pages; alerts still appear in the status bar.
- The menu was tested by sending clicks to its buttons. Mouse hover, tooltips and keyboard use have not been tried.
- The menu buttons need Space, not Enter, from the keyboard, and the **Advanced** switch does not report on or off to screen readers.
- **Open help guide** has not been tried.
- The 0.0.10 limitations still apply.

## [0.0.10] - 2026-11-28

### Added
- Satellite chart, history and sky plot can each open in a separate window that can be maximised: press **Enlarge** on the chart or double-click it. Text, dots and lines grow with the window. F11 maximises, Esc closes.
- Sky plot colours by satellite network: GPS blue, GLONASS red, Galileo green, BeiDou orange, SBAS purple, QZSS pink, with a count of satellites used per network.
- App option `--window` to open the starting view in its own window.

### Changed
- On the sky plot, state is now shown by style: solid for used in fix, ringed for tracked, thin outline for no signal.

### Fixed
- The terminal's opening line now mentions `sky` among the commands Stop can end.

### Known limitations
- Only simulated GPS, GLONASS and Galileo satellites have been seen on the plot; the BeiDou, SBAS and QZSS colours have not.
- Window sizes and positions are not remembered.
- The `sky` command's text plot is not coloured.
- The 0.0.09 limitations about a real receiver and overlapping satellites still apply.

## [0.0.09] - 2026-11-28

### Added
- Sky plot in the app: satellite positions by elevation and azimuth, coloured by used in fix, tracked or no signal.
- `sky [-t SEC]` command: a text sky plot and a table of satellite positions.
- App option `--sky` to start on the sky plot.

### Changed
- The chart button now cycles satellites, history and sky plot, and names the view it will switch to.
- The simulator gives satellites azimuths and a mix of GPS, GLONASS and Galileo.

### Known limitations
- The sky plot has only been run against the simulator. How a real receiver numbers its satellites, especially through the older NAV-SVINFO message, is not confirmed.
- Satellites close together in the sky can overlap on the plot; the `sky` table lists them all.
- The chart button's cycling has not been clicked through.
- The 0.0.07 limitations still apply.

## [0.0.08] - 2026-11-27

### Changed
- The app is now **mini GPS reference**, and the unit is called a "device" rather than a "clock" in the app, messages and documents, because it is a frequency reference and not a timekeeping instrument.
- App labels: **Device**, **Write to device**, *Running on the device*; the disconnect alert reads "device disconnected".
- New profiles are offered as `reference-profile.ini`. Profiles saved earlier still load.

"Clock" remains in the vendor's product and app names, and where it means the GPS receiver's internal clock, the PLL chip, the PC's clock or an audio master clock.

### Known limitations
- The 0.0.07 limitations still apply.

## [0.0.07] - 2026-11-27

### Added
- Frequency presets: `presets` command, preset names in `plan` and `set` (e.g. `set rtlsdr`), and preset buttons in the app. A button fills the box and previews; it does not write.
- Antenna placement test: `antenna [-t SEC]` command and **Antenna test** button, with the change from the previous test while the app stays open.
- Startup check: **ACQUIRING** while no GPS signal has been seen yet, and a hint after 3 minutes without signal or PLL lock.

### Changed
- App title no longer says "(simulator)"; the status bar still shows **Simulated clock**.
- App icon now shows a square wave (frequency output) instead of a clock face.
- The recording counter reads `Rec: N rows`; the terminal shows the file name.

### Known limitations
- The audio (22.5792 and 24.576 MHz) and video (27 MHz) preset values are common standard rates added by minigps, not figures from Leo Bodnar.
- The antenna test and startup check have only run against the simulator. Run the antenna test after the PLL has locked, or the start-up period lowers the result.
- The startup time is counted from when minigps starts watching, not from when the device was powered.
- The `antenna` comparison is only kept while one program stays open, so separate command-line runs do not compare.
- The 0.0.06 limitations still apply.

## [0.0.06] - 2026-11-27

### Added
- App themes: **Follow Windows** (default), **Light** and **Dark**, chosen with the **Theme** button and remembered.
- A sun, moon or half-circle on the **Theme** button shows the current choice.
- App icon, drawn by `gui/make-icon.ps1`.
- App option `--theme system|light|dark` for one run.

### Changed
- The app build needs `-ldwmapi -luxtheme` and `minigps.ico`.
- The app stores the theme choice in the registry under `HKEY_CURRENT_USER\Software\minigps`.

### Known limitations
- In dark mode the Theme menu, message boxes and file dialogs keep Windows' own appearance. The terminal is dark in both themes.
- Switching Windows between light and dark while the app is open has not been tested.
- The command-line program has no icon.
- Real-clock use so far: `list`, `info` and `blink` only (firmware 1.17). The 0.0.05 limitations still apply.

## [0.0.05] - 2026-11-27

### Added
- `save FILE` and `load FILE` settings profiles (frequency plan, drive, output state); app buttons **Save profile** and **Load profile**.
- Holdover time after the GPS signal is lost: in `status`, alerts, the app's GPS indicator and history (amber), and a `holdover_s` CSV column.
- Output power next to each drive setting, as published by Leo Bodnar for 10 MHz.
- A note when a frequency is outside the published 400 Hz to 810 MHz.

### Changed
- The GPS alert now reads "GPS signal lost, holdover".
- `drive` prints a confirmation line.
- `log` and **Record log** refuse to add to a file whose columns differ, so logs from 0.0.04 and earlier need a new file.
- The screenshot script clears stray typing from the app's input line before copying the window.

### Known limitations
- Holdover is inferred from the clock's GPS signal flag; the clock does not report it. It has only been seen in the simulator.
- Holdover counting starts again if the app or command stops watching for more than 3 s.
- `save`, `load` and the new app buttons have not been run against a real clock. The app's save and load file dialogs are untested.
- Real-clock use so far: `list`, `info` and `blink` only (firmware 1.17).
- `plan_better()` still uses a placeholder ranking.
- A `status`, `log` or `watch` command in the app's terminal pauses the status panel, history, recording and the app's own alerts.
- The app's disconnect alert has not been tested.

## [0.0.04] - 2026-11-27

### Added
- Alerts for lost GPS signal, GPS fix and PLL lock, and for their recovery, with a 3 s hold time.
- `watch` command (exit code 3 on an alert) and `--hold SEC` / `--beep` for `watch` and `log`.
- App alerts in the terminal, status bar and taskbar, with an optional **Alert sound**; reports a disconnected clock.
- Simulator fault switch for testing: environment variable `MINIGPS_SIM_FAULT=START,LENGTH` in seconds.

### Changed
- `log` now reports alerts instead of every GPS or PLL state change.

### Fixed
- A command rejected by the clock (`HidD_SetFeature failed (error 31)`, seen with `blink off`) is now tried up to five times. The cause is not known and the retry has not been seen to act on hardware.
- App: the Blink LED box now stays correct when the blink command fails.

### Known limitations
- Real-clock use so far: `list`, `info` and `blink` only (firmware 1.17). Everything else is tested with the simulator.
- `plan_better()` still uses a placeholder ranking, so the highest GPS reference frequency wins when several exact plans exist.
- A `status`, `log` or `watch` command in the app's terminal pauses the status panel, history, recording and the app's own alerts.
- The app's disconnect alert has not been tested.
- History is not kept after the app closes. Logs do not record which clock they came from.
- App screenshots 10-15 in the help guide still show version 0.0.03.

## [0.0.03] - 2026-11-27

### Added
- `log [-t SEC] [-i SEC] [-o FILE]` records GPS signal, PLL lock, fix, satellites, C/N0, position and receiver clock drift to CSV.
- App: **Record log** button writes the same CSV once a second while the status panel keeps working.
- App: **Show history** graphs the last hour of GPS and PLL state, best and average C/N0, and clock drift.
- App start-up options `--log FILE` and `--history`.

### Changed
- The app window is 24 pixels taller to make room for the two buttons.
- Building the app now also needs `-lcomdlg32`.

### Known limitations
- Tested only with the simulator; nothing has run on a real clock yet.
- `plan_better()` still uses a placeholder ranking, so the highest GPS reference frequency wins when several exact plans exist.
- A `status` or `log` command in the app's terminal pauses the status panel, history and recording.
- History is not kept after the app closes. Logs do not record which clock they came from.
- There are no alerts for lost lock yet.

## [0.0.02] - 2026-11-26

First numbered version.

### Added
- **Protocol analysis** of the original VB6 "mini GPS Clock Configuration" v1.10 app ([analysis.md](analysis.md)): USB HID 1DD2:2211, feature-report commands, read-back layout, input reports, UBX messages and the Si5324/Si5328 divider model. Includes an annotated disassembly and the scripts that made it.
- **minigps CLI** (`cli/minigps.exe`, 64-bit, static):
  - commands `list`, `info`, `status [-t SEC] [--sats]`, `plan FREQ`, `set FREQ [-y]`, `output on|off`, `drive 8|16|24|32`, `blink on|off`, `reg ADDR VALUE --force`
  - `-s SERIAL` to choose between several clocks, and `--version`
  - an exact divider search in place of the original's table and trial and error. It uses the same two VCO windows as the original app; when no plan is exact it picks the nearest whole frequency and reports the error in Hz and ppb.
  - writes are confirmed, then read back and checked
  - `status` asks for both NAV-SAT and the older NAV-SVINFO, so newer u-blox receivers work, and also shows NAV-CLOCK drift and accuracy. It switches these messages off again on exit, including on Ctrl+C.
- **Simulator** (`--sim` or `MINIGPS_SIM=1`):
  - starts at factory settings and keeps changes in `%TEMP%\minigps-sim.dat`
  - `status` replays a cold start: no signal, 2D fix, 3D fix, then PLL lock
- **minigps-gui** Windows app (`gui/minigps-gui.exe`, 64-bit, static):
  - output, drive and blink controls
  - frequency preview, write with verify, and a Factory defaults button
  - live GPS and PLL indicators, fix, UTC time, position, receiver clock and a satellite C/N0 chart
  - **built-in terminal** that runs any minigps command, with command history and Stop or Ctrl+C. Every button runs its matching command there.
  - start-up options `--sim`, `--exec "CMD"` and `--freq F`
  - connects to the clock by itself and reconnects after an unplug
- **Documentation**: a help guide with screenshots, [docs/minigps-help.pdf](docs/minigps-help.pdf) (11 pages, built from `docs/minigps-help.html`); a console screenshot renderer (`docs/render-terminal.ps1`); and a window capture script for the app (`docs/capture-window.ps1`).

### Known limitations
- Tested only with the simulator; nothing has run on a real clock yet.
- `plan_better()` still uses a placeholder ranking, so the highest GPS reference frequency wins when several exact plans exist.
- While a `status` command runs in the app's terminal, the app's status panel pauses.
