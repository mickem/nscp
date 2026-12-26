---
icon: "📦 🔒"
modules: [packaging]
action: conditional
---
**Reinstalling with `LAYOUT=modern` after an uninstall works, and keeps the old configuration.** Only for the experimental modern layout on Windows. An uninstall keeps `nsclient.ini` in `C:\ProgramData\NSClient++`, and installing again with `LAYOUT=modern` then failed with 1603 ("the destination ... already contains files ... refusing to migrate into it") until the folder was moved aside. The installer now keeps that folder when it and everything in it is restricted to `SYSTEM` and `Administrators`, so the reinstalled agent starts with the configuration the uninstall left. Delete the folder before installing if you want a clean configuration instead.

The install still stops when:

- the folder, or a file in it, is owned by or open to another account;
- the install folder has a configuration of its own, as on a legacy host being switched to the modern layout. Decide which configuration to keep and move the other aside.

`nscp settings --migrate-layout modern` still requires an empty destination, and no longer restricts a folder it then refuses. If an earlier version refused an install or a migration this way and the folder is still there, move it aside before installing this one. See the
[security notice](../security/notices.md#modern-layout-a-reinstall-keeps-the-folder-an-uninstall-left-when-only-administrators-could-write-to-it).
