---
icon: "📝"
modules: [core, packaging]
action: conditional
---
**On Linux the service logs to the systemd journal, not to `nsclient.log`.**
Check anything that reads `/var/log/nsclient/nsclient.log` - a log shipper, a
`check_logfile` or `check_files` on it, a support script: under systemd the
file is no longer written, and the file from before the upgrade stays as it
is. The same goes for a log file you moved with `file name` under
`[/settings/log]`: that key and `date format` beside it, and `max size` under
`[/settings/log/file]`, configure the log file and have no effect while there
is none (`level` still applies). The service used to write every line twice, to the file and to stdout,
which systemd stores in the journal - and the journal copy had every line at
priority `info`, errors included (#1702). The packaged unit now starts the
service with the new `--log-backend journal` instead of `threaded-file`: no
log file, and each console line carries its level, so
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

A unit of your own is not changed: one that names `--log-backend
threaded-file`, or no backend, keeps writing the file and the journal both -
switch it to `--log-backend journal` to get the same. Nothing changes on
Windows, on macOS or anywhere else the service is started without that option.
See [Logging](../concepts/file-layout.md#logging).
