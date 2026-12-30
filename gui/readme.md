# LBE-Mini GPSDO Control

<img src="applogo.svg" alt="LBE-Mini GPSDO Control logo" width="96">

**LBE-Mini GPSDO Control for Leo Bodnar Mini Precision GPS Reference Clock** (Windows app, `lbe-mini-gpsdo-control.exe`, and desktop app for the Raspberry Pi, `lbe-mini-gpsdo-control-gtk`). Not made by Leo Bodnar Electronics. A menu on the left leads to the pages **Home**, **Dashboard**, **Sky plot**, **Satellites**, **History**, **Stability**, **Position**, **X-Y plot**, **Frequency**, **NMEA server**, **Automation**, **Alerts**, **Events**, **NTP server** (hidden until ticked on **Settings**), **Terminal**, **Help**, **About** and **Settings**. The app provides:

- output on/off, drive strength (with output power at 10 MHz) and LED blink; output and drive ask before they change anything
- save and load settings profiles
- frequency preset buttons, an antenna placement test and a startup check
- on **Home**: ready to use (PLL locked for 15 minutes, a rule of time), since when the PLL is locked (date, time, epoch and duration; after a restart from the saved history), the receiver's estimate of its time accuracy, this PC's clock against GPS time, and an announced leap second
- on **Frequency**: frequencies with up to 9 decimal places and periods such as `100us`, *Other plans...* with up to 10 plans to choose from, up to six buttons of your own (*My frequencies*), and a result line with the check after a write and the wait for the PLL
- on **Satellites**: antenna tests saved under a name, listed best first with the difference to the best
- satellite signal bars (optionally coloured by network) with seen-vs-active and SNR-by-constellation history graphs
- a **Dashboard** with seven charts on one screen, under the GPS and PLL status and since when the PLL is locked
- one **Time range** from 5 minutes to 5 years for the graphs on Dashboard, Satellites, History, Stability and X-Y plot, kept as long-term history on this PC
- a **Stability** page: reliability over the last day, week, month, year and 5 years, Allan deviation and a drift histogram
- an **Automation** page: a status server for monitoring tools (JSON and Prometheus), a read-only UBX bridge for u-center and PyGPSClient, and profiles loaded when a device connects or at a set time each day
- an **Alerts** page: alert actions (Windows Event Log, a command or a webhook, with a message format for ntfy), how long a change must last, limits for satellites in use, mean signal and holdover, a still-running message, weekly or monthly reports with *Report now...*, and switching the output off after a long loss of lock. Limits, message, reports and switching off are off until set
- an **Events** page: the newest 500 entries of the event log, with *Export...* and *Open folder*
- a web page at `/` of the status server, for a browser or phone
- export of that history as CSV or as an A4 PDF report
- light, dark, dark blue, black or follow-Windows theme (on **Settings**, remembered between runs)
- holdover time while the GPS signal is lost
- the frequency plan running on the device, with a preview calculator and write/verify
- history graphs over the chosen time range, and CSV recording
- a sky plot of satellite positions, coloured by satellite network
- a heat map or dot plot of position fixes, in metres from their average or from a known position, with satellite error direction
- a position survey (48 hours unless changed) on **Position**, whose result can become the reference position of the plots
- an X-Y plot of any two history values
- a signal strength heat map of the sky, and an estimate of how much of the sky is open
- an NMEA 0183 server over TCP for other programs on this PC (switched on, with its address to copy, on the **NMEA server** page)
- an NTP time server, experimental and unsupported, on the **NTP server** page, which is hidden until ticked on **Settings** (accuracy limited: no pulse signal over USB)
- satellite trails on the sky plot, coloured by signal strength; trails and heat map are kept between runs
- a horizon mask on the sky plot to model obstructions (display only)
- any chart in its own window, which can be maximised (**Enlarge** or double-click; F11 maximises, Esc closes)
- alerts for lost GPS signal, fix, PLL lock or device, with optional sound
- keeps running in the notification area when the window is closed, with Windows notifications for alerts, and can start with Windows (both on **Settings**)
- live GPS signal and PLL lock indicators, fix, UTC time, position and receiver clock drift
- a satellite signal-strength chart
- on **Settings**: *Read-only* (no change of frequency, output, drive or registers from the app), *Hide the position* and *Ready after* so many minutes of lock (1 to 1440)
- on **About**: *Self-test* beside *Copy diagnostics*, about 20 seconds, read-only
- a built-in **terminal** that runs any `lbe-mini-gpsdo-control-cli` command, with a **Command list** button that prints them all
- live data on every page also while a background service, another copy of the app or `tui` has the device; Home says through whom

The device controls run their matching `lbe-mini-gpsdo-control-cli` commands in the terminal, so the terminal is also a log of what was changed.

Current version: **1.1.0**, released on 30 December 2026, shared with the CLI (see the Versions section in [../cli/readme.md](../cli/readme.md)). Each version keeps a copy here as `lbe-mini-gpsdo-control-<version>.c` and `.exe`, from 1.1.0 also of the files it includes and of the GTK app in `gtk`. What is new since 1.0.3, and what was not tried, is in [../changelog.md](../changelog.md).

## Build

MSYS2 MINGW64 shell, from this folder. The device, protocol and server code is in the core, `../core/lbe-mini-gpsdo-control-core.c`, and everything that talks to Windows is in the platform layer, `../plat/plat-win.c`; both are compiled in. The other core files, the charts, the drawing layer and the pages in `pages-*.c` are `#include`d and need no place in the command:

```
windres lbe-mini-gpsdo-control.rc -O coff -o lbe-mini-gpsdo-control-res.o
gcc -m64 -O2 -Wall -Wextra -mwindows -o lbe-mini-gpsdo-control.exe lbe-mini-gpsdo-control.c ../core/lbe-mini-gpsdo-control-core.c ../plat/plat-win.c lbe-mini-gpsdo-control-res.o -lhid -lsetupapi -lws2_32 -lwinhttp -lcomctl32 -lcomdlg32 -lgdi32 -ldwmapi -luxtheme -lwinspool -static
```

The logo is `applogo.svg`; the icon built into the program is `favicon.ico`. The older `lbe-mini-gpsdo-control.ico` and `make-icon.ps1` are no longer used.

`lbe-mini-gpsdo-control.rc` embeds the icon and `lbe-mini-gpsdo-control.manifest`, which turns on modern control styles and DPI awareness.

## GTK 4 app (Raspberry Pi desktop)

`gtk/lbe-mini-gpsdo-control-gtk.c` is the same app for the desktop of the Raspberry Pi, in the package `lbe-mini-gpsdo-control-gtk`, with every page of the Windows app: **Home** (with the device selector), **Dashboard** (a click on a card opens its page), **Sky plot**, **Satellites**, **History** (with Record log...), **Stability**, **Position**, **X-Y plot**, **Frequency**, **NMEA server**, **Automation** (status server, UBX bridge, automatic profiles), **Alerts**, **Events**, **NTP server** (shown only when ticked on Settings or asked for; on Linux with a *chrony* group that shows what `chrony-status` says), **Terminal**, **Help**, **About** and **Settings**. The chart pages have Enlarge (the chart in its own window; Esc closes it, F11 fills the screen); those with a time range also Export CSV... and Export PDF... It uses the same core, the same chart code (`charts-*.c`, with `charts-stab.c` for the Stability page) drawn by `draw-cairo.c`, the cairo/Pango back end of `draw.h`, and owns the device through the same owner functions as the Windows app, so CLI and `tui` commands work beside it; when a service, the app or a `tui` has the device it works through that program (*Beside a service*, below). No device I/O on the GTK main thread: a worker thread owns the device, the servers' callbacks and webhooks post their results back to it. Changes to the device are confirmed in a dialog; files are opened and saved only through `GtkFileDialog`.

Eight more files are `#include`d by it: `gtk/gtk-history.c` (the history file, Record log, CSV and PDF export), `gtk/gtk-servers.c` (NMEA, NTP and status servers, UBX bridge, alert actions, webhook, automatic profiles; the NMEA, Automation and NTP pages), `gtk/gtk-alerts.c` (the Alerts and Events pages, messages, reports, the switches on Settings), `gtk/gtk-plans.c` (preview, other plans, My frequencies, the result line), `gtk/gtk-state.c` (ready state, clocks and leap second on Home, the hidden position), `gtk/gtk-tests.c` (antenna test, survey, self-test, chrony), `gtk/gtk-touch.c` (the layout for small touch screens) and `gtk/gtk-cards.c` (Help and About).

```
make -f makefile.linux gui                       # Linux: sudo apt install libgtk-4-dev librsvg2-common first
sudo make -f makefile.linux install-gui          # program, .desktop file, icon, license and help guide (not tried; the package is the usual way)
../tests/scripts/phase8/build-gtk8.sh            # Windows, MSYS2 UCRT64 (GTK 4 is not in MINGW64); needs C:\msys64\ucrt64\bin on PATH to run
lbe-mini-gpsdo-control-gtk [--sim] [--exec "COMMAND"]... [--page NAME] [--history] [--sky] [--window] [--theme system|light|dark|blue|black]
    [--freq F] [--range KEY] [--heat] [--estimate] [--by-network] [--mask TEXT] [--ref TEXT] [--x NAME] [--y NAME] [--plot heat|dots]
    [--log FILE] [--history-dir DIR] [--demo-history YEARS] [--export-csv FILE [--with-position]] [--export-pdf FILE]
    [--nmea PORT] [--http PORT] [--ubx PORT] [--ntp PORT] [--size WxH] [--set NAME=VALUE]... [--version] [--help]
```

The options mean what they mean for the Windows app (table below); `--size WxH` sets the window size, `--set NAME=VALUE` saves a setting first (a wrong name or value exits with code 2). On Linux the app draws with GTK's cairo renderer unless `GSK_RENDERER` is set: with Vulkan the window stayed black on a Raspberry Pi 5. `--tray` and `--collapsed` are refused: there is no notification-area icon and no icon-only menu.

On a touch screen the app changes to a layout made for 7 inch and 1280 x 720: full screen, a menu of tiles, larger controls and text, scrolling with a finger, the desktop's on-screen keyboard. *Settings*, *Touch layout*, or `--set touch=0|1|2` (automatic, on, off) and `--set full-screen=0|1` set it by hand. It was tried on a virtual screen with a virtual finger only.

| Windows app | GTK app |
|---|---|
| Registry `HKCU\Software\lbe-mini-gpsdo-control` | Key file `gtk.ini` in `~/.config/lbe-mini-gpsdo-control` (on Windows `%LOCALAPPDATA%\lbe-mini-gpsdo-control-gtk`, or under `XDG_CONFIG_HOME`). Keys for `--set`: `theme`, `range`, `mask`, `reference`, `x-axis`, `y-axis`, `ntp-delay`, `alert-sound`, `sky-heat`, `sky-estimate`, `sky-trails`, `by-network`, `position-heat`, `keep-history`, `ntp-menu`, `nmea-on`, `nmea-lan`, `nmea-port`, `nmea-sentences`, `nmea-talker`, `nmea-position`, `ntp-on`, `ntp-lan`, `ntp-port`, `http-on`, `http-lan`, `http-port`, `ubx-on`, `ubx-lan`, `ubx-port`, `act-system-log`, `act-command`, `act-webhook`, `act-format`, `alert-hold`, `alert-sats`, `alert-signal`, `alert-holdover`, `heartbeat`, `report`, `report-send`, `lock-off`, `lock-off-min`, `read-only`, `hide-position`, `ready-after`, `favourites`, `auto-conn-on`, `auto-serial`, `auto-conn-profile`, `auto-time-on`, `auto-time`, `auto-time-profile`, `touch`, `full-screen`. |
| `history.bin` in `%LOCALAPPDATA%\lbe-mini-gpsdo-control`, named mutex | The same file format in `~/.local/share/lbe-mini-gpsdo-control` (`g_get_user_data_dir()`), or `--history-dir`; the writer holds `flock()` on `history.lock` there, other copies only read. When the GTK app is built on Windows for tests, it takes the Windows app's own mutex, so the two never write one file together. A `history.bin` written by the Windows app loads (checked on Windows; arm64 has the same layout). |
| Beside a service: the copy that holds the history folder goes on recording its own `history.bin`; only a copy that writes nothing shows the service's history | Shows the service's history and lets go of its own folder meanwhile (*Beside a service*, below). |
| Notification-area icon, close to tray, balloon alerts | No icon (Wayland and labwc have no common tray). Alerts show as desktop notifications (`GNotification`) while the window is not in front (not tried on a real desktop); to keep the device watched with the window closed, run `serve`, whose live data and history the app then shows. |
| Start with Windows | Settings: *Start with the desktop*, an XDG autostart entry `~/.config/autostart/com.stratuo.lbe-mini-gpsdo-control.desktop` (not tried). Not in a build on Windows. |
| Alert action *Write it to the Windows Event Log* | *Write it to the system log (syslog)* (not tried from the app). Not in a build on Windows, which never writes the Event Log. |
| Microsoft Print to PDF | cairo's PDF surface: the same three A4 pages, white paper. |
| Help guide and license beside the exe | Looked for beside the program, in `..` and `../..` (`license.txt`) or `../docs` and `../../docs` (the help guide), and in `../share/doc/lbe-mini-gpsdo-control` (installed by `install-gui`). The logo comes from the icon theme (`share/icons/hicolor/scalable/apps`), else beside the program or in `../plat` or `../../plat`. |
| Started plainly while a copy runs: that copy comes to the front | The same: a start without options (the menu entry) brings the running copy's window forward and ends (`GApplication` on the session bus); any option starts a second copy, as on Windows. |

The `.desktop` file and the icon are `../plat/com.stratuo.lbe-mini-gpsdo-control.desktop` and `../plat/com.stratuo.lbe-mini-gpsdo-control.svg` (the logo of `applogo.svg`). `make -f makefile.linux install-gui` puts them, the program, `license.txt` and the help guide under `PREFIX` (default `/usr/local`; `DESTDIR` honoured) and refreshes the icon and desktop caches; `uninstall-gui` removes them. Neither was tried; the package installs the same files under `/usr`.

**Beside a service** (or another copy of the app, or `tui`) the app does not open the device: it subscribes to that program's data through the control channel and shows it on every page, with *Live data through the background service* on Home and in the status bar. If the service keeps a history (`serve --history`, on by default on Linux), the graphs show that one, sent through the channel, so the service's file need not be readable for the desktop user; the app then writes no history and lets go of its own folder, which may be the same one. Output, Drive, Blink, Write to device, Factory defaults and the profiles run through the service after the same questions, which say so. A Yes given after that program has ended changes nothing, and the app says so. The controls are grey while that program is read-only, and the position is hidden while it hides it, also in a CSV export whose question is still open. Alert actions, the still-running message, reports and *Output off* are then up to the program that has the device (for a service: `serve --alerts` and its other options; beside a `tui` the app goes on, except for *Output off*): the boxes on the Alerts page are greyed and say so; the limits stay usable, as they count for what this app shows. The return of a lost device is reported by the program that reported the loss. Automatic profiles stay off meanwhile, and *Clear saved history* leaves the service's history alone. The app looks for the system service of another account too, before it opens anything, and says so if you are not in its group `lbe-mini`. When the service ends, the app waits 8 s for it to come back (if the device was unplugged, 70 s from the moment it is back, longer than the unit's `RestartMaxDelaySec=1min`), then opens the device itself, takes its folder again and goes on with the file there. Such a takeover does not load the profile for a connected device, unless the device had been unplugged meanwhile; a daily profile that became due is loaded then. From then on a service cannot start until the app is closed: a user's own finds the socket taken, a system service finds the device locked (`plat_hid_own()`, `flock` on the hidraw device; not tried with a real one). A saved history that cannot be read, or that was not read because *Keep history* was off, is never written over. All this was tested with the simulator only.

A close while a terminal command runs stops it and closes the device only after it has ended; after 5 s a dialog offers *Wait* or *Quit now* (which ends the app without closing the device and says so on stderr). A close while the core's question is on screen is not seen by GTK (the window is under a modal dialog): answer the question, then close.

For the tests only, `GPSDO_GTK_LAYOUT=FILE` makes the app write, twice a second, where its named controls are and what they show, and `GPSDO_GTK_TEST_HOLD=MS` keeps a terminal command's thread that long after it ends. `GPSDO_GTK_HISTORY_DUMP=FILE` saves the history as it came from a service, and at the end the app's as `FILE.end`. Tests: `../tests/scripts/phase7`, `../tests/scripts/phase8` and `../tests/scripts/phase8b`.

## Options

```
lbe-mini-gpsdo-control [--sim] [--exec "COMMAND"]... [--freq F] [--log FILE] [--history] [--sky] [--heat] [--estimate] [--by-network] [--range KEY] [--history-dir DIR] [--demo-history YEARS] [--export-csv FILE] [--export-pdf FILE] [--with-position] [--window] [--tray] [--page NAME] [--collapsed] [--mask TEXT] [--ref TEXT] [--plot heat|dots] [--nmea PORT] [--http PORT] [--ubx PORT] [--ntp PORT] [--x NAME] [--y NAME] [--theme system|light|dark|blue|black]
```

| Option | Meaning |
|---|---|
| `--sim` | Use the simulated device (or set `GPSDO_SIM=1`). The simulated settings are shared with `lbe-mini-gpsdo-control-cli --sim`. |
| `--exec "COMMAND"` | Run a terminal command at start-up; repeatable, run in order. |
| `--freq F` | Fill in the frequency box and calculate its plan. |
| `--log FILE` | Start recording to a CSV file. |
| `--history` | Start on the History page. |
| `--sky` | Start on the Sky plot page. |
| `--window` | Also open the starting view in its own window. |
| `--page NAME` | Start on `home`, `dashboard`, `sky`, `satellites`, `history`, `stability`, `position`, `xy`, `frequency`, `nmea`, `automation`, `alerts`, `events`, `ntp`, `terminal`, `help`, `about` or `settings`. |
| `--collapsed` | Start with the menu showing icons only. |
| `--tray` | Start in the notification area without showing the window. Start with Windows uses this. |
| `--mask TEXT` | Horizon mask for this run, for example `"10, 90-180:35"`, without changing the saved one. |
| `--ref TEXT` | Reference position for this run, for example `"51.47790, -0.00147"`, without changing the saved one. |
| `--x NAME`, `--y NAME` | X-Y plot axes for this run: `time`, `best`, `average`, `used`, `drift`, `east`, `north` or `alt`. |
| `--plot STYLE` | Position page style for this run: `heat` or `dots`. |
| `--nmea PORT` | Start the NMEA server on this port for this run, without changing the saved choice. |
| `--http PORT`, `--ubx PORT` | Start the status server or the UBX bridge on this port for this run, for this PC only. |
| `--ntp PORT` | Start the experimental NTP server on this port for this run, for this PC only, and show its page for this run. |
| `--heat` | Sky plot as a heat map for this run. |
| `--estimate` | Show the sky visibility estimate for this run. |
| `--by-network` | Colour the satellite bars by network for this run. |
| `--range KEY` | Time range for this run: `5m`, `15m`, `1h`, `6h`, `24h`, `7d`, `30d`, `90d`, `1y` or `5y`. |
| `--history-dir DIR` | Keep the history in this folder (it must exist or have an existing parent) instead of `%LOCALAPPDATA%\lbe-mini-gpsdo-control`. The simulator saves nothing without it. |
| `--demo-history YEARS` | With `--sim`: fill the history with made-up data back for this many years (a number above 0, up to 5), to try long ranges. |
| `--export-csv FILE` | Write the history of the range to a CSV file from the saved history, without a window or a device, then quit. |
| `--export-pdf FILE` | The same as an A4 PDF report. |
| `--with-position` | With `--export-csv`: add latitude, longitude and altitude. Left out while *Hide the position* is on. |
| `--theme MODE` | `system`, `light`, `dark`, `blue` (Dark blue) or `black` for this run, without changing the saved choice. |

An unknown option, an option without its value, an unknown value for `--range`, `--page`, `--theme`, `--x`, `--y` or `--plot`, a `--demo-history` that is not a number above 0, or more than 16 `--exec` is shown in a message box and the app exits with code 2; with `--export-csv` or `--export-pdf` the message goes to stderr (if there is one) and no file is written. The app has a UTF-8 manifest, so file and folder names may use any letters (Windows 10 version 1903 or later).

## How it works

- The charts and plots (sky plot, position, X-Y plot, history, visibility, SNR, satellite bars, stability and the cards they sit on) draw only through `draw.h`, a small drawing interface (pens, brushes, lines, polygons, ellipses, rounded rectangles, text with measurement, clipping). `draw-gdi.c` is its GDI back end and is `#include`d by `lbe-mini-gpsdo-control.c`, so the build command does not change. Double buffering, the dashboard's per-tile scaling and the PDF printer stay in the window code. `../tests/scripts/phase6/painter-check.py` checks that the painters name no Win32 type or call.
- Most of the chart code (history samples and views, the demo history, the History graph, network colours, trails, sky, position, X-Y, visibility and SNR graphs, cards and bars) is in `charts-history.c`, `charts-demo.c`, `charts-history-draw.c`, `charts-sky.c` and `charts-bars.c`, `#include`d by `lbe-mini-gpsdo-control.c` and by the GTK app below; The history samples and their tiers are in `../core/lbe-mini-gpsdo-control-history.c`, shared with `serve`. The Stability page's statistics, report and CSV export are in `charts-stab.c`; the window code stays in `lbe-mini-gpsdo-control.c`.
- `lbe-mini-gpsdo-control.c` is linked with the core the CLI uses (`../core/lbe-mini-gpsdo-control-core.c`, with `../plat/plat-win.c`), and sends the core's output and its questions into the terminal pane through the core's output callbacks (`lbe_set_io()`). A CLI confirmation prompt becomes a Yes/No dialog box, without the console's "[y/N]". A typed line may be up to 500 characters and 511 bytes in UTF-8; a longer one is refused with a message, not cut short.
- The newer pages are in files of their own, `#include`d by `lbe-mini-gpsdo-control.c` as well: `pages-alerts.c` (Alerts, Events, and the switches Read-only, Hide the position and Ready after on Settings), `pages-home.c` (the lines on Home), `pages-output.c` (other plans, My frequencies, the result line), `pages-tests.c` (antenna test, survey, self-test) and `pages-dialog.c` (the small window they share). The rules are the core's; files are read and written on threads of their own.
- One worker thread owns the device. It polls input reports for the status panel and runs queued commands one at a time, so the device is never used by two threads at once.
- The device is opened through the core's owner functions (`own_open()`), which also open the control channel, a named pipe for this Windows user only: while the app has the device, `lbe-mini-gpsdo-control-cli` commands in a console run through the app instead of saying the device is busy.
- When a `serve`, another copy of the app or a `tui` already has the device, the worker subscribes to its data (the hidden command `app-feed`, as the GTK app does) and feeds the reports to the same parser; Home shows *Live data through the background service* (or *another copy of the app*, *the text screen (tui)*). Changes, alerts, hidden position, read-only, profiles and the takeover when that program ends are as described under *Beside a service* above; only the history differs (table there). If that program sends no data, the app says that it is using the device *in an earlier version that sends this app no data*, and asks again after 60 s. Tests: `../tests/scripts/nopi/app-win-feed.ps1`.
- A `status`, `log` or `watch` command typed in the terminal reads the GPS data stream itself, so the status panel, history and recording pause until it ends; the same goes for `sky`, `antenna`, `diag` and the server commands (`reads_stream()`). Beside another program that has the device nothing pauses. Alerts go on; `log` and `watch` print them themselves.
- History samples and Record rows are taken once a second on the UI thread, from the same data as the status panel. Rows are written by the CLI's `log_row()`.
- A `plan` or `set` command, typed or clicked, also updates the preview in the frequency panel.
- Trails hold up to 360 points per satellite, one each time its position changes by a degree or after a minute. Each segment takes the average C/N0 since the previous point. A gap of more than two minutes is not joined up.
- Mask text: a bare number is a minimum elevation all round; `FROM-TO:ELEVATION` is a sector, clockwise from `FROM` to `TO`. Entries are separated by commas, and where they overlap the higher one wins.
- The position plot keeps one point per 3D fix, up to 3600. Offsets use the WGS84 length of a degree at the reference latitude. The 50% and 95% radii are nearest-rank percentiles of the horizontal distance.
- Heat map: each fix is given the number of fixes in a 5 x 5 block of a 48 x 48 grid around it, and the ranks are split into quarters. The error line is `inverse(G'G) g` for the highlighted satellite, where each row of `G` is `[-east, -north, -up, 1]`.
- The X-Y plot reads the same once-a-second samples as the History page. Against time, samples more than 3 seconds apart are not joined.
- A change of frequency, output or drive made with a button is asked for in a dialog and then runs in the terminal with `-y`. The check after the write and the wait for the PLL run on the command's thread, so the window stays usable.
- The antenna test and the survey use the data the app receives anyway, so graphs, alerts and servers go on meanwhile.
- To try trails without waiting, set `GPSDO_SIM_ORBIT=120` with `--sim`.

## History

`lbe-mini-gpsdo-control.c` keeps four copies of the samples, each averaged from the one-second samples as they arrive (`tier_def`): 1 s for 1 hour, 10 s for 24 hours, 5 min for 30 days and 1 h for 5 years, 64,710 samples in all (about 6 MB). A range uses the finest copy that covers it, thinned to at most 1,700 points for drawing (`hview_build`). Each sample holds the seconds with each fault, so averaging keeps fault times exact.

The copies are written to `history.bin` (header, then for each tier its running average and its samples) by `hist_save()`: every 5 minutes, at exit and at sign-out, to a temporary file that replaces the old one. `hist_open()` takes a named mutex; only the owner writes, and `--export-csv` and `--export-pdf` never take it. A file that is damaged or has another layout keeps the tiers that were read whole; the writing copy renames the old file to `history-YYYYMMDD-HHMMSS.bad` before it can be overwritten, and the terminal says so.

`sky.bin` in the same folder holds the sky plot's heat map and trails, with a checksum: read at the start, written every 5 minutes and at exit by the copy that owns the history while *Keep history* is on, removed by *Clear trails*. A damaged file is renamed `sky.bin.bad`.

The event log (`events.csv`, `events-1.csv`), saved antenna tests (`antenna.csv`), surveys (`survey.csv`, with the position) and `reports` are in the data folder `%LOCALAPPDATA%\lbe-mini-gpsdo-control`, also with `--history-dir`; with `--sim` in `%TEMP%\lbe-mini-gpsdo-control-sim-data` or `GPSDO_DATA_DIR`. With *Hide the position* on, `history.bin` still keeps the average position; only *Keep history* off prevents that.

`export_csv()` writes the finest copy that covers the range. `export_pdf()` opens the **Microsoft Print to PDF** printer as an A4 portrait device context and draws the page with the screen's own chart functions (`draw_history`, `draw_vis`, `draw_snr`, `draw_xy`) under an anisotropic mapping, so the report matches the screen.

## Screenshots

The app screenshots in `../docs/screenshots` (the `-gui-` pictures from 10 to 47) were made with `../docs/capture-window.ps1`, run against the simulator from a fresh state:

```
# 10-18 also take --theme light; 20-gui-dark.png is 18 with --theme dark
# 23-gui-sky.png: 45 s with GPSDO_SIM_ORBIT=120 and --sim --theme light --sky --heat --estimate --mask "10, 90-170:38"
# 25-gui-sky-window.png: the separate window, GPSDO_SIM_ORBIT=120, 45 s with --sim --theme light --sky --window
# 10, 11 take --page home; 14 takes --page frequency
# 29-gui-xy.png: 40 s with --sim --theme light --page xy --x time --y alt
# 28-gui-position.png: 150 s with --sim --theme light --page position --plot heat
# 26-gui-satellites.png: --page satellites; 27-gui-settings.png: --page settings --collapsed; 30-gui-nmea.png: --page nmea --nmea 10110; 32-gui-ntp.png: --page ntp --ntp 12300; 33-gui-about.png: --page about; 34-gui-help.png: --page help; 31-gui-sky-heat.png: 200 s with GPSDO_SIM_ORBIT=300, --sky --heat --estimate
# 21-gui-antenna.png: --page satellites, after an antenna test started there; 46-gui-alerts-page.png: --page alerts; 47-gui-events.png: --page events
capture-window.ps1 lbe-mini-gpsdo-control.exe 10-gui-main.png      9   --sim --page home
capture-window.ps1 lbe-mini-gpsdo-control.exe 11-gui-acquiring.png 1   --sim --page home
capture-window.ps1 lbe-mini-gpsdo-control.exe 12-gui-plan.png      8   --sim --freq 28.8M
capture-window.ps1 lbe-mini-gpsdo-control.exe 13-gui-terminal.png  6.6 --sim --exec "status -t 30 --sats"
capture-window.ps1 lbe-mini-gpsdo-control.exe 14-gui-write.png     8   --sim --page frequency --freq 28.8M --exec "save bench.ini -y" --exec "set 28.8M -y" --exec "drive 16" --exec "load bench.ini -y"
capture-window.ps1 lbe-mini-gpsdo-control.exe 15-gui-history.png  45  --sim --history --log history-demo.csv
capture-window.ps1 lbe-mini-gpsdo-control.exe 18-gui-alerts.png   28  --sim --history      # with GPSDO_SIM_FAULT=12,60
```

The script has the window draw itself with `PrintWindow` (`PW_RENDERFULLCONTENT`), so other windows on the screen never end up in the picture. Give the window time to finish drawing: a picture taken while it is still updating can miss a control or a group-box frame.

## Tested on hardware

Changing settings was tested on a real device with version 0.0.30: output on and off, drive strength, frequency, profiles and factory defaults all read back correctly. Version 0.7.0 was tested with a real device, firmware 1.17, without changing its settings: `list`, `info`, `status`, `diag`, `log` and `report`, the status server and the UBX bridge (command line and app), the webhook **Test**, and both automatic profiles. Alerts were not raised, as the signal never dropped, and u-center itself was not tried with the bridge. Versions 1.0.0 to 1.0.3 were checked only with the simulator.

Version 1.1.0: both apps were tested with the simulator only, the Windows app on Windows 11, the GTK app on Windows and on a Raspberry Pi 5 (Raspberry Pi OS 64-bit, Debian 13), there on a virtual screen, not on a real monitor or touch screen. The service and the web app also ran with a real device: see [../cli/readme.md](../cli/readme.md).

## License

Copyright (C) 2026 Martin Niec, Stratuo - [www.stratuo.com](https://www.stratuo.com)

LBE-Mini GPSDO Control (the software, its source code and its documentation) is free, open-source software, licensed under the BSD 3-Clause License (BSD-3-Clause): see [license.txt](license.txt), kept beside the program (the same text is in license.md).

The license covers this project's own work, not Leo Bodnar Electronics' software, files or names. This project is not made or endorsed by Leo Bodnar Electronics.
