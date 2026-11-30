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

**Modules and checks have icons, and checks have tags.** Nothing to do. The
*Modules* page shows an icon per module (its own, or its category's), and
whether the module is loaded moves to the end of the row. The *Queries* page
shows an icon per check and a *Tags* column - CPU, Memory, Disk, Files,
Network, Security, Database and so on - with a second row of chips to list
only the checks carrying a tag. Clicking a tag in a row picks it, and the
text filter matches tags too, so typing `hardware` finds `check_temperature`.

An alias is filed with the command it stands for: `alias_disk` (*Alias for:
check_drivesize*) is a Disk check under *Checks*, not a script, and an alias
for a wrapper such as `filter_perf ... command=check_process` follows the
command wrapped.

Icons and tags are the web UI's own knowledge of the checks that ship with
the agent; nothing in the REST API changes. A check from a script or an
out-of-tree module has no tags and takes its module's icon.
