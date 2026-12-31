---
icon: "🔧"
modules: [CheckDisk]
action: conditional
---
**`check_drivesize`: percentage thresholds on `user_free` and `user_used` are
now of the drive size.** They were taken of the free space instead, so
`user_free < 10%` never matched, and `user_free_pct < 10` compared the
percentage with a number of bytes and always matched. Checks that use these
keywords may start or stop alerting. `user_free_pct` and `user_used_pct` now
take a plain number, as `free_pct` and `used_pct` do: write
`user_free_pct < 10` or `user_free < 10%`. Thresholds in bytes
(`user_free < 10G`) are not affected.
