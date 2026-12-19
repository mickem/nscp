---
icon: "📤"
modules: [core]
action: conditional
---
**Fleet failure context: no report without a snapshot, and the report is versioned and named.**
Only for an enrolled agent whose fleet server asks for failure context. A
report is there to show what the host looked like when a check failed, so the
agent now sends one only for a failure that still holds a metrics or
diagnostics snapshot. With both `capture metrics` and `capture diagnostics`
off under `[/settings/core/failed checks]` it used to report the failed check
on its own; it now sends nothing and logs that once. Turn one of the two on if
your fleet server relies on these reports. A failure without a snapshot does
not use up the `failure context interval`, and the next report that does go
counts it in `suppressed` with the others. The body gained `version` (`1`), a
`report_id` that stays the same across the retries of one report, so a server
can replace what it stored instead of filing it twice, and unix seconds beside
every ISO time (`sent_at_unix`, `captured_at_unix`, `suppressed.since_unix`,
`first_unix` and `last_unix`). No field was removed or renamed. See
[the fleet guide](fleet.md#send-failure-context).
