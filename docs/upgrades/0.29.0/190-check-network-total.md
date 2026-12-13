---
icon: "📊"
modules: [CheckSystem]
action: none
---
**`check_network` can add the interfaces up with `total`.** Nothing to do: the
default is unchanged. `total=true` reports the interfaces and one more record
named `total` that is their sum; `total=only` reports the total alone. The
filter decides which interfaces are added up and is not applied to the total,
so a host with many unused adapters can be checked on its overall traffic
without a filter that names them. The new `is_total` keyword is 1 on that
record. A total of no interfaces is not reported: the check then answers with
its empty state, as it does without `total`. Works on Windows, Linux and macOS.
