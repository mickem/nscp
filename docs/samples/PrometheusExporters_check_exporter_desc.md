#### About `check_exporter`

`check_exporter` reports on the Prometheus exporters the `PrometheusExporters`
module fronts: one row per exporter, with the result of fetching its metrics
once, the way the web server does for a scraper.

The defaults answer "can Prometheus scrape this host's exporters right now":

* **CRITICAL** when an exporter does not answer (`up = 0`). That includes one
  whose `url` the agent cannot use, such as an `https://` one: it is reported
  as down with the reason, and a scrape of it answers `502`.
* **WARNING** when it answers, but takes more than five seconds
  (`scrape_time > 5000`).
* **UNKNOWN** when no exporter is configured, or `exporter=` names one that is
  not.

`scrape_time` is in milliseconds. `lines` is how many lines came back that are
neither blank nor comments; add a threshold on it to catch an answer that is
empty or has shrunk.

#### What it does not know

The answer is not parsed. An exporter that answers `200` with text that is not
a valid exposition is reported as up; `lines` says how much came back, not
that a scraper can read it.

The agent does not start the exporters, so the check knows nothing about their
processes: an exporter is what answers on its `url`. To watch the service
behind one, use `check_service` or `check_process` beside it.

#### How long it takes

The exporters are scraped one after another, and each scrape waits up to the
exporter's `timeout` (10 seconds by default) to connect and for each read. Several exporters that hang at once can therefore
outlast the timeout of whatever runs the check; `exporter=<name>` checks one
at a time, and a lower `timeout` on the exporter bounds the wait.
