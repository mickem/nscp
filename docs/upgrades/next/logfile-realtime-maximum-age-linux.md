---
icon: "⏱️ 📤"
modules: [CheckLogFile]
action: conditional
---
**Real-time log filters on Linux now honour `maximum age`.** A real-time filter
submits its `empty message` as OK when nothing has matched for `maximum age`
(default `5m`). On Linux that message was never sent; it is now, as on Windows.

If you run real-time log filters on Linux, expect an OK result from each of them
every `maximum age` while nothing matches, which also returns a service to OK
that long after its last alert. Set `maximum age = false` on the filter, or on
`[/settings/logfile/real-time/checks/default]`, to keep the old behaviour.

Three related changes to the real-time filters:

- On Linux the size of each file is also looked at once a minute, so a change
  no event was reported for, such as one in a rotated log, is found.
- On Linux a filter with `read entire file` evaluates the file when that first
  look happens, without waiting for it to change. Windows already did.
- On every platform, a line written just as a filter submits a result is no
  longer skipped.
