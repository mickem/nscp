#### About `check_rds_experience`

`check_rds_experience` reports what a Remote Desktop session feels like to the
person using it: one record per connected RDP session with the transport's
round-trip time and detected bandwidth, and the graphics pipeline's frame
quality, encoding time and skipped frames. `check_rds_session_load` tells you
which session is eating the host; this check tells you which session is slow,
and whether the client, the network or the server is to blame.

The data comes from two performance counter sets that Windows still calls
`RemoteFX Network` and `RemoteFX Graphics`. The name is historical: the
RemoteFX vGPU feature was disabled and removed in 2020 (KB4570006), but the
counter sets stayed and are what the RDP transport and graphics pipeline
publish on current Windows. Nothing needs to be enabled for them.

RDP prefers UDP and falls back to TCP, and it keeps the TCP connection open
under a UDP session, so both transports can show figures at once. `rtt`,
`base_rtt` and `bandwidth` are read from one transport, never a mix: UDP when
the session has UDP figures, TCP otherwise. The `transport` keyword says which
(`udp` or `tcp`), and `tcp_rtt`, `udp_rtt` and so on are there when you want a
specific one. Round trips are in milliseconds and bandwidth in kbit/s, as
Windows reports them.

The two sets are joined on the session's instance name (`RDP-Tcp <n>`),
ignoring case: Windows does not spell it the same way in both (`RDP-tcp 0` in
the network set, `RDP-Tcp 0` in the graphics set on Windows Server 2025). The
record, and its perfdata, carry the network set's spelling. A
session that only one set knows still gets a record; `has_network` and
`has_graphics` say which half was measured. If the graphics counter set cannot
be read at all the check still reports the transport keywords, with
`has_graphics` false on every record (the reason is in the agent's debug
log); if the network set cannot be read the check is UNKNOWN.

A keyword whose half was not measured reads 0, which matters wherever low is
bad. Guard such thresholds with the matching flag: `frame_quality < 50 and
has_graphics = 1` rather than `frame_quality < 50`, and `bandwidth < 1000 and
has_network = 1` rather than `bandwidth < 1000` - otherwise a session without
graphics counters reads as quality 0, and one without transport counters as
0 kbit/s, and both alert.

The frame rates and the three `frames_skipped_*` keywords are per-second rates
and need two samples: pass `averages=true`, which makes the check take about
two seconds (one per counter set). Without it they read 0; the round-trip
times, bandwidth, frame quality and encoding time do not need it.

There are no default thresholds, and no connected remote session is OK ("No
remote sessions found"), since that is the normal state of most hosts most of
the time. Only `rtt` is emitted as perfdata by default; any keyword used in a
threshold adds its own. Instances are named after the connection, not the
user - correlate the `RDP-Tcp <n>` number with `quser`/`qwinsta`.
