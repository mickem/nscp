---
icon: "📦 💥"
modules: [packaging]
action: conditional
---
**A Windows install fails when the configuration named on its command line cannot be loaded.** Only for installs that pass `CONFIGURATION_TYPE` or `IMPORT_CONFIG` to the MSI. If that configuration could not be loaded - most often an `https://` settings server whose certificate the machine does not trust - the install used to finish with exit code 0, a default local `nsclient.ini`, and none of the other options (`ALLOWED_HOSTS`, `CONF_NRPE`, ...) applied. It now fails with 1603 before any file is copied, and the log line starting with `The configuration given on the command line` says why. An `IMPORT_CONFIG` file that does not exist fails the same way. The interactive installer, given either option on its command line, stops on its configuration page with the reason and **Next** disabled, where it used to carry on with a local configuration.

What to check:

- Hosts installed this way by an earlier version may never have used the settings server. Their `boot.ini` then reads `1 = ini://${shared-path}/nsclient.ini` instead of the url.
- The configuration is loaded twice, the second time as `LocalSystem`, which is what the service runs as. A settings server that only the installing user can reach or verify (a CA in the user's own certificate store, a per-user proxy) now fails the install at that point and rolls it back, where it used to leave an agent that could not fetch its configuration.
- An upgrade is not affected when it names the configuration the host already uses, as a deployment that repeats `CONFIGURATION_TYPE=...` on every run does. Errors in that configuration - an unreachable settings server, an include that cannot be read - are logged and the upgrade leaves the configuration alone, as before. Naming a *different* configuration on an upgrade is a switch, and fails like a fresh install does when the new one cannot be loaded.
- A plain `http://` source fails the same way, with `a plain http:// source is refused` in the log: the agent does not fetch its configuration over http, so there is nothing to load. Use `https://`. A host that was installed with an `http://` url and still has it in `boot.ini` can be upgraded with the same command line, and keeps running on its cached configuration as before.
- For a certificate from a private CA, add the CA to the Windows ROOT store or pass `TLS_CA=<pem file>`. See [Verifying the settings server](installing.md#verifying-the-settings-server).

Two smaller fixes to the `CONF_*` options ride along, with nothing to do unless you relied on the old outcome: `CONF_CHECKS=enabled` now enables the check modules (it disabled them; only `1` worked), and `CONF_NRPE=enabled` now also applies the `NRPEMODE` transport-security preset, as `CONF_NRPE=1` always did. All `CONF_*` options take `1`/`enabled`/`true`/`yes`/`on` and `0`/`disabled`/`false`/`no`/`off`.
