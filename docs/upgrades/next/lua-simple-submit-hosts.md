---
icon: "📤"
modules: [LUAScript]
action: none
---
**LUAScript: a script can change, or describe, the target of a result it submits.** Nothing to do: existing scripts keep working unchanged. The table `Core:simple_submit` takes as its sixth argument has a new field, `hosts`: host entries by id, which a client module (NSCAClient, NRDPClient, ...) lays over the target with that id for this one submission. `address` replaces the target's address and each key of `metadata` is set as the option of that name, so `core:simple_submit('NSCA', command, code, message, perf, {target = 'dr-site', hosts = {['dr-site'] = {address = 'nsca://10.0.0.5:5667', metadata = {encryption = 'aes256'}}}})` reaches a target that is in no settings file. A `simple_subscription` handler reads the same entries as `hosts` in its metadata table. A script is trusted the way the settings file is: an entry filed under a configured target is applied as given, also when the target holds a password, and `allow host override` is not asked for a submission on a channel. See [Lua scripting](../extending/lua.md#coresimple_submit).
