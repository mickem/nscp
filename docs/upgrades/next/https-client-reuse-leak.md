---
icon: "🔧"
modules: [CheckProxmox, CheckKubernetes]
action: none
---
**A check that makes more than one HTTPS request no longer leaks memory.**
Nothing to do. The HTTP client opens a fresh TLS stream for each request it
is reused for, and on Boost releases before 1.87 (Debian 13 ships 1.83)
replacing the stream leaked the previous one together with its TLS context,
the parsed CA bundle included. The agent grew by about 1 MB per
`check_proxmox`, `check_proxmox_nodes` or `check_proxmox_storage` with the
system CA bundle, by less with a small `ca`, and never gave it back. The
CheckProxmox metrics, facts and discovery walks leaked the same way, and so
did a CheckKubernetes check that pages through a list or lists more than one
namespace or kind. Clients that make one request, such as the fleet client
and `check_nscp_update`, were not affected.
