---
icon: "📁"
modules: [CheckDisk, CheckSecurity]
action: conditional
---
**`file=` and `path=` given together are now all checked.** Three checks take a path under two names, and naming some paths with one and some with the other silently dropped part of them: the check ran on what was left and reported it as the whole answer.

| Check | What was ignored |
|---|---|
| `check_files` | every `file=` when a `path=` was also given, and every `path=` and `file=` when `paths=a,b` was also given |
| `check_certificate` | every `file=` when a `path=` was also given |
| `check_file_security` | every `file=` when a `path=` was also given |

All of them now add up, in any order. Nothing changes for a command that uses one spelling throughout, which is what the documentation shows. A command that mixes them starts inspecting paths it used to skip, so it can turn WARNING, CRITICAL or UNKNOWN for a certificate, file or directory that was never looked at before — the result is the correct one, but check such commands before the upgrade rather than after. With `file access = allowed` in `[/settings/disk]`, `check_files` holds the roots it now scans against the allow list like any other.
