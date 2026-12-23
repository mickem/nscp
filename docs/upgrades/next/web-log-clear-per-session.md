---
icon: "🧹 🔒"
modules: [WEBServer]
action: conditional
---
**WEB: clearing the log only clears it for whoever asked.** `DELETE /api/v2/logs`,
`DELETE /api/v2/logs/status`, the legacy `/log/reset` and `Clear log` in the web
UI used to empty the agent's in-memory log, and its error count, for everyone.
They now hide what has been logged so far from the calling session only. The next
login sees the whole log again. A client that sends its password with every
request has no session, so there it applies to that user's password requests.
See [Delete](../api/rest/logs.md#delete) and the
[security notice](../security/notices.md#web-reading-the-log-was-enough-to-clear-it-for-everyone).

**If you have a script that clears the log on behalf of others**, it no longer
does: each user has to clear their own. The log does not need clearing to stay
small, since the agent only keeps the latest 1000 entries.

Paging in the log API is fixed too. With `level` set, and on
`/api/v2/logs/since`, every page after the first repeated the last entry of the
page before it. The `rel="last"` link pointed at an empty page when the entries
filled the last page exactly. The links from `/api/v2/logs/since` led to
`/api/v2/logs`, which ignores `since`.
