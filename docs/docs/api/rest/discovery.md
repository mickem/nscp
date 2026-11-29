# Discovery

Discovery answers named questions about this host, called **probes**: which
performance counters there are, and - as more modules gain probes - which
databases a saved login can see or which scripts sit under the script root.
A probe is asked, runs, answers, and nothing is kept. It is what the web UI's
pickers are filled from.

Discovery is not [facts](facts.md). Facts are an inventory an operator turns
on, set by set, that the core collects on a schedule, stores and can send to a
fleet server. A probe has no setting that turns it on and no schedule, and its
answer is never written to the fact document, a state report or a fleet
upload. The two share the record shape - a list of objects, each with an `id` -
and nothing else.

* [List the probes](#list-the-probes)
* [Run a probe](#run-a-probe)
* [Probes](#probes)

Both endpoints need the `discovery.run` privilege, which only the built-in
`full` role (`*`) holds. `facts.get` does not imply it, and no wildcard short
of `*` covers it, so a role made for inventory readers or monitoring servers
gains nothing. Discovery is reachable over REST and the `nscp test` console
only: NRPE, NSCA and the other check transports cannot run a probe, because a
probe is not a query.

## List the probes

The probes the loaded modules answer now. A module that is not loaded answers
nothing, so its probes are not listed.

| Key       | Value             |
|-----------|-------------------|
| Verb      | GET               |
| Address   | /api/v2/discovery |
| Privilege | discovery.run     |

### Request

```
GET /api/v2/discovery
```

### Response

```json
[
  {
    "name": "pdh.counters",
    "kind": "detail",
    "description": "The performance (PDH) counters on this host, for the counter picker",
    "module": "CheckSystem",
    "url": "https://localhost:8443/api/v2/discovery/pdh.counters"
  }
]
```

| Field         | Meaning                                                                                                  |
|---------------|----------------------------------------------------------------------------------------------------------|
| `name`        | The probe, dotted and lower case.                                                                        |
| `kind`        | `presence` (what is installed and running on the host) or `detail` (what a loaded module sees).         |
| `description` | What the probe answers, from the module's `module.json`.                                                 |
| `module`      | The module that answers it.                                                                              |
| `url`         | Where to `POST` to run it.                                                                               |

### Example

```
curl -s -k -u admin https://localhost:8443/api/v2/discovery | python -m json.tool
```

## Run a probe

Runs one probe now and returns what it found. A probe takes no arguments: what
it reads is decided by the module's saved settings, never by the caller, so a
probe cannot be pointed at a host, a path or a login of the caller's choosing.
A body or query string on the request is ignored.

| Key       | Value                       |
|-----------|-----------------------------|
| Verb      | POST                        |
| Address   | /api/v2/discovery/`<probe>` |
| Privilege | discovery.run               |

### Request

```
POST /api/v2/discovery/pdh.counters
```

### Response

```json
{
  "probe": "pdh.counters",
  "module": "CheckSystem",
  "records": [
    { "id": "\\Memory\\Available Bytes", "object": "Memory", "counter": "Available Bytes" },
    { "id": "\\Processor\\% Processor Time", "object": "Processor", "counter": "% Processor Time" }
  ]
}
```

Every record has an `id`, which is what the rest of the agent calls the thing
(here, the counter path a `check_pdh` takes). A `warning` field appears when
the probe answered but had to drop something, such as a record without an id.

| Status | When                                                                                                      |
|--------|-----------------------------------------------------------------------------------------------------------|
| 200    | The probe answered.                                                                                       |
| 403    | The caller lacks `discovery.run`.                                                                          |
| 404    | No loaded module answers a probe of that name.                                                            |
| 429    | The same probe is already running for another caller. One run of each probe at a time; try again shortly. |
| 500    | The probe failed; the body says why.                                                                      |

### Example

```
curl -s -k -u admin -X POST https://localhost:8443/api/v2/discovery/pdh.counters | python -m json.tool
```

## Probes

| Probe          | Kind   | Module                | Answers                                                         |
|----------------|--------|-----------------------|-----------------------------------------------------------------|
| `pdh.counters` | detail | CheckSystem (Windows) | Every counter of every PDH object, as `\object\counter`, without instances |

`pdh.counters` is slow the first time: the first listing after the agent
starts can take 30 seconds or more, because Windows loads every performance
counter provider on the first enumeration in a process. Later listings are
quicker. A client calling it should allow for that in its HTTP timeout, and a
second call made while the first is still running gets `429`.

The same probes are reachable from the `nscp test` console: `discover` lists
them and `discover <probe>` runs one.
