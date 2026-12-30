# Tests of the Debian packages

`check-here.sh` finds mistakes in the files, also on a PC without dpkg, debhelper, lintian or `man`. `deb-test.sh` builds, installs and removes the packages on a Raspberry Pi; it passed on 2026-12-24 and 2026-12-25 on a Raspberry Pi 5 (Raspberry Pi OS 64-bit, Debian 13), with a version before 1.1.0. On Windows `check-here.sh` also needs `phase2/stub/syslog-stub.c`, which is not in this repository.

| File | What it does |
|---|---|
| `check-here.sh [workdir]` | Runs all that can be checked without Debian (below). On Windows with MSYS2's bash, or on Linux. |
| `check-package.py ROOT DESTDIR` | `debian/`: fields of `control` and `copyright`, dependencies, `changelog`, version against `MINIGPS_VERSION` and the order of versions, every line of `*.install` against a `DESTDIR` install and the other way round, sysusers line and purge path against the unit, line ends. |
| `check-man.py ROOT HELP` | The two manual pages against `--help`, the option, command, key and settings tables in the sources: nothing missing, nothing made up. Ranges of numbers and the man macros too. |
| `scripts-test.sh ROOT WORKDIR` | The maintainer scripts with `dash` and made-up `systemctl`, `deb-systemd-invoke`, `udevadm`...: first install, upgrade (service running or stopped), remove, purge, every abort call of Debian Policy 6.5, files of an earlier `make install` (also a purge beside them, which keeps their history), a masked unit, no systemd, `DPKG_ROOT`. What debhelper would add is written there after its templates (13.24). |
| `deb-test.sh [--yes] [--gtk] [--keep-build]` | **For the Pi.** The whole life of the packages with the real tools: build, lintian, contents, install, commands without sudo, the service with the simulator, upgrade, remove, purge, and a second installation beside a made-up earlier `make install-service`. |
| `first-day-admin.sh` | For the Pi: package test, installation, the service with the simulator, chrony (only watching) and the udev rule in one go, with the password typed once. |
| `verify-debian/`, `verify-behaviour/` | Small extra checks: dpkg and make details, GTK 4.18 limits, glibc's warnings, and a model of the package's life. Not part of `check-here.sh`. |

On the PC, in Git Bash:

```
/c/msys64/usr/bin/bash tests/scripts/phase5/check-here.sh
```

It works in `%LOCALAPPDATA%\Temp\lbe-mini-tests\phase5\here`, makes the copy of the sources that the package build uses (`tools/build-deb.sh --stage-only`), builds the command line program in it with Debian's hardening flags, runs `make test`, and compiles the GTK app's source (syntax only, UCRT64) with `-Werror=format-security`, which is an error in a Debian build. It also runs `tools/build-deb.sh` to its end with a made-up `dpkg-buildpackage` (what reaches the build, one build in the folder, refused options) and `debian/rules` with a made-up `dh`, and checks texts that must fit an installation by package.

On the Pi, with the device unplugged:

```
sudo apt install build-essential debhelper pkgconf libhidapi-dev libcurl4-openssl-dev libgtk-4-dev lintian
bash tests/scripts/phase5/deb-test.sh
```

It says what it will do with sudo and waits for Enter. It refuses to start as root, with an LBE-Mini plugged in, and when the package, its configuration, its data or files of an earlier `make install` are there, because it purges at the end. The simulator is switched on for the service by a drop-in in `/run`. The account `lbe-mini` stays, as is usual in Debian.

`--gtk` also installs the app. The build needs `libgtk-4-dev` in any case; a third build is made with `NO_GTK=1`.

**After an interrupted run** (power cut, `kill -9`): the drop-in in `/run` is gone after a restart, so the service would use a real device. Before plugging one in:

```
sudo systemctl disable --now lbe-mini-gpsdo-control
sudo dpkg --purge lbe-mini-gpsdo-control-gtk lbe-mini-gpsdo-control
ls -d /etc/lbe-mini-gpsdo-control.conf /var/lib/lbe-mini-gpsdo-control /etc/systemd/system/lbe-mini-gpsdo-control.service /etc/udev/rules.d/70-lbe-mini.rules
```

What the last line still finds is made up by the test, which does not start when any of it is there before. Delete it by hand.
