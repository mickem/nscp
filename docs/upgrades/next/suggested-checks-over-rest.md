---
icon: "🔎"
modules: [WEBServer]
action: none
---
**The web UI suggests checks as well as modules.** Nothing to do. The
*Suggestions* page now has two tabs, *Modules* and *Checks*, with a *Next*
button from one to the other. *Checks* lists what
`nscp discovery --suggest-checks` prints: a check for each service, volume or
scheduled task it recognises, with the reason, then the checks every host
could have. A check can be run from the page, and *Add check* stores it as an
alias under `[/settings/check helpers/alias]`, loading CheckHelpers and the
check's module when they are not loaded. Behind it is a new endpoint,
`GET /api/v2/discovery/checks`, which writes nothing and needs `discovery.run`
like the rest of the discovery API: only the built-in `full` role holds it, and
what it answers is worked out from probes the same grant already reads. See
[Discovery](../api/rest/discovery.md#proposed-checks).
