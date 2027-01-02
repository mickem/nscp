---
icon: "📡"
modules: [CheckNet]
action: conditional
---
**`check_ping` works without root on macOS and Linux.** Nothing to do on
Windows, or where the agent runs as root. `check_ping` used to need a raw ICMP
socket and failed with `open: Operation not permitted` under an unprivileged
service account, which is how the macOS package runs the agent (`_nsclient`).
When it is refused a raw socket it now opens a datagram ICMP socket instead,
the kind the system's own `ping` uses.

- **macOS:** works for any account, with nothing to configure.
- **Linux:** works when the agent's group is inside the
  `net.ipv4.ping_group_range` sysctl, which many distributions open to
  everyone. Where it is closed the check fails exactly as before; widen the
  range or grant `CAP_NET_RAW`.
- **A check that failed can now send packets.** An unprivileged agent that
  already has `check_ping` configured starts pinging its hosts, and anyone who
  may run checks on it can have it ping a host of their choice, as on an agent
  running as root. The limit on how much one check may send is unchanged.
- **`ttl` is `unknown` over a datagram socket on Linux,** because the kernel
  delivers the reply without its IP header. A threshold on `ttl` never fires
  there; `loss`, `time` and `jitter` are unaffected. On macOS, and on a raw
  socket, `ttl` is reported as before.
