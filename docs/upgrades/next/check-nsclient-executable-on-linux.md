---
icon: "📦"
modules: [packaging]
action: none
---
**The bundled `check_nsclient` is executable in the Linux packages.** The
`.deb` and `.rpm` packages installed `/usr/bin/check_nsclient` without the
execute bit, so running it answered `Permission denied`. It is now installed
as a program. Nothing to do after upgrading; on an older package,
`chmod +x /usr/bin/check_nsclient` has the same effect.
