---
icon: "📦 🔒"
modules: [packaging]
action: conditional
---
**Reinstalling with `LAYOUT=modern` after an uninstall works, and keeps the old configuration.** Only for the experimental modern layout on Windows. An uninstall keeps `nsclient.ini` in `C:\ProgramData\NSClient++`, and installing again with `LAYOUT=modern` then failed with 1603 ("the destination ... already contains files ... refusing to migrate into it") until the folder was moved aside. The installer now keeps a folder that is already restricted to `SYSTEM` and `Administrators`, so the reinstalled agent starts with the configuration the uninstall left. Delete the folder before installing if you want a clean configuration instead. A folder with files in it that other users could write to is still refused.

If an earlier version refused an install this way and the folder is still there, move it aside before installing this one: that failed install restricted the folder, so its files would now be kept. See the
[security notice](../security/notices.md#modern-layout-a-reinstall-keeps-the-folder-an-uninstall-left-when-only-administrators-could-write-to-it).
