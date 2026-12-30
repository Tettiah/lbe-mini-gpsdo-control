#!/usr/bin/env bash
# sudo bash chrony-real.sh watch | use DELAY_MS | off - connects chrony with the service that has the real device, on Raspberry Pi OS or Debian.
#   watch  chrony only compares (noselect): the computer's clock goes on following the network servers
#   use    chrony may follow the device; DELAY_MS is the figure of "measure-delay", a whole number from 0 to 2000. The network servers stay as well
#   off    takes all of it out again
# It writes two files of its own and the lines chrony= and delay= of the service's configuration, and restarts both services.
# It opens nothing to the network. The configuration as it was before the first run is kept as FILE.before-chrony.
set -eu
P=lbe-mini-gpsdo-control; F=/etc/$P.conf; S=/run/chrony.lbe-mini.sock
C1=/etc/chrony/conf.d/lbe-mini.conf; C2=/etc/systemd/system/chrony.service.d/lbe-mini.conf
usage() { sed -n 2,5p "$0"; exit 2; }
case "${1:-}" in
    watch) [ $# = 1 ] || usage; OPT=" noselect"; DELAY= ;;
    use) [ $# = 2 ] || usage; OPT=; DELAY=$2
        [[ $DELAY =~ ^[0-9]{1,4}$ ]] && [ "$DELAY" -le 2000 ] || { echo "DELAY_MS is a whole number from 0 to 2000"; exit 2; } ;;
    off) [ $# = 1 ] || usage ;;
    *) usage ;;
esac
[ "$(id -u)" = 0 ] || { echo "Start it with sudo."; exit 1; }
[ -f $F ] && [ -d /etc/chrony/conf.d ] && id lbe-mini > /dev/null || { echo "The package $P or chrony is not installed. Nothing was changed."; exit 1; }
[ -f $F.before-chrony ] || cp -p $F $F.before-chrony
T=$(mktemp); trap 'rm -f "$T"' EXIT
sed -e '/^[[:space:]]*chrony[[:space:]]*=/d' $F > "$T"
if [ "$1" = off ]; then
    sed -i '/^[[:space:]]*delay[[:space:]]*=/d' "$T"
    rm -f $C1 $C2; rmdir /etc/systemd/system/chrony.service.d 2> /dev/null || true
else
    [ -z "$DELAY" ] || sed -i '/^[[:space:]]*delay[[:space:]]*=/d' "$T"
    [ -z "$(tail -c 1 "$T")" ] || echo >> "$T"
    echo "chrony=$S" >> "$T"
    [ -z "$DELAY" ] || echo "delay=$DELAY" >> "$T"
    echo "refclock SOCK $S refid GPS precision 1e-3 poll 4 filter 16$OPT" > $C1
    mkdir -p "$(dirname $C2)"
    printf '[Service]\nExecStartPost=-+/bin/chown lbe-mini %s\n' $S > $C2
    chmod 644 $C1 $C2
fi
cat "$T" > $F
systemctl daemon-reload
systemctl restart chrony
systemctl restart $P
if [ "$1" = off ]; then rm -f $S; echo "Taken out. chrony follows the network servers only."; exit 0; fi
echo "Set to: $1. Waiting 60 s for the first samples ..."
sleep 60
ls -l $S
chronyc -n sources
echo "The rest needs no sudo: lbe-mini-gpsdo-control-cli chrony-status"
