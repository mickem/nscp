# Fronting Prometheus Exporters

**Goal:** Serve the metrics of `node_exporter`, `windows_exporter` or any
other Prometheus exporter through the NSClient++ web server — so a host
exposes one authenticated TLS port instead of one open port per exporter.

!!! note "Experimental"
    The `PrometheusExporters` module is new. Its settings, the check's
    keywords and the output may still change.

This is a companion to [Prometheus Scraping](prometheus.md), which covers the
metrics NSClient++ collects itself at `/api/v2/openmetrics`. The two can be
scraped side by side.

---

## How It Works

```mermaid
flowchart LR
    P[Prometheus] -->|HTTPS, login, grant| W[NSClient++<br/>WEBServer<br/>/api/v2/exporters/node/metrics]
    W --> M[PrometheusExporters]
    M -->|HTTP on 127.0.0.1| E[node_exporter<br/>127.0.0.1:9100]
```

* The exporter runs as a service of its own and listens on **loopback only**.
  The way in from the network is `GET /api/v2/exporters/<name>/metrics` on the
  agent's web server, behind its TLS, allowed hosts, login and grants.
* The body is the exporter's own, unchanged: NSClient++ does not parse,
  rename or merge it. The scraper's `Accept` header is passed on and the
  exporter's `Content-Type` is passed back, so the exporter and Prometheus
  negotiate the format between them. Only the text formats are carried: the
  protobuf exposition is never asked for.

!!! warning "NSClient++ does not install or start the exporters"
    The installers do not contain `node_exporter` or `windows_exporter`, and
    the agent does not run them. Install the exporter from its own project
    ([node_exporter](https://github.com/prometheus/node_exporter/releases),
    [windows_exporter](https://github.com/prometheus-community/windows_exporter/releases))
    as a service, and make it listen on `127.0.0.1`.

---

## Prerequisites

```ini
[/modules]
WEBServer           = enabled   ; serves /api/v2/exporters/<name>/metrics
PrometheusExporters = enabled   ; knows the exporters and reads them
```

The web server needs to be set up as for any other REST use — see
[Web Interface](../setup/web-interface.md).

---

## Step 1 — Put the Exporter on Loopback

An exporter listens on every interface unless told otherwise. Start it with
its listen address on loopback, so the agent is the only way in:

| Exporter           | Flag                                     |
|--------------------|------------------------------------------|
| `node_exporter`    | `--web.listen-address=127.0.0.1:9100`    |
| `windows_exporter` | `--web.listen-address=127.0.0.1:9182`    |

---

## Step 2 — Add the Exporter

The two presets know the address each exporter listens on by default:

| Preset    | Reads                             |
|-----------|-----------------------------------|
| `node`    | `http://127.0.0.1:9100/metrics`   |
| `windows` | `http://127.0.0.1:9182/metrics`   |

```commandline
$ nscp exporters add --preset node
```

Any other exporter is a name and a URL:

```commandline
$ nscp exporters add --name postgres --url http://127.0.0.1:9187/metrics
```

The command writes the setting and enables the module. An exporter is one
line:

```ini
[/settings/exporters/targets]
node = http://127.0.0.1:9100/metrics
blackbox = http://127.0.0.1:9115/metrics
```

Restart NSClient++ after enabling the module. Once it is loaded, an exporter
that is added or changed is picked up by a settings reload.

### The Settings

An exporter that needs more than its address gets a section of its own,
which is what `nscp exporters add --timeout` writes:

```ini
[/settings/exporters/targets/node]
url = http://127.0.0.1:9100/metrics
timeout = 30
```

| Key       | Meaning                                                                                    |
|-----------|--------------------------------------------------------------------------------------------|
| `url`     | Where the exporter serves its metrics. `http://` only, and no credentials in it. Required. |
| `timeout` | Seconds a scrape waits for the exporter, 1 to 300. Default 10.                             |

The name is the `<name>` of the URL: letters, digits, `-` and `_`, starting
with a letter or a digit.

The section follows the module's alias, should it be loaded under one; the
web server's advanced `exporters module` key then names that alias.

---

## Step 3 — Give the Scraper Access

Reading an exporter's metrics takes the `exporters.get` grant. The built-in
`metrics` and `monitoring` roles carry it on a new install, so the scrape user
from the [Prometheus scenario](prometheus.md#step-2-create-a-scrape-user) works
as it is:

```commandline
$ nscp web add-user prometheus --role metrics --password "<strong-random-password>"
```

A role string that is already in your configuration is not rewritten by an
upgrade. Add the grant to it:

```ini
[/settings/WEB/server/roles]
metrics = public,metrics.list,openmetrics.list,login.get,exporters.get
```

`exporters.get` covers every configured exporter. A second grant,
`exporters.list`, opens `GET /api/v2/exporters`, which lists the exporters and
the address each is read from. No built-in role but `full` has it.

---

## Step 4 — Verify

```
curl -k -u prometheus:<password> https://<agent>:8443/api/v2/exporters/node/metrics
```

```text
# HELP node_load1 1m load average.
# TYPE node_load1 gauge
node_load1 0.21
...
```

| Status | Meaning                                                                                   |
|--------|-------------------------------------------------------------------------------------------|
| `200`  | The exporter's metrics.                                                                   |
| `403`  | The caller is not logged in or lacks `exporters.get`.                                     |
| `404`  | No exporter with that name is configured.                                                 |
| `502`  | The exporter did not answer, answered with an error or sent something that is not text.   |
| `503`  | The `PrometheusExporters` module is not loaded.                                           |

From the agent itself, `nscp exporters list` shows what is configured and
`nscp exporters scrape --name node` fetches one exporter without the web
server.

---

## Step 5 — Configure Prometheus

One job per exporter, on the same port and with the same credentials as the
agent's own metrics:

```yaml
scrape_configs:
  - job_name: node
    scheme: https
    metrics_path: /api/v2/exporters/node/metrics
    basic_auth:
      username: prometheus
      password: <strong-random-password>
    tls_config:
      ca_file: /etc/prometheus/nsclient-ca.pem
    static_configs:
      - targets: ["server01.example.com:8443"]
```

The exposition is always text (the Prometheus text format or OpenMetrics). A
scrape that prefers the protobuf exposition, as Prometheus does with native
histograms enabled, is answered in the best text format it also accepts.

---

## Step 6 — Monitor the Exporters

[`check_exporter`](../reference/client/PrometheusExporters.md#check_exporter)
tells a monitoring server whether the exporters answer:

```commandline
$ check_exporter
OK: node: 1412 lines in 18 ms|'node scrape_time'=18ms;5000
```

It is **CRITICAL** when an exporter does not answer and **WARNING** when the
answer takes more than five seconds. The check reads the
exporter the way a scraper would; to watch the service behind it, add
`check_service` or `check_process`.

---

## Troubleshooting

| Symptom                                                    | Where to look                                                                                |
|------------------------------------------------------------|----------------------------------------------------------------------------------------------|
| `502 Exporter 'node' could not be read`                    | `check_exporter` says why. Is the exporter running? Does the `url` match its listen address? |
| `403` for the scrape user                                  | The role lacks `exporters.get` (an upgraded configuration keeps its old role strings).       |
| The exporter is reachable from other hosts on its own port | It does not bind loopback. Start it with `--web.listen-address=127.0.0.1:<port>`.            |
