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

- **Proven on NVMe, not on SATA.** On the internal SSD of an Apple silicon Mac
  every value matched `smartctl`. That run was as an administrator's account
  without root; whether the `_nsclient` service account may read the drive is
  not established, and a refusal shows as `UNKNOWN` naming the drive. No SATA
  drive has been read: compare its first answers with `smartctl -a` before you
  rely on them, and please report a difference.
- **A check that was `UNKNOWN` can now alert.** If a Mac already runs
  `check_smart`, its default thresholds take effect: a drive that predicts its
  own failure is `CRITICAL`; media errors or more than 80% wear is `WARNING`.
- **A virtual Mac has no SMART.** It answers `UNKNOWN: No drives with SMART
  data found`, as a virtual machine does on the other platforms. Set
  `empty-state=ok` where one command covers physical and virtual hosts.
- **A drive that cannot be read is `UNKNOWN`,** naming the drive and why, also
  when macOS refuses the service account the agent runs as.
