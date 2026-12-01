---
icon: "📦"
modules: [packaging]
action: conditional
---
**Windows MSI: the Visual C++ runtime is now a feature that can be left out.**
Installing or upgrading NSClient++ replaces the machine's shared Visual C++
runtime when the MSI carries a newer one, and Windows closes other programs
that have the old files loaded to do it, without asking on a silent install.
The runtime now sits in an installer feature of its own, `VCRuntime`, selected
by default. Where Microsoft's Visual C++ Redistributable is already installed,
deselect it and the installer never touches the shared runtime:

```
msiexec /qn /i NSCP-<version>-x64.msi ADDLOCAL=ALL REMOVE=VCRuntime
```

The installer refuses to deselect the feature (exit code 1603) unless the
machine has a redistributable that is version 14.16 or later and at least as
new as the Visual C++ runtime already on it. Anything less would leave the
agent, or every program on the machine, without a working runtime;
`SKIP_VCRUNTIME_CHECK=1` overrides that. On a machine where an earlier
NSClient++ already raised the runtime, that means bringing the redistributable
up to that version once, before the first upgrade that deselects the feature. Nothing changes for a
default install or for `ADDLOCAL=ALL`. A refused install has this line in its
log:

```
The Visual C++ runtime feature (VCRuntime) is deselected, but this computer has no Microsoft Visual C++ Redistributable that is version 14.16 or later and at least as new as its Visual C++ runtime. Install or update the redistributable first, or leave the feature selected.
```

**If you install with an explicit feature list** (`ADDLOCAL=MainProgram,...`
rather than `ADDLOCAL=ALL`), add `VCRuntime` to it. The runtime used to be part
of the mandatory program feature; a list that does not name the new feature
now leaves it out, and the install is refused with the message above on a
machine without the redistributable. See
[Visual C++ runtime](installing.md#visual-c-runtime) for the runtime version
each release carries and the other ways to avoid the replacement.
