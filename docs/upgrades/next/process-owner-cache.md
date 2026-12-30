---
icon: "⏱️"
modules: [CheckSystem, CheckMKServer]
action: none
---
**Windows: a process owner that could not be looked up is tried again.**
Nothing to do. `check_process` with `resolve-owner=true` or `fetch-only`, and
the Checkmk `ps` section, look up the account name of each process owner. When
that failed, for instance because a domain controller did not answer, the owner
stayed blank (the SID in the Checkmk section) until the agent restarted. It is
now looked up again after five minutes. Each name is also looked up once for the
whole agent instead of once by every thread that runs checks, so slow lookups
on a domain happen less often. `resolve-owner` is still off by default.
