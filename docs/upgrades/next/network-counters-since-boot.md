---
icon: "📈"
modules: [CheckSystem, CheckSystemUnix]
action: none
---
**Network and swap counters since boot.** The rates are unchanged; beside them
there is now what they are taken from.

| Check | New keywords |
|-------|--------------|
| `check_network` | `received_total`, `sent_total`, `received_packets_total`, `sent_packets_total`, `rx_dropped`, `tx_dropped`; on Windows also `rx_errors`, `tx_errors`, on Linux and macOS also `errors_in`, `errors_out`, `discards_in`, `discards_out` per second |
| `check_swap_io` (Linux, macOS) | `swap_in_total_bytes`, `swap_out_total_bytes`; `rates=false` answers with them at once instead of measuring for a second |

- **Metrics.** Each interface publishes them as counters
  (`system_network_received_bytes_total`, ...), and on Linux and macOS so do the
  CPU time (`system_cpu_user_seconds_total`) and the bytes swapped
  (`system_mem_swap_in_bytes_total`), so Prometheus can use `rate()` over any
  period. That is eight more series per interface and three per core; the
  `metrics` settings leave sections out, and `prune metrics = duplicates`
  leaves the traffic and CPU time out of a failure's snapshot.
- **Windows: single errors count.** `errors_in`, `errors_out`, `discards_in` and
  `discards_out` were rounded down over a sample of some twelve seconds, so up to
  eleven errors read as 0. Any at all is now at least 1, on every platform, and a
  threshold such as `errors_in > 0` can trip where it did not.
- **Windows: no false spike.** The first sample after a network adapter
  appeared reported everything the adapter had carried since boot as one
  interval's traffic, and a counter that started over gave a negative rate.
  Both are now 0.
