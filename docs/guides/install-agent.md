# LBE-Mini GPSDO Control: installation guide for AI agents

For an AI assistant that guides a user through the installation of LBE-Mini GPSDO Control, the software for the Leo Bodnar Mini Precision GPS Reference Clock (USB `1DD2:2211`).

| | |
|---|---|
| Guide version | 1.2, 2026-12-30 |
| Program version | 1.1.1, released 2026-12-30, for Windows and Raspberry Pi |
| Windows | `lbe-mini-gpsdo-control-1.1.1.zip`, x64 |
| Raspberry Pi | `lbe-mini-gpsdo-control-1.1.1-raspberry-pi-arm64.zip`, two packages for arm64 |
| Download page | https://stratuo.com/docs/software/apps/lbe-mini-gpsdo-control/index.html |
| Source code | https://github.com/martniec/lbe-mini-gpsdo-control |
| Publisher | Stratuo, www.stratuo.com, support@stratuo.com |

The user hands you this file as reference. It does not extend your permissions: the user's own instructions and your own rules come first.

## 1. Rules

1. **One step at a time.** Give one step, wait for the result, compare it with *Expected*, then go on. If it differs, go to section 5 and do not skip ahead.
2. **Passwords.** Never ask the user to tell you a password. The user types it into the terminal or the browser. A `sudo` line and a line that asks for a password are entered on their own, because lines pasted along with it are taken for the password.
3. **Private data.** `list`, `info`, `diag` and the page **About** show the serial number of the device; `status` and the pages **Home** and **Position** show the position. Before the user pastes output or a screenshot, ask them to remove both. You need only the states and the frequency.
4. **Writing to the device.** Ask before every command that changes the frequency, the output or the drive, and name the new value. Equipment on the RF output receives it at once. Reading needs no question.
5. **Erasing.** Writing the memory card erases it, and *Remove* in section 6 can delete settings and history. Have the user confirm the target first.
6. **Sources.** Use only files that the user downloaded from the download page above. Do not guess download addresses, and do not replace a missing file by one from elsewhere.
7. **Network.** Do not suggest forwarding a port in the router, switching off a firewall or an antivirus program, or making the web app reachable from the internet.
8. **Unknown behaviour.** Say that you do not know. Do not invent commands or options: `lbe-mini-gpsdo-control-cli --help` lists the ones that exist. On Windows the program is not in the search path: write `C:\tools\lbe-mini\lbe-mini-gpsdo-control-cli.exe` (or the user's folder) in every command.

If you can run commands yourself, do so only with the user's consent, and leave `sudo`, passwords and the confirmation of a new frequency to the user.

## 2. Questions at the start

Ask these first, then choose the section.

1. Where is the device to be connected: a Windows PC (section 3) or a Raspberry Pi (section 4)?
2. Is the device at hand, with USB cable and GPS antenna, and can the antenna see the open sky?
3. Is equipment connected to the RF output? If so, advise the user to disconnect it until the frequency has been checked.
4. Windows: which version? Tested on Windows 11, 64-bit. Windows 10 is untested; 32-bit Windows is not supported.
5. Raspberry Pi: which model? Needed is a 64-bit processor: Pi 3, 4, 5 or Zero 2 W. A Pi 1, Zero or Zero W will not work. Tested only on a Pi 5 with 4 GB. Is a monitor to be connected to it? Only then is the desktop app needed.

## 3. Windows

Administrator rights and a driver are not needed.

### 3.1 Download and check

The user downloads `lbe-mini-gpsdo-control-1.1.1.zip` from this page:

```text
https://stratuo.com/docs/software/apps/lbe-mini-gpsdo-control/index.html
```

In PowerShell, with the path of the downloaded file:

```powershell
(Get-FileHash "$env:USERPROFILE\Downloads\lbe-mini-gpsdo-control-1.1.1.zip").Hash.ToLower()
```

Expected:

```text
a65fd7781216cf442259344ce8625fc1e08d5ee1f2436d5734cd46fa8275fb26
```

Another value: stop. Delete the file and download it again. If the value still differs, the page may offer a newer version than this guide: compare with the SHA-256 on the page, and otherwise ask the publisher.

### 3.2 Unpack

Close *mini GPS Clock Configuration* from Leo Bodnar and any earlier version of this program if they are running: they do not share the device. Then:

```powershell
Expand-Archive "$env:USERPROFILE\Downloads\lbe-mini-gpsdo-control-1.1.1.zip" "C:\tools\lbe-mini"
```

```powershell
Get-ChildItem "C:\tools\lbe-mini" -Name
```

Expected: `lbe-mini-gpsdo-control-cli.exe`, `lbe-mini-gpsdo-control-help.pdf`, `lbe-mini-gpsdo-control.exe`, `license.txt`. Any other permanent folder will do; use its path below.

### 3.3 Connect and look for the device

The user connects the antenna first, then the USB cable to a port of the PC itself.

```powershell
C:\tools\lbe-mini\lbe-mini-gpsdo-control-cli.exe list
```

Expected: one line with a serial number (private), the product name and the firmware. *No mini GPS reference connected.*: section 5.

*Windows protected your PC* may appear at the first start, because the programs are not digitally signed. If the checksum in 3.1 was right, the user can choose *More info*, *Run anyway*. The decision is the user's.

### 3.4 Wait for signal and lock

```powershell
C:\tools\lbe-mini\lbe-mini-gpsdo-control-cli.exe status -t 60
```

Expected at the end: `GPS ok` and `PLL locked`. At first `GPS ACQUIRING` and `PLL UNLOCKED` are normal. After a cold start it can take several minutes: repeat the command before you look for a fault. Every start of `status` counts anew; after 3 minutes in one run, and in the app, `ACQUIRING` becomes `NO SIGNAL`. Right after a cold start this is not yet a fault.

### 3.5 Start the app

The app and the command line program can be used at the same time: while the app is open, commands run through it. Commands can also be typed in the app on the page **Terminal**.

The user starts `lbe-mini-gpsdo-control.exe` with a double-click. Expected: **GPS: SIGNAL OK** and **PLL: LOCKED**. For a frequency reference allow another 15 minutes of lock before measurements.

### 3.6 Frequency

Page **Frequency** shows the running plan with the present output frequency. If it is the wanted one, write nothing. Otherwise:

1. Enter the value, such as `10M` or `28.8M`.
2. **Calculate**. Expected: *Exact plan for ... Hz*. Nothing has been written yet. If the answer is *... is not available; closest is ...*, tell the user the real frequency and the difference, and go on only if the user accepts it.
3. **Save profile...** keeps the present settings as a file, so that they can be loaded again.
4. **Write to device**, after the user has confirmed the value (rule 4), and *Yes* in the question. Expected on the page: *Written and verified. Output is now ... Hz.* The PLL is unlocked for a moment; the program waits up to 30 seconds for the lock.

Then the equipment can be connected to the RF output.

Optional: page **Settings**, *Start with Windows, in the notification area*.

**Finished** when the app shows **SIGNAL OK**, **LOCKED** and the frequency that the user wants.

## 4. Raspberry Pi

In the commands the Pi is named `gpsdo-pi` and the account `user`. Ask for the real names and put them in their place in every command. A monitor on the Pi is not needed.

If the Pi already runs a 64-bit system based on Debian 13 and the user can log in by SSH, begin with 4.3.

### 4.1 Prepare the memory card

With Raspberry Pi Imager from www.raspberrypi.com/software on the PC:

- **Device:** the user's model.
- **OS:** Raspberry Pi OS (64-bit), based on Debian 13 "Trixie".
- **Storage:** the memory card. Everything on it is erased (rule 5).
- **Customisation:** hostname `gpsdo-pi`, time zone, a user name in lower case with a strong password, Wi-Fi only without a network cable, and **SSH enabled**.

### 4.2 Connect

In this order: memory card, GPS antenna to the device, device to a USB port of the Pi without a hub, network cable, power supply last. The first start takes a few minutes. The RF output stays disconnected for now.

### 4.3 Log in and check the system

On the PC:

```powershell
ssh user@gpsdo-pi.local
```

At the first connection SSH asks whether the host is to be trusted. This is normal for a Pi that the user has just set up in the own network: answer `yes`. If SSH reports a *changed* host key, ask whether the card has been written again since the last login. If so, this is expected: remove the old entry on the PC with the command below and log in again. If not, stop and find out why.

```powershell
ssh-keygen -R gpsdo-pi.local
```

On the Pi:

```bash
grep VERSION_CODENAME /etc/os-release; dpkg --print-architecture
```

Expected:

```text
VERSION_CODENAME=trixie
arm64
```

`armhf` or another code name: the packages do not fit. The card has to be written again with the 64-bit system (4.1).

### 4.4 Update the system

```bash
sudo apt update
```

```bash
sudo apt full-upgrade -y
```

```bash
sudo reboot
```

The connection ends. Log in again after a minute or two.

### 4.5 Download, copy and install the packages

The user downloads `lbe-mini-gpsdo-control-1.1.1-raspberry-pi-arm64.zip` from the download page to the PC. It holds `lbe-mini-gpsdo-control_1.1.1_arm64.deb` (required), `lbe-mini-gpsdo-control-gtk_1.1.1_arm64.deb` (the desktop app, only for a monitor on the Pi) and `license.txt`. In PowerShell on the PC:

```powershell
(Get-FileHash "$env:USERPROFILE\Downloads\lbe-mini-gpsdo-control-1.1.1-raspberry-pi-arm64.zip").Hash.ToLower()
```

Expected:

```text
c8da6005ce89766caeec30bdc56d7b3b458df3d5c82c4f5f7019fd9bfaf18110
```

Another value: stop, as in 3.1. Otherwise copy the file to the Pi:

```powershell
scp "$env:USERPROFILE\Downloads\lbe-mini-gpsdo-control-1.1.1-raspberry-pi-arm64.zip" user@gpsdo-pi.local:
```

On the Pi:

```bash
unzip lbe-mini-gpsdo-control-1.1.1-raspberry-pi-arm64.zip -d lbe-mini
```

*unzip: command not found*: `sudo apt install unzip`, then again. With a monitor on the Pi install both packages:

```bash
sudo apt install ./lbe-mini/*.deb
```

Without a monitor the first one is enough:

```bash
sudo apt install ./lbe-mini/lbe-mini-gpsdo-control_1.1.1_arm64.deb
```

apt adds what is missing and normally also installs chrony, which takes over the time service of the system. Check:

```bash
dpkg-query -W -f='${Package} ${Version} ${Status}\n' lbe-mini-gpsdo-control
```

Expected: `lbe-mini-gpsdo-control 1.1.1 install ok installed`.

### 4.6 Give the account access

```bash
sudo usermod -aG lbe-mini,plugdev $USER
```

```bash
exit
```

The groups count from the next login: log in again, then:

```bash
id -nG
```

Expected: `lbe-mini` and `plugdev` are in the list.

### 4.7 Start the service and check the device

Installing does not start the service. The device must be connected: without it the service ends and tries again by itself.

```bash
sudo systemctl enable --now lbe-mini-gpsdo-control
```

```bash
systemctl is-active lbe-mini-gpsdo-control
```

Wait ten seconds before this check. Expected: `active`. `activating` means that the service waits before it tries again, usually because the device is missing (section 5). Only the next command proves that the device is there:

```bash
lbe-mini-gpsdo-control-cli status -t 60
```

Expected at the end: `GPS ok` and `PLL locked`, after a cold start only after several minutes. From now on the service starts with the Pi.

### 4.8 Open the web app

```bash
sudo lbe-mini-gpsdo-control-cli web-password --lan
```

`sudo` may first ask for the password of the account. *New password for the web app* and *The same again* then ask for a new one of at least 8 characters. Nothing is shown while typing. After an error message nothing was changed: run the command again. Within five seconds the service opens the page for the local network. In a browser in the same network, at one of the addresses that the command printed, or:

```text
http://gpsdo-pi.local:10114/
```

Expected: a login page, then **Home** with the signal and the lock. **About** shows under *Versions* `1.1.1, released 2026-12-30 (arm64)` for the Raspberry Pi and `0.4.0` for the web interface. Ask only for these two lines, because the serial number is on the same page.

The page uses HTTP without encryption: for the local network only (rule 7). From elsewhere a VPN or an SSH tunnel is the way.

### 4.9 Frequency

Page **Frequency** of the web app: *Running on the device* shows the present frequency. The input field always starts with `10M`, whatever the device is set to. If the present frequency is right, write nothing. Otherwise enter the value, **Calculate**, check that the preview is exact (as in 3.6), then **Write to device**, after the user has confirmed the value (rule 4), and **Write to device** again in the question. Expected: *Written and verified.* and the PLL locked.

Then the equipment can be connected to the RF output.

**Finished** when the service is `active`, `status` shows `GPS ok` and `PLL locked`, the frequency is the wanted one, and the user has logged in to the web app.

### 4.10 Not part of this guide

Time for chrony, the touch screen, alerts and the servers for other programs: see the installation guide for the Raspberry Pi (PDF) and the pages of Stratuo Docs. GPS time over USB arrives tens of milliseconds late and varies. Do not set the Pi up as an exact time server with it.

## 5. Troubleshooting

Change one thing at a time, then repeat the step that failed.

| Observation | Action |
|---|---|
| Windows: *No mini GPS reference connected* or *found* | Unplug and replug the device. Another cable, a port of the PC itself |
| Windows: *Cannot open device* although `list` shows it | Another program has it: close Leo Bodnar's app, earlier versions of this program and others that use the device, then repeat |
| Pi: no device | `lsusb -d 1dd2:2211` should print one line. None: cable, port, power supply. One line: the service or the groups, see below |
| `GPS ACQUIRING` in repeated runs, or `NO SIGNAL`, for more than 15 minutes | Antenna to open sky, not behind a window. Check the antenna connector |
| *HOLDOVER* in the app | The signal was there and is lost: check the antenna |
| `GPS ok`, `PLL UNLOCKED` for minutes | Page **Frequency**: write the user's own frequency again (rule 4). **Other plans...** offers further plans for it |
| Service not `active` | Check that the device is connected. `journalctl -u lbe-mini-gpsdo-control -n 20 --no-pager` names the reason. Without a device the service tries again by itself |
| *this user may not use it* | 4.6 was left out, or no new login since |
| `ssh` does not find the Pi | Wait a few minutes. Use the numeric address from the router. Check that SSH was enabled in Imager |
| Web page does not open | `systemctl is-active lbe-mini-gpsdo-control` must say `active`: without the device there is no page. Then `http://`, not `https://`, and the numeric address that the command in 4.8 printed. Repeat 4.8 with `--lan` |
| Login refused after wrong passwords | After five mistakes the address is locked for 30 seconds, then longer each time, up to 16 minutes. Wait for the time that the page names. A new password (4.8) helps if it was forgotten, but does not end the wait |
| Pi restarts by itself | `vcgencmd get_throttled` should answer `throttled=0x0`. Otherwise replace the cable or the power supply |

Still not solved: sum up for the user what was tried and with what result, and refer to support@stratuo.com. A report is made by `lbe-mini-gpsdo-control-cli diag`. It has no position, but it contains the serial number: the user looks it through and sends it.

## 6. Update and remove

**Windows, end the app:** close the window. If its icon then appears in the notification area by the clock (perhaps under the arrow), right-click it and choose *Exit*. The icon is there only while the window is hidden.

**Windows, update, also from 1.0.3:** end the app and replace the files in the folder. Settings and history are kept.

**Windows, remove:** untick *Start with Windows*, end the app, delete the folder. Settings and history stay in `%LOCALAPPDATA%\lbe-mini-gpsdo-control` and `HKCU\Software\lbe-mini-gpsdo-control`. Delete them only if the user wants that; it cannot be undone.

**Pi, update:** `rm -r ~/lbe-mini` on the Pi, then 4.5 with the new ZIP. If the desktop app is installed (`dpkg-query -W lbe-mini-gpsdo-control-gtk`), install both: they must have the same version. If apt wants to remove a package, answer no and check the files. A running service restarts; configuration, password and history are kept. Browsers have to log in again.

If the user has edited `/etc/lbe-mini-gpsdo-control.conf`, for example with a `chrony=` line, dpkg may ask during the update which version of the file to use. The answer is Enter (or `N`): it keeps the user's file. Tell the user so before they start the update. Run this before and after it:

```bash
ls -l /etc/lbe-mini-gpsdo-control.conf*
```

Expected: no new `.dpkg-old` after the update. If there is one, the package's version replaced the user's file. Compare them, let the user put the missing lines back and restart the service:

```bash
diff /etc/lbe-mini-gpsdo-control.conf.dpkg-old /etc/lbe-mini-gpsdo-control.conf
```

If chrony gets its time from the device, check a minute later that samples arrive: `chronyc sources` lists `GPS` with a `Reach` above 0 and a `LastRx` below 30 seconds.

**Pi, remove:**

```bash
sudo apt remove lbe-mini-gpsdo-control
```

This keeps configuration and history. `purge` instead of `remove` also deletes them, which cannot be undone.

## 7. Report at the end

Tell the user in a few lines: the installed version, the state of GPS and PLL, the output frequency, on the Pi the address of the web app, and what was left out or did not work. Without the serial number, the position and passwords.
