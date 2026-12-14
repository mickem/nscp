---
icon: "🧪"
modules: [IcingaAgent]
action: conditional
---
**`IcingaAgent` connects to both parents of an HA zone.** An agent whose
parent zone has two endpoints - two masters, or two satellites - can now
migrate: set `second parent host` and `second parent endpoint` (and, to pin it
before the agent holds the Icinga CA, `second parent fingerprint`) under
`/settings/Icinga/agent`, and the agent keeps a connection to each, as the
Icinga 2 agent does. Each parent runs its own share of the zone's checks, so
both connections are needed. Checks run as the parent that sent them: with the
permission policy on, a rule for `IcingaAgent` alone covers both parents, while
one for `IcingaAgent:<parent endpoint>` covers only the first, so add an
`IcingaAgent:<second parent endpoint>` rule beside it. `nscp icinga-agent import` no longer refuses a
`zones.conf` with two parent endpoints: it writes both, and with
`--parent-endpoint` the other endpoint of the two becomes the second parent
(new options: `--second-parent-endpoint`, `--second-parent-host`,
`--second-parent-port`); only more than two parents are refused. With trust on
first use and no pin, the `ticket` now goes to both parent addresses on the
first connection. Setups with one parent are unaffected.
