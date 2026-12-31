---
icon: "📤 🔧"
modules: [CheckMKClient, CollectdClient, GearmanClient, GraphiteClient, IcingaClient, NRDPClient, NRPEClient, NSCAClient, NSCANgClient, NSCPClient, Op5Client, SMTPClient, SyslogClient]
action: conditional
---
**`separator=` now applies to `batch=`.** The option was accepted but ignored:
`batch=` records on a client command (`check_nrpe`, `submit_nsca`,
`submit_nrdp`, …) were always split on `|`. If you pass `separator=` today and
still write the records with `|`, change them to the separator you name, or
drop the option.

A `command=`, `result=` or `message=` given next to `batch=` is now sent as a
record of its own. It used to be written over the last record of the batch.
