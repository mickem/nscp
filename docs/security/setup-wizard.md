---
title: "Setup wizard: the host is read through admin-only probes, and nothing is written unseen"
fixed_in: next
severity: "Informational"
modules: [core, CheckSystem, CheckDisk, CheckTaskSched, WEBServer]
action: none
---
`nscp setup` reads more about a host than any single check and writes
configuration, so both halves were kept to what an administrator could
already do:

- **The host is read through discovery probes.** The checks are worked out
  from what the presence probes report, and two are new: `host.volumes`
  (CheckDisk) tells its caller which volumes the host has, with device, file
  system, label and size, and `host.tasks` (CheckTaskSched) the scheduled
  tasks by path, with whether each is enabled or hidden - what the `storage`
  and `tasks` fact sets already hold, and no actions, arguments, accounts or
  run results. Over REST they sit behind `discovery.run`, which only the
  built-in `full` role holds, like the
  [other probes](#discovery-a-new-admin-only-api-that-tells-its-caller-what-is-on-the-host).
  They take no arguments, keep nothing and are not reachable over NRPE, NSCA
  or the other check transports.
- **The rules are the agent's, not the host's.** A proposed check is built
  from a fixed table of commands; the only things taken from the host are a
  service name, a drive and a task name, and one with a quote, a backslash
  or a control character in it is left out rather than written into an
  alias.
- **The wizard is a local command.** `nscp setup` runs as whoever starts it
  and writes the configuration file with that account's rights: it can change
  nothing `nscp settings` could not. There is no REST endpoint that applies a
  plan.
- **Nothing is written unseen.** The complete settings change is printed
  first. It is written with `--yes` or a "y" at the prompt and not otherwise;
  `--dry-run` wins over both.
- **Secrets are not echoed.** A password, key or token is shown as `***` in
  the plan, as text and as JSON, both the new value and the one it replaces,
  and is not echoed while it is typed at the prompt. A value given with
  `--set password=...` is still visible to other users of the host in the
  process list while the command runs: at a terminal, leave it out and type
  it at the prompt.
- **NRPE stays without arguments.** Checks are delivered to NRPE as aliases,
  which the server calls by name, so `allow arguments` is written as `false`
  on a host that had not allowed them. A host that already allows arguments
  keeps doing so, and the plan says that it does.
- **The Prometheus user can only scrape.** The web user the `prometheus`
  target adds holds the built-in `metrics` role, and its password is stored
  hashed like every other web password.

**What to do:** nothing. Read the plan before answering "y": it lists every
key the command is about to write, including the modules it enables.
