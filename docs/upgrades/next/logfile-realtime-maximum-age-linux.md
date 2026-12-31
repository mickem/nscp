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

Related changes to the real-time filters:

- On Linux each file is also looked at once a minute, so a change no event was
  reported for, such as one in a rotated log or in a file created after the
  start, is found.
- On Linux a filter with `read entire file` evaluates the file when that first
  look happens, without waiting for it to change. Windows already did.
- On every platform, a line written just as a filter submits a result is no
  longer skipped.
- On every platform, a log that was emptied and written to again is read from its
  start even if it is already longer than before, as `copytruncate` leaves a busy
  log. It is recognised by its first 256 bytes, so one that starts with the same
  text again is only recognised while it is shorter.
