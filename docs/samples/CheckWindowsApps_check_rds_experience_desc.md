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

A session runs over either UDP or TCP, and the counters of the transport it is
not using read 0. `rtt`, `base_rtt` and `bandwidth` therefore take the higher
of the two, so a threshold does not have to know which transport a session
ended up on; `tcp_rtt`, `udp_rtt` and so on are there when it matters. Round
trips are in milliseconds and bandwidth in kbit/s, as Windows reports them.

The two sets are joined on the session's instance name (`RDP-Tcp <n>`). A
session that only one set knows still gets a record; `has_network` and
`has_graphics` say which half was measured. This matters for thresholds on
values where low is bad: write `frame_quality < 50 and has_graphics` rather
than `frame_quality < 50`, or a session without graphics counters reads as
quality 0 and alerts.

The frame rates and the three `frames_skipped_*` keywords are per-second rates
and need two samples: pass `averages=true`, which makes the check take about
two seconds (one per counter set). Without it they read 0; the round-trip
times, bandwidth, frame quality and encoding time do not need it.

There are no default thresholds, and no connected remote session is OK ("No
remote sessions found"), since that is the normal state of most hosts most of
the time. Only `rtt` is emitted as perfdata by default; any keyword used in a
threshold adds its own. Instances are named after the connection, not the
user - correlate the `RDP-Tcp <n>` number with `quser`/`qwinsta`.
