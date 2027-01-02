# CheckLogFile

*Available on Windows, Linux only.*

File for checking log files and various other forms of updating text files

## Enable module

To enable this module and allow using the commands you need to add `CheckLogFile = enabled` to the `[/modules]` section in nsclient.ini:

```
[/modules]
CheckLogFile = enabled
```

## Queries

A quick reference for all available queries (check commands) in the CheckLogFile module.

**List of commands:**

A list of all available queries (check commands)

| Command                                  | Description                                                                                              |
|------------------------------------------|----------------------------------------------------------------------------------------------------------|
| [check_csv](#check_csv) *(experimental)* | Read a CSV file and check its rows: the number of rows matching a filter, or the value of a single cell. |
| [check_logfile](#check_logfile)          | Check for errors in log file or generic pattern matching in text files.                                  |

**List of command aliases:**

A list of all short hand aliases for queries (check commands)

| Command      | Description                       |
|--------------|-----------------------------------|
| checklogfile | Alias for: :query:`check_logfile` |

### check_csv

!!! warning "Experimental"

    This check command is experimental: it works, but its options, filter keywords
    and output may change in a future release. Please try it and report
    anything that does not behave the way you expect.

Read a CSV file and check its rows: the number of rows matching a filter, or the value of a single cell.

#### About `check_csv`

`check_csv` reads a CSV file and runs the filter engine over its data rows: each
row is one record, and each column you declare becomes a keyword of that name.
It needs no database engine and no SQL: the two usual ways of checking a CSV are
both expressed with `filter=`, `warning=` and `critical=`:

* **Count matching rows.** Select the rows that are a problem with `filter=`
  and threshold `count` (`critical=count > 0`). With no row matching, the check
  is OK.
* **Threshold one value.** Select a single row with `filter=` and threshold the
  column itself (`warning=WaitingUpdates > 10`). Set `empty-state=unknown` if the
  row being absent is an error.

#### Columns

`columns=` lists the columns in file order, in the shape of an SQL column list:

```
columns=Hostname TEXT, WaitingUpdates INTEGER, Load REAL
```

| Type | Accepted spellings | Behaviour |
|------|--------------------|-----------|
| TEXT | `TEXT`, `VARCHAR(n)`, `CHAR`, `STRING`, or no type | compared as a string |
| INTEGER | `INTEGER`, `INT`, `BIGINT`, `SMALLINT` | compared as a number; an empty or non-numeric cell has no value, renders as `''` and compares false against every number |
| REAL | `REAL`, `FLOAT`, `DOUBLE`, `NUMERIC`, `DECIMAL(p,s)` | compared as a decimal number, also against a whole-number threshold (`Load > 3` is true for 3.75); an empty or non-numeric cell has no value, as for INTEGER, and produces no performance data |

Columns map to fields by position; fields beyond the declared columns are
ignored, and a row with fewer fields has the missing ones empty
(`field_count` tells you how many it had). Without `columns=`, `header=true`
takes the names from the header row, all as TEXT.

A column name must start with a letter and contain only letters, digits and
`_`. It cannot be one of the summary keywords (`count`, `total`, `list`,
`status`, …), the built-in `row`, `field_count` or `values`, or a word of the
filter language (`and`, `like`, …). Names are case-sensitive, so a column
called `Count` or `Status` is fine.

#### Reading the file

* `file=` takes a local path, or on Windows a UNC path
  (`\\server\share\file.csv`), read with the agent's own credentials. On
  Windows the file is opened with every share flag, so an export that is still
  open in the program writing it can be read. There is no network fetch: copy a
  remote CSV to the host, or onto a share, first.
* The format is RFC 4180: a field in quotes may contain the delimiter, line
  breaks and the quote itself written twice (`"say ""hi"""`). A backslash is an
  ordinary character, so Windows paths in cells are read as written. Empty
  lines are skipped.
* `delimiter=` (default `,`; also `tab`, `semicolon`, `pipe`) and `quote=`
  (default `"`, `none` to disable) adapt it to other dialects.
* `skip-lines=` drops lines from the top of the file before it is parsed, such
  as PowerShell's `#TYPE` line or a report title. Every line counts, blank ones
  included, and nothing in a skipped line is interpreted, so a stray quote
  there cannot swallow the rest of the file.
* `encoding=auto` (the default) reads UTF-8, and UTF-16LE or UTF-16BE when the
  file starts with a byte-order mark, as Windows exports often do. Name
  `utf-16le`, `utf-16be`, `utf-8` or `latin1` for a file without one.
* The whole file is read into memory, so it is refused above `max-size`
  (default `16m`). The limit is enforced while reading, not only from the
  size the file reports, and only a regular file is read: a device
  (`/dev/zero`), a FIFO or a Windows named pipe is refused rather than read
  until memory runs out or the other end writes.
* `max-size` is the caller's to pass, so the agent has a ceiling of its own
  that a caller cannot raise: `max csv size` in `[/settings/logfile]` (default
  `64m`). A `max-size` above it, or `max-size=0`, means the ceiling. Raise the
  setting to read a larger export; `max csv size = 0` removes the ceiling.
* Numbers are read with `.` as the decimal separator (and no thousands
  separator), as CSV exports write them, whatever the host's locale is.

Every problem reading or parsing the file — not found, too large, an
unterminated quote, an unknown column in a filter — is reported as UNKNOWN.

#### Access

`check_csv` returns the contents of the file it reads, exactly as
`check_logfile` does, so the two share one gate: `file access` and `allowed
files` in `[/settings/logfile]`, and the names under
`[/settings/logfile/files]`. See
[Restricting what a check may read](../../concepts/check-access.md).

**Jump to section:**

* [Sample Commands](#check_csv_samples)
* [Data sources and privileges](#check_csv_sources)
* [Command-line Arguments](#check_csv_options)
* [Filter keywords](#check_csv_filter_keys)


<a id="check_csv_samples"></a>
#### Sample Commands

The samples below read this file (`updates.csv`):

```
Hostname,WaitingUpdates,RebootRequired
web01,0,False
web02,7,True
db01,23,False
```

**Count the rows that match a filter (row-count mode):**

Alert when any host has updates waiting. Without a `detail-syntax` each
matching row is shown as its declared columns:

```
check_csv file=C:\exports\updates.csv header=true "columns=Hostname TEXT, WaitingUpdates INTEGER, RebootRequired TEXT" "filter=WaitingUpdates > 0" "critical=count > 0"
CRITICAL: Hostname=web02 WaitingUpdates=7 RebootRequired=True, Hostname=db01 WaitingUpdates=23 RebootRequired=False|'count'=2;;0
```

With a friendlier message, warning on one host and critical on more:

```
check_csv file=C:\exports\updates.csv header=true "columns=Hostname TEXT, WaitingUpdates INTEGER, RebootRequired TEXT" "filter=WaitingUpdates > 0" "warning=count > 0" "critical=count > 1" "detail-syntax=%(Hostname) (%(WaitingUpdates))" "top-syntax=%(status): %(count) hosts need updates: %(list)"
CRITICAL: 2 hosts need updates: web02 (7), db01 (23)|'count'=2;0;1
```

Nothing matching is OK:

```
check_csv file=C:\exports\updates.csv header=true "columns=Hostname TEXT, WaitingUpdates INTEGER" "filter=WaitingUpdates > 100" "critical=count > 0"
OK: No rows matched the filter|'count'=0;;0
```

**Threshold a single value (single-value mode):**

Pick one row with `filter=` and put the thresholds on the column. `perf-syntax`
names the performance data after the row:

```
check_csv file=C:\exports\updates.csv header=true "columns=Hostname TEXT, WaitingUpdates INTEGER" "filter=Hostname = 'db01'" "warning=WaitingUpdates > 10" "critical=WaitingUpdates > 50" "detail-syntax=%(Hostname): %(WaitingUpdates) updates waiting" "perf-syntax=%(Hostname)"
WARNING: db01: 23 updates waiting|'db01_WaitingUpdates'=23;10;50
```

When the row may be missing, say what that means with `empty-state`:

```
check_csv file=C:\exports\updates.csv header=true "filter=Hostname = 'web99'" empty-state=unknown
UNKNOWN: No rows matched the filter
```

**Take the column names from the header row:**

Without `columns=` every header becomes a TEXT column, which is enough for
string comparisons:

```
check_csv file=C:\exports\updates.csv header=true "critical=RebootRequired = 'True'" "detail-syntax=%(Hostname) needs a reboot"
CRITICAL: web02 needs a reboot
```

**Read a Windows PowerShell export:**

`Export-Csv -Encoding Unicode` on Windows PowerShell 5 writes UTF-16LE with a
byte-order mark (detected by the default `encoding=auto`) and starts with a
`#TYPE` line, which `skip-lines=1` drops:

```
check_csv file=C:\exports\services.csv skip-lines=1 header=true "critical=Status != 'Running'" "detail-syntax=%(Name) is %(Status)"
CRITICAL: wuauserv is Stopped
```

**Read a CSV from a share (Windows):**

A UNC path is read like any other path, with the agent's own credentials:

```
check_csv "file=\\fileserver\reports\updates.csv" header=true "columns=Hostname, WaitingUpdates INTEGER" "critical=WaitingUpdates > 20"
```

**Check via NRPE:**

```
check_nscp_client --host 192.168.56.103 --command check_csv --argument "file=C:\exports\updates.csv" --argument "header=true" --argument "columns=Hostname, WaitingUpdates INTEGER" --argument "filter=WaitingUpdates > 0" --argument "critical=count > 0"
CRITICAL: Hostname=web02 WaitingUpdates=7, Hostname=db01 WaitingUpdates=23|'count'=2;;0
```



<a id="check_csv_sources"></a>
#### Data sources and privileges

| Platform | Source                                            | Provides       | Privilege   | Notes  |
|----------|---------------------------------------------------|----------------|-------------|--------|
| Windows  | `CreateFileW` + `ReadFile` on a local or UNC path | rows and cells | conditional | note 1 |
| Linux    | `open` + `read` on a local path                   | rows and cells | conditional | note 2 |
| macOS    | `open` + `read` on a local path                   | rows and cells | conditional | note 2 |

1. The agent's account must be able to read the file (for a UNC path, the share). Paths are also held against `file access` in `[/settings/logfile]`. *Without it:* "Failed to open &lt;path&gt;: &lt;error&gt;"
2. The agent's account must be able to read the file. Paths are also held against `file access` in `[/settings/logfile]`. *Without it:* "Failed to open &lt;path&gt;: &lt;error&gt;"

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_csv_options"></a>
#### Command-line Arguments

<a id="check_csv_file"></a>
<a id="check_csv_columns"></a>

        
        
        
        
        
        
        
        
| Option                              | Default Value | Description                                                                                                                                                                                                                                                                                                           |
|-------------------------------------|---------------|-----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| file                                |               | The CSV file to read: a local path, or a UNC path (\\server\share\file.csv) on Windows. Held against 'file access' in [/settings/logfile], like check_logfile.                                                                                                                                                        |
| columns                             |               | The columns, in file order, as an SQL column list: 'Hostname TEXT, WaitingUpdates INTEGER, Load REAL'. Each becomes a keyword of that name and type (TEXT when the type is left out). Fields beyond the declared columns are ignored. When omitted the header row names the columns, all TEXT (requires header=true). |
| [header](#check_csv_header)         | false         | The first row (after skip-lines) is a header, not data. Used for the column names when columns= is not given.                                                                                                                                                                                                         |
| [delimiter](#check_csv_delimiter)   | ,             | The field separator: a single character, or tab, semicolon, comma or pipe.                                                                                                                                                                                                                                            |
| [quote](#check_csv_quote)           | "             | The quote character; a doubled quote inside a quoted field is a literal quote. none disables quoting.                                                                                                                                                                                                                 |
| [encoding](#check_csv_encoding)     | auto          | The text encoding: auto (UTF-8, or UTF-16LE/BE when the file starts with a byte-order mark, as Windows exports often do), utf-8, utf-16le, utf-16be or latin1.                                                                                                                                                        |
| [skip-lines](#check_csv_skip-lines) | 0             | Lines to drop from the top of the file before it is parsed, such as the '#TYPE' line Export-Csv writes on Windows PowerShell 5 or a report title. Every line counts, blank ones included, and nothing in a skipped line is interpreted: a quote there does not open a field.                                          |
| [max-size](#check_csv_max-size)     | 16m           | Refuse a file larger than this, in bytes optionally suffixed k/m/g. The whole file is read into memory. A value above 'max csv size' in [/settings/logfile] (64m unless configured), or 0, means that setting's value.                                                                                                |



<h5 id="check_csv_header">header:</h5>

The first row (after skip-lines) is a header, not data. Used for the column names when columns= is not given.

*Default Value:* `false`

<h5 id="check_csv_delimiter">delimiter:</h5>

The field separator: a single character, or tab, semicolon, comma or pipe.

*Default Value:* `,`

<h5 id="check_csv_quote">quote:</h5>

The quote character; a doubled quote inside a quoted field is a literal quote. none disables quoting.

*Default Value:* `"`

<h5 id="check_csv_encoding">encoding:</h5>

The text encoding: auto (UTF-8, or UTF-16LE/BE when the file starts with a byte-order mark, as Windows exports often do), utf-8, utf-16le, utf-16be or latin1.

*Default Value:* `auto`

<h5 id="check_csv_skip-lines">skip-lines:</h5>

Lines to drop from the top of the file before it is parsed, such as the '#TYPE' line Export-Csv writes on Windows PowerShell 5 or a report title. Every line counts, blank ones included, and nothing in a skipped line is interpreted: a quote there does not open a field.

*Default Value:* `0`

<h5 id="check_csv_max-size">max-size:</h5>

Refuse a file larger than this, in bytes optionally suffixed k/m/g. The whole file is read into memory. A value above 'max csv size' in [/settings/logfile] (64m unless configured), or 0, means that setting's value.

*Default Value:* `16m`


**Common options:**

These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


| Option                                                                                                    | Default Value                         |
|-----------------------------------------------------------------------------------------------------------|---------------------------------------|
| <a id="check_csv_filter"></a>[filter](../common-options.md#filter)                                        |                                       |
| <a id="check_csv_warning"></a>[warning](../common-options.md#warning)                                     |                                       |
| <a id="check_csv_warn"></a>[warn](../common-options.md#warn)                                              |                                       |
| <a id="check_csv_critical"></a>[critical](../common-options.md#critical)                                  |                                       |
| <a id="check_csv_crit"></a>[crit](../common-options.md#crit)                                              |                                       |
| <a id="check_csv_ok"></a>[ok](../common-options.md#ok)                                                    |                                       |
| <a id="check_csv_debug"></a>[debug](../common-options.md#debug)                                           | false                                 |
| <a id="check_csv_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                 |
| <a id="check_csv_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | ok                                    |
| <a id="check_csv_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                       |
| <a id="check_csv_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                 |
| <a id="check_csv_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                     |
| <a id="check_csv_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | %(status): %(problem_list)            |
| <a id="check_csv_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): %(count) rows matched      |
| <a id="check_csv_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | %(status): No rows matched the filter |
| <a id="check_csv_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | %(values)                             |
| <a id="check_csv_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | row_%(row)                            |
| <a id="check_csv_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                 |
| <a id="check_csv_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                       |
| <a id="check_csv_c"></a>[c](../common-options.md#c)                                                       |                                       |
| <a id="check_csv_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                       |
| <a id="check_csv_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                    |
| <a id="check_csv_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                       |
| <a id="check_csv_w"></a>[w](../common-options.md#w)                                                       |                                       |


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_csv_filter_keys"></a>
#### Filter keywords

| Option      | Description                                                                                            |
|-------------|--------------------------------------------------------------------------------------------------------|
| field_count | Number of fields on this row; a row with fewer fields than declared columns has the missing ones empty |
| row         | Number of the data row (1 is the first row after the header)                                           |
| values      | All declared columns of the row as name=value, separated by spaces (the default detail-syntax)         |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_logfile

Check for errors in log file or generic pattern matching in text files.

#### Only checking new lines (`bookmark`)

By default `check_logfile` reads the **entire** file on every run, so a single
`ERROR` line keeps failing the check for as long as it stays in the file. Add
`bookmark` to make the check incremental instead: NSClient++ remembers how far
it read last time and each run only looks at what was appended since.

```
check_logfile file=/var/log/app.log "filter=column1 like 'ERROR'" "warning=count > 0" bookmark=app-errors
```

The name (`app-errors` above) identifies the stored position. Two checks that
use the same name over the same file share one position — the first one to run
consumes the lines. Use distinct names when two checks look for different
things in the same file, or let the name be derived automatically by passing
`bookmark` with no value (`bookmark`, `bookmark=` and `bookmark=auto` all mean
the same thing), which builds it from the file name plus a hash of the
`filter`, `warning` and `critical` expressions:

```
check_logfile file=/var/log/app.log "filter=column1 like 'ERROR'" "warning=count > 0" bookmark
```

Positions are kept per file, so `file=` may be repeated as usual; each file is
tracked on its own. They are kept in the agent's store, `${storage-path}/nsclient.sqlite3`,
written when NSClient++ shuts down and restored on start, so a restart does not re-report
everything.

Because an automatic name covers the expressions, editing the filter starts a
new position (and the file is read in full once more) and leaves the old one
behind in the store. Prefer an explicit name for checks whose filter changes
often, or which are generated with varying arguments.

Behaviour worth knowing:

* **The first check of a file reads it in full.** Only from the second check on
  is the check incremental. This is deliberate — entries that were already in
  the file when monitoring started are reported rather than silently dropped.
* **An unterminated last line is held back.** If the file ends mid-line (the
  writer has not written the `line-split` terminator yet) that fragment is not
  reported, and the position stays in front of it. The line is reported once,
  in full, by the check that sees its terminator. Without a bookmark the
  fragment is reported as-is, and again once it is complete.
* **Rotation and truncation are detected.** If the file is shorter than the
  stored position, or the first bytes of the file no longer match what was
  there before (a rotated or re-created file, `copytruncate`, a daily file
  under a fixed name), the file is read from the beginning again. Rotation to a
  *different* name is not followed: point the check at the name that keeps
  receiving new lines.
* **A failing check moves nothing.** If any of the files cannot be read the
  check returns an error and every position stays where it was, so the lines
  which were read on the way are reported by the next successful check instead
  of vanishing with the error.
* **A quiet check is OK, not UNKNOWN.** When nothing new arrived the result is
  the empty state (`%(status): Nothing found`), which is OK by default; use
  `empty-state=` to change it.
* **Checks without `bookmark` are unaffected.** They neither read nor advance
  any stored position, so an ad-hoc full scan can be run at any time without
  disturbing a bookmarked check.

Before you switch a check over to `bookmark`, know what you are trading a
re-reported line for:

* **A line is consumed when the check runs, not when its result arrives.** With
  a bookmark the position moves as soon as the lines have been read. If the
  result is submitted passively (NSCA, NRDP, …) and that submission fails, the
  lines it described are not reported again by the next check. An actively
  polled check is not exposed to this: the position moves as the poller
  receives the answer.
* **Positions are saved when NSClient++ shuts down.** A crash, a killed
  service or a power loss therefore rewinds every bookmark to where it was when
  the service last stopped cleanly, and the lines written since are reported
  again. They are never lost, only repeated.
* **A last line without its terminator is never reported on its own.** This is
  the flip side of holding back half-written lines: a file which is written in
  one go and does not end with `line-split` keeps its final line unreported
  until something appends to the file. Without a bookmark that line is reported
  on every check as before.
* **`${total}` counts what the check looked at.** With a bookmark that is the
  lines added since the previous run — not the number of lines in the file.
  `${count}` is, as always, how many of them matched the filter.
* **The number of remembered positions is capped** (at 1000 file/bookmark
  pairs, which no ordinary configuration comes close to). If a host generates
  bookmark names — a script which puts a timestamp in the name, or automatic
  names for a filter which keeps changing — the least recently used positions
  are dropped, and the files they tracked are read in full the next time that
  name shows up. A dropped position is also cleared from the store on the
  next shutdown, so the store does not grow forever.

Real-time monitoring (`/settings/logfile/real-time/checks`) is the other way to
get each line reported once; it pushes results as lines are written instead of
being polled. `bookmark` is the polled equivalent and needs no configuration on
the agent.

#### Only checking the newest lines (`max-lines`, `newest`)

`max-lines=N` limits the check to the newest `N` lines of each file. Everything
else follows from that: `${total}` counts what was examined, not what the file
holds, and only the selected lines can match the filter.

```
check_logfile file=/var/log/app.log "filter=column1 like 'ERROR'" "warning=count > 0" max-lines=100
```

The limit is per file, so a check with several `file=` arguments takes the
newest `N` lines of each of them.

`newest` says which end of the file the newest line is at:

| Value  | Meaning                                                                       |
|--------|-------------------------------------------------------------------------------|
| `last` | Lines are appended (the default, and what almost every machine-written log does). `max-lines` takes them from the end of the file. |
| `first`| The file is rewritten with the newest line at the top, as hand-maintained changelogs often are. `max-lines` takes them from the start of the file. |

Whichever end they come from, the selected lines are reported in the order they
appear in the file, so `%(list)` reads the way the file does.

Behaviour worth knowing:

* **Only the wanted part of the file is read.** The check seeks to the newest
  `N` lines instead of loading the whole file, so `max-lines` is a cheap way to
  look at the tail of a very large log. (A `line-split` value which can overlap
  itself, such as `aaa` or `--`, cannot be located from the end; those files are
  read in full and the surplus lines are dropped afterwards. The result is the
  same either way.)
* **`max-lines` combines with `bookmark`.** The bookmark still decides which
  lines are new, and the limit then caps how many of them are reported — useful
  when an application can dump thousands of lines at once. The lines dropped by
  the limit are *consumed*: they are not reported by a later check either, since
  the stored position moves past everything that was read.
* **`newest=first` cannot be combined with `bookmark`.** A file which is
  rewritten from the top has no stable position to resume from — its first bytes
  change on every write, so the bookmark would detect a "new" file and re-read
  it in full every single time. The check reports this as an error rather than
  doing it quietly.
* **An unterminated last line still counts as a line.** Without a bookmark the
  trailing fragment is one of the `N`; with a bookmark it is held back as usual.

#### How much is read at once (`max-size`)

The file is matched in memory, so one call is bounded by `max-size` (default
`64m`, `0` for no limit). It accepts a size suffix: `512k`, `64m`, `2g`.

The limit means two different things depending on whether the check is
incremental:

* **With a `bookmark` it is pacing, and nothing is lost.** The check reads up to
  `max-size` of whatever is pending, cuts back to the last complete line so a
  record is never split, and moves the stored position over what it read. The
  next check continues from there, so a large backlog is worked through over
  several runs rather than in one.
* **Without a `bookmark` a file over the limit is an error.** There is no
  position to resume from, so reading a prefix and reporting on it would answer
  a different question than the one asked, quietly. The check returns UNKNOWN
  naming the file and the three ways out: add `bookmark=auto`, add `max-lines`,
  or raise `max-size`.

```
check_logfile "file=/var/log/huge.log" "filter=column1 like 'ERROR'" "max-size=1m"
UNKNOWN: File is larger than max-size (1m): /var/log/huge.log. Without a bookmark the whole file has to be held in memory, so this check reads nothing rather than half of it. Add bookmark=auto to read only what is new, add max-lines to read only the newest lines, or raise max-size.
```

Raising it is the wrong first answer for a log that grows: a bookmark is what
you want, and it reports each line once instead of re-reporting the file on
every run.

**Jump to section:**

* [Sample Commands](#check_logfile_samples)
* [Data sources and privileges](#check_logfile_sources)
* [Command-line Arguments](#check_logfile_options)
* [Filter keywords](#check_logfile_filter_keys)


<a id="check_logfile_samples"></a>
#### Sample Commands

**Find errors in a log file**

Given `/var/log/app.log`:

```
app started
ERROR failed to connect to db
INFO retrying
ERROR failed to connect to db
```

```
check_logfile file=/var/log/app.log "filter=column1 like 'ERROR'" "warning=count > 0" "critical=count > 3"
2/4 (ERROR failed to connect to db, ERROR failed to connect to db)|'count'=2;0;3
```

`${count}` is the number of matching lines, `${total}` the number of lines read.

**Only report lines added since the last check (`bookmark`)**

The first check reads the whole file:

```
check_logfile file=/var/log/app.log "filter=column1 like 'ERROR'" "warning=count > 0" bookmark=app-errors
2/4 (ERROR failed to connect to db, ERROR failed to connect to db)|'count'=2;0;0
```

Running it again with nothing appended reports nothing — the two errors are not
raised over and over:

```
check_logfile file=/var/log/app.log "filter=column1 like 'ERROR'" "warning=count > 0" bookmark=app-errors
OK: Nothing found|'count'=0;0;0
```

After `ERROR disk full` is appended, only that line is considered:

```
check_logfile file=/var/log/app.log "filter=column1 like 'ERROR'" "warning=count > 0" bookmark=app-errors
1/1 (ERROR disk full)|'count'=1;0;0
```

**Let the bookmark name itself be derived**

`bookmark` without a value derives the name from the file and the filter /
warning / critical expressions, which keeps this check from consuming the lines
of the `app-errors` check above (it starts from the beginning, since this name
has not seen the file before):

```
check_logfile file=/var/log/app.log "filter=column1 like 'ERROR'" "warning=count > 0" bookmark
3/5 (ERROR failed to connect to db, ERROR failed to connect to db, ERROR disk full)|'count'=3;0;0
```

`bookmark=` (an empty value) and `bookmark=auto` are spelled differently by
different transports but mean exactly this.

**Watch several files with one check**

Each file keeps its own position; the counts are aggregated. A fresh bookmark
name starts by reading both files in full:

```
check_logfile file=/var/log/app.log file=/var/log/worker.log "filter=column1 like 'ERROR'" "warning=count > 0" bookmark=all-errors
4/7 (ERROR failed to connect to db, ERROR failed to connect to db, ERROR disk full, ERROR queue stalled)|'count'=4;0;0
```

Afterwards only the file that actually grew contributes:

```
check_logfile file=/var/log/app.log file=/var/log/worker.log "filter=column1 like 'ERROR'" "warning=count > 0" bookmark=all-errors
1/1 (ERROR queue stalled again)|'count'=1;0;0
```

**Only look at the newest lines (`max-lines`)**

Given `/var/log/app.log`:

```
app started
ERROR failed to connect to db
INFO retrying
ERROR failed to connect to db
INFO recovered
ERROR disk full
```

Without a limit every line is read:

```
check_logfile file=/var/log/app.log "filter=column1 like 'ERROR'" "warning=count > 0"
3/6 (ERROR failed to connect to db, ERROR failed to connect to db, ERROR disk full)|'count'=3;0;0
```

With `max-lines=3` only the last three lines are examined — `${total}` drops to
3 and the older error is out of scope:

```
check_logfile file=/var/log/app.log "filter=column1 like 'ERROR'" "warning=count > 0" max-lines=3
2/3 (ERROR failed to connect to db, ERROR disk full)|'count'=2;0;0
```

**Files whose newest line is at the top (`newest=first`)**

Given a hand-maintained `/var/log/deploy-changelog.txt` where each new entry is
added at the top:

```
2018-07-20 deploy 42 FAILED rollback started
2018-07-19 deploy 41 ok
2018-07-18 deploy 40 ok
2018-07-17 deploy 39 FAILED disk full
```

`newest=first` makes `max-lines` count from the top of the file, so only the two
most recent deploys are checked:

```
check_logfile file=/var/log/deploy-changelog.txt "filter=column1 like 'FAILED'" "warning=count > 0" max-lines=2 newest=first
1/2 (2018-07-20 deploy 42 FAILED rollback started)|'count'=1;0;0
```

Without the limit `newest=first` changes nothing — the whole file is read either
way:

```
check_logfile file=/var/log/deploy-changelog.txt "filter=column1 like 'FAILED'" "warning=count > 0" newest=first
2/4 (2018-07-20 deploy 42 FAILED rollback started, 2018-07-17 deploy 39 FAILED disk full)|'count'=2;0;0
```

**Report a quiet check as something other than OK**

```
check_logfile file=/var/log/app.log "filter=column1 like 'ERROR'" "warning=count > 0" bookmark=app-errors empty-state=unknown
UNKNOWN: Nothing found|'count'=0;0;0
```



<a id="check_logfile_sources"></a>
#### Data sources and privileges

| Platform | Source                                            | Provides                            | Privilege   | Notes  |
|----------|---------------------------------------------------|-------------------------------------|-------------|--------|
| Windows  | The named text file(s), read with `std::ifstream` | lines and their split columns       | conditional | note 1 |
| Windows  | Agent storage (`logfile.bookmarks` context)       | the resume position for `bookmark=` | none        |        |
| Linux    | The named text file(s), read with `std::ifstream` | lines and their split columns       | conditional | note 1 |
| Linux    | Agent storage (`logfile.bookmarks` context)       | the resume position for `bookmark=` | none        |        |
| macOS    | The named text file(s), read with `std::ifstream` | lines and their split columns       | conditional | note 1 |
| macOS    | Agent storage (`logfile.bookmarks` context)       | the resume position for `bookmark=` | none        |        |

1. The agent's account must be able to read each file. Paths are also held against `file access` in `[/settings/logfile]`. *Without it:* "Failed to open file: &lt;path&gt;"

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_logfile_options"></a>
#### Command-line Arguments

<a id="check_logfile_split"></a>
<a id="check_logfile_files"></a>

        
        
        
        
        
        
        
        
        
| Option                                      | Default Value | Description                                                                                                                                                                                                                                               |
|---------------------------------------------|---------------|-----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| [line-split](#check_logfile_line-split)     | \n            | Character string used to split a file into several lines (default `\n`).                                                                                                                                                                                  |
| [column-split](#check_logfile_column-split) | \t            | Character string to split a line into several columns (default \t)                                                                                                                                                                                        |
| split                                       |               | Alias for split-column                                                                                                                                                                                                                                    |
| [file](#check_logfile_file)                 |               | File to read (can be specified multiple times to check multiple files.                                                                                                                                                                                    |
| files                                       |               | A comma separated list of files to scan (same as file except a list)                                                                                                                                                                                      |
| [bookmark](#check_logfile_bookmark)         | auto          | Only scan lines added since the last check with the same bookmark name.                                                                                                                                                                                   |
| [max-lines](#check_logfile_max-lines)       | 0             | Only examine the newest <N> lines of each file (0, the default, means every line).                                                                                                                                                                        |
| [max-size](#check_logfile_max-size)         | 64m           | Most bytes of a single file this check reads into memory at once (0 means no limit).                                                                                                                                                                      |
| [newest](#check_logfile_newest)             | last          | Which end of the file holds the newest line: `last` (the default: lines are appended, as with most machine-written logs) or `first` (the file is rewritten with the newest line at the top, which is common in hand-maintained files such as changelogs). |



<h5 id="check_logfile_line-split">line-split:</h5>

Character string used to split a file into several lines (default `\n`).
The escape sequences `\n` and `\t` are translated to LF and TAB respectively; all other characters are taken literally. Multi-character delimiters are supported (for example `\r\n` to split strictly on CRLF, or `|||` for a  custom separator). Setting `line-split` to an empty value (`line-split=`) makes the entire file content available as a single record, which is useful together with a multi-line regular-expression filter.\nWhen the chosen delimiter ends with `
`, a trailing carriage return is stripped from each record so that files with CRLF line endings produce clean lines.

*Default Value:* `\n`

<h5 id="check_logfile_column-split">column-split:</h5>

Character string to split a line into several columns (default \t)

*Default Value:* `\t`

<h5 id="check_logfile_file">file:</h5>

File to read (can be specified multiple times to check multiple files.
Notice that specifying multiple files will create an aggregate set it will not check each file individually.
In other words if one file contains an error the entire check will result in error or if you check the count it is the global count which is used.
Which files may be named here is governed by 'file access' in [/settings/logfile]: by default any path is read, but an operator can restrict this to a list of allowed paths or to names predefined in [/settings/logfile/files], in which case this takes such a name.


<h5 id="check_logfile_bookmark">bookmark:</h5>

Only scan lines added since the last check with the same bookmark name.
NSClient++ remembers, per file and per bookmark, how far it read last time and resumes from there, so a line is reported once instead of on every check. The first check of a file reads it in full; a file which is truncated, rotated or replaced is detected (via its size and a fingerprint of its first bytes) and read from the beginning again. A trailing line which is not yet terminated by line-split is held back until it is complete, so half-written lines are never reported twice.
If you set this to auto (or leave the value empty) the bookmark name is derived from the file name together with a hash of your filter, warning and critical expressions, which keeps unrelated checks of the same file from consuming each other's lines. Use an explicit name to share (or separate) positions deliberately. Positions are persisted when NSClient++ shuts down and restored on start; the newest ones are kept if more than a thousand accumulate.

*Default Value:* `auto`

<h5 id="check_logfile_max-lines">max-lines:</h5>

Only examine the newest <N> lines of each file (0, the default, means every line).
The limit is applied per file, after any bookmark: with a bookmark the check still only sees lines added since the last check, and this caps how many of them are reported when a burst of lines was written at once. The lines dropped by the limit are never reported later either - the bookmark moves past everything which was read.
Which end of the file holds the newest lines is controlled by `newest`.

*Default Value:* `0`

<h5 id="check_logfile_max-size">max-size:</h5>

Most bytes of a single file this check reads into memory at once (0 means no limit).
A file is matched in memory, so without a ceiling one call at the default `max-lines=0` with no bookmark reads the whole target - which the caller names - and does file-sized matching work on it. Accepts a size suffix (`512k`, `64m`, `2g`).
With a bookmark the limit is a pacing device and nothing is lost: the check consumes up to this much per run, the position advances over what it read, and the next run continues - a large backlog is worked through over several checks. Without a bookmark there is no position to resume from, so a file larger than the limit is reported as UNKNOWN instead of being silently half-read; add a `bookmark`, a `max-lines`, or raise this.

*Default Value:* `64m`

<h5 id="check_logfile_newest">newest:</h5>

Which end of the file holds the newest line: `last` (the default: lines are appended, as with most machine-written logs) or `first` (the file is rewritten with the newest line at the top, which is common in hand-maintained files such as changelogs).
This only decides which end `max-lines` counts from; lines are always reported in the order they appear in the file. `newest=first` cannot be combined with `bookmark`, since a file which is rewritten from the top has no stable position to resume from.

*Default Value:* `last`


**Common options:**

These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


| Option                                                                                                        | Default Value                       |
|---------------------------------------------------------------------------------------------------------------|-------------------------------------|
| <a id="check_logfile_filter"></a>[filter](../common-options.md#filter)                                        |                                     |
| <a id="check_logfile_warning"></a>[warning](../common-options.md#warning)                                     |                                     |
| <a id="check_logfile_warn"></a>[warn](../common-options.md#warn)                                              |                                     |
| <a id="check_logfile_critical"></a>[critical](../common-options.md#critical)                                  |                                     |
| <a id="check_logfile_crit"></a>[crit](../common-options.md#crit)                                              |                                     |
| <a id="check_logfile_ok"></a>[ok](../common-options.md#ok)                                                    |                                     |
| <a id="check_logfile_debug"></a>[debug](../common-options.md#debug)                                           | false                               |
| <a id="check_logfile_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                               |
| <a id="check_logfile_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | ignored                             |
| <a id="check_logfile_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                     |
| <a id="check_logfile_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                               |
| <a id="check_logfile_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                   |
| <a id="check_logfile_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${count}/${total} (${problem_list}) |
| <a id="check_logfile_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               |                                     |
| <a id="check_logfile_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | %(status): Nothing found            |
| <a id="check_logfile_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${column1}                          |
| <a id="check_logfile_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${column1}                          |
| <a id="check_logfile_show-query"></a>[show-query](../common-options.md#show-query)                            | false                               |
| <a id="check_logfile_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                     |
| <a id="check_logfile_c"></a>[c](../common-options.md#c)                                                       |                                     |
| <a id="check_logfile_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                     |
| <a id="check_logfile_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                  |
| <a id="check_logfile_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                     |
| <a id="check_logfile_w"></a>[w](../common-options.md#w)                                                       |                                     |


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_logfile_filter_keys"></a>
#### Filter keywords

| Option   | Description                                   |
|----------|-----------------------------------------------|
| column() | Fetch the value from the given column number. |
| column1  | The value in the first column                 |
| column2  | The value in the second column                |
| column3  | The value in the third column                 |
| column4  | The value in the 4:th column                  |
| column5  | The value in the 5:th column                  |
| column6  | The value in the 6:th column                  |
| column7  | The value in the 7:th column                  |
| column8  | The value in the 8:th column                  |
| column9  | The value in the 9:th column                  |
| file     | The name of the file                          |
| filename | The name of the file                          |
| line     | Match the content of an entire line           |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

## Configuration

| Path / Section                                           | Description          |
|----------------------------------------------------------|----------------------|
| [/settings/logfile](#/settings/logfile)                  |                      |
| [/settings/logfile/files](#predefined-log-files)         | PREDEFINED LOG FILES |
| [/settings/logfile/real-time](#real-time-filtering)      | Real-time filtering  |
| [/settings/logfile/real-time/checks](#real-time-filters) | Real-time filters    |


### /settings/logfile <a id="/settings/logfile"></a>



| Key                                 | Default Value | Description       |
|-------------------------------------|---------------|-------------------|
| [allowed files](#allowed-log-files) |               | ALLOWED LOG FILES |
| [file access](#file-access-mode)    | any           | FILE ACCESS MODE  |
| [max csv size](#largest-csv-file)   | 64m           | LARGEST CSV FILE  |


```ini
# 
[/settings/logfile]
file access=any
max csv size=64m
```

#### ALLOWED LOG FILES <a id="/settings/logfile/allowed files"></a>

Comma separated list of files check_logfile and check_csv may read when 'file access' is set to allowed.
An entry naming a directory (or a path which does not exist yet) allows every file beneath it at any depth; an entry naming an existing file is that single file; an entry containing * or ? is a wildcard matched against the whole path, where * and ? do not cross a directory separator and ** does. Paths are resolved (\`..\` is flattened and symbolic links and junctions are followed) before they are matched, so a link planted inside an allowed directory does not widen it.


| Key            | Description                             |
|----------------|-----------------------------------------|
| Path:          | [/settings/logfile](#/settings/logfile) |
| Key:           | allowed files                           |
| Default value: | _N/A_                                   |


**Sample:**

```
[/settings/logfile]
# ALLOWED LOG FILES
allowed files=
```

#### FILE ACCESS MODE <a id="/settings/logfile/file access"></a>

Which files a caller may ask check_logfile and check_csv to read: any (the default - any path the caller names, which is how every earlier release behaved), allowed (only paths matching 'allowed files') or predefined (only names defined in the [/settings/logfile/files] section).
Both read the file they are given with the privileges of the agent and return its contents, so on a host where callers may pass arguments (NRPE with 'allow arguments', or the REST API) this decides how much of the machine a check can read. See the 'Restricting what a check may read' section of the documentation.


| Key            | Description                             |
|----------------|-----------------------------------------|
| Path:          | [/settings/logfile](#/settings/logfile) |
| Key:           | file access                             |
| Default value: | `any`                                   |


**Sample:**

```
[/settings/logfile]
# FILE ACCESS MODE
file access=any
```

#### LARGEST CSV FILE <a id="/settings/logfile/max csv size"></a>

The largest file check_csv reads, as a byte count with an optional k, m or g unit (\`512k\`, \`64m\`). check_csv holds the whole file in memory, and the max-size option that bounds it is the caller's to pass, so this is the ceiling a caller cannot raise: a max-size above it, or max-size=0, means this value. 0 removes the ceiling. A value which cannot be read is logged and the default used.


| Key            | Description                             |
|----------------|-----------------------------------------|
| Path:          | [/settings/logfile](#/settings/logfile) |
| Key:           | max csv size                            |
| Default value: | `64m`                                   |


**Sample:**

```
[/settings/logfile]
# LARGEST CSV FILE
max csv size=64m
```

### PREDEFINED LOG FILES <a id="/settings/logfile/files"></a>

Log files (and CSV files) which check_logfile and check_csv may read by name, as <name> = <path>.
A name defined here can be used as file=<name> in any access mode, and is the only thing accepted when 'file access' is set to predefined.



```ini
# Log files (and CSV files) which check_logfile and check_csv may read by name, as <name> = <path>.
[/settings/logfile/files]
```

### Real-time filtering <a id="/settings/logfile/real-time"></a>

A set of options to configure the real time checks

| Key                   | Default Value | Description |
|-----------------------|---------------|-------------|
| [enabled](#real-time) | false         | Real time   |


```ini
# A set of options to configure the real time checks
[/settings/logfile/real-time]
enabled=false
```

#### Real time <a id="/settings/logfile/real-time/enabled"></a>

Spawns a background thread which waits for file changes.


| Key            | Description                                                 |
|----------------|-------------------------------------------------------------|
| Path:          | [/settings/logfile/real-time](#/settings/logfile/real-time) |
| Key:           | enabled                                                     |
| Default value: | `false`                                                     |


**Sample:**

```
[/settings/logfile/real-time]
# Real time
enabled=false
```

### Real-time filters <a id="/settings/logfile/real-time/checks"></a>

A set of filters to use in real-time mode


This is a section of objects. This means that you will create objects below this point by adding sections which all look the same.


**Keys:**


| Key                 | Default Value             | Description         |
|---------------------|---------------------------|---------------------|
| byte unit           |                           | BYTE UNIT           |
| column split        |                           | COLUMN SPLIT        |
| column-split        |                           | COLUMN SPLIT        |
| command             |                           | COMMAND NAME        |
| critical            |                           | CRITICAL FILTER     |
| debug               |                           | DEBUG               |
| decimal separator   |                           | DECIMAL SEPARATOR   |
| decimals            | -1                        | DECIMALS            |
| destination         |                           | DESTINATION         |
| detail syntax       |                           | SYNTAX              |
| empty message       | eventlog found no records | EMPTY MESSAGE       |
| escape html         |                           | ESCAPE HTML         |
| file                |                           | FILE                |
| files               |                           | FILES               |
| filter              |                           | FILTER              |
| list separator      |                           | LIST SEPARATOR      |
| maximum age         | 5m                        | MAXIMUM AGE         |
| ok                  |                           | OK FILTER           |
| ok syntax           |                           | SYNTAX              |
| perf config         |                           | PERF CONFIG         |
| read entire file    |                           | read entire file    |
| run on startup      |                           | RUN ON STARTUP      |
| severity            |                           | SEVERITY            |
| silent period       | false                     | Silent period       |
| source id           |                           | SOURCE ID           |
| target              |                           | DESTINATION         |
| target id           |                           | TARGET ID           |
| thousands separator |                           | THOUSANDS SEPARATOR |
| top syntax          |                           | SYNTAX              |
| warning             |                           | WARNING FILTER      |


**Sample:**

```ini
# An example of a Real-time filters section
[/settings/logfile/real-time/checks/sample]
#byte unit=...
#column split=...
#column-split=...
#command=...
#critical=...
#debug=...
#decimal separator=...
decimals=-1
#destination=...
#detail syntax=...
empty message=eventlog found no records
#escape html=...
#file=...
#files=...
#filter=...
#list separator=...
maximum age=5m
#ok=...
#ok syntax=...
#perf config=...
#read entire file=...
#run on startup=...
#severity=...
silent period=false
#source id=...
#target=...
#target id=...
#thousands separator=...
#top syntax=...
#warning=...

```





