---
icon: "🔧"
modules: [core]
action: none
---
**The queries list filters by module category.** Nothing to do. The web UI's
*Queries* page offers the same row of groups as the *Modules* page (Checks,
Databases, Containers & VMs, Clients, Scripts, ..., Other), built from the
category of the module each query or alias comes from, with the number of
checks in each. Pick one or more to list only those; the text filter narrows
within them and the choice is kept in the address. A query from a module that
declares no category is listed under *Other*.

The groups are read off the module list, so a role that may list queries but
not modules sees the page as before, without the groups.
