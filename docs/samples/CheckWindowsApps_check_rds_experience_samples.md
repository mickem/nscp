**Show the experience quality of every connected RDP session:**

```
check_rds_experience
OK: RDP-Tcp 3: rtt 42ms, 18400kbit/s, frame quality 90%, RDP-Tcp 7: rtt 187ms, 940kbit/s, frame quality 65%|'RDP-Tcp 3_rtt'=42ms;0;0 'RDP-Tcp 7_rtt'=187ms;0;0
```

**Alert on round-trip time:**

```
check_rds_experience "warning=rtt > 150" "critical=rtt > 300"
WARNING: RDP-Tcp 7: rtt 187ms, 940kbit/s, frame quality 65%|'RDP-Tcp 3_rtt'=42ms;150;300 'RDP-Tcp 7_rtt'=187ms;150;300
```

**Alert on skipped frames and say who is to blame (per-second rates need `averages=true`):**

```
check_rds_experience averages=true "warning=frames_skipped > 5" "detail-syntax=${session}: skipped ${frames_skipped_client}/s client, ${frames_skipped_network}/s network, ${frames_skipped_server}/s server"
WARNING: RDP-Tcp 7: skipped 0/s client, 9/s network, 0/s server|'RDP-Tcp 3_frames_skipped'=0;5;0 'RDP-Tcp 7_frames_skipped'=9;5;0 ...
```

**Alert on poor frame quality, only where it was measured:**

```
check_rds_experience "warning=frame_quality < 70 and has_graphics = 1" "critical=frame_quality < 40 and has_graphics = 1"
WARNING: RDP-Tcp 7: rtt 187ms, 940kbit/s, frame quality 65%|...
```

**With nobody connected over RDP the check is OK:**

```
check_rds_experience
OK: No remote sessions found
```

**On a host without the counter sets the check reports UNKNOWN with a clear message:**

```
check_rds_experience
Remote Desktop Services counters (RemoteFX Network) not available - is the role installed on this host? (...)
```
