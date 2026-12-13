---
icon: "🔧"
modules: [NRPEServer, NSCAServer, NSClientServer, CheckMKServer, NRPEClient, NSCAClient, NSCANgClient, NSCPClient, CheckMKClient, GraphiteClient]
action: none
---
**No CA is generated where nothing verifies against it.** A TLS listener or
client whose `verify mode` does not include `peer` (the default is `none`) no
longer generates `${certificate-path}/ca.pem` and its `ca-key.pem` when they are
missing, and a missing CA is no longer reported. On a Linux package the
service cannot write that folder, so every start logged `Cannot write to the
certificate folder` and `Failed to load CA ... ca.pem`, though TLS worked.
Elsewhere it left an unused CA private key on disk.

Nothing to do. A CA that is already there is still loaded, and still reported
if it does not load. With `verify mode = peer` or `peer-cert` the CA is
generated as before. Before you switch a server to one of those, give it the CA
that signed your clients' certificates.
