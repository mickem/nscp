#### Choosing a mode

`check_network` collects throughput counters from one of two WMI classes.
Which one to use is controlled by the `mode=` argument:

* `interface` (default) — Counters are read from `Win32_PerfRawData_Tcpip_NetworkInterface`.
  This is the historical behaviour and reports one row per *physical* network
  interface. NIC team aggregates (the virtual adapter that represents the team
  as a whole) are **not** visible here, only the underlying physical adapters.
  Use this mode unless you specifically need team statistics — it preserves the
  output that existing dashboards and thresholds were built against.

* `adapter` — Counters are read from `Win32_PerfRawData_Tcpip_NetworkAdapter`.
  This superset also reports the aggregated team adapter (e.g. a row called
  "Production Network" alongside the physical team members), which is what you
  want when monitoring traffic across an LBFO/Switch-Embedded team rather than
  individual ports. Note that the friendly Windows adapter name is used here,
  so interface names may differ slightly from `interface` mode for the same
  physical NIC.

* `both` — Every adapter is reported twice, once from each source. The `source`
  filter keyword (`source = 'interface'` or `source = 'adapter'`) can then be
  used inside warning/critical/filter expressions to distinguish them. This
  mode is mainly useful when you want to alert on the team aggregate *and* the
  individual members from one check.

A `source` filter keyword is available in every mode (its value is the literal
string `interface` or `adapter`), so you can write expressions such as
`source = 'adapter' and throughput > 100000000` to scope thresholds to a particular
source.

##### Identifying teamed adapters

Team aggregates only have perfraw data; they have no matching
`Win32_NetworkAdapter` row, so `MAC`, `speed`, `enabled` and
`net_connection_id` are empty for them. You can identify them with
`MAC = ''` in a filter expression when running in `adapter` or `both` mode.

#### Link speed and percent-usage values are best-effort

The `speed`, `speed_bps`, `usage_in`, `usage_out` and `usage_total`
variables all derive from the Windows `Win32_NetworkAdapter.Speed`
property. That property is the **negotiated link speed**, which is not
always the same thing as the actual usable throughput. The check reports
what Windows tells it; it does not measure the link.

**When the reported speed is unreliable or missing:**

* **Virtual adapters** (VPN tunnels, loopback, Hyper-V vNICs, some VMware
  paravirtual NICs) frequently report `Speed` as "Unknown" or empty. The
  check stores `speed_bps = 0` for those.
* **NIC team aggregates** (visible in `mode=adapter` or `mode=both`) may
  report `0`, `~0ULL`, or an arithmetically inconsistent value depending
  on the driver and team mode (LACP vs switch-independent vs static).
  Sometimes the team aggregate's Speed is the *sum* of member-link speeds;
  sometimes it is a *single* member-link's speed.
* **Wireless adapters** typically report the negotiated PHY rate (for
  example 866 Mbps for 802.11ac). Real-world throughput is usually
  40-60% of that because of MAC overhead, retransmits and rate adaptation,
  so a saturated wireless link may read as ~50% in `usage_*` rather than
  the 100% you'd expect.
* **Drivers that report a stale value** during link renegotiation can
  briefly show the wrong rate immediately after a cable change or
  speed switch.

**Variables affected by this:**

| Variable      | Best-effort behaviour when Speed is unknown                 |
|---------------|-------------------------------------------------------------|
| `speed`       | Raw string from WMI - may be `"Unknown"` or empty           |
| `speed_bps`   | Reads as `0` (the "unknown" sentinel)                       |
| `usage_in`    | Reads as `0` - indistinguishable from a genuinely idle link |
| `usage_out`   | Reads as `0` - indistinguishable from a genuinely idle link |
| `usage_total` | Reads as `0` - indistinguishable from a genuinely idle link |

The byte-rate variables (`received`, `sent`, `throughput`) and their
`*_human` companions are **not** derived from `Speed` and are unaffected
by these caveats. They come straight from
`Win32_PerfRawData_Tcpip_NetworkInterface` / `NetworkAdapter` cumulative
counters.

**Writing reliable percent-based alerts:**

The `0`-when-unknown sentinel was chosen so dashboards and `<`-style
alert rules behave naturally without special-casing. The trade-off is
that an unknown-speed link looks identical to a genuinely idle one. If
you need to distinguish them, filter on `speed_bps > 0` *before*
applying the percent threshold:

```
check_network "filter=speed_bps > 0" \
              "warning=usage_total > 80" \
              "critical=usage_total > 95"
```

For environments where percent thresholds are not viable (mixed wireless,
heavy NIC-team use, lots of virtual adapters), prefer absolute byte-rate
thresholds against `received`/`sent`/`throughput`, scoped to specific
interfaces by name:

```
check_network "filter=name = 'Ethernet 1'" \
              "warning=throughput > 800000000" \
              "critical=throughput > 950000000"
```

Both styles can be combined in a single check by using `filter` to scope
which interfaces participate, then `warning`/`critical` to set the
threshold.

#### Packet, error and discard counters

In addition to the byte-rate counters, `check_network` exposes per-second
packet, error and discard rates. Each is derived from the cumulative 
`Win32_PerfRawData_Tcpip_Network*` counters, so a healthy NIC reports 
approximately `0` errors/discards per second and any sustained non-zero 
rate is an alertable signal. All six emit perfdata. Errors and discards are
never rounded down to nothing: a single one in the sample reads as 1 per second.

| Variable       | Description                            |
|----------------|----------------------------------------|
| `packets_in`   | Packets delivered per second.          |
| `packets_out`  | Packets sent per second.               |
| `errors_in`    | Inbound packet errors per second.      |
| `errors_out`   | Outbound packet errors per second.     |
| `discards_in`  | Inbound packets discarded per second.  |
| `discards_out` | Outbound packets discarded per second. |

```
check_network "filter=name = 'Ethernet 1'" \
              "warning=errors_in > 0 or errors_out > 0" \
              "critical=discards_in > 10 or discards_out > 10"
```

Packets per second have up to three decimals, so a quiet adapter does not read
as an idle one (`received_packets` and `sent_packets` on Linux and macOS). The
other rates are whole numbers.

`packets_in` and `received_packets_total` count the packets that were handed on,
unicast and non-unicast. Discarded and damaged ones are not among them, where
the performance counter `Packets Received/sec` has the discarded ones in it.

The counters those rates are taken from are there as well, as they stand since
boot, under the same names on every platform:

* `received_total` and `sent_total` in bytes, `received_packets_total` and
  `sent_packets_total`;
* `rx_errors`, `tx_errors`, `rx_dropped` and `tx_dropped`.

They only grow, so a threshold on one stays exceeded until the machine is
restarted: alert on the rates and graph the counters. On the first sample after
an adapter appears there is nothing to compare with, and its rates are 0. The
same goes for the sample in which a counter starts over, which those that
Windows keeps in 32 bits do at 4294967296.

#### Linux and macOS

`errors_in`, `errors_out`, `discards_in` and `discards_out` are the errors and
drops per second here too, at least 1 when there was any, and the counters since
boot have the names above. macOS does not count the packets it drops on the way out, so `tx_dropped` and
`discards_out` are 0 there.

#### NIC team membership

When the Windows LBFO WMI provider is available (`ROOT\StandardCimv2\MSFT_NetLbfoTeamMember`),
each adapter is annotated with its team:

| Variable | Description |
|---|---|
| `team` | Name of the NIC team this adapter belongs to. Empty when the adapter is not a team member, or when the LBFO provider is unavailable (client SKUs, older Windows, no teams configured). |
| `team_status` | The raw `MSFT_NetLbfoTeamMember.OperationalStatus` of this team member, rendered as a string. Empty for non-members. |

Team annotation is best-effort and self-disabling: if the provider or namespace
is absent, the fields stay empty and the check does not fail. Use `team != ''`
to scope a check to teamed adapters.

#### macOS

The counters, hardware address and link speed come from the kernel's interface
list (the `NET_RT_IFLIST2` sysctl, the source `netstat` uses) with 64-bit
counters, and `status` from the interface's media state. The loopback is `lo0`.

#### Adding the interfaces up (`total`)

`total` adds one more record, named `total`, that is the sum of the interfaces
the check reports. It answers "how much traffic is this host moving" without
naming interfaces: one that carries nothing adds nothing, so a host with a
dozen unused adapters needs no filter to leave them out.

| `total=`          | Reports                                             |
|-------------------|-----------------------------------------------------|
| `false` (default) | The interfaces, as before                           |
| `true`            | The interfaces, and the total after them            |
| `only`            | The total alone                                     |

The filter still says which interfaces the check is about, so it also says
which ones are added up. It is not applied to the total itself:
`total=only "filter=name != 'lo'"` reports a total of every interface but the
loopback.

A total needs at least one interface to add up. When the filter keeps none, or
the collector has no interfaces to offer, there is no `total` record and the
check answers with its empty state (`empty-state`, critical by default), as it
does without `total`: a monitored interface that goes away must not turn into a
healthy zero. A filter that cannot be evaluated on an interface makes the check
UNKNOWN, with `total=only` as well.

On the total, the byte and packet rates and the error counters are sums.
A sum has no adapter behind it, so `MAC` is empty and there is no link speed:
`usage_in`, `usage_out` and `usage_total` read 0, as for any interface whose
speed is unknown. On Linux and macOS its `link_status` is `up` when at least
one of the interfaces is, `down` when all of them are and `unknown` otherwise.
The `is_total` keyword is 1 on the total and 0 on an interface, for a threshold
that should treat the two differently:

```
check_network total=true "critical=(is_total = 1 and throughput > 100000000) or errors_in > 0"
```

A total hides which interface the traffic is on, and a single failed or
saturated link behind the others. Keep per-interface thresholds for that.

On Windows:

* with `mode=both`, where an interface is listed under both sources, the total
  counts it once, from whichever of its two records the filter keeps;
* with `mode=adapter` or `mode=both`, a NIC team and its members are separate
  records and are all counted. Leave one of them out with the filter, for
  instance `filter=team = ''` to count the team and not its members.

#### Performance data labels for Graphite

On Windows each perfdata label is the adapter's name, the driver's description
of the card: `Realtek PCIe 2.5GbE Family Controller`, `Intel(R) Ethernet
Connection #2`. That is valid perfdata, but Graphite (for example behind
Icinga Web 2) builds its metric paths from the label, and parentheses, `#` and
similar characters in a path make its render requests fail.

`perf-syntax` sets the label. `net_connection_id` is the connection name shown
in *Network Connections* (`Ethernet`, `Ethernet 2`, `Wi-Fi`), which is short
and usually plain. With the default labels:

```
check_network "filter=name like 'Realtek'" "warning=total > 10000000" "critical=total > 100000000"
OK: Realtek USB GbE Family Controller >0B/s <0B/s, Realtek PCIe 2.5GbE Family Controller >0B/s <0B/s|'Realtek USB GbE Family Controller'=0Bps;10000000;100000000 'Realtek PCIe 2.5GbE Family Controller'=0Bps;10000000;100000000
```

With `perf-syntax=%(net_connection_id)`:

```
check_network "filter=name like 'Realtek'" "warning=total > 10000000" "critical=total > 100000000" "perf-syntax=%(net_connection_id)"
OK: Realtek USB GbE Family Controller >0B/s <0B/s, Realtek PCIe 2.5GbE Family Controller >0B/s <0B/s|'Ethernet 2'=0Bps;10000000;100000000 'Ethernet'=0Bps;10000000;100000000
```

Only the labels change; the message still names the adapters. A connection
name can be renamed in Windows, and on a non-English install it is localised
(a Bluetooth connection on a Swedish host is `Bluetooth-nätverksanslutning`),
so rename any connection whose name Graphite would still reject. `%(MAC)` is
another stable choice, if a hardware address is an acceptable metric name.
