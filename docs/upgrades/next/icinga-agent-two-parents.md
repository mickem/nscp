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
`IcingaAgent:<second parent endpoint>` rule beside it. `nscp icinga-agent import`
reads the agent's parent zone from the `Zone` objects in `zones.conf` and,
when it has two endpoints, writes both; a second one without a `host` is left
out with a note (new options: `--second-parent-endpoint`,
`--second-parent-host`, `--second-parent-port`, `--single-parent`). A
`zones.conf` with several endpoints and no zones is still refused, so a
satellite and the master listed beside it are never paired. With trust on
first use and no pin, the `ticket` now goes to both parent addresses on the
first connection. Pin both parents or neither: while one parent is pinned
and the agent has no CA yet, it does not trust the other on first use, since
a CA taken from that parent unverified would verify both and undo the pin.
Setups with one parent are unaffected.
