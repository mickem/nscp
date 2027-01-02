---
title: "Prometheus exporters: the agent fronts their metrics through the web server"
fixed_in: next
severity: "Low"
modules: [PrometheusExporters, WEBServer]
action: conditional
---
The new, experimental `PrometheusExporters` module serves the metrics of the
exporters named under `/settings/exporters/targets` through the web server.
It is off until it is enabled and does nothing until an exporter is
configured. It starts no program: the exporters run as services of their own.

#### A new way to read data through the web server

`GET /api/v2/exporters/<name>/metrics` returns whatever the exporter exposes.
`node_exporter` and `windows_exporter` describe the host in more detail than
the agent's own metrics do: mounted filesystems, network interfaces and
addresses, running services, the kernel and OS versions.

* The route needs the `exporters.get` grant. The built-in `metrics` and
  `monitoring` roles carry it **on a new install**; role strings already in
  `nsclient.ini` are not rewritten by an upgrade, so nothing widens for an
  existing configuration.
* `GET /api/v2/exporters`, which lists the exporters and the address each is
  read from, needs `exporters.list`, which only `full` holds. A scrape that
  fails answers `502` without naming that address.
* A request can only name an exporter that is already configured, and the
  name is held to letters, digits, `-` and `_`. It never supplies a host, a
  port or a path.
* The agent reads the exporter over plain HTTP at the configured `url`, and
  only the `Accept` header of the scraper's request is passed on. `https://`
  URLs and URLs with credentials are refused: the design is an exporter on
  loopback with the agent's TLS in front of it.
* The `url` is not held to loopback. An exporter on another host can be
  fronted too, but the agent then reads it over an unencrypted hop, and what
  the agent can reach at that address is served to whoever holds
  `exporters.get`. Whoever can write the agent's settings chooses the address.

The exporter's own port stays reachable to **every local user on the host**,
because an exporter on `127.0.0.1` has no authentication of its own. Fronting
it through the agent protects it from the network, not from the machine it
runs on. And it is only protected from the network if it really listens on
loopback, which is the exporter's own setting
(`--web.listen-address=127.0.0.1:<port>` for `node_exporter` and
`windows_exporter`).

**What to do:** nothing unless you enable the module. If you do: make the
exporter listen on `127.0.0.1`; and on a new install, pin the `metrics` and
`monitoring` role strings in `[/settings/WEB/server/roles]` without
`exporters.get` if their users should not read the exporters.
