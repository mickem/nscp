---
icon: "📤"
modules: [NSCAClient, NSCANgClient, NRDPClient, GraphiteClient, CollectdClient, IcingaClient, GearmanClient, SyslogClient, SMTPClient]
action: conditional
---
**Client modules: a sender host name with a colon or slash is sent whole.** The host name a passive result is reported under was cut at its first `:` or `/` on the way to the server, because it was read as a URL: an IPv6 address from `${address_ipv6}` (`2001:db8::7`) arrived as `2001`, `web01:5667` as `web01` and `host/1` as `host`. That happened to the `hostname` setting of NSCAClient, NSCANgClient, NRDPClient, GraphiteClient, CollectdClient, IcingaClient and GearmanClient, and to a schedule's `source =` in all of these as well as SyslogClient and SMTPClient. Both are now sent exactly as configured.

Only setups whose `hostname` or `source` contains a colon or a slash are affected - the `${address_ipv6}` placeholders and their variants, or a hand-written `name:port`. Results from those now arrive under the full name, so make sure the monitoring server knows the host by that name (or rename it there), otherwise they are filed under an unknown host instead of the truncated one they used to match.
