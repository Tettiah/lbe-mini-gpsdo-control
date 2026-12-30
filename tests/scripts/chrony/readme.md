# chrony with the real device

`sudo bash chrony-real.sh watch | use DELAY_MS | off` on the Raspberry Pi: connects chrony with the installed service, first only to compare (`watch`), then to use it (`use`, with the delay from `measure-delay`), or takes it out again. It asks for the password of `sudo`. Tried 2026-12-29 on copies of the configuration files, with stand-ins for `systemctl` and `chronyc`.
