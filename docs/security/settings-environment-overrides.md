---
title: "Settings can be overridden from the agent's environment"
fixed_in: next
severity: "Informational"
modules: [core, WEBServer]
action: conditional
---
This release lets a key under `/settings` take its value from an environment
variable of the agent (`NSCP_SETTINGS_<PATH>_<KEY>`; see
[Overriding a setting from the environment](../concepts/settings.md#overriding-a-setting-from-the-environment)).
That is a second way into the agent's configuration, so this is what it can
and cannot do:

- **Whoever sets the agent's environment configures the agent.** A variable
  can turn on `allow arguments`, replace a password and change which hosts may
  connect. It cannot enable a module, define a script or add an include:
  `/modules`, `/includes`, `/paths` and `/attachments` are not overridable, and
  a variable cannot add an entry to a section that is read by listing it. It
  can change the `command` of a script the configuration already defines.
- **The variables are read by the agent only.** `nscp` reads them at startup -
  the service, `nscp test` and the one-shot commands alike. The Windows
  installer ignores them: it reads the configuration in order to write it
  back, and a machine-wide variable set for the service is in the installing
  user's environment too.
- **A value is never written to the settings store**, by a save, by
  `--add-defaults`, `--update` or a migration, whether the key lives in the
  main file or in an included one, and never logged: the agent logs the names
  of the variables it took, at `debug` level. The web server does not seed its
  `admin` user row from a password that comes from a variable, which would
  have stored a hash of it.
- **The variables are removed from the agent's environment at startup**, so an
  external script, and anything else the agent starts, does not inherit a
  password handed over this way. A script module running inside the agent
  (Python, Lua) could read the settings before and still can.
- **Reading is unchanged.** Over REST an overridden key is redacted on the
  same terms as one read from the file; the name of the variable is reported
  (`overridden_by`) to a caller holding `settings.get`. A caller holding
  `settings.put` cannot change an overridden key: the write is refused, and
  with it every other change of the same request.

**What to do:** nothing if you do not use it. If you do, protect the place the
variables are set - the unit file or drop-in, the `EnvironmentFile`, the
container definition, the machine-wide environment on Windows - the way you
protect `nsclient.ini`: writable by administrators only, and not readable by
other users when it holds a secret. On Linux the environment a process was
started with stays readable by root and by the account the agent runs as
(`/proc/<pid>/environ`) for as long as it runs.
