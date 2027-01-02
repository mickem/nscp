# PrometheusExporters

*Available on Linux only.*

!!! warning "Experimental"

    This module is experimental: it works, but its options, filter keywords
    and output may change in a future release. Please try it and report
    anything that does not behave the way you expect.

Serves the metrics of other Prometheus exporters (node_exporter, windows_exporter, ...) through the agent's web server, behind its TLS, users and allowed hosts. The exporters run as services of their own.

## Enable module

To enable this module and allow using the commands you need to add `PrometheusExporters = enabled` to the `[/modules]` section in nsclient.ini:

```
[/modules]
PrometheusExporters = enabled
```

## Queries

A quick reference for all available queries (check commands) in the PrometheusExporters module.

**List of commands:**

A list of all available queries (check commands)

| Command                                            | Description                                                 |
|----------------------------------------------------|-------------------------------------------------------------|
| [check_exporter](#check_exporter) *(experimental)* | Check that each exporter the agent fronts answers a scrape. |

### check_exporter

Check that each exporter the agent fronts answers a scrape.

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

**Jump to section:**

* [Sample Commands](#check_exporter_samples)
* [Data sources and privileges](#check_exporter_sources)
* [Command-line Arguments](#check_exporter_options)
* [Filter keywords](#check_exporter_filter_keys)


<a id="check_exporter_samples"></a>
#### Sample Commands

**Check every configured exporter: does it answer a scrape?**

```
check_exporter
OK: node: 2 lines in 1 ms|'node scrape_time'=1ms;5000
```

**An exporter that does not answer is CRITICAL:**

```
check_exporter
CRITICAL: blackbox: scrape failed: Failed to connect to 127.0.0.1:9115: Connection refused, node: 2 lines in 5 ms|'blackbox scrape_time'=0ms;5000 'node scrape_time'=5ms;5000
```

**One exporter, by name** (`exporter=` can be given more than once):

```
check_exporter exporter=node
OK: node: 2 lines in 1 ms|'node scrape_time'=1ms;5000
```

**Alert on a slow or an empty scrape:**

```
check_exporter exporter=node "warning=scrape_time > 500" "critical=lines < 1"
OK: node: 2 lines in 1 ms|'node lines'=2;;1 'node scrape_time'=1ms;500
```

**Show where an exporter is read from:**

```
check_exporter exporter=node "detail-syntax=${name} up=${up} lines=${lines} url=${url}"
OK: node up=1 lines=2 url=http://127.0.0.1:9100/metrics|'node scrape_time'=1ms;5000
```

**A name that is not configured is UNKNOWN:**

```
check_exporter exporter=nosuch
No exporter named 'nosuch' is configured
```



<a id="check_exporter_sources"></a>
#### Data sources and privileges

| Source                                                                    | Provides                                     | Privilege | Requires                                                                              | Notes  |
|---------------------------------------------------------------------------|----------------------------------------------|-----------|---------------------------------------------------------------------------------------|--------|
| HTTP `GET` of the exporter's `url` (`/settings/exporters/targets/<name>`) | up, lines, scrape_time, scrape_result, error | none      | The exporter itself, which is not part of NSClient++ and runs as a service of its own | note 1 |

1. Plain HTTP to the configured address, normally loopback. *Without it:* An exporter that does not answer, answers with an error or sends a body that is not text is `up = 0` and `scrape failed: ...`.

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_exporter_options"></a>
#### Command-line Arguments

<a id="check_exporter_exporter"></a>

        
| Option   | Default Value | Description                                                                           |
|----------|---------------|---------------------------------------------------------------------------------------|
| exporter |               | Only check the named exporter (repeatable). The default is every configured exporter. |




**Common options:**

These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


| Option                                                                                                         | Default Value               |
|----------------------------------------------------------------------------------------------------------------|-----------------------------|
| <a id="check_exporter_filter"></a>[filter](../common-options.md#filter)                                        |                             |
| <a id="check_exporter_warning"></a>[warning](../common-options.md#warning)                                     | scrape_time > 5000          |
| <a id="check_exporter_warn"></a>[warn](../common-options.md#warn)                                              |                             |
| <a id="check_exporter_critical"></a>[critical](../common-options.md#critical)                                  | up = 0                      |
| <a id="check_exporter_crit"></a>[crit](../common-options.md#crit)                                              |                             |
| <a id="check_exporter_ok"></a>[ok](../common-options.md#ok)                                                    |                             |
| <a id="check_exporter_debug"></a>[debug](../common-options.md#debug)                                           | false                       |
| <a id="check_exporter_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                       |
| <a id="check_exporter_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | unknown                     |
| <a id="check_exporter_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                             |
| <a id="check_exporter_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                       |
| <a id="check_exporter_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                           |
| <a id="check_exporter_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${list}          |
| <a id="check_exporter_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               |                             |
| <a id="check_exporter_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | No exporters are configured |
| <a id="check_exporter_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${name}: ${scrape_result}   |
| <a id="check_exporter_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${name}                     |
| <a id="check_exporter_show-query"></a>[show-query](../common-options.md#show-query)                            | false                       |
| <a id="check_exporter_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                             |
| <a id="check_exporter_c"></a>[c](../common-options.md#c)                                                       |                             |
| <a id="check_exporter_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                             |
| <a id="check_exporter_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                          |
| <a id="check_exporter_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                             |
| <a id="check_exporter_w"></a>[w](../common-options.md#w)                                                       |                             |


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_exporter_filter_keys"></a>
#### Filter keywords

| Option        | Description                                                                                                                                          |
|---------------|------------------------------------------------------------------------------------------------------------------------------------------------------|
| error         | Why the scrape failed, empty when it did not                                                                                                         |
| lines         | How many lines the scrape returned that are neither blank nor comments. The answer is not parsed: this says how much came back, not that it is valid |
| name          | The exporter's name: its name in the settings and in the URL it is served at                                                                         |
| scrape_result | The scrape in words: how many lines arrived in how long, or why it failed                                                                            |
| scrape_time   | How long the scrape took, in milliseconds                                                                                                            |
| up            | 1 when the exporter answered the scrape, 0 when it did not                                                                                           |
| url           | Where the agent reads the exporter's metrics                                                                                                         |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

## Configuration

| Path / Section                               | Description          |
|----------------------------------------------|----------------------|
| [/settings/exporters](#prometheus-exporters) | Prometheus exporters |
| [/settings/exporters/targets](#exporters)    | Exporters            |


### Prometheus exporters <a id="/settings/exporters"></a>

Exporters the agent serves through its web server, at /api/v2/exporters/<name>/metrics.



```ini
# Exporters the agent serves through its web server, at /api/v2/exporters/<name>/metrics.
[/settings/exporters]
```

### Exporters <a id="/settings/exporters/targets"></a>

One line per exporter, `<name> = <url>`, named as it appears in the URL: /api/v2/exporters/<name>/metrics. An exporter that needs a timeout of its own gets a section instead.


This is a section of objects. This means that you will create objects below this point by adding sections which all look the same.


**Keys:**


| Key         | Default Value | Description    |
|-------------|---------------|----------------|
| alias       |               | ALIAS          |
| is template | false         | IS TEMPLATE    |
| parent      | default       | PARENT         |
| timeout     | 10            | SCRAPE TIMEOUT |
| url         |               | METRICS URL    |


**Sample:**

```ini
# An example of a Exporters section
[/settings/exporters/targets/sample]
#alias=...
is template=false
parent=default
timeout=10
#url=...

```





