#!/usr/bin/env bash
# no-device.sh COMMAND [ARG]... - runs a test on a Linux computer whose service has the REAL device, shut off from it: no hidraw device, no
# socket of the service, a network of its own (so the service's ports are free). For this command only, without root. It refuses to
# start the command if one of these did not work. Example: tests/scripts/phase5/no-device.sh bash tests/scripts/choice27/linux-core.sh
[ $# -gt 0 ] || { sed -n 2,4p "$0"; exit 2; }
exec unshare --map-current-user --keep-caps -m -n bash -c '
no() { echo "not shut off from the device ($1): not started"; exit 9; }
S=/run/lbe-mini-gpsdo-control; [ ! -d $S ] || mount -t tmpfs none $S || no socket
[ ! -d /sys/class/hidraw ] || mount -t tmpfs none /sys/class/hidraw || no list
for h in /dev/hidraw*; do [ ! -e $h ] || { mount --bind /dev/null $h && [ "$(stat -c %t:%T $h)" = 1:3 ]; } || no $h; done
[ -z "$(ls -A $S /sys/class/hidraw 2> /dev/null | grep -v ":$" | grep .)" ] || no left
ip link set lo up || no network
exec setpriv --ambient-caps -all --inh-caps -all "$@"' no-device "$@"
