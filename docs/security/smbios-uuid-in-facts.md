---
title: "Facts: the SMBIOS system UUID is reported in the hardware and VM fact sets"
fixed_in: 0.29.0
severity: "Informational"
modules: [CheckSystem, CheckProxmox, CheckHyperV]
action: conditional
---
The `hardware` fact set (CheckSystem, on Windows and Linux) now carries the
machine's SMBIOS system UUID as `smbios_uuid`, and the `proxmox.vms`
(CheckProxmox) and `hyperv.vms` (CheckHyperV) records carry each virtual
machine's. It is the key that joins an agent inside a VM to the hypervisor's
record of that VM ([Joining a guest to its virtual machine](../concepts/facts.md#joining-a-guest-to-its-virtual-machine)).

This is not a vulnerability, but it changes what leaves the host. The UUID is
a stable hardware identifier: it does not change for the life of the machine
(or the VM), and software licensing and asset tracking use it for that
reason. A host that already had `hardware`, `proxmox.vms` or `hyperv.vms`
switched on starts reporting it after the upgrade, on `/api/v2/facts`, in the
web UI and, with a fleet server configured, to that server. Nothing changes on
a host where those sets are off, which is the default: no fact set is
collected until it is enabled.

What it does not do:

* It is never reported from inside a container, which would report its
  host's, and on Linux only when the agent runs as root (the SMBIOS table is
  readable by root only). It is not a tag, so it is not in the state report a
  fleet server receives on every poll - only in the facts document, which is
  sent when it changes.
* Reading it needs nothing new. On Windows it comes from the raw SMBIOS table
  through `GetSystemFirmwareTable`, which any account may call; on Proxmox VE
  from each VM's configuration, which the read-only PVEAuditor role the module
  already needs may read (`VM.Audit`); on Hyper-V from the WMI class the set
  already queries.
* The Proxmox VE VM configuration is read only for its `smbios1` UUID. Nothing
  else from it - disks, network, cloud-init, the description, hook scripts -
  is kept, logged or reported.

**What to do:** nothing, unless the machine's UUID is something you do not
want reported. There is no switch for the UUID alone: it goes with the set,
so turn the set off (`hardware = false` under
`[/settings/system/windows/facts]` or `[/settings/system/unix/facts]`,
`proxmox.vms = false` under `[/settings/proxmox/facts]`, `hyperv.vms = false`
under `[/settings/hyperv/facts]`) to stop reporting it.
