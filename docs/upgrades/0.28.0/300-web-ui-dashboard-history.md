---
icon: "🔧"
modules: [WEBServer]
action: none
---
**Web UI: the dashboard graphs keep their history.** Nothing to do. The CPU,
memory, disk I/O and network graphs used to start over whenever you left the
dashboard, picked another disk or network adapter, or changed the refresh rate.
The web UI now records the samples for every disk and adapter in the
background, on every page, and keeps the last 30 minutes, so the graphs are
intact when you come back and switching disk or adapter shows that one's
history. The history lives in the browser tab: reloading the page starts it
over, and nothing is stored on the agent. The UI therefore polls
`/api/v2/metrics` at the dashboard's refresh rate for as long as it is open,
not only while the dashboard is showing; set the refresh rate to *Off* to stop
that.
