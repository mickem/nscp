---
icon: "🔒"
modules: [CheckDisk, CheckSecurity]
action: conditional
---
**A wildcard in `allowed files` no longer lets a check list what is inside a directory it matches.** Only if `file access = allowed` and `allowed files` holds a wildcard entry that matches a *directory*. `check_files`, `check_largest_files` and a `max-depth` walk in `check_file_security` hold the path the caller names against the list and then list what is beneath it. With an entry such as `/srv/*` the path `/srv/app` passed — and its whole subtree was listed, although `*` does not cross a separator and nothing inside `/srv/app` is on the list. Such a call is now refused with `Refusing to look inside '/srv/app': ...`.

If you meant the subtree, say so: allow the directory (`/srv/app`, or `/srv`), or end the wildcard in `**` (`/srv/**`). Entries that name a directory without a wildcard, entries ending in `**`, and wildcard entries that match files (`D:/data/incoming/*.csv`) behave as before. See the [security notice](../security/notices.md#a-wildcard-in-allowed-files-let-a-check-list-the-tree-beneath-a-directory-it-matched).
