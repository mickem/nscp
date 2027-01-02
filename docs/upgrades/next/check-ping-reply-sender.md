---
icon: "📡"
modules: [CheckNet]
action: none
---
**`check_ping` no longer takes another host's reply for its own.** Nothing to
do. When several `nscp` processes pinged at the same time - the service and a
command line, or several command lines - a host that was down could be
reported with 0% loss: every process numbered its echoes from the same start,
and a reply was matched on that number alone, so a reply from a live host that
another process had pinged was accepted. A reply now has to come from the
address that was pinged, and each process starts its numbering somewhere
different. A single agent was not affected, nor was one command checking a
live and a dead host together.

`check_ping` also accepts an IPv6 address such as `host=::1` without
`address-family=ipv6` on a machine that has no IPv6 route; it used to answer
that the address could not be resolved.
