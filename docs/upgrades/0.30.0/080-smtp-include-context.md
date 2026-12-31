---
icon: "✉️ 🔒"
modules: [SMTPClient]
action: none
---
**SMTPClient: `include context` puts the machine's diagnostics in an alert mail.** Nothing to do: the default, `none`, sends the mails it sent before. An alert says that the CPU is critical but not what was using it; with `include context = diagnostics` on a target, a mail about a problem also carries the tables of the core's latest diagnostics snapshot - the processes using the most CPU and memory, services in trouble, the last failed checks - after the check's own output, in the text and the HTML body alike.

```ini
[/settings/core/failed checks]
capture diagnostics = true

[/settings/SMTP/client/targets/default]
include context = diagnostics
```

It needs `capture diagnostics`, and the tables are the ones the loaded modules are set to produce (`processes = true` under `/settings/system/windows/diagnostics` or `/settings/system/unix/diagnostics` for the process tables). The snapshot is of the whole machine and shared by every check that fails in one diagnostics interval, so the mail shows the one the newest failed check was recorded with, when that is within two minutes of the result. It is added to a `problem`, `change` and `reminder`, and to a result that is not `OK` on a target with `notify = all`; never to a recovery, an `OK` result, a removal, a heartbeat or `nscp smtp test`. A mail with nothing to show - capture off, no round yet, the snapshot released, a mail that waited too long - is sent without, with the reason in the debug log.

At most 10 tables of 20 rows and 12 columns are mailed, 200 bytes a cell and 64 KiB in all, and the mail says what was cut. Only `diagnostics` is supported: there is no `metrics` or `all`, and a value that is not known is an error in the log at load and is treated as `none`. A template of your own finds the tables as `context.tables` (with `has_context` and `context.truncated`); the built-in templates gained a block for them, and a mail without context is byte for byte what it was.

The tables name processes, services with their executables and accounts, and quote log messages, which then leave the host with the mail: see the [security notice](../security/notices.md#smtp-client-include-context-mails-the-machines-diagnostics-to-the-targets-recipients). See [`submit_smtp`](../reference/client/SMTPClient.md#what-the-machine-looked-like-include-context).
