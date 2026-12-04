/**
 * CheckProxmox against a real Proxmox VE node or cluster (written for PVE 9).
 * Skipped unless NSCP_PROXMOX_URL, NSCP_PROXMOX_TOKEN_ID and a secret are set.
 * Everything deterministic - thresholds, failover, the 403 and certificate
 * errors, a check refusing url=/host=/token= - is covered against the fake
 * API in checkproxmox-commands.test.ts; this suite only answers "does the
 * module read a real API the way the fake one says it does". Its assertions
 * are "shape + healthy": the cluster is whatever it is, so a check may well
 * be WARNING or CRITICAL, but it must never be UNKNOWN (that is an API,
 * TLS or parsing failure) and its rows must be in the documented form.
 *
 * ---------------------------------------------------------------------------
 * 1. Once, on any node of the cluster (as root): a read-only user and token
 * ---------------------------------------------------------------------------
 *
 *   pveum user add nscp@pve --comment "NSClient++ monitoring"
 *   pveum acl modify / --users nscp@pve --roles PVEAuditor
 *   # --privsep 0: the token has exactly the user's permissions. The secret is
 *   # printed once, as the `value` field; keep it in a file only you can read.
 *   (umask 077; pveum user token add nscp@pve monitoring --privsep 0 \
 *      --output-format json | python3 -c 'import json,sys; print(json.load(sys.stdin)["value"])' \
 *      > /root/nscp-pve-token)
 *
 * With privilege separation instead (--privsep 1) the token needs the role
 * itself: pveum acl modify / --tokens 'nscp@pve!monitoring' --roles PVEAuditor
 * Copy /root/nscp-pve-token to the machine that runs the suite (scp, then
 * chmod 600). To start over: pveum user token remove nscp@pve monitoring
 *
 * ---------------------------------------------------------------------------
 * 2. The cluster CA (the node certificates are signed by it, not by a public CA)
 * ---------------------------------------------------------------------------
 *
 *   scp root@<node>:/etc/pve/pve-root-ca.pem ~/pve-root-ca.pem
 *
 * The url's host name must be in the node certificate (pve-ssl.pem): the node
 * name, its FQDN or an address the cluster knows. Without the CA, set
 * NSCP_PROXMOX_VERIFY=none (lab only: the agent then logs a warning).
 *
 * ---------------------------------------------------------------------------
 * 3. Run the suite (from tests/, against a build tree or an installed nscp)
 * ---------------------------------------------------------------------------
 *
 *   NSCP_PROXMOX_URL=https://pve1.lab.example:8006 \
 *   NSCP_PROXMOX_TOKEN_ID='nscp@pve!monitoring' \
 *   NSCP_PROXMOX_TOKEN_FILE=$HOME/nscp-pve-token \
 *   NSCP_PROXMOX_CA=$HOME/pve-root-ca.pem \
 *   NSCP_SKIP_DOCKER=1 NSCP_BIN=<build>/nscp npx jest --runInBand checkproxmox-live
 *
 *   NSCP_PROXMOX_URL         one url, or several separated by commas (failover)
 *   NSCP_PROXMOX_TOKEN_ID    user@realm!tokenid
 *   NSCP_PROXMOX_TOKEN_FILE  a file holding the secret (preferred), or
 *   NSCP_PROXMOX_TOKEN_SECRET  the secret itself
 *   NSCP_PROXMOX_CA          optional: the cluster CA (pve-root-ca.pem)
 *   NSCP_PROXMOX_VERIFY      optional: `none` for a lab without the CA
 *   NSCP_PROXMOX_NODE        optional: the `node` setting (scope); default: every node
 *
 * The secret never appears in the test output: the module redacts it, and
 * every "is the secret absent" assertion compares a boolean so a failure
 * cannot print it either. (The throwaway nsclient.ini under the test's work
 * directory does hold `token secret` when NSCP_PROXMOX_TOKEN_SECRET is used;
 * NSCP_PROXMOX_TOKEN_FILE avoids that.)
 *
 * The raw API answers behind these checks are captured, redacted, by
 * modules/CheckProxmox/fixtures/capture.py with the same environment
 * variables: run it too and send its output back with the test result. It
 * also checks every field the module reads against the real answers, and
 * records the 401 wording and the certificate's names.
 *
 * ---------------------------------------------------------------------------
 * 4. On the node itself (what neither this suite nor the capture can see)
 * ---------------------------------------------------------------------------
 *
 *   systemctl is-active pveproxy pvedaemon pve-cluster   # discovery's evidence
 *   dpkg -l pve-manager                                   # ditto (package rule)
 *   ls -l /etc/pve/pve-root-ca.pem                        # the CA `ca` points at
 *   sudo -u nsclient cat /etc/pve/pve-root-ca.pem >/dev/null && echo readable
 *   pveum role list --output-format json | python3 -c \
 *     'import json,sys; print([r for r in json.load(sys.stdin) if r["roleid"]=="PVEAuditor"])'
 *   apt install ./NSCP-<version>-debian-trixie-amd64.deb
 *   nscp discovery --suggest      # expect CheckProxmox, with its evidence
 *
 * Report which of the three services are active, whether pve-manager is
 * installed, whether the `nsclient` account can read the CA (/etc/pve is a
 * FUSE file system with its own permissions), the PVEAuditor privileges
 * (Sys.Audit, VM.Audit and Datastore.Audit are the ones the module relies
 * on), and what `nscp discovery --suggest` printed.
 */
import * as fs from "fs";
import request from "supertest";

import { NscpInstance, REST_URL, setupQueryNscp } from "@fixtures/index";

jest.setTimeout(180_000);

const URL_SETTING = process.env.NSCP_PROXMOX_URL ?? "";
const TOKEN_ID = process.env.NSCP_PROXMOX_TOKEN_ID ?? "";
const TOKEN_FILE = process.env.NSCP_PROXMOX_TOKEN_FILE ?? "";
const TOKEN_SECRET = process.env.NSCP_PROXMOX_TOKEN_SECRET ?? "";
const CA = process.env.NSCP_PROXMOX_CA ?? "";
const VERIFY = process.env.NSCP_PROXMOX_VERIFY ?? "";
const NODE = process.env.NSCP_PROXMOX_NODE ?? "";

/** The secret, to assert it never shows (read once; never printed). */
function secret(): string {
  if (TOKEN_FILE !== "") return fs.readFileSync(TOKEN_FILE, "utf8").trim();
  return TOKEN_SECRET;
}

const canRun =
  URL_SETTING !== "" &&
  TOKEN_ID !== "" &&
  (TOKEN_SECRET !== "" || (TOKEN_FILE !== "" && fs.existsSync(TOKEN_FILE)));
const maybeDescribe = canRun ? describe : describe.skip;

const UNKNOWN = 3;

/** /settings/proxmox for the configured lab, with `overrides` on top. */
function proxmoxSettings(overrides: Record<string, string> = {}): Record<string, string> {
  const s: Record<string, string> = { url: URL_SETTING, "token id": TOKEN_ID };
  if (TOKEN_FILE !== "") s["token file"] = TOKEN_FILE;
  else s["token secret"] = TOKEN_SECRET;
  if (CA !== "") s.ca = CA;
  if (VERIFY !== "") s["verify mode"] = VERIFY;
  if (NODE !== "") s.node = NODE;
  return { ...s, ...overrides };
}

/** The text between `[[` and `]]`, split on ", " (PVE names hold neither). */
function listOf(out: string): string[] {
  const m = out.match(/\[\[(.*?)\]\]/);
  if (!m) throw new Error(`no [[...]] list in the output: ${out}`);
  return m[1] === "" ? [] : m[1].split(", ");
}

interface GuestRow {
  vm: string;
  vmid: number;
  type: string;
}

/**
 * The JSON document `nscp discovery --run <probe> --json` printed. The
 * console log shares stdout with it, so a warning logged while the module
 * loads (`verify mode = none` logs one) comes first: take the JSON line.
 */
function probeJson<T>(stdout: string): T {
  const line = stdout.split(/\r?\n/).find((l) => l.startsWith("{"));
  if (line === undefined) throw new Error("no JSON document on stdout");
  return JSON.parse(line) as T;
}

/**
 * The record ids facts and the discovery probe give `rows`, by the rule of
 * pve_facts::record_ids(): the guest's name as check_proxmox_vms prints it
 * (`vm`), with " (<vmid>)" appended to every guest whose name is shared
 * within the list; a plain id that still collides with a suffixed one (a
 * guest literally named "db01 (101)") takes its own VMID too, until every id
 * is unique.
 */
function recordIds(rows: GuestRow[]): string[] {
  const seen = new Map<string, number>();
  for (const r of rows) seen.set(r.vm, (seen.get(r.vm) ?? 0) + 1);
  const suffixed = rows.map((r) => (seen.get(r.vm) ?? 0) > 1);
  const ids = rows.map((r, i) => (suffixed[i] ? `${r.vm} (${r.vmid})` : r.vm));
  for (let changed = true; changed;) {
    changed = false;
    const count = new Map<string, number>();
    for (const id of ids) count.set(id, (count.get(id) ?? 0) + 1);
    ids.forEach((id, i) => {
      if (suffixed[i] || (count.get(id) ?? 0) < 2) return;
      ids[i] = `${id} (${rows[i].vmid})`;
      suffixed[i] = true;
      changed = true;
    });
  }
  return ids;
}

maybeDescribe("CheckProxmox against a live Proxmox VE API", () => {
  let nscp: NscpInstance;

  async function query(
    command: string,
    args: string[] = [],
    instance: NscpInstance = nscp,
  ): Promise<{ out: string; exitCode: number }> {
    const r = await instance.run(
      ["client", "--module", "CheckProxmox", "--boot", "--query", command, ...args],
      { allowFailure: true, timeout: 90_000 },
    );
    return { out: r.all ?? `${r.stdout}\n${r.stderr}`, exitCode: r.exitCode ?? -1 };
  }

  /** Every guest in scope, templates included, as check_proxmox_vms sees it. */
  async function guestRows(): Promise<GuestRow[]> {
    const { out, exitCode } = await query("check_proxmox_vms", [
      "filter=vmid > 0",
      "warning=none",
      "critical=none",
      "top-syntax=[[${list}]]",
      "ok-syntax=[[${list}]]",
      "empty-syntax=[[]]",
      "empty-state=ok",
      "detail-syntax=%(vm)#%(vmid)#%(type)",
    ]);
    expect(exitCode).toBe(0);
    return listOf(out).map((entry) => {
      const [vm, vmid, type] = entry.split("#");
      return { vm, vmid: Number(vmid), type };
    });
  }

  beforeAll(async () => {
    nscp = new NscpInstance();
    await nscp.configure({
      "/modules": { CheckProxmox: "enabled" },
      "/settings/proxmox": proxmoxSettings(),
    });
  });

  it("check_proxmox reaches the API and reports the version, quorum and nodes", async () => {
    const { out, exitCode } = await query("check_proxmox");
    expect(out).toMatch(
      /Proxmox VE \d+\.\d+(\.\d+)? at https:\/\/\S+: (cluster \S+ (quorate|NOT quorate)|standalone node \S+), \d+\/\d+ nodes online/,
    );
    expect(out.includes(secret())).toBe(false);
    expect(exitCode).not.toBe(UNKNOWN);
  });

  it("check_proxmox_nodes lists every node with a state, CPUs and memory", async () => {
    const { out, exitCode } = await query("check_proxmox_nodes", [
      "top-syntax=[[${list}]]",
      "ok-syntax=[[${list}]]",
      "detail-syntax=%(node)=%(state)/%(cpus)/%(memory_max)",
    ]);
    const rows = listOf(out);
    expect(rows.length).toBeGreaterThan(0);
    for (const row of rows) expect(row).toMatch(/^\S+=(online|offline|unknown)\/\d+\/\d+$/);
    // At least the node that answered is online, with real numbers.
    expect(rows.some((r) => /=online\/[1-9]\d*\/[1-9]\d*$/.test(r))).toBe(true);
    expect(out).toMatch(/'\S+ memory'=\d+B/);
    expect(exitCode).not.toBe(UNKNOWN);
  });

  it("check_proxmox_storage lists the storage with a state, a type and a fill level", async () => {
    const { out, exitCode } = await query("check_proxmox_storage", [
      "top-syntax=[[${list}]]",
      "ok-syntax=[[${list}]]",
      "detail-syntax=%(label)=%(state)/%(type)/%(used_pct)",
    ]);
    const rows = listOf(out);
    expect(rows.length).toBeGreaterThan(0);
    for (const row of rows) expect(row).toMatch(/^\S+=\S+\/\S+\/[\d.]+$/);
    // Every node has `local` (or something) available.
    expect(rows.some((r) => /=available\/\S+\/[\d.]+$/.test(r))).toBe(true);
    expect(exitCode).not.toBe(UNKNOWN);
  });

  it("check_proxmox_vms lists the guests with a type and a state", async () => {
    const { out, exitCode } = await query("check_proxmox_vms", [
      "warning=none",
      "critical=none",
      "top-syntax=[[${list}]]",
      "ok-syntax=[[${list}]]",
      "empty-syntax=[[]]",
      "empty-state=ok",
      "detail-syntax=%(vm)#%(vmid)#%(type)#%(state)",
    ]);
    for (const row of listOf(out)) {
      expect(row).toMatch(/^[^#]+#\d+#(qemu|lxc)#(running|stopped|paused|unknown|\S+)$/);
    }
    expect(exitCode).toBe(0);

    // The default thresholds: whatever the guests are doing, a real status.
    const defaults = await query("check_proxmox_vms");
    expect(defaults.exitCode).not.toBe(UNKNOWN);
  });

  it("check_proxmox_vms vm= reports a guest that does not exist as missing", async () => {
    const { out, exitCode } = await query("check_proxmox_vms", ["vm=nscp-live-no-such-guest"]);
    expect(out).toMatch(/nscp-live-no-such-guest: missing/);
    expect(exitCode).toBe(2);
  });

  it("a wrong secret is the documented 401 UNKNOWN, without either secret in it", async () => {
    const wrongSecret = "00000000-0000-0000-0000-000000000000";
    const wrong = new NscpInstance();
    const settings = proxmoxSettings({ "token secret": wrongSecret });
    delete settings["token file"];
    await wrong.configure({
      "/modules": { CheckProxmox: "enabled" },
      "/settings/proxmox": settings,
    });
    const { out, exitCode } = await query("check_proxmox", [], wrong);
    const id = TOKEN_ID.replace(/[.*+?^${}()|[\]\\]/g, "\\$&");
    expect(out).toMatch(
      new RegExp(`rejected the API token '${id}' \\(HTTP 401\\b.* for GET /version\\)`),
    );
    expect(out).toMatch(/check `token id` and `token secret` under \[\/settings\/proxmox\]/);
    expect(out.includes(wrongSecret)).toBe(false);
    expect(out.includes(secret())).toBe(false);
    expect(exitCode).toBe(UNKNOWN);
  });

  it("the proxmox.vms probe names the guests the way check_proxmox_vms does", async () => {
    const rows = await guestRows();
    const r = await nscp.run(["discovery", "--run", "proxmox.vms", "--json"], {
      allowFailure: true,
      timeout: 90_000,
    });
    expect(r.stderr).toBe("");
    expect(r.exitCode).toBe(0);
    expect(r.stdout.includes(secret())).toBe(false);
    const body = probeJson<{
      module: string;
      records: { id: string; vmid: number; type: string }[];
    }>(r.stdout);
    expect(body.module).toBe("CheckProxmox");
    expect(body.records.map((g) => g.id).sort()).toEqual(recordIds(rows).sort());
    for (const g of body.records) expect(["qemu", "lxc"]).toContain(g.type);
  });

  it("the proxmox.storages probe names the storage the way check_proxmox_storage does", async () => {
    const { out } = await query("check_proxmox_storage", [
      "warning=none",
      "critical=none",
      "top-syntax=[[${list}]]",
      "ok-syntax=[[${list}]]",
      "empty-syntax=[[]]",
      "empty-state=ok",
      "detail-syntax=%(label)",
    ]);
    const labels = listOf(out);
    const r = await nscp.run(["discovery", "--run", "proxmox.storages", "--json"], {
      allowFailure: true,
      timeout: 90_000,
    });
    expect(r.stderr).toBe("");
    expect(r.exitCode).toBe(0);
    expect(r.stdout.includes(secret())).toBe(false);
    const body = probeJson<{ records: { id: string }[] }>(r.stdout);
    expect(body.records.map((s) => s.id).sort()).toEqual([...labels].sort());
  });

  describe("facts (over REST)", () => {
    let agent: NscpInstance;
    let key: string;

    beforeAll(async () => {
      agent = new NscpInstance();
      key = await setupQueryNscp(agent, "CheckProxmox", {
        "/settings/proxmox": proxmoxSettings(),
        "/settings/proxmox/facts": {
          proxmox: "true",
          "proxmox.vms": "true",
          "proxmox.containers": "true",
        },
      });
    });

    afterAll(async () => {
      await agent?.stop();
    });

    it("the proxmox fact sets name the guests the way check_proxmox_vms does", async () => {
      const response = await request(REST_URL)
        .post("/api/v2/facts/commands/refresh")
        .set("Authorization", `Bearer ${key}`)
        .trustLocalhost(true)
        .expect(200);
      const document = response.body;
      expect(JSON.stringify(document).includes(secret())).toBe(false);
      expect(document.errors?.proxmox).toBeUndefined();
      const proxmox = document.facts.proxmox;
      expect(proxmox.version).toMatch(/^\d+\.\d+/);
      expect(Array.isArray(proxmox.nodes)).toBe(true);

      const rows = await guestRows();
      const ids = (list: { id: string }[] | undefined) => (list ?? []).map((g) => g.id).sort();
      // Two lists, so two id spaces: a VM and a container may share a name.
      expect(ids(proxmox.vms)).toEqual(recordIds(rows.filter((g) => g.type === "qemu")).sort());
      expect(ids(proxmox.containers)).toEqual(
        recordIds(rows.filter((g) => g.type === "lxc")).sort(),
      );
    });
  });
});
