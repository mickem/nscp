---
title: "A wildcard in allowed files let a check list the tree beneath a directory it matched"
fixed_in: 0.29.0
severity: "Low"
modules: [CheckDisk, CheckSecurity]
action: conditional
---
With `file access = allowed`, the checks that list a directory hold only the
path the caller names against `allowed files` and rely on everything they then
find being beneath a root which passed. That is what a directory entry means,
but not what a wildcard entry means: `*` and `?` do not cross a path separator,
so `/srv/*` accepts `/srv/app` and does not accept `/srv/app/conf/key.pem`.

`check_files` and `check_largest_files` nevertheless scanned such a directory
once its name had matched, and returned the names, sizes and timestamps (and,
for `check_files`, checksums) of everything beneath it. A caller allowed to
pass arguments could therefore describe more of the file system than the list
allowed. `check_file_security`, whose `max-depth` walk is new in this release,
is gated the same way and never shipped with the gap.

A directory accepted only through a wildcard that does not cover its contents
is now refused when a check would look inside it. An entry ending in `**`
covers the subtree, as documented, and keeps working; so do directory entries
and wildcard entries that match files. Hosts with `file access` left at `any`
or set to `predefined`, and allow lists without wildcards, were never affected.

**What to do:** if `allowed files` in `[/settings/disk]` holds a wildcard entry
that is meant to allow whole directories, rewrite it as the directory or end
it in `**`; otherwise such checks now answer UNKNOWN with
`Refusing to look inside ...`. See
[Restricting what a check may read](../concepts/check-access.md).
