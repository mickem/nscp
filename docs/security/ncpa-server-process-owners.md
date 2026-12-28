---
title: "NCPA server: process checks list process owners"
fixed_in: next
severity: "Low (requires the NCPA token and an allowed address)"
modules: [NCPAServer]
action: conditional
---
A `processes` check on the experimental `NCPAServer` module used to answer
with a count. It now has the list a real NCPA agent prints below it: the id,
name, **owner**, memory and CPU use of each process counted. That text is
stored and shown by the monitoring server, so it reaches everyone who can see
the service there and not only the holder of the token.

- On Windows a walk of `processes/` now also has the user each process runs as
  and its **full command line**, as it already had on Linux and macOS. A
  command line can hold what was passed on it, a password for one. A check
  never shows a path or a command line.
- The new `cmd=` filter tells a token holder whether a command line contains
  a text. The same caller can already read the command lines in a walk.
- A process name is chosen by whoever starts the process. In a check's list a
  `|` in it is written `/` and a control character as a space, so it cannot
  add a line or a perfdata value of its own. A name that holds the ASCII
  record and unit separators can still add a process that does not exist to
  the list and its totals. The count and the status are `check_process`'s own
  and are not affected.

**What to do:** nothing if your monitoring server's users may see which
accounts run what. Otherwise add `short_output=1` to the `processes` checks,
which leaves the list out and keeps the totals, and do not give the NCPA token
to a poller that must not read the owners and command lines.
