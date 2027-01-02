# Settings API

The settings endpoints are mounted under `/api/v2/settings` (and the legacy
`/api/v1/settings`) and let you read, update, and remove configuration
values, plus drive maintenance operations such as `save`, `load`, `reload`,
`status`, `diff`, and `problems`.

## Required grants

| Operation                                          | Grant              |
|----------------------------------------------------|--------------------|
| `GET /…` — read keys, descriptions, status, diff, problems¹ | `settings.get` |
| `PUT /…` — create or update keys                   | `settings.put`     |
| `POST /command` — `save`                           | `settings.put` or `settings.save` |
| `POST /command` — `load` / `reload`                | `settings.put`     |
| `DELETE /…` — remove keys or paths                 | `settings.delete`  |

¹ `GET /problems` answers any logged-in caller; without `settings.get` the
report is empty and marked `restricted` (see [Problems](#problems)).

`settings.delete` is intentionally separate from `settings.put` — granting
write access does not automatically grant the ability to remove keys.

`settings.save` only writes out what is already in memory. It lets a role that
may enable or disable modules (`modules.enable`, `modules.disable`) make that
change outlast a restart, without `settings.put`, which can write any key,
users and roles included.

The settings are saved as a whole: a `save` also writes out every other
change that is in memory and not yet saved, whoever made it. A change an
administrator is trying out, meaning to drop it again with `load`, becomes
permanent when a `settings.save` holder saves in the meantime. Give the grant
to roles you would let decide *when* the configuration is written, even
though they cannot decide *what* is in it.

## Paths in the URL

A settings path named in the URL is percent-decoded, so a section with a
space is addressed as `/api/v2/settings/settings/external%20scripts/alias`.
Encode each segment and leave the `/` between them alone; a literal `%` is
`%25`, and `+` is a plus sign, not a space. A path that does not decode to
UTF-8 text, or that holds a control character, is answered `400`. A path
given in a JSON body (`"path": "…"`) is taken as written and needs no
encoding.

## Read

### List a path

```
GET /api/v2/settings/{path}
```

Returns every key defined under `{path}` (recursively), with the current
value of each key.

```json
[
  { "path": "/settings/default", "key": "password", "value": "secret" },
  { "path": "/settings/default", "key": "allowed hosts", "value": "127.0.0.1" }
]
```

### Describe a path

```
GET /api/v2/settings/descriptions/{path}?recursive=true&samples=false
```

Returns the same nodes plus their static metadata (title, description,
`type`, `default_value`, whether the key is advanced, sample, template,
sub-key, etc.) merged with the current value.

A key whose value comes from an
[environment variable of the agent](../../concepts/settings.md#overriding-a-setting-from-the-environment)
also has `overridden_by`, the name of the variable, and its `value` is the
variable's - masked like any other when the key holds a secret. The field is
absent otherwise:

```json
{
  "path": "/settings/NRPE/server",
  "key": "allowed hosts",
  "value": "10.0.0.0/8",
  "overridden_by": "NSCP_SETTINGS_NRPE_SERVER_ALLOWED_HOSTS"
}
```

## Write

### Update a single key

```
PUT /api/v2/settings/{path}
Content-Type: application/json

{
  "path": "/settings/default",
  "key":  "password",
  "value": "new-secret"
}
```

If the body's `path` field is empty the URL `{path}` is used. The `key`
field is required. A response of `{"status":"success","keys":1}` means one
update was queued.

If the core could not make a change the answer is `500` with the reason. In a
batch the other changes may still have been made.

A key that an environment variable overrides (`overridden_by` in the
descriptions) cannot be written: the variable would still win, so the agent
refuses with `500` and the name of the variable rather than store a value that
changes nothing. A batch that holds such a key is refused whole - none of its
changes is made. Deleting the stored value of such a key is allowed.

> **Note:** writes are queued in memory. Call
> `POST /api/v2/settings/command` with `{"command": "save"}` to persist
> them, or `{"command": "reload"}` to restart the service so it picks up
> the new values.

### Update multiple keys at once

The request body may also be an array — every entry is processed in order
inside a single settings transaction:

```json
[
  { "path": "/settings/NRPE/server", "key": "port",        "value": "5666" },
  { "path": "/settings/NRPE/server", "key": "ssl options", "value": "no-sslv3" }
]
```

## Delete

`DELETE` removes keys and paths. The handler accepts three request shapes:

### Form A — query-string

```
DELETE /api/v2/settings/{path}?key={name}
```

Removes the single key `{name}` under `{path}`.

```
DELETE /api/v2/settings/{path}
```

When neither `?key=` nor a body is supplied, **the whole path is removed**.
This is intentional — `settings.delete` callers asking for the path with no
qualifier are expected to mean "remove this section entirely".

A request with no path **and** no key is rejected with `400 Bad Request` —
this avoids accidentally asking the core to drop the root because a client
sent a trailing-slash URL.

### Form B — single object body

```
DELETE /api/v2/settings/{path}
Content-Type: application/json

{ "key": "password" }
```

Same effect as Form A but lets you point at a different `path` than the
URL:

```json
{ "path": "/settings/default", "key": "password" }
```

### Form C — array body (batch)

```json
[
  { "path": "/settings/NRPE/server", "key": "port" },
  { "path": "/settings/NRPE/server", "key": "ssl options" },
  { "path": "/settings/NSCA/server" }
]
```

Each entry is removed independently. An entry with a non-empty `key`
removes that key; an entry with no `key` removes its `path`.

The response mirrors `PUT`:

```json
{ "status": "success", "keys": 3 }
```

## Maintenance commands

```
POST /api/v2/settings/command
Content-Type: application/json

{ "command": "save" }     // persist the in-memory store to disk
{ "command": "load" }     // re-read the on-disk store
{ "command": "reload" }   // ask the running service to reload (delayed)
```

`save` and `load` answer `{"status":"success"}` once done, and `500` with the
reason when the store could not be written or read.

`save` answers `409` when the agent may read its configuration file and not
write it, which is how the Linux and macOS packages install it. Nothing was
saved; the configuration was written to `pending_file` instead, for somebody
who may write the real file to install with `nscp settings --apply-pending`
(see [Saving configuration from the web UI](../../setup/installing.md#saving-configuration-from-the-web-ui)).
`pending_file` and `apply_command` are missing when staging it failed as well.
A `reload` after this answer applies the changes to the running agent only:
they are gone at its next restart unless the staged configuration has been
installed by then.

```json
{
  "status": "read-only",
  "message": "The agent may not write /etc/nsclient/nsclient.ini (Permission denied (errno=13)), so the changes to it were not saved. …",
  "file": "/etc/nsclient/nsclient.ini",
  "reason": "Permission denied (errno=13)",
  "pending_file": "/var/lib/nsclient/nsclient.ini.pending",
  "apply_command": "nscp settings --apply-pending",
  "enable_command": "nscp settings --service-writable on"
}
```

`reload` is only queued: the answer comes before anything has been applied,
and the reload restarts the web server that gave it. So the answer says what
to wait for instead:

```json
{ "status": "success", "reload_generation": 4 }
```

The reload has been applied once `reload.generation` in
[`GET /api/v2/settings/status`](#status-and-diff) has reached that number.
Poll for it, and treat a request that fails or is refused while the web server
restarts as "not yet" rather than as an error. The reload starts a few
seconds after it is asked for.

## Status and diff

```
GET /api/v2/settings/status
```

```json
{
  "context": "ini://${shared-path}/nsclient.ini",
  "type": "ini",
  "has_changed": true,
  "writable": true,
  "reload": {
    "generation": 4,
    "requested": 4,
    "finished": 1765886400,
    "scope": "service",
    "success": true,
    "failed": [],
    "raced": []
  }
}
```

`has_changed` says whether the agent holds changes that have not been saved.

`writable` says whether a `save` can work, found out without writing anything.
When it is `false` the answer also has `read_only`, with the `file` that cannot
be written, the operating system's `reason`
and the `enable_command` that lets the agent write it. A configuration an
earlier `save` staged and nobody has installed yet is reported as `pending`,
with its `file` and the `apply_command`:

```json
{
  "writable": false,
  "read_only": {
    "file": "/etc/nsclient/nsclient.ini",
    "reason": "Permission denied (errno=13)",
    "enable_command": "nscp settings --service-writable on"
  },
  "pending": {
    "file": "/var/lib/nsclient/nsclient.ini.pending",
    "apply_command": "nscp settings --apply-pending"
  }
}
```

`reload` describes the agent's reloads since it started:

| Field        | Meaning |
|--------------|---------|
| `generation` | Reloads that have finished. Only grows; starts at 0 with the agent. |
| `requested`  | Reloads asked for: the finished ones plus any queued or running. |
| `finished`   | When the last reload finished, in seconds since the epoch; 0 before the first. |
| `scope`      | What the last reload covered: `service` (every module), `settings` or a module's name. |
| `success`    | `false` when the last reload failed as a whole. |
| `failed`     | Modules that did not load or start with the new settings. After a reload of everything they are no longer running. |
| `raced`      | Modules that were reloaded while a check was still running inside them. |

`failed` and `raced` are those of the last reload only. Two reloads that
overlap share them, and can finish out of order.

```
GET /api/v2/settings/diff?path=/settings/default&recursive=true
```

Returns every change made since the last `save`, classified as
`added`, `removed`, `modified`, `path_added`, or `path_removed`. Sensitive
keys have their `old_value` / `new_value` redacted to `***`.

## Problems

```
GET /api/v2/settings/problems
```

Compares the saved configuration (the active store and everything it
includes) against the settings the loaded modules registered, and lists the
sections and keys nothing reads. It is the report `nscp settings --validate`
prints and the agent logs at startup, see
[Checking the configuration](../../concepts/settings.md#checking-the-configuration).

```json
{
  "problems": [
    {
      "kind": "relative_path",
      "severity": "warning",
      "source": "/etc/nsclient/nsclient.ini",
      "path": "settings/external scripts/scripts",
      "key": "",
      "suggestion": "/settings/external scripts/scripts",
      "message": "Section [settings/external scripts/scripts] is ignored: settings paths start with '/'. Did you mean [/settings/external scripts/scripts]?"
    }
  ],
  "count": 1,
  "warnings": 1,
  "restricted": false
}
```

| `kind`          | `severity` | Meaning |
|-----------------|------------|---------|
| `orphan_key`    | warning    | A key above the first `[section]` header. |
| `relative_path` | warning¹   | A section whose name does not start with `/`. `suggestion` is the name with the slash. |
| `unknown_path`  | warning¹   | A section no loaded module uses, a typo away from one that a loaded module does use (`suggestion`). |
| `unknown_key`   | warning    | A key no loaded module uses, a typo away from one in the same section (`suggestion`). |
| `unused_path`   | info       | A section no loaded module uses. It may belong to a module that is not enabled. |
| `unused_key`    | info       | A key no loaded module uses, in a section that one does. It may belong to a module that is not enabled. |

¹ `info` when the section is empty: it configures nothing, so nothing in it is
ignored.

A caller that is logged in but lacks `settings.get` gets `200` with an empty
`problems` list and `"restricted": true` rather than `403`: the web UI asks on
every page, and takes a `403` for an expired session. `restricted` is `false`
on a real report.

`warnings` counts the `warning` entries; the web UI raises its banner when it
is not zero. Unsaved changes are not part of the report: it describes what the
agent reads at its next start.
