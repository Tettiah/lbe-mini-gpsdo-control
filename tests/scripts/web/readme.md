# web: the web app and API of the service

`web-test.py CLI WORKDIR` (Python 3, nothing to install; WORKDIR must be new): password file, logins, lock after wrong passwords, every API call, bad and hostile requests, password change and removal. Simulator only, 127.0.0.1 only, port 18114. `--lan` also tries the names in the address when the network may connect: only inside `no-device.sh`, which has a network of its own. `--keep` leaves the simulated service running for a browser until a file `stop` is in WORKDIR (password: `test-password`).

`web-run-test.py CLI WORKDIR`: commands with their output and files, what is refused, questions before a change, kept profiles, antenna tests, surveys, `measure-delay` with a made-up time server, read-only, position hidden and shown while commands run, limits, damaged files. Ports 18510 to 18514 and UDP 18519, 127.0.0.1 only; about 5 minutes. The POSIX build on Windows needs `XDG_RUNTIME_DIR` as below.

`web-set-test.py CLI WORKDIR`: the settings of the web app and what they change at once, servers and their programs, automatic profiles, test webhook, preferences, wrong input, read-only and hidden position, restarts and damaged files. Ports 18530 to 18537, 127.0.0.1 only; takes about three minutes, of which up to 75 s wait for the time of a daily profile. The POSIX build needs `XDG_RUNTIME_DIR` set to a short private folder.

`tools/web-page.py --check` says whether the page built into the program is `web/app.html`.

On a computer whose service has the real device, put `tests/scripts/phase5/no-device.sh` in front.

`power-test.py CLI WORKDIR`: power loss, a service that was cut off, a low supply voltage and an orderly stop in the event log, with `GPSDO_SIM_BOOT="NAME UPTIME POWER"` and `GPSDO_SIM_SUPPLY_LOW=SECOND` in place of what a Raspberry Pi says. Port 18115; `--keep` as above.

`web-data-test.py CLI WORKDIR [--apps REF]`: statistics, sky map, fixes, exports, clock with a made-up chronyc, diagnostics, clearing, restart, hidden position, read-only, no history, damaged `sky.bin`, a computer with a wrong clock. Ports 18550 to 18552, about 4 minutes. `--apps` compares the figures with the ones of the apps' own chart code; `REF` is built from `web-data-ref.c`, whose head says how. The POSIX build on Windows needs `XDG_RUNTIME_DIR=/tmp/SOMETHING` (a private folder) for all three tests.

`late-answer-test.py CLI WORKDIR`: beside a service, `save`, `output` and `drive` with an answer after 7 and 22 s, and `computer_offset_ms` in `live`. Port 18671 (`WEB_TEST_PORT`), about 2 minutes. `output` and `drive` need a pseudo terminal, so on Windows only the POSIX build with the Python of MSYS2 tests them, with `XDG_RUNTIME_DIR` set.

`device-test.py CLI WORKDIR`: several devices (`GPSDO_SIM_DEVICES=2`): list and choice, what must not cross over from one to the other, history folders, restart, a missing device, automatic profiles, `serial=`, `web_settings=no`. Ports 18540 to 18542, about 2 minutes.

`device-edge-test.py CLI WORKDIR`: the awkward moments with several devices: commands of the web and of the command line during a change, a chosen device that is back but cannot be opened (`GPSDO_SIM_BUSY`), keeping the stand-in, clearing the history while it is off, a history folder that comes later or whose owner is not known, a history from before, reports and CSV log. Ports 18543 to 18545, about 4 minutes.
