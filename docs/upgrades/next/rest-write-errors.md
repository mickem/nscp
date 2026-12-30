---
icon: "🔧"
modules: [WEBServer]
action: conditional
---
**The REST API no longer reports success for a change it did not make.**
`PUT` and `DELETE` on `/api/v2/settings/…` answer `500` with the reason when the
core could not make the change; they used to answer `"status": "success"`
whatever happened. `PUT /api/v2/modules/<name>` answers `404` for a module that
does not exist, where it used to answer an empty `200`. A script that calls
these and only checks for `200` now sees the failure; one that relied on the
`200` for a module that may not be installed has to accept the `404`.
