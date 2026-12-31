---
icon: "🍎"
modules: [CheckLogFile]
action: none
---
**`CheckLogFile` is now built on macOS.** Nothing to do on Windows or Linux.
The macOS package gains `check_logfile`, `check_csv` and the real-time log
filters, with the same settings and keywords as on the other platforms, so a
Linux `nsclient.ini` works as it is.

- **Log rotation is followed.** The real-time filters watch files with
  `kqueue`. When a log is renamed or deleted and a new file takes its name, the
  new file is watched and read from its start, usually within a second.
- **The agent has to be allowed to read the log.** It runs as `_nsclient`,
  which cannot read every file under `/var/log`.
- **The unified log is not a file.** Most of what macOS itself logs goes to
  the store the `log` command reads, not to `/var/log/system.log`.
