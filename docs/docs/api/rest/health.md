# System health

!!! note "Experimental"
    System health is new, and its fields, settings and events may still change.

The agent keeps the current state of every check that passes through it, and
the worst of them is the status of the system: *is anything on this host
failing right now, and what?*

* [Overall status and failing checks](#overall-status-and-failing-checks) — `GET /api/v2/health`

The web UI shows the same as the **System health** card on the dashboard.

The [failed-check log](failures.md) is history: it lists what has failed and
never sees an OK result. Here every result counts. A check that fails is
listed until it passes again, and the system is *degraded* until no check is
failing.

System health is on by default and lives in memory: it starts empty when the
service starts, and each check counts from its first result.

## What counts as a check

| Result | Check it belongs to |
|--------|---------------------|
| **Asked for** over REST, NRPE, `check_nt`, check_mk or the prompt | The command *and* its arguments. `check_drivesize drive=C:` and `check_drivesize drive=D:` are two checks, and so are two calls that only differ in a threshold: when `check_cpu` with a low limit fails, `check_cpu` with a higher one that passes does not clear it. |
| **Scheduled** | The alias of the schedule. It counts once although it is both run and submitted, and it counts whatever the schedule's `report` leaves out. |
| **Submitted** by a real-time filter, a script or another module | The alias, or the command when there is none. |

These do not count:

* A check that another check runs, through `check_multi`, `check_timeout` or
  an alias. The outer check is the one with the result.
* A query a caller was not allowed to run, and a request for a command's help.
* A submitted result that names another host as its source, such as one the
  agent relays. A `source id` that is not this host's name therefore makes a
  submission count as another machine's. `localhost`, and the short or fully
  qualified form of the host's own name, are this host.

The web UI and the REST API run checks like any other caller. A check somebody
tried once in the console counts until it is [removed](#configuration).

The statuses rank OK, WARNING, UNKNOWN, CRITICAL: an UNKNOWN is worse than a
WARNING, since nobody knows what the check would have said.

## Configuration

System health is configured under `/settings/core/health`. Every key takes
effect on a settings reload, which keeps what is tracked.

```ini
[/settings/core/health]
; Keep the current state of every check.
enabled = true
; A check that has not reported for this long is taken to be removed.
; 0 never removes a check.
remove after = 60m
; Results in a row before a new status counts.
confirm = 1
; How many checks to track (1-10000).
max entries = 1000
```

**`remove after`** has to be longer than the longest time between two runs of
a check. A failing check that runs every two hours would otherwise be dropped
an hour after it failed, and the system reported as restored. A plain number is
in seconds.

**`confirm`** keeps a flapping check from changing the overall status: with
`confirm = 3` a check has to say the same thing three times in a row. A new
check with fewer results is *pending* and does not count. A check that
alternates between problems (WARNING, CRITICAL, WARNING) counts as failing
after that many problems in a row.

When **`max entries`** is reached, a new check replaces the one heard from
longest ago that is not failing. A failing check is only ever replaced by
another failing one. `dropped` counts them.

## Events

A change of the overall status is sent as an event, within a few seconds:

| Event | Sent when |
|-------|-----------|
| `health:degraded` | The status leaves OK, or changes from one problem to another. |
| `health:restored` | The status is OK again. |

A second check failing with the same status is not a new event. Events are
read at `/api/v2/events` and by any module or
[script](../../extending/python.md) that subscribes to them. The data is:

| Key | Value |
|-----|-------|
| `status`, `previous_status` | `OK`, `WARNING`, `CRITICAL` or `UNKNOWN` |
| `message` | One sentence: `System is degraded: CRITICAL, 1 of 12 checks failing: disk (CRITICAL)` |
| `reason` | `result` when a check reported, `removed` when a silent one was dropped, `disabled` when tracking was switched off while a check was failing |
| `check` | The check that changed the status |
| `failing` | The failing checks, worst first: `disk (CRITICAL), cpu (WARNING)`. At most 20 are named. |
| `failing_count`, `total_count` | How many checks are failing, and tracked |
| `timestamp` | When it changed, in seconds since 1970 |
| `previous_duration` | How many seconds the previous status lasted |
| `revision` | The `revision` below, at the time |

The same sentence is written to the agent's log at `info`.

## Overall status and failing checks

| Key       | Value           |
|-----------|-----------------|
| Verb      | GET             |
| Address   | `/api/v2/health` |
| Privilege | health.get      |

| Parameter | Description |
|-----------|-------------|
| `all`     | `true` lists every check, not only the failing ones. Default `false`. |

The privilege is not part of any built-in role but `full`. The answer is
`200` whatever the status is.

### Example

```bash
curl -s -k -u admin:password 'https://localhost:8443/api/v2/health'
```

```json
{
  "enabled": true,
  "state": "degraded",
  "status": 2,
  "result": "CRITICAL",
  "since": 1760000000,
  "duration": 310,
  "revision": 14,
  "counts": {
    "total": 12,
    "ok": 11,
    "warning": 0,
    "critical": 1,
    "unknown": 0,
    "pending": 0
  },
  "remove_after": 3600,
  "max_entries": 1000,
  "confirm": 1,
  "dropped": 0,
  "checks": [
    {
      "id": 3,
      "name": "data-disk",
      "command": "check_drivesize",
      "kind": "active",
      "status": 2,
      "result": "CRITICAL",
      "confirmed": true,
      "previous_result": "OK",
      "since": 1760000000,
      "duration": 310,
      "last_seen": 1760000300,
      "age": 10,
      "message": "CRITICAL D: 97% used",
      "subject": "Scheduler",
      "arguments": ["drive=D:", "critical=used > 95%"]
    }
  ]
}
```

| Key | Description |
|-----|-------------|
| `state` | `ok`, `degraded`, or `disabled` when health is switched off or the core predates it. A disabled one has the status UNKNOWN (3), never OK. |
| `status`, `result` | The overall status, as the Nagios number and the word |
| `since`, `duration` | When the overall status last changed, and how many seconds ago |
| `revision` | Moves when a check changes status, appears or is removed, never because one reported the same again. It starts over when the service restarts. |
| `counts` | How many checks have each status. `pending` ones do not count yet. |
| `remove_after`, `max_entries`, `confirm` | The configuration, `remove_after` in seconds |
| `dropped` | How many checks have been pushed out, or turned away, by `max entries` |
| `checks` | The failing checks, worst first; with `all=true` every check |

Each check has:

| Key | Description |
|-----|-------------|
| `id` | A number that stays with the check for as long as it is tracked |
| `name`, `command` | The alias of a scheduled or submitted check, else the command; and the command |
| `kind` | `active` (asked for or scheduled) or `passive` (submitted) |
| `status`, `result` | The status that counts |
| `confirmed` | `false` while a new check is pending |
| `previous_result` | The status before this one, `null` when it has not changed |
| `since`, `duration` | When the check entered its status, and how many seconds ago |
| `last_seen`, `age` | When it last reported, and how many seconds ago |
| `message` | The first line of the latest output with this status, at most 512 characters |
| `subject` | Who asked for it last. Empty for a submitted result. |
| `arguments` | The options that describe the check, see below |

**Arguments** are never shown in full, since they can carry credentials. Only
the options the failed-check log keeps under
[`record arguments = safe`](failures.md#what-is-stored) are listed, whatever
that setting is; with `record arguments = none` there are none here either.
Two checks can therefore look alike and differ in an option that is not shown.
A `password=` or `token=` pair in the message is redacted.
