---
icon: "🍎"
modules: [CheckNet]
action: conditional
---
**`check_connections` counts sockets on macOS.** Nothing to do on Windows or
Linux. On a Mac the check used to answer `UNKNOWN: check_connections is not
implemented on this platform`. It now reads the kernel's TCP and UDP socket
tables (the `pcblist_n` sysctls, which is what `netstat` reads, so connections
made through the userspace network stack are counted too), with the same
buckets, keywords, state names and performance data as elsewhere. It needs no
privilege, so it works as the `_nsclient` service account.

- **A check that was `UNKNOWN` can now alert.** If a Mac already runs
  `check_connections`, its default thresholds take effect: more than 1000
  sockets in total is `WARNING`, more than 2000 `CRITICAL`.
- **State names are the same on every platform.** macOS calls two states
  `SYN_RECEIVED` and `CLOSED`; the check reports them as `SYN_RECV` and
  `CLOSE`, as it does on Linux and Windows, so one filter serves a mixed
  fleet.
- **A dual-stack listener counts as IPv6,** under `tcp6` / `udp6`, as it does
  on Linux.
