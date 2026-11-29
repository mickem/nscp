---
title: "Files a caller names are read only if they are regular files: no named pipes or raw devices"
fixed_in: next
severity: "Medium on Windows where callers may pass arguments to check_logfile or the CheckDisk file checks (raw reads of a volume, checks hung on a pipe, and a possible privilege escalation through check_disk_write); not reachable otherwise"
modules: [CheckLogFile, CheckDisk]
action: conditional
---
Several checks open a file whose name the caller passes: `check_logfile
file=`, and in CheckDisk the `md5`/`sha1`/`sha256`/
`sha384`/`sha512`, `line_count` and `version` keywords of `check_files` and
`check_single_file`, as well as the root of `check_largest_files` and the
target of `check_disk_write`. On Windows, a name in the device namespace was
opened like any other path:

- **A raw volume or disk** (`\\.\C:`, `\\.\PhysicalDrive0`). Windows reports
  these as disk files, so `check_logfile` would read the volume itself, with
  every file on it and no ACL in the way - including files a path could not
  reach because another program holds them open exclusively.
- **A named pipe** (`\\.\pipe\<name>`, `\\host\pipe\<name>`, or the same pipe
  as a file on the `IPC$` share, `\\host\IPC$\<name>`). `check_logfile`
  opened files with the C++ runtime's `std::ifstream`, and the CheckDisk
  keywords with `fopen` and `GetFileVersionInfo`. These connect to a pipe
  without quality-of-service flags. The connection is made by the open
  itself, and in CheckDisk already by the `GetFileAttributes` call that
  decides whether the path is a file or a folder. What it is worth to
  whoever created the pipe depends on the check:
    - **A check that only reads** - `check_logfile` and the checksum,
      `line_count` and `version` keywords. With no flags Windows takes the
      client's identity when the client *writes*, so the server of a local
      pipe was refused when it tried to act as a client that never did
      (`ERROR_CANNOT_IMPERSONATE`). It learned that something had connected
      and nothing more. What it could do was hold the check: a read from a
      pipe waits for its server to write, so the check hung for as long as
      the server liked.
    - **The check that writes** - `check_disk_write`. A client which writes
      to a pipe opened that way can be impersonated in full, so if its
      exclusive create reached a pipe, the pipe's server could act as the
      agent's account - `SYSTEM` on a default install. Whether that create
      succeeds against a pipe was not established; the check is treated as
      having been exposed.
    - **A pipe on another machine** (`\\host\…`). Windows ignores the flags
      on the open there, so what the server may do with the connection is
      not the client's to limit, and the logon itself goes to a machine the
      caller chose (see *Which servers a caller may name* below). This case
      was not tested.

The new `check_csv` (not yet in a release) reads through the same reader,
so it ships with these protections.

Reaching any of this needs a caller who chooses the path: NRPE with
`allow arguments = true`, or a REST user not on the no-arguments
[`restricted` role](../setup/securing.md#adding-a-dedicated-user). The
`file access` modes of `[/settings/logfile]` and `[/settings/disk]` default
to `any`, so a default install was exposed wherever such a caller exists.
`predefined` mode was not affected. `allowed` mode would refuse such a path,
but only after resolving it, and on Windows resolving it already opened it.

#### What changed

All of these, and `check_csv`, now go through one reader for caller-named files, which:

- refuses, by name and before anything is opened, paths in the Windows device
  namespace - `\\.\…`, `\\?\…` other than a drive or share path, `\\<host>\pipe\…`,
  `\\<host>\mailslot\…`, `\\<host>\IPC$\…` and the DOS device names (`CON`,
  `NUL`, `COM1`, `COM1:`, …) in any directory - with `Refusing to open <path>:
  it names a device or a pipe, not a file`. `/` and `\`, and a run of either,
  are read as Windows reads them, so `//host//pipe/x` is the same name;
- opens with `SECURITY_IDENTIFICATION`, so the server of a local pipe reached
  some other way (a link) cannot act as the agent even when the client
  writes. Windows ignores that flag for a pipe reached over the network, so
  it is not what protects a UNC path;
- for a UNC path, examines the share before opening anything on it: the root
  of the share is opened (which reaches no pipe, whatever the share is) and
  only a share that is a file system is read from. Where the agent's account
  may not open the root, the server is asked for the share's type. A share
  that is not a file system is refused with `Refusing to open <path>: its
  share is not a file system`, and one that cannot be examined is not opened;
- reads only a regular file, examined on the open handle, and refuses anything
  else with `Not a regular file: <path>`. On Linux and macOS this means
  `check_logfile` now refuses a FIFO (which used to hang the check) and a
  character device such as `/dev/zero` (which it used to read up to
  `max-size`);
- opens with every share flag, so a log the writing program holds open is
  still read, and on Windows passes a UTF-8 file name as UTF-16, so
  `check_logfile` now opens names outside the ANSI code page.

#### Which servers a caller may name

Reading a file on a share is a network logon: the agent authenticates to the
server in the path with its own account, which for a service running as
`SYSTEM` is the machine account. A caller who may name any path may therefore
name any server, and have the agent log on to a machine of the caller's
choosing. This is not new and it is not closed by default, because checking
files on a file server is a legitimate and common use - but it can now be
narrowed. `remote hosts` in `[/settings/logfile]` and `[/settings/disk]` lists
the servers a caller may name in a UNC path:

```ini
[/settings/logfile]
remote hosts = fs01, fs02.example.com
```

`*` (the default) is any server and `none` is no server. In `[/settings/disk]`
it also covers `check_uncpath` and a share named as a drive to
`check_drivesize`. A path is held against the list as written and as it
resolves, so a drive letter mapped to a share, or a link that leads to one,
counts as the server it lands on. It holds whatever `file access` is set to;
a file defined under `[/settings/logfile/files]` or `[/settings/disk/files]`
is the operator's own and is always used. See
[Restricting what a check may read](../concepts/check-access.md#which-servers-a-caller-may-name).

`check_files` appends its `pattern` to the folder it scans, and outside the
restricted modes a pattern may carry separators. The joined search string is
now held to the root that was checked: a pattern which would turn the root
into another server, another share or a device (`path=\ pattern=\server\share\*`)
is refused with `Refusing pattern …`, and a root ending in a separator is no
longer joined with a second one.

The `allowed` mode of `file access` refuses device names before it resolves
them. `check_files`, `check_single_file` and `check_disk_write` refuse such a
path outright (`Refusing <path>: it names a device or a pipe, not a file`),
whatever `ignore-missing` or `empty-state` say, and `check_largest_files`
reports it as not a folder.

`check_disk_write` is the one check that writes, and a client that writes to
a pipe is the one a pipe's server may act as. It now creates, reads back and
deletes its test file through the same reader, with the same limit on the
open, instead of through the C runtime: a client that writes through it gives
a pipe's server its name and nothing else.

**What to do:** upgrade. Until then, on Windows hosts where callers may pass
arguments, set `file access = predefined` in `[/settings/logfile]` and
`[/settings/disk]`, or do not let callers pass arguments to these checks.
After upgrading, on those hosts, set `remote hosts` to the file servers your
checks actually read from, or to `none` if they read local files only.
