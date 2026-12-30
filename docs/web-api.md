# Web app and API of the service

The service (`serve`, and the systemd service on the Raspberry Pi) has a web app: a page for any browser, and the API that the page itself uses. It is off until a password is set. This text describes version 1.1.0 with web interface 0.4.0.

It was tested with the simulator on Windows 11 and on a Raspberry Pi 5, and used with one real device on that Raspberry Pi. Several devices were only simulated.

## Set it up (Raspberry Pi)

```
sudo lbe-mini-gpsdo-control-cli web-password --lan
```

It asks for a password twice (8 characters or more) and prints the address, such as `http://192.0.2.10:10114/`. The running service opens it within 5 seconds; no restart. Run it again to change the password: everybody then has to log in again. `sudo lbe-mini-gpsdo-control-cli web-password off` closes the web app. Without `--lan` only the Pi itself can open it, for an SSH tunnel or a proxy.

Settings in `/etc/lbe-mini-gpsdo-control.conf`: `web=` another port or `off`; `web_host=` one more name for the address (below); `readonly=yes` refuses every change of the device but the blinking LED; `hide_position=yes` hides the position. `lan=` does not matter here: it is for the other servers, which have no password.

On Windows the same works without `sudo`: `lbe-mini-gpsdo-control-cli web-password`, then `lbe-mini-gpsdo-control-cli serve`. There is no Windows service; the web app is there while `serve` runs.

## Which way in?

| Where you are | Use | Why |
|---|---|---|
| At home, browser on a PC, tablet or phone | the web app | Nothing to install on the other side. |
| At home, a program or script on Windows or Debian | the API below | The same rights and checks as the page. |
| Away from home | Raspberry Pi Connect, or a VPN such as WireGuard or Tailscale | Encrypted; no port of your router is open. With a VPN the web app is used as at home. |
| An SSH key is there | `ssh -N -L 10114:127.0.0.1:10114 gpsdo`, then `http://127.0.0.1:10114/` | Encrypted; works without `--lan`. |
| Dashboards (Grafana, Home Assistant) | `/status` and `/metrics` on port 10111 | Reading only, no password, no position. |

The web app speaks plain HTTP. In a home network that you trust this is the usual compromise; whoever can listen to that network can read the password. **Never forward port 10114 in the router.** For HTTPS put a proxy on the Pi and set the password without `--lan`. The service must know the name that the browser asks for: `web_host=gpsdo.example.org` in its configuration, then restart it. In Caddy two lines are enough (not tried yet with a real Caddy):

```
gpsdo.example.org
reverse_proxy 127.0.0.1:10114
```

The proxy has to pass `Host` on and set `X-Forwarded-Proto` and `X-Forwarded-For`; Caddy does so by itself. The last two make the login cookie HTTPS-only and keep one visitor's wrong passwords from locking out the others.

## Security in short

- The password is kept as PBKDF2-HMAC-SHA-256 (210000 rounds, random salt) in `/var/lib/lbe-mini-gpsdo-control/web.txt`, readable for the service only.
- After the fifth wrong password from an address it has to wait, longer each time. Forty wrong ones from all addresses together make every new address wait. Logins and changes (not the blinking LED) are in the event log.
- A request that changes something must be JSON and may not come from the page of another site. The name in the address must be one that only your network knows: an IP address, a name without a dot, or one ending in `.local`, `.lan`, `.home`, `.home.arpa`, `.internal`, `.localdomain` or `.fritz.box`; any other goes into `web_host=`. Without `--lan` only `localhost`, `127.0.0.1` and `web_host=` work.
- A change goes through the same commands as in the terminal: limits, read-only mode, read back after the write, event log.

## API

Base address `http://ADDRESS:10114/api/v1/`. Bodies and answers are JSON. Errors: `{"ok":false,"text":"..."}` with 400 (bad value), 401 (log in), 403 (wrong origin), 404, 405, 409 (another device is in use now), 413, 415 (not JSON), 429 (wait). A login lasts until it was not used for a day, the password changes, the service restarts, or 16 newer logins came (the one unused for longest goes): a script should keep its token or log out.

| Call | What it does |
|---|---|
| `POST login` `{"password":"...","token":true}` | With `"token":true` the answer holds a token for the header `Authorization: Bearer TOKEN`. Without it a cookie is set (for browsers). |
| `POST logout` `{}` | Ends this login. |
| `GET live` | Status as in `/status` of port 10111 (`status`), satellite positions (`sky`), position, device, read-only state; `build`, `released` and `platform`: version, release date and processor of the program; `plan`: the frequency plan in the device, `gps_hz`, `n31`, `n2`, `n1`, `vco_hz`, `bwsel`; `acquiring_s`: seconds since the start while there has been no GPS signal yet, for 180 s at most, else null. |
| `GET history?seconds=3600` | Averages for a time range from 60 to 158000000 s: `columns` names the values of each of the `rows`, at the end the signal of each network (`cno_gps` ...). `now` and the times of the rows go by GPS time when the clock of the service's computer is a minute or more off; the same goes for `stability`, `fixes` and `history.csv`. |
| `GET events` | The newest entries of the event log. `kind` is `power` for a power loss or a low supply voltage. |
| `GET presets` | Common frequencies. |
| `POST plan` `{"frequency":"28.8M"}` | Calculates; writes nothing. |
| `POST frequency` `{"frequency":"10M"}` | Writes the best plan and checks it. |
| `POST output` `{"on":true}` | Output on or off. |
| `POST drive` `{"ma":8}` | 8, 16, 24 or 32 mA. |
| `POST blink` `{"on":true}` | Blinks the front LED. |

The answer to `plan` and to every change is HTTP 200 with `{"ok":true,"exit_code":0,"text":"..."}`, the exit code and text of the command line. **Check `ok`:** it is false when the service refused the change (read-only) or it failed.

### Commands and their files

Commands of the command line program run in the service, with its checks, limits and event log. Several can run at once; the output is read in pieces.

| Call | What it does |
|---|---|
| `POST run` `{"command":"status -t 10"}` | Starts a command and gives its number: `job`. The program's name in front is optional. At most 500 characters; `"..."` keeps a text with spaces together. |
| `GET job?id=7&from=0` | `id`, `command`, `running`, `exit_code` (null while it runs), `started_utc`, `file` (`name`, `bytes`, or null), and the output from byte `from` on: `from`, `next`, `lost`, `text`. Ask again with `from` = `next` until `running` is false and `text` is empty. |
| `GET jobs` | `jobs`: those that run and the last 12 that have ended, the newest first, without their output. |
| `POST stop` `{"job":7}` | Ends a command as Ctrl+C does. |
| `GET jobfile?id=7` | The file that `log`, `save` or `selftest -o` has written, as a download. For `log` also while it runs. |

- `run` answers HTTP 400 with `ok` false and a `text` when a command cannot run here. With HTTP 200 and `ok` false look for `confirm`: a question such as *Write 28.8 MHz to the device?*. Nothing has run then. Send the same request again with `"yes":true` after a yes. `-y` in the command is a yes as well. Without `confirm` the `text` says why it did not start: read-only, or four commands run already.
- `load` takes the text of a profile in `file`, the name of a kept one in `profile`, or the name of a kept one in the command: `load bench`.
- Commands: `help`, `--version`, `list`, `info`, `status`, `log`, `watch`, `antenna`, `survey`, `sky`, `selftest`, `diag`, `ready`, `clock`, `presets`, `plan`, `plans`, `set`, `save`, `load`, `output`, `drive`, `blink`, `reg`, `events`, `report --period`, `chrony-status`, `measure-delay`.
- Not from the web: the servers and `serve`, `tui`, `web-password`; `--run`, `--webhook`, `--event-log`, `--syslog` (they would run a program or send data for whoever has the password); `--direct`, `--sim`, `-s`; `--config`, `--system`, `--history`; `events -o` and `report FILE`.
- No command reads or writes a file that the user names. What `log`, `save` and `selftest -o` write is kept in memory for the download, up to 16 MB (then the command is stopped and says so) and 64 MB for all ended commands together, beyond which the oldest files go. Of the output the last 256 KB are kept; `lost` is true when something before `text` is gone. A restart of the service clears all of it.
- When the position is hidden, one sentence takes the place of output from before (`lost` is true), and a file with positions cannot be had until it is shown again.
- Without a password (`web-password off`) the web app closes and its commands are ended after 10 s.

### Profiles, antenna tests and surveys

| Call | What it does |
|---|---|
| `GET profiles` | The profiles kept by the service: `name`, `saved_utc`, `frequency_hz`, `output`, `drive_ma`, and `text` in words. In a damaged file the values are null and `text` says what is wrong. |
| `GET profile?name=bench` | One as a file. |
| `POST profile` `{"name":"bench","text":"..."}` | Keeps one after checking it. If there is one with this name: `ok` false and `exists` true; with `"replace":true` it is replaced. |
| `POST profile-save` `{"name":"bench"}` | Keeps the device's settings; `replace` as above. |
| `POST profile-delete` `{"name":"bench"}` | Deletes one. |
| `GET antenna` | `tests`: the saved antenna tests, best first: `number`, `utc`, `name`, `seconds`, `four` (strongest four, dBHz), `used`, `received`. |
| `POST antenna-delete` `{"number":3,"utc":"..."}` | Deletes one. Both values from the list: a list that has changed meanwhile is noticed. |
| `GET surveys` | `surveys`, the newest first: `utc`, `seconds`, `fixes`, `latitude`, `longitude`, `altitude_m`, `spread_horizontal_m`, `spread_vertical_m`. Empty while the position is hidden. |

- A profile's name has 1 to 40 letters, digits, spaces or `- _ .`, does not begin with a dot and is kept in lower case. The files are `profiles/NAME.ini` in the data folder of the service, 50 at most.
- `antenna --name "Roof east"` and `survey` from the web are saved in `antenna.csv` and `survey.csv` of the service. A command line program beside the service goes on saving its own.
- `readonly=yes` protects the device's settings. Profiles and saved tests can still be kept and deleted. The event log has kept and deleted profiles, and tests deleted with `antenna-delete`.

### Statistics, sky, fixes and exports

The figures are the ones of the Windows and Linux apps, by the same rules. `seconds` is 60 to 158000000; without it, 3600. `null` is a value that is not known.

| Call | Answer |
|---|---|
| `GET stability?seconds=N` | `periods`: 24 hours, 7 days, 30 days, 1 year, 5 years, each with `name`, `seconds`, `rows` (0 = no history), `recorded_s`, `gps_pct`, `pll_pct` (share of the recorded time), `losses`, `unlocks`, `longest_loss_s`, `holdover_s`, `largest_drift_ns_s`. For the last N seconds: `allan` with `tau0_s` and `points` of [tau in s, Allan deviation, differences used], and `histogram` of the receiver's clock drift in ns/s: `from`, `step`, `counts` (seconds in each band), `mean`, `deviation`, `lowest`, `highest`, `n` (seconds in all). |
| `GET skymap` | `trails` of the last 3 hours: `system`, `id`, `points` of [azimuth, elevation, dBHz, 1 = not joined to the point before]. `cells`: `mean[a][e]` is the average signal from azimuth `a * az_step` and elevation `e * el_step` on. `skyline`: the estimated elevation for each 10 degrees of azimuth, -1 = too little seen; `directions`: how many are known; `open_pct`: open sky, null below 18 directions. |
| `POST skymap-clear` `{}` | Clears the trails and the map, also the saved ones. |
| `GET fixes` | `fixes`: the 3D fixes since the start or the last clearing, 3600 at most, as [UTC, latitude, longitude, altitude in m]. Empty while the position is hidden. |
| `POST fixes-clear` `{}` | Clears them. |
| `GET history.csv?seconds=N&position=1` | The history as a CSV file, the finest averages that cover the time. The position only with `position=1`, and never while it is hidden. |
| `POST history-clear` `{"sure":true}` | Deletes the saved history and clears the graphs. When another program writes the folder, or no history is saved at the moment, only the graphs are cleared; `text` says so. This cannot be undone. |
| `GET events.csv` | The whole event log as a CSV file. |
| `GET eventlist?n=500` | As `events`, with 1 to 500 entries. |
| `GET clock` | This computer's clock minus GPS time: `offset_ms`, `spread_ms`; `correction_ms` is `delay=` of the configuration. 0 means that the delay over USB is still in the offset. `leap`: a sentence when a leap second is announced, else empty. |
| `GET clock?chrony=1` | The same, and `chrony`: what `chrony-status` knows, with `text` in words and `age_s`. chronyc is asked in the background when the answer is older than 5 s: the first call gives null; ask again after a second or two. |
| `GET diagnostics` | `text`: what *Copy diagnostics* of the apps gives. It contains the serial number, not the position. |

The service gathers the sky all the time while it runs, also when nobody is logged in. With a history it saves the map beside it as `sky.bin`, every 5 minutes and at the end, in the format of the apps. The fixes are kept in memory only. `readonly=yes` protects the device's settings; as in the apps the graphs and the saved history can be cleared all the same. Clearing the history or the sky is an entry in the event log.

### Settings, servers and automatic profiles

| Call | What it does |
|---|---|
| `GET settings` | `settings`: every setting that the web app knows, with the value in force, as text. `changed`: the ones that it has changed. `locked`: `readonly` or `hide_position` when the configuration says yes. `editable`, and `why` not. `run`: the alert command of the configuration, only to be shown. |
| `POST settings` `{"nmea":"on","nmea_lan":"yes"}` | Changes settings, at once. |
| `GET servers` | `addresses` of this computer; for `nmea`, `http`, `ubx`, `ntp`: `on`, `port`, `lan`, `state` in words, `error`, and `clients` (`id`, `address`, `since_utc`) or `requests`; for `ntp` also `delay_ms`; `auto.state`, the last automatic profile; `alerts.state` with the last webhook; `reports.last`, the last report. |
| `POST kick` `{"id":3}` | Disconnects a program from the NMEA or UBX server. It may connect again. |
| `POST webhook-test` `{}` | Sends a test message to the webhook. How it went is in `alerts.state` of `servers` a moment later. |
| `GET prefs` | What all browsers show alike: `favourites` (`name\|frequency;...`), `mask` (the horizon, `10, 90-180:35`), `reference` (`51.4, -0.1`; null while the position is hidden). |
| `POST prefs` `{"mask":"10"}` | Changes those that are given, 1000 bytes each at most; null or an empty text removes one. |

The keys and values of `settings` are those of the configuration file: `nmea` `http` `ubx` `ntp` `nmea_lan` `http_lan` `ubx_lan` `ntp_lan` `sentences` `talker` `position` `delay` `readonly` `hide_position` `history` (`on` or `off`) `ready_after` `output_off_after` `alerts` `hold` `min_sats` `min_signal` `max_holdover` `syslog` `webhook` `webhook_format` `heartbeat` `report` `report_send` `auto_connect` `auto_connect_serial` `auto_time` `auto_time_profile`.

- A change is all or nothing: with one wrong value the answer is HTTP 400, `ok` false, and `text` says what is wrong. 403 means that nothing can be changed here, 500 that it could not be saved. Texts, numbers, true and false are taken. `null` or an empty text goes back to the value of the configuration.
- Changes are kept in `web-settings.conf` in the data folder of the service (`/var/lib/lbe-mini-gpsdo-control`) and win over the configuration file and the command line. Delete the file and restart the service to go back. If one of them no longer fits the configuration, it is left out with a line in the journal; it never keeps the service from starting.
- The service goes on: only the servers that a change concerns are closed and opened again. If one cannot start, for example because its port is taken, `error` says so and it is tried again every 10 seconds. A server that only the configuration file names ends the service then, as before.
- Not from the web: the alert command (`run`, it would be a shell for whoever has the password), `web`, `web_host`, `web_settings`, `lan`, `system`, `serial`, `log`, `interval`, `chrony` and the folder of the history.
- `readonly=yes` in the configuration file refuses every change here too. Switched on in the web app, it can be switched off there. `web_settings=no` in the configuration file keeps the settings and preferences as they are.
- The UBX data contains the position, so `ubx` and `hide_position` cannot both be on.
- `nmea_lan`, `http_lan`, `ubx_lan`, `ntp_lan`: other computers may connect to this server. It has no password.
- Every change is in the event log, without the webhook address and the serial number.

Automatic profiles are profiles kept by the service. `auto_connect` is applied when the service has opened the device, so also at each start of the service, and once when it is switched on; with `auto_connect_serial` only to that device. `auto_time_profile` is applied once a day at `auto_time`, local time of the computer, if the service runs then. Nothing is written if the device has the same settings; read-only wins.

### Several devices

| Request | What it does |
|---|---|
| `GET devices` | The devices connected to this computer: `devices` with `serial`, `product`, `firmware` and `current` (the one in use). `changeable`, and in `why` the reason if it is not. `missing`: the serial number of the chosen device while another one stands in for it. `several`: more than one device is known, so automatic profiles need a serial number. `kept`: false if the choice could not be saved and ends with the service. `error`: why the last change did not work. |
| `POST device` `{"serial":"..."}` | Changes over to another connected device: 200 at once, then the service lets go of the one and opens the other. That takes a few seconds, in which it does not answer; running commands, antenna tests and recordings end, and other changes are refused with 409. With the serial number of a device that stands in for a missing one, that one becomes the chosen one. The login stays. 400 for a device that is not connected, 403 with `serial=` or `web_settings=no` in the configuration and when the service was started read-only. |

One device is in use at a time; `live`, the servers, the alerts and the history are about that one, and the others are not watched. Nothing is written to a device by the change. The choice is kept in `web-device.conf` in the data folder; `serial=` in the configuration wins. Each device has its own history: the first one of a folder keeps it (`history-device.txt` names it), others have a folder `device-SERIAL` in it. A history from before there was that file is given to nobody while several devices are known and none is named by `serial=`: `history-device.txt` then holds a `?`, and each device records into its own folder. Write the serial number in place of the `?` to go on with the old history. Reports and the CSV log of every device but the first have the serial number in their names (`report-2026-w52-SERIAL.txt`, `gpsdo-SERIAL.csv`). If the chosen device is back but cannot be opened, the service stays with the other one and looks again.

Send `X-LBE-Device: SERIAL` with a `POST` to be sure which device it reaches: with another one in use the answer is 409, and nothing is changed.

### Examples

Windows (PowerShell):

```
$pi = 'http://192.0.2.10:10114/api/v1'
$pw = Read-Host 'Password'
$token = (Invoke-RestMethod "$pi/login" -Method Post -ContentType application/json -Body (@{password=$pw; token=$true} | ConvertTo-Json)).token
$head = @{Authorization = "Bearer $token"}
(Invoke-RestMethod "$pi/live" -Headers $head).status
Invoke-RestMethod "$pi/drive" -Method Post -Headers $head -ContentType application/json -Body '{"ma":8}'
Invoke-RestMethod "$pi/logout" -Method Post -Headers $head -ContentType application/json -Body '{}'
```

Debian (Python, nothing to install):

```
import getpass, json, urllib.request
base = 'http://192.0.2.10:10114/api/v1/'
def call(what, body=None, token=None):
    head = {'Content-Type': 'application/json'} | ({'Authorization': 'Bearer ' + token} if token else {})
    return json.load(urllib.request.urlopen(urllib.request.Request(base + what, None if body is None else json.dumps(body).encode(), head)))
token = call('login', {'password': getpass.getpass(), 'token': True})['token']
print(call('live', token=token)['status']['pll'])
call('logout', {}, token)
```
