# Raspberry Pi: exact time with a second receiver (PPS)

**Not tried**: nothing on this page has been connected or run. It was written from the documentation of chrony and of the Raspberry Pi. It needs no function of the program that the service does not already have.

## Why a second receiver

The LBE-Mini has no pulse per second on USB. Its time comes as a message, which is some tens of milliseconds late, and the delay varies (51 to 69 ms in two runs). That is enough to know *which* second it is, not to set a clock to microseconds. A GNSS module with a PPS output gives the exact *start* of each second. chrony puts the two together: the pulse for the start, the LBE-Mini for the number.

The LBE-Mini's own output (10 MHz or another frequency) is not a substitute: its phase says nothing about the start of a second.

## Parts

- A GNSS module with a PPS output at **3.3 V** and an antenna of its own (for example one with a u-blox receiver; timing versions are the best). Its serial data is not needed.
- Two wires: PPS and ground.

## Wiring

**The GPIO pins of the Raspberry Pi take 3.3 V at most.** A 5 V pulse, or an RS-232 level, destroys the pin or the Pi. Look up the output level of the module first and measure it if in doubt. With a 5 V output use a level shifter.

Switch the Pi off and unplug it before you connect anything.

| Module | Raspberry Pi, 40-pin header |
|---|---|
| PPS (3.3 V) | pin 12 (GPIO 18) |
| GND | pin 14 (GND) |
| VCC, if the module is supplied by the Pi | pin 1 (3.3 V), only if the module runs on 3.3 V and the pin can supply its current |

Any free GPIO pin will do; then change `gpiopin=` below.

## Kernel

In `/boot/firmware/config.txt`, at the end:

```
dtoverlay=pps-gpio,gpiopin=18
```

After a restart `/dev/pps0` should be there. Check the pulse (the module needs a fix first, which can take minutes after a cold start):

```
sudo apt install pps-tools
ls -l /dev/pps*
sudo ppstest /dev/pps0
```

`ppstest` prints one line a second, with a sequence number that counts up. Without pulses it reports a time-out: check the fix, the wire and the pin number. Two lines a second, or irregular ones, point to noise on the wire.

Another PPS source, for example a network port with a hardware clock, can take the name `pps0`; `cat /sys/class/pps/pps*/name` shows which is which.

## Service and chrony

Both example files are in `/usr/share/doc/lbe-mini-gpsdo-control/examples` (in the sources: `plat`).

1. Measure the USB delay and enter it: `lbe-mini-gpsdo-control-cli measure-delay --server HOST`, then `delay=` in `/etc/lbe-mini-gpsdo-control.conf`.
2. In the same file: `chrony=/run/chrony.lbe-mini.sock`. Restart the service. The rights for the socket are described in `chrony-lbe-mini.conf`.
3. Put the lines of `chrony-pps.conf` into chrony's configuration, in place of those from `chrony-lbe-mini.conf`, and restart chrony.

## Check

```
chronyc sources
chronyc sourcestats
lbe-mini-gpsdo-control-cli chrony-status
```

- `GPS` shows `?`, as it has `noselect`; its reach should be 377 after a few minutes.
- `PPS` should show `*`. If it stays at reach 0, chrony cannot number the pulses: the LBE-Mini has no fix, its samples do not arrive, or its time is off by too much (chrony takes a pulse only when the time of `GPS` lies well within half a second of it).
- Compare `PPS` with network servers in `chronyc sources`: they should agree within some milliseconds. A whole second between them means that the numbering is wrong.

`chrony-status` looks only at the LBE-Mini. With this configuration it says that chrony follows `PPS` and only watches the device, with exit code 3; that is as it should be.

## What to expect

With chrony and a kernel PPS source, clocks on a Raspberry Pi are usually reported to be within some microseconds of the pulse. This has not been measured here. Computers on the network get the time over NTP, whose accuracy depends on the network.
