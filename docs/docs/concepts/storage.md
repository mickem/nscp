# Stored state and `nscp storage`

Besides its configuration, the agent keeps state that modules and scripts
write for themselves: CheckLogFile and CheckEventLog bookmarks, CheckDisk drive
trends, the web server's login sessions, SMTPClient state, and whatever Lua and
Python scripts keep through their `Storage` object. It lives in the core's
store, an SQLite database, `${storage-path}/nsclient.sqlite3`; the legacy Windows
XP build, and any build configured with `-DNSCP_WITH_SQLITE=OFF`, keeps the
older `${data-path}/nsclient.db` file instead (see [The file store](#the-file-store)).

This page describes what is in the store, where it is, how long entries are
kept and what happens when the store cannot be used, and then the
`nscp storage` command that works on it.

## Where it lives

| Install | Store |
|---------|-------|
| Linux packages (DEB/RPM) | `/var/lib/nsclient/nsclient.sqlite3` |
| macOS package | `/usr/local/var/lib/nsclient/nsclient.sqlite3` |
| Windows, legacy layout | `C:\Program Files\NSClient++\storage\nsclient.sqlite3` |
| Windows, modern layout | `C:\ProgramData\NSClient++\storage\nsclient.sqlite3` |

The folder is the path variable `${storage-path}`: `${data-path}` on Unix,
which is `/var/lib/nsclient` (under `/usr/local` on macOS), and
`${shared-path}\storage` on Windows, so there it follows the
[layout](file-layout.md#windows) with the rest of the agent's writable state,
and `nscp settings --migrate-layout` moves it along. That migration refuses
while the database is in use, or when the folder cannot be restricted to SYSTEM
and Administrators at its new place; nothing is moved then. It is the same folder
whoever runs `nscp`, so the service and `nscp storage` find the same file. Like
every path variable it can be moved, with `[paths] storage-path = ...` in
`boot.ini`; a store that exists already is not moved by that, so stop the
service and move the files yourself.

The database is created by the first write, or by importing an older
`nsclient.db` (see [Upgrading from `nsclient.db`](#upgrading-from-nsclientdb)):
an agent whose modules store nothing leaves no file behind. It is kept in
write-ahead-log mode, so while the agent runs there are two more files beside
it, `nsclient.sqlite3-wal`, which holds the most recent writes until they are
folded into the database, and `nsclient.sqlite3-shm`, its index. A clean stop
folds the log back and removes both.

### Backing it up

The three files belong together. To back the store up, do one of these:

- copy `nsclient.sqlite3` with the agent stopped (it is then complete on its
  own);
- copy all three files together, in one go, while it runs;
- use SQLite's own online backup, `sqlite3 nsclient.sqlite3 ".backup copy.sqlite3"`,
  which gives one complete file while the agent runs;
- or export it, `nscp storage export --file <file>` (see
  [Export and import](#export-and-import)), which is independent of the
  database format and can be imported into another host or version.

To restore a copy, stop the agent, put the file back and remove any
`nsclient.sqlite3-wal` and `nsclient.sqlite3-shm` left beside it from before:
a log left over from another copy of the database does not belong to the one
restored.

A backup holds private values (the web server's session table, an SMTP target's
state, whatever scripts keep), so keep it as safe as the database itself.

### Removing it

Uninstalling leaves the store behind on Linux, where neither removing nor
purging the package deletes `/var/lib/nsclient`, and on Windows, where the MSI
does not remove the `storage` folder. On macOS,
`uninstall-nsclient --purge` removes it with the rest of the state. To remove
it by hand, stop the agent and delete `nsclient.sqlite3`, its `-wal` and `-shm`
files, any moved-aside `nsclient.sqlite3.corrupt-*` / `.newer-*` files beside
it, and any `nsclient.db.bak` in `${data-path}`. `nscp storage delete --all`
empties the store instead and keeps the file.

## Who stores what

| Module | Context | What | Lifetime | Written |
|--------|---------|------|----------|---------|
| CheckLogFile | `logfile.bookmarks` | The position each bookmarked `check_logfile` has read its file to. | persistent | When the module stops (the service stops). |
| CheckEventLog | `eventlog.bookmarks` | The position each bookmarked `check_eventlog` has read its log to. | persistent | When the module stops. |
| CheckDisk | `disk.trends` | The samples behind the trend keywords of `check_drivesize`, one entry per drive. | persistent | About hourly, and when the module stops. |
| WEBServer | `web.sessions` | The login keys `/api/v2/login` handed out, as SHA-256 hashes, one private entry. See [Login](../api/rest/login.md). | transient, 9 hours | When the module stops, and at once, synced to disk, when a session is logged out or revoked. |
| SMTPClient | `smtp.notifications` | For each target with `notify = changes`, what it knows of each check (its status, the open problem, when it last mailed); private. | persistent | When the module stops. |
| LUAScript, PythonScript | `<script alias>/<context>` | What a script stores through its `Storage` object ([Lua](../extending/lua.md#storage), [Python](../extending/python.md#storage)). | persistent, or transient when the script asks | When the script writes. |

The modules that write when they stop keep their state in memory while they
run and read the store when they start. That matters when the store is changed
from outside, see [Beside a running agent](#beside-a-running-agent).

## How long entries are kept

Every entry is either **persistent**, kept until it is written over (the
default, and all entries but the web server's), or **transient**: deleted once
it has gone unused, neither written nor read, for its time to live. The time
to live is set by the write; one that gives none gets 30 days. So a transient
entry expires `ttl` after the later of its last write and its last read.

- Every write sets the lifetime afresh: writing a transient entry again
  without asking for transient makes it persistent.
- A read is a use of what it returns. A module that reads one key keeps that
  entry alive and leaves the rest of the context to expire; one that reads a
  whole context keeps all of it.
- An expired entry is never handed to a module, whether it has been deleted
  yet or not.
- Expired entries are deleted when the store is opened and, after that, at
  most once an hour, when the store is next used. `nscp storage prune` deletes
  them at once.
- The store also records when each entry was created, last written and last
  read. `nscp storage list` shows them; listing does not count as a read.

## Upgrading from `nsclient.db`

Versions before the SQLite store kept the same state in
`${data-path}/nsclient.db`, a file read when the agent started and written
whole when it stopped. On the first start after the upgrade, the first `nscp`
process that opens the store (the service, a command the package's install
script runs, or one run by hand that loads modules) imports that file into
`nsclient.sqlite3`, once, in one transaction, logs how many entries it
imported, and renames the old file `nsclient.db.bak`.

On Windows the old file is not where the database is: `${data-path}` is the
roaming application data folder of the account the agent runs as, for the
service `C:\Windows\System32\config\systemprofile\AppData\Roaming`. The
service reads it there and writes the database to `${storage-path}`. Only the
service does (or a process running as the same account): for another account
`${data-path}` is a folder in its own profile, and an `nsclient.db` there,
left by a command it once ran, is not the agent's and is not imported. So on
Windows **the state is brought over when the service first starts**, not by
`nscp storage`. When `data-path` is set in `boot.ini` the folder is the same
for everybody, and any process may do it.

- The import is recorded in the database. A `nsclient.db` that appears later
  (an older agent run in between) is not read again.
- A file that cannot be read to the end (one that belongs to another account,
  a read error) is not imported at all. It is left where it is, an error is
  logged, and the next start tries again.
- What was imported is held under the name the old file gave each owner until
  its module first uses the store; see
  [What is stored, and who owns it](#what-is-stored-and-who-owns-it).
- **Stop the old agent before upgrading.** The old agent wrote its state when
  it stopped. When the import happens while it still runs, it writes its state
  to a new `nsclient.db` when it stops, after the import, and that file is
  never read, so what it stored since it last started is lost: a log file bookmark, for example,
  falls back to where it stood when the old agent last started.

To go back to an older version, stop the agent and rename `nsclient.db.bak`
back to `nsclient.db`; what was stored since the upgrade is lost. To have that
file imported again by a later upgrade, also remove `nsclient.sqlite3` and its
`-wal` and `-shm` files.

## When the store cannot be used

| What happens | What the agent does |
|--------------|---------------------|
| The file is not a database, is damaged, or is an SQLite database NSClient++ did not create. | Moves it aside as `nsclient.sqlite3.corrupt-<UTC time>` (with its `-wal` and `-shm`), logs it, and starts an empty store. Nothing is deleted. |
| The database was written by a newer NSClient++. | Moves it aside, untouched, as `nsclient.sqlite3.newer-<UTC time>` and starts an empty store. That version can still read it. |
| Another process holds it (`nscp storage`, a backup, a second agent). | Waits up to five seconds. If it is still held, that one operation fails and is logged; the next one tries again. |
| It cannot be opened or created for any other reason (permissions, a missing or read-only folder, an I/O error). | Leaves the file alone and keeps the store in memory for the rest of that run, logging that what modules store will not survive a restart. An `nsclient.db` waiting to be imported is read so that modules find their state, but is not renamed. |

A damaged database is reported like this when the agent starts:

```
E       core Storage: <storage-path>/nsclient.sqlite3 could not be used (file is not a database). It was moved to <storage-path>/nsclient.sqlite3.corrupt-20261223T035414 and an empty store was started in its place.
```

A module is told when a write was not stored, or when a write it asked to have
synced to disk could not be, and logs it. CheckLogFile, CheckEventLog, CheckDisk
and WEBServer also tell a store that could not be read from an empty one: they
log it, and CheckDisk and WEBServer then leave the stored history and sessions
as they are rather than replace them with what this run gathers.

## Permissions and ownership

The store holds private values, so only the account the service runs as and
administrators may read it.

**On Unix** the database and its `-wal` and `-shm` files are readable and
writable by their owner only (`0600`), whatever the umask, and a file found
with wider permissions is tightened when it is opened. The one exception is a
folder you gave to root with a group that may write to it (`root:nsclient`,
`2770`): a database root creates there is open to that group as well (`0660`),
since that is how the service reaches it. On a packaged Linux
install `/var/lib/nsclient` belongs to the service account, `nsclient`, and the
service creates the database there itself. When a command run as root (the
package's install script, `sudo nscp ...`) is the first to create it, the
database is handed to the owner of the directory it is in, and a folder created
for it to the owner of `${data-path}`, so the service can still write it. If
that fails, or a folder that was there already is one the service cannot use,
the message names the `chown` that repairs it. An imported `nsclient.db.bak` is
made `0600` too.

**On Windows** the `storage` folder is restricted to SYSTEM and Administrators
when the agent creates it, or when a layout migration moves it, in both
layouts, and the files in it inherit that. In the modern layout the folder
around it is restricted in the same way; in the legacy layout the install
folder is readable by every user, and `storage` is the one part of it the agent
closes. Three cases are yours to look after:

- **A folder you chose**, with `[paths] storage-path = ...`, keeps the
  permissions you gave it, and so does a `storage` folder that was there before
  the agent.
- **A service that runs under an account of its own** needs *Modify* on the
  `storage` folder, and the agent never grants it by itself. A command that
  creates or moves the folder, or writes to the store, says so when the account
  has no access, with the `icacls` command to run, and so does the service,
  which until then keeps its state in memory. What you grant is left in place.
  A folder created in a modern shared folder that already lets the account in
  inherits that entry; one that was there first needs its own. If the service creates the
  folder itself without being an administrator, it cannot restrict it: unless
  the folder around it is already closed to other users, a warning is logged,
  and you should restrict the folder to SYSTEM, Administrators and that account.
  The commands are in [User account](../setup/securing.md#user-account).
- **`nsclient.db.bak`** stays in LocalSystem's profile folder, which only SYSTEM
  and Administrators can open.

An unprivileged account that runs `nscp client` or `nscp test` cannot open the
store: a module that stores something then keeps it in memory for that run, and
the log says so.

Whoever can read the store can read every value in it, private ones included:
private only means that `nscp storage list` withholds the value unless asked.

## `nscp storage`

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

The common options (`--settings`, `--path-override`, `--log`, `--debug`) work
as for every other `nscp` command.

### Which store it works on

The command finds the agent's store by itself, the way the agent does (see
[Where it lives](#where-it-lives)): there is no path to give. Run it as an
account that may open it: as root or the service's account on Unix, from an
elevated prompt on Windows. `list` starts by naming the file it read, and the
`--json` reports of the verbs that change something carry it as `database`.

When there is no database there, every verb stops with an error that names the
path, exit code 5, and nothing is created:

```
$ nscp storage list
Not found: no database at /var/lib/nsclient/nsclient.sqlite3: the agent has not stored anything yet, or it is elsewhere.
If it is elsewhere, name it with --database.
```

That is normal before a module has stored anything. After an upgrade on Windows
it means the service has not started yet, see
[Upgrading from `nsclient.db`](#upgrading-from-nsclientdb).

- **`--database <file>`** works on another file instead: a backup, or the store
  of another installation. It has to exist as well. Such a file is not the
  agent's own, so no `nsclient.db` is imported into it, and its owner and
  permissions are left alone.
- **`import --create`** is the one way to start a store that is not there,
  the agent's or the one named with `--database`: to bring a backup to a host
  whose agent has not stored anything yet. Stop the service first.

### What is stored, and who owns it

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

### Selecting entries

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

### Listing

```
nscp storage list                                   # owners
nscp storage list --plugin CheckLogFile             # their contexts
nscp storage list --alias logs_a --context logfile.bookmarks
nscp storage list --entries --values                # every entry, with its value
```

`list` shows owners when nothing is selected, the contexts of an owner when one
is named, and entries once a context or key is named (or with `--entries`):

```
$ nscp storage list
# Store: /var/lib/nsclient/nsclient.sqlite3
OWNER                        CONTEXTS  ENTRIES  SIZE
CheckLogFile (alias logs_a)  1         1        10
WEBServer                    1         1        6
$ nscp storage list --entries
# Store: /var/lib/nsclient/nsclient.sqlite3
OWNER                        CONTEXT            KEY               SIZE  FLAGS    LIFETIME                CREATED               LAST WRITTEN          LAST READ  EXPIRES
CheckLogFile (alias logs_a)  logfile.bookmarks  /var/log/app.log  10    -        persistent              2026-12-23T05:19:08Z  2026-12-23T05:19:08Z  never      never
WEBServer                    web.sessions       sessions          6     private  transient (ttl 32400s)  2026-12-23T05:19:08Z  2026-12-23T05:19:08Z  never      2026-12-23T14:19:08Z
```

An entry shows its size, whether it is binary or private, its lifetime (persistent,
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
- `--json` prints the same as a JSON array, for scripts, without the line that
  names the store. Times are unix
  seconds, with `*_utc` strings beside them; a value comes with its
  `value_encoding` (`utf8` or `base64`), and a withheld one as
  `"value": null, "value_withheld": true`.

If an older agent's `nsclient.db` is still waiting to be imported (the service has
not started since the upgrade), `list` and `export` show its entries as they
will be once imported, without importing it; the write verbs import it first,
exactly as the service would. (On Windows both are for a process that runs as
the service's account, see [Upgrading from `nsclient.db`](#upgrading-from-nsclientdb).)

### Renaming an alias

The case `nscp storage` was made for: a module instance is renamed in the
configuration, and its state should follow it. For example a CheckLogFile
instance loaded as `logs_a` is to be called `app_logs`, and must not lose the
position it has read each log file to:

1. Stop the service. CheckLogFile keeps its positions in memory and writes
   them when it stops, under the alias it is running as, so a running
   `logs_a` would write its current positions back under `logs_a` after the
   rename.
2. Look at what is there:

    ```
    nscp storage list --plugin CheckLogFile
    ```

3. Move the entries, trying it first:

    ```
    nscp storage rename --plugin CheckLogFile --alias logs_a --to-alias app_logs --dry-run
    nscp storage rename --plugin CheckLogFile --alias logs_a --to-alias app_logs
    ```

    ```
    Would move 1 entry.
    Moved 1 entry.
    ```

4. Rename the alias in the configuration (`[/modules] app_logs = CheckLogFile`),
   and start the service.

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

### Export and import

```
nscp storage export --file /root/nscp-state.json
nscp storage export --plugin WEBServer > sessions.json
nscp storage import --file /root/nscp-state.json --dry-run
nscp storage import --file /root/nscp-state.json --overwrite
```

An export holds **every value, private ones included** - it is a backup, and
the web server's session table or a script's secrets are in it. On Unix the file is created
readable by its owner only (`0600`); on Windows it gets the permissions of the
folder it is written to. `export` refuses to write over an existing file unless
`--force` is given. Without `--file` (or with `--file -`) it writes to standard
output. Expired entries are not exported. On a host with no store `export`
fails (exit code 5) rather than write an empty backup.

`import` reads such a file (or standard input). It is all or nothing, in one
transaction. Entries that are already stored are kept unless `--overwrite` is
given; `--dry-run` reports what would happen. A transient entry that had
expired by the time of the import is not brought back. On a host with no store
it fails unless `--create` says to start one. The selection options
pick entries out of the file, and `--to-plugin` / `--to-alias` import one
owner's entries under another (the file, or the selection, must then hold only
one owner). Contexts and keys cannot be renamed on import: import, then
`rename`.

#### The export format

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

### Deleting and pruning

```
nscp storage delete --plugin WEBServer --context web.sessions     # with the service stopped: log every web user out
nscp storage delete --unresolved --dry-run
nscp storage delete --all
nscp storage prune
```

`delete` removes the selected entries, expired ones included, reports how many
it removed (expired ones counted apart) and removes every owner left with
nothing. It refuses to run with nothing selected unless `--all` is given.
`--dry-run` reports what it would delete.

Deleting what a running module keeps in memory does not last: the web server,
for one, holds its sessions from the moment it starts and writes them back when
it stops. Stop the service first to delete them for good.

`prune` deletes the transient entries that have expired now. The service does
that by itself when it opens the store and at most hourly after that, and never
hands an expired entry to a module either way, so `prune` only reclaims the
room sooner. In a file store it has nothing to do: nothing there expires.

### Exit codes and output

| Code | Meaning |
|------|---------|
| `0`  | Done, including a selection that matches nothing. |
| `1`  | The store or a file could not be read or written. |
| `2`  | The arguments do not make sense. Nothing was opened. |
| `3`  | Refused: a conflict, a delete of everything without `--all`, a rename whose selection names several owners or nothing, an export file that exists. Nothing was changed. |
| `4`  | Another process holds the database. Nothing was changed; try again. |
| `5`  | There is no store where it was looked for; the message names the path. Nothing was created. |

Listings, `--json` reports and an export without `--file` go to standard
output; messages, warnings and errors to standard error, so the output can be
piped.

### Beside a running agent

**SQLite (every build but the XP one):** the database is safe to use while
the service runs. It is shared through SQLite's write-ahead log, every change
is one transaction, and a database the service holds for longer than five
seconds is reported as busy (exit code 4), never treated as damaged. Listing
and exporting are fine at any time. A change, though, only lasts when no
running module holds the same state in memory: CheckLogFile, CheckEventLog,
SMTPClient and the web server read their state when they start and write it
when they stop, and CheckDisk writes its trends about hourly, so stop the
service before renaming, importing over or deleting what those modules keep.
A script's state is read and written as the script runs and can be changed
while the service runs. `nscp storage` never moves a database aside: one it
cannot use (not a database, or written by a newer version) is reported and left
for the service to deal with. A database it creates (`import --create`, or a
write verb importing a waiting `nsclient.db`) is handed to the owner of the
directory it is in when it runs as root, as the service's own is.

**File store (the XP build, `-DNSCP_WITH_SQLITE=OFF`):** stop the service
first. The running service holds the whole store in memory and writes it over
`nsclient.db` when it stops, so a change made while it runs is lost then; every
verb that changes something warns about it. The file store records no
lifetimes or times (they show as `not recorded`), keeps every entry for good,
and knows an owner by one name only (see [Selecting entries](#selecting-entries)).

### Who can use it

`nscp storage` reads and rewrites every module's state, private values
included, so it is a command for the host's administrator only. It is not
reachable from outside: it is not a module command, so neither NRPE, the REST
API nor `nscp client --exec` can run it, and it relies on the permissions of
the store's files like the service does (see
[Permissions and ownership](#permissions-and-ownership)). Whoever can read the
store can read it with or without this command.

## The file store

The legacy Windows XP build, and any build configured with
`-DNSCP_WITH_SQLITE=OFF`, has no SQLite and keeps the store in
`${data-path}/nsclient.db`, as versions before the SQLite store did. On Windows
that is the profile folder of the account that runs `nscp`, so there `nscp
storage` needs `--database <file>` to reach the service's from another account.

- The file is read when the agent starts and written whole when it stops. What
  modules stored since the last start is lost if the agent is killed or
  crashes; a write that asks for a flush writes the whole file at once.
- Nothing expires. A transient write is stored like any other and kept for
  good, and no times are recorded: the storage API answers persistent and 0,
  and `nscp storage list` shows `not recorded`.
- An owner is known by one name only, the alias or, without one, the module
  name (see [Selecting entries](#selecting-entries)).
- `nscp storage` works on it, but the service must be stopped first: see
  [Beside a running agent](#beside-a-running-agent). It is as strict about a
  file that is not there.
- On Unix the file is written readable by its owner only (`0600`).
- Its export can be imported into an SQLite store, see
  [The export format](#the-export-format).
