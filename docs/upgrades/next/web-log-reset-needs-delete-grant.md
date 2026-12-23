---
icon: "🧹 🔒"
modules: [WEBServer]
action: conditional
---
**WEB: resetting the log status needs the `logs.delete` grant.**
`DELETE /api/v2/logs/status`, which `Clear log` in the web UI uses, empties the
in-memory log for everyone but only asked for `logs.list`. It now asks for
`logs.delete`, as `DELETE /api/v2/logs` always has. See the
[security notice](../security/notices.md#web-reading-the-log-was-enough-to-clear-it).

**If you have a custom role with `logs.list` whose users should clear the log**,
add `logs.delete` to it in `[/settings/WEB/server/roles]`. Of the built-in roles
only `full` has `logs.list`, and it can still clear the log.

Paging in the log API is fixed too. With `level` set, and on
`/api/v2/logs/since`, every page after the first repeated the last entry of the
page before it. The `rel="last"` link pointed at an empty page when the entries
filled the last page exactly. The links from `/api/v2/logs/since` led to
`/api/v2/logs`, which ignores `since`.
