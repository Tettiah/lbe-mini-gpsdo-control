# chrony with the real device

`sudo bash chrony-real.sh watch | use DELAY_MS | off` on the Raspberry Pi: connects chrony with the installed service, first only to compare (`watch`), then to use it (`use`, with the delay from `measure-delay`), or takes it out again. It needs the password, so the owner of the computer starts it. Tried 2026-12-29 on copies of the configuration files, with stand-ins for `systemctl` and `chronyc`.
