---
icon: "📦 🐛"
modules: [packaging]
action: conditional
---
**Repair, Change and Remove work in the Windows installer's wizard, and Repair no longer empties the agent's files.** Repair opened every file in the agent's shared folder as a settings file and wrote it back empty. Remove refused to uninstall on a machine without the Visual C++ runtime, and Change stopped with an error. All three are reached by running the same MSI again, or with **Change** in the list of installed apps. Silent repair and uninstall (`msiexec /f`, `msiexec /x`) were not affected.

If a host was repaired with the wizard, look for files of 3 bytes, or a few lines without their contents, and restore them from a backup:

* With the modern layout the wizard reported success. Check `%ProgramData%\NSClient++`: certificates and private keys under `security`, your own scripts and the agent's stored data may be gone.
* A host enrolled with a fleet server stops syncing with either layout, because the repair damages its identity (`security\agent-state.json`). The agent's log says the state file is corrupt, while the fleet server may go on showing the host as in sync. Enroll the host again.
* With the legacy layout the service failed to start, and Windows put the program files back when the wizard was cancelled. Scripts you had added or edited, and other files the installer does not own, stayed empty.

`nsclient.ini` kept its settings in both cases.

A folder named under `[/includes]` is now read without the binary files in it: a program or a database there is skipped with a warning, where it used to be opened, and rewritten on save, as a settings file.
