# Stored state and `nscp storage`

Besides its configuration, the agent keeps state that modules and scripts
write for themselves: CheckLogFile and CheckEventLog bookmarks, CheckDisk drive
trends, the web server's login sessions, SMTPClient state, and whatever Lua and
Python scripts keep through their `Storage` object. It lives in the core's
store, `${data-path}/nsclient.sqlite3` (see [File layout](file-layout.md)); the
legacy Windows XP build, and any build configured with `-DNSCP_WITH_SQLITE=OFF`,
keeps the older `${data-path}/nsclient.db` instead.

`nscp storage` lists, exports, imports, deletes, renames and prunes that state
from the command line of the host itself:

```
nscp storage <verb> [options]
```

| Verb     | What it does |
|----------|--------------|
| `list`   | Owners, their contexts, or entries, depending on how much is selected. Never counts as a read. |
| `export` | Writes the selected entries to a JSON file (or standard output), private values included. |
| `import` | Reads such a file back. Entries already stored are kept unless `--overwrite`. |
| `delete` | Deletes the selected entries, and every owner left with none. |
| `rename` | Moves an owner's entries to another alias or module, or a context or key to another name. |
| `prune`  | Deletes the transient entries that have expired. |
| `help`   | Lists the verbs; `nscp storage --help` lists every option. |

The common options (`--settings`, `--path-override data-path=...`, `--log`,
`--debug`) work as for every other `nscp` command; `${data-path}` is resolved
the way the service resolves it, from `boot.ini`.

## What is stored, and who owns it

Every entry belongs to an **owner**, has a **context** and a **key**, and holds
a value (text or bytes). An owner is the module that stored the entry and the
alias it was loaded with: `WEBServer`, or `CheckLogFile` loaded twice as
`logs_a` and `logs_b`, which are two owners that never see each other's
entries. Lua and Python scripts are stored under their module (`LUAScript`,
`PythonScript`), with the script's alias at the front of the context
(`probe/state`).

Two kinds of owner are known by a name only:

- An owner **imported from an older agent's `nsclient.db` that no module has
  adopted yet**. The old file kept one name per owner (the alias, or the module
  name when there was none), so it is not known which module the name belongs
  to. The first time a module uses the store under that name, it takes the
  entries over. `list` shows such an owner as
  `logs_a (imported, no module has adopted it yet)`.
- The **pre-upgrade entries of a version 1 `nsclient.db`**, written before
  entries were kept per module. Each module claims its own contexts from them
  the first time it reads them. `list` shows them as
  `(pre-upgrade entries no module has claimed yet)`.

## Selecting entries

Every verb but `prune` works on a selection. Each option given must match; an
option not given matches anything.

| Option         | Selects |
|----------------|---------|
| `--plugin <module>` | The entries of that module, e.g. `--plugin WEBServer`. |
| `--alias <alias>`   | The entries of the instance loaded under that alias. `--alias ""` is an instance loaded without one. |
| `--context <ctx>`   | The entries of that context. |
| `--key <key>`       | The entry under that key. |
| `--unresolved`      | The owners known by a name only (the same as `--plugin ""`); add `--alias <name>` for one of them. |
| `--legacy`          | The pre-upgrade entries of a version 1 file (the same as `--plugin "" --alias ""`). |

A file store (the XP build) only ever recorded the one name, so there an owner
is selected by that name: `--alias` when it is given and not empty, otherwise
`--plugin`. `--plugin CheckLogFile` therefore selects nothing when the module
was loaded as `logs_a`: select it as `--alias logs_a`.

## Listing

```
nscp storage list                                   # owners
nscp storage list --plugin CheckLogFile             # their contexts
nscp storage list --alias logs_a --context logfile.bookmarks
nscp storage list --entries --values                # every entry, with its value
```

`list` shows owners when nothing is selected, the contexts of an owner when one
is named, and entries once a context or key is named (or with `--entries`). An
entry shows its size, whether it is binary or private, its lifetime (persistent,
or transient with its time to live), and when it was created, last written,
last read and expires, as UTC times.

- **Values** are shown with `--values` only. Text is printed as it is; a
  binary value, or one that is not valid UTF-8 or holds control characters, is
  printed as `base64:...`. A **private** value (the web server's session table
  is one) is withheld even then, unless `--show-private` is given as well.
- **Listing is not a read.** It records nothing, so it does not keep a
  transient entry alive, and it never creates, imports or prunes anything.
- **Expired entries** (transient entries past their time, not deleted yet) are
  left out, as the agent never hands them to a module. `--expired` includes
  them, marked as expired.
- `--json` prints the same as a JSON array, for scripts. Times are unix
  seconds, with `*_utc` strings beside them; a value comes with its
  `value_encoding` (`utf8` or `base64`), and a withheld one as
  `"value": null, "value_withheld": true`.

When nothing has been stored yet, `list` says so and creates nothing. If an
older agent's `nsclient.db` is still waiting to be imported (the service has
not started since the upgrade), `list` and `export` show its entries as they
will be once imported, without importing it; the write verbs import it first,
exactly as the service would.

## Renaming an alias

The case `nscp storage` was made for: a module instance is renamed in the
configuration, and its state should follow it. For example a CheckLogFile
instance loaded as `logs_a` is to be called `app_logs`, and must not lose the
position it has read each log file to:

1. Stop the service (or leave it running with SQLite, see below).
2. Look at what is there:

    ```
    nscp storage list --plugin CheckLogFile
    ```

3. Move the entries, trying it first:

    ```
    nscp storage rename --plugin CheckLogFile --alias logs_a --to-alias app_logs --dry-run
    nscp storage rename --plugin CheckLogFile --alias logs_a --to-alias app_logs
    ```

4. Rename the alias in the configuration (`[/modules] app_logs = CheckLogFile`),
   and start (or restart) the service.

A module reads its state when it needs it, but some keep what they read in
memory (the web server's sessions are read once at start), so restart the
service after a rename for every module to see it.

`rename` takes:

| Option | Moves the entries to |
|--------|----------------------|
| `--to-alias <alias>`   | another alias of the same module (`""` for none). |
| `--to-plugin <module>` | another module; also how an owner known by a name only is given to a module by hand (`--unresolved --alias logs_a --to-plugin CheckLogFile`). |
| `--to-context <ctx>`   | another context (needs `--context`). |
| `--to-key <key>`       | another key (needs `--context` and `--key`). |

The selection must name exactly one owner. When the target already has an
entry under a key being moved, the rename is **refused** and nothing changes;
`--merge` keeps the target's entries and drops the ones moved onto them,
`--overwrite` replaces them. An owner left with nothing is removed. In a file
store, `--to-alias ""` must come with `--to-plugin`, since there the owner's one
name would otherwise be empty.

## Export and import

```
nscp storage export --file /root/nscp-state.json
nscp storage export --plugin WEBServer > sessions.json
nscp storage import --file /root/nscp-state.json --dry-run
nscp storage import --file /root/nscp-state.json --overwrite
```

An export holds **every value, private ones included** - it is a backup, and
web session tokens or a script's secrets are in it. On Unix the file is created
readable by its owner only (`0600`); on Windows it gets the permissions of the
folder it is written to. `export` refuses to write over an existing file unless
`--force` is given. Without `--file` (or with `--file -`) it writes to standard
output. Expired entries are not exported.

`import` reads such a file (or standard input). It is all or nothing, in one
transaction. Entries that are already stored are kept unless `--overwrite` is
given; `--dry-run` reports what would happen. A transient entry that had
expired by the time of the import is not brought back. The selection options
pick entries out of the file, and `--to-plugin` / `--to-alias` import one
owner's entries under another (the file, or the selection, must then hold only
one owner). Contexts and keys cannot be renamed on import: import, then
`rename`.

### The export format

```json
{
  "format": "nscp-storage-export",
  "version": 1,
  "exported_at": 1734567890,
  "store": "sqlite",
  "entries": [
    {"plugin": "WEBServer", "alias": "", "context": "web.sessions", "key": "sessions",
     "value": "...", "value_encoding": "utf8", "binary_data": false, "private_data": true,
     "lifetime": "transient", "ttl_seconds": 32400,
     "created": 1734560000, "last_written": 1734567000, "last_read": 1734567800}
  ]
}
```

| Member | Meaning |
|--------|---------|
| `format`, `version` | Always `nscp-storage-export` and, for now, `1`. A file of a higher version is refused; members a reader does not know are ignored. |
| `store` | Where it was exported from: `sqlite`, or `file` (the XP build's `nsclient.db`). |
| `plugin`, `alias` | The owner. `plugin` is `""` for an owner known by a name only, and `alias` is then that name; both are `""` for the pre-upgrade entries. |
| `context`, `key` | Where the entry is. |
| `value`, `value_encoding` | The value: as UTF-8 text when it is valid UTF-8 and not marked binary, otherwise `base64`. Byte for byte either way. |
| `binary_data`, `private_data` | The entry's flags. |
| `lifetime`, `ttl_seconds` | `persistent`, or `transient` with how long it may go unused (`0` is the 30 day default). |
| `created`, `last_written`, `last_read` | Unix seconds. `0` is not recorded (a file store records none of them) or, for `last_read`, never read. An import takes a `created` or `last_written` of `0` as now. |

An export from a file store names every owner by its one name
(`"plugin": "", "alias": "logs_a"`); imported into the SQLite store, such an
owner is adopted by its module like an imported `nsclient.db` is, the next time
the service starts.

## Deleting and pruning

```
nscp storage delete --plugin WEBServer --context web.sessions     # log every web user out
nscp storage delete --unresolved --dry-run
nscp storage delete --all
nscp storage prune
```

`delete` removes the selected entries, expired ones included, reports how many
it removed (expired ones counted apart) and removes every owner left with
nothing. It refuses to run with nothing selected unless `--all` is given.
`--dry-run` reports what it would delete.

`prune` deletes the transient entries that have expired now. The service does
that by itself when it opens the store and at most hourly after that, and never
hands an expired entry to a module either way, so `prune` only reclaims the
room sooner. In a file store it has nothing to do: nothing there expires.

## Exit codes and output

| Code | Meaning |
|------|---------|
| `0`  | Done (including "nothing is stored"). |
| `1`  | The store or a file could not be read or written. |
| `2`  | The arguments do not make sense. Nothing was opened. |
| `3`  | Refused: a conflict, a delete of everything without `--all`, a rename whose selection names several owners or nothing, an export file that exists. Nothing was changed. |
| `4`  | Another process holds the database. Nothing was changed; try again. |

Listings, `--json` reports and an export without `--file` go to standard
output; messages, warnings and errors to standard error, so the output can be
piped.

## Beside a running agent

**SQLite (every build but the XP one):** safe. The database is shared through
SQLite's write-ahead log, every change is one transaction, and a database the
service holds for longer than five seconds is reported as busy (exit code 4),
never treated as damaged. `nscp storage` never moves a database aside: one it
cannot use (not a database, or written by a newer version) is reported and left
for the service to deal with. A database it creates (an import into an empty
store, or the write verbs importing a waiting `nsclient.db`) is handed to the
owner of the data directory when it runs as root, as the service's own is.

**File store (the XP build, `-DNSCP_WITH_SQLITE=OFF`):** stop the service
first. The running service holds the whole store in memory and writes it over
`nsclient.db` when it stops, so a change made while it runs is lost then; every
verb that changes something warns about it. The file store records no
lifetimes or times (they show as `not recorded`), keeps every entry for good,
and knows an owner by one name only (see [Selecting entries](#selecting-entries)).

## Who can use it

`nscp storage` reads and rewrites every module's state, private values
included, so it is a command for the host's administrator only. It is not
reachable from outside: it is not a module command, so neither NRPE, the REST
API nor `nscp client --exec` can run it, and it relies on the permissions of
the data directory (`/var/lib/nsclient`, owned by the service account on a
packaged Linux install; `%ProgramData%\NSClient++`, SYSTEM and Administrators
only, under the modern layout on Windows) like the service does. Whoever can
read that directory can read the store with or without this command.
