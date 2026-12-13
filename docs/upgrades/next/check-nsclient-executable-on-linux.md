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

The Rocky 9 package is the exception: it does not ship `check_nsclient`. The
published client needs glibc 2.39 and Rocky 9 has 2.34, so it could never
start there — earlier packages carried it as a file that could not be run.
Rocky 10, Ubuntu 24.04 and Debian trixie are unaffected. On Rocky 9, run the
client from another host, or build it from
[mickem/check_nsclient](https://github.com/mickem/check_nsclient).
