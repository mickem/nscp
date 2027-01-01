---
icon: "🎯"
modules: [CheckSystem, CheckSystemUnix, CheckDisk, NCPAServer]
action: conditional
---
**Slow rates are rounded to the nearest, and Windows packet counts leave out discards.**

- **Rates per second** of `check_network`, and on Linux and macOS of
  `check_disk_io` and `check_disk_health`, were cut off to a whole number: a
  disk doing 0.8 reads a second read as 0, and 4 a second often as 3. They are
  now rounded to the nearest, in the metrics and the NCPA server too. Check
  thresholds on very low rates, such as `reads_per_sec > 0`: they can trip where
  they did not.
- **Windows: `packets_in`** and the metrics `received_packets` and
  `PacketsReceivedPersec` included the packets Windows discarded, so an adapter
  with many discards showed too much traffic. They now count the packets that
  were delivered, as on Linux, and the discards are in `discards_in` alone. The
  NCPA server's `packets_recv` follows, and now agrees with NCPA. `packets_out` and
  `sent_packets` are counted the same way.
- **NCPA server:** a check of a whole interface (`-M interface/eth0 -w 5`) has
  the thresholds on `bytes_sent` only in its performance data, as NCPA has. They
  were repeated on every value. What the check answers is unchanged.
