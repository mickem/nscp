---
icon: "🔧"
modules: [core, NRDPClient]
action: none
---
**HTTPS through a proxy that answers `CONNECT` without headers no longer
hangs.** A proxy may answer `CONNECT` with a status line and nothing else
(`HTTP/1.1 200 Connection Established`, as Squid does). The HTTP client then
waited for headers that were not coming until the proxy or the timeout gave up,
and reported `Failed to read CONNECT response from proxy`. This affected every
HTTPS request sent through such a proxy: a settings file loaded over HTTPS with
a `[proxy]` in `boot.ini`, and NRDP submissions with a `proxy` on the target.
Nothing to do: the tunnel is now used as soon as the proxy's answer is
complete.
