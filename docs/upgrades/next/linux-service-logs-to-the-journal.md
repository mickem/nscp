---
icon: "📝"
modules: [core, packaging]
action: conditional
---
**On Linux the service logs to the systemd journal, not to `nsclient.log`.**
Check anything that reads `/var/log/nsclient/nsclient.log` - a log shipper, a
`check_logfile` or `check_files` on it, a support script: under systemd the
file is no longer written, and the file from before the upgrade stays as it
is. The service used to write every line twice, to the file and to stdout,
which systemd stores in the journal - and the journal copy had every line at
priority `info`, errors included (#1702). Now `nscp service --run` writes no
log file when its stdout is the journal, the packaged unit no longer passes
`--log-backend threaded-file`, and each line carries its level, so
`journalctl -u nsclient -p warning` finds warnings and errors. One message is
one journal entry: an error's source file and line follow it in parentheses,
and line breaks inside a message become ` | `. To keep the file, add a
drop-in with `systemctl edit nsclient`:

```ini
[Service]
ExecStart=
ExecStart=/usr/sbin/nscp service --log-backend threaded-file --run
StandardOutput=null
```

A unit of your own that already names `--log-backend threaded-file` keeps
writing the file (and, without `StandardOutput=null`, the journal as well).
journald drops what a unit logs beyond 10 000 lines in 30 seconds by default,
which `level = debug` or `trace` can reach; `LogRateLimitBurst=` raises it.
Nothing changes on Windows, on macOS, in a container or anywhere else the
service is not started by systemd: it logs to the file as before. See
[Logging](../concepts/file-layout.md#logging).
