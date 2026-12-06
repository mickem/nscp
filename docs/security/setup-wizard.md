---
title: "Setup wizard: check proposals are admin-only probes, and nothing is written unseen"
fixed_in: next
severity: "Informational"
modules: [core, CheckSystem, CheckDisk, WEBServer]
action: none
---
`nscp setup` reads more about a host than any single check and writes
configuration, so both halves were kept to what an administrator could
already do:

- **The proposals are discovery probes.** `system.checks` and `disk.checks`
  tell their caller which volumes the host has, with file system and size,
  and how many services its service manager knows. Over REST they sit behind
  `discovery.run`, which only the built-in `full` role holds, like the
  [other probes](#discovery-a-new-admin-only-api-that-tells-its-caller-what-is-on-the-host).
  They take no arguments, keep nothing and are not reachable over NRPE, NSCA
  or the other check transports.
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
