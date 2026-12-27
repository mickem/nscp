---
icon: "📦 🐛"
modules: [packaging]
action: conditional
---
**Repair, Change and Remove work in the Windows installer's wizard.** Repair overwrote nearly every program file, `nscp.exe` included, with an empty one, and the service could not start afterwards. Change stopped with an error. Remove refused to uninstall on a machine without the Visual C++ runtime. All three are reached by running the same MSI again, or with **Change** in the list of installed apps. Silent repair and uninstall (`msiexec /f`, `msiexec /x`) were not affected.

If a repair broke an agent, installing this release over it puts the program files back. Afterwards check any script you have added or edited in the `scripts` folder, because the repair may have emptied it too.

A folder named under `[/includes]` is now read without the binary files in it: a program or a database there is skipped with a warning, where it used to be opened, and rewritten on save, as a settings file.
