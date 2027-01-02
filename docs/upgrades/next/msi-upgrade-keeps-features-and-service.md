---
icon: "📦"
modules: [packaging]
action: conditional
---
**A Windows upgrade keeps the feature selection and the service's start type and state.** Check this if you upgrade
with the MSI and relied on what it used to reset. Installing a newer MSI over an installed one put every default
feature back, set the service to automatic start and started it. It now keeps what it finds:

- **Features.** A feature that was left out or removed stays out; a feature that is new in the package is installed
  with its default. `ADDLOCAL`, `REMOVE` or `ADDDEFAULT` on the command line still decide, for all features. If an
  upgrade was how you brought a removed feature back, add `ADDLOCAL=ALL` (or the feature's name). Give `REMOVE`
  together with `ADDLOCAL=ALL`: on its own it also leaves out the bundled Visual C++ runtime.
- **Start type.** Manual and disabled are kept.
- **Running or stopped.** A service that was stopped is not started, also when it had stopped by itself, and a
  disabled one is never started. If you counted on an upgrade to start the service, pass `KEEP_SERVICE_STATE=0`: it
  sets automatic start and starts the service, as before.
- **The Visual C++ runtime** is a feature, so a host installed with `REMOVE=VCRuntime` now stays without the bundled
  runtime on an upgrade, where it used to get it back. The upgrade makes the same check as the install did: it is
  refused (exit code 1603) unless the host has a suitable Microsoft Visual C++ Redistributable or
  `SKIP_VCRUNTIME_CHECK=1` is passed again.

A fresh install and a repair are unchanged. So is an op5 installation: it still has to be upgraded with
`MONITORING_TOOL=OP5`, or a silent upgrade treats it as a generic one. See
[Upgrading](installing.md#upgrading-with-the-msi).
