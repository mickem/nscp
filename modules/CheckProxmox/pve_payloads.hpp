// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

#include <string>

// Canned Proxmox VE API answers shared by the unit tests, written to the
// shape PVE 9 returns them in: every answer wrapped as {"data": ...}, flags
// as 0/1 integers, cpu as a fraction of the allocated vCPUs, sizes in bytes.
// The field names follow the API viewer (pve-docs api-viewer) for
// /version, /cluster/status and /cluster/resources; the values are made up.

namespace pve_payloads {

// GET /nodes/{node}/qemu/{vmid}/config?current=1 for a VM whose `smbios1` is
// the given property string (qemu-server's json_config_properties: one key
// per setting, plus `digest`).
inline std::string vm_config(const std::string &smbios1) {
  return R"json({"data":{"boot":"order=scsi0","cores":4,"digest":"5b0c6e1f0d3a9b8c7d6e5f4a3b2c1d0e9f8a7b6c","memory":"8192","name":"web01",)json"
         R"json("net0":"virtio=BC:24:11:00:00:01,bridge=vmbr0","ostype":"l26","scsi0":"local-lvm:vm-100-disk-0,size=32G","smbios1":")json" +
         smbios1 + R"json(","vmgenid":"d9c1a2b3-4c5d-4e6f-8a7b-9c0d1e2f3a4b"}})json";
}

inline const char *version() { return R"json({"data":{"release":"9.0","repoid":"9f36c4b1ad5d8f6b","version":"9.0.3"}})json"; }

// A three-node cluster "prod", quorate, pve3 offline; the answering node is pve1.
inline const char *cluster_status_pve3_offline() {
  return R"json({"data":[
    {"id":"cluster","name":"prod","nodes":3,"quorate":1,"type":"cluster","version":7},
    {"id":"node/pve1","ip":"10.0.0.11","level":"","local":1,"name":"pve1","nodeid":1,"online":1,"type":"node"},
    {"id":"node/pve2","ip":"10.0.0.12","level":"","local":0,"name":"pve2","nodeid":2,"online":1,"type":"node"},
    {"id":"node/pve3","ip":"10.0.0.13","level":"","local":0,"name":"pve3","nodeid":3,"online":0,"type":"node"}
  ]})json";
}

inline const char *cluster_status_healthy() {
  return R"json({"data":[
    {"id":"cluster","name":"prod","nodes":3,"quorate":1,"type":"cluster","version":7},
    {"id":"node/pve1","ip":"10.0.0.11","level":"","local":1,"name":"pve1","nodeid":1,"online":1,"type":"node"},
    {"id":"node/pve2","ip":"10.0.0.12","level":"","local":0,"name":"pve2","nodeid":2,"online":1,"type":"node"},
    {"id":"node/pve3","ip":"10.0.0.13","level":"","local":0,"name":"pve3","nodeid":3,"online":1,"type":"node"}
  ]})json";
}

// The surviving node of a two-node cluster that lost its peer: no quorum.
inline const char *cluster_status_no_quorum() {
  return R"json({"data":[
    {"id":"cluster","name":"lab","nodes":2,"quorate":0,"type":"cluster","version":3},
    {"id":"node/pve-a","ip":"192.168.10.21","level":"","local":1,"name":"pve-a","nodeid":1,"online":1,"type":"node"},
    {"id":"node/pve-b","ip":"192.168.10.22","level":"","local":0,"name":"pve-b","nodeid":2,"online":0,"type":"node"}
  ]})json";
}

// A node that is not part of a cluster: no "cluster" entry at all.
inline const char *cluster_status_standalone() {
  return R"json({"data":[
    {"id":"node/pve","ip":"192.168.1.10","level":"","local":1,"name":"pve","nodeid":0,"online":1,"type":"node"}
  ]})json";
}

// Guests across the three nodes of "prod":
//   100 web01   qemu pve1 running, HA started, tags, pool
//   101 db01    qemu pve1 stopped
//   102 files   qemu pve1 running, locked for a backup
//   9000        qemu pve1 template
//   200 dns     lxc  pve2 running
//   201 mail    lxc  pve2 stopped, HA error
//   300 legacy  qemu pve3 unknown (its node is offline)
inline const char *cluster_resources_vm() {
  return R"json({"data":[
    {"cpu":0.2512,"disk":0,"diskread":5368709120,"diskwrite":2147483648,"hastate":"started","id":"qemu/100","maxcpu":4,"maxdisk":34359738368,
     "maxmem":8589934592,"mem":4294967296,"name":"web01","netin":123456789,"netout":987654321,"node":"pve1","pool":"production","status":"running",
     "tags":"prod;web","template":0,"type":"qemu","uptime":86400,"vmid":100},
    {"cpu":0,"disk":0,"diskread":0,"diskwrite":0,"id":"qemu/101","maxcpu":8,"maxdisk":107374182400,"maxmem":17179869184,"mem":0,"name":"db01",
     "netin":0,"netout":0,"node":"pve1","status":"stopped","template":0,"type":"qemu","uptime":0,"vmid":101},
    {"cpu":0.0312,"disk":0,"diskread":1024,"diskwrite":2048,"id":"qemu/102","lock":"backup","maxcpu":2,"maxdisk":53687091200,"maxmem":4294967296,
     "mem":1073741824,"name":"files","netin":10,"netout":20,"node":"pve1","status":"running","template":0,"type":"qemu","uptime":300,"vmid":102},
    {"cpu":0,"disk":0,"diskread":0,"diskwrite":0,"id":"qemu/9000","maxcpu":2,"maxdisk":10737418240,"maxmem":2147483648,"mem":0,
     "name":"debian-13-tmpl","netin":0,"netout":0,"node":"pve1","status":"stopped","template":1,"type":"qemu","uptime":0,"vmid":9000},
    {"cpu":0.0021,"disk":1073741824,"diskread":0,"diskwrite":0,"id":"lxc/200","maxcpu":2,"maxdisk":8589934592,"maxmem":2147483648,"mem":104857600,
     "name":"dns","netin":0,"netout":0,"node":"pve2","status":"running","template":0,"type":"lxc","uptime":3600,"vmid":200},
    {"cpu":0,"disk":0,"diskread":0,"diskwrite":0,"hastate":"error","id":"lxc/201","maxcpu":1,"maxdisk":8589934592,"maxmem":1073741824,"mem":0,
     "name":"mail","netin":0,"netout":0,"node":"pve2","status":"stopped","template":0,"type":"lxc","uptime":0,"vmid":201},
    {"id":"qemu/300","name":"legacy","node":"pve3","status":"unknown","type":"qemu","vmid":300}
  ]})json";
}

// The nodes of "prod" with pve3 offline:
//   pve1 online, 4% cpu of 16, 20 GiB of 64 GiB memory, root fs 12%
//   pve2 online, 59 GiB of 64 GiB memory (92%), root fs 30%
//   pve3 offline (the API keeps its maxcpu, nothing else is current)
inline const char *cluster_resources_node() {
  return R"json({"data":[
    {"cgroup-mode":2,"cpu":0.0412,"disk":12000000000,"id":"node/pve1","level":"","maxcpu":16,"maxdisk":100000000000,"maxmem":68719476736,
     "mem":21474836480,"node":"pve1","status":"online","type":"node","uptime":1209600},
    {"cgroup-mode":2,"cpu":0.3518,"disk":30000000000,"id":"node/pve2","level":"","maxcpu":16,"maxdisk":100000000000,"maxmem":68719476736,
     "mem":63350767616,"node":"pve2","status":"online","type":"node","uptime":86400},
    {"id":"node/pve3","maxcpu":8,"node":"pve3","status":"offline","type":"node"}
  ]})json";
}

// Storage of "prod" with pve3 offline, one entry per storage per node:
//   local      dir     node-local: pve1 20%, pve2 85%, pve3 unknown
//   local-lvm  lvmthin node-local: pve1 30%, pve2 92%, pve3 unknown
//   ceph-vm    rbd     shared: 40% (pve1, pve2), unknown on pve3
//   nfs-backup nfs     shared: 87.5% (pve1, pve2), unknown on pve3
inline const char *cluster_resources_storage() {
  return R"json({"data":[
    {"content":"images,rootdir","disk":4000000000000,"id":"storage/pve1/ceph-vm","maxdisk":10000000000000,"node":"pve1","plugintype":"rbd",
     "shared":1,"status":"available","storage":"ceph-vm","type":"storage"},
    {"content":"iso,vztmpl,backup","disk":20000000000,"id":"storage/pve1/local","maxdisk":100000000000,"node":"pve1","plugintype":"dir",
     "shared":0,"status":"available","storage":"local","type":"storage"},
    {"content":"images,rootdir","disk":300000000000,"id":"storage/pve1/local-lvm","maxdisk":1000000000000,"node":"pve1","plugintype":"lvmthin",
     "shared":0,"status":"available","storage":"local-lvm","type":"storage"},
    {"content":"backup","disk":7000000000000,"id":"storage/pve1/nfs-backup","maxdisk":8000000000000,"node":"pve1","plugintype":"nfs",
     "shared":1,"status":"available","storage":"nfs-backup","type":"storage"},
    {"content":"images,rootdir","disk":4000000000000,"id":"storage/pve2/ceph-vm","maxdisk":10000000000000,"node":"pve2","plugintype":"rbd",
     "shared":1,"status":"available","storage":"ceph-vm","type":"storage"},
    {"content":"iso,vztmpl,backup","disk":85000000000,"id":"storage/pve2/local","maxdisk":100000000000,"node":"pve2","plugintype":"dir",
     "shared":0,"status":"available","storage":"local","type":"storage"},
    {"content":"images,rootdir","disk":920000000000,"id":"storage/pve2/local-lvm","maxdisk":1000000000000,"node":"pve2","plugintype":"lvmthin",
     "shared":0,"status":"available","storage":"local-lvm","type":"storage"},
    {"content":"backup","disk":7000000000000,"id":"storage/pve2/nfs-backup","maxdisk":8000000000000,"node":"pve2","plugintype":"nfs",
     "shared":1,"status":"available","storage":"nfs-backup","type":"storage"},
    {"content":"images,rootdir","id":"storage/pve3/ceph-vm","node":"pve3","plugintype":"rbd","shared":1,"status":"unknown","storage":"ceph-vm",
     "type":"storage"},
    {"content":"iso,vztmpl,backup","id":"storage/pve3/local","node":"pve3","plugintype":"dir","shared":0,"status":"unknown","storage":"local",
     "type":"storage"},
    {"content":"images,rootdir","id":"storage/pve3/local-lvm","node":"pve3","plugintype":"lvmthin","shared":0,"status":"unknown",
     "storage":"local-lvm","type":"storage"},
    {"content":"backup","id":"storage/pve3/nfs-backup","node":"pve3","plugintype":"nfs","shared":1,"status":"unknown","storage":"nfs-backup",
     "type":"storage"}
  ]})json";
}

}  // namespace pve_payloads
