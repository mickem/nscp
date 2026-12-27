---
icon: "📤 🔧"
modules: [SimpleFileWriter, SimpleCache]
action: conditional
---
**SimpleFileWriter and SimpleCache: `${host}` is no longer empty.** Both modules took `${host}` from a host *name* in the submission (SimpleFileWriter falling back to the sender id), which no producer in NSClient++ sets: a schedule with `source =` names its host by address, NSCAServer and the Python `submit` name only the sender, and a Lua `simple_submit` names nothing. So the file writer wrote an empty `${host}` for scheduled and script results, and the cache built keys like `/check_cpu` and kept every NSCAServer sender under the same key. `${host}` now resolves to the host name the submission carries, else its address, else its sender id, and when the submission names no host at all, to a new `hostname` setting in `[/settings/writers/file]` and `[/settings/cache]`, defaulting to `auto` (this computer's name) and accepting the same `${host}`, `${domain}` and address expansions as the client modules.

Check this after upgrading if a `syntax`, `host-syntax`, `service-syntax` or `primary index` uses `${host}`:

- **File lines** that had an empty host now carry one. Anything parsing the file around the empty field needs updating.
- **Cache keys** change. A `check_cache` that passes `key=` written against the old empty-host form (`/check_cpu`) no longer finds anything; use the new key (`list_cache` shows them) or pass `host=` and `command=` instead. A `check_cache` without `host=` now looks up this computer's `hostname`, so it finds the results of local schedules without `source`, but not those of a remote sender: pass that sender's `host=`.
