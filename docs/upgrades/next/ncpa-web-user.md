---
icon: "🔧"
modules: [NCPAServer, WEBServer]
action: none
---
**`nscp ncpa install --web-user`: a REST API user that logs in with the NCPA token.** Nothing to do. A monitoring
server that polls the agent over NCPA already holds its token, so `nscp ncpa install --web-user <name>` adds a
`WEBServer` user whose password is that token, with a role that reads the agent's state and runs checks without
arguments; `--web-allow-changes` also lets it load, unload, enable and disable modules and save the settings.
`nscp ncpa token --set <token> --web-user <name>` moves the user along when the token is rotated. A new grant,
`settings.save`, allows `POST /api/v2/settings/command` with `save` only, so such a role can persist a module change
without `settings.put`. See the [NCPA scenario](../scenarios/ncpa.md#a-rest-api-user-that-logs-in-with-the-token).
