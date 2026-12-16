---
icon: "🔗 🔒"
modules: [CheckSystem, CheckProxmox, CheckHyperV]
action: none
---
**Facts: `smbios_uuid` joins an agent inside a VM to the VM's record.** Nothing
to do. The `hardware` fact set (Windows and Linux) gained `smbios_uuid`, the
machine's SMBIOS system UUID, and so did the `proxmox.vms` and `hyperv.vms`
records, for each VM. For one VM both sides carry the same string, lower case,
so a consumer of facts can tell that the agent on `web01` is VMID 104 on
`pve1`. It is left out inside a container (an LXC container has no SMBIOS of
its own, and `proxmox.containers` records carry none), on Linux unless the
agent runs as root, on macOS, and for placeholder UUIDs. On Proxmox VE it
costs one `GET /nodes/{node}/qemu/{vmid}/config` per VM, which the PVEAuditor
role already allows, made in the facts round only: at most 32 a round, each VM
once a day, never for a template or a guest on an offline node; a failed
request leaves that VM's key out and never fails the set. See
[Joining a guest to its virtual machine](../concepts/facts.md#joining-a-guest-to-its-virtual-machine)
and the
[security notice](../security/notices.md#facts-the-smbios-system-uuid-is-reported-in-the-hardware-and-vm-fact-sets).
