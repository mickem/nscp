---
title: "WEB: facts and metrics answers are kept in the browser's cache"
fixed_in: 0.29.0
severity: "Low"
modules: [WEBServer]
action: conditional
---
`GET /api/v2/facts`, `GET /api/v2/metrics` and `GET /api/v2/openmetrics` now
answer with an `ETag` and `Cache-Control: private, no-cache`. That is what lets
a browser revalidate instead of downloading the same document again, and it
works by the browser **storing** the last answer: the inventory and the metrics
a user looked at in the web UI stay in that browser profile's HTTP cache after
the user logs out, until the browser evicts them.

The stored copy is never served on its own. `no-cache` makes the browser ask
the agent first, and the agent answers `304` only to a request that is
authenticated and allowed to read the endpoint, so a logged-out session gets
`403` and no body. `private` keeps shared caches and proxies from storing the
answer at all. What changes is what is on disk: someone who can read the
browser profile of a user who viewed these pages can read the copy. Before
this change these answers carried no validator and no `Cache-Control`.

**What to do:** nothing on a workstation only its user can read. On a shared
or kiosk machine, open the web UI in a private window or clear the browser's
cache after use, as for any other authenticated page. A script or a
monitoring server is not affected: an HTTP client that does not keep a cache
stores nothing.
