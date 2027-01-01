---
icon: "🔧 🔒"
modules: [WEBServer, core, packaging]
action: conditional
---
**A save the agent may not write is staged for an administrator on Linux and
macOS.** Where `nsclient.ini` is read-only to the service account - the
packaged default - a *Save* in the web UI now writes the whole configuration,
with the changes in it, to `/var/lib/nsclient/nsclient.ini.pending`, and `sudo
nscp settings --apply-pending` installs it: it lists the keys it changes (names
only, `--dry-run` to only list), keeps the owner and mode of `nsclient.ini`,
and refuses when that file is no longer the one the staged configuration was
built on (`--force` overrides). `sudo nscp settings --discard-pending` removes
a staged configuration nobody is going to install. **A script that calls `POST
/api/v2/settings/command` with `save` on such a host now gets `409` with
`"status": "read-only"` where it got `500`**, and `GET /api/v2/settings/status`
reports a staged configuration as `pending`. The same goes for anything else
that saves through the running agent - a module, a Lua or Python script calling
`settings.save()`: the save is staged and reported as an error, where it used
to fail with an I/O error. A change to a key that an included file defines is
saved in that file when the agent may write it. Windows is unaffected: nothing
is staged there. See
[Saving configuration from the web UI](installing.md#saving-configuration-from-the-web-ui)
and the
[security notice](../security/notices.md#letting-the-service-account-write-nsclientini-is-an-explicit-choice-on-unix).
