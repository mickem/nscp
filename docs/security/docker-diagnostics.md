---
title: "The docker.containers diagnostics table reports container names, images and states"
fixed_in: next
severity: "Low"
modules: [CheckDocker]
action: conditional
---
CheckDocker gained a diagnostics table, `docker.containers`, produced when
`containers = true` is set under `[/settings/docker/diagnostics]` and the
core's `capture diagnostics` is on. Like the other
[diagnostics tables](notices.md#diagnostics-tables-expose-processes-services-and-log-messages-over-rest-and-with-failure-context),
it reaches readers three ways: live on `GET /api/v2/diagnostics` under the
`diagnostics.list` grant, with a failed check on
`GET /api/v2/failures/<index>/context` under `failures.list`, and to an
enrolled fleet server in a failure-context report, when that server asks for
them.

What leaves the host is new for this module:

* the **names and images of every container** the daemon knows, stopped ones
  included - a view of what the host runs, which the `docker.containers` fact
  set also carries but only when that is turned on;
* each container's **state and the daemon's status line**, its restart count,
  its last exit code and whether the kernel killed it for its memory, and
  when it last started.

What does not: a container's command line, its environment, its mounts, its
labels and its ports. The table is read from the daemon's listing and inspect
only, never from inside a container.

The reader runs on a thread of the module's own, every `containers interval`
(at least `10s`), against the configured local socket or named pipe only - the
same endpoint rule the checks are held to - with one listing and at most 100
inspects per round, so a host running many containers costs a bounded number
of requests.

**What to do:** nothing unless you want the table; it is off by default. Turn
it on only where the readers of the failed-check log, the live diagnostics
routes and the fleet server may see what the host runs. A custom role needs
`diagnostics.list` to read the live table, as for every other section.
