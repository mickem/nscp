---
title: "check_file_security: describes any path the agent can reach, and with max-depth lists directories"
fixed_in: 0.29.0
severity: "Low"
modules: [CheckSecurity]
action: conditional
---
`check_file_security` used to answer "not supported on this platform" everywhere
but Windows. It now has a Unix data source, and on every platform it gained
file metadata and the `max-depth` option. Together these change what a caller
who may run the check, and choose its arguments, can learn about the host:

- **Any path, on Unix too.** For a path the caller names the check returns the
  owner, the group, the mode bits, the POSIX ACL, the size and the three
  timestamps - whatever `stat(2)` gives the agent account. It never returns
  file contents, and it reports `Permission denied` rather than a verdict for
  a path behind a directory the agent may not search.
- **Directory listings.** With `max-depth` the check also inspects what is
  inside a directory, so the names of the entries in a tree are part of the
  answer, each with the metadata above. Symbolic links inside the tree are not
  followed.
- **A bound on the walk.** One call inspects at most 10000 paths, counting the
  ones named and the ones a walk finds. A larger tree is refused with an
  UNKNOWN instead of being cut short, so `path=/ max-depth=99` neither walks
  the file system nor returns a partial listing that reads as a verdict. The
  limit is fixed rather than an option: an argument the caller sets would bound
  nothing.
- **A path allow list of its own.** `CheckSecurity` gained `file access` and
  `allowed files` in `[/settings/security]`, with the same three modes as the
  disk checks (`any`, `allowed`, `predefined`). The default is `any`. The
  setting is separate from `file access` in `[/settings/disk]`: a host that
  restricts the disk checks to a set of directories is **not** restricted
  here until this one is set as well. In a restricted mode `service=` is held
  against the list too, and `check_certificate` is not covered.

Who can reach this is whoever can run a check with arguments of their own: a
REST user whose role grants the command, or an NRPE peer when
`allow arguments` is on. A check defined in the configuration with fixed
arguments exposes only the paths it names.

**What to do:** nothing if only trusted callers can pass arguments. Where that
is not so - and in particular where you already set `file access` for the disk
checks - set `file access = allowed` (or `predefined`) in
`[/settings/security]` and list the paths you audit; see
[Restricting what a check may read](../concepts/check-access.md#check_file_security).
Not granting `check_file_security` to roles that should not describe the file
system (see [Permissions](../concepts/permissions.md)) and keeping NRPE
`allow arguments` off work as well. Running the agent as an unprivileged account, as
the Linux packages do, limits the answer to what that account can reach.
