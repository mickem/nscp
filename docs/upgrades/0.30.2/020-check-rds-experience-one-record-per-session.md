---
icon: "🖥️ 📊"
modules: [CheckWindowsApps]
action: conditional
---
**`check_rds_experience` reports one record per session.** Only setups that
run `check_rds_experience` are affected. Windows spells a session's counter
instance differently in the two sets the check reads (`RDP-tcp 0` in
`RemoteFX Network`, `RDP-Tcp 0` in `RemoteFX Graphics` on Windows Server
2025), and the check joined them on the exact name, so one session came back
as two records: one with the transport keywords and `frame_quality` 0, one
with the graphics keywords and `rtt` 0. A threshold such as
`frame_quality < 80` therefore matched every session, and one that combined
both halves (`rtt > 150 and frames_skipped > 5`) matched none. The join now
ignores case and a session is one record with both halves. It is named as the
network set spells it, so the `'RDP-tcp 0_rtt'` perfdata keeps its label;
perfdata labelled with the graphics spelling (`'RDP-Tcp 0_frame_quality'`) now
carries the network spelling too, which starts a new series in a graphing
backend. Check any threshold or filter on `session`, `has_network` or
`has_graphics` that was written around the split records.
