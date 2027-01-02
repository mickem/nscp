#### About `check_exporter`

`check_exporter` reports on the Prometheus exporters the `PrometheusExporters`
module fronts: one row per exporter, with the result of fetching its metrics
once, the way the web server does for a scraper.

The defaults answer "can Prometheus scrape this host's exporters right now":

* **CRITICAL** when an exporter does not answer (`up = 0`).
* **UNKNOWN** when no exporter is configured, or `exporter=` names one that is
  not.

There is no default warning. `scrape_time` (milliseconds) and `series` (how
many samples came back) are there for thresholds of your own.

#### What it does not know

The agent does not start the exporters, so the check knows nothing about their
processes: an exporter is what answers on its `url`. To watch the service
behind one, use `check_service` or `check_process` beside it.
