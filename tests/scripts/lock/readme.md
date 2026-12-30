# Since when the PLL is locked

- `hist-lock-test.c`: the rule that finds the start in the history (`hist_lock_start()`), with made-up samples. Build line at its top.
- `lock-test.py CLI WORKDIR`: the service's `/status` and `/metrics`, also after a restart. Simulator only; Linux. On the Pi:
  `bash tests/scripts/phase5/no-device.sh python3 tests/scripts/lock/lock-test.py build/linux/lbe-mini-gpsdo-control-cli /tmp/lock1`
