---
icon: "📦 🐛"
modules: [packaging]
action: conditional
---
**The Windows installer's wizard shows its settings page again, and an upgrade through Custom or Complete keeps the settings the host has.** The page with allowed hosts, password and modules was skipped: Typical and Complete (since 0.8.0) and Custom (since 0.11.21) went straight to *Ready to install*, and only **Back** revealed it. Custom and Complete also skipped reading the existing configuration, so an upgrade through either wrote the defaults over it. Silent installs (`/qn`) and upgrades through Typical were not affected.

If a host was upgraded with the wizard through Custom (0.11.21 to 0.30.0) or Complete (0.8.0 to 0.30.0), check `nsclient.ini`: `allowed hosts` may be back at `127.0.0.1`, the password replaced by a generated one, and the web server enabled. After a first install through the wizard, check that `allowed hosts` names the monitoring server.

The wizard's *Install sample configuration* checkbox, which did nothing, is gone, and so is the undocumented `GENERATE_SAMPLE_CONFIG=1` option behind it. `nscp settings --generate --add-defaults --load-all` still fills the configuration with every option.
