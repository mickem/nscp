---
icon: "🔧"
modules: [CheckLogFile, CheckDisk]
action: none
---
**File names outside the ANSI code page work under `file access = allowed`.**
On Windows, the path a restricted `file access` mode resolved came back in the
ANSI code page, so a name the code page cannot spell (`журнал.log` on a
Western European system) was looked up as a different name and reported
missing. The resolver now keeps names in UTF-8 from the request to the open,
for `check_logfile`, `check_csv` and the CheckDisk file checks, and the
real-time log reader opens the name as configured. Nothing to do; `any` mode
and Linux were not affected.
