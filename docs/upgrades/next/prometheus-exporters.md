---
icon: "🔒"
modules: [PrometheusExporters, WEBServer]
action: conditional
---
**New module `PrometheusExporters`: the agent fronts other Prometheus exporters (experimental).** Nothing changes until
you configure an exporter. The module serves the metrics of `node_exporter`, `windows_exporter` or any other exporter
running on the host at `GET /api/v2/exporters/<name>/metrics` on the agent's web server — so the exporter listens on
loopback only and a scraper goes through the agent's TLS, allowed hosts and login. The agent does **not** start the
exporters and they are **not** in the NSClient++ packages: install each from its own project, as a service.
`nscp exporters add --preset node` (or `--preset windows`) writes the configuration. A new check, `check_exporter`,
reports whether each exporter answers a scrape. Two new grants: `exporters.get` reads an exporter's metrics and
`exporters.list` lists the configured exporters. The built-in `metrics` and `monitoring` roles carry `exporters.get`
**on a new install**; a role string already in your configuration is not rewritten, so add `exporters.get` to the role
your scraper uses if you want it to read the exporters. See the
[exporters scenario](../scenarios/prometheus-exporters.md) and the
[security notice](../security/notices.md#prometheus-exporters-the-agent-fronts-their-metrics-through-the-web-server).
