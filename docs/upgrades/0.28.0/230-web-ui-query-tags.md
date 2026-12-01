---
icon: "🔧"
modules: [core]
action: none
---
**Modules and checks have icons, and the queries list filters by tag.**
Nothing to do. The web UI's *Modules* page shows an icon per module (its own,
or its category's), and whether the module is loaded moves to the end of the
row. The *Checks* page (see below) shows an icon per check and a *Tags* column - CPU,
Memory, Disk, Files, Network, Security, Database and so on - with a row of
chips, each with the number of checks carrying it, to list only those. Pick
one or more; the choice is kept in the address. Clicking a tag in a row picks
it, and the text filter matches tags too, so typing `hardware` finds
`check_temperature`.

An alias is filed with the command it stands for: `alias_disk` (*Alias for:
check_drivesize*) carries the Disk tag and icon, and an alias for a wrapper
such as `filter_perf ... command=check_process` follows the command wrapped.

Icons and tags are the web UI's own knowledge of the checks that ship with
the agent; nothing in the REST API changes. A check from a script or an
out-of-tree module has no tags and takes its module's icon.

**The web UI's *Queries* page is now *Checks*, and the menu is regrouped.**
Nothing to do. Only the label changes: the address is still `/queries`, so
bookmarks keep working, and the REST API and its `queries.*` grants are
untouched. The side menu now reads Dashboard | Modules, Checks, Metrics |
Facts, Diagnostics, Events, Failed checks | Discovery, Logs, Settings | About,
so *Settings* moves from under *Modules* to just above *About*.
