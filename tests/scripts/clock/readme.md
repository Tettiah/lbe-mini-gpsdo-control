# clock: the history's dates when the computer's clock is wrong

A Raspberry Pi without a battery starts with an old time. `hist_dated()` in `core/lbe-mini-gpsdo-control-histfile.c` gives the samples of the service and of the Pi app their time. Simulator only.

| File | What it does |
|---|---|
| `clock.sh` CLI WORKDIR | `clock-test.c` (unit tests, and that the rule from before fails them), then `serve --history` with a clock that is slow at the start, slow for good, fast at the start, and right but not called so. Linux, or MSYS2's POSIX shell. |
| `app-clock.sh` [DIR] | The Pi app with a wrong clock on a screen that nobody sees, on Linux. |

`GPSDO_SIM_CLOCK=OFF:SEC` with `--sim`: the clock is OFF seconds off for the first SEC seconds of the run (0 = always). It is used for the history only.

On a computer whose service has the real device, put `tests/scripts/phase5/no-device.sh` in front.

2026-12-25: PASS with MSYS2's POSIX build and on a Pi 5; the rule from before fails 13 of the unit checks. In the real history of the owner's Pi, after two starts with a clock more than two hours slow, nothing was dated wrongly: its history was newer than that clock.
