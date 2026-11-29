---
icon: "🔒"
modules: [WEBServer, CheckSystem]
action: conditional
---
**Discovery: ask the agent what is on the host, and the counter list moves there.**
A new admin-only API, `GET /api/v2/discovery` and
`POST /api/v2/discovery/<probe>`, runs named probes on demand and keeps
nothing they return; `nscp test` gains `discover` and
`discover <probe> [module]` for the same. When a module is loaded twice under
two aliases, a run names which one answers (`?module=<alias>`); with several
answering and none named the agent answers `409` rather than pick one. The first probe is `pdh.counters` (CheckSystem, Windows), which the
web UI's counter picker now reads. The web UI gains a *Discovery* page that
lists the probes, runs one and shows its records with how long it took, and
the `check_pdh` query page gains *Pick a counter*.

`GET /api/v2/metadata/counters` and its `metadata.get.counters` grant are
removed: the counter list is `POST /api/v2/discovery/pdh.counters` under the
new `discovery.run` grant, which only the `full` role holds. A script or a
custom role that used the old route has to move to the new one. See the
[REST reference](../api/rest/discovery.md) and the
[security notice](../security/notices.md#discovery-a-new-admin-only-api-that-tells-its-caller-what-is-on-the-host).
