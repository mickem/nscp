---
icon: "🍎"
modules: [CheckDisk]
action: conditional
---
**`check_smart` reads drives on macOS.** Nothing to do on Windows or Linux. On
a Mac the check used to answer `UNKNOWN` saying that it had no reader. It now
asks the drive's driver, through the IOKit SMART plug-ins, for the NVMe health
log of an Apple or other NVMe SSD and for the SMART attributes of a SATA drive,
with the same keywords, thresholds and output as elsewhere (`source=iokit`).
No `smartctl` is needed.

- **Read on two Macs so far.** On the NVMe SSD of an Apple silicon Mac every
  value matched `smartctl`. On the ATA SSD of an Intel MacBook Air the reader
  returned the drive's own table, checked byte for byte, and its model,
  serial, firmware and health matched what macOS reports. Both runs were as an
  administrator's account without root; whether the `_nsclient` service
  account may read the drive is not established, and a refusal shows as
  `UNKNOWN` naming the drive. No hard disk and no third-party SATA drive has
  been read: compare its first answers with `smartctl -a`, and please report
  a difference.
- **Apple's own SATA-era SSDs are not judged on their thresholds.** An `APPLE
  SSD ...` drive publishes a threshold of 100 on attributes it does not flag,
  with values at or under it, so a healthy one would count several failing
  attributes. Those thresholds are shown and not counted; the drive's own
  verdict, the error counters and the attributes it does flag still are. This
  holds on every platform. `wear` is `-1` on such a drive: it has no Device
  Statistics log.
- **A check that was `UNKNOWN` can now alert.** If a Mac already runs
  `check_smart`, its default thresholds take effect: a drive that predicts its
  own failure is `CRITICAL`; media errors or more than 80% wear is `WARNING`.
- **A virtual Mac has no SMART.** It answers `UNKNOWN: No drives with SMART
  data found`, as a virtual machine does on the other platforms. Set
  `empty-state=ok` where one command covers physical and virtual hosts.
- **A drive that cannot be read is `UNKNOWN`,** naming the drive and why, also
  when macOS refuses the service account the agent runs as.
