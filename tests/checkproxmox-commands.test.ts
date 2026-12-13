/**
 * Exercises the CheckProxmox module end-to-end against a fake Proxmox VE API:
 * an HTTPS listener in Node, signed by a throwaway CA, that requires the
 * configured API token (`Authorization: PVEAPIToken=<id>=<secret>`) and
 * serves canned /api2/json answers wrapped in {"data": ...}. That keeps the
 * suite deterministic on every CI runner with no Proxmox host.
 *
 * Most cases run a one-shot client query - `nscp client --module
 * CheckProxmox --boot --query <cmd> k=v ...` - which passes k=v as single
 * tokens, the same shape REST uses. Its output is the raw Nagios
 * "message|perfdata" line (the status word in it is the checks' own
 * top-syntax). Some cases go over the REST API of a long-lived `nscp test`,
 * which is where argument quoting differs from the CLI, and where the
 * `proxmox` fact set is read after a manual refresh. No CheckProxmox option
 * is a boolean, so there is no valued-boolean (`x=true`) case.
 */
import * as fs from "fs";
import * as https from "https";
import type { AddressInfo } from "net";
import type { IncomingMessage, ServerResponse } from "http";
import request from "supertest";

import {
  NscpInstance,
  REST_URL,
  WARNING,
  executeQuery,
  generateCertChain,
  messageOf,
  perfOf,
  setupQueryNscp,
} from "@fixtures/index";

jest.setTimeout(180_000);

const TOKEN_ID = "nscp@pve!monitoring";
const SECRET = "5f0c3a8e-9d1b-4c7e-a2f6-1b8d0e4c9a77";

// --- what the fake API serves (the shape PVE 9 answers in) -------------------

const VERSION = { release: "9.0", repoid: "9f36c4b1ad5d8f6b", version: "9.0.3" };

function nodeEntry(name: string, nodeid: number, online: number, local = 0) {
  return {
    id: `node/${name}`,
    ip: `10.0.0.${10 + nodeid}`,
    level: "",
    local,
    name,
    nodeid,
    online,
    type: "node",
  };
}

function clusterStatus(pve3Online: number, quorate = 1) {
  return [
    { id: "cluster", name: "prod", nodes: 3, quorate, type: "cluster", version: 7 },
    nodeEntry("pve1", 1, 1, 1),
    nodeEntry("pve2", 2, 1),
    nodeEntry("pve3", 3, pve3Online),
  ];
}

const GUESTS = [
  {
    cpu: 0.2512,
    disk: 0,
    hastate: "started",
    id: "qemu/100",
    maxcpu: 4,
    maxdisk: 34359738368,
    maxmem: 8589934592,
    mem: 4294967296,
    name: "web01",
    node: "pve1",
    pool: "production",
    status: "running",
    tags: "prod;web",
    template: 0,
    type: "qemu",
    uptime: 86400,
    vmid: 100,
  },
  {
    cpu: 0,
    disk: 0,
    id: "qemu/101",
    maxcpu: 8,
    maxdisk: 107374182400,
    maxmem: 17179869184,
    mem: 0,
    name: "db01",
    node: "pve1",
    status: "stopped",
    template: 0,
    type: "qemu",
    uptime: 0,
    vmid: 101,
  },
  {
    cpu: 0.0312,
    disk: 0,
    id: "qemu/102",
    lock: "backup",
    maxcpu: 2,
    maxdisk: 53687091200,
    maxmem: 4294967296,
    mem: 1073741824,
    name: "files",
    node: "pve1",
    status: "running",
    template: 0,
    type: "qemu",
    uptime: 300,
    vmid: 102,
  },
  {
    cpu: 0,
    id: "qemu/9000",
    maxcpu: 2,
    maxdisk: 10737418240,
    maxmem: 2147483648,
    mem: 0,
    name: "debian-13-tmpl",
    node: "pve1",
    status: "stopped",
    template: 1,
    type: "qemu",
    uptime: 0,
    vmid: 9000,
  },
  {
    cpu: 0.0021,
    disk: 1073741824,
    id: "lxc/200",
    maxcpu: 2,
    maxdisk: 8589934592,
    maxmem: 2147483648,
    mem: 104857600,
    name: "dns",
    node: "pve2",
    status: "running",
    template: 0,
    type: "lxc",
    uptime: 3600,
    vmid: 200,
  },
  {
    cpu: 0,
    disk: 0,
    hastate: "error",
    id: "lxc/201",
    maxcpu: 1,
    maxdisk: 8589934592,
    maxmem: 1073741824,
    mem: 0,
    name: "mail",
    node: "pve2",
    status: "stopped",
    template: 0,
    type: "lxc",
    uptime: 0,
    vmid: 201,
  },
  { id: "qemu/300", name: "legacy", node: "pve3", status: "unknown", type: "qemu", vmid: 300 },
];

// The `smbios1` of each VM's configuration (GET /nodes/{node}/qemu/{vmid}/config):
// the guest-to-VM join key. 101's was typed in upper case with other SMBIOS
// fields around it; the template and the guest on the offline node are never
// asked for theirs. Made-up values.
const SMBIOS1: Record<string, string> = {
  "pve1/100": "uuid=3f2b8c10-5d4e-4b6a-9c1d-2e3f4a5b6c7d",
  "pve1/101": "base64=1,manufacturer=UHJveG1veA==,uuid=8A1E0C55-77B2-4F3D-A6C1-0E9D8C7B6A51",
  "pve1/102": "uuid=c0ffee00-1234-4abc-8def-0123456789ab",
};

function vmConfig(node: string, vmid: string) {
  const guest = GUESTS.find((g) => String(g.vmid) === vmid && g.node === node);
  return {
    cores: guest?.maxcpu ?? 1,
    digest: "5b0c6e1f0d3a9b8c7d6e5f4a3b2c1d0e9f8a7b6c",
    memory: "2048",
    name: guest?.name,
    net0: "virtio=BC:24:11:00:00:01,bridge=vmbr0",
    ostype: "l26",
    smbios1: SMBIOS1[`${node}/${vmid}`],
    vmgenid: "d9c1a2b3-4c5d-4e6f-8a7b-9c0d1e2f3a4b",
  };
}

// pve1 is fine; pve2 is at 92% memory; pve3 follows `pve3Online`.
function nodeResources(pve3Online: number) {
  const online = (name: string, cpu: number, mem: number, disk: number, uptime: number) => ({
    cpu,
    disk,
    id: `node/${name}`,
    level: "",
    maxcpu: 16,
    maxdisk: 100000000000,
    maxmem: 68719476736,
    mem,
    node: name,
    status: "online",
    type: "node",
    uptime,
  });
  return [
    online("pve1", 0.0412, 21474836480, 12000000000, 1209600),
    online("pve2", 0.3518, 63350767616, 30000000000, 86400),
    pve3Online
      ? online("pve3", 0.01, 8589934592, 10000000000, 3600)
      : { id: "node/pve3", maxcpu: 8, node: "pve3", status: "offline", type: "node" },
  ];
}

// One entry per storage per node: `local` on each node (pve2's at 85%),
// `ceph-vm` shared by all three.
function storageResources(pve3Online: number) {
  const entry = (node: string, storage: string, shared: number, used: number, size: number) =>
    node === "pve3" && !pve3Online
      ? {
          id: `storage/${node}/${storage}`,
          node,
          shared,
          status: "unknown",
          storage,
          type: "storage",
        }
      : {
          content: shared ? "images,rootdir" : "iso,vztmpl,backup",
          disk: used,
          id: `storage/${node}/${storage}`,
          maxdisk: size,
          node,
          plugintype: shared ? "rbd" : "dir",
          shared,
          status: "available",
          storage,
          type: "storage",
        };
  const out = [];
  for (const node of ["pve1", "pve2", "pve3"]) {
    out.push(entry(node, "ceph-vm", 1, 4000000000000, 10000000000000));
    out.push(entry(node, "local", 0, node === "pve2" ? 85000000000 : 20000000000, 100000000000));
  }
  return out;
}

// --- the fake API ------------------------------------------------------------

interface FakePve {
  url: string;
  /** Every request seen: the path and the Authorization header. The metrics
   * walk's requests (its own User-Agent) are kept apart, in
   * `metricsRequests`: it runs in the background on its own interval, and
   * would otherwise land in whichever test happens to be running. */
  requests: { path: string; authorization: string | undefined }[];
  metricsRequests: string[];
  /** Flipped by a test. */
  state: { pve3Online: number; quorate: number; forbidStatus: boolean };
  close: () => Promise<void>;
}

function answer(res: ServerResponse, data: unknown): void {
  res.writeHead(200, { "Content-Type": "application/json;charset=UTF-8" });
  res.end(JSON.stringify({ data }));
}

// pveproxy puts the reason in the status line and answers {"data":null}.
function refuse(res: ServerResponse, code: number, reason: string): void {
  res.writeHead(code, reason, { "Content-Type": "application/json;charset=UTF-8" });
  res.end(JSON.stringify({ data: null }));
}

function startFakePve(cert: { keyPem: string; certPem: string }): Promise<FakePve> {
  const requests: FakePve["requests"] = [];
  const metricsRequests: string[] = [];
  const state = { pve3Online: 1, quorate: 1, forbidStatus: false };
  const handler = (req: IncomingMessage, res: ServerResponse) => {
    const url = new URL(req.url ?? "/", "https://localhost");
    if (req.headers["user-agent"] === "NSClient++ CheckProxmox metrics") {
      metricsRequests.push(url.pathname + url.search);
    } else {
      requests.push({ path: url.pathname + url.search, authorization: req.headers.authorization });
    }
    if (req.headers.authorization !== `PVEAPIToken=${TOKEN_ID}=${SECRET}`)
      return refuse(res, 401, "invalid token value!");
    switch (url.pathname) {
      case "/api2/json/version":
        return answer(res, VERSION);
      case "/api2/json/cluster/status":
        if (state.forbidStatus) return refuse(res, 403, "Permission check failed (/, Sys.Audit)");
        return answer(res, clusterStatus(state.pve3Online, state.quorate));
      case "/api2/json/cluster/resources":
        switch (url.searchParams.get("type")) {
          case "vm":
            return answer(res, GUESTS);
          case "node":
            return answer(res, nodeResources(state.pve3Online));
          case "storage":
            return answer(res, storageResources(state.pve3Online));
          default:
            return refuse(res, 400, "Parameter verification failed.");
        }
      default: {
        const config = url.pathname.match(/^\/api2\/json\/nodes\/([^/]+)\/qemu\/(\d+)\/config$/);
        if (config && SMBIOS1[`${config[1]}/${config[2]}`] !== undefined)
          return answer(res, vmConfig(config[1], config[2]));
        return refuse(res, 501, `Method 'GET ${url.pathname}' not implemented`);
      }
    }
  };
  return new Promise((resolve) => {
    const srv = https.createServer({ key: cert.keyPem, cert: cert.certPem }, handler);
    srv.listen(0, "127.0.0.1", () => {
      const port = (srv.address() as AddressInfo).port;
      resolve({
        url: `https://127.0.0.1:${port}`,
        requests,
        metricsRequests,
        state,
        close: () => new Promise<void>((r) => srv.close(() => r())),
      });
    });
  });
}

/**
 * A node that accepts the request and starts the answer, then stops: every
 * request gets a 200 declaring a 1000-byte body, of which `PARTIAL` (20
 * bytes, the start of a JSON document) is sent. `stall` then holds the
 * connection open without another byte; `truncate` drops it. `oversized`
 * instead answers in full, with a valid 2 MiB document.
 */
const PARTIAL = '{"data":{"release":"';

function startBrokenNode(
  cert: { keyPem: string; certPem: string },
  mode: "stall" | "truncate" | "oversized",
): Promise<{ url: string; hits: () => number; close: () => Promise<void> }> {
  let hits = 0;
  const sockets = new Set<import("net").Socket>();
  const srv = https.createServer({ key: cert.keyPem, cert: cert.certPem }, (_req, res) => {
    hits++;
    if (mode === "oversized") {
      const body = JSON.stringify({ data: "x".repeat(2 * 1024 * 1024) });
      res.writeHead(200, {
        "Content-Type": "application/json;charset=UTF-8",
        "Content-Length": String(body.length),
      });
      res.end(body);
      return;
    }
    res.writeHead(200, {
      "Content-Type": "application/json;charset=UTF-8",
      "Content-Length": "1000",
    });
    res.write(PARTIAL, () => {
      if (mode === "truncate") res.socket?.destroy();
    });
  });
  srv.on("secureConnection", (socket) => {
    sockets.add(socket);
    socket.on("close", () => sockets.delete(socket));
  });
  return new Promise((resolve) => {
    srv.listen(0, "127.0.0.1", () => {
      const port = (srv.address() as AddressInfo).port;
      resolve({
        url: `https://127.0.0.1:${port}`,
        hits: () => hits,
        close: () =>
          new Promise<void>((r) => {
            for (const socket of sockets) socket.destroy();
            srv.close(() => r());
          }),
      });
    });
  });
}

// --- the suite ----------------------------------------------------------------

describe("CheckProxmox commands", () => {
  let nscp: NscpInstance;
  let api: FakePve;
  let key: string;
  let caPath: string;
  let serverCert: { keyPem: string; certPem: string };

  /** Run a CheckProxmox query through the one-shot client and return its output. */
  async function query(
    command: string,
    args: string[] = [],
    instance: NscpInstance = nscp,
  ): Promise<{ out: string; exitCode: number }> {
    const r = await instance.run(
      ["client", "--module", "CheckProxmox", "--boot", "--query", command, ...args],
      { allowFailure: true },
    );
    return { out: r.all ?? `${r.stdout}\n${r.stderr}`, exitCode: r.exitCode ?? -1 };
  }

  /** A separate agent configured with `settings` under /settings/proxmox. */
  async function instanceWith(settings: Record<string, string>): Promise<NscpInstance> {
    const other = new NscpInstance();
    await other.configure({
      "/modules": { CheckProxmox: "enabled" },
      "/settings/proxmox": {
        url: api.url,
        "token id": TOKEN_ID,
        "token secret": SECRET,
        ca: caPath,
        ...settings,
      },
    });
    return other;
  }

  beforeAll(async () => {
    nscp = new NscpInstance();
    // A CA-signed server certificate with SAN DNS:localhost + IP:127.0.0.1,
    // so the default `verify mode = peer` (chain and host name) passes
    // against the CA - the way a node's pve-ssl.pem verifies against
    // /etc/pve/pve-root-ca.pem.
    const bundle = generateCertChain({
      outDir: nscp.scratch("pve_certs"),
      signed: { server: { commonName: "localhost", isServer: true } },
    });
    caPath = bundle.ca.certPath;
    serverCert = bundle.signed.server;
    api = await startFakePve(bundle.signed.server);
    key = await setupQueryNscp(nscp, "CheckProxmox", {
      "/settings/proxmox": {
        url: api.url,
        "token id": TOKEN_ID,
        "token secret": SECRET,
        ca: caPath,
        node: "*",
        // Off by default: nothing would walk the API for the metrics.
        metrics: "true",
      },
      "/settings/proxmox/facts": {
        proxmox: "true",
        "proxmox.vms": "true",
        "proxmox.containers": "true",
      },
      // The core asks every producer for metrics this often; the module's own
      // walk keeps its `metrics interval` (60s) and walks once at the start.
      "/settings/core": { "metrics interval": "1s" },
    });
  });

  afterAll(async () => {
    await nscp?.stop();
    await api?.close();
  });

  beforeEach(() => {
    api.requests.length = 0;
    api.state.pve3Online = 1;
    api.state.quorate = 1;
    api.state.forbidStatus = false;
  });

  it("check_proxmox reports the version and a quorate cluster with every node online", async () => {
    const { out, exitCode } = await query("check_proxmox");
    expect(out).toMatch(`Proxmox VE 9.0.3 at ${api.url}: cluster prod quorate, 3/3 nodes online`);
    expect(out).toMatch(/'prod nodes online'=3/);
    expect(exitCode).toBe(0);
    expect(api.requests.map((r) => r.path)).toEqual([
      "/api2/json/version",
      "/api2/json/cluster/status",
    ]);
    expect(api.requests.every((r) => r.authorization === `PVEAPIToken=${TOKEN_ID}=${SECRET}`)).toBe(
      true,
    );
  });

  it("check_proxmox warns about an offline node and goes critical without quorum", async () => {
    api.state.pve3Online = 0;
    const offline = await query("check_proxmox", [
      "detail-syntax=%(cluster_state): %(nodes_online)/%(nodes) online, offline: %(offline_nodes)",
    ]);
    expect(offline.out).toMatch(/cluster prod quorate: 2\/3 online, offline: pve3/);
    expect(offline.exitCode).toBe(1);

    api.state.quorate = 0;
    const lost = await query("check_proxmox");
    expect(lost.out).toMatch(/cluster prod NOT quorate, 2\/3 nodes online/);
    expect(lost.exitCode).toBe(2);
  });

  it("check_proxmox_vms flags HA errors and guests on an offline node, not stopped or locked guests", async () => {
    const { out, exitCode } = await query("check_proxmox_vms");
    expect(out).toMatch(/mail: stopped, legacy: unknown\|/);
    expect(out.split("|")[0]).not.toMatch(/db01|files|tmpl/);
    expect(exitCode).toBe(2);
    expect(api.requests.map((r) => r.path)).toEqual(["/api2/json/cluster/resources?type=vm"]);
  });

  it("check_proxmox_vms vm= finds guests by name or vmid and reports a missing one", async () => {
    const found = await query("check_proxmox_vms", ["vm=web01", "vm=200"]);
    expect(found.out).toMatch(/All 2 guest\(s\) are ok/);
    expect(found.exitCode).toBe(0);

    const missing = await query("check_proxmox_vms", ["vm=web01", "vm=ghost", "vm=db01"]);
    expect(missing.out).toMatch(/db01: stopped, ghost: missing/);
    expect(missing.exitCode).toBe(2);
  });

  it("check_proxmox_vms over REST takes a filter with spaces and quotes and exposes the keywords", async () => {
    const q = await executeQuery(key, "check_proxmox_vms", {
      filter: "type = 'qemu' and node = 'pve1' and template = 0",
      warning: "cpu > 20 or lock != ''",
      critical: "memory > 6G",
      "detail-syntax":
        "%(vm) %(vmid) %(state) cpu=%(cpu) mem=%(memory_pct)% lock=%(lock) ha=%(ha_state) tags=%(tags)",
    });
    expect(q.result).toBe(WARNING);
    expect(messageOf(q)).toBe(
      "WARNING: web01 100 running cpu=25.12 mem=50% lock= ha=started tags=prod;web, files 102 running cpu=3.12 mem=25% lock=backup ha= tags=",
    );
    expect(perfOf(q)["web01 cpu"]?.value).toBeCloseTo(25.12, 1);
    expect(perfOf(q)["web01 memory"]?.value).toBe(4294967296);
  });

  it("node= in the settings scopes the listing to that node", async () => {
    const pve2 = await instanceWith({ node: "pve2" });
    const { out, exitCode } = await query(
      "check_proxmox_vms",
      ["detail-syntax=%(vm)@%(node)"],
      pve2,
    );
    expect(out).toMatch(/: mail@pve2\|'dns cpu'/);
    expect(exitCode).toBe(2);

    const typo = await instanceWith({ node: "pve9" });
    const bad = await query("check_proxmox_vms", [], typo);
    expect(bad.out).toMatch(/'pve9' is not a node of this cluster \(nodes: pve1, pve2, pve3\)/);
    expect(bad.exitCode).toBe(3);
  });

  it("check_proxmox_nodes warns about memory and goes critical for an offline node", async () => {
    const busy = await query("check_proxmox_nodes");
    expect(busy.out).toMatch(/^WARNING: pve2: online, memory 92.1875%, root fs 30%\|/m);
    expect(busy.out).toMatch(/'pve1 memory'=21474836480B/);
    expect(busy.exitCode).toBe(1);
    expect(api.requests.map((r) => r.path)).toEqual(["/api2/json/cluster/resources?type=node"]);

    api.state.pve3Online = 0;
    const down = await query("check_proxmox_nodes", ["detail-syntax=%(node)=%(state)"]);
    expect(down.out).toMatch(/^CRITICAL: pve2=online, pve3=offline\|/m);
    expect(down.exitCode).toBe(2);
    // The offline node keeps its row, but nothing was measured on it: no perfdata.
    expect(down.out).toMatch(/'pve2 cpu'=35.18%/);
    expect(down.out).not.toMatch(/'pve3 /);
  });

  it("check_proxmox_nodes over REST exposes the keywords", async () => {
    const q = await executeQuery(key, "check_proxmox_nodes", {
      filter: "node = 'pve1'",
      warning: "uptime > 1d",
      "detail-syntax":
        "%(node) %(state) cpu=%(cpu) cpus=%(cpus) mem=%(memory_pct)% disk=%(disk_pct)% up=%(uptime)",
    });
    expect(q.result).toBe(WARNING);
    expect(messageOf(q)).toBe(
      "WARNING: pve1 online cpu=4.12 cpus=16 mem=31.25% disk=12% up=1209600",
    );
    expect(perfOf(q)["pve1 cpu"]?.value).toBeCloseTo(4.12, 1);
  });

  it("check_proxmox_storage shows a shared storage once and flags a full or unavailable one", async () => {
    const full = await query("check_proxmox_storage", ["detail-syntax=%(label) %(used_pct)%"]);
    expect(full.out).toMatch(/^WARNING: pve2\/local 85%\|/m);
    expect(full.out).toMatch(/'ceph-vm used'=4000000000000B/);
    expect(full.out).not.toMatch(/pve1\/ceph-vm|pve2\/ceph-vm/);
    expect(full.exitCode).toBe(1);
    expect(api.requests.map((r) => r.path)).toEqual(["/api2/json/cluster/resources?type=storage"]);

    api.state.pve3Online = 0;
    const down = await query("check_proxmox_storage", [
      "detail-syntax=%(label)=%(state) on %(node), unavailable on %(unavailable_on)",
    ]);
    expect(down.out).toMatch(
      /ceph-vm=unknown on pve1,pve2,pve3, unavailable on pve3, pve2\/local=available on pve2, unavailable on , pve3\/local=unknown on pve3, unavailable on pve3\|/,
    );
    expect(down.exitCode).toBe(1);
  });

  it("check_proxmox_storage over REST takes a filter with quotes and thresholds with units", async () => {
    const q = await executeQuery(key, "check_proxmox_storage", {
      filter: "shared = 0 and type = 'dir'",
      warning: "free < 50G",
      critical: "free < 10G",
      "detail-syntax": "%(label) free=%(free)",
    });
    expect(q.result).toBe(WARNING);
    expect(messageOf(q)).toBe("WARNING: pve2/local free=15000000000");
    expect(perfOf(q)["pve2/local used"]?.value).toBe(85000000000);
  });

  it("the proxmox fact set lists the cluster and its guests by the name the check gives them", async () => {
    // The startup round claims the set without reading it; a manual refresh
    // collects it.
    const response = await request(REST_URL)
      .post("/api/v2/facts/commands/refresh")
      .set("Authorization", `Bearer ${key}`)
      .trustLocalhost(true)
      .expect(200);
    const document = response.body;
    expect(document.enabled).toContain("proxmox");
    expect(document.errors?.proxmox).toBeUndefined();
    expect(JSON.stringify(document)).not.toContain(SECRET);
    expect(api.requests.map((r) => r.path)).toEqual([
      "/api2/json/version",
      "/api2/json/cluster/status",
      "/api2/json/cluster/resources?type=vm",
      // The join key: one config per VM that can run, read in the facts
      // round only - not the template, not the guest on the offline node,
      // never a container.
      "/api2/json/nodes/pve1/qemu/100/config?current=1",
      "/api2/json/nodes/pve1/qemu/101/config?current=1",
      "/api2/json/nodes/pve1/qemu/102/config?current=1",
    ]);

    const proxmox = document.facts.proxmox;
    expect(proxmox.version).toEqual("9.0.3");
    expect(proxmox.release).toEqual("9.0");
    expect(proxmox.cluster).toEqual("prod");
    expect(proxmox.clustered).toBe(true);
    expect(proxmox.nodes).toEqual(["pve1", "pve2", "pve3"]);

    const vms: Record<string, any>[] = proxmox.vms;
    const containers: Record<string, any>[] = proxmox.containers;
    expect(vms.map((v) => v.id).sort()).toEqual([
      "db01",
      "debian-13-tmpl",
      "files",
      "legacy",
      "web01",
    ]);
    expect(containers.map((c) => c.id).sort()).toEqual(["dns", "mail"]);
    const web = vms.find((v) => v.id === "web01");
    expect(web).toMatchObject({
      vmid: 100,
      node: "pve1",
      vcpus: 4,
      memory_bytes: 8589934592,
      template: false,
      tags: ["prod", "web"],
      pool: "production",
      ha_managed: true,
    });
    // The SMBIOS UUID, canonical (lower case), as the guest itself reads it.
    expect(vms.find((v) => v.id === "web01")?.smbios_uuid).toEqual(
      "3f2b8c10-5d4e-4b6a-9c1d-2e3f4a5b6c7d",
    );
    expect(vms.find((v) => v.id === "db01")?.smbios_uuid).toEqual(
      "8a1e0c55-77b2-4f3d-a6c1-0e9d8c7b6a51",
    );
    expect(vms.find((v) => v.id === "debian-13-tmpl")?.smbios_uuid).toBeUndefined();
    expect(vms.find((v) => v.id === "legacy")?.smbios_uuid).toBeUndefined();
    for (const container of containers) expect(container.smbios_uuid).toBeUndefined();

    // Inventory, not monitoring.
    for (const guest of [...vms, ...containers]) {
      expect(Object.keys(guest).filter((k) => /state|status|uptime|cpu$|lock/.test(k))).toEqual([]);
    }

    // The record id is what check_proxmox_vms calls `vm`.
    const check = await executeQuery(key, "check_proxmox_vms", {
      filter: "vmid > 0",
      warning: "none",
      critical: "none",
      "top-syntax": "${list}",
      "detail-syntax": "%(vm)",
    });
    expect(messageOf(check).split(", ").sort()).toEqual(
      [...vms, ...containers].map((g) => g.id).sort(),
    );
  });

  it("the discovery probes list the guests and the storage the token sees", async () => {
    const vms = await request(REST_URL)
      .post("/api/v2/discovery/proxmox.vms")
      .set("Authorization", `Bearer ${key}`)
      .trustLocalhost(true)
      .expect(200);
    expect(vms.body.module).toEqual("CheckProxmox");
    const guests: Record<string, any>[] = vms.body.records;
    expect(guests.map((g) => g.id)).toEqual([
      "web01",
      "db01",
      "files",
      "dns",
      "mail",
      "legacy",
      "debian-13-tmpl",
    ]);
    expect(guests.find((g) => g.id === "dns")).toEqual({
      id: "dns",
      vmid: 200,
      type: "lxc",
      node: "pve2",
      status: "running",
      template: false,
    });

    const storages = await request(REST_URL)
      .post("/api/v2/discovery/proxmox.storages")
      .set("Authorization", `Bearer ${key}`)
      .trustLocalhost(true)
      .expect(200);
    expect(storages.body.records.map((s: { id: string }) => s.id)).toEqual([
      "ceph-vm",
      "pve1/local",
      "pve2/local",
      "pve3/local",
    ]);
    expect(storages.body.records[0]).toMatchObject({
      storage: "ceph-vm",
      shared: true,
      node: "pve1,pve2,pve3",
    });
    expect(JSON.stringify([vms.body, storages.body])).not.toContain(SECRET);
  });

  it("publishes the cluster, nodes, guests and storage on /api/v2/openmetrics", async () => {
    const scrape = async (): Promise<string> => {
      const res = await request(REST_URL)
        .get("/api/v2/openmetrics")
        .set("Authorization", `Bearer ${key}`)
        .set("Accept", "application/openmetrics-text;version=1.0.0")
        .trustLocalhost(true)
        .buffer(true)
        .parse((r, callback) => {
          let data = "";
          r.on("data", (chunk: Buffer) => (data += chunk.toString()));
          r.on("end", () => callback(null, data));
        })
        .expect(200);
      return res.body as string;
    };
    // The first collection starts the walk; a later one publishes it.
    let text = "";
    for (const deadline = Date.now() + 60_000; Date.now() < deadline;) {
      text = await scrape();
      if (/^proxmox_up 1$/m.test(text)) break;
      await new Promise((r) => setTimeout(r, 500));
    }
    expect(text).toMatch(/^proxmox_up 1$/m);
    expect(text).toMatch(/^# UNIT proxmox_last_success_age_seconds seconds$/m);
    expect(text).toMatch(/^proxmox_cluster_quorate 1$/m);
    expect(text).toMatch(/^proxmox_cluster_nodes 3$/m);
    expect(text).toMatch(/^proxmox_cluster_guests\{type="lxc"\} 2$/m);
    expect(text).toMatch(
      /^proxmox_cluster_info\{version="9\.0\.3",release="9\.0",cluster="prod"\} 1$/m,
    );
    expect(text).toMatch(/^# TYPE proxmox_node_cpu_percent gauge$/m);
    expect(text).toMatch(/^proxmox_node_memory_total_bytes\{node="pve1"\} 68719476736$/m);
    // CPU is rounded to two decimals where it is computed, not 25.119999999999997.
    expect(text).toMatch(
      /^proxmox_guest_cpu_percent\{vmid="100",name="web01",node="pve1",type="qemu"\} 25\.12$/m,
    );
    // One family for every guest, told apart by labels; templates left out.
    expect(text).toMatch(
      /^proxmox_guest_memory_max_bytes\{vmid="100",name="web01",node="pve1",type="qemu"\} 8589934592$/m,
    );
    expect(text).toMatch(
      /^proxmox_guest_running\{vmid="200",name="dns",node="pve2",type="lxc"\} 1$/m,
    );
    expect(text).toMatch(
      /^proxmox_guest_info\{vmid="100",name="web01",node="pve1",type="qemu",state="running"\} 1$/m,
    );
    expect(text).not.toMatch(/vmid="9000"/);
    // A shared storage once, without a node; a node-local one per node.
    expect(text).toMatch(/^proxmox_storage_used_bytes\{storage="ceph-vm"\} 4000000000000$/m);
    expect(text).toMatch(/^proxmox_storage_available\{storage="local",node="pve2"\} 1$/m);
    expect(text).not.toContain(SECRET);
    // The walk is the five reads, in this order, with its own User-Agent -
    // and nothing else ever carries it. Compared by first appearance rather
    // than as the first five requests: a walk that is cut short and started
    // again repeats its opening reads, which is not what this asserts.
    expect([...new Set(api.metricsRequests)]).toEqual([
      "/api2/json/version",
      "/api2/json/cluster/status",
      "/api2/json/cluster/resources?type=node",
      "/api2/json/cluster/resources?type=vm",
      "/api2/json/cluster/resources?type=storage",
    ]);
  });

  it("a node that is down is skipped and the next url answers", async () => {
    const failover = await instanceWith({ url: `https://127.0.0.1:1, ${api.url}` });
    const { out, exitCode } = await query("check_proxmox", [], failover);
    expect(out).toMatch(`Proxmox VE 9.0.3 at ${api.url}: cluster prod quorate`);
    expect(exitCode).toBe(0);
  });

  it("every url down is UNKNOWN naming each one", async () => {
    const down = await instanceWith({ url: "https://127.0.0.1:1, https://127.0.0.1:2" });
    const { out, exitCode } = await query("check_proxmox", [], down);
    expect(out).toMatch(
      /Failed to connect to any Proxmox VE API endpoint \(2 tried\): https:\/\/127\.0\.0\.1:1: .*; https:\/\/127\.0\.0\.1:2: /,
    );
    expect(out).not.toContain(SECRET);
    expect(exitCode).toBe(3);
  });

  it("a rejected token is UNKNOWN, names the setting and never shows the secret", async () => {
    const wrong = await instanceWith({ "token secret": "00000000-wrong-secret-value" });
    const { out, exitCode } = await query("check_proxmox", [], wrong);
    expect(out).toMatch(
      /rejected the API token 'nscp@pve!monitoring' \(HTTP 401 invalid token value! for GET \/version\)/,
    );
    expect(out).toMatch(/check `token id` and `token secret` under \[\/settings\/proxmox\]/);
    expect(out).not.toContain("00000000-wrong-secret-value");
    expect(exitCode).toBe(3);
  });

  it("a missing privilege is UNKNOWN naming the role to grant", async () => {
    api.state.forbidStatus = true;
    const { out, exitCode } = await query("check_proxmox");
    expect(out).toMatch(
      /denied GET \/cluster\/status \(HTTP 403 Permission check failed \(\/, Sys\.Audit\)\): grant the API token 'nscp@pve!monitoring' read access/,
    );
    expect(out).not.toContain(SECRET);
    expect(exitCode).toBe(3);
  });

  // A node that stops halfway through an answer did not answer: the next url
  // is asked, and the partial body is never parsed as the node's answer.
  it("a node that stalls mid-answer is skipped and the next url answers", async () => {
    const stalled = await startBrokenNode(serverCert, "stall");
    try {
      const other = await instanceWith({ url: `${stalled.url}, ${api.url}`, timeout: "2" });
      const { out, exitCode } = await query("check_proxmox", [], other);
      expect(out).toMatch(`Proxmox VE 9.0.3 at ${api.url}: cluster prod quorate`);
      expect(exitCode).toBe(0);
      // /version went to the stalled node first; /cluster/status went straight
      // to the node that answered, not back to the one that stalled.
      expect(stalled.hits()).toBe(1);
    } finally {
      await stalled.close();
    }
  });

  it("a node that drops the connection mid-answer is skipped and the next url answers", async () => {
    const truncated = await startBrokenNode(serverCert, "truncate");
    try {
      const other = await instanceWith({ url: `${truncated.url}, ${api.url}` });
      const { out, exitCode } = await query("check_proxmox", [], other);
      expect(out).toMatch(`Proxmox VE 9.0.3 at ${api.url}: cluster prod quorate`);
      expect(exitCode).toBe(0);
      expect(truncated.hits()).toBe(1);
    } finally {
      await truncated.close();
    }
  });

  it("every url answering only in part is UNKNOWN saying how far each got", async () => {
    const stalled = await startBrokenNode(serverCert, "stall");
    const truncated = await startBrokenNode(serverCert, "truncate");
    try {
      const other = await instanceWith({ url: `${stalled.url}, ${truncated.url}`, timeout: "2" });
      const { out, exitCode } = await query("check_proxmox", [], other);
      expect(out).toContain("No Proxmox VE API endpoint (2 tried) answered in full: ");
      expect(out).toContain(
        `${stalled.url}: HTTP response read timed out after 2s, 20 of 1000 body bytes received`,
      );
      expect(out).toContain(
        `${truncated.url}: Incomplete HTTP response: the connection closed after 20 of 1000 body bytes`,
      );
      expect(out).not.toMatch(/parse|JSON/i);
      expect(out).not.toContain(SECRET);
      expect(exitCode).toBe(3);
    } finally {
      await stalled.close();
      await truncated.close();
    }
  });

  // An answer over the cap is the node's answer, too big to read: every node
  // would send the same, so it is not a reason to ask the next one, and the
  // message names the setting to raise.
  it("an answer over max response size is UNKNOWN naming the setting, without failing over", async () => {
    const big = await startBrokenNode(serverCert, "oversized");
    try {
      const other = await instanceWith({ url: `${big.url}, ${api.url}`, "max response size": "1" });
      const { out, exitCode } = await query("check_proxmox", [], other);
      expect(out).toContain(
        `The answer of the Proxmox VE API at '${big.url}' to GET /version is larger than \`max response size\` under [/settings/proxmox] (1 MB)`,
      );
      expect(out).toMatch(/raise it, or set 0 to remove the cap/);
      expect(out).not.toMatch(/Failed to connect/);
      expect(exitCode).toBe(3);
      expect(big.hits()).toBe(1);
      expect(api.requests).toEqual([]);
    } finally {
      await big.close();
    }
  });

  it("an untrusted server certificate is refused before the token is sent", async () => {
    const other = new NscpInstance();
    const otherBundle = generateCertChain({
      outDir: other.scratch("other_certs"),
      caCommonName: "some-other-ca",
      signed: { client: { commonName: "unused" } },
    });
    await other.configure({
      "/modules": { CheckProxmox: "enabled" },
      "/settings/proxmox": {
        url: api.url,
        "token id": TOKEN_ID,
        "token secret": SECRET,
        ca: otherBundle.ca.certPath,
      },
    });
    const { out, exitCode } = await query("check_proxmox", [], other);
    expect(out).toMatch(/Failed to connect to the Proxmox VE API at 'https:\/\/127\.0\.0\.1:\d+'/);
    expect(out).toMatch(
      /the certificate must be signed by a CA in `ca` under \[\/settings\/proxmox\] and carry the host name in `url`/,
    );
    expect(out).toContain("/etc/pve/pve-root-ca.pem");
    expect(out).toContain("/etc/ssl/certs/ca-certificates.crt");
    // The hint says what to check, not what is configured.
    expect(out).not.toContain(otherBundle.ca.certPath);
    expect(out).not.toContain(SECRET);
    expect(exitCode).toBe(3);
    expect(api.requests).toHaveLength(0);
  });

  // An explicitly empty `ca` loads no CA at all, so nothing verifies - not
  // even the certificate the default bundle would have. The hint says so.
  it("an empty ca trusts nothing, and the message says so", async () => {
    const other = await instanceWith({});
    // `nscp settings --set ""` writes no key at all (the default would then
    // apply), so the empty value goes into the ini by hand.
    const ini = fs.readFileSync(other.settingsFile, "utf8");
    const emptied = ini.replace(/^ca\s*=.*$/m, "ca =");
    expect(emptied).not.toBe(ini);
    fs.writeFileSync(other.settingsFile, emptied);
    const { out, exitCode } = await query("check_proxmox", [], other);
    expect(out).toMatch(/certificate verify failed/);
    expect(out).toContain(
      "`ca` under [/settings/proxmox] is set empty, which trusts no certificate: point it at the cluster CA (/etc/pve/pve-root-ca.pem on any node)",
    );
    expect(out).toContain("or remove the key to use the system CA bundle");
    expect(out).not.toContain(SECRET);
    expect(exitCode).toBe(3);
    expect(api.requests).toHaveLength(0);
  });

  it("plain http and a missing token are refused before anything is contacted", async () => {
    const http = await instanceWith({ url: api.url.replace("https://", "http://") });
    const plain = await query("check_proxmox", [], http);
    expect(plain.out).toMatch(/Invalid `url` under \[\/settings\/proxmox\]: .* is not https/);
    expect(plain.exitCode).toBe(3);

    const none = new NscpInstance();
    await none.configure({ "/modules": { CheckProxmox: "enabled" } });
    const empty = await query("check_proxmox_vms", [], none);
    expect(empty.out).toMatch(/No API token configured for Proxmox VE: set `token id`/);
    expect(empty.exitCode).toBe(3);
    expect(api.requests).toHaveLength(0);
  });

  it("a check request cannot point the agent at another server", async () => {
    for (const command of [
      "check_proxmox",
      "check_proxmox_vms",
      "check_proxmox_nodes",
      "check_proxmox_storage",
    ]) {
      for (const arg of ["url=https://evil.example.com", "host=evil.example.com", "token=x"]) {
        const { out, exitCode } = await query(command, [arg]);
        expect(out).toMatch(/unrecognised option|unknown option|Unknown option/i);
        expect(exitCode).toBe(3);
      }
    }
    expect(api.requests).toHaveLength(0);
  });
});
