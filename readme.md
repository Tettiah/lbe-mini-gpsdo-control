# LBE-Mini GPSDO Control

Control and monitoring software for the **Leo Bodnar Mini Precision GPS Reference Clock** (LBE-Mini, USB 1DD2:2211), a GPS-disciplined frequency reference.

![Dashboard of the web app](docs/brochure/img/web-dashboard.png)

*Picture: web app with the built-in simulator.*

| Program | System | Purpose |
|---|---|---|
| `lbe-mini-gpsdo-control` | Windows 11, 64-bit | Desktop app |
| `lbe-mini-gpsdo-control-cli` | Windows, Raspberry Pi OS | Command line, text dashboard, background service |
| Web app of the service | any browser in the local network | All pages of the Windows app, port 10114, password protected |
| `lbe-mini-gpsdo-control-gtk` | Raspberry Pi OS with desktop | Desktop app (GTK 4) |

## Functions

- Frequency plans from 365 Hz to 812.5 MHz, shown before they are written and compared afterwards; output on/off and drive strength
- GPS signal, fix and PLL lock with the start of the present lock, holdover and loss count
- Sky plot, C/N0 per satellite, antenna test, position scatter
- Up to five years of history, Allan deviation of the receiver clock, CSV and PDF export
- Event log, alerts (system log, command, webhook) and weekly or monthly reports
- Several devices: one in use at a time, each with a history of its own
- NMEA 0183 server, JSON and Prometheus status, read-only UBX bridge, JSON API
- Time samples for chrony on Linux

## State

**Version 1.1.0, released 2026-12-30**, for Windows 11 (64-bit) and Raspberry Pi OS (64-bit). The web interface has a number of its own, 0.4.0. All changes are in [changelog.md](changelog.md).

The service and the web app run on a Raspberry Pi 5 with a real device. The Windows programs were tried on Windows 11 with the same device. Not tried with a real device: the change between several devices, and the desktop app on a screen of the Raspberry Pi. The web app was tried in Chrome and Edge.

## Install

Finished programs for Windows and packages for Raspberry Pi OS: [download page](https://stratuo.com/docs/software/apps/lbe-mini-gpsdo-control/index.html).

- [Windows](docs/guides/install-windows.pdf)
- [Raspberry Pi](docs/guides/install-raspberry-pi.pdf), with preparation of the card and wiring

## Build

**Windows** (MSYS2, MINGW64 shell): see [cli/readme.md](cli/readme.md) and [gui/readme.md](gui/readme.md).

**Raspberry Pi OS / Debian 13:**

```
sudo apt install build-essential debhelper pkgconf libhidapi-dev libcurl4-openssl-dev libgtk-4-dev
make -f makefile.linux deb RELEASE=1
```

The packages are written to `build/deb`. `NO_GTK=1` leaves the desktop app out.

**Without a device:** every program has a simulator, option `--sim`.

## Documentation

- Brochures: [Windows](docs/brochure/lbe-mini-gpsdo-control-brochure-windows.pdf), [Raspberry Pi](docs/brochure/lbe-mini-gpsdo-control-brochure-raspberry-pi.pdf)
- Manuals: [Windows](docs/manual/lbe-mini-gpsdo-control-manual-windows-1.1.0.pdf), [Raspberry Pi](docs/manual/lbe-mini-gpsdo-control-manual-raspberry-pi-1.1.0.pdf)
- [Help guide](docs/lbe-mini-gpsdo-control-help.pdf)
- [Web API](docs/web-api.md)
- [Tests of the web app](tests/scripts/web/readme.md)

Some comments, test scripts and changelog entries name files that are not in this repository: working documents, older test folders (`tests/scripts/phase1` to `phase4`, `phase6` to `phase8b`, `nopi`, `plan-rank`) and the copies kept of each version. The programs and packages build without them.

## Safety

- The web app and the status server use HTTP without encryption. Use them in your own network only and do not forward their ports.
- Outputs of `info`, `list` and `status` contain the serial number or the position of the device. Remove them before you post a report.

## Licence

BSD 3-Clause, see [license.txt](license.txt). Copyright (c) 2026 Martin Niec, Stratuo.

This project is not made or endorsed by Leo Bodnar Electronics. Product names belong to their owners. No software of the manufacturer is included.
