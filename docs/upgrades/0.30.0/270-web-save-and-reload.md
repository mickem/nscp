---
icon: "🔧"
modules: [WEBServer]
action: none
---
**Web UI: a module page saves, stores and reloads in one click, and waits for the reload.** Nothing to
do. The bar at the bottom of a module's settings page used to take two steps:
`Save` wrote the changes to the running agent, and a second `Save and reload`
stored them in the configuration file and reloaded the agent. There is now one
`Save and reload` button that does all three, so a change is in effect when the
button says so, and `Test connection` can be used straight after. Two things
follow from that: every save reloads the agent, where several pages could be
saved and then reloaded once before; and because the configuration file is
written whole, the click also stores any change the agent holds that the file
does not have yet (from the raw settings page or another REST client) - the
bar says when there are any and shows the diff. The list of a page's
unsaved changes now shows what each one replaces (`old → new`), which is
where a change is reviewed before the click. The raw `Settings` page and the
banner at the top of the app are unchanged.

**The button waits until the agent has reloaded.** A reload asked for over REST is queued and runs a few seconds later, but the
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
