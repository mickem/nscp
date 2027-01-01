---
icon: "🔒"
modules: [CheckSystem, NCPAServer]
action: none
---
**The `os` facts hold the distribution, the kernel build and the time zone, and
the NCPA server serves them.** Nothing to do. The `os` fact set gains
`kernel_build` (the kernel's build string, not on Windows), `release` (the
fields of `/etc/os-release`, with the codename; not on Windows) and `timezone`
(the zone, its names for standard and daylight saving time, and the offset of
standard time from UTC). See [Facts](../concepts/facts.md#os-and-hardware).

With them the NCPA server's `system` node has what NCPA 3.5 has there:
`timezone` and `version` on every platform, `release` on Windows too
(`2025Server`, `11`) and `os_release` on Linux.

The set is still only collected once it is turned on. A host that has it on
reports the new fields after the upgrade, to its fleet server as well; see
[the security notice](../security/notices.md#facts-the-os-set-reports-the-distribution-the-kernel-build-and-the-time-zone).
