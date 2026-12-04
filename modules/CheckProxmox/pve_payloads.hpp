// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#pragma once

// Canned Proxmox VE API answers shared by the unit tests, written to the
// shape PVE 9 returns them in: every answer wrapped as {"data": ...}, flags
// as 0/1 integers, cpu as a fraction of the allocated vCPUs, sizes in bytes.
// The field names follow the API viewer (pve-docs api-viewer) for
// /version, /cluster/status and /cluster/resources; the values are made up.

namespace pve_payloads {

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

}  // namespace pve_payloads
