# choice27: the chosen functions, released with 1.1.0

Tests of 26 functions that are new in 1.1.0. Everything runs on the simulator, on Windows with MSYS2 in `C:\msys64`. The core and web suites also run on the Raspberry Pi with the simulator. Nothing here may be pointed at the real device.

**Not complete in this repository.** The older test folders `phase1` to `phase4`, `phase6` to `phase8b` and `plan-rank` are not published. Without them `run-all.sh`, `linux-core.sh`, `area-b.sh` and `events-test-build.sh` stop or report missing files, and so do the parts of `area-c.py`, `app-win1.ps1` and `app-win3.ps1` that use them. The tests of the web app in [../web](../web/readme.md) are separate.

## Core and command line

| File | What it does |
|---|---|
| `run-all.sh` WIN-CLI POSIX-CLI OUTDIR [NAME]... | Every core test, six at a time, about four minutes: `output`, `timing`, `events`, `survey` (the four areas below), `eventsp` (area C with the POSIX program), and the older tests `servicew`, `servicep` (phase 3), `golden` (phase 1), `plan` (`plan-rank`), `tui` (phase 4), `history` (phase 8b), `package` (phase 5), `plat` (phase 2). One line per test; the output is in `OUTDIR/NAME.txt`. |
| `linux-core.sh` [NAME]... | The core tests on real Linux, for the Raspberry Pi: eight groups, about three minutes. After `make -f makefile.linux`. |
| `output.sh` ROOT WIN-CLI POSIX-CLI NEW-DIR | Area A, setting the output: fractions, periods, several plans, check after a write, read-only, the question, output off. Uses `output-tool.c` (the functions by themselves), `output-math.py` (the plans worked out a second time with exact fractions) and `output-pty.py` (the question in a pseudo-terminal). |
| `area-b.sh` WIN-CLI POSIX-CLI DIR [PORT] | Area B, time and state: accuracy, ready, clock, leap second, hidden position, chrony, USB delay. `timing-test.c` (unit tests), then `area-b.py` with its own time servers and a made-up `chronyc`. |
| `area-c.py` CLI DIR [UNIT-EXE] | Area C, alerts, event log, messages, reports. Webhooks go to servers in the script. UNIT-EXE is `events-test.c`, built by `events-test-build.sh`. |
| `area-d.sh` WIN-CLI DIR | Area D, saved antenna tests, sky map, self-test, survey, web page: `area-d-core.c`, `area-d-sky.c` (the GTK app's chart code without a window) and `area-d.py`. |

`golden` only writes the output of the old commands into a folder. `phase1/compare.sh` compares it with the folder of an earlier program.

Example, with the programs that `phase8/build-win.sh` and `phase2/posix-build.sh` have made:

    /c/msys64/usr/bin/bash tests/scripts/choice27/run-all.sh OUT/win/cli.exe OUT/posix/cli-posix.exe /c/t/r27

## Apps

| File | What it does |
|---|---|
| `app-win1.ps1` | Windows app: Alerts, Events and Settings pages, reports, the app beside a service, an unplugged device. `app-win1-lib.ps1` has the helpers. |
| `app-win1-build.sh`, `app-win1-test.h` | Build `gui-test.exe`, the same app with the "Save as" dialogs answered by `GPSDO_TEST_SAVE`. Needed for the parts that save a file. |
| `app-win1-shots.ps1` | Pictures of the pages by theme, size and scale. |
| `app-win2.ps1` | Windows app: Home, Frequency, antenna tests, survey, self-test, hidden position, read-only. |
| `app-win3.ps1` | Windows app after the merge: settings of 1.0.3, commands in the terminal meanwhile, lock wait, output off, names for a screen reader, handles, closing. |
| `app-gtk1.py` GTK-EXE CLI-EXE DIR [GROUP]... | GTK app on Windows: Alerts and Events pages, as owner of the device and beside a service, read-only, hidden position. The group `shots` makes pictures and runs only when it is named. |
| `app-gtk2.ps1` | GTK app on Windows: Home, Frequency, antenna test, survey, self-test, number formats, chrony group. `gtk2-lib.ps1` has the helpers. |

The head of each script has its options.

## Rules

- Start every program with `--sim`, `GPSDO_SIM=1` and a `GPSDO_SIM_CHANNEL` of its own (letters and digits). Two tests with the same channel disturb each other.
- `TMP`, `TEMP` and `GPSDO_DATA_DIR` go to the work folder, and the apps get `--history-dir` there. The Windows app then uses the key `HKCU\Software\lbe-mini-gpsdo-control-test-<channel>`, never the user's.
- No real mouse or keyboard: clicks are messages to the app's own windows. Pictures by PrintWindow, windows on a second screen. Look at every picture.
- Never press Save in a real file dialog; its folder can be the user's. Use `gui-test.exe`.
- Network only on 127.0.0.1, also in the webhook fields.
- Keep the work folder's path short: the path of a Unix socket may have 107 characters. With an OUTDIR of 72 characters `output`, `servicep`, `eventsp` and `tui` fail.
- `/tmp` in Git Bash is the user's temporary folder, in `/c/msys64/usr/bin/bash` it is `C:\msys64\tmp`: give paths that begin with `/c/`.
- Variables exported in Git Bash do not reach `/c/msys64/usr/bin/bash`; set them inside its `-c` text.
- `events` and `eventsp` use the same ports, so they must not run at the same moment.
- Phase 3's service test needs Ctrl+C, which a background job of a shell ignores; `run-all.sh` puts that right for the POSIX program.

## Variables for tests

They do nothing without the simulator, except those marked with a star.

| Variable | Effect |
|---|---|
| `GPSDO_SIM_CHANNEL=NAME` | Own control channel, simulator file and (Windows app) settings key. |
| `GPSDO_DATA_DIR=DIR` | Data folder: `events.csv`, `antenna.csv`, `survey.csv`, `reports`. |
| `GPSDO_SIM_ACQUIRE=SECONDS` | Shorter limit for the first search for signal (180 s without it). |
| `GPSDO_SIM_FAULT=START,LENGTH` | Signal, fix and lock are gone for that time, in seconds. |
| `GPSDO_SIM_RELOCK=SECONDS` | How long the PLL is unlocked after a new plan (about 3 s without it). |
| `GPSDO_SIM_STUCK=FIELD` | A setting that ignores what is written: `gps_hz`, `n31`, `n2_hs`, `n2_ls`, `n1_hs`, `nc1_ls`, `nc2_ls`, `bw`, `output`, `drive`. |
| `GPSDO_SIM_LEAP=SECONDS[,-1]` | A leap second so long after the start; `-1`: one is removed. |
| `GPSDO_SIM_GONE=SECONDS` | The device is unplugged that long after the start. |
| `GPSDO_SIM_UNPLUGGED=FILE` | No device while this file exists. |
| `GPSDO_SIM_MUTE=SECONDS` | All receiver messages are switched off once. |
| `GPSDO_SIM_ORBIT=N` | Satellites move, N times as fast as real ones. |
| `GPSDO_SIM_COMMANDS=FILE` | List of the commands that the device got. |
| `GPSDO_SIM_MINUTE=SECONDS` | Length of a minute for "output off". |
| `GPSDO_SIM_HURRY=N` | The holdover limit and the 30 s wait of the satellite and signal alerts run N times as fast. |
| `GPSDO_SIM_HEARTBEAT=SECONDS` | Time between still-running messages. |
| `GPSDO_SIM_PERIOD=SECONDS` | Length of a "week" and a "month" in reports. |
| `GPSDO_SIM_NOW=UTC` | The time for `report --period`, in seconds since 1970. |
| `GPSDO_SIM_EVENTS_MAX=BYTES` | Size at which `events.csv` becomes `events-1.csv`. |
| `GPSDO_SIM_PROGRESS=SECONDS` | Time between the progress lines of `survey`. |
| `GPSDO_CHRONYC=PROGRAM` * | Another program instead of `chronyc`; shows the chrony group on Windows too. |
| `GPSDO_GTK_LAYOUT=FILE` * | The GTK app writes the list of its controls and their places there. |
| `GPSDO_GTK_HISTORY_DUMP=FILE` * | The GTK app writes its history figures there. |
| `GPSDO_GTK_TEST_HOLD=MS` *, `_TEST_HOUR=SECONDS` *, `_TEST_LOCALE=NAME` * | A command that is slow to end; a shorter hour in the survey; another locale than the user's. |
| `GPSDO_TEST_SAVE=FILE`, `GPSDO_TEST_DPI=N` | `gui-test.exe` only: the answer to every "Save as" dialog; the scale it draws at. |
