---
title: "Forwarded client requests, method override, listener connection limits and module DLL search hardened"
fixed_in: next
severity: "Medium (forwarded requests), Low (the rest); our assessment"
modules: [WEBServer, NRPEServer, NSClientServer, NSCAServer, CheckMKServer, NRPEClient, NSCAClient, NSCANgClient, NSCPClient, NRDPClient, IcingaClient, SMTPClient, core]
action: conditional
---
Follow-ups from an internal security audit, none of them with a CVE:

- **Forwarded client requests skipped the host-override guard.** The guard
  that refuses a request which moves a configured target's address, transport
  security or credentials (see
  [Two ways past the client host-override guard](notices.md#two-ways-past-the-client-host-override-guard))
  only ran on requests built from command-line options. Requests relayed
  through a client module as they arrived - `forward_*` queries, executions
  and every passive result a client submits - laid the incoming header's host
  entry over the configured target and went out unchecked. They are now held
  to the same rules. Ordinary submissions are unaffected: a result's
  recipient is cleared before it is forwarded.
- **`X-HTTP-Method-Override` is off by default.** A web server that honours
  the header lets a request a reverse proxy or WAF classified as `GET` be
  dispatched as `DELETE` or `PUT`. The `WEBServer` now ignores it unless
  `allow method override = true` is set.
- **The legacy `/core/isalive` endpoint ignored `allowed hosts`.** It answered
  any client; it now returns `403` to a host outside the list, like every
  other route.
- **The NRPE, NSClient, NSCA and Check_MK listeners had no cap on open
  connections.** A client could hold sockets open until the agent ran out of
  handles. A new `max connections` setting (default `256`) refuses connections
  beyond it; refusals are logged, rate-limited.
- **Module DLLs on Windows are loaded with the safe DLL search order**
  (`LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS`), so a
  module's dependencies are no longer looked up in the working directory or
  on `PATH`. A module that only loads with the old search order still loads,
  with a warning naming it.

**What to do:** upgrade. Check the [upgrade notes](../setup/upgrading.md) if you
rely on `X-HTTP-Method-Override`, poll `/core/isalive` from a host outside
`allowed hosts`, or expect more than 256 simultaneous connections on a
listener.
