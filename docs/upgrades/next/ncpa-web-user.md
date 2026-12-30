---
icon: "🔧"
modules: [NCPAServer, WEBServer]
action: none
---
**`nscp ncpa install --web-user`: a REST API user that logs in with the NCPA token.** Nothing to do. A monitoring server
that polls the agent over NCPA already holds its token, so `nscp ncpa install --web-user <name>` adds a `WEBServer` user
whose password is that token, with a role that reads the agent's state and runs checks without arguments;
`--web-allow-changes` also lets it pass arguments, load, unload, enable and disable modules, save the settings and run
discovery. The install refuses a name that is already a web user or role of its own, the built-in ones included. It also
refuses an agent that loads `WEBServer` only under an alias, whose users are kept elsewhere. Where `WEBServer` was off
it also sets `disable admin user = true`, so the built-in `admin` does not come up with it, and names the web users that
were already configured, who can log in again. A web user whose password is the token follows it when `nscp ncpa token
--set <token>` or `nscp ncpa install --token <token>` replaces it. A new grant, `settings.save`, allows `POST
/api/v2/settings/command` with `save` only, so such a role can persist a module change without `settings.put`; it saves
the settings as a whole, other people's unsaved changes included. See the [NCPA
scenario](../scenarios/ncpa.md#a-rest-api-user-that-logs-in-with-the-token).
