---
title: "Failed checks can carry a metrics snapshot, sent as failure context to an enrolled fleet server"
fixed_in: 0.27.0
severity: "Low"
modules: [core, WEBServer]
action: conditional
---
Two new ways the failed-check log's contents reach a reader:

* **A metrics snapshot per failure.** With `capture metrics = true` under
  `[/settings/core/failed checks]` (off by default), each failed check also
  keeps the agent's latest metrics snapshot: everything `/api/v2/metrics`
  serves, from CPU and memory to the string metrics some modules publish
  (host names, OS and version strings, interface names, addresses). It is
  served at `GET /api/v2/failures/<index>/context` under the existing
  `failures.list` grant. A caller holding `failures.list` can therefore read
  past metrics too, which `/api/v2/metrics` only serves to a caller with
  `metrics.list`.
* **Failure context sent to the fleet server.** An enrolled agent whose fleet
  server asks for it (`X-Failure-Context: accept` on its desired-state answers) sends it
  one failed check per `failure context interval` (default `1h`): the entry
  as `/api/v2/failures` renders it, the snapshot it was recorded with, and a
  per-check count of the other failures since the last report. A failure
  without a snapshot is not sent, so a host that captures neither metrics nor
  diagnostics sends nothing. This is new
  data leaving the host: check output lines and performance data, who ran the
  check, the arguments `record arguments` keeps (by default only the
  allow-listed options: thresholds, filter, syntax and what was checked), and
  the snapshot (less whatever `prune metrics` and `prune pattern` leave out).
  The report says which argument mode the agent runs (`arguments_mode`).

The report travels only to the server the host is enrolled with, over the
same pinned mTLS channel as the rest of the fleet sync, and only when that
server asks. A server that does not send the header gets nothing. The
redactions are the log's: by default only allow-listed arguments are kept
(`record arguments = safe`; `none` keeps nothing), and a `password=` or
`token=` value is replaced by `***` in the arguments and in an echoed message.
A secret a check prints under another name is reported as the check printed
it, exactly as it already reaches the monitoring server.

**What to do:** nothing on a default install: capture is off, so no report
is sent. Before turning `capture metrics` on, decide whether the
roles holding `failures.list` may read metrics, and consider `prune pattern`
for anything the fleet server should not see. To keep failed checks off the
fleet server altogether, set `failure context = false` under
`[/settings/fleet]`. That key is read when the service starts.
