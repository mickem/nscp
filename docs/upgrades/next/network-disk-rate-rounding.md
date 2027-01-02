---
icon: "🎯"
modules: [CheckSystem, CheckSystemUnix, CheckDisk, NCPAServer, filters]
action: conditional
---
**Slow disk and packet rates are no longer cut off, and Windows packet counts leave out discards.**

- **Operations and packets per second have decimals.** `reads_per_sec`,
  `writes_per_sec` and `iops` of `check_disk_io` and `check_disk_health`, and
  `packets_in`, `packets_out` (Windows), `received_packets` and `sent_packets`
  (Linux, macOS) of `check_network` were cut off to a whole number: a disk doing
  0.8 reads a second read as 0, and 4 a second often as 3. They now have up to
  three decimals, in the output, the performance data and the metrics. Check
  thresholds on very low rates, such as `reads_per_sec > 0`, which can trip
  where they did not, and scripts that expect whole numbers. Disk rates on
  Windows are still whole, as Windows counts them so.
  `decimals=0` shows them without decimals in the message; thresholds and
  performance data keep them.
- **Performance data of every check is rounded**, where it was cut off after
  five decimals: 2.4 could be written as 2.39999.
- **`in` and `not in` work on keywords with decimals**, such as
  `read_latency in (0, 1.5)`, which ended in UNKNOWN.
- **Bytes, errors and discards per second** stay whole numbers, rounded to the
  nearest. So are all rates the NCPA server shows. A total is rounded once, so it
  can differ a little from the sum of the rows shown.
- **Windows: `packets_in`** and the metrics `received_packets` and
  `PacketsReceivedPersec` included the packets Windows discarded, so an adapter
  with many discards showed too much traffic. They now count the packets that
  were delivered, as on Linux, and the discards are in `discards_in` alone. The
  NCPA server's `packets_recv` follows, and now agrees with NCPA. `packets_out` and
  `sent_packets` are counted the same way.
- **NCPA server:** a check of a whole interface (`-M interface/eth0 -w 5`) has
  the thresholds on `bytes_sent` only in its performance data, as NCPA has. They
  were repeated on every value. What the check answers is unchanged.
