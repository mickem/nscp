---
icon: "⏳"
modules: [WEBServer]
action: none
---
**Web UI: Save and reload waits until the agent has reloaded.** Nothing to do.
A reload asked for over REST is queued and runs a few seconds later, but the
web UI treated it as done as soon as it had been asked for: the button stopped
spinning, the bar said the agent was reloading, and a `Test connection`
clicked straight away ran against the settings that had just been replaced,
and failed. `Save and reload` now spins, with `Reloading…` beside it, until
the agent reports that the reload has finished, and `Test connection` stays
off until then. If a module refused the new settings, the bar names it instead
of saying everything was saved; if the agent does not report within 60
seconds, the bar says so. The banner at the top of the app and `Reload
service` on the raw `Settings` page wait the same way. The module and query
lists are refreshed after the reload, where they used to be refreshed before
it had run.

For REST clients: `GET /api/v2/settings/status` has a new `reload` object with
the number of reloads the agent has finished (`generation`) and how the last
one went (`failed`, `raced`, `success`, `scope`, `finished`), and
`POST /api/v2/settings/command` with `reload` now answers with the
`reload_generation` to wait for. See
[Maintenance commands](../api/rest/settings.md#maintenance-commands). The
existing fields are unchanged.

`POST /api/v2/settings/command` with `save` or `load` now answers `500` with
the reason when the configuration could not be written or read. It used to
answer `success` either way, so a client that ignores the status code keeps
working but one that checks it will now see the failure.
