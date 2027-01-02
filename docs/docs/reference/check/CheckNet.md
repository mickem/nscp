# CheckNet

Network related checks such as check_ping, check_tcp, check_dns, check_http, check_connections and check_ntp_offset.

#### Choosing the IP version (`address-family`)

Every network check in this module accepts an `address-family` argument that
pins which IP version it uses:

| Value  | Aliases              | Meaning                                                     |
|--------|----------------------|-------------------------------------------------------------|
| `any`  | `both`, `unspec`, `` | **Default.** Let the resolver choose (the historic behaviour). |
| `ipv4` | `4`, `v4`, `inet`    | Resolve and connect over IPv4 only.                          |
| `ipv6` | `6`, `v6`, `inet6`   | Resolve and connect over IPv6 only.                          |

Values are case-insensitive. Anything else is rejected with
`Invalid address-family: <value>` rather than silently falling back to `any` —
a typo must not quietly stop testing the family you asked for.

Supported by `check_ping`, `check_tcp`, `check_ssh`, `check_http`, `check_dns`
and `check_ntp_offset`.

On a dual-stack host the default leaves the choice to the resolver, so a check
that passes tells you *one* of the two stacks works, not which. Pinning the
family is what turns that into an assertion:

```
check_ssh host=srv.example.com address-family=ipv6
OK: localhost:22 ok in 1ms
```

```
check_http url=http://srv.example.com/health address-family=ipv6
OK: http://srv.example.com/health -> 200 ok (2B in 3ms)
```

Run the same check twice — once per family — to monitor both paths
independently. A host with no address in the requested family fails rather than
falling back:

```
check_tcp host=v6-only.example.com port=443 address-family=ipv4
CRITICAL: v6-only.example.com:443 resolve_failed in 0ms
```

The failure is `resolve_failed`, not `refused`: with the family pinned there is
no address to connect to, so the check never gets as far as a connection
attempt. "The name exists but has nothing in this family" is the answer being
asked for here, not an internal error.

For `check_dns` the flag selects how the **DNS server** is reached, which is
independent of the record `type=` being queried — you can ask an IPv6-reachable
server for an A record. When no `server=` is given and the type is A/AAAA (the
system-resolver path), it additionally restricts the answer to that family.

```
check_dns host=example.com server=2001:db8::53 address-family=ipv6
OK: example.com -> 10.1.2.3 (1) in 0ms [ok]
```

`check_dns` and `check_ntp_offset` were previously IPv4-only regardless of the
server address; they now open the socket in whichever family the server
resolves to, so an IPv6 DNS or NTP server is reachable at all.

#### IPv6 literals in URLs

`check_http` accepts a bracketed IPv6 literal, as required by RFC 3986:

```
check_http url=http://[::1]:8080/health
OK: http://[::1]:8080/health -> 200 ok (2B in 1ms)
```

The brackets are part of the URL syntax (an unbracketed `::1` is ambiguous with
the `host:port` separator) and are kept in the `Host:` header, while the `host`
keyword reports the bare address.

#### A note on `check_ping`

`check_ping` uses ICMP echo, and ICMPv4 and ICMPv6 are separate protocols
rather than two modes of one: with `address-family=ipv6` the check sends an
ICMPv6 echo request (type 128) on an ICMPv6 socket. Two consequences:

* The `ttl` field is not populated over IPv6. The IPv6 hop limit is only
  available through ancillary data the check does not request, so it reports
  `-1` there instead of an invented value. `-1` is the "not known" marker
  generally — an unanswered host reports it too, and the `total` row ignores
  those rather than letting them win its minimum.
* Both families need the same kind of socket. Windows needs Administrator for
  it. Linux and macOS need root (or `CAP_NET_RAW` on Linux) for a raw socket,
  and the check falls back to an unprivileged datagram ICMP socket when it is
  refused one - see *Privileges* on `check_ping`.


## Enable module

To enable this module and allow using the commands you need to add `CheckNet = enabled` to the `[/modules]` section in nsclient.ini:

```
[/modules]
CheckNet = enabled
```

## Queries

A quick reference for all available queries (check commands) in the CheckNet module.

**List of commands:**

A list of all available queries (check commands)

| Command                                                                  | Description                                                                                                      |
|--------------------------------------------------------------------------|------------------------------------------------------------------------------------------------------------------|
| [check_apache_status](#check_apache_status) *(experimental)*             | Check an Apache httpd server via its mod_status page (server-status?auto).                                       |
| [check_connections](#check_connections)                                  | Count active TCP/UDP connections and report counts per protocol and TCP state.                                   |
| [check_dns](#check_dns)                                                  | Resolve a host name and check the response time and resulting addresses.                                         |
| [check_domain](#check_domain) *(experimental)*                           | Check registered domain expiration over RDAP with optional WHOIS fallback.                                       |
| [check_http](#check_http)                                                | Send an HTTP/HTTPS request and check the response status, time, size and body.                                   |
| [check_jvm](#check_jvm) *(experimental)*                                 | Check a Java application (heap, threads, garbage collection, MBean attributes) over JMX through a Jolokia agent. |
| [check_nginx_status](#check_nginx_status) *(experimental)*               | Check an NGINX server via its stub_status page.                                                                  |
| [check_nsclient_web_online](#check_nsclient_web_online) *(experimental)* | Query the REST API of a remote NSClient++ agent (reachability or a remote check).                                |
| [check_ntp_offset](#check_ntp_offset)                                    | Query an NTP server and check the offset between the local clock and the server.                                 |
| [check_phpfpm_status](#check_phpfpm_status) *(experimental)*             | Check a PHP-FPM pool via its status page.                                                                        |
| [check_ping](#check_ping)                                                | Ping another host and check the result.                                                                          |
| [check_radius](#check_radius) *(experimental)*                           | Probe RADIUS authentication or responsiveness with authenticated UDP replies.                                    |
| [check_ssh](#check_ssh) *(experimental)*                                 | Connect to an SSH port and verify the server presents a valid SSH banner.                                        |
| [check_tcp](#check_tcp)                                                  | Connect to a TCP port and optionally send/expect data to check that a service is reachable.                      |
| [check_tomcat_status](#check_tomcat_status) *(experimental)*             | Check an Apache Tomcat server via the manager status page (XML).                                                 |

### check_apache_status

!!! warning "Experimental"

    This check command is experimental: it works, but its options, filter keywords
    and output may change in a future release. Please try it and report
    anything that does not behave the way you expect.

Check an Apache httpd server via its mod_status page (server-status?auto).

#### About `check_apache_status`

`check_apache_status` fetches Apache httpd's
[mod_status](https://httpd.apache.org/docs/current/mod/mod_status.html) page in
its machine-readable form (`/server-status?auto`) and exposes the reported
values as filter keywords. The `?auto` parameter is appended automatically when
the URL does not already carry it, so `url=http://host/server-status` is
enough. `ExtendedStatus On` (the default since Apache 2.3.6) is required for
the request/byte counters; `BusyWorkers`/`IdleWorkers` are always present.

The check emits a single record; worker/traffic thresholds are opt-in.
If the endpoint cannot be fetched (`invalid_url`, `http_<code>`, `error: ...`)
or does not look like a mod_status page, there is no data to judge: the check
returns **UNKNOWN** with `<url>: <reason>` as the message and no performance
data, so a graph shows a gap rather than a drop to zero.

Connection options match `check_http` where applicable: `timeout`, `username`
/ `password` (Basic auth), and for https `tls-version`, `verify` and `ca`.

Note that `requests_per_sec`/`bytes_per_sec` are lifetime averages computed by
Apache itself, not a current rate; for spiky load, alert on `busy_workers`
instead.

**Jump to section:**

* [Sample Commands](#check_apache_status_samples)
* [Data sources and privileges](#check_apache_status_sources)
* [Command-line Arguments](#check_apache_status_options)
* [Filter keywords](#check_apache_status_filter_keys)


<a id="check_apache_status_samples"></a>
#### Sample Commands

**Check a local Apache via mod_status (the `?auto` parameter is appended automatically):**

```
check_apache_status url=http://127.0.0.1/server-status
OK: ok: 3 busy and 47 idle workers, 1.14985 req/s, uptime 7254s|'127.0.0.1_busy_workers'=3;0;0 '127.0.0.1_idle_workers'=47;0;0 '127.0.0.1_requests_per_sec'=1.14985;0;0
```

**Alert when the worker pool is running out of spare workers:**

```
check_apache_status url=http://127.0.0.1/server-status "warning=idle_workers < 10" "critical=idle_workers < 3"
OK: ok: 3 busy and 47 idle workers, 1.14985 req/s, uptime 7254s|'127.0.0.1_idle_workers'=47;10;3 '127.0.0.1_busy_workers'=3;0;0 '127.0.0.1_requests_per_sec'=1.14985;0;0
```

**Alert on load (busy workers) instead:**

```
check_apache_status url=http://127.0.0.1/server-status "warning=busy_workers > 2"
WARNING: ok: 3 busy and 47 idle workers, 1.14985 req/s, uptime 7254s|'127.0.0.1_busy_workers'=3;2;0 '127.0.0.1_idle_workers'=47;0;0 '127.0.0.1_requests_per_sec'=1.14985;0;0
```

**A server that is down (or serving the wrong page) is UNKNOWN, without performance data:**

```
check_apache_status url=http://127.0.0.1/nope
UNKNOWN: http://127.0.0.1/nope: http_404
```



<a id="check_apache_status_sources"></a>
#### Data sources and privileges

| Source                                                                                          | Provides                                           | Privilege | Requires                                                                                                      |
|-------------------------------------------------------------------------------------------------|----------------------------------------------------|-----------|---------------------------------------------------------------------------------------------------------------|
| HTTP GET of the Apache mod_status page (`?auto` form; default `http://127.0.0.1/server-status`) | workers, requests, traffic and scoreboard keywords | none      | Apache `mod_status` enabled and reachable from the agent<br>`ExtendedStatus On` for the request/byte counters |

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_apache_status_options"></a>
#### Command-line Arguments

<a id="check_apache_status_username"></a>
<a id="check_apache_status_password"></a>

        
        
        
        
        
        
        
| Option                                          | Default Value                  | Description                                                                                                          |
|-------------------------------------------------|--------------------------------|----------------------------------------------------------------------------------------------------------------------|
| [url](#check_apache_status_url)                 | http://127.0.0.1/server-status | URL of the status endpoint (http://host[:port]/path or https://...).                                                 |
| [timeout](#check_apache_status_timeout)         | 30                             | Connection/read timeout in seconds.                                                                                  |
| username                                        |                                | Username for HTTP Basic authentication.                                                                              |
| password                                        |                                | Password for HTTP Basic authentication.                                                                              |
| [tls-version](#check_apache_status_tls-version) | tlsv1.2+                       | TLS version for https (tlsv1.0, tlsv1.1, tlsv1.2, tlsv1.2+, tlsv1.3, sslv3).                                         |
| [verify](#check_apache_status_verify)           | peer                           | Certificate verify mode for https: none, peer, peer-cert, fail-if-no-cert, fail-if-no-peer-cert, client-certificate. |
| [ca](#check_apache_status_ca)                   | ${ca-path}                     | Path to a CA bundle used to verify the server certificate.                                                           |



<h5 id="check_apache_status_url">url:</h5>

URL of the status endpoint (http://host[:port]/path or https://...).

*Default Value:* `http://127.0.0.1/server-status`

<h5 id="check_apache_status_timeout">timeout:</h5>

Connection/read timeout in seconds.

*Default Value:* `30`

<h5 id="check_apache_status_tls-version">tls-version:</h5>

TLS version for https (tlsv1.0, tlsv1.1, tlsv1.2, tlsv1.2+, tlsv1.3, sslv3).

*Default Value:* `tlsv1.2+`

<h5 id="check_apache_status_verify">verify:</h5>

Certificate verify mode for https: none, peer, peer-cert, fail-if-no-cert, fail-if-no-peer-cert, client-certificate.

*Default Value:* `peer`

<h5 id="check_apache_status_ca">ca:</h5>

Path to a CA bundle used to verify the server certificate.

*Default Value:* `${ca-path}`


**Common options:**

These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


| Option                                                                                                              | Default Value                                                                                                  |
|---------------------------------------------------------------------------------------------------------------------|----------------------------------------------------------------------------------------------------------------|
| <a id="check_apache_status_filter"></a>[filter](../common-options.md#filter)                                        |                                                                                                                |
| <a id="check_apache_status_warning"></a>[warning](../common-options.md#warning)                                     |                                                                                                                |
| <a id="check_apache_status_warn"></a>[warn](../common-options.md#warn)                                              |                                                                                                                |
| <a id="check_apache_status_critical"></a>[critical](../common-options.md#critical)                                  | result != 'ok'                                                                                                 |
| <a id="check_apache_status_crit"></a>[crit](../common-options.md#crit)                                              |                                                                                                                |
| <a id="check_apache_status_ok"></a>[ok](../common-options.md#ok)                                                    |                                                                                                                |
| <a id="check_apache_status_debug"></a>[debug](../common-options.md#debug)                                           | false                                                                                                          |
| <a id="check_apache_status_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                                                                                          |
| <a id="check_apache_status_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | unknown                                                                                                        |
| <a id="check_apache_status_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                                                                                |
| <a id="check_apache_status_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                                                                                          |
| <a id="check_apache_status_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                                                                              |
| <a id="check_apache_status_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${list}                                                                                             |
| <a id="check_apache_status_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               |                                                                                                                |
| <a id="check_apache_status_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | No status page fetched                                                                                         |
| <a id="check_apache_status_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${result}: ${busy_workers} busy and ${idle_workers} idle workers, ${requests_per_sec} req/s, uptime ${uptime}s |
| <a id="check_apache_status_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${host}                                                                                                        |
| <a id="check_apache_status_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                                                                                          |
| <a id="check_apache_status_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                                                                                |
| <a id="check_apache_status_c"></a>[c](../common-options.md#c)                                                       |                                                                                                                |
| <a id="check_apache_status_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                                                                                |
| <a id="check_apache_status_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                                                                             |
| <a id="check_apache_status_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                                                                                |
| <a id="check_apache_status_w"></a>[w](../common-options.md#w)                                                       |                                                                                                                |


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_apache_status_filter_keys"></a>
#### Filter keywords

| Option           | Description                                                           |
|------------------|-----------------------------------------------------------------------|
| busy_workers     | Workers currently serving requests                                    |
| bytes_per_sec    | Average bytes per second since start                                  |
| code             | HTTP status code of the response                                      |
| host             | Host part of the URL                                                  |
| idle_workers     | Idle (spare) workers                                                  |
| port             | TCP port that was used                                                |
| requests_per_sec | Average requests per second since start                               |
| result           | Result of the check: ok, parse_error, http_<code> or error: <message> |
| scoreboard       | The raw mod_status scoreboard string                                  |
| total_accesses   | Requests served since start                                           |
| total_kbytes     | kBytes served since start                                             |
| total_workers    | Busy plus idle workers (the currently running worker pool)            |
| uptime           | Server uptime in seconds; takes durations, e.g. uptime < 10m          |
| url              | Full URL that was requested                                           |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_connections

Count active TCP/UDP connections and report counts per protocol and TCP state.

#### About `check_connections`

`check_connections` counts the host's TCP and UDP sockets and reports them as
one record per bucket. There is a bucket per protocol/family combination
(`tcp`/`tcp6`/`udp`/`udp6`), plus a `total` bucket that carries the per-state
breakdown.

The **default filter is `protocol = 'total'`**, so a bare call reports the one
aggregate row and thresholds `total_connections` at 1000 (warning) and 2000
(critical). Widen it (`filter=none`) to see the per-protocol buckets as separate
records.

The per-TCP-state counters — `established`, `listen`, `syn_sent`, `syn_recv`,
`time_wait`, `close_wait`, `closing`, `fin_wait`, `last_ack` and `udp` — live on
the `total` bucket only, and are emitted as performance data by default, so the
check graphs a full socket-state breakdown out of the box even with no
thresholds set.

Those states are what makes this more useful than a plain connection count:

- **`close_wait` climbing** is the classic application bug signal — the peer
  closed, the local process never called `close()`, so the socket is pinned
  until the process exits. It does not resolve on its own.
- **`syn_recv` climbing** means half-open connections are accumulating: a SYN
  flood, or a backlog the application is not accepting fast enough.
- **`time_wait` climbing** is usually benign on a busy server (sockets waiting
  out 2MSL), but a large plateau can exhaust ephemeral ports on a host that
  makes many short-lived outbound connections.

The counts come from `/proc/net` on Linux, the IP Helper API on Windows and
the `pcblist` sysctls on macOS. Each system numbers and names its TCP states
differently; the check reports one set of names (`ESTABLISHED`, `LISTEN`,
`SYN_SENT`, `SYN_RECV`, `FIN_WAIT1`, `FIN_WAIT2`, `TIME_WAIT`, `CLOSE`,
`CLOSE_WAIT`, `LAST_ACK`, `CLOSING`), so a filter on `state` means the same
thing everywhere. A socket that listens on IPv4 and IPv6 at once counts under
`tcp6` / `udp6`, which is where Linux lists it. No privilege is needed on any
platform.

Because a healthy count is entirely workload dependent, baseline the host before
tightening the defaults, and prefer thresholding the specific state you care
about over the total.

**Jump to section:**

* [Sample Commands](#check_connections_samples)
* [Data sources and privileges](#check_connections_sources)
* [Command-line Arguments](#check_connections_options)
* [Filter keywords](#check_connections_filter_keys)


<a id="check_connections_samples"></a>
#### Sample Commands

**Default check (uses the `total` bucket):**

```
check_connections
L        cli OK: OK: total/all: 226
L        cli  Performance data: 'total_all_close_wait'=0;0;0 'total_all_closing'=0;0;0 'total_all_established'=90;0;0 'total_all_fin_wait'=0;0;0 'total_all_last_ack'=0;0;0 'total_all_listen'=69;0;0 'total_all_syn_recv'=0;0;0 'total_all_syn_sent'=0;0;0 'total_all_time_wait'=6;0;0 'total_all_total'=226;0;0 'total_all_udp'=61;0;0
```

**Per-protocol breakdown (disable the default total filter):**

```
check_connections "filter=state = 'all'" "top-syntax=%(status): %(list)" "detail-syntax=%(protocol)/%(family)=%(connections)"
L        cli OK: OK: tcp/ipv4=157, tcp6/ipv6=15, udp/ipv4=40, udp6/ipv6=21, total/any=233
L        cli  Performance data: 'tcp_all_close_wait'=0;0;0 'tcp_all_closing'=0;0;0 'tcp_all_established'=0;0;0 'tcp_all_fin_wait'=0;0;0 'tcp_all_last_ack'=0;0;0 'tcp_all_listen'=0;0;0 'tcp_all_syn_recv'=0;0;0 'tcp_all_syn_sent'=0;0;0 'tcp_all_time_wait'=0;0;0 'tcp_all_total'=0;0;0 'tcp_all_udp'=0;0;0 'tcp6_all_close_wait'=0;0;0 'tcp6_all_closing'=0;0;0 'tcp6_all_established'=0;0;0 'tcp6_all_fin_wait'=0;0;0 'tcp6_all_last_ack'=0;0;0 'tcp6_all_listen'=0;0;0 'tcp6_all_syn_recv'=0;0;0 'tcp6_all_syn_sent'=0;0;0 'tcp6_all_time_wait'=0;0;0 'tcp6_all_total'=0;0;0 'tcp6_all_udp'=0;0;0 'udp_all_close_wait'=0;0;0 'udp_all_closing'=0;0;0 'udp_all_established'=0;0;0 'udp_all_fin_wait'=0;0;0 'udp_all_last_ack'=0;0;0 'udp_all_listen'=0;0;0 'udp_all_syn_recv'=0;0;0 'udp_all_syn_sent'=0;0;0 'udp_all_time_wait'=0;0;0 'udp_all_total'=0;0;0 'udp_all_udp'=0;0;0 'udp6_all_close_wait'=0;0;0 'udp6_all_closing'=0;0;0 'udp6_all_established'=0;0;0 'udp6_all_fin_wait'=0;0;0 'udp6_all_last_ack'=0;0;0 'udp6_all_listen'=0;0;0 'udp6_all_syn_recv'=0;0;0 'udp6_all_syn_sent'=0;0;0 'udp6_all_time_wait'=0;0;0 'udp6_all_total'=0;0;0 'udp6_all_udp'=0;0;0 'total_all_close_wait'=1;0;0 'total_all_closing'=0;0;0 'total_all_established'=93;0;0 'total_all_fin_wait'=0;0;0 'total_all_last_ack'=0;0;0 'total_all_listen'=69;0;0 'total_all_syn_recv'=0;0;0 'total_all_syn_sent'=0;0;0 'total_all_time_wait'=9;0;0 'total_all_total'=233;0;0 'total_all_udp'=61;0;0
```

**Show only TCP states:**

```
check_connections "filter=protocol = 'tcp' and state != 'all'" "top-syntax=%(status): %(list)" "detail-syntax=%(state)=%(connections)"
check_connections "filter=protocol = 'tcp' and state != 'all'" "top-syntax=%(status): %(list)" "detail-syntax=%(state)=%(connections)"
L        cli OK: OK: ESTABLISHED=92, LISTEN=69, TIME_WAIT=9
```

**Warn/critical based on total connections:**

```
check_connections "warn=total_connections > 500" "crit=total_connections > 1000"
L        cli OK: OK: total/all: 231
```

**Warn when many sockets are stuck in TIME_WAIT:**

```
check_connections "filter=protocol = 'tcp' and state = 'TIME_WAIT'" "warn=connections > 200" "crit=connections > 1000"
L        cli OK: OK: tcp/TIME_WAIT: 14
```

**Alert on growing CLOSE_WAIT (often indicates leaks):**

```
check_connections "filter=state = 'CLOSE_WAIT'" "warn=connections > 50" "crit=connections > 200"
L        cli OK: No connection data
```

**Default check via NRPE:**

```
check_nscp_client --host 192.168.56.103 --command check_connections
OK: total/all: 231|'total_all_close_wait'=0;0;0 'total_all_closing'=0;0;0 'total_all_established'=85;0;0 'total_all_fin_wait'=0;0;0 'total_all_last_ack'=0;0;0 'total_all_listen'=69;0;0 'total_all_syn_recv'=0;0;0 'total_all_syn_sent'=1;0;0 'total_all_time_wait'=16;0;0 'total_all_total'=231;0;0 'total_all_udp'=60;0;0
```




<a id="check_connections_sources"></a>
#### Data sources and privileges

| Platform | Source                                                                                      | Provides                                     | Privilege | Notes  |
|----------|---------------------------------------------------------------------------------------------|----------------------------------------------|-----------|--------|
| Windows  | IP Helper API `GetExtendedTcpTable` / `GetExtendedUdpTable` (IPv4 and IPv6)                 | connection counts per protocol and TCP state | none      | note 1 |
| Linux    | `/proc/net/tcp`, `/proc/net/tcp6`, `/proc/net/udp`, `/proc/net/udp6`                        | connection counts per protocol and TCP state | none      | note 2 |
| macOS    | `sysctl` `net.inet.tcp.pcblist_n` and `net.inet.udp.pcblist_n` (the tables `netstat` reads) | connection counts per protocol and TCP state | none      | note 3 |

1. *Without it:* "Failed to enumerate connections via iphlpapi"
2. Counts the agent's own network namespace. *Without it:* "Failed to read /proc/net/{tcp,tcp6,udp,udp6}" when all four are empty or unreadable.
3. Includes the connections of the userspace network stack (Safari, system daemons), which the older `pcblist64` leaves out. *Without it:* "Failed to read net.inet.tcp.pcblist_n: ..." naming the reason.

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_connections_options"></a>
#### Command-line Arguments

        
        
| Option                    | Default Value | Description                                                                                                     |
|---------------------------|---------------|-----------------------------------------------------------------------------------------------------------------|
| [w](#check_connections_w) | 1000          | Short form of warning: -w N is the same as warning="total_connections > N" and replaces the default warning.    |
| [c](#check_connections_c) | 2000          | Short form of critical: -c N is the same as critical="total_connections > N" and replaces the default critical. |



<h5 id="check_connections_w">w:</h5>

Short form of warning: -w N is the same as warning="total_connections > N" and replaces the default warning.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.

*Default Value:* `1000`

<h5 id="check_connections_c">c:</h5>

Short form of critical: -c N is the same as critical="total_connections > N" and replaces the default critical.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.

*Default Value:* `2000`


**Common options:**

These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


| Option                                                                                                            | Default Value                        |
|-------------------------------------------------------------------------------------------------------------------|--------------------------------------|
| <a id="check_connections_filter"></a>[filter](../common-options.md#filter)                                        | protocol = 'total'                   |
| <a id="check_connections_warning"></a>[warning](../common-options.md#warning)                                     | total_connections > 1000             |
| <a id="check_connections_warn"></a>[warn](../common-options.md#warn)                                              |                                      |
| <a id="check_connections_critical"></a>[critical](../common-options.md#critical)                                  | total_connections > 2000             |
| <a id="check_connections_crit"></a>[crit](../common-options.md#crit)                                              |                                      |
| <a id="check_connections_ok"></a>[ok](../common-options.md#ok)                                                    |                                      |
| <a id="check_connections_debug"></a>[debug](../common-options.md#debug)                                           | false                                |
| <a id="check_connections_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                |
| <a id="check_connections_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | ignored                              |
| <a id="check_connections_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                      |
| <a id="check_connections_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                |
| <a id="check_connections_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                    |
| <a id="check_connections_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${list}                   |
| <a id="check_connections_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): %(list)                   |
| <a id="check_connections_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | No connection data                   |
| <a id="check_connections_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${protocol}/${state}: ${connections} |
| <a id="check_connections_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${protocol}_${state}                 |
| <a id="check_connections_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                |
| <a id="check_connections_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                      |
| <a id="check_connections_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                      |
| <a id="check_connections_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                   |
| <a id="check_connections_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                      |


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_connections_filter_keys"></a>
#### Filter keywords

| Option            | Description                                                   |
|-------------------|---------------------------------------------------------------|
| close_wait        | Number of TCP connections in CLOSE_WAIT state (total bucket)  |
| closing           | Number of TCP connections in CLOSING state (total bucket)     |
| connections       | Number of connections matching this bucket                    |
| established       | Number of TCP connections in ESTABLISHED state (total bucket) |
| family            | Address family (ipv4, ipv6, any)                              |
| fin_wait          | Number of TCP connections in FIN_WAIT* state (total bucket)   |
| last_ack          | Number of TCP connections in LAST_ACK state (total bucket)    |
| listen            | Number of TCP sockets in LISTEN state (total bucket)          |
| protocol          | Protocol of this bucket (tcp, tcp6, udp, udp6, total)         |
| state             | TCP state name (ESTABLISHED, LISTEN, ...) or 'all'            |
| syn_recv          | Number of TCP connections in SYN_RECV state (total bucket)    |
| syn_sent          | Number of TCP connections in SYN_SENT state (total bucket)    |
| time_wait         | Number of TCP connections in TIME_WAIT state (total bucket)   |
| total_connections | Total number of connections (only on the 'total' bucket)      |
| udp               | Number of UDP sockets (total bucket)                          |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_dns

Resolve a host name and check the response time and resulting addresses.

#### About `check_dns`

`check_dns` resolves a name and checks how long it took and what came back. It
looks up exactly one name per invocation and returns a single record: `host=`
(alias `lookup=`) takes one value, and repeating it replaces the previous one
rather than adding a second lookup. Probe several names with one check each.

By default it asks for an `A` record through the system resolver, warns when the
lookup takes longer than 1000 ms, and goes critical when `result` is anything
other than `ok`. `type=` selects the record type (`A`, `AAAA`, `MX`, `TXT`,
`CNAME`, `NS`, `SOA`, `PTR`) and `server=` sends the query to a specific
nameserver instead — which is what turns this from "can this host resolve
names?" into "is *that* nameserver answering correctly?".

The `result` keyword is what carries the verdict, and it distinguishes the cases
a plain success/failure boolean would flatten:

- `ok` — the lookup succeeded and, if expectations were given, matched.
- `not_found` — the name does not resolve (NXDOMAIN or an empty answer).
- `mismatch` — the name resolved, but not to what you pinned with
  `expected-address=` / `expected=`. This is the interesting one: a stale or
  hijacked record answers instantly and looks healthy to a check that only
  measures latency.
- `error` — the resolver or the queried server failed or timed out.

Pin expectations wherever the answer is supposed to be stable — public
A records, MX records, the reverse of a load balancer address — and leave them
off for names that legitimately move.

`norecursion=true` (RD=0) asks the server to answer only from its own
zones and cache, which is how you verify that an authoritative server is serving
a zone itself rather than proxying the answer.

`address-family=` (`any`, `ipv4`, `ipv6`) selects which address of the DNS
server to connect to — and, when the system resolver is used (an `A`/`AAAA`
lookup with no `server=`), it **also restricts the answer to that family**. It
is not a substitute for `type=`, which chooses the record type actually
queried; on the system-resolver path the two interact, so pin both when you mean
to test one specific family.

**Jump to section:**

* [Sample Commands](#check_dns_samples)
* [Data sources and privileges](#check_dns_sources)
* [Command-line Arguments](#check_dns_options)
* [Filter keywords](#check_dns_filter_keys)


<a id="check_dns_samples"></a>
#### Sample Commands

**Default lookup of a hostname:**

```
check_dns host=google.com
check_dns host=google.com
L        cli OK: OK: google.com -> 172.217.20.174 (1) in 10ms [ok]
L        cli  Performance data: 'google.com_time'=10;1000;0
```

**Lookup with a custom timeout:**

```
check_dns host=google.com timeout=2000
check_dns host=google.com timeout=2000
L        cli OK: OK: google.com -> 172.217.20.174 (1) in 3ms [ok]
L        cli  Performance data: 'google.com_time'=3;1000;0
```

**Verify the resolver returns specific addresses:**

```
check_dns host=google.com expected-address=172.217.20.174
L        cli OK: OK: google.com -> 172.217.20.174 (1) in 3ms [ok]
L        cli  Performance data: 'google.com_time'=3;1000;0
```

**Verify against multiple expected addresses (comma list):**

```
check_dns host=google.com "expected=93.184.216.34,2606:2800:220:1:248:1893:25c8:1946"
L        cli CRITICAL: CRITICAL: google.com -> 172.217.20.174 (1) in 7ms [mismatch]
L        cli  Performance data: 'google.com_time'=7;1000;0
```

**Tighter latency thresholds:**

```
check_dns host=nsclient.org "warn=time > 100" "crit=time > 5 or result != 'ok'"
L        cli CRITICAL: CRITICAL: nsclient.org -> 188.114.97.1,188.114.96.1 (2) in 8ms [ok]
L        cli  Performance data: 'nsclient.org_time'=8;100;5
```

**Custom output text:**

```
check_dns host=google.com "top-syntax=%(status): %(list)" "detail-syntax=%(host)=%(addresses) [%(result)]"
L        cli OK: OK: google.com=172.217.20.174 [ok]
L        cli  Performance data: 'google.com_time'=5;1000;0
```

**Default check via NRPE:**

```
check_nscp_client --host 192.168.56.103 --command check_dns --argument "host=example.com"
OK: google.com -> 172.217.20.174 (1) in 10ms [ok]|'google.com_time'=10;1000;0
```

**Query a specific record type (`type=A|AAAA|MX|TXT|CNAME|NS|SOA|PTR`):**

```
check_dns host=google.com type=MX server=8.8.8.8
OK: google.com -> 10 smtp.google.com (1) in 9ms [ok]|'google.com_time'=9;1000;0
```

**Query a specific DNS server (A/AAAA without `server=` use the system resolver; any other type or an explicit `server=` uses a direct DNS-over-UDP query):**

```
check_dns host=nsclient.org type=TXT server=1.1.1.1
OK: nsclient.org -> v=spf1 include:_spf.google.com ~all (1) in 12ms [ok]
```

**Non-recursive query against an authoritative server on a custom port:**

```
check_dns host=example.com type=A server=192.168.10.53 port=5353 norecursion=true
OK: example.com -> 93.184.216.34 (1) in 3ms [ok]
```




<a id="check_dns_sources"></a>
#### Data sources and privileges

| Platform | Source                                                                                   | Provides                                                   | Privilege | Requires                                                   | Notes  |
|----------|------------------------------------------------------------------------------------------|------------------------------------------------------------|-----------|------------------------------------------------------------|--------|
| Windows  | System resolver (`getaddrinfo` via the asio resolver)                                    | A/AAAA lookups without `server=`                           | none      |                                                            |        |
| Windows  | DNS query over UDP to `server=`                                                          | other record types, and any lookup with an explicit server | none      | Network reachability of the DNS server (UDP 53 by default) | note 1 |
| Linux    | System resolver (`getaddrinfo` via the asio resolver; honours `/etc/hosts` and nsswitch) | A/AAAA lookups without `server=`                           | none      |                                                            |        |
| Linux    | DNS query over UDP to `server=`, else the first `nameserver` in `/etc/resolv.conf`       | other record types, and any lookup with an explicit server | none      | Network reachability of the DNS server (UDP 53 by default) | note 2 |
| macOS    | System resolver (`getaddrinfo` via the asio resolver)                                    | A/AAAA lookups without `server=`                           | none      |                                                            |        |
| macOS    | DNS query over UDP to `server=`, else the first `nameserver` in `/etc/resolv.conf`       | other record types, and any lookup with an explicit server | none      | Network reachability of the DNS server (UDP 53 by default) | note 2 |

1. No default nameserver is discovered on Windows: the fallback reads `/etc/resolv.conf`, which does not exist there. *Without it:* A non-A/AAAA query without `server=` fails with "No DNS server configured; specify one with server=&lt;ip&gt;".
2. *Without it:* "No DNS server configured; specify one with server=&lt;ip&gt;" when neither is available.

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_dns_options"></a>
#### Command-line Arguments

<a id="check_dns_host"></a>
<a id="check_dns_lookup"></a>
<a id="check_dns_server"></a>
<a id="check_dns_expected-address"></a>
<a id="check_dns_expected"></a>
<a id="check_dns_address-family"></a>

        
        
        
        
        
        
        
        
        
        
        
        
| Option                                | Default Value | Description                                                                                                                                                                                                                                  |
|---------------------------------------|---------------|----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| host                                  |               | Hostname to look up.                                                                                                                                                                                                                         |
| lookup                                |               | Alias for --host.                                                                                                                                                                                                                            |
| [type](#check_dns_type)               | A             | DNS record type to query: A, AAAA, MX, TXT, CNAME, NS, SOA, PTR.                                                                                                                                                                             |
| server                                |               | DNS server to query (default: the system resolver for A/AAAA, /etc/resolv.conf otherwise).                                                                                                                                                   |
| [port](#check_dns_port)               | 53            | UDP port of the DNS server.                                                                                                                                                                                                                  |
| [norecursion](#check_dns_norecursion) | false         | Do not request recursion (RD=0).                                                                                                                                                                                                             |
| [timeout](#check_dns_timeout)         | 5000          | Timeout in milliseconds.                                                                                                                                                                                                                     |
| expected-address                      |               | Record that must be present in the answer (may be given multiple times).                                                                                                                                                                     |
| expected                              |               | Comma separated list of records that must all be present in the answer.                                                                                                                                                                      |
| address-family                        |               | IP version to use: any (default), ipv4 or ipv6. Selects which address of the DNS server to query; with the system resolver (A/AAAA and no server=) it also restricts the answer to that family. Accepts 4/v4/inet and 6/v6/inet6 as aliases. |
| [w](#check_dns_w)                     | 1             | Short form of warning: -w N is the same as warning="time > N*1000" and replaces the default warning.                                                                                                                                         |
| [c](#check_dns_c)                     |               | Short form of critical: -c N is the same as critical="time > N*1000 or result != 'ok'": the default critical with its bound moved, the other conditions stay.                                                                                |



<h5 id="check_dns_type">type:</h5>

DNS record type to query: A, AAAA, MX, TXT, CNAME, NS, SOA, PTR.

*Default Value:* `A`

<h5 id="check_dns_port">port:</h5>

UDP port of the DNS server.

*Default Value:* `53`

<h5 id="check_dns_norecursion">norecursion:</h5>

Do not request recursion (RD=0).

*Default Value:* `false`

<h5 id="check_dns_timeout">timeout:</h5>

Timeout in milliseconds.

*Default Value:* `5000`

<h5 id="check_dns_w">w:</h5>

Short form of warning: -w N is the same as warning="time > N*1000" and replaces the default warning.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.
A number without a unit is in seconds, which the keyword counts in milliseconds; ms, s, m, h, d and w are accepted as units (500ms, 5m).

*Default Value:* `1`

<h5 id="check_dns_c">c:</h5>

Short form of critical: -c N is the same as critical="time > N*1000 or result != 'ok'": the default critical with its bound moved, the other conditions stay.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.
A number without a unit is in seconds, which the keyword counts in milliseconds; ms, s, m, h, d and w are accepted as units (500ms, 5m).



**Common options:**

These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


| Option                                                                                                    | Default Value                                                 |
|-----------------------------------------------------------------------------------------------------------|---------------------------------------------------------------|
| <a id="check_dns_filter"></a>[filter](../common-options.md#filter)                                        |                                                               |
| <a id="check_dns_warning"></a>[warning](../common-options.md#warning)                                     | time > 1000                                                   |
| <a id="check_dns_warn"></a>[warn](../common-options.md#warn)                                              |                                                               |
| <a id="check_dns_critical"></a>[critical](../common-options.md#critical)                                  | result != 'ok'                                                |
| <a id="check_dns_crit"></a>[crit](../common-options.md#crit)                                              |                                                               |
| <a id="check_dns_ok"></a>[ok](../common-options.md#ok)                                                    |                                                               |
| <a id="check_dns_debug"></a>[debug](../common-options.md#debug)                                           | false                                                         |
| <a id="check_dns_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                                         |
| <a id="check_dns_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | ignored                                                       |
| <a id="check_dns_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                               |
| <a id="check_dns_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                                         |
| <a id="check_dns_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                             |
| <a id="check_dns_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${problem_list}                                    |
| <a id="check_dns_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): %(list)                                            |
| <a id="check_dns_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | No DNS lookup performed                                       |
| <a id="check_dns_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${host} -> ${addresses} (${records}) in ${time}ms [${result}] |
| <a id="check_dns_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${host}                                                       |
| <a id="check_dns_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                                         |
| <a id="check_dns_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                               |
| <a id="check_dns_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                               |
| <a id="check_dns_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                            |
| <a id="check_dns_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                               |


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_dns_filter_keys"></a>
#### Filter keywords

| Option    | Description                                                               |
|-----------|---------------------------------------------------------------------------|
| addresses | Comma separated list of resolved records                                  |
| host      | Hostname that was looked up                                               |
| records   | Number of records returned by the resolver                                |
| result    | Textual result of the lookup (ok, not_found, mismatch, error, ...)        |
| server    | DNS server used (empty for the system resolver)                           |
| time      | Time taken by the lookup in milliseconds; takes durations, e.g. time > 1s |
| type      | Record type that was queried (A, AAAA, MX, TXT, ...)                      |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_domain

!!! warning "Experimental"

    This check command is experimental: it works, but its options, filter keywords
    and output may change in a future release. Please try it and report
    anything that does not behave the way you expect.

Check registered domain expiration over RDAP with optional WHOIS fallback.

Checks the expiration of a registered domain using RDAP over verified HTTPS.
The command is experimental. By default it warns below 30 days and becomes
critical below 10 days, including domains that have already expired.
`expires_in` is a count of whole 24-hour periods rounded down, with negative
values after expiration. It is also emitted as performance data in days.

#### RDAP lookup

Supply the registered domain, such as `example.co.uk`, rather than a web or mail
host under that domain. Names are lowercased and a trailing dot is removed.
Internationalized names must be supplied in ASCII/punycode form (`xn--...`).
The check does not guess the registered domain from a hostname.

The default endpoint, `https://rdap.org/domain/{domain}`, redirects to the
appropriate RDAP service. `rdap-url` can override it with a provider's HTTPS
domain lookup URL; `{domain}` is replaced with the normalized name. Up to five
redirects are followed per record, relative paths are normalized using RFC 3986
dot-segment removal, and HTTPS-to-HTTP downgrades are rejected.
Certificate chain and hostname verification are always enabled. `ca` selects
a custom trust bundle; by default the module uses the system CA bundle.
Connections are direct; this check does not use an HTTP proxy.

Only the requested domain's own events are examined. A `registrar expiration`
event takes precedence over `expiration`. When only a registry date is present,
one domain-level related RDAP link is followed to look for the registrar date.
The output identifies the date as `registrar` or `registry`, and `source` names
the server URL that supplied it. If the registrar record is available but has
no registrar expiration event, the registry date is retained. Failure to fetch
or validate an advertised registrar record is a lookup failure, not a silent
return to the registry date.

Registry auto-renewal can advance the registry date even when the registrant
has not renewed. A registry date alone therefore does not prove renewal or
payment. Expiration is also not an exact prediction of when DNS or mail stops:
grace periods and suspension policies vary by provider.

Malformed responses, conflicting dates, a different domain in the response,
missing expiration, HTTP errors (including 404 and 429), TLS failures and
timeouts return UNKNOWN without expiration performance data. A 404 does not
prove that a domain is expired. `timeout` (default 15 seconds, maximum 300)
applies separately to each network read or write through the shared client.
There is no overall lookup deadline: redirects, registrar requests and a server
that continues sending data can extend the total duration. DNS resolution and
TCP connection establishment use the shared client's existing behavior.
Response bodies are limited to 1 MiB and HTTP headers to 16 KiB. HTTP message
framing is validated before the JSON is parsed: read failures, truncated
Content-Length bodies and incomplete chunked responses are lookup failures,
even if the bytes received so far contain valid JSON. Complete framed responses
return without waiting for the server to close the connection.

#### Optional WHOIS fallback

`whois-fallback=true whois-server=<server>` enables fallback after a failed
RDAP lookup. WHOIS uses TCP port 43 unless `whois-port` overrides it. Each
read or write uses the same `timeout` setting as RDAP. Successful fallback is
identified by a `whois:` source.
The check does not discover WHOIS servers or follow referrals.

WHOIS is unencrypted and unauthenticated, and many providers no longer offer
it. Enabling fallback also permits its use after a TLS verification failure.
Choose a server that you trust and that publishes the required domain data.

Supported fields are `Registry Expiry Date`, `Registrar Registration Expiration
Date`, `Expiry Date`, `Expiration Date`, `paid-till`, `expires` and `Expiration
Time` (case insensitive). Values must be RFC 3339 timestamps with explicit
timezones or ISO `YYYY-MM-DD` dates, interpreted as midnight UTC. Ambiguous
locale-dependent dates are rejected. Other WHOIS formats return UNKNOWN;
this is intentionally not a universal WHOIS parser.

#### Scheduling

Run this check daily from one monitoring location per domain. It makes live
requests on every invocation and does not cache responses or retry rate limits.

**Jump to section:**

* [Sample Commands](#check_domain_samples)
* [Data sources and privileges](#check_domain_sources)
* [Command-line Arguments](#check_domain_options)
* [Filter keywords](#check_domain_filter_keys)


<a id="check_domain_samples"></a>
#### Sample Commands

#### Check a registered domain

```text
check_domain domain=example.com
OK: example.com expires in 318d (2027-08-13T04:00:00Z, registry, rdap:https://rdap.verisign.com/com/v1/domain/example.com)
'example.com'=318d;30;10
```

For a real deployment, replace `example.com` with a domain you manage. The
default thresholds are warning below 30 days and critical below 10 days.

#### Override the endpoint and thresholds

These outputs were captured on 2026-09-28 against a local HTTPS RDAP fixture
reporting an expiration of `2030-01-01T00:00:00Z`. The fixture served the domain
`example.com`; these are not claims about its public registration. The CA file
path in the command has been shortened for readability.

```text
check_domain domain=example.com "rdap-url=https://localhost:52513/domain/{domain}" ca=ca.crt
OK: example.com expires in 1190d (2030-01-01T00:00:00Z, registry, rdap:https://localhost:52513/domain/example.com)|'example.com'=1190d;30;10

check_domain domain=example.com "rdap-url=https://localhost:52513/domain/{domain}" ca=ca.crt "critical=expires_in < 2000"
CRITICAL: example.com expires in 1190d (2030-01-01T00:00:00Z, registry, rdap:https://localhost:52513/domain/example.com)|'example.com'=1190d;30;2000
```

The source and expiration type distinguish the registry's expiry date from a
registrar's renewal deadline. Prefer the registrar date when it is available;
the check selects it automatically.

#### Enable WHOIS fallback

```text
check_domain domain=your-domain.example whois-fallback=true whois-server=whois.your-provider.example
```

Replace both names with your registered domain and its provider's WHOIS server.
WHOIS is only queried after RDAP fails or provides no usable expiration.
The output's source starts with `whois:` when fallback supplied the date.

#### Invalid input returns UNKNOWN

Captured output (process exit code 3):

```text
nscp client --module CheckNet --boot --query check_domain domain=https://example.com
Domain lookup failed: Invalid domain name; use ASCII or punycode
```



<a id="check_domain_sources"></a>
#### Data sources and privileges

| Source                                                                                                     | Provides                                        | Privilege | Requires                                                                                                                                  |
|------------------------------------------------------------------------------------------------------------|-------------------------------------------------|-----------|-------------------------------------------------------------------------------------------------------------------------------------------|
| RDAP over HTTPS (default `https://rdap.org/domain/{domain}`, following redirects and one registrar record) | expiration, expiration_type, expires_in, source | none      | HTTPS access to the RDAP service<br>OpenSSL in the build for TLS; certificates verified against `${ca-path}` by default (`ca=` overrides) |
| WHOIS over TCP to `whois-server` (port 43), only with `whois-fallback=true`                                | expiration when RDAP fails or has none          | none      | Network reachability of the WHOIS server                                                                                                  |

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_domain_options"></a>
#### Command-line Arguments

<a id="check_domain_domain"></a>
<a id="check_domain_whois-server"></a>

        
        
        
        
        
        
        
        
        
| Option                                         | Default Value                    | Description                                                                                                                        |
|------------------------------------------------|----------------------------------|------------------------------------------------------------------------------------------------------------------------------------|
| domain                                         |                                  | Registered domain to check, not a URL or subdomain. Use punycode for internationalized names.                                      |
| [rdap-url](#check_domain_rdap-url)             | https://rdap.org/domain/{domain} | HTTPS domain lookup URL; {domain} is replaced with the normalized domain. Redirects and one related registrar record are followed. |
| [ca](#check_domain_ca)                         | ${ca-path}                       | CA bundle for verified HTTPS (defaults to the system CA bundle).                                                                   |
| [timeout](#check_domain_timeout)               | 15                               | Timeout in seconds for each network read or write, including WHOIS fallback. Not an overall lookup deadline.                       |
| [whois-fallback](#check_domain_whois-fallback) | false                            | Try the explicitly configured WHOIS server if RDAP fails or has no expiration. WHOIS is unencrypted and unauthenticated.           |
| whois-server                                   |                                  | WHOIS server to use with whois-fallback=true. Referrals are not followed.                                                          |
| [whois-port](#check_domain_whois-port)         | 43                               | WHOIS TCP port.                                                                                                                    |
| [w](#check_domain_w)                           | 30                               | Short form of warning: -w N is the same as warning="expires_in < N" and replaces the default warning.                              |
| [c](#check_domain_c)                           | 10                               | Short form of critical: -c N is the same as critical="expires_in < N" and replaces the default critical.                           |



<h5 id="check_domain_rdap-url">rdap-url:</h5>

HTTPS domain lookup URL; {domain} is replaced with the normalized domain. Redirects and one related registrar record are followed.

*Default Value:* `https://rdap.org/domain/{domain}`

<h5 id="check_domain_ca">ca:</h5>

CA bundle for verified HTTPS (defaults to the system CA bundle).

*Default Value:* `${ca-path}`

<h5 id="check_domain_timeout">timeout:</h5>

Timeout in seconds for each network read or write, including WHOIS fallback. Not an overall lookup deadline.

*Default Value:* `15`

<h5 id="check_domain_whois-fallback">whois-fallback:</h5>

Try the explicitly configured WHOIS server if RDAP fails or has no expiration. WHOIS is unencrypted and unauthenticated.

*Default Value:* `false`

<h5 id="check_domain_whois-port">whois-port:</h5>

WHOIS TCP port.

*Default Value:* `43`

<h5 id="check_domain_w">w:</h5>

Short form of warning: -w N is the same as warning="expires_in < N" and replaces the default warning.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.
A number without a unit is in days; d and w are accepted as units (14d, 2w).

*Default Value:* `30`

<h5 id="check_domain_c">c:</h5>

Short form of critical: -c N is the same as critical="expires_in < N" and replaces the default critical.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.
A number without a unit is in days; d and w are accepted as units (14d, 2w).

*Default Value:* `10`


**Common options:**

These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


| Option                                                                                                       | Default Value                                                                      |
|--------------------------------------------------------------------------------------------------------------|------------------------------------------------------------------------------------|
| <a id="check_domain_filter"></a>[filter](../common-options.md#filter)                                        |                                                                                    |
| <a id="check_domain_warning"></a>[warning](../common-options.md#warning)                                     | expires_in < 30                                                                    |
| <a id="check_domain_warn"></a>[warn](../common-options.md#warn)                                              |                                                                                    |
| <a id="check_domain_critical"></a>[critical](../common-options.md#critical)                                  | expires_in < 10                                                                    |
| <a id="check_domain_crit"></a>[crit](../common-options.md#crit)                                              |                                                                                    |
| <a id="check_domain_ok"></a>[ok](../common-options.md#ok)                                                    |                                                                                    |
| <a id="check_domain_debug"></a>[debug](../common-options.md#debug)                                           | false                                                                              |
| <a id="check_domain_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                                                              |
| <a id="check_domain_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | unknown                                                                            |
| <a id="check_domain_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                                                    |
| <a id="check_domain_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                                                              |
| <a id="check_domain_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                                                  |
| <a id="check_domain_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${problem_list}                                                         |
| <a id="check_domain_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): %(list)                                                                 |
| <a id="check_domain_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | No domain checked                                                                  |
| <a id="check_domain_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${domain} expires in ${expires_in}d (${expiration}, ${expiration_type}, ${source}) |
| <a id="check_domain_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${domain}                                                                          |
| <a id="check_domain_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                                                              |
| <a id="check_domain_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                                                    |
| <a id="check_domain_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                                                    |
| <a id="check_domain_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                                                 |
| <a id="check_domain_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                                                    |


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_domain_filter_keys"></a>
#### Filter keywords

| Option          | Description                                                                                           |
|-----------------|-------------------------------------------------------------------------------------------------------|
| domain          | Registered domain name (ASCII/punycode).                                                              |
| expiration      | Selected expiration timestamp in UTC.                                                                 |
| expiration_type | Date source: registrar, registry or whois.                                                            |
| expires_in      | Whole days until expiration, rounded down; negative once expired. Takes d and w, e.g. expires_in < 2w |
| source          | RDAP URL or WHOIS server that supplied the selected date.                                             |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_http

Send an HTTP/HTTPS request and check the response status, time, size and body.

#### About `check_http`

`check_http` makes an HTTP or HTTPS request and checks the status code,
response time, body size and body content. One record is returned per URL, so
`url=` can be repeated to probe several endpoints in one check.

By default it warns above 5000 ms and goes critical when the status code is
outside 200–399 or `result` is not `ok`. The target can be given either as a
full `url=`, or assembled from `host=` / `port=` / `path=` / `protocol=` (with
`ssl=true` as a shorthand for `protocol=https`).

##### What `result` distinguishes

`code` alone does not tell you whether the check is happy, because several
failure modes never produce a status code at all. `result` is the keyword that
carries the verdict: `ok`, `no_match` when `expected-body=` was given and the
substring is absent, and an error value when the request could not be completed
(connection refused, TLS failure, timeout). A body-content mismatch is the case
worth wiring up deliberately: an application that has failed into a friendly
error page still answers `200`, and only `expected-body=` catches it.

##### TLS

Certificates are **verified by default** (`verify=peer`) against the system CA
bundle, or a bundle you point `ca=` at. `tls-version=` defaults to `tlsv1.2+`
and `sni=` overrides the name used for SNI and hostname verification when it
differs from the URL host (a vhost behind a shared address, or a probe aimed at
a specific backend by IP).

`ssl_expiry_days` reports how long the presented certificate is still valid, so
one check can cover both reachability and expiry:

```
check_http url=https://example.com "warn=ssl_expiry_days < 30" "crit=ssl_expiry_days < 7" "detail-syntax=${url} cert expires in ${ssl_expiry_days} days"
```

Render the keyword you threshold on. The default `detail-syntax` reports the
HTTP outcome (`${url} -> ${code} ${result} (${size}B in ${time}ms)`), so a
certificate threshold on its own turns the check CRITICAL while the message
still reads `-> 200 ok` and never mentions the certificate.

On a plain `http` URL there is no certificate, so `ssl_expiry_days` renders as
`no certificate` and **every numeric comparison against it is false** — a
`< 30` threshold quietly does not fire rather than alerting on every plain-HTTP
target. Test for the absence explicitly with
`ssl_expiry_days = 'no certificate'`.

##### Redirects, auth and methods

`onredirect=` decides what a 3xx means: `ok` (the default — the redirect itself
is the expected answer), `follow` (chase it, up to `max-redirs`, default 15),
`warning` or `critical`. `username=` / `password=` add HTTP Basic
authentication, `method=` selects the verb, and `post-data=` sends a body
(implying POST unless `method=` says otherwise). `header=` is repeatable for
arbitrary request headers.

##### Checking a JSON API

`json-path=` extracts a value from a JSON response body and exposes it as a
filter keyword, written as `alias:dotted.path` and repeatable. Numeric segments
index into arrays, and a segment containing a literal dot can be single-quoted.
This turns a health endpoint into a real check rather than a 200-or-not probe:

```
check_http url=https://api.example.com/health json-path=qlen:data.queue.length "crit=qlen > 100" "detail-syntax=${url} ${result} qlen=${qlen}"
```

Numbers (and booleans, as `1`/`0`) compare as decimals, so `qlen > 100` is
true for `100.5`, and each numeric alias is graphed as `<alias>_<url>`. A JSON
string compares as text (`"crit=status != 'ok'"`); arrays and objects are their
serialized JSON, for `like` and `regexp`. A path that is missing, holds `null`
or holds no number has no value: it matches no numeric comparison - not even
`qlen < 5` - and emits no metric. When the path is missing or `null` (or the
body is not JSON) it renders as `missing`, so `"crit=qlen = 'missing'"` catches
a field that has disappeared.

##### Certificate identity and required names

Beyond `ssl_expiry_days`, an https check reports who the certificate is for and
who issued it, using the same keyword vocabulary as `check_tcp` — a filter
written for one works verbatim against the other:

| Keyword | Value |
| --- | --- |
| `cert_subject` | Subject as an RFC 2253 string, e.g. `CN=www.example.com,O=Acme` |
| `cert_cn` | The subject's commonName only |
| `cert_issuer` / `cert_issuer_cn` | Issuer, in full and as its commonName |
| `cert_sans` | subjectAltName entries, comma separated (`DNS:host`, `IP:addr`) |
| `cert_self_signed` | True when subject equals issuer |
| `cert_verify` | OpenSSL's verdict on the chain: `ok`, or why it did not verify |
| `missing_sans` | Names required via `sans=` that the certificate does not cover |

`sans=` takes a comma separated list of names the certificate must cover
through subjectAltName. A missing name sets `result` to `san_missing` — which
the default `critical` filter already alerts on — and names it in
`missing_sans`. Wildcards follow RFC 6125: `*.example.com` covers
`www.example.com` but not `example.com` itself.

```
check_http url=https://www.example.com/ sans=example.com,www.example.com "detail-syntax=${url} ${result} code=${code} missing=[${missing_sans}]"
```

All of these describe the **last** hop that was reached: with
`onredirect=follow`, an https hop followed by a plain http one reports no
certificate at all, and `sans=` is evaluated against the certificate served by
the URL actually checked. A hop that served no certificate covers no names, so
a `sans=` requirement fails there rather than passing by default. A hop whose
TLS handshake fails clears them too, rather than leaving the previous hop's
certificate — and its `cert_verify=ok` — standing for a connection that never
verified anything.

`cert_verify` is recorded even when the chain does not verify, so a check can
report *why* a certificate is untrusted. It is not an authentication result on
its own — only a successful request under the default `verify=peer` is that.

`ca=` accepts a PEM bundle file or a hashed CA directory (`/etc/ssl/certs`).

**Jump to section:**

* [Sample Commands](#check_http_samples)
* [Data sources and privileges](#check_http_sources)
* [Command-line Arguments](#check_http_options)
* [Filter keywords](#check_http_filter_keys)


<a id="check_http_samples"></a>
#### Sample Commands

**Default check against a single URL (success):**

```
check_http url=https://nsclient.org/
L        cli OK: https://nsclient.org/ -> 200 ok (68937B in 197ms)
L        cli  Performance data: 'https://nsclient.org/_code'=200;0;200 'https://nsclient.org/_size'=68937B;0;0 'https://nsclient.org/'=197ms;5000;0
```

**HTTPS with explicit port and path components (page not found):**

```
check_http protocol=https host=nsclient.org port=443 path=/no-such-page
L        cli CRITICAL: https://nsclient.org:443/no-such-page -> 404 http_404 (55109B in 165ms)
L        cli  Performance data: 'https://nsclient.org:443/no-such-page_code'=404;0;200 'https://nsclient.org:443/no-such-page_size'=55109B;0;0 'https://nsclient.org:443/no-such-page'=165ms;5000;0
```

**Connection / DNS failure (host does not resolve):**

```
check_http url=https://nope.invalid/
L        cli CRITICAL: https://nope.invalid/ -> 0 error: Failed to resolve nope.invalid:443: Ingen sådan värd är känd (0B in 10ms)
L        cli  Performance data: 'https://nope.invalid/_code'=0;0;200 'https://nope.invalid/_size'=0B;0;0 'https://nope.invalid/'=10ms;5000;0
```

**Multiple URLs in one call:**

```
check_http url=https://nsclient.org/ url=https://nsclient.org/nsclient/
L        cli OK: https://nsclient.org/ -> 200 ok (68937B in 59ms), https://nsclient.org/nsclient/ -> 200 ok (60820B in 179ms)
L        cli  Performance data: 'https://nsclient.org/_code'=200;0;200 'https://nsclient.org/_size'=68937B;0;0 'https://nsclient.org/'=59ms;5000;0 'https://nsclient.org/nsclient/_code'=200;0;200 'https://nsclient.org/nsclient/_size'=60820B;0;0 'https://nsclient.org/nsclient/'=179ms;5000;0
```

**Require an expected substring in the response body:**

```
check_http url=https://nsclient.org/ expected-body="NSClient"
L        cli OK: https://nsclient.org/ -> 200 ok (68937B in 47ms)
L        cli  Performance data: 'https://nsclient.org/_code'=200;0;200 'https://nsclient.org/_size'=68937B;0;0 'https://nsclient.org/'=47ms;5000;0
```

If the substring is absent the check goes CRITICAL with `result=no_match`:

```
check_http url=https://nsclient.org/ expected-body="this-string-is-not-present"
L        cli CRITICAL: https://nsclient.org/ -> 200 no_match (68937B in 52ms)
L        cli  Performance data: 'https://nsclient.org/_code'=200;0;200 'https://nsclient.org/_size'=68937B;0;0 'https://nsclient.org/'=52ms;5000;0
```

**Custom user-agent and extra headers:**

```
check_http url=https://nsclient.org/ user-agent="nscp-monitor/1" header="X-Trace: 1"
L        cli OK: https://nsclient.org/ -> 200 ok (68937B in 50ms)
L        cli  Performance data: 'https://nsclient.org/_code'=200;0;200 'https://nsclient.org/_size'=68937B;0;0 'https://nsclient.org/'=50ms;5000;0
```

**Tighter latency thresholds and code rules:**

```
check_http url=https://nsclient.org/ timeout=10000 "warn=time > 500 or code >= 400" "crit=time > 2000 or code >= 500 or result != 'ok'"
L        cli OK: https://nsclient.org/ -> 200 ok (68937B in 61ms)
L        cli  Performance data: 'https://nsclient.org/_code'=200;400;500 'https://nsclient.org/_size'=68937B;0;0 'https://nsclient.org/'=61ms;500;2000
```

**Custom output text (drop result if you don't want it):**

```
check_http url=https://nsclient.org/ "top-syntax=%(status): %(list)" "detail-syntax=%(url) -> %(code) in %(time)ms"
L        cli OK: https://nsclient.org/ -> 200 in 46ms
L        cli  Performance data: 'https://nsclient.org/_code'=200;0;200 'https://nsclient.org/_size'=68937B;0;0 'https://nsclient.org/'=46ms;5000;0
```

**Default check via NRPE:**

```
check_nscp_client --host 192.168.56.103 --command check_http --argument "url=https://nsclient.org/"
OK: https://nsclient.org/ -> 200 ok (68937B in 197ms)|'https://nsclient.org/_code'=200;0;200 'https://nsclient.org/_size'=68937B;0;0 'https://nsclient.org/'=197ms;5000;0
```

**Use a specific HTTP method (`HEAD`, `POST`, `PUT`, …):**

```
check_http url=https://www.google.com method=HEAD
OK: https://www.google.com -> 200 ok (0B in 58ms)|'https://www.google.com_code'=200;0;200 'https://www.google.com_size'=0B;0;0 'https://www.google.com'=58ms;5000;0
```

**POST a body (`post-data` implies POST unless `method=` is given):**

```
check_http url=https://httpbin.org/post post-data="name=value" content-type="application/x-www-form-urlencoded" expected-body="name"
OK: https://httpbin.org/post -> 200 ok (429B in 380ms)
```

**HTTP Basic authentication:**

```
check_http url=https://example.com/private username=admin password=secret
OK: https://example.com/private -> 200 ok (1200B in 88ms)
```

**Follow redirects (default reports the 3xx as-is; `onredirect=follow` chases the Location):**

```
check_http url=http://github.com onredirect=follow "detail-syntax=${url} ${result} code=${code}"
OK: http://github.com ok code=200|'http://github.com_code'=200;0;200 'http://github.com_size'=575830B;0;0 'http://github.com'=119ms;5000;0
```

**Accept a set of status codes with the `code` keyword, and match the body with a regex:**

`regexp` is a **full** match, not a search, so a body pattern has to cover the
whole document — `'.*Welcome.*'`, not `'Welcome'`. For a plain substring reach
for `expected-body=` instead: it sets `result=no_match`, which the default
`critical` filter already alerts on and the default `detail-syntax` already
shows.

```
check_http url=https://nsclient.org/ "warn=code not in (200,301,302)" "crit=code >= 500 or body not regexp '.*NSClient.*'" "detail-syntax=${url} ${result} code=${code} (${size}B in ${time}ms)"
OK: https://nsclient.org/ ok code=200 (80939B in 100ms)|'https://nsclient.org/_code'=200;0;500 'https://nsclient.org/_size'=80939B;0;0
```

**Alert when the TLS certificate is about to expire (`ssl_expiry_days`):**

```
check_http url=https://www.google.com "warn=ssl_expiry_days < 30" "crit=ssl_expiry_days < 7" "detail-syntax=${url} cert expires in ${ssl_expiry_days} days"
OK: https://www.google.com cert expires in 67 days|'https://www.google.com_size'=84168B;0;0 'https://www.google.com_ssl_expiry_days'=67;30;7
```

**Report the certificate's identity, not just its expiry:**

```
check_http url=https://www.google.com "detail-syntax=${url} cn=${cert_cn} issuer=${cert_issuer_cn} sans=${cert_sans}"
OK: https://www.google.com cn=www.google.com issuer=WR2 sans=DNS:www.google.com|'https://www.google.com_code'=200;0;200 'https://www.google.com_size'=84080B;0;0 'https://www.google.com'=113ms;5000;0
```

**Require the names the certificate must cover (`sans=`):**

```
check_http url=https://www.google.com sans=www.google.com "detail-syntax=${url} ${result} code=${code} missing=[${missing_sans}]"
OK: https://www.google.com ok code=200 missing=[]|'https://www.google.com_code'=200;0;200 'https://www.google.com_size'=84198B;0;0 'https://www.google.com'=91ms;5000;0
```

```
check_http url=https://www.google.com sans=mail.google.com "detail-syntax=${url} ${result} code=${code} missing=[${missing_sans}]"
CRITICAL: https://www.google.com san_missing code=200 missing=[mail.google.com]|'https://www.google.com_code'=200;0;200 'https://www.google.com_size'=84445B;0;0 'https://www.google.com'=123ms;5000;0
```

**A required name with no certificate at all is still a missing name:**

`sans=` is evaluated against the certificate of the hop actually checked, so an
https URL that redirects down to plain http ends on a hop that served none —
and covers no names:

```
check_http url=https://www.example.com sans=www.example.com onredirect=follow "detail-syntax=${url} ${result} code=${code} missing=[${missing_sans}]"
CRITICAL: http://www.example.com/ san_missing code=200 missing=[www.example.com]
```

**Report why a chain did not verify:**

```
check_http url=https://internal.example.com verify=none "detail-syntax=${url} ${result} verify=${cert_verify}"
OK: https://internal.example.com ok verify=unable to get local issuer certificate
```



<a id="check_http_sources"></a>
#### Data sources and privileges

| Source                       | Provides                                                                  | Privilege | Requires                                                                                                                                    |
|------------------------------|---------------------------------------------------------------------------|-----------|---------------------------------------------------------------------------------------------------------------------------------------------|
| HTTP/HTTPS request to `url=` | status code, response time, size, body/JSON content, certificate keywords | none      | Network reachability of the target<br>OpenSSL in the build for TLS; certificates verified against `${ca-path}` by default (`ca=` overrides) |

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_http_options"></a>
#### Command-line Arguments

<a id="check_http_url"></a>
<a id="check_http_host"></a>
<a id="check_http_port"></a>
<a id="check_http_post-data"></a>
<a id="check_http_username"></a>
<a id="check_http_password"></a>
<a id="check_http_expected-body"></a>
<a id="check_http_header"></a>
<a id="check_http_sni"></a>
<a id="check_http_sans"></a>
<a id="check_http_json-path"></a>
<a id="check_http_address-family"></a>

        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
| Option                                   | Default Value                     | Description                                                                                                                                                                                                                                                                                                                                                           |
|------------------------------------------|-----------------------------------|-----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| url                                      |                                   | Full URL to check (http://host[:port]/path or https://...). May be given multiple times.                                                                                                                                                                                                                                                                              |
| host                                     |                                   | Hostname (used when --url is not given).                                                                                                                                                                                                                                                                                                                              |
| port                                     |                                   | TCP port (defaults to 80 or 443).                                                                                                                                                                                                                                                                                                                                     |
| [path](#check_http_path)                 | /                                 | Path component of the URL.                                                                                                                                                                                                                                                                                                                                            |
| [protocol](#check_http_protocol)         | http                              | Protocol to use: http or https.                                                                                                                                                                                                                                                                                                                                       |
| [ssl](#check_http_ssl)                   | false                             | Force https, alias for --protocol https (ssl=true).                                                                                                                                                                                                                                                                                                                   |
| [timeout](#check_http_timeout)           | 30000                             | Timeout in milliseconds for connecting and for each read and write. Applied in whole seconds, rounded up.                                                                                                                                                                                                                                                             |
| [method](#check_http_method)             | GET                               | HTTP method to use (GET, HEAD, POST, PUT, DELETE, ...).                                                                                                                                                                                                                                                                                                               |
| post-data                                |                                   | Request body to send; implies POST unless --method is given.                                                                                                                                                                                                                                                                                                          |
| [content-type](#check_http_content-type) | application/x-www-form-urlencoded | Content-Type header for the request body.                                                                                                                                                                                                                                                                                                                             |
| username                                 |                                   | Username for HTTP Basic authentication.                                                                                                                                                                                                                                                                                                                               |
| password                                 |                                   | Password for HTTP Basic authentication.                                                                                                                                                                                                                                                                                                                               |
| expected-body                            |                                   | Substring that must appear in the body for the check to be ok.                                                                                                                                                                                                                                                                                                        |
| [user-agent](#check_http_user-agent)     | NSClient++                        | User-Agent header value.                                                                                                                                                                                                                                                                                                                                              |
| header                                   |                                   | Additional request header in 'Name: value' form (may be given multiple times).                                                                                                                                                                                                                                                                                        |
| [onredirect](#check_http_onredirect)     | ok                                | How to handle 3xx redirects: 'follow' to follow the Location, 'ok' (default) to report the redirect as-is.                                                                                                                                                                                                                                                            |
| [max-redirs](#check_http_max-redirs)     | 15                                | Maximum number of redirects to follow (with --onredirect follow).                                                                                                                                                                                                                                                                                                     |
| sni                                      |                                   | TLS Server Name Indication / verification hostname override (defaults to the URL host).                                                                                                                                                                                                                                                                               |
| sans                                     |                                   | Comma separated names the certificate must cover through subjectAltName, e.g. www.example.com,example.com. Wildcard entries match one label (*.example.com covers www.example.com). A missing name sets result=san_missing and lists it in the missing_sans keyword.                                                                                                  |
| [tls-version](#check_http_tls-version)   | tlsv1.2+                          | TLS version for https (tlsv1.0, tlsv1.1, tlsv1.2, tlsv1.2+, tlsv1.3, sslv3).                                                                                                                                                                                                                                                                                          |
| [verify](#check_http_verify)             | peer                              | Certificate verify mode: none, peer, peer-cert, fail-if-no-cert, fail-if-no-peer-cert, client-certificate.                                                                                                                                                                                                                                                            |
| [ca](#check_http_ca)                     | ${ca-path}                        | Path to a CA bundle to use when verifying the server certificate.                                                                                                                                                                                                                                                                                                     |
| json-path                                |                                   | Extract a value from the JSON response body as a filter keyword: 'alias:dotted.path' (repeatable). Numeric segments index arrays; single-quote a segment containing a dot. A path missing from the response renders as 'missing' and matches no numeric threshold; test for it with alias = 'missing'. Example: --json-path qlen:data.queue.length "crit=qlen > 100". |
| address-family                           |                                   | IP version to use: any (default, let the resolver choose), ipv4 or ipv6. Accepts 4/v4/inet and 6/v6/inet6 as aliases.                                                                                                                                                                                                                                                 |
| [w](#check_http_w)                       | 5                                 | Short form of warning: -w N is the same as warning="time > N*1000" and replaces the default warning.                                                                                                                                                                                                                                                                  |
| [c](#check_http_c)                       |                                   | Short form of critical: -c N is the same as critical="time > N*1000 or code < 200 or code >= 400 or result != 'ok'": the default critical with its bound moved, the other conditions stay.                                                                                                                                                                            |



<h5 id="check_http_path">path:</h5>

Path component of the URL.

*Default Value:* `/`

<h5 id="check_http_protocol">protocol:</h5>

Protocol to use: http or https.

*Default Value:* `http`

<h5 id="check_http_ssl">ssl:</h5>

Force https, alias for --protocol https (ssl=true).

*Default Value:* `false`

<h5 id="check_http_timeout">timeout:</h5>

Timeout in milliseconds for connecting and for each read and write. Applied in whole seconds, rounded up.

*Default Value:* `30000`

<h5 id="check_http_method">method:</h5>

HTTP method to use (GET, HEAD, POST, PUT, DELETE, ...).

*Default Value:* `GET`

<h5 id="check_http_content-type">content-type:</h5>

Content-Type header for the request body.

*Default Value:* `application/x-www-form-urlencoded`

<h5 id="check_http_user-agent">user-agent:</h5>

User-Agent header value.

*Default Value:* `NSClient++`

<h5 id="check_http_onredirect">onredirect:</h5>

How to handle 3xx redirects: 'follow' to follow the Location, 'ok' (default) to report the redirect as-is.

*Default Value:* `ok`

<h5 id="check_http_max-redirs">max-redirs:</h5>

Maximum number of redirects to follow (with --onredirect follow).

*Default Value:* `15`

<h5 id="check_http_tls-version">tls-version:</h5>

TLS version for https (tlsv1.0, tlsv1.1, tlsv1.2, tlsv1.2+, tlsv1.3, sslv3).

*Default Value:* `tlsv1.2+`

<h5 id="check_http_verify">verify:</h5>

Certificate verify mode: none, peer, peer-cert, fail-if-no-cert, fail-if-no-peer-cert, client-certificate.

*Default Value:* `peer`

<h5 id="check_http_ca">ca:</h5>

Path to a CA bundle to use when verifying the server certificate.

*Default Value:* `${ca-path}`

<h5 id="check_http_w">w:</h5>

Short form of warning: -w N is the same as warning="time > N*1000" and replaces the default warning.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.
A number without a unit is in seconds, which the keyword counts in milliseconds; ms, s, m, h, d and w are accepted as units (500ms, 5m).

*Default Value:* `5`

<h5 id="check_http_c">c:</h5>

Short form of critical: -c N is the same as critical="time > N*1000 or code < 200 or code >= 400 or result != 'ok'": the default critical with its bound moved, the other conditions stay.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.
A number without a unit is in seconds, which the keyword counts in milliseconds; ms, s, m, h, d and w are accepted as units (500ms, 5m).



**Common options:**

These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


| Option                                                                                                     | Default Value                                       |
|------------------------------------------------------------------------------------------------------------|-----------------------------------------------------|
| <a id="check_http_filter"></a>[filter](../common-options.md#filter)                                        |                                                     |
| <a id="check_http_warning"></a>[warning](../common-options.md#warning)                                     | time > 5000                                         |
| <a id="check_http_warn"></a>[warn](../common-options.md#warn)                                              |                                                     |
| <a id="check_http_critical"></a>[critical](../common-options.md#critical)                                  | code < 200 or code >= 400 or result != 'ok'         |
| <a id="check_http_crit"></a>[crit](../common-options.md#crit)                                              |                                                     |
| <a id="check_http_ok"></a>[ok](../common-options.md#ok)                                                    |                                                     |
| <a id="check_http_debug"></a>[debug](../common-options.md#debug)                                           | false                                               |
| <a id="check_http_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                               |
| <a id="check_http_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | ignored                                             |
| <a id="check_http_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                     |
| <a id="check_http_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                               |
| <a id="check_http_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                   |
| <a id="check_http_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${problem_list}                          |
| <a id="check_http_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): %(list)                                  |
| <a id="check_http_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | No URL checked                                      |
| <a id="check_http_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${url} -> ${code} ${result} (${size}B in ${time}ms) |
| <a id="check_http_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${url}                                              |
| <a id="check_http_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                               |
| <a id="check_http_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                     |
| <a id="check_http_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                     |
| <a id="check_http_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                  |
| <a id="check_http_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                     |


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_http_filter_keys"></a>
#### Filter keywords

| Option           | Description                                                                                                                                                                                                                                                                                                                                                                                    |
|------------------|------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| body             | Body of the response (use with substr/regex matching)                                                                                                                                                                                                                                                                                                                                          |
| cert_cn          | commonName of the certificate subject, e.g. www.example.com. Empty for a certificate that identifies its hosts only through subjectAltName, which is normal - assert on cert_sans instead.                                                                                                                                                                                                     |
| cert_issuer      | Issuer of the peer's TLS certificate as an RFC 2253 string. Empty when there is no certificate.                                                                                                                                                                                                                                                                                                |
| cert_issuer_cn   | commonName of the certificate issuer, e.g. R11. Use it to alert when a certificate was renewed by an unexpected CA.                                                                                                                                                                                                                                                                            |
| cert_sans        | subjectAltName entries of the certificate, comma separated and in the openssl form (DNS:host, IP:addr). Use with like/regexp for ad-hoc matching, or the sans= option for a checked requirement.                                                                                                                                                                                               |
| cert_self_signed | True when the certificate's subject equals its issuer. An internal CA root is legitimately self-signed, so this is reported rather than judged.                                                                                                                                                                                                                                                |
| cert_subject     | Subject of the peer's TLS certificate as an RFC 2253 string, e.g. CN=www.example.com,O=Acme. Empty when there is no certificate.                                                                                                                                                                                                                                                               |
| cert_verify      | OpenSSL's verdict on the certificate chain: 'ok', or why it did not verify ('unable to get local issuer certificate', 'self signed certificate', ...). Recorded even with verify=none, so a check can report an untrusted chain without refusing to connect. Empty on a plain connection. NOT an authentication result on its own: only a successful handshake under a verifying mode is that. |
| code             | HTTP status code                                                                                                                                                                                                                                                                                                                                                                               |
| host             | Host part of the URL                                                                                                                                                                                                                                                                                                                                                                           |
| missing_sans     | Names given to the sans= option that the certificate does not cover, comma separated. Empty when nothing was required or everything was found.                                                                                                                                                                                                                                                 |
| path             | Path part of the URL                                                                                                                                                                                                                                                                                                                                                                           |
| port             | TCP port that was used                                                                                                                                                                                                                                                                                                                                                                         |
| protocol         | Protocol used (http or https)                                                                                                                                                                                                                                                                                                                                                                  |
| result           | Textual result of the check (ok, error, ...)                                                                                                                                                                                                                                                                                                                                                   |
| size             | Size of the response body in bytes                                                                                                                                                                                                                                                                                                                                                             |
| ssl_expiry_days  | Days until the server's TLS certificate expires; negative if already expired. Renders as 'no certificate' (and compares false against every number) for plain http, and for a certificate whose notAfter could not be read, so `ssl_expiry_days < 30` cannot fire on either; `ssl_expiry_days = 'no certificate'` tests for that state.                                                        |
| status_message   | HTTP status message                                                                                                                                                                                                                                                                                                                                                                            |
| time             | Time taken by the request in milliseconds; takes durations, e.g. time > 2s                                                                                                                                                                                                                                                                                                                     |
| url              | Full URL that was requested                                                                                                                                                                                                                                                                                                                                                                    |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_jvm

!!! warning "Experimental"

    This check command is experimental: it works, but its options, filter keywords
    and output may change in a future release. Please try it and report
    anything that does not behave the way you expect.

Check a Java application (heap, threads, garbage collection, MBean attributes) over JMX through a Jolokia agent.

#### About `check_jvm`

`check_jvm` reads a Java application's JMX MBeans through a
[Jolokia](https://jolokia.org/) agent, which bridges JMX to HTTP+JSON. Nothing
Java-specific is needed on the NSClient++ side: the check sends one bulk
`POST` to the agent and reads, in a single round trip, the JVM's platform
MBeans (`java.lang:type=Memory`, `Threading`, `Runtime`, `ClassLoading` and
every `GarbageCollector`, whose counts and times are summed) together with
any attributes requested with `attribute=`. The keywords they become are
listed under *Filter keywords* below.

#### Installing the agent

The Jolokia JVM agent is a single jar attached at JVM start-up:

```
java -javaagent:/opt/jolokia/jolokia-agent-jvm-javaagent.jar=port=8778,host=127.0.0.1 -jar app.jar
```

For a Tomcat installed as a Windows service, add the same `-javaagent:...`
line to the *Java Options* of the service (`tomcat10w.exe //ES//Tomcat10`).
Alternatively deploy the Jolokia WAR agent into the servlet container and point
`url=` at it (`http://127.0.0.1:8080/jolokia/`). Keep the agent bound to
`127.0.0.1` when NSClient++ runs on the same host, or protect it with
authentication (`username=` / `password=`) and TLS otherwise: JMX can do far
more than read metrics.

#### Thresholds

By default the check goes **warning** above 80% heap usage and **critical**
above 90%, or when an `attribute=` read fails (`result != 'ok'`).

When the check gets no JVM data, it returns **UNKNOWN** with the error as the
message and no performance data, whatever the thresholds say. That is the
case when:

* the agent cannot be reached: connection refused, a timeout, a name that
  does not resolve, or a URL that cannot be parsed;
* the server answers with an HTTP error, such as `http_401` for missing
  credentials;
* the answer is not from Jolokia (`parse_error`), or Jolokia refuses the
  whole request (an access-policy denial);
* Jolokia cannot answer one of the platform reads (memory, threads, runtime,
  class loading, garbage collectors).

Reporting stand-in zeros instead would graph a `gc_count` counter dropping
to 0, which reads as a JVM restart, and fire a "below" threshold such as
`threads < 5`.

!!! warning "Keep `result != 'ok'` when you set `critical`"
    A `critical=` expression replaces the default one, including its
    `result != 'ok'`. Leave that out and an `attribute=` that Jolokia cannot
    read no longer alerts: the attribute is `unread`, a custom threshold such
    as `old_gen > 157286400` is not met, and the check returns OK. Write your
    own condition next to it:
    `"critical=result != 'ok' or old_gen > 157286400"`.

`heap_usage` is relative to the maximum heap (`-Xmx`); for a JVM without a
defined maximum it falls back to the committed heap. `-w` / `-c` set the
`heap_usage` bounds directly (`w=75 c=90`).

`heap_used`, `heap_max` and the other byte keywords take size units
(`heap_used > 2G`), `uptime` and `gc_time` take durations (`uptime < 10m`,
`gc_time > 5m`). `gc_count` and `gc_time` are totals since the JVM started,
so they suit a graph better than a threshold.

#### Application MBeans

`attribute=alias=mbean/attribute[/inner/path]` reads one more attribute and
exposes it as the keyword `alias`. A numeric value compares as a number with
its decimals (`cpu > 0.5`) and becomes perfdata (`<host>_<alias>`); write the
threshold as a plain number, since size units only work on the built-in byte
keywords. Anything else compares as a string (`state = 'STARTED'`), and a
composite value without an inner path is rendered as its JSON.

An attribute that could not be read renders as `unread`, and one whose value
is not a number has no numeric value. Neither satisfies any numeric
comparison - `sessions < 1` does not fire on a missing MBean - and neither is
graphed, so a gap in the data never shows up as a 0. The failed read itself
still sets `result` (below), which is what alerts on it.

The alias must start with a letter and use only letters, digits and
underscores. The words of the filter language (`and`, `or`, `not`, `in`,
`like`, `regexp`, `eq`, `ne`, `lt`, `le`, `gt`, `ge`, `str`), the keywords
`check_jvm` already has and the generic summary names (`count`, `list`,
`lines`, `status`, ...) are refused; a name that merely contains one of those
words (`notice`, `order`) is fine.

A `/` inside the MBean name is written `!/` (Jolokia's own escape), so
Tomcat's `Catalina:type=Manager,host=localhost,context=/app` becomes
`context=!/app`. The option can be repeated.

An `attribute=` read that Jolokia cannot answer (a missing MBean, an
access-policy denial) sets `result` to `error: <alias>: <mbean>: <message>`,
and the platform values are still reported and graphed.

**Jump to section:**

* [Sample Commands](#check_jvm_samples)
* [Data sources and privileges](#check_jvm_sources)
* [Command-line Arguments](#check_jvm_options)
* [Filter keywords](#check_jvm_filter_keys)


<a id="check_jvm_samples"></a>
#### Sample Commands

**Check the heap, threads and garbage collection of a JVM running the Jolokia agent on its default port:**

```
check_jvm
OK: ok: heap 298MB of 1GB (29.1%), 42 threads, 123 collections|'127.0.0.1_gc_count'=123c '127.0.0.1_gc_time'=834ms '127.0.0.1_heap_usage'=29.1%;80;90 '127.0.0.1_heap_used'=312475648B '127.0.0.1_threads'=42
```

**Set the heap thresholds with the short options:**

```
check_jvm w=25 c=50
WARNING: ok: heap 298MB of 1GB (29.1%), 42 threads, 123 collections|'127.0.0.1_gc_count'=123c '127.0.0.1_gc_time'=834ms '127.0.0.1_heap_usage'=29.1%;25;50 '127.0.0.1_heap_used'=312475648B '127.0.0.1_threads'=42
```

**Show the JVM version and its garbage collectors:**

```
check_jvm "detail-syntax=${vm_name} ${vm_version} (Java ${spec_version}) up ${uptime}s, collectors: ${collectors}"
OK: OpenJDK 64-Bit Server VM 21.0.5+11-LTS (Java 21) up 93723s, collectors: G1 Young Generation, G1 Concurrent GC, G1 Old Generation|'127.0.0.1_gc_count'=123c '127.0.0.1_gc_time'=834ms '127.0.0.1_heap_usage'=29.1%;80;90 '127.0.0.1_heap_used'=312475648B '127.0.0.1_threads'=42
```

**Alert on the active sessions of a Tomcat web application (note the `!/` escape for the context path):**

```
check_jvm "attribute=sessions=Catalina:type=Manager,host=localhost,context=!/app/activeSessions" "warning=sessions > 100" "detail-syntax=${sessions} sessions, heap ${heap}"
WARNING: 118 sessions, heap 298MB of 1GB|'127.0.0.1_gc_count'=123c '127.0.0.1_gc_time'=834ms '127.0.0.1_heap_usage'=29.1%;;90 '127.0.0.1_heap_used'=312475648B '127.0.0.1_sessions'=118;100 '127.0.0.1_threads'=42
```

**Read one field of a composite attribute (the old generation's usage) with an inner path. Keep `result != 'ok'` in your own `critical`, or a JVM that is down reads as OK:**

```
check_jvm "attribute=old_gen=java.lang:type=MemoryPool,name=G1 Old Gen/Usage/used" "critical=result != 'ok' or old_gen > 157286400"
CRITICAL: ok: heap 298MB of 1GB (29.1%), 42 threads, 123 collections|'127.0.0.1_gc_count'=123c '127.0.0.1_gc_time'=834ms '127.0.0.1_heap_usage'=29.1%;80 '127.0.0.1_heap_used'=312475648B '127.0.0.1_old_gen'=201326592;;157286400 '127.0.0.1_threads'=42
```

**A fractional attribute keeps its decimals in thresholds and perfdata (process CPU load, 0.0-1.0):**

```
check_jvm attribute=cpu=java.lang:type=OperatingSystem/ProcessCpuLoad "warning=cpu > 0.5"
WARNING: ok: heap 298MB of 1GB (29.1%), 42 threads, 123 collections|'127.0.0.1_cpu'=0.72999;0.5 '127.0.0.1_gc_count'=123c '127.0.0.1_gc_time'=834ms '127.0.0.1_heap_usage'=29.1%;;90 '127.0.0.1_heap_used'=312475648B '127.0.0.1_threads'=42
```

**An MBean the agent cannot find is CRITICAL and named in the message; the unread attribute is not graphed:**

```
check_jvm attribute=x=com.example:type=Cache/Hits
CRITICAL: error: x: com.example:type=Cache: javax.management.InstanceNotFoundException : com.example:type=Cache: heap 298MB of 1GB (29.1%), 42 threads, 123 collections|'127.0.0.1_gc_count'=123c '127.0.0.1_gc_time'=834ms '127.0.0.1_heap_usage'=29.1%;80;90 '127.0.0.1_heap_used'=312475648B '127.0.0.1_threads'=42
```

**An unreachable agent is UNKNOWN (exit status 3), with the error as the message and no performance data:**

```
check_jvm url=http://127.0.0.1:8778/jolokia/
http://127.0.0.1:8778/jolokia/: error: Failed to connect to 127.0.0.1:8778: Connection refused
```



<a id="check_jvm_sources"></a>
#### Data sources and privileges

| Source                                                                                                                                                                                                                                                                                                                                                                                                                                                                           | Provides                                                                                  | Privilege | Requires                                                                                                                                                                                                                                                                                                                    | Notes  |
|----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|-------------------------------------------------------------------------------------------|-----------|-----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|--------|
| HTTP POST of one Jolokia bulk read request, JSON (default `http://127.0.0.1:8778/jolokia/`): `java.lang:type=Memory` (`HeapMemoryUsage`, `NonHeapMemoryUsage`), `java.lang:type=Threading` (`ThreadCount`, `DaemonThreadCount`, `PeakThreadCount`), `java.lang:type=Runtime` (`Uptime`, `VmName`, `VmVendor`, `VmVersion`, `SpecVersion`), `java.lang:type=ClassLoading` (`LoadedClassCount`) and `java.lang:type=GarbageCollector,name=*` (`CollectionCount`, `CollectionTime`) | heap, non-heap, thread, class, uptime, VM identity and garbage collection keywords        | none      | A Jolokia agent (JVM agent or WAR) attached to the application and reachable from the agent<br>Credentials for HTTP Basic authentication (`username=` / `password=`) when the endpoint requires them<br>OpenSSL in the build for an `https://` URL; certificates verified against `${ca-path}` by default (`ca=` overrides) | note 1 |
| One more read in the same bulk POST per `attribute=alias=mbean/attribute[/path]`                                                                                                                                                                                                                                                                                                                                                                                                 | a keyword per alias (number, string or JSON text), with float perfdata for numeric values | none      | The MBean registered in the JVM and readable through the Jolokia agent's access policy                                                                                                                                                                                                                                      | note 2 |

1. *Without it:* No JVM data means UNKNOWN with `<url>: <error>` and no perfdata: no HTTP response (connection refused, timeout, DNS failure, invalid URL), a non-2xx answer (`http_<code>`), a top-level Jolokia error such as an access-policy denial (`error: <message>`), a body that is not the expected bulk response (`parse_error`), or a failed read of one of these platform MBeans (`error: <mbean>: <message>`).
2. *Without it:* The first failed read sets `result` to `error: <alias>: <mbean>: <message>` (critical under the default thresholds) and leaves that alias `unread`, so a numeric threshold over it is false; the other reads are still reported.

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_jvm_options"></a>
#### Command-line Arguments

<a id="check_jvm_username"></a>
<a id="check_jvm_password"></a>
<a id="check_jvm_attribute"></a>

        
        
        
        
        
        
        
        
        
        
| Option                                | Default Value                  | Description                                                                                                                                                                                                                                                                                                                           |
|---------------------------------------|--------------------------------|---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| [url](#check_jvm_url)                 | http://127.0.0.1:8778/jolokia/ | URL of the status endpoint (http://host[:port]/path or https://...).                                                                                                                                                                                                                                                                  |
| [timeout](#check_jvm_timeout)         | 30                             | Connection/read timeout in seconds.                                                                                                                                                                                                                                                                                                   |
| username                              |                                | Username for HTTP Basic authentication.                                                                                                                                                                                                                                                                                               |
| password                              |                                | Password for HTTP Basic authentication.                                                                                                                                                                                                                                                                                               |
| [tls-version](#check_jvm_tls-version) | tlsv1.2+                       | TLS version for https (tlsv1.0, tlsv1.1, tlsv1.2, tlsv1.2+, tlsv1.3, sslv3).                                                                                                                                                                                                                                                          |
| [verify](#check_jvm_verify)           | peer                           | Certificate verify mode for https: none, peer, peer-cert, fail-if-no-cert, fail-if-no-peer-cert, client-certificate.                                                                                                                                                                                                                  |
| [ca](#check_jvm_ca)                   | ${ca-path}                     | Path to a CA bundle used to verify the server certificate.                                                                                                                                                                                                                                                                            |
| attribute                             |                                | Read an MBean attribute as a filter keyword: 'alias=mbean/attribute[/inner/path]' (repeatable). Write a / inside the MBean name as !/ (Jolokia's escape). Numeric values compare as numbers and become perfdata; example: attribute=sessions=Catalina:type=Manager,host=localhost,context=!/app/activeSessions "warn=sessions > 500". |
| [w](#check_jvm_w)                     | 80                             | Short form of warning: -w N is the same as warning="heap_usage > N" and replaces the default warning.                                                                                                                                                                                                                                 |
| [c](#check_jvm_c)                     | 90                             | Short form of critical: -c N is the same as critical="result != 'ok' or heap_usage > N": the default critical with its bound moved, the other conditions stay.                                                                                                                                                                        |



<h5 id="check_jvm_url">url:</h5>

URL of the status endpoint (http://host[:port]/path or https://...).

*Default Value:* `http://127.0.0.1:8778/jolokia/`

<h5 id="check_jvm_timeout">timeout:</h5>

Connection/read timeout in seconds.

*Default Value:* `30`

<h5 id="check_jvm_tls-version">tls-version:</h5>

TLS version for https (tlsv1.0, tlsv1.1, tlsv1.2, tlsv1.2+, tlsv1.3, sslv3).

*Default Value:* `tlsv1.2+`

<h5 id="check_jvm_verify">verify:</h5>

Certificate verify mode for https: none, peer, peer-cert, fail-if-no-cert, fail-if-no-peer-cert, client-certificate.

*Default Value:* `peer`

<h5 id="check_jvm_ca">ca:</h5>

Path to a CA bundle used to verify the server certificate.

*Default Value:* `${ca-path}`

<h5 id="check_jvm_w">w:</h5>

Short form of warning: -w N is the same as warning="heap_usage > N" and replaces the default warning.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.

*Default Value:* `80`

<h5 id="check_jvm_c">c:</h5>

Short form of critical: -c N is the same as critical="result != 'ok' or heap_usage > N": the default critical with its bound moved, the other conditions stay.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.

*Default Value:* `90`


**Common options:**

These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


| Option                                                                                                    | Default Value                                                                         |
|-----------------------------------------------------------------------------------------------------------|---------------------------------------------------------------------------------------|
| <a id="check_jvm_filter"></a>[filter](../common-options.md#filter)                                        |                                                                                       |
| <a id="check_jvm_warning"></a>[warning](../common-options.md#warning)                                     | heap_usage > 80                                                                       |
| <a id="check_jvm_warn"></a>[warn](../common-options.md#warn)                                              |                                                                                       |
| <a id="check_jvm_critical"></a>[critical](../common-options.md#critical)                                  | result != 'ok' or heap_usage > 90                                                     |
| <a id="check_jvm_crit"></a>[crit](../common-options.md#crit)                                              |                                                                                       |
| <a id="check_jvm_ok"></a>[ok](../common-options.md#ok)                                                    |                                                                                       |
| <a id="check_jvm_debug"></a>[debug](../common-options.md#debug)                                           | false                                                                                 |
| <a id="check_jvm_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                                                                 |
| <a id="check_jvm_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | unknown                                                                               |
| <a id="check_jvm_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                                                       |
| <a id="check_jvm_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                                                                 |
| <a id="check_jvm_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                                                     |
| <a id="check_jvm_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${list}                                                                    |
| <a id="check_jvm_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               |                                                                                       |
| <a id="check_jvm_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | No JVM queried                                                                        |
| <a id="check_jvm_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${result}: heap ${heap} (${heap_usage}%), ${threads} threads, ${gc_count} collections |
| <a id="check_jvm_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${host}                                                                               |
| <a id="check_jvm_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                                                                 |
| <a id="check_jvm_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                                                       |
| <a id="check_jvm_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                                                       |
| <a id="check_jvm_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                                                    |
| <a id="check_jvm_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                                                       |


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_jvm_filter_keys"></a>
#### Filter keywords

| Option            | Description                                                                                                                   |
|-------------------|-------------------------------------------------------------------------------------------------------------------------------|
| code              | HTTP status code of the response                                                                                              |
| collectors        | Names of the garbage collectors, comma separated                                                                              |
| daemon_threads    | Live daemon threads                                                                                                           |
| gc_count          | Garbage collections since the JVM started, summed over all collectors                                                         |
| gc_time           | Time spent in garbage collection since the JVM started in ms, summed over all collectors; takes durations, e.g. gc_time > 10m |
| heap              | Heap in use as human readable text, e.g. 512MB of 4GB (display only; threshold on heap_used or heap_usage)                    |
| heap_committed    | Heap the JVM has committed (reserved from the OS) in bytes                                                                    |
| heap_max          | Maximum heap size in bytes (-Xmx); -1 when the JVM has no defined maximum                                                     |
| heap_usage        | Heap in use as a percentage of the maximum heap (of the committed heap when there is no maximum)                              |
| heap_used         | Heap in use in bytes (takes size units, e.g. heap_used > 2G)                                                                  |
| host              | Host part of the URL                                                                                                          |
| loaded_classes    | Classes currently loaded                                                                                                      |
| nonheap_committed | Non-heap memory the JVM has committed in bytes                                                                                |
| nonheap_used      | Non-heap memory (metaspace, code cache) in use in bytes                                                                       |
| peak_threads      | Highest number of live threads since the JVM started                                                                          |
| port              | TCP port that was used                                                                                                        |
| result            | Result of the check: ok, parse_error, http_<code> or error: <message>                                                         |
| spec_version      | Java specification version the JVM implements (e.g. 21, or 1.8 for Java 8)                                                    |
| threads           | Live threads (daemon and non-daemon)                                                                                          |
| uptime            | Time since the JVM started in seconds; takes durations, e.g. uptime < 10m                                                     |
| url               | Full URL that was requested                                                                                                   |
| vm_name           | Name of the JVM implementation (e.g. OpenJDK 64-Bit Server VM)                                                                |
| vm_vendor         | Vendor of the JVM implementation                                                                                              |
| vm_version        | Version of the JVM implementation (e.g. 21.0.5+11-LTS)                                                                        |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_nginx_status

!!! warning "Experimental"

    This check command is experimental: it works, but its options, filter keywords
    and output may change in a future release. Please try it and report
    anything that does not behave the way you expect.

Check an NGINX server via its stub_status page.

#### About `check_nginx_status`

`check_nginx_status` fetches NGINX's
[stub_status](https://nginx.org/en/docs/http/ngx_http_stub_status_module.html)
page and exposes the reported values as filter keywords. The endpoint must be
enabled in the NGINX configuration, conventionally as `/nginx_status` (or
`/stub_status`):

```nginx
location /nginx_status {
    stub_status;
    allow 127.0.0.1;
    deny all;
}
```

The check emits a single record; connection thresholds are opt-in.
If the endpoint cannot be fetched (`invalid_url`, `http_<code>`, `error: ...`)
or does not look like a stub_status page, there is no data to judge: the check
returns **UNKNOWN** with `<url>: <reason>` as the message and no performance
data, so a graph shows a gap rather than a drop to zero.

`accepts`, `handled`, `requests` and `dropped` are cumulative since NGINX
started, so `dropped > 0` stays raised until the next restart once a drop has
ever happened; treat it as a "worker_connections is too low" indicator rather
than a live gauge.

**Jump to section:**

* [Sample Commands](#check_nginx_status_samples)
* [Data sources and privileges](#check_nginx_status_sources)
* [Command-line Arguments](#check_nginx_status_options)
* [Filter keywords](#check_nginx_status_filter_keys)


<a id="check_nginx_status_samples"></a>
#### Sample Commands

**Check a local NGINX via its stub_status endpoint:**

```
check_nginx_status url=http://127.0.0.1/nginx_status
OK: ok: 291 active (6 reading, 179 writing, 106 waiting)|'127.0.0.1_active'=291;0;0
```

**Alert when connections pile up:**

```
check_nginx_status url=http://127.0.0.1/nginx_status "warning=active > 200" "critical=active > 400"
WARNING: ok: 291 active (6 reading, 179 writing, 106 waiting)|'127.0.0.1_active'=291;200;400
```

**Alert when NGINX has started dropping connections (accepted minus handled):**

```
check_nginx_status url=http://127.0.0.1/nginx_status "warning=dropped > 0"
WARNING: ok: 291 active (6 reading, 179 writing, 106 waiting)|'127.0.0.1_active'=291;0;0 '127.0.0.1_dropped'=2c;0;0
```

**A server that is down is UNKNOWN, without performance data:**

```
check_nginx_status url=http://127.0.0.1:81/nginx_status
UNKNOWN: http://127.0.0.1:81/nginx_status: error: Failed to connect to 127.0.0.1:81: No connection could be made because the target machine actively refused it
```



<a id="check_nginx_status_sources"></a>
#### Data sources and privileges

| Source                                                                           | Provides                                                      | Privilege | Requires                                                             |
|----------------------------------------------------------------------------------|---------------------------------------------------------------|-----------|----------------------------------------------------------------------|
| HTTP GET of the NGINX stub_status page (default `http://127.0.0.1/nginx_status`) | active, reading, writing, waiting, accepts, handled, requests | none      | NGINX `stub_status` location configured and reachable from the agent |

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_nginx_status_options"></a>
#### Command-line Arguments

<a id="check_nginx_status_username"></a>
<a id="check_nginx_status_password"></a>

        
        
        
        
        
        
        
| Option                                         | Default Value                 | Description                                                                                                          |
|------------------------------------------------|-------------------------------|----------------------------------------------------------------------------------------------------------------------|
| [url](#check_nginx_status_url)                 | http://127.0.0.1/nginx_status | URL of the status endpoint (http://host[:port]/path or https://...).                                                 |
| [timeout](#check_nginx_status_timeout)         | 30                            | Connection/read timeout in seconds.                                                                                  |
| username                                       |                               | Username for HTTP Basic authentication.                                                                              |
| password                                       |                               | Password for HTTP Basic authentication.                                                                              |
| [tls-version](#check_nginx_status_tls-version) | tlsv1.2+                      | TLS version for https (tlsv1.0, tlsv1.1, tlsv1.2, tlsv1.2+, tlsv1.3, sslv3).                                         |
| [verify](#check_nginx_status_verify)           | peer                          | Certificate verify mode for https: none, peer, peer-cert, fail-if-no-cert, fail-if-no-peer-cert, client-certificate. |
| [ca](#check_nginx_status_ca)                   | ${ca-path}                    | Path to a CA bundle used to verify the server certificate.                                                           |



<h5 id="check_nginx_status_url">url:</h5>

URL of the status endpoint (http://host[:port]/path or https://...).

*Default Value:* `http://127.0.0.1/nginx_status`

<h5 id="check_nginx_status_timeout">timeout:</h5>

Connection/read timeout in seconds.

*Default Value:* `30`

<h5 id="check_nginx_status_tls-version">tls-version:</h5>

TLS version for https (tlsv1.0, tlsv1.1, tlsv1.2, tlsv1.2+, tlsv1.3, sslv3).

*Default Value:* `tlsv1.2+`

<h5 id="check_nginx_status_verify">verify:</h5>

Certificate verify mode for https: none, peer, peer-cert, fail-if-no-cert, fail-if-no-peer-cert, client-certificate.

*Default Value:* `peer`

<h5 id="check_nginx_status_ca">ca:</h5>

Path to a CA bundle used to verify the server certificate.

*Default Value:* `${ca-path}`


**Common options:**

These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


| Option                                                                                                             | Default Value                                                                            |
|--------------------------------------------------------------------------------------------------------------------|------------------------------------------------------------------------------------------|
| <a id="check_nginx_status_filter"></a>[filter](../common-options.md#filter)                                        |                                                                                          |
| <a id="check_nginx_status_warning"></a>[warning](../common-options.md#warning)                                     |                                                                                          |
| <a id="check_nginx_status_warn"></a>[warn](../common-options.md#warn)                                              |                                                                                          |
| <a id="check_nginx_status_critical"></a>[critical](../common-options.md#critical)                                  | result != 'ok'                                                                           |
| <a id="check_nginx_status_crit"></a>[crit](../common-options.md#crit)                                              |                                                                                          |
| <a id="check_nginx_status_ok"></a>[ok](../common-options.md#ok)                                                    |                                                                                          |
| <a id="check_nginx_status_debug"></a>[debug](../common-options.md#debug)                                           | false                                                                                    |
| <a id="check_nginx_status_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                                                                    |
| <a id="check_nginx_status_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | unknown                                                                                  |
| <a id="check_nginx_status_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                                                          |
| <a id="check_nginx_status_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                                                                    |
| <a id="check_nginx_status_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                                                        |
| <a id="check_nginx_status_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${list}                                                                       |
| <a id="check_nginx_status_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               |                                                                                          |
| <a id="check_nginx_status_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | No status page fetched                                                                   |
| <a id="check_nginx_status_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${result}: ${active} active (${reading} reading, ${writing} writing, ${waiting} waiting) |
| <a id="check_nginx_status_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${host}                                                                                  |
| <a id="check_nginx_status_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                                                                    |
| <a id="check_nginx_status_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                                                          |
| <a id="check_nginx_status_c"></a>[c](../common-options.md#c)                                                       |                                                                                          |
| <a id="check_nginx_status_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                                                          |
| <a id="check_nginx_status_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                                                       |
| <a id="check_nginx_status_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                                                          |
| <a id="check_nginx_status_w"></a>[w](../common-options.md#w)                                                       |                                                                                          |


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_nginx_status_filter_keys"></a>
#### Filter keywords

| Option   | Description                                                            |
|----------|------------------------------------------------------------------------|
| accepts  | Accepted connections since start                                       |
| active   | Active client connections (including waiting)                          |
| code     | HTTP status code of the response                                       |
| dropped  | Connections accepted but not handled (resource exhaustion) since start |
| handled  | Handled connections since start                                        |
| host     | Host part of the URL                                                   |
| port     | TCP port that was used                                                 |
| reading  | Connections where nginx is reading the request                         |
| requests | Requests served since start                                            |
| result   | Result of the check: ok, parse_error, http_<code> or error: <message>  |
| url      | Full URL that was requested                                            |
| waiting  | Idle keep-alive connections                                            |
| writing  | Connections where nginx is writing the response                        |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_nsclient_web_online

!!! warning "Experimental"

    This check command is experimental: it works, but its options, filter keywords
    and output may change in a future release. Please try it and report
    anything that does not behave the way you expect.

Query the REST API of a remote NSClient++ agent (reachability or a remote check).

#### About `check_nsclient_web_online`

`check_nsclient_web_online` queries the REST API of a **remote** NSClient++ 
agent over HTTPS. It has two modes:

* **Reachability probe** (no `command=`): it hits `/api/v1/info` and reports
  **OK** `REST API reachable …` when the agent answers, **CRITICAL** when it
  cannot be reached or authentication fails.
* **Remote check** (`command=<check>`): it runs that check on the remote agent
  (`/api/v1/queries/<check>/commands/execute`) and passes the remote Nagios
  status **and** message straight through, so the local result mirrors what the
  remote agent returned.

This is intended for *liveness / availability* monitoring of an agent from a
central host. (A fuller "run remote checks" command — `check_nsclient_web` — is
planned separately; this one focuses on whether the web API is online.)

Arguments:

| Argument            | Description                                                        |
|---------------------|-------------------------------------------------------------------|
| `url`               | Base URL of the remote agent, e.g. `https://host:8443`            |
| `host` / `port`     | Alternative to `url`; `port` defaults to `8443`                   |
| `password`          | REST API password (sent as the `password` header, as user `admin`)|
| `user`              | Optional username → switches to HTTP Basic authentication         |
| `command`           | Remote check to run (omit for a plain reachability probe)         |
| `argument`          | Argument for the remote check; repeat for multiple                |
| `timeout`           | Timeout in milliseconds for the connect (TLS handshake included) and each read and write; default `30000`, applied in whole seconds, rounded up |
| `tls-version`       | TLS version (default `tlsv1.2+`)                                  |
| `verify`            | Certificate verify mode (default `peer`)                          |
| `ca`                | CA bundle to verify the remote certificate (default `${ca-path}`) |

The remote certificate is verified by default (`verify=peer`) against the
agent's own trust bundle, because the check sends the remote agent's API
password and an unverified connection hands that password to whichever host
answers for the address.

An agent still presenting the self-signed certificate it generates on first
start is reached by pointing `ca=` at that certificate and using
`verify=peer-cert`:

```
check_nsclient_web_online host=agent.example.com password=... \
    ca=/etc/nsclient/agent.pem verify=peer-cert
```

`verify=none` keeps the connection encrypted but leaves the agent
unauthenticated; it now has to be asked for explicitly.

**Jump to section:**

* [Sample Commands](#check_nsclient_web_online_samples)
* [Data sources and privileges](#check_nsclient_web_online_sources)


<a id="check_nsclient_web_online_samples"></a>
#### Sample Commands

**Check that a remote NSClient++ agent's REST API is reachable:**

```
check_nsclient_web_online url=https://192.168.56.10:8443 password=secret
OK: REST API reachable on https://192.168.56.10:8443
```

**Give host and port separately instead of a URL:**

```
check_nsclient_web_online host=192.168.56.10 port=8443 password=secret
OK: REST API reachable on https://192.168.56.10:8443
```

**Run a check on the remote agent and pass its result through:**

```
check_nsclient_web_online url=https://192.168.56.10:8443 password=secret command=check_cpu
OK: CPU load is ok.
```

**Pass arguments to the remote check (repeat `argument=`):**

```
check_nsclient_web_online url=https://192.168.56.10:8443 password=secret command=check_drivesize argument=drive=/ "argument=warn=used>80%"
OK: / 42.1% used
```

**A wrong password reports the authentication failure:**

```
check_nsclient_web_online url=https://192.168.56.10:8443 password=wrong
CRITICAL: Authentication failed (HTTP 403) on https://192.168.56.10:8443
```

**An unreachable agent is CRITICAL:**

```
check_nsclient_web_online url=https://192.168.56.10:9999 password=secret
CRITICAL: Failed to reach https://192.168.56.10:9999: Connection refused
```



<a id="check_nsclient_web_online_sources"></a>
#### Data sources and privileges

| Source                                                                                                          | Provides                                   | Privilege | Requires                                                                                                                                                                                                                    |
|-----------------------------------------------------------------------------------------------------------------|--------------------------------------------|-----------|-----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| HTTPS request to a remote NSClient++ REST API (`/api/v1/info`, or `/api/v1/queries/<command>/commands/execute`) | reachability, or the remote check's result | none      | Remote NSClient++ with the web server enabled and reachable<br>The remote agent's API password or user credentials<br>OpenSSL in the build for TLS; certificates verified against `${ca-path}` by default (`ca=` overrides) |

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).



### check_ntp_offset

Query an NTP server and check the offset between the local clock and the server.

#### Is the clock wrong, or is the source unstable?

`offset` answers the first question. A source can answer promptly with a
believable offset and still be unusable, because that offset will not hold
still — that is what the remaining keywords (`jitter`, `samples`, `root_delay`
and `root_dispersion`) are for.

`root_delay` and `root_dispersion` come straight out of the packet header, so
they need no extra traffic and are available from the default single query.
They are the server's own statement about its accuracy — useful for spotting a
source that has lost its upstream and is coasting on a free-running clock,
which it will happily keep serving:

```
check_ntp_offset server=ntp.example.com "top-syntax=${list}" "detail-syntax=${server} root_delay=${root_delay}ms root_dispersion=${root_dispersion}ms stratum=${stratum}"
OK: ntp.example.com root_delay=11ms root_dispersion=33ms stratum=2
```

#### Measuring jitter (`samples`)

Jitter is the variation *between* measurements, so it needs more than one.
**`samples` defaults to 1**, which sends a single query exactly as before and
leaves `jitter` unmeasured:

```
check_ntp_offset server=ntp.example.com "top-syntax=${list}" "detail-syntax=samples=${samples} jitter=${jitter}"
OK: samples=1 jitter=unknown
```

Raise it to measure:

```
check_ntp_offset server=ntp.example.com samples=6 "warn=jitter > 50" "crit=jitter > 100" "top-syntax=${list}" "detail-syntax=${server} jitter=${jitter}ms over ${samples} samples"
WARNING: ntp.example.com jitter=70ms over 6 samples|'ntp.example.com_jitter'=70ms;50;100
```

`jitter` is an *optional number*: until measured it renders as `unknown`,
**every numeric comparison on it is false** (in both directions), and no jitter
perfdata is emitted — a sentinel would poison the series. The string form is
the presence test:

```
check_ntp_offset server=ntp.example.com samples=6 "warn=jitter > 50" "crit=jitter = 'unknown'"
```

Note that a threshold like `jitter > 50` is simply false while unmeasured, so
leaving `samples` at its default silently never alerts — set both together, or
add the `= 'unknown'` clause to catch a misconfiguration.

> **Upgrading.** `jitter` used to report `-1` before two samples existed. A
> filter written against that sentinel (`jitter = -1`) no longer matches and
> must become `jitter = 'unknown'`; perfdata is omitted rather than plotted as
> `-1` until the value is real.

Three things worth knowing about how the burst behaves:

* **Sampling stops at the first failure.** An unreachable or slow server costs
  one timeout, not `samples` of them, so raising `samples` does not multiply
  the worst-case runtime of the check.
* **The reported `offset` and `time` come from the quickest exchange.** A
  delayed packet biases the offset by roughly half its extra delay, so the
  fastest round trip is the most trustworthy estimate. With the default of one
  sample this is simply that sample.
* **A steady offset produces no jitter.** A clock that is consistently five
  seconds wrong is inaccurate but perfectly stable, so it shows a large
  `offset` and a near-zero `jitter`. The two conditions are independent and
  worth alerting on separately:

```
check_ntp_offset server=ntp.example.com samples=6 "warn=offset > 100 or jitter > 50" "crit=offset > 1000 or jitter > 200 or stratum >= 16" "top-syntax=${list}" "detail-syntax=offset=${offset_signed}ms jitter=${jitter}ms"
WARNING: offset=35ms jitter=70ms|'ntp.example.com_jitter'=70ms;50;200
```

**Jump to section:**

* [Sample Commands](#check_ntp_offset_samples)
* [Data sources and privileges](#check_ntp_offset_sources)
* [Command-line Arguments](#check_ntp_offset_options)
* [Filter keywords](#check_ntp_offset_filter_keys)


<a id="check_ntp_offset_samples"></a>
#### Sample Commands

**Default check against a single NTP server:**

```
check_ntp_offset server=pool.ntp.org
L        cli OK: OK: pool.ntp.org offset=1326ms stratum=2
L        cli  Performance data: 'pool.ntp.org'=1326;60000;120000 'pool.ntp.org_stratum'=2;16;16
```

**Multiple servers via comma list (averaged across answers):**

```
check_ntp_offset "servers=0.pool.ntp.org,1.pool.ntp.org,2.pool.ntp.org" timeout=2000
L        cli OK: OK: 0.pool.ntp.org offset=1326ms stratum=2, 1.pool.ntp.org offset=1327ms stratum=1, 2.pool.ntp.org offset=1329ms stratum=2
L        cli  Performance data: '0.pool.ntp.org'=1326;60000;120000 '0.pool.ntp.org_stratum'=2;16;16 '1.pool.ntp.org'=1327;60000;120000 '1.pool.ntp.org_stratum'=1;16;16 '2.pool.ntp.org'=1329;60000;120000 '2.pool.ntp.org_stratum'=2;16;16
```

**Custom port and timeout:**

```
check_ntp_offset server=time.example.com port=123 timeout=1500
check_ntp_offset server=time.example.com port=123 timeout=1500
L        cli OK: OK: time.example.com offset=0ms stratum=0
L        cli  Performance data: 'time.example.com'=0;60000;120000 'time.example.com_stratum'=0;16;16
```

**Tighter thresholds (alert when more than 50ms / 200ms off):**

```
check_ntp_offset server=pool.ntp.org "warn=offset > 50 or stratum >= 8" "crit=offset > 200 or stratum >= 16"
L        cli CRITICAL: CRITICAL: pool.ntp.org offset=1326ms stratum=1
L        cli  Performance data: 'pool.ntp.org'=1326;50;200 'pool.ntp.org_stratum'=1;8;16
```

**Use signed offset to distinguish ahead vs behind:**

```
check_ntp_offset server=pool.ntp.org "top-syntax=%(status): %(list)" "detail-syntax=%(server) signed=%(offset_signed)ms abs=%(offset)ms s=%(stratum)"
L        cli OK: OK: pool.ntp.org signed=1327ms abs=1327ms s=1
L        cli  Performance data: 'pool.ntp.org'=1327;60000;120000 'pool.ntp.org_stratum'=1;16;16
```

**Default check via NRPE:**

```
check_nscp_client --host 192.168.56.103 --command check_ntp_offset --argument "server=pool.ntp.org"
OK: pool.ntp.org offset=1326ms stratum=2| 'pool.ntp.org'=1326;60000;120000 'pool.ntp.org_stratum'=2;16;16
```


**Measure jitter across a burst of samples (needs `samples` >= 2):**

```
check_ntp_offset server=ntp.example.com samples=6 "warn=jitter > 50" "crit=jitter > 100" "top-syntax=${list}" "detail-syntax=${server} jitter=${jitter}ms over ${samples} samples"
WARNING: ntp.example.com jitter=70ms over 6 samples|'ntp.example.com_jitter'=70ms;50;100
```

**Alert on an inaccurate clock and an unstable source independently:**

```
check_ntp_offset server=ntp.example.com samples=6 "warn=offset > 100 or jitter > 50" "crit=offset > 1000 or jitter > 200 or stratum >= 16" "top-syntax=${list}" "detail-syntax=offset=${offset_signed}ms jitter=${jitter}ms"
WARNING: offset=35ms jitter=70ms|'ntp.example.com_jitter'=70ms;50;200
```

**Report what the server claims about its own accuracy (no extra traffic):**

```
check_ntp_offset server=ntp.example.com "top-syntax=${list}" "detail-syntax=${server} root_delay=${root_delay}ms root_dispersion=${root_dispersion}ms stratum=${stratum}"
OK: ntp.example.com root_delay=11ms root_dispersion=33ms stratum=2
```



<a id="check_ntp_offset_sources"></a>
#### Data sources and privileges

| Source                                                                             | Provides                                                   | Privilege | Requires                                                    |
|------------------------------------------------------------------------------------|------------------------------------------------------------|-----------|-------------------------------------------------------------|
| SNTP query over UDP to `server=` (default port 123), compared with the local clock | offset, stratum, jitter, root_delay, root_dispersion, time | none      | Network reachability of the NTP server (UDP 123 by default) |

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_ntp_offset_options"></a>
#### Command-line Arguments

<a id="check_ntp_offset_server"></a>
<a id="check_ntp_offset_servers"></a>
<a id="check_ntp_offset_address-family"></a>

        
        
        
        
        
        
        
        
| Option                               | Default Value | Description                                                                                                                                                                                                                             |
|--------------------------------------|---------------|-----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| server                               |               | NTP server to query (may be given multiple times).                                                                                                                                                                                      |
| servers                              |               | Comma separated list of NTP servers to query.                                                                                                                                                                                           |
| [port](#check_ntp_offset_port)       | 123           | UDP port to use (default: 123).                                                                                                                                                                                                         |
| [timeout](#check_ntp_offset_timeout) | 5000          | Timeout in milliseconds.                                                                                                                                                                                                                |
| address-family                       |               | IP version to use: any (default, let the resolver choose), ipv4 or ipv6. Accepts 4/v4/inet and 6/v6/inet6 as aliases.                                                                                                                   |
| [samples](#check_ntp_offset_samples) | 1             | Number of queries to send to each server (default: 1). At least 2 are needed for the jitter keyword, which is the variation between samples; sampling stops at the first failure so an unreachable server still costs only one timeout. |
| [w](#check_ntp_offset_w)             | 50ms          | Short form of warning: -w N is the same as warning="offset > N*1000 or stratum >= 16": the default warning with its bound moved, the other conditions stay.                                                                             |
| [c](#check_ntp_offset_c)             | 100ms         | Short form of critical: -c N is the same as critical="offset > N*1000 or stratum >= 16 or result != 'ok'": the default critical with its bound moved, the other conditions stay.                                                        |



<h5 id="check_ntp_offset_port">port:</h5>

UDP port to use (default: 123).

*Default Value:* `123`

<h5 id="check_ntp_offset_timeout">timeout:</h5>

Timeout in milliseconds.

*Default Value:* `5000`

<h5 id="check_ntp_offset_samples">samples:</h5>

Number of queries to send to each server (default: 1). At least 2 are needed for the jitter keyword, which is the variation between samples; sampling stops at the first failure so an unreachable server still costs only one timeout.

*Default Value:* `1`

<h5 id="check_ntp_offset_w">w:</h5>

Short form of warning: -w N is the same as warning="offset > N*1000 or stratum >= 16": the default warning with its bound moved, the other conditions stay.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.
A number without a unit is in seconds, which the keyword counts in milliseconds; ms, s, m, h, d and w are accepted as units (500ms, 5m).

*Default Value:* `50ms`

<h5 id="check_ntp_offset_c">c:</h5>

Short form of critical: -c N is the same as critical="offset > N*1000 or stratum >= 16 or result != 'ok'": the default critical with its bound moved, the other conditions stay.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.
A number without a unit is in seconds, which the keyword counts in milliseconds; ms, s, m, h, d and w are accepted as units (500ms, 5m).

*Default Value:* `100ms`


**Common options:**

These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


| Option                                                                                                           | Default Value                                          |
|------------------------------------------------------------------------------------------------------------------|--------------------------------------------------------|
| <a id="check_ntp_offset_filter"></a>[filter](../common-options.md#filter)                                        |                                                        |
| <a id="check_ntp_offset_warning"></a>[warning](../common-options.md#warning)                                     | offset > 50 or stratum >= 16                           |
| <a id="check_ntp_offset_warn"></a>[warn](../common-options.md#warn)                                              |                                                        |
| <a id="check_ntp_offset_critical"></a>[critical](../common-options.md#critical)                                  | offset > 100 or stratum >= 16 or result != 'ok'        |
| <a id="check_ntp_offset_crit"></a>[crit](../common-options.md#crit)                                              |                                                        |
| <a id="check_ntp_offset_ok"></a>[ok](../common-options.md#ok)                                                    |                                                        |
| <a id="check_ntp_offset_debug"></a>[debug](../common-options.md#debug)                                           | false                                                  |
| <a id="check_ntp_offset_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                                  |
| <a id="check_ntp_offset_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | ignored                                                |
| <a id="check_ntp_offset_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                        |
| <a id="check_ntp_offset_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                                  |
| <a id="check_ntp_offset_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                      |
| <a id="check_ntp_offset_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${problem_list}                             |
| <a id="check_ntp_offset_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): %(list)                                     |
| <a id="check_ntp_offset_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | No NTP server checked                                  |
| <a id="check_ntp_offset_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${server} offset=${offset_signed}ms stratum=${stratum} |
| <a id="check_ntp_offset_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${server}                                              |
| <a id="check_ntp_offset_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                                  |
| <a id="check_ntp_offset_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                        |
| <a id="check_ntp_offset_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                        |
| <a id="check_ntp_offset_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                     |
| <a id="check_ntp_offset_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                        |


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_ntp_offset_filter_keys"></a>
#### Filter keywords

| Option          | Description                                                                                                                                                                                                                                                                               |
|-----------------|-------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| jitter          | RMS variation between the sampled offsets, in milliseconds; 'unknown' when fewer than 2 samples were taken (raise samples= to measure it). Renders as 'unknown', compares false against every number until measured, and emits no perfdata until real; `jitter = 'unknown'` tests for it. |
| offset          | Absolute clock offset between local host and server, in milliseconds                                                                                                                                                                                                                      |
| offset_signed   | Signed clock offset (positive = local clock is ahead of server), in milliseconds                                                                                                                                                                                                          |
| port            | UDP port the query was sent to                                                                                                                                                                                                                                                            |
| result          | Textual result of the query (ok, timeout, error, ...)                                                                                                                                                                                                                                     |
| root_delay      | Round trip delay the server reports to its own reference clock, in milliseconds                                                                                                                                                                                                           |
| root_dispersion | Maximum error the server claims for the time it is serving, in milliseconds                                                                                                                                                                                                               |
| samples         | Number of samples that answered                                                                                                                                                                                                                                                           |
| server          | NTP server that was queried                                                                                                                                                                                                                                                               |
| stratum         | Stratum reported by the server (0..16)                                                                                                                                                                                                                                                    |
| time            | Round trip time of the NTP query in milliseconds                                                                                                                                                                                                                                          |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_phpfpm_status

!!! warning "Experimental"

    This check command is experimental: it works, but its options, filter keywords
    and output may change in a future release. Please try it and report
    anything that does not behave the way you expect.

Check a PHP-FPM pool via its status page.

#### About `check_phpfpm_status`

`check_phpfpm_status` fetches a PHP-FPM pool's status page (the default text
format) and exposes the reported values as filter keywords. The page must be
enabled in the pool configuration (`pm.status_path = /status`) and the location
routed to FPM in the web server in front of it (or served via `fastcgi` on a
dedicated port).

The check emits a single record. By default it goes **warning** when requests
are waiting in the listen queue (`listen_queue > 0` — the pool has no free
worker to pick them up).
If the endpoint cannot be fetched (`invalid_url`, `http_<code>`, `error: ...`)
or does not look like an FPM status page, there is no data to judge: the check
returns **UNKNOWN** with `<url>: <reason>` as the message and no performance
data, so a graph shows a gap rather than a drop to zero.

`max_children_reached`, `slow_requests`, `max_listen_queue` and
`accepted_conn` are cumulative since the pool (re)started; a threshold on them
stays raised until the counter resets on reload.

**Jump to section:**

* [Sample Commands](#check_phpfpm_status_samples)
* [Data sources and privileges](#check_phpfpm_status_sources)
* [Command-line Arguments](#check_phpfpm_status_options)
* [Filter keywords](#check_phpfpm_status_filter_keys)


<a id="check_phpfpm_status_samples"></a>
#### Sample Commands

**Check a PHP-FPM pool via its status page:**

```
check_phpfpm_status url=http://127.0.0.1/status
OK: ok: pool www: 3 active, 7 idle, 0 queued|'www_active_processes'=3;0;0 'www_idle_processes'=7;0;0 'www_listen_queue'=0;0;0
```

**The default warning fires when requests are queueing up (the pool is saturated):**

```
check_phpfpm_status url=http://127.0.0.1/status
WARNING: ok: pool www: 8 active, 0 idle, 4 queued|'www_active_processes'=8;0;0 'www_idle_processes'=0;0;0 'www_listen_queue'=4;0;0
```

**Alert when the pool has ever hit pm.max_children or logged slow requests:**

```
check_phpfpm_status url=http://127.0.0.1/status "critical=max_children_reached > 0" "warning=slow_requests > 4"
CRITICAL: ok: pool www: 3 active, 7 idle, 0 queued|'www_max_children_reached'=1c;0;0 'www_slow_requests'=5c;4;0 'www_active_processes'=3;0;0 'www_idle_processes'=7;0;0 'www_listen_queue'=0;0;0
```

**An FPM pool that is down (or a missing status location) is UNKNOWN, without performance data:**

```
check_phpfpm_status url=http://127.0.0.1/status
UNKNOWN: http://127.0.0.1/status: http_404
```



<a id="check_phpfpm_status_sources"></a>
#### Data sources and privileges

| Source                                                                       | Provides                        | Privilege | Requires                                                          |
|------------------------------------------------------------------------------|---------------------------------|-----------|-------------------------------------------------------------------|
| HTTP GET of the PHP-FPM pool status page (default `http://127.0.0.1/status`) | pool process and queue keywords | none      | `pm.status_path` enabled in the pool and routed by the web server |

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_phpfpm_status_options"></a>
#### Command-line Arguments

<a id="check_phpfpm_status_username"></a>
<a id="check_phpfpm_status_password"></a>

        
        
        
        
        
        
        
        
        
| Option                                          | Default Value           | Description                                                                                                                                                      |
|-------------------------------------------------|-------------------------|------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| [url](#check_phpfpm_status_url)                 | http://127.0.0.1/status | URL of the status endpoint (http://host[:port]/path or https://...).                                                                                             |
| [timeout](#check_phpfpm_status_timeout)         | 30                      | Connection/read timeout in seconds.                                                                                                                              |
| username                                        |                         | Username for HTTP Basic authentication.                                                                                                                          |
| password                                        |                         | Password for HTTP Basic authentication.                                                                                                                          |
| [tls-version](#check_phpfpm_status_tls-version) | tlsv1.2+                | TLS version for https (tlsv1.0, tlsv1.1, tlsv1.2, tlsv1.2+, tlsv1.3, sslv3).                                                                                     |
| [verify](#check_phpfpm_status_verify)           | peer                    | Certificate verify mode for https: none, peer, peer-cert, fail-if-no-cert, fail-if-no-peer-cert, client-certificate.                                             |
| [ca](#check_phpfpm_status_ca)                   | ${ca-path}              | Path to a CA bundle used to verify the server certificate.                                                                                                       |
| [w](#check_phpfpm_status_w)                     | 0                       | Short form of warning: -w N is the same as warning="listen_queue > N" and replaces the default warning.                                                          |
| [c](#check_phpfpm_status_c)                     |                         | Short form of critical: -c N is the same as critical="listen_queue > N or result != 'ok'": the default critical with its bound moved, the other conditions stay. |



<h5 id="check_phpfpm_status_url">url:</h5>

URL of the status endpoint (http://host[:port]/path or https://...).

*Default Value:* `http://127.0.0.1/status`

<h5 id="check_phpfpm_status_timeout">timeout:</h5>

Connection/read timeout in seconds.

*Default Value:* `30`

<h5 id="check_phpfpm_status_tls-version">tls-version:</h5>

TLS version for https (tlsv1.0, tlsv1.1, tlsv1.2, tlsv1.2+, tlsv1.3, sslv3).

*Default Value:* `tlsv1.2+`

<h5 id="check_phpfpm_status_verify">verify:</h5>

Certificate verify mode for https: none, peer, peer-cert, fail-if-no-cert, fail-if-no-peer-cert, client-certificate.

*Default Value:* `peer`

<h5 id="check_phpfpm_status_ca">ca:</h5>

Path to a CA bundle used to verify the server certificate.

*Default Value:* `${ca-path}`

<h5 id="check_phpfpm_status_w">w:</h5>

Short form of warning: -w N is the same as warning="listen_queue > N" and replaces the default warning.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.

*Default Value:* `0`

<h5 id="check_phpfpm_status_c">c:</h5>

Short form of critical: -c N is the same as critical="listen_queue > N or result != 'ok'": the default critical with its bound moved, the other conditions stay.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.



**Common options:**

These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


| Option                                                                                                              | Default Value                                                                                       |
|---------------------------------------------------------------------------------------------------------------------|-----------------------------------------------------------------------------------------------------|
| <a id="check_phpfpm_status_filter"></a>[filter](../common-options.md#filter)                                        |                                                                                                     |
| <a id="check_phpfpm_status_warning"></a>[warning](../common-options.md#warning)                                     | listen_queue > 0                                                                                    |
| <a id="check_phpfpm_status_warn"></a>[warn](../common-options.md#warn)                                              |                                                                                                     |
| <a id="check_phpfpm_status_critical"></a>[critical](../common-options.md#critical)                                  | result != 'ok'                                                                                      |
| <a id="check_phpfpm_status_crit"></a>[crit](../common-options.md#crit)                                              |                                                                                                     |
| <a id="check_phpfpm_status_ok"></a>[ok](../common-options.md#ok)                                                    |                                                                                                     |
| <a id="check_phpfpm_status_debug"></a>[debug](../common-options.md#debug)                                           | false                                                                                               |
| <a id="check_phpfpm_status_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                                                                               |
| <a id="check_phpfpm_status_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | unknown                                                                                             |
| <a id="check_phpfpm_status_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                                                                     |
| <a id="check_phpfpm_status_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                                                                               |
| <a id="check_phpfpm_status_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                                                                   |
| <a id="check_phpfpm_status_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${list}                                                                                  |
| <a id="check_phpfpm_status_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               |                                                                                                     |
| <a id="check_phpfpm_status_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | No status page fetched                                                                              |
| <a id="check_phpfpm_status_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${result}: pool ${pool}: ${active_processes} active, ${idle_processes} idle, ${listen_queue} queued |
| <a id="check_phpfpm_status_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${pool}                                                                                             |
| <a id="check_phpfpm_status_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                                                                               |
| <a id="check_phpfpm_status_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                                                                     |
| <a id="check_phpfpm_status_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                                                                     |
| <a id="check_phpfpm_status_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                                                                  |
| <a id="check_phpfpm_status_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                                                                     |


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_phpfpm_status_filter_keys"></a>
#### Filter keywords

| Option               | Description                                                             |
|----------------------|-------------------------------------------------------------------------|
| accepted_conn        | Connections accepted since start                                        |
| active_processes     | Workers currently serving requests                                      |
| code                 | HTTP status code of the response                                        |
| host                 | Host part of the URL                                                    |
| idle_processes       | Idle (spare) workers                                                    |
| listen_queue         | Requests currently waiting in the listen queue                          |
| listen_queue_len     | Size of the socket listen queue                                         |
| max_active_processes | Highest number of simultaneously active workers since start             |
| max_children_reached | Times the pool hit pm.max_children since start (the pool was saturated) |
| max_listen_queue     | Highest listen queue length seen since start                            |
| pool                 | Name of the FPM pool                                                    |
| port                 | TCP port that was used                                                  |
| process_manager      | Process manager mode (static, dynamic or ondemand)                      |
| result               | Result of the check: ok, parse_error, http_<code> or error: <message>   |
| slow_requests        | Requests that exceeded request_slowlog_timeout                          |
| total_processes      | Total workers in the pool                                               |
| url                  | Full URL that was requested                                             |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_ping

Ping another host and check the result.

#### Jitter

Beyond "does it answer" (`loss`) and "how fast" (`time`), `check_ping` reports
how *steady* the latency is with `jitter`, the mean variation between the
round trip times in ms.

Jitter is the variation *between* packets, so it needs more than one. **`count`
defaults to 1**, which leaves `jitter` unmeasured; raise it to measure:

```
check_ping host=gw.example.com count=10 "warn=jitter > 20" "crit=jitter > 50" "top-syntax=${list}" "detail-syntax=${host} rtt=${time}ms jitter=${jitter}ms"
```

`jitter` is an *optional number*: until it can be measured it renders as
`unknown`, **every numeric comparison on it is false** (in both directions —
`jitter > 20` and `jitter < 20` alike), and no jitter perfdata is emitted. Test
for the unmeasured state explicitly with the string form:

```
check_ping host=gw.example.com count=10 "warn=jitter > 20 or jitter = 'unknown'"
```

Note that leaving `count` at its default means `jitter > 20` silently never
alerts — set both together, or add the `= 'unknown'` clause to catch it.

> **Upgrading.** `jitter` and `ttl` used to report `-1` when unmeasurable.
> Filters written against that sentinel (`jitter = -1`, `ttl != -1`) no longer
> match anything and must become `jitter = 'unknown'` / `ttl != 'unknown'`.
> Perfdata for an unmeasured value is now omitted rather than plotted as `-1`,
> so RRD-backed graphs will see the metric appear and disappear.

**A slow link is not a jittery one.** A host that consistently answers in 250 ms
has a large `time` and near-zero `jitter`; a host alternating between 10 ms and
200 ms has a small average `time` and large `jitter`. Latency-sensitive traffic
(VoIP, RDP, database replication) cares about the second far more than the
first, which is why they threshold separately:

```
check_ping host=voip-gw.example.com count=20 "warn=jitter > 30 or loss > 1%" "crit=jitter > 60 or loss > 5%"
```

**On the `total` row, `jitter` is the worst value across hosts**, not a jitter
computed over all the hosts' round trip times pooled together — mixing a fast
host with a slow one would manufacture a large number that describes nothing.
So a fleet-wide `crit=jitter > 50` fires when *any* host is that unstable:

```
check_ping hosts=a.example.com,b.example.com,c.example.com count=10 total=true "crit=jitter > 50"
```

Note that `time` remains the round trip time of the **last** reply, not an
average over the burst.

#### TTL

`ttl` and the `ttl=` argument are two different numbers that share a name, the
same way `ping -t` and the `ttl=` in its output do. The `ttl=N` *argument* is
the TTL / hop limit stamped on the packets **we send** (`0`, the default,
keeps the system default); the `${ttl}` *keyword* is the TTL of the **reply we
got back** — what is left of the remote host's own outgoing TTL after the
return path.

```
check_ping host=router.example.com "top-syntax=${list}" "detail-syntax=${host} replied with ttl=${ttl}"
```

The reply TTL is a rough proxy for path length, so a drop in it means the route
changed — traffic failing over to a longer path, for instance:

```
check_ping host=peer.example.com "warn=ttl < 50" "crit=ttl < 20"
```

Limiting the outgoing TTL is how you check that a host is where you think it is
on the network: with `ttl=1` only a directly attached neighbour can answer.

```
check_ping host=gw.example.com ttl=1
```

`ttl` is **`unknown`** when no reply carried one — nothing came back, the
check ran over IPv6, where the hop limit is not available without ancillary
data the check does not request, or the reply arrived on an unprivileged
socket on Linux (see *Privileges* below). Like `jitter` it is an optional number: while
unknown it renders as `unknown`, every numeric comparison on it is false (so
`ttl < 20` will not fire on an unanswered host — use `loss` for that), no ttl
perfdata is emitted, and `ttl = 'unknown'` tests for the state directly.

On the `total` row `ttl` is the **lowest** value across hosts (the reply closest
to running out of hops), and hosts with no TTL are ignored rather than dragging
the fleet-wide value to "unknown".

#### Privileges

An ICMP echo goes out on a raw socket, which needs root (or `CAP_NET_RAW`) on
Linux and macOS and Administrator on Windows. An agent that runs as an
unprivileged service account is refused one, so on Linux and macOS the check
then opens a datagram ICMP socket instead - the kind the system's own `ping`
uses - and carries on. Nothing has to be configured in the check.

| Agent runs as            | Windows     | Linux                                                      | macOS            |
|--------------------------|-------------|------------------------------------------------------------|------------------|
| Administrator / root     | Raw socket  | Raw socket                                                 | Raw socket       |
| An unprivileged account  | Refused     | Datagram socket, if `net.ipv4.ping_group_range` allows it  | Datagram socket  |

* **macOS** gives a datagram ICMP socket to any account, so the packaged agent
  (which runs as `_nsclient`) can ping out of the box.
* **Linux** gives one to the groups inside the `net.ipv4.ping_group_range`
  sysctl. Many distributions open it to everyone; where it is closed (`1 0`),
  either widen it to include the agent's group or grant the agent
  `CAP_NET_RAW`. When neither socket can be opened the check fails with the
  raw socket's error, `open: Operation not permitted`.
* Over a datagram socket on Linux the kernel delivers the reply without its IP
  header, so **`ttl` is `unknown`** there. `loss`, `time` and `jitter` are
  unaffected, and macOS keeps the header and so the TTL.
* A datagram socket only lets echo requests out. The `size`, `count`, `ttl=`
  and `payload` options work on both kinds.

#### Packet size

`size=N` sets the ICMP payload to exactly N bytes. The `payload` string is
repeated and cut to length, so the bytes on the wire stay recognisable rather
than being a run of zeroes. `size=0` (the default) sends the `payload` string
as-is, unchanged from previous behaviour.

The 8-byte ICMP header sits on top of the payload, and IPv4 adds 20 more, so
**1472 bytes is the largest payload that fits an untagged 1500-byte MTU**. That
makes `size` the tool for finding a path-MTU or fragmentation problem — a link
that passes small packets and silently drops big ones:

```
check_ping host=remote.example.com size=1472 count=5 "crit=loss > 0%"
```

The accepted range is 0–65507 (65535 minus the IPv4 and ICMP headers); anything
outside it is rejected with a message rather than being silently clamped.

**Jump to section:**

* [Sample Commands](#check_ping_samples)
* [Data sources and privileges](#check_ping_sources)
* [Command-line Arguments](#check_ping_options)
* [Filter keywords](#check_ping_filter_keys)


<a id="check_ping_samples"></a>
#### Sample Commands

**Pinging a single host:**

```
check_ping host=192.168.0.1
OK: All 1 hosts are ok|'192.168.0.1_loss'=0%;5;10 '192.168.0.1'=2ms;60;100
```

**Pinging multiple hosts (repeat `host=`) with a total bucket:**

```
check_ping host=1.1.1.1 host=8.8.8.8 host=google.com total
L        cli OK: All 4 hosts are ok
L        cli  Performance data: '1.1.1.1_loss'=0%;5;10 '1.1.1.1'=3ms;60;100 '8.8.8.8_loss'=0%;5;10 '8.8.8.8'=9ms;60;100 'google.com_loss'=0%;5;10 'google.com'=2ms;60;100 'total_loss'=0%;5;10 'total'=14ms;60;100
```

**Tighter thresholds with explicit count and timeout:**

```
check_ping host=8.8.8.8 count=4 timeout=300 "warn=time > 30 or loss > 0%" "crit=time > 80 or loss > 25%"
L        cli OK: All 1 hosts are ok
L        cli  Performance data: '8.8.8.8_loss'=0%;0;25 '8.8.8.8'=2ms;30;80
```

**Custom payload and per-host text output:**

```
check_ping host=1.1.1.1 host=8.8.8.8 payload="hello" "top-syntax=%(status): %(list)" "detail-syntax=%(host)=%(time)ms"
L        cli OK: 1.1.1.1=2ms, 8.8.8.8=2ms
L        cli  Performance data: '1.1.1.1_loss'=0%;5;10 '1.1.1.1'=2ms;60;100 '8.8.8.8_loss'=0%;5;10 '8.8.8.8'=2ms;60;100
```

**Default check via NRPE:**

```
check_nscp_client --host 192.168.56.103 --command check_ping --argument "host=192.168.56.1"
OK: All 1 hosts are ok|'192.168.56.1_loss'=0%;5;10 '192.168.56.1'=1ms;60;100
```

**Report the TTL of the reply (a rough proxy for path length):**

```
check_ping host=192.168.56.10 "top-syntax=${list}" "detail-syntax=${host} replied with ttl=${ttl}"
OK: 192.168.56.10 replied with ttl=64
```

**Alert when the route grows (the reply TTL drops):**

```
check_ping host=peer.example.com "warn=ttl < 50" "crit=ttl < 20"
OK: peer.example.com Packet loss = 0%, RTA = 12ms
```

**Limit the outgoing TTL to check a host is a directly attached neighbour:**

```
check_ping host=192.168.56.1 ttl=1
OK: 192.168.56.1 Packet loss = 0%, RTA = 1ms
```

**Send a full-MTU packet to find a path-MTU or fragmentation problem:**

```
check_ping host=remote.example.com size=1472 count=5 "crit=loss > 0%"
OK: remote.example.com Packet loss = 0%, RTA = 24ms
```

**Sizes outside the ICMP payload range are rejected rather than clamped:**

```
check_ping host=192.168.56.10 size=99999
Invalid size: 99999 (expected 0-65507)
```



<a id="check_ping_sources"></a>
#### Data sources and privileges

| Source                                                                                      | Provides                | Privilege   | Requires                                                                | Notes  |
|---------------------------------------------------------------------------------------------|-------------------------|-------------|-------------------------------------------------------------------------|--------|
| ICMP / ICMPv6 echo over a raw socket, or a datagram ICMP socket when the raw one is refused | loss, time, jitter, ttl | conditional | Name resolution of the host<br>ICMP echo allowed between agent and host | note 1 |

1. Elevated on Windows (Administrator or LocalSystem), where a raw socket is the only kind. None on macOS, which opens a datagram ICMP socket for any account. On Linux none when the agent's group is inside `net.ipv4.ping_group_range`, otherwise root or `CAP_NET_RAW`. *Without it:* The check fails with "open: Operation not permitted" (or "Permission denied"). Over a datagram socket on Linux `ttl` is `unknown`, because the kernel does not hand up the IP header.

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_ping_options"></a>
#### Command-line Arguments

<a id="check_ping_host"></a>
<a id="check_ping_hosts"></a>
<a id="check_ping_address-family"></a>

        
        
        
        
        
        
        
        
        
        
        
| Option                         | Default Value          | Description                                                                                                                                                                                                                                                           |
|--------------------------------|------------------------|-----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| host                           |                        | The host to check (or multiple hosts).                                                                                                                                                                                                                                |
| [total](#check_ping_total)     | false                  | Include the total of all matching hosts                                                                                                                                                                                                                               |
| hosts                          |                        | The host to check (or multiple hosts).                                                                                                                                                                                                                                |
| [count](#check_ping_count)     | 1                      | Number of packets to send.                                                                                                                                                                                                                                            |
| [timeout](#check_ping_timeout) | 500                    | Timeout in milliseconds.                                                                                                                                                                                                                                              |
| [payload](#check_ping_payload) | Hello from NSClient++. | The payload to send in the ping request (default: 'Hello from NSClient++')                                                                                                                                                                                            |
| address-family                 |                        | IP version to use: any (default, let the resolver choose), ipv4 or ipv6. Accepts 4/v4/inet and 6/v6/inet6 as aliases.                                                                                                                                                 |
| [size](#check_ping_size)       | 0                      | Size of the ICMP payload in bytes (0 keeps the --payload string as-is). The payload is repeated or truncated to reach exactly this many bytes; the 8 byte ICMP header is on top, so a 1472 byte payload is the largest that fits an untagged 1500 byte MTU over IPv4. |
| [ttl](#check_ping_ttl)         | 0                      | TTL / hop limit to set on outgoing packets (0 keeps the system default). Note the ttl keyword reports the TTL of the reply, which is a different number: it is what is left of the remote host's own outgoing TTL after the return path.                              |
| [w](#check_ping_w)             | 60,5                   | Short form of warning: -w TIME,LOSS is the same as warning="time > TIME or loss > LOSS%" and replaces the default warning.                                                                                                                                            |
| [c](#check_ping_c)             | 100,10                 | Short form of critical: -c TIME,LOSS is the same as critical="time > TIME or loss > LOSS%" and replaces the default critical.                                                                                                                                         |



<h5 id="check_ping_total">total:</h5>

Include the total of all matching hosts

*Default Value:* `false`

<h5 id="check_ping_count">count:</h5>

Number of packets to send.

*Default Value:* `1`

<h5 id="check_ping_timeout">timeout:</h5>

Timeout in milliseconds.

*Default Value:* `500`

<h5 id="check_ping_payload">payload:</h5>

The payload to send in the ping request (default: 'Hello from NSClient++')

*Default Value:* `Hello from NSClient++.`

<h5 id="check_ping_size">size:</h5>

Size of the ICMP payload in bytes (0 keeps the --payload string as-is). The payload is repeated or truncated to reach exactly this many bytes; the 8 byte ICMP header is on top, so a 1472 byte payload is the largest that fits an untagged 1500 byte MTU over IPv4.

*Default Value:* `0`

<h5 id="check_ping_ttl">ttl:</h5>

TTL / hop limit to set on outgoing packets (0 keeps the system default). Note the ttl keyword reports the TTL of the reply, which is a different number: it is what is left of the remote host's own outgoing TTL after the return path.

*Default Value:* `0`

<h5 id="check_ping_w">w:</h5>

Short form of warning: -w TIME,LOSS is the same as warning="time > TIME or loss > LOSS%" and replaces the default warning.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.
Takes one value per keyword, separated by commas; one that is left out keeps its default.
A number without a unit is in milliseconds; ms, s, m, h, d and w are accepted as units (500ms, 2s).

*Default Value:* `60,5`

<h5 id="check_ping_c">c:</h5>

Short form of critical: -c TIME,LOSS is the same as critical="time > TIME or loss > LOSS%" and replaces the default critical.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.
Takes one value per keyword, separated by commas; one that is left out keeps its default.
A number without a unit is in milliseconds; ms, s, m, h, d and w are accepted as units (500ms, 2s).

*Default Value:* `100,10`


**Common options:**

These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


| Option                                                                                                     | Default Value                                     |
|------------------------------------------------------------------------------------------------------------|---------------------------------------------------|
| <a id="check_ping_filter"></a>[filter](../common-options.md#filter)                                        |                                                   |
| <a id="check_ping_warning"></a>[warning](../common-options.md#warning)                                     | time > 60 or loss > 5%                            |
| <a id="check_ping_warn"></a>[warn](../common-options.md#warn)                                              |                                                   |
| <a id="check_ping_critical"></a>[critical](../common-options.md#critical)                                  | time > 100 or loss > 10%                          |
| <a id="check_ping_crit"></a>[crit](../common-options.md#crit)                                              |                                                   |
| <a id="check_ping_ok"></a>[ok](../common-options.md#ok)                                                    |                                                   |
| <a id="check_ping_debug"></a>[debug](../common-options.md#debug)                                           | false                                             |
| <a id="check_ping_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                             |
| <a id="check_ping_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | unknown                                           |
| <a id="check_ping_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                   |
| <a id="check_ping_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                             |
| <a id="check_ping_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                 |
| <a id="check_ping_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${ok_count}/${count} (${problem_list}) |
| <a id="check_ping_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): All %(count) hosts are ok              |
| <a id="check_ping_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | No hosts found                                    |
| <a id="check_ping_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${ip} Packet loss = ${loss}%, RTA = ${time}ms     |
| <a id="check_ping_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${host}                                           |
| <a id="check_ping_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                             |
| <a id="check_ping_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                   |
| <a id="check_ping_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                   |
| <a id="check_ping_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                |
| <a id="check_ping_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                   |


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_ping_filter_keys"></a>
#### Filter keywords

| Option  | Description                                                                                                                    |
|---------|--------------------------------------------------------------------------------------------------------------------------------|
| host    | The host name or ip address (as given on command line)                                                                         |
| ip      | The ip address name                                                                                                            |
| jitter  | Mean variation between the round trip times, in ms; 'unknown' when fewer than 2 packets came back (raise count= to measure it) |
| loss    | Packet loss                                                                                                                    |
| recv    | Number of packets received from the host                                                                                       |
| sent    | Number of packets sent to the host                                                                                             |
| time    | Round trip time in ms; takes durations, e.g. time > 1s                                                                         |
| timeout | Number of packets which timed out from the host                                                                                |
| ttl     | TTL of the last reply; 'unknown' when no reply carried one (nothing came back, or IPv6, where the hop limit is not available)  |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_radius

!!! warning "Experimental"

    This check command is experimental: it works, but its options, filter keywords
    and output may change in a future release. Please try it and report
    anything that does not behave the way you expect.

Probe RADIUS authentication or responsiveness with authenticated UDP replies.

Checks a RADIUS server over UDP using a shared secret. The command is experimental
and requires OpenSSL. Each invocation sends one request and uses a fresh random
identifier and request authenticator. `time` includes name resolution and the
exchange; `timeout` is in milliseconds. With several resolved addresses, the first
address in the selected `address-family` is tested. Test each NPS node separately.

#### Choose what the probe proves

- `mode=auth` sends PAP credentials and requires Access-Accept. Supply a dedicated
  test `username` and `password-file`. This tests that identity and policy; it does
  not test PEAP, EAP-TLS, certificate negotiation, or an interactive MFA exchange.
- `mode=reject` sends a fictional username (default `nsclient-radius-probe`) with
  an empty PAP password and requires Access-Reject. This demonstrates server
  responsiveness, not successful authentication. An unexpected accept is critical.
- `mode=status` sends RFC 5997 Status-Server without credentials. Enable this only
  for servers confirmed to support it. It tests that server, not a downstream
  realm or proxy chain. NPS support must not be assumed. An authenticated accept,
  reject, or accounting response demonstrates responsiveness in this mode.

All modes send Message-Authenticator and **require both a valid Response
Authenticator and a valid Message-Authenticator in the response**. This deliberate
strict policy can reject older servers, including implementations where
Message-Authenticator was optional. Fix/upgrade the server configuration instead
of weakening validation. Replies with an incorrect identifier or authentication
are discarded while waiting for a valid reply within the original deadline; if
none arrives, the last validation error is reported. Packets from other endpoints
are ignored by the connected UDP socket. An Access-Challenge never means that
authentication completed.

Register the probe's source IP as a RADIUS client with the same shared secret.
`nas-identifier` defaults to `nsclient-monitor` and can select the intended network
policy. No NAS-IP-Address or vendor-specific attributes are synthesized.

#### Credentials and status

Use `secret-file` and, for authentication, `password-file`. Files contain one
nonempty line; one trailing LF or CRLF is removed, while spaces are preserved.
Protect them so only the agent account and administrators can read them. Secrets
and passwords are not accepted directly on the command line and are never check
keywords. PAP password hiding is not transport encryption: use the probe on a
protected network and a limited test identity. Avoid identities that trigger
interactive MFA or production account lockouts.

The default critical expression is `result != 'ok'`. `reply` remains `none` until
the response passes authentication. Configuration errors, unreadable credential
files, and unavailable cryptographic support return UNKNOWN. Network and protocol
failures return CRITICAL by default. Add `warning=time > 500` for a latency alert.
The command does not create accounting sessions or support RadSec.

Protocol references: [RFC 2865](https://www.rfc-editor.org/rfc/rfc2865),
[RFC 3579](https://www.rfc-editor.org/rfc/rfc3579), and
[RFC 5997](https://www.rfc-editor.org/rfc/rfc5997).

**Jump to section:**

* [Sample Commands](#check_radius_samples)
* [Data sources and privileges](#check_radius_sources)
* [Command-line Arguments](#check_radius_options)
* [Filter keywords](#check_radius_filter_keys)


<a id="check_radius_samples"></a>
#### Sample Commands

#### Successful PAP authentication

Captured against the local UDP fixture, with `secret.txt` and `password.txt`
containing its test credentials. The port and elapsed time vary between runs.

```text
nscp client --module CheckNet --boot --query check_radius host=127.0.0.1 port=49576 secret-file=secret.txt username=test-user password-file=password.txt
OK: 127.0.0.1:49576 ok, reply=access_accept, time=1ms|'127.0.0.1_49576_time'=1ms;0;0
```

#### Responsiveness through an expected rejection

Captured with the fixture returning an authenticated Access-Reject:

```text
nscp client --module CheckNet --boot --query check_radius host=127.0.0.1 port=49576 secret-file=secret.txt mode=reject
OK: 127.0.0.1:49576 ok, reply=access_reject, time=0ms|'127.0.0.1_49576_time'=0ms;0;0
```

#### Latency and address-family selection

Configuration example for a registered production probe identity:

```text
check_radius host=nps.example.net secret-file=C:\monitoring\radius-secret.txt username=nps-monitor password-file=C:\monitoring\radius-password.txt address-family=ipv4 "warning=time > 500" timeout=3000
```

Use `mode=status` only with a server that supports Status-Server and returns both
authenticators. `port=1813` selects the usual accounting endpoint for that mode;
it does not send Accounting-Start/Stop records.



<a id="check_radius_sources"></a>
#### Data sources and privileges

| Source                                                                        | Provides                        | Privilege   | Requires                                                                                                    | Notes  |
|-------------------------------------------------------------------------------|---------------------------------|-------------|-------------------------------------------------------------------------------------------------------------|--------|
| RADIUS Status-Server or Access-Request over UDP to `host` (default port 1812) | result, reply, time             | none        | Network reachability of the RADIUS server<br>The agent registered as a RADIUS client with the shared secret |        |
| `secret-file` and `password-file` on local disk                               | shared secret and test password | conditional |                                                                                                             | note 1 |

1. The agent's account must be able to read both files.

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_radius_options"></a>
#### Command-line Arguments

<a id="check_radius_host"></a>
<a id="check_radius_username"></a>
<a id="check_radius_secret-file"></a>
<a id="check_radius_password-file"></a>
<a id="check_radius_address-family"></a>

        
        
        
        
        
        
        
        
        
        
        
| Option                                         | Default Value    | Description                                                                                                                                                   |
|------------------------------------------------|------------------|---------------------------------------------------------------------------------------------------------------------------------------------------------------|
| host                                           |                  | RADIUS host; the first address in the requested family is tested.                                                                                             |
| [port](#check_radius_port)                     | 1812             | UDP port (1812 for authentication, usually 1813 for accounting Status-Server).                                                                                |
| [timeout](#check_radius_timeout)               | 3000             | Overall deadline in milliseconds (1..60000); one request, no retries.                                                                                         |
| [mode](#check_radius_mode)                     | auth             | auth: PAP and expect Access-Accept; reject: expect Access-Reject for a fictional user; status: RFC 5997 responsiveness only.                                  |
| username                                       |                  | Test identity for auth; fictional identity for reject (default nsclient-radius-probe).                                                                        |
| secret-file                                    |                  | Protected file containing the shared secret (1..4096 bytes); one trailing newline is removed.                                                                 |
| password-file                                  |                  | Protected file containing the PAP test password (1..128 bytes). Required only for auth.                                                                       |
| [nas-identifier](#check_radius_nas-identifier) | nsclient-monitor | NAS-Identifier sent to select the intended policy (1..253 bytes).                                                                                             |
| address-family                                 |                  | IP version to use: any (default, let the resolver choose), ipv4 or ipv6. Accepts 4/v4/inet and 6/v6/inet6 as aliases.                                         |
| [w](#check_radius_w)                           |                  | Short form of warning: -w N is the same as warning="time > N*1000" and replaces the default warning.                                                          |
| [c](#check_radius_c)                           |                  | Short form of critical: -c N is the same as critical="time > N*1000 or result != 'ok'": the default critical with its bound moved, the other conditions stay. |



<h5 id="check_radius_port">port:</h5>

UDP port (1812 for authentication, usually 1813 for accounting Status-Server).

*Default Value:* `1812`

<h5 id="check_radius_timeout">timeout:</h5>

Overall deadline in milliseconds (1..60000); one request, no retries.

*Default Value:* `3000`

<h5 id="check_radius_mode">mode:</h5>

auth: PAP and expect Access-Accept; reject: expect Access-Reject for a fictional user; status: RFC 5997 responsiveness only.

*Default Value:* `auth`

<h5 id="check_radius_nas-identifier">nas-identifier:</h5>

NAS-Identifier sent to select the intended policy (1..253 bytes).

*Default Value:* `nsclient-monitor`

<h5 id="check_radius_w">w:</h5>

Short form of warning: -w N is the same as warning="time > N*1000" and replaces the default warning.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.
A number without a unit is in seconds, which the keyword counts in milliseconds; ms, s, m, h, d and w are accepted as units (500ms, 5m).


<h5 id="check_radius_c">c:</h5>

Short form of critical: -c N is the same as critical="time > N*1000 or result != 'ok'": the default critical with its bound moved, the other conditions stay.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.
A number without a unit is in seconds, which the keyword counts in milliseconds; ms, s, m, h, d and w are accepted as units (500ms, 5m).



**Common options:**

These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


| Option                                                                                                       | Default Value                                               |
|--------------------------------------------------------------------------------------------------------------|-------------------------------------------------------------|
| <a id="check_radius_filter"></a>[filter](../common-options.md#filter)                                        |                                                             |
| <a id="check_radius_warning"></a>[warning](../common-options.md#warning)                                     |                                                             |
| <a id="check_radius_warn"></a>[warn](../common-options.md#warn)                                              |                                                             |
| <a id="check_radius_critical"></a>[critical](../common-options.md#critical)                                  | result != 'ok'                                              |
| <a id="check_radius_crit"></a>[crit](../common-options.md#crit)                                              |                                                             |
| <a id="check_radius_ok"></a>[ok](../common-options.md#ok)                                                    |                                                             |
| <a id="check_radius_debug"></a>[debug](../common-options.md#debug)                                           | false                                                       |
| <a id="check_radius_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                                       |
| <a id="check_radius_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | unknown                                                     |
| <a id="check_radius_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                             |
| <a id="check_radius_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                                       |
| <a id="check_radius_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                           |
| <a id="check_radius_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${list}                                          |
| <a id="check_radius_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               |                                                             |
| <a id="check_radius_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | No RADIUS server checked                                    |
| <a id="check_radius_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${server}:${port} ${result}, reply=${reply}, time=${time}ms |
| <a id="check_radius_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${server}_${port}                                           |
| <a id="check_radius_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                                       |
| <a id="check_radius_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                             |
| <a id="check_radius_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                             |
| <a id="check_radius_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                          |
| <a id="check_radius_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                             |


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_radius_filter_keys"></a>
#### Filter keywords

| Option | Description                                                               |
|--------|---------------------------------------------------------------------------|
| port   | Remote UDP port                                                           |
| reply  | Authenticated reply type; none until the reply passes both authenticators |
| result | ok, unexpected_response, timeout, or a protocol/transport error           |
| server | RADIUS server queried                                                     |
| time   | Elapsed query time including resolution, in milliseconds                  |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_ssh

!!! warning "Experimental"

    This check command is experimental: it works, but its options, filter keywords
    and output may change in a future release. Please try it and report
    anything that does not behave the way you expect.

Connect to an SSH port and verify the server presents a valid SSH banner.

#### About `check_ssh`

`check_ssh` confirms that an SSH server is reachable and presents a valid SSH
protocol banner. It connects to the port (default **22**), reads the greeting
the server sends on connect, and requires it to start with `SSH-` (e.g.
`SSH-2.0-OpenSSH_9.6`). Nothing is written to the peer, so it does not initiate
a key exchange or authenticate — it is a lightweight "is sshd up and answering"
probe.

It builds on [`check_tcp`](#check_tcp) (the `service=ssh` preset), so it shares
`check_tcp`'s keywords (`host`, `port`, `time`, `result`, `response`,
`connected`) and thresholds; on an SSH check `response` holds the banner the
server returned.

Default thresholds: **warning** `time > 1000`, **critical**
`time > 5000 or result != 'ok'`. A port that answers but is not SSH yields
`result = no_match` (CRITICAL); a closed port yields `result = refused`.

#### The parsed identification string

On top of those, `check_ssh` splits the SSH identification string
(RFC 4253 §4.2) into its parts, so the server's protocol and software version
can be thresholded directly instead of regex-matching the raw `response`:

```
SSH-2.0-OpenSSH_9.6p1 Ubuntu-3ubuntu13.5
    │   │             └── comments
    │   └── version ─────── software "OpenSSH" + software_version "9.6p1"
    └── protocol
```

`banner` keeps the raw identification line, and `protocol_major` /
`protocol_minor` expose the protocol version as numbers (`2` and `0` for
`2.0`; `99` is the minor for `1.99`).

`software` / `software_version` are split on the last `_` that is followed by a
digit, which keeps multi-word names intact (`OpenSSH_for_Windows_9.5` →
`OpenSSH_for_Windows` + `9.5`). A server that publishes an opaque build id
rather than a version (e.g. `SSH-2.0-GitLab-SSHD`) keeps the whole string as
`software` and leaves `software_version` empty; `version` always holds the full
field, so it is the safe one to regex against.

All of these are **empty** (and the numeric ones `0`) when no banner was read —
a refused or timed-out connection, or a port that is not speaking SSH. Since
the default critical already covers `result != 'ok'`, that case is caught
regardless; guard on `result = 'ok'` explicitly if you add your own thresholds
and want to keep the two failure modes apart.

A note on `protocol`: `1.99` is not "older than 2.0" — it means the server
speaks 2.0 *and* still accepts the insecure SSHv1, which is exactly what
`protocol_major < 2` is for.

**Jump to section:**

* [Sample Commands](#check_ssh_samples)
* [Data sources and privileges](#check_ssh_sources)
* [Command-line Arguments](#check_ssh_options)
* [Filter keywords](#check_ssh_filter_keys)


<a id="check_ssh_samples"></a>
#### Sample Commands

**Check that an SSH server presents a valid banner:**

```
check_ssh host=github.com
OK: github.com:22 ok in 13ms
L        cli  Performance data: 'github.com_22_time'=13;1000;5000
```

**Non-standard SSH port:**

```
check_ssh host=192.168.56.10 port=2222
OK: 192.168.56.10:2222 ok in 2ms
```

**A port that is not speaking SSH is CRITICAL (`no_match`):**

```
check_ssh host=www.google.com port=443
CRITICAL: www.google.com:443 no_match in 12ms
```

**Report what the server is running:**

```
check_ssh host=192.168.56.10 "top-syntax=${list}" "detail-syntax=${host} runs ${software} ${software_version} (SSH ${protocol}, ${comments})"
OK: 192.168.56.10 runs OpenSSH 9.6p1 (SSH 2.0, Ubuntu-3ubuntu13.5)
```

**Show the raw identification string:**

```
check_ssh host=gitlab.com "top-syntax=${list}" "detail-syntax=${banner}"
OK: SSH-2.0-GitLab-SSHD
```

**Alert when the server still speaks the insecure SSHv1 (`1.99` or `1.x`):**

```
check_ssh host=192.168.56.10 "crit=protocol_major < 2" "top-syntax=${list}" "detail-syntax=${host} speaks SSH ${protocol}"
OK: 192.168.56.10 speaks SSH 2.0
```

**Alert on an outdated sshd:**

```
check_ssh host=192.168.56.10 "crit=software = 'OpenSSH' and software_version not like '9.'" "top-syntax=${list}" "detail-syntax=${software} ${software_version}"
OK: OpenSSH 9.6p1
```

**Check a fleet and list each server's version:**

```
check_ssh hosts=github.com,gitlab.com,bitbucket.org "top-syntax=${list}" "detail-syntax=${host}: ${version}"
OK: github.com: 7f27de7, gitlab.com: GitLab-SSHD, bitbucket.org: conker_20260806-85ca5cadcf
```

**Tighter response-time thresholds:**

```
check_ssh host=192.168.56.10 "warn=time > 200" "crit=time > 1000 or result != 'ok'"
OK: 192.168.56.10:22 ok in 3ms
```

**Check via NRPE:**

```
check_nscp_client --host 192.168.56.103 --command check_ssh --argument "host=192.168.56.10"
OK: 192.168.56.10:22 ok in 2ms
```



<a id="check_ssh_sources"></a>
#### Data sources and privileges

| Source                                                                            | Provides                                           | Privilege | Requires                           |
|-----------------------------------------------------------------------------------|----------------------------------------------------|-----------|------------------------------------|
| TCP connection to `host:port` (default 22), reading the SSH identification banner | banner, protocol, software, software_version, time | none      | Network reachability of the target |

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_ssh_options"></a>
#### Command-line Arguments

<a id="check_ssh_host"></a>
<a id="check_ssh_hosts"></a>
<a id="check_ssh_port"></a>
<a id="check_ssh_send"></a>
<a id="check_ssh_expect"></a>
<a id="check_ssh_starttls"></a>
<a id="check_ssh_sni"></a>
<a id="check_ssh_sans"></a>
<a id="check_ssh_address-family"></a>

        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
| Option                                | Default Value | Description                                                                                                                                                                                                                                                                                                                                        |
|---------------------------------------|---------------|----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| host                                  |               | Host(s) to connect to (may be given multiple times).                                                                                                                                                                                                                                                                                               |
| hosts                                 |               | Comma separated list of hosts to connect to.                                                                                                                                                                                                                                                                                                       |
| port                                  |               | TCP port to connect to.                                                                                                                                                                                                                                                                                                                            |
| [timeout](#check_ssh_timeout)         | 5000          | Connection / read timeout in milliseconds.                                                                                                                                                                                                                                                                                                         |
| send                                  |               | Optional payload to send after the connection is established.                                                                                                                                                                                                                                                                                      |
| expect                                |               | Optional substring expected in the response.                                                                                                                                                                                                                                                                                                       |
| [ssl](#check_ssh_ssl)                 | false         | Wrap the connection in TLS/SSL after connecting (ssl=true).                                                                                                                                                                                                                                                                                        |
| starttls                              |               | Upgrade the plaintext connection to TLS with the protocol's own STARTTLS negotiation, then check the certificate: smtp lmtp pop3 imap ftp nntp sieve irc postgres mysql ldap. Implies ssl=true and sets the protocol's default plaintext port. Use this for the services that have no implicit-TLS port (submission/587, LDAP, PostgreSQL, MySQL). |
| [tls-version](#check_ssh_tls-version) | tlsv1.2+      | TLS version when --ssl is used (tlsv1.0, tlsv1.1, tlsv1.2, tlsv1.2+, tlsv1.3, sslv3).                                                                                                                                                                                                                                                              |
| [verify](#check_ssh_verify)           | peer          | Certificate verify mode when the connection is TLS: peer (default; the chain must be trusted and the name must match), none, peer-cert, fail-if-no-cert, fail-if-no-peer-cert, client-certificate. Set verify=none to reach a server whose certificate does not validate - cert_verify still reports why it did not.                               |
| [ca](#check_ssh_ca)                   | ${ca-path}    | Trust anchor used to verify the server certificate: either a PEM bundle file or a hashed CA directory such as /etc/ssl/certs. Defaults to the agent's configured bundle (${ca-path}); when that is empty or 'none' the system trust store OpenSSL was built with is used instead.                                                                  |
| sni                                   |               | TLS Server Name Indication: the name offered to a server hosting several certificates, and the name the certificate is verified against. Defaults to the host connected to; set it to check a virtual host reached by IP.                                                                                                                          |
| sans                                  |               | Comma separated names the certificate must cover through subjectAltName, e.g. www.example.com,example.com. Wildcard entries match one label (*.example.com covers www.example.com). A missing name sets result=san_missing and lists it in the missing_sans keyword.                                                                               |
| address-family                        |               | IP version to use: any (default, let the resolver choose), ipv4 or ipv6. Accepts 4/v4/inet and 6/v6/inet6 as aliases.                                                                                                                                                                                                                              |
| [w](#check_ssh_w)                     | 1             | Short form of warning: -w N is the same as warning="time > N*1000" and replaces the default warning.                                                                                                                                                                                                                                               |
| [c](#check_ssh_c)                     | 5             | Short form of critical: -c N is the same as critical="time > N*1000 or result != 'ok'": the default critical with its bound moved, the other conditions stay.                                                                                                                                                                                      |



<h5 id="check_ssh_timeout">timeout:</h5>

Connection / read timeout in milliseconds.

*Default Value:* `5000`

<h5 id="check_ssh_ssl">ssl:</h5>

Wrap the connection in TLS/SSL after connecting (ssl=true).

*Default Value:* `false`

<h5 id="check_ssh_tls-version">tls-version:</h5>

TLS version when --ssl is used (tlsv1.0, tlsv1.1, tlsv1.2, tlsv1.2+, tlsv1.3, sslv3).

*Default Value:* `tlsv1.2+`

<h5 id="check_ssh_verify">verify:</h5>

Certificate verify mode when the connection is TLS: peer (default; the chain must be trusted and the name must match), none, peer-cert, fail-if-no-cert, fail-if-no-peer-cert, client-certificate. Set verify=none to reach a server whose certificate does not validate - cert_verify still reports why it did not.

*Default Value:* `peer`

<h5 id="check_ssh_ca">ca:</h5>

Trust anchor used to verify the server certificate: either a PEM bundle file or a hashed CA directory such as /etc/ssl/certs. Defaults to the agent's configured bundle (${ca-path}); when that is empty or 'none' the system trust store OpenSSL was built with is used instead.

*Default Value:* `${ca-path}`

<h5 id="check_ssh_w">w:</h5>

Short form of warning: -w N is the same as warning="time > N*1000" and replaces the default warning.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.
A number without a unit is in seconds, which the keyword counts in milliseconds; ms, s, m, h, d and w are accepted as units (500ms, 5m).

*Default Value:* `1`

<h5 id="check_ssh_c">c:</h5>

Short form of critical: -c N is the same as critical="time > N*1000 or result != 'ok'": the default critical with its bound moved, the other conditions stay.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.
A number without a unit is in seconds, which the keyword counts in milliseconds; ms, s, m, h, d and w are accepted as units (500ms, 5m).

*Default Value:* `5`


**Common options:**

These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


| Option                                                                                                    | Default Value                          |
|-----------------------------------------------------------------------------------------------------------|----------------------------------------|
| <a id="check_ssh_filter"></a>[filter](../common-options.md#filter)                                        |                                        |
| <a id="check_ssh_warning"></a>[warning](../common-options.md#warning)                                     | time > 1000                            |
| <a id="check_ssh_warn"></a>[warn](../common-options.md#warn)                                              |                                        |
| <a id="check_ssh_critical"></a>[critical](../common-options.md#critical)                                  | time > 5000 or result != 'ok'          |
| <a id="check_ssh_crit"></a>[crit](../common-options.md#crit)                                              |                                        |
| <a id="check_ssh_ok"></a>[ok](../common-options.md#ok)                                                    |                                        |
| <a id="check_ssh_debug"></a>[debug](../common-options.md#debug)                                           | false                                  |
| <a id="check_ssh_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                  |
| <a id="check_ssh_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | ignored                                |
| <a id="check_ssh_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                        |
| <a id="check_ssh_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                  |
| <a id="check_ssh_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                      |
| <a id="check_ssh_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${problem_list}             |
| <a id="check_ssh_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): %(list)                     |
| <a id="check_ssh_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | No hosts checked                       |
| <a id="check_ssh_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${host}:${port} ${result} in ${time}ms |
| <a id="check_ssh_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${host}_${port}                        |
| <a id="check_ssh_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                  |
| <a id="check_ssh_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                        |
| <a id="check_ssh_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                        |
| <a id="check_ssh_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                     |
| <a id="check_ssh_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                        |


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_ssh_filter_keys"></a>
#### Filter keywords

| Option           | Description                                                                                                                                                                                                                                                                                                                                                                                                                                  |
|------------------|----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| banner           | The raw SSH identification string, e.g. SSH-2.0-OpenSSH_9.6p1 Ubuntu-3ubuntu13.5                                                                                                                                                                                                                                                                                                                                                             |
| comments         | Trailing comments of the identification string, e.g. the distribution patch level                                                                                                                                                                                                                                                                                                                                                            |
| connected        | 1 when the connection succeeded, 0 otherwise                                                                                                                                                                                                                                                                                                                                                                                                 |
| host             | Host the check connected to                                                                                                                                                                                                                                                                                                                                                                                                                  |
| port             | TCP port the check connected to                                                                                                                                                                                                                                                                                                                                                                                                              |
| protocol         | SSH protocol version the server announced, e.g. 2.0 or 1.99                                                                                                                                                                                                                                                                                                                                                                                  |
| protocol_major   | Major SSH protocol version as a number (2 for 2.0); use protocol_major < 2 to catch an SSHv1-only server                                                                                                                                                                                                                                                                                                                                     |
| protocol_minor   | Minor SSH protocol version as a number (0 for 2.0, 99 for 1.99)                                                                                                                                                                                                                                                                                                                                                                              |
| response         | The data received from the peer (use with 'like'/'regexp' for custom matching)                                                                                                                                                                                                                                                                                                                                                               |
| result           | Textual result of the check: ok, refused, timeout, resolve_failed, no_match, read_timeout, read_failed, write_timeout, write_failed, san_missing, tls_handshake_failed, tls_handshake_timeout, and the starttls_* words (starttls_refused, starttls_disconnected, starttls_timeout, starttls_overflow, starttls_write_failed). The default critical filter is result != 'ok', so every one of them alerts without a threshold being written. |
| software         | Software name from the version string, e.g. OpenSSH or dropbear                                                                                                                                                                                                                                                                                                                                                                              |
| software_version | Software version number from the version string, e.g. 9.6p1 or 2022.83                                                                                                                                                                                                                                                                                                                                                                       |
| time             | Connection time in milliseconds; takes durations, e.g. time > 2s                                                                                                                                                                                                                                                                                                                                                                             |
| version          | Software version the server announced, e.g. OpenSSH_9.6p1                                                                                                                                                                                                                                                                                                                                                                                    |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_tcp

Connect to a TCP port and optionally send/expect data to check that a service is reachable.

#### TLS certificate expiry (`ssl_expiry_days` / `has_certificate`)

When the connection is wrapped in TLS — `ssl=true`, or one of the implicit-TLS
service presets (`spop`, `simap`, `ssmtp`) — `check_tcp` reads the certificate
the peer serves and exposes it as two keywords: `ssl_expiry_days`, the whole
days until the certificate expires (**negative** once it has expired), and
`has_certificate`, `1` when the peer presented one.

This makes certificate monitoring work for any TLS service, not just HTTPS —
LDAPS, IMAPS, SMTPS, RDP, a database listener, or anything else that speaks TLS
on a port:

```
check_tcp host=ldap.example.com port=636 ssl=true "warn=ssl_expiry_days < 30" "crit=ssl_expiry_days < 10" "detail-syntax=${host}:${port} cert expires in ${ssl_expiry_days} days"
```

The `detail-syntax` is not decoration. The default one renders
`${host}:${port} ${result} in ${time}ms`, and `result` is the *connection*
outcome — so without it a certificate threshold flips the check to CRITICAL
while the message still reads `ok in 10ms` and never names the certificate.
Render the keyword you threshold on, and the alert explains itself.

Two details worth knowing.

**The count is truncated, not rounded.** A certificate with 23 hours left reads
as `0`, not `1` — the remainder is dropped rather than rounded up into a
reassuring number.

**A missing certificate is not a number.** `ssl_expiry_days` is an *optional
number*: with no certificate it renders as `no certificate`, every numeric
comparison on it is false, and no perfdata is emitted. A bare
`crit=ssl_expiry_days < 30` is therefore safe — it cannot fire on a plain
connection, while an expired certificate still reports its real (negative) day
count and fires as it should. Test for the no-certificate state explicitly with
the string form, or with `has_certificate`:

```
check_tcp host=mail.example.com port=993 ssl=true "crit=ssl_expiry_days < 30 or ssl_expiry_days = 'no certificate'" "detail-syntax=${host}:${port} ${result} cert=${has_certificate} days=${ssl_expiry_days}"
```

> **Upgrading.** `ssl_expiry_days` used to report `-1` for a connection with no
> certificate, which made a bare `crit=ssl_expiry_days < 30` fire on every plain
> connection. That sentinel is gone: filters written as `ssl_expiry_days = -1`
> must become `ssl_expiry_days = 'no certificate'` (or use `has_certificate`),
> and no expiry perfdata is emitted when there is no certificate. The same
> change applies to `check_http`'s `ssl_expiry_days`.

**The certificate is verified by default.** `verify` defaults to `peer` and
`ca=` defaults to the agent's own trust bundle (`${ca-path}`), falling back to
the trust store OpenSSL was built with when that is empty — so a check against
a publicly issued certificate validates out of the box, and one against a
certificate that does not validate reports `tls_handshake_failed`.

**Reading the certificate does not require verifying it.** The expiry and the
identity keywords are properties of what the peer served, so they are readable
without a trust decision: pass `verify=none` to reach a server whose
certificate does not validate and still report its real remaining lifetime,
issuer and names. `cert_verify` tells you why it did not validate either way.

```
check_tcp host=internal.example.com port=443 ssl=true verify=none "detail-syntax=${host} days=${ssl_expiry_days} verify=${cert_verify}"
```

This complements the other two certificate checks: `check_http`'s
`ssl_expiry_days` covers HTTPS endpoints specifically, and `check_certificate`
inspects certificates at rest (files on disk, the Windows certificate store)
rather than ones served over a connection.

> `ssl_expiry_days` also renders `no certificate` for a certificate that *was*
> served but whose `notAfter` could not be read. Reporting that as a day count
> would let `crit=ssl_expiry_days < 1` fire on a parse failure; `has_certificate`
> is what tells the two apart.

#### Certificate identity (`cert_cn`, `cert_sans`, `cert_issuer_cn`, …)

Alongside the expiry, `check_tcp` reports who the certificate is for and who
issued it, so a check can alert on a certificate being *replaced* as well as on
it running out.

| Keyword | Value |
| --- | --- |
| `cert_subject` | Subject as an RFC 2253 string, e.g. `CN=www.example.com,O=Acme` |
| `cert_cn` | The subject's commonName only, e.g. `www.example.com` |
| `cert_issuer` | Issuer as an RFC 2253 string |
| `cert_issuer_cn` | The issuer's commonName, e.g. `R11` |
| `cert_sans` | subjectAltName entries, comma separated, in the openssl form (`DNS:host`, `IP:addr`) |
| `cert_self_signed` | True when subject equals issuer |
| `cert_verify` | OpenSSL's verdict on the chain: `ok`, or why it did not verify |
| `missing_sans` | Names required via `sans=` that the certificate does not cover |

`cert_cn` is empty for a certificate that identifies its hosts only through
subjectAltName, which is normal and not an error — assert on `cert_sans` (or
the `sans=` option below) instead. Alerting on an unexpected issuer catches a
renewal that silently moved to a different CA:

```
check_tcp host=secure.example.com port=443 ssl=true "crit=cert_issuer_cn != 'R11'" "detail-syntax=${host}:${port} issuer=${cert_issuer_cn}"
```

`cert_verify` is recorded **even at `verify=none`**: OpenSSL walks the chain
regardless, it just does not fail the handshake over the result. That is what
lets a check report *why* a chain is untrusted without refusing to connect. It
is not an authentication result on its own — only a successful handshake under
`verify=peer` is that.

When the handshake **fails**, `cert_verify` carries the chain's verdict only if
that verdict is itself a failure — which is the case worth reading, since it is
then the reason the handshake failed. It is left empty when the connection died
before any chain was checked (a reset, a timeout, a rejected TLS version),
because OpenSSL reports `X509_V_OK` for "never verified anything" as well as
for "verified fine". So `crit=cert_verify != 'ok'` fires on both a bad chain
and a connection that never got far enough to check one, and never reads a
clean chain into a failure that had nothing to do with certificates.

**The certificate is reported even when the handshake failed.** A rejected
certificate is exactly the one worth looking at, so `cert_cn`, `cert_sans`,
`ssl_expiry_days` and the rest are filled in alongside
`result=tls_handshake_failed`. An expiry threshold therefore still fires on a
certificate that expired under `verify=peer`, rather than going quiet because
the connection was refused over it.

#### Requiring names with `sans=`

`sans=` takes a comma separated list of names the certificate must cover
through subjectAltName. A name that is missing sets `result` to `san_missing`
— which the default `critical` filter (`result != 'ok'`) already alerts on —
and lists what was missing in `missing_sans`:

```
check_tcp host=secure.example.com port=443 ssl=true sans=example.com,www.example.com "detail-syntax=${host}:${port} ${result} missing=[${missing_sans}]"
```

Matching follows RFC 6125: a `*.example.com` entry covers `www.example.com`
but **not** `example.com` itself, and not `a.b.example.com`. That is the
mistake worth checking for — a wildcard certificate that does not cover the
apex. Asking for a literal `*.example.com` requires the wildcard entry itself,
which is how you assert that a certificate really is a wildcard.

Names are matched against subjectAltName only, never the subject CN: a name
carried only by the CN has not been a valid identity since RFC 2818 was
superseded, and no current browser or library accepts it.

A connection that served **no** certificate does not cover a required name
either, so `sans=` on a plain connection reports `san_missing` rather than
`ok`. That is what forgetting `starttls=` on a submission port looks like, and
reporting it as a pass would hide exactly the case the option exists to catch.

#### `sni=` — checking a virtual host

`sni=` sets the Server Name Indication offered to a server that hosts several
certificates, **and** the name the certificate is verified against. It defaults
to the host connected to, so it is only needed when those differ — reaching a
virtual host by IP, or checking one name on a shared listener:

```
check_tcp host=10.0.0.5 port=443 ssl=true verify=peer ca=/etc/ssl/certs sni=www.example.com "detail-syntax=${host}:${port} ${result} cn=${cert_cn} verify=${cert_verify}"
```

Because it drives verification too, a name the certificate does not carry fails
the handshake rather than quietly skipping the check.

`sni=` only means something inside a TLS session, so it is **rejected** when
neither `ssl=true`, a `starttls=` protocol nor an implicit-TLS `service=`
preset is in play. Accepting it silently would return OK having asserted
nothing — which reads exactly like a passing identity check.

#### How a check can end (`result`)

`result` is a short status word, and the default `critical` filter is
`result != 'ok'` — so every value but `ok` alerts without a threshold being
written for it.

| `result` | Meaning |
| --- | --- |
| `ok` | Connected, and the expectations (if any) held |
| `refused` | The port refused the connection |
| `timeout` | The TCP connect did not complete inside `timeout=` |
| `resolve_failed` | The host did not resolve (in the requested address family) |
| `no_match` | Connected, but the response failed `expect=` / the preset's pattern |
| `read_timeout` | The peer stayed silent past `timeout=` |
| `read_failed` | The read failed for another reason |
| `write_timeout` | The peer never accepted `send=` inside `timeout=` |
| `write_failed` | The write failed for another reason |
| `san_missing` | A name required with `sans=` is not covered — see below |
| `tls_handshake_failed` | The TLS handshake was rejected (bad chain, wrong name, no shared version) |
| `tls_handshake_timeout` | The handshake did not complete inside `timeout=` |
| `starttls_*` | The opportunistic upgrade did not happen — see the table below |

A timeout is kept distinct from the failure it is easy to confuse it with: a
peer that went quiet (`read_timeout`) is not one that hung up (`read_failed`),
and closing the socket to unblock the read makes both look identical at the
error code, so the deadline is what tells them apart.

#### Opportunistic TLS with `starttls=`

Not every TLS service has an implicit-TLS port. Mail submission (587), LDAP,
PostgreSQL and MySQL all start in the clear and upgrade on request, so their
certificates are unreachable with `ssl=true` alone. `starttls=` performs the
protocol's own upgrade negotiation first, then checks the certificate exactly
as usual:

```
check_tcp host=mail.example.com starttls=smtp "warn=ssl_expiry_days < 30" "detail-syntax=${host}:${port} ${result} days=${ssl_expiry_days}"
check_tcp host=ldap.example.com starttls=ldap "crit=ssl_expiry_days < 10" "detail-syntax=${host}:${port} ${result} days=${ssl_expiry_days}"
check_tcp host=db.example.com   starttls=postgres sans=db.example.com "detail-syntax=${host}:${port} ${result} missing=[${missing_sans}]"
```

Supported protocols, with the plaintext port each defaults to:

| `starttls=` | Default port | Upgrade |
| --- | --- | --- |
| `smtp` | 25 | `EHLO` then `STARTTLS` |
| `lmtp` | 24 | `LHLO` then `STARTTLS` |
| `pop3` | 110 | `STLS` |
| `imap` | 143 | `a001 STARTTLS` |
| `ftp` | 21 | `AUTH TLS` |
| `nntp` | 119 | `STARTTLS` |
| `sieve` | 4190 | `STARTTLS` |
| `irc` | 6667 | `STARTTLS` (numeric 670) |
| `postgres` | 5432 | SSLRequest packet |
| `mysql` | 3306 | SSLRequest packet |
| `ldap` | 389 | StartTLS extended request (1.3.6.1.4.1.1466.20037) |

`starttls=` implies `ssl=true` and sets the default port, so `host=` alone is
usually enough. The port defaulted to is always the **cleartext** one (143, not
993) — the implicit-TLS ports are what the `simap` / `spop` / `ssmtp` service
presets are for. For the same reason `starttls=` cannot be combined with a
`service=` preset: the preset waits for a greeting that is not sent again after
the upgrade, so the two together would sit out the timeout. The check says so
rather than failing mysteriously.

How a negotiation can end:

| `result` | Meaning |
| --- | --- |
| `ok` | The upgrade succeeded and the certificate was read |
| `starttls_refused` | The server answered, declining the upgrade |
| `starttls_disconnected` | The peer closed or reset the connection mid-negotiation |
| `starttls_timeout` | No answer inside `timeout=` |
| `starttls_overflow` | The peer sent more than 64 KiB the negotiation could not consume |
| `tls_handshake_failed` | The server agreed, but the TLS handshake itself failed |

All but `ok` trip the default `critical` filter (`result != 'ok'`). A refusal
is an *answer*, so it is reported immediately rather than waited out; for MySQL
that includes a server that never advertised `CLIENT_SSL` in its handshake, so
"this server has TLS turned off" reads as a refusal rather than a handshake
failure. `starttls_overflow` is kept distinct from `starttls_timeout` because
the budget that ran out is bytes rather than milliseconds — raising `timeout=`
cannot help there. It is the answer for a peer whose reply never *ends*: the
line engine consumes each complete line as it arrives, so a server chattering
endless complete lines is bounded by `timeout=` as usual, while one that never
sends the terminating newline (or floods one of the binary protocols) would
otherwise grow the buffer without limit.

#### CA bundles and CA directories

`ca=` defaults to the agent's configured bundle (`${ca-path}`) and accepts
either a concatenated PEM bundle file or a hashed CA *directory* in OpenSSL's
`-CApath` layout. `/etc/ssl/certs` is a directory on every distribution, so
both of these work:

```
check_tcp host=secure.example.com port=443 ssl=true verify=peer ca=/etc/ssl/certs/ca-certificates.crt "detail-syntax=${host}:${port} ${result} verify=${cert_verify}"
check_tcp host=secure.example.com port=443 ssl=true verify=peer ca=/etc/ssl/certs "detail-syntax=${host}:${port} ${result} verify=${cert_verify}"
```

**Jump to section:**

* [Sample Commands](#check_tcp_samples)
* [Data sources and privileges](#check_tcp_sources)
* [Command-line Arguments](#check_tcp_options)
* [Filter keywords](#check_tcp_filter_keys)


<a id="check_tcp_samples"></a>
#### Sample Commands

**Default check against a single host/port:**

```
check_tcp host=127.0.0.1 port=8443
OK: 127.0.0.1:8443 ok in 0ms|'127.0.0.1_8443'=0ms;1000;5000
```

**Several hosts in one call (`host=` repeated, or `hosts=` as a comma list):**

```
check_tcp hosts=www.google.com,www.ibm.com port=443 timeout=2000
OK: www.google.com:443 ok in 9ms, www.ibm.com:443 ok in 10ms|'www.google.com_443'=9ms;1000;5000 'www.ibm.com_443'=10ms;1000;5000
```

**Send a payload and require an expected substring in the response:**

Render `${response}` as well, or a failed match reports `no_match` without
showing what the peer actually said:

```
check_tcp host=smtp.gmail.com port=25 send="EHLO nsclient.org" expect="250" "detail-syntax=${host}:${port} ${result} in ${time}ms got=[${response}]"
CRITICAL: smtp.gmail.com:25 no_match in 18ms got=[220 smtp.gmail.com ESMTP 4fb4d7f45d1cf-6aa67dc582csm2423438a12.16 - gsmtp]|'smtp.gmail.com_25'=18ms;1000;5000
```

**Tighter thresholds:**

```
check_tcp host=www.google.com port=443 "warn=time > 100" "crit=time > 500 or connected = 0"
OK: www.google.com:443 ok in 5ms|'www.google.com_443_connected'=1;0;0 'www.google.com_443'=5ms;100;500
```

**Show every host explicitly:**

```
check_tcp host=www.google.com host=www.ibm.com port=443 "top-syntax=%(status): %(list)" "detail-syntax=%(host):%(port)=%(result) in %(time)ms"
OK: www.google.com:443=ok in 13ms, www.ibm.com:443=ok in 11ms|'www.google.com_443'=13ms;1000;5000 'www.ibm.com_443'=11ms;1000;5000
```

**Use a service preset (`ftp`, `pop`, `imap`, `smtp`, `ssh`) — sets the port, greeting and expected-response regex:**

```
check_tcp host=smtp.gmail.com service=smtp
OK: smtp.gmail.com:25 ok in 14ms|'smtp.gmail.com_25'=14ms;1000;5000
```

**Wrap the connection in TLS with `ssl=true` (e.g. to test an HTTPS listener answers):**

```
check_tcp host=www.google.com port=443 ssl=true
OK: www.google.com:443 ok in 10ms|'www.google.com_443'=10ms;1000;5000
```

**Implicit-TLS service presets (`spop`, `simap`, `ssmtp`) connect over TLS and check the greeting:**

```
check_tcp host=smtp.gmail.com service=ssmtp
OK: smtp.gmail.com:465 ok in 18ms|'smtp.gmail.com_465'=18ms;1000;5000
```

**Match the peer's response with a regex via the `response` keyword:**

`regexp` is a **full** match, not a search, so the pattern has to cover the
whole greeting — `'220.*'`, not `'^220'` (use `like` for a plain substring):

```
check_tcp host=smtp.gmail.com service=ssmtp "crit=response not regexp '220.*'" "detail-syntax=${host}:${port} ${result} greeting=[${response}]"
OK: smtp.gmail.com:465 ok greeting=[220 smtp.gmail.com ESMTP a640c23a62f3a-c2a3523809fsm167937966b.5 - gsmtp]|'smtp.gmail.com_465'=17ms;1000;0
```

> **Render what you filtered on.** The default `detail-syntax` is
> `${host}:${port} ${result} in ${time}ms`, and `result` is the *connection*
> outcome — so a check that goes CRITICAL on a certificate or a greeting still
> reads `ok in 10ms` and never says why. The filter decides the state, the
> syntax decides the text, and they share nothing. Every example below therefore
> pairs its `warn=` / `crit=` with a `detail-syntax` that renders the keyword the
> threshold is about.

**Check how long the peer's TLS certificate is still valid (`ssl_expiry_days`):**

```
check_tcp host=www.google.com port=443 ssl=true "warn=ssl_expiry_days < 30" "crit=ssl_expiry_days < 10" "detail-syntax=${host}:${port} cert expires in ${ssl_expiry_days} days"
OK: www.google.com:443 cert expires in 67 days|'www.google.com_443_ssl_expiry_days'=67;30;10
```

```
check_tcp host=expiring.example.com port=443 ssl=true "warn=ssl_expiry_days < 30" "crit=ssl_expiry_days < 10" "detail-syntax=${host}:${port} cert expires in ${ssl_expiry_days} days"
WARNING: expiring.example.com:443 cert expires in 19 days|'expiring.example.com_443_ssl_expiry_days'=19;30;10
```

**A plain connection cannot trip the expiry threshold — and can be tested for explicitly:**

```
check_tcp host=www.google.com port=80 "warn=none" "crit=ssl_expiry_days < 30" "detail-syntax=${host}:${port} ${result} cert=${has_certificate} days=${ssl_expiry_days}"
OK: www.google.com:80 ok cert=0 days=no certificate
```

```
check_tcp host=www.google.com port=80 "warn=none" "crit=ssl_expiry_days = 'no certificate'" "detail-syntax=${host}:${port} ${result} cert=${has_certificate} days=${ssl_expiry_days}"
CRITICAL: www.google.com:80 ok cert=0 days=no certificate
```

`result` stays `ok` in the second one — the TCP connection really was fine, and
it is the certificate keywords in the detail line that show what the `critical`
filter matched on.

**The certificate keywords also work through the implicit-TLS presets:**

```
check_tcp host=smtp.gmail.com service=ssmtp "detail-syntax=${host}:${port} cert=${has_certificate} days=${ssl_expiry_days} cn=${cert_cn}"
OK: smtp.gmail.com:465 cert=1 days=67 cn=smtp.gmail.com|'smtp.gmail.com_465'=14ms;1000;5000
```

**Without TLS there is no certificate at all:**

```
check_tcp host=www.google.com port=80 "detail-syntax=${host}:${port} cert=${has_certificate} days=${ssl_expiry_days}"
OK: www.google.com:80 cert=0 days=no certificate|'www.google.com_80'=10ms;1000;5000
```

**Verify the server certificate when using TLS (needs a CA bundle):**

`cert_verify` carries OpenSSL's verdict, so the detail line says whether the
chain was accepted rather than only that the connection worked:

```
check_tcp host=www.google.com port=443 ssl=true verify=peer ca=/etc/ssl/certs/ca-certificates.crt "detail-syntax=${host}:${port} ${result} verify=${cert_verify} in ${time}ms"
OK: www.google.com:443 ok verify=ok in 5ms|'www.google.com_443'=5ms;1000;5000
```

**Report who the certificate is for and who issued it:**

```
check_tcp host=www.google.com port=443 ssl=true "detail-syntax=${host}:${port} cn=${cert_cn} issuer=${cert_issuer_cn} sans=${cert_sans}"
OK: www.google.com:443 cn=www.google.com issuer=WR2 sans=DNS:www.google.com|'www.google.com_443'=8ms;1000;5000
```

**Alert when a renewal moves the certificate to a different CA:**

```
check_tcp host=www.google.com port=443 ssl=true "crit=cert_issuer_cn != 'WE2'" "detail-syntax=${host}:${port} issuer=${cert_issuer_cn}"
CRITICAL: www.google.com:443 issuer=WR2|'www.google.com_443'=22ms;1000;0
```

**A certificate that does not verify fails the check** — verification is the
default, against the agent's own trust bundle:

```
check_tcp host=secure.example.com port=443 ssl=true "detail-syntax=${host}:${port} ${result} verify=${cert_verify}"
CRITICAL: secure.example.com:443 tls_handshake_failed verify=self-signed certificate|'secure.example.com_443'=0ms;1000;5000
```

**Report why a chain did not verify, without refusing to connect** — `cert_verify`
is recorded at `verify=none` too, which is how you watch a service whose
certificate you do not trust:

```
check_tcp host=secure.example.com port=443 ssl=true verify=none "detail-syntax=${host}:${port} ${result} verify=${cert_verify}"
OK: secure.example.com:443 ok verify=self-signed certificate|'secure.example.com_443'=5ms;1000;5000
```

**The certificate is reported even when the handshake failed**, so an expiry
threshold still fires on the certificate that was rejected:

```
check_tcp host=secure.example.com port=443 ssl=true "detail-syntax=${host}:${port} ${result} cn=${cert_cn} days=${ssl_expiry_days} verify=${cert_verify}"
CRITICAL: secure.example.com:443 tls_handshake_failed cn=secure.example.com days=89 verify=self-signed certificate|'secure.example.com_443'=0ms;1000;5000
```

**Trust an internal CA with `ca=`:**

```
check_tcp host=secure.example.com port=443 ssl=true ca=/etc/pki/internal-ca.pem "detail-syntax=${host}:${port} ${result} verify=${cert_verify}"
OK: secure.example.com:443 ok verify=ok|'secure.example.com_443'=2ms;1000;5000
```

**Require the names the certificate must cover (`sans=`):**

```
check_tcp host=www.google.com port=443 ssl=true sans=www.google.com "detail-syntax=${host}:${port} ${result} missing=[${missing_sans}]"
OK: www.google.com:443 ok missing=[]|'www.google.com_443'=7ms;1000;5000
```

```
check_tcp host=www.google.com port=443 ssl=true sans=mail.google.com "detail-syntax=${host}:${port} ${result} missing=[${missing_sans}]"
CRITICAL: www.google.com:443 san_missing missing=[mail.google.com]|'www.google.com_443'=5ms;1000;5000
```

**Check a virtual host reached by IP (`sni=` drives verification too):**

```
check_tcp host=142.251.156.119 port=443 ssl=true verify=peer ca=/etc/ssl/certs sni=www.google.com "detail-syntax=${host}:${port} ${result} cn=${cert_cn} verify=${cert_verify} in ${time}ms"
OK: 142.251.156.119:443 ok cn=www.google.com verify=ok in 4ms|'142.251.156.119_443'=4ms;1000;5000
```

Without `sni=` the same connection is verified against the literal IP, which the
certificate does not carry — and `cert_verify` is what says so:

```
check_tcp host=142.251.156.119 port=443 ssl=true verify=peer ca=/etc/ssl/certs "detail-syntax=${host}:${port} ${result} verify=${cert_verify} in ${time}ms"
CRITICAL: 142.251.156.119:443 tls_handshake_failed verify=unspecified certificate verification error in 4ms|'142.251.156.119_443'=4ms;1000;5000
```

**Check the certificate on a STARTTLS service (mail submission, LDAP, databases):**

```
check_tcp host=smtp.gmail.com starttls=smtp "warn=ssl_expiry_days < 30" "detail-syntax=${host}:${port} ${result} cert=${has_certificate} cn=${cert_cn} days=${ssl_expiry_days}"
OK: smtp.gmail.com:25 ok cert=1 cn=smtp.gmail.com days=67|'smtp.gmail.com_25_ssl_expiry_days'=67;30;0 'smtp.gmail.com_25'=14ms;0;5000
```

```
check_tcp host=db.example.com starttls=postgres "crit=ssl_expiry_days < 10" "detail-syntax=${host}:${port} ${result} days=${ssl_expiry_days}"
OK: db.example.com:5432 ok days=362|'db.example.com_5432_ssl_expiry_days'=362;0;10
```

```
check_tcp host=ldap.example.com starttls=ldap "detail-syntax=${host}:${port} ${result} cn=${cert_cn}"
OK: ldap.example.com:389 ok cn=ldap.example.com|'ldap.example.com_389'=6ms;1000;5000
```

**A negotiation that never reaches TLS is reported through `result`, not waited out:**

```
check_tcp host=mail.example.com starttls=smtp "detail-syntax=${host}:${port} ${result}"
CRITICAL: mail.example.com:25 starttls_refused|'mail.example.com_25'=12ms;1000;5000
```

```
check_tcp host=mail.example.com starttls=smtp "detail-syntax=${host}:${port} ${result}"
CRITICAL: mail.example.com:25 starttls_disconnected|'mail.example.com_25'=9ms;1000;5000
```

**Verify against a hashed CA directory as well as a bundle file:**

```
check_tcp host=secure.example.com port=443 ssl=true verify=peer ca=/etc/ssl/certs "detail-syntax=${host}:${port} ${result} verify=${cert_verify} in ${time}ms"
OK: secure.example.com:443 ok verify=ok in 19ms|'secure.example.com_443'=19ms;1000;5000
```

**Default check via NRPE:**

```
check_nscp_client --host 192.168.56.103 --command check_tcp --argument "host=192.168.56.1" --argument "port=22"
OK: 192.168.56.1:22 ok in 2ms|'192.168.56.1_22'=2ms;1000;5000
```



<a id="check_tcp_sources"></a>
#### Data sources and privileges

| Source                                                                      | Provides                                     | Privilege | Requires                                                                                                                                    |
|-----------------------------------------------------------------------------|----------------------------------------------|-----------|---------------------------------------------------------------------------------------------------------------------------------------------|
| TCP connection to `host:port`, optionally TLS or STARTTLS, then send/expect | connect time, response, certificate keywords | none      | Network reachability of the target<br>OpenSSL in the build for TLS; certificates verified against `${ca-path}` by default (`ca=` overrides) |

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_tcp_options"></a>
#### Command-line Arguments

<a id="check_tcp_host"></a>
<a id="check_tcp_hosts"></a>
<a id="check_tcp_port"></a>
<a id="check_tcp_send"></a>
<a id="check_tcp_expect"></a>
<a id="check_tcp_starttls"></a>
<a id="check_tcp_sni"></a>
<a id="check_tcp_sans"></a>
<a id="check_tcp_address-family"></a>
<a id="check_tcp_service"></a>

        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
| Option                                | Default Value | Description                                                                                                                                                                                                                                                                                                                                        |
|---------------------------------------|---------------|----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| host                                  |               | Host(s) to connect to (may be given multiple times).                                                                                                                                                                                                                                                                                               |
| hosts                                 |               | Comma separated list of hosts to connect to.                                                                                                                                                                                                                                                                                                       |
| port                                  |               | TCP port to connect to.                                                                                                                                                                                                                                                                                                                            |
| [timeout](#check_tcp_timeout)         | 5000          | Connection / read timeout in milliseconds.                                                                                                                                                                                                                                                                                                         |
| send                                  |               | Optional payload to send after the connection is established.                                                                                                                                                                                                                                                                                      |
| expect                                |               | Optional substring expected in the response.                                                                                                                                                                                                                                                                                                       |
| [ssl](#check_tcp_ssl)                 | false         | Wrap the connection in TLS/SSL after connecting (ssl=true).                                                                                                                                                                                                                                                                                        |
| starttls                              |               | Upgrade the plaintext connection to TLS with the protocol's own STARTTLS negotiation, then check the certificate: smtp lmtp pop3 imap ftp nntp sieve irc postgres mysql ldap. Implies ssl=true and sets the protocol's default plaintext port. Use this for the services that have no implicit-TLS port (submission/587, LDAP, PostgreSQL, MySQL). |
| [tls-version](#check_tcp_tls-version) | tlsv1.2+      | TLS version when --ssl is used (tlsv1.0, tlsv1.1, tlsv1.2, tlsv1.2+, tlsv1.3, sslv3).                                                                                                                                                                                                                                                              |
| [verify](#check_tcp_verify)           | peer          | Certificate verify mode when the connection is TLS: peer (default; the chain must be trusted and the name must match), none, peer-cert, fail-if-no-cert, fail-if-no-peer-cert, client-certificate. Set verify=none to reach a server whose certificate does not validate - cert_verify still reports why it did not.                               |
| [ca](#check_tcp_ca)                   | ${ca-path}    | Trust anchor used to verify the server certificate: either a PEM bundle file or a hashed CA directory such as /etc/ssl/certs. Defaults to the agent's configured bundle (${ca-path}); when that is empty or 'none' the system trust store OpenSSL was built with is used instead.                                                                  |
| sni                                   |               | TLS Server Name Indication: the name offered to a server hosting several certificates, and the name the certificate is verified against. Defaults to the host connected to; set it to check a virtual host reached by IP.                                                                                                                          |
| sans                                  |               | Comma separated names the certificate must cover through subjectAltName, e.g. www.example.com,example.com. Wildcard entries match one label (*.example.com covers www.example.com). A missing name sets result=san_missing and lists it in the missing_sans keyword.                                                                               |
| address-family                        |               | IP version to use: any (default, let the resolver choose), ipv4 or ipv6. Accepts 4/v4/inet and 6/v6/inet6 as aliases.                                                                                                                                                                                                                              |
| service                               |               | Service preset (ftp, pop, imap, smtp, ssh, spop, simap, ssmtp): sets a default port, greeting and expected-response regex. The s-prefixed variants use implicit TLS.                                                                                                                                                                               |
| [w](#check_tcp_w)                     | 1             | Short form of warning: -w N is the same as warning="time > N*1000" and replaces the default warning.                                                                                                                                                                                                                                               |
| [c](#check_tcp_c)                     | 5             | Short form of critical: -c N is the same as critical="time > N*1000 or result != 'ok'": the default critical with its bound moved, the other conditions stay.                                                                                                                                                                                      |



<h5 id="check_tcp_timeout">timeout:</h5>

Connection / read timeout in milliseconds.

*Default Value:* `5000`

<h5 id="check_tcp_ssl">ssl:</h5>

Wrap the connection in TLS/SSL after connecting (ssl=true).

*Default Value:* `false`

<h5 id="check_tcp_tls-version">tls-version:</h5>

TLS version when --ssl is used (tlsv1.0, tlsv1.1, tlsv1.2, tlsv1.2+, tlsv1.3, sslv3).

*Default Value:* `tlsv1.2+`

<h5 id="check_tcp_verify">verify:</h5>

Certificate verify mode when the connection is TLS: peer (default; the chain must be trusted and the name must match), none, peer-cert, fail-if-no-cert, fail-if-no-peer-cert, client-certificate. Set verify=none to reach a server whose certificate does not validate - cert_verify still reports why it did not.

*Default Value:* `peer`

<h5 id="check_tcp_ca">ca:</h5>

Trust anchor used to verify the server certificate: either a PEM bundle file or a hashed CA directory such as /etc/ssl/certs. Defaults to the agent's configured bundle (${ca-path}); when that is empty or 'none' the system trust store OpenSSL was built with is used instead.

*Default Value:* `${ca-path}`

<h5 id="check_tcp_w">w:</h5>

Short form of warning: -w N is the same as warning="time > N*1000" and replaces the default warning.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.
A number without a unit is in seconds, which the keyword counts in milliseconds; ms, s, m, h, d and w are accepted as units (500ms, 5m).

*Default Value:* `1`

<h5 id="check_tcp_c">c:</h5>

Short form of critical: -c N is the same as critical="time > N*1000 or result != 'ok'": the default critical with its bound moved, the other conditions stay.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.
A number without a unit is in seconds, which the keyword counts in milliseconds; ms, s, m, h, d and w are accepted as units (500ms, 5m).

*Default Value:* `5`


**Common options:**

These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


| Option                                                                                                    | Default Value                          |
|-----------------------------------------------------------------------------------------------------------|----------------------------------------|
| <a id="check_tcp_filter"></a>[filter](../common-options.md#filter)                                        |                                        |
| <a id="check_tcp_warning"></a>[warning](../common-options.md#warning)                                     | time > 1000                            |
| <a id="check_tcp_warn"></a>[warn](../common-options.md#warn)                                              |                                        |
| <a id="check_tcp_critical"></a>[critical](../common-options.md#critical)                                  | time > 5000 or result != 'ok'          |
| <a id="check_tcp_crit"></a>[crit](../common-options.md#crit)                                              |                                        |
| <a id="check_tcp_ok"></a>[ok](../common-options.md#ok)                                                    |                                        |
| <a id="check_tcp_debug"></a>[debug](../common-options.md#debug)                                           | false                                  |
| <a id="check_tcp_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                  |
| <a id="check_tcp_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | ignored                                |
| <a id="check_tcp_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                        |
| <a id="check_tcp_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                  |
| <a id="check_tcp_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                      |
| <a id="check_tcp_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${problem_list}             |
| <a id="check_tcp_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): %(list)                     |
| <a id="check_tcp_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | No hosts checked                       |
| <a id="check_tcp_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${host}:${port} ${result} in ${time}ms |
| <a id="check_tcp_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${host}_${port}                        |
| <a id="check_tcp_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                  |
| <a id="check_tcp_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                        |
| <a id="check_tcp_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                        |
| <a id="check_tcp_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                     |
| <a id="check_tcp_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                        |


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_tcp_filter_keys"></a>
#### Filter keywords

| Option           | Description                                                                                                                                                                                                                                                                                                                                                                                                                                                                          |
|------------------|--------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| cert_cn          | commonName of the certificate subject, e.g. www.example.com. Empty for a certificate that identifies its hosts only through subjectAltName, which is normal - assert on cert_sans instead.                                                                                                                                                                                                                                                                                           |
| cert_issuer      | Issuer of the peer's TLS certificate as an RFC 2253 string. Empty when there is no certificate.                                                                                                                                                                                                                                                                                                                                                                                      |
| cert_issuer_cn   | commonName of the certificate issuer, e.g. R11. Use it to alert when a certificate was renewed by an unexpected CA.                                                                                                                                                                                                                                                                                                                                                                  |
| cert_sans        | subjectAltName entries of the certificate, comma separated and in the openssl form (DNS:host, IP:addr). Use with like/regexp for ad-hoc matching, or the sans= option for a checked requirement.                                                                                                                                                                                                                                                                                     |
| cert_self_signed | True when the certificate's subject equals its issuer. An internal CA root is legitimately self-signed, so this is reported rather than judged.                                                                                                                                                                                                                                                                                                                                      |
| cert_subject     | Subject of the peer's TLS certificate as an RFC 2253 string, e.g. CN=www.example.com,O=Acme. Empty when there is no certificate.                                                                                                                                                                                                                                                                                                                                                     |
| cert_verify      | OpenSSL's verdict on the certificate chain: 'ok', or why it did not verify ('unable to get local issuer certificate', 'self signed certificate', ...). Recorded even with verify=none, so a check can report an untrusted chain without refusing to connect. Empty on a plain connection. NOT an authentication result on its own: only a successful handshake under a verifying mode is that.                                                                                       |
| connected        | 1 when the connection succeeded, 0 otherwise                                                                                                                                                                                                                                                                                                                                                                                                                                         |
| has_certificate  | 1 when the peer presented a TLS certificate, 0 otherwise                                                                                                                                                                                                                                                                                                                                                                                                                             |
| host             | Host the check connected to                                                                                                                                                                                                                                                                                                                                                                                                                                                          |
| missing_sans     | Names given to the sans= option that the certificate does not cover, comma separated. Empty when nothing was required or everything was found.                                                                                                                                                                                                                                                                                                                                       |
| port             | TCP port the check connected to                                                                                                                                                                                                                                                                                                                                                                                                                                                      |
| response         | The data received from the peer (use with 'like'/'regexp' for custom matching)                                                                                                                                                                                                                                                                                                                                                                                                       |
| result           | Textual result of the check: ok, refused, timeout, resolve_failed, no_match, read_timeout, read_failed, write_timeout, write_failed, san_missing, tls_handshake_failed, tls_handshake_timeout, and the starttls_* words (starttls_refused, starttls_disconnected, starttls_timeout, starttls_overflow, starttls_write_failed). The default critical filter is result != 'ok', so every one of them alerts without a threshold being written.                                         |
| ssl_expiry_days  | Whole days until the peer's TLS certificate expires; negative once it has expired. Renders as 'no certificate' (and compares false against every number) when the connection is not TLS, the peer presented none, or the certificate's notAfter could not be read - so `ssl_expiry_days < 30` cannot fire on any of them; `ssl_expiry_days = 'no certificate'` tests for that state, and has_certificate tells a served-but-unreadable certificate apart from no certificate at all. |
| time             | Connection time in milliseconds; takes durations, e.g. time > 2s                                                                                                                                                                                                                                                                                                                                                                                                                     |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_tomcat_status

!!! warning "Experimental"

    This check command is experimental: it works, but its options, filter keywords
    and output may change in a future release. Please try it and report
    anything that does not behave the way you expect.

Check an Apache Tomcat server via the manager status page (XML).

#### About `check_tomcat_status`

`check_tomcat_status` fetches Apache Tomcat's manager status page in XML form
(`/manager/status?XML=true`) and reports one record per connector plus the JVM
heap numbers. The `?XML=true` parameter is appended automatically when the URL
does not already carry it.

The manager application must be deployed and the account used needs the
`manager-status` role (or `manager-gui`, which includes it) in
`conf/tomcat-users.xml`; pass it with `username=` / `password=`.

One record is emitted per connector (e.g. `http-nio-8080`, `ajp-nio-8009`).
By default the check goes **warning** at 75% and **critical** at 90% thread
pool usage. When the page cannot be fetched or parsed — including `http_401`
for missing credentials, and a status XML with no `<connector>` elements — the
check returns **UNKNOWN** with `<url>: <reason>` as the message and no
performance data.

Use `filter=connector like 'http'` to scope the check to specific connectors.
The JVM heap keywords repeat on every connector record, so combine them with a
`filter` to avoid the same memory alert firing once per connector.

**Jump to section:**

* [Sample Commands](#check_tomcat_status_samples)
* [Data sources and privileges](#check_tomcat_status_sources)
* [Command-line Arguments](#check_tomcat_status_options)
* [Filter keywords](#check_tomcat_status_filter_keys)


<a id="check_tomcat_status_samples"></a>
#### Sample Commands

**Check a Tomcat server via the manager status page (the `?XML=true` parameter is appended automatically):**

```
check_tomcat_status url=http://127.0.0.1:8080/manager/status username=tomcat password=s3cret
OK: http-nio-8080 ok: 4/200 threads busy, ajp-nio-8009 ok: 0/100 threads busy|'http-nio-8080_thread_usage'=2;75;90 'http-nio-8080_threads_busy'=4;0;0 'ajp-nio-8009_thread_usage'=0;75;90 'ajp-nio-8009_threads_busy'=0;0;0
```

**The default thresholds alert when a connector's thread pool fills up (75%/90%):**

```
check_tomcat_status url=http://127.0.0.1:8080/manager/status username=tomcat password=s3cret
WARNING: http-nio-8080 ok: 160/200 threads busy, ajp-nio-8009 ok: 0/100 threads busy|'http-nio-8080_thread_usage'=80;75;90 'http-nio-8080_threads_busy'=160;0;0 'ajp-nio-8009_thread_usage'=0;75;90 'ajp-nio-8009_threads_busy'=0;0;0
```

**Alert on request errors per connector:**

```
check_tomcat_status url=http://127.0.0.1:8080/manager/status username=tomcat password=s3cret "warning=error_count > 10"
WARNING: http-nio-8080 ok: 4/200 threads busy, ajp-nio-8009 ok: 0/100 threads busy|'http-nio-8080_error_count'=17c;10;0 'http-nio-8080_thread_usage'=2;0;90 'http-nio-8080_threads_busy'=4;0;0 'ajp-nio-8009_error_count'=0c;10;0 'ajp-nio-8009_thread_usage'=0;0;90 'ajp-nio-8009_threads_busy'=0;0;0
```

**Alert on a shrinking JVM heap:**

```
check_tomcat_status url=http://127.0.0.1:8080/manager/status username=tomcat password=s3cret "critical=memory_free < 100000000"
OK: http-nio-8080 ok: 4/200 threads busy, ajp-nio-8009 ok: 0/100 threads busy|'http-nio-8080_memory_free'=1734127416B;0;100000000 ...
```

**Missing or wrong manager credentials are UNKNOWN, without performance data:**

```
check_tomcat_status url=http://127.0.0.1:8080/manager/status
UNKNOWN: http://127.0.0.1:8080/manager/status: http_401
```



<a id="check_tomcat_status_sources"></a>
#### Data sources and privileges

| Source                                                                                           | Provides                                          | Privilege | Requires                                                                                            |
|--------------------------------------------------------------------------------------------------|---------------------------------------------------|-----------|-----------------------------------------------------------------------------------------------------|
| HTTP GET of the Tomcat manager status page, XML (default `http://127.0.0.1:8080/manager/status`) | JVM memory, connector thread and request keywords | none      | Tomcat manager application deployed<br>An account with the `manager-status` (or `manager-gui`) role |

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_tomcat_status_options"></a>
#### Command-line Arguments

<a id="check_tomcat_status_username"></a>
<a id="check_tomcat_status_password"></a>

        
        
        
        
        
        
        
        
        
| Option                                          | Default Value                        | Description                                                                                                                                                      |
|-------------------------------------------------|--------------------------------------|------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| [url](#check_tomcat_status_url)                 | http://127.0.0.1:8080/manager/status | URL of the status endpoint (http://host[:port]/path or https://...).                                                                                             |
| [timeout](#check_tomcat_status_timeout)         | 30                                   | Connection/read timeout in seconds.                                                                                                                              |
| username                                        |                                      | Username for HTTP Basic authentication.                                                                                                                          |
| password                                        |                                      | Password for HTTP Basic authentication.                                                                                                                          |
| [tls-version](#check_tomcat_status_tls-version) | tlsv1.2+                             | TLS version for https (tlsv1.0, tlsv1.1, tlsv1.2, tlsv1.2+, tlsv1.3, sslv3).                                                                                     |
| [verify](#check_tomcat_status_verify)           | peer                                 | Certificate verify mode for https: none, peer, peer-cert, fail-if-no-cert, fail-if-no-peer-cert, client-certificate.                                             |
| [ca](#check_tomcat_status_ca)                   | ${ca-path}                           | Path to a CA bundle used to verify the server certificate.                                                                                                       |
| [w](#check_tomcat_status_w)                     | 75                                   | Short form of warning: -w N is the same as warning="thread_usage > N" and replaces the default warning.                                                          |
| [c](#check_tomcat_status_c)                     | 90                                   | Short form of critical: -c N is the same as critical="result != 'ok' or thread_usage > N": the default critical with its bound moved, the other conditions stay. |



<h5 id="check_tomcat_status_url">url:</h5>

URL of the status endpoint (http://host[:port]/path or https://...).

*Default Value:* `http://127.0.0.1:8080/manager/status`

<h5 id="check_tomcat_status_timeout">timeout:</h5>

Connection/read timeout in seconds.

*Default Value:* `30`

<h5 id="check_tomcat_status_tls-version">tls-version:</h5>

TLS version for https (tlsv1.0, tlsv1.1, tlsv1.2, tlsv1.2+, tlsv1.3, sslv3).

*Default Value:* `tlsv1.2+`

<h5 id="check_tomcat_status_verify">verify:</h5>

Certificate verify mode for https: none, peer, peer-cert, fail-if-no-cert, fail-if-no-peer-cert, client-certificate.

*Default Value:* `peer`

<h5 id="check_tomcat_status_ca">ca:</h5>

Path to a CA bundle used to verify the server certificate.

*Default Value:* `${ca-path}`

<h5 id="check_tomcat_status_w">w:</h5>

Short form of warning: -w N is the same as warning="thread_usage > N" and replaces the default warning.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.

*Default Value:* `75`

<h5 id="check_tomcat_status_c">c:</h5>

Short form of critical: -c N is the same as critical="result != 'ok' or thread_usage > N": the default critical with its bound moved, the other conditions stay.
Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.

*Default Value:* `90`


**Common options:**

These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


| Option                                                                                                              | Default Value                                                       |
|---------------------------------------------------------------------------------------------------------------------|---------------------------------------------------------------------|
| <a id="check_tomcat_status_filter"></a>[filter](../common-options.md#filter)                                        |                                                                     |
| <a id="check_tomcat_status_warning"></a>[warning](../common-options.md#warning)                                     | thread_usage > 75                                                   |
| <a id="check_tomcat_status_warn"></a>[warn](../common-options.md#warn)                                              |                                                                     |
| <a id="check_tomcat_status_critical"></a>[critical](../common-options.md#critical)                                  | result != 'ok' or thread_usage > 90                                 |
| <a id="check_tomcat_status_crit"></a>[crit](../common-options.md#crit)                                              |                                                                     |
| <a id="check_tomcat_status_ok"></a>[ok](../common-options.md#ok)                                                    |                                                                     |
| <a id="check_tomcat_status_debug"></a>[debug](../common-options.md#debug)                                           | false                                                               |
| <a id="check_tomcat_status_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                                               |
| <a id="check_tomcat_status_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | unknown                                                             |
| <a id="check_tomcat_status_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                                     |
| <a id="check_tomcat_status_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                                               |
| <a id="check_tomcat_status_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                                   |
| <a id="check_tomcat_status_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${list}                                                  |
| <a id="check_tomcat_status_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               |                                                                     |
| <a id="check_tomcat_status_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | No connectors found                                                 |
| <a id="check_tomcat_status_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${connector} ${result}: ${threads_busy}/${threads_max} threads busy |
| <a id="check_tomcat_status_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${connector}                                                        |
| <a id="check_tomcat_status_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                                               |
| <a id="check_tomcat_status_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                                     |
| <a id="check_tomcat_status_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                                     |
| <a id="check_tomcat_status_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                                  |
| <a id="check_tomcat_status_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                                     |


This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_tomcat_status_filter_keys"></a>
#### Filter keywords

| Option          | Description                                                                                    |
|-----------------|------------------------------------------------------------------------------------------------|
| bytes_received  | Bytes received since start                                                                     |
| bytes_sent      | Bytes sent since start                                                                         |
| code            | HTTP status code of the response                                                               |
| connector       | Name of the connector (e.g. http-nio-8080)                                                     |
| error_count     | Requests that ended in an error since start                                                    |
| host            | Host part of the URL                                                                           |
| max_time        | Slowest request in ms since start                                                              |
| memory_free     | Free JVM heap in bytes                                                                         |
| memory_max      | Maximum JVM heap size in bytes                                                                 |
| memory_total    | Current JVM heap size in bytes                                                                 |
| port            | TCP port that was used                                                                         |
| processing_time | Total request processing time in ms since start                                                |
| request_count   | Requests served since start                                                                    |
| result          | Result of the check: ok, parse_error, http_<code> or error: <message>                          |
| thread_usage    | Busy threads as a percentage of the maximum thread pool size (0 when the pool size is unknown) |
| threads_busy    | Threads currently serving requests                                                             |
| threads_current | Threads currently alive in the pool                                                            |
| threads_max     | Maximum size of the thread pool                                                                |
| url             | Full URL that was requested                                                                    |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

