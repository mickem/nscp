---
icon: "🔒"
modules: [CheckDisk, NCPAServer]
action: conditional
---
**The `storage.volumes` facts hold the mount options and the name limits, and
the NCPA server serves them.** Turn the facts on if you want them in NCPA.

Each volume gains `options` (`rw,relatime`; on Windows `rw` or `ro`, and
`compressed`), `max_file_length` and, not on Windows, `max_path_length`. See
[Facts](../concepts/facts.md#storagevolumes).

With them the NCPA server's `disk/logical/<mount>` has `opts`,
`max_file_length` and `max_path_length`, as NCPA has. `nscp ncpa install`
turns the facts on for a new setup. On a host that already runs the NCPA
server, run it again or set it by hand:

```ini
[/settings/disk/facts]
storage.volumes = true
```

A host that has the facts on reports the new fields after the upgrade, to its
fleet server as well; see
[the security notice](../security/notices.md#facts-the-volumes-report-their-mount-options).
