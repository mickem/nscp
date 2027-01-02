/**
 * REST host-facts scenarios: /api/v2/facts serves the inventory the core
 * collects from its producers.
 *
 * Distinct from rest-tags.test.ts next door, and the split is the point. A tag
 * is a flat value a fleet selector matches whole and is always published; a
 * fact set is a document and is collected only once an operator enables it in
 * the module that produces it. CheckSystem is the producer here, with `os` and
 * `hardware` turned on.
 */
import * as fs from "fs";
import * as os from "os";
import request from "supertest";
import {
  NscpInstance,
  REST_URL,
  hasModule,
  onWindows,
  onDarwin,
  describeWithModules,
} from "@fixtures/index";

jest.setTimeout(900_000);

/**
 * The facts document once the startup round has claimed `sets`. The round runs
 * on the boot thread after the modules (and the web server) have started, so
 * a read the moment the port opens can land before it; poll rather than race.
 */
async function documentClaiming(
  key: string | undefined,
  sets: string | string[],
): Promise<Record<string, any>> {
  const wanted = Array.isArray(sets) ? sets : [sets];
  const deadline = Date.now() + 60_000;
  for (;;) {
    const response = await request(REST_URL)
      .get("/api/v2/facts")
      .set("Authorization", `Bearer ${key}`)
      .trustLocalhost(true)
      .expect(200);
    const claimed = wanted.every((set) => response.body.enabled.includes(set));
    if (claimed || Date.now() > deadline) return response.body;
    await new Promise((resolve) => setTimeout(resolve, 250));
  }
}
const factsSection = `/settings/system/${onWindows ? "windows" : "unix"}/facts`;

// Skipped where the build has neither producer (macOS, until they are ported).
describeWithModules("CheckSystem", "CheckDisk")("REST facts", () => {
  let nscp: NscpInstance;
  let key: string | undefined = undefined;

  beforeAll(async () => {
    nscp = new NscpInstance();
    await nscp.configure({
      "/modules": {
        WEBServer: "enabled",
        CheckSystem: "enabled",
        CheckDisk: "enabled",
        // Windows only: the module does not exist elsewhere.
        ...(onWindows ? { CheckHyperV: "enabled" } : {}),
      },
      "/settings/default": {
        "allowed hosts": "127.0.0.1,::1",
      },
      "/settings/WEB/server/users/admin": {
        role: "full",
        password: "default-password",
      },
      [factsSection]: {
        os: "true",
        hardware: "true",
        "network.interfaces": "true",
        "software.installed": "true",
      },
      "/settings/disk/facts": {
        "storage.volumes": "true",
      },
      ...(onWindows ? { "/settings/hyperv/facts": { "hyperv.vms": "true" } } : {}),
      "/settings/facts": {
        agent: "true",
      },
    });
    nscp.start();
    await nscp.waitForPort(8443, { timeoutMs: 30_000 });
    await request(REST_URL)
      .get("/api/v2/login")
      .auth("admin", "default-password")
      .trustLocalhost(true)
      .expect(200)
      .then((response) => {
        key = response.body.key;
      });
  });

  afterAll(async () => {
    await nscp?.stop();
  });

  it("requires authentication", async () => {
    await request(REST_URL).get("/api/v2/facts").trustLocalhost(true).expect(403);
  });

  it("is listed in the v2 endpoint index", async () => {
    await request(REST_URL)
      .get("/api/v2")
      .set("Authorization", `Bearer ${key}`)
      .trustLocalhost(true)
      .expect(200)
      .then((response) => {
        expect(response.body.facts_url).toMatch(/\/api\/v2\/facts$/);
      });
  });

  it("serves the sets its producers were configured to produce", async () => {
    const expected = [
      "agent",
      "hardware",
      ...(onWindows ? ["hyperv"] : []),
      "network",
      "os",
      "software",
      "storage",
    ].sort();
    // Read once every set is claimed: a slow runner (the x86 Windows jobs)
    // answered the first request with only the core's and CheckDisk's sets.
    const response = { body: await documentClaiming(key, expected) };
    expect(response.body.enabled.sort()).toEqual(expected);
    // `software` is allowed one: a host with more packages than the set
    // ships reports the truncation here, which the software test below
    // checks in full. `hyperv` is allowed one too: it is claimed on the
    // startup round and collected from the next one on, which the Hyper-V
    // test below checks in full.
    expect(
      Object.keys(response.body.errors).filter((id) => id !== "software" && id !== "hyperv"),
    ).toEqual([]);
    expect(response.body.found).toBe(true);
    expect(response.body.revision).toBeGreaterThan(0);
    // ISO 8601 UTC, as the document rules require.
    expect(response.body.collected).toMatch(/^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}Z$/);
    // Per set, when its values were actually read off the machine.
    // CheckSystem caches, so this is what says how old the numbers are -
    // `collected` only says when the core last asked.
    // The core's own `agent` set carries none: it is built on the round,
    // so the round's `collected` time is when it was read.
    expect(
      Object.keys(response.body.gathered)
        .filter((id) => id !== "hyperv")
        .sort(),
    ).toEqual(["hardware", "network", "os", "software", "storage"]);
    expect(response.body.gathered.os).toMatch(/^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}Z$/);

    expect(response.body.facts.os.family).toEqual(
      onWindows ? "windows" : onDarwin ? "darwin" : "linux",
    );
    expect(response.body.facts.os.name).toBeTruthy();
    expect(response.body.facts.os.version).toBeTruthy();
    expect(response.body.facts.os.arch).toMatch(/^[a-z0-9_]+$/);
    if (onWindows) {
      // A CI runner may be joined or not; either way it is one of the three,
      // and a workgroup or domain member names what it joined (#1672).
      expect(["domain", "workgroup", "standalone"]).toContain(response.body.facts.os.join);
      if (response.body.facts.os.join !== "standalone") {
        expect(response.body.facts.os.join_name).toBeTruthy();
      }
    } else {
      // The join is a Windows notion; elsewhere it is absent, not "standalone".
      expect(response.body.facts.os.join).toBeUndefined();
      expect(response.body.facts.os.join_name).toBeUndefined();
    }
    // The zone's names and the offset of its standard time.
    const zone = response.body.facts.os.timezone;
    expect(zone.standard).toBeTruthy();
    expect(Number.isInteger(zone.utc_offset_minutes)).toBe(true);
    const offsets = [0, 6].map((month) => 0 - new Date(new Date().getFullYear(), month, 15).getTimezoneOffset());
    expect(zone.utc_offset_minutes).toBe(Math.min(...offsets));
    if (onWindows) {
      // The build is the version there, and there is no os-release.
      expect(response.body.facts.os.kernel_build).toBeUndefined();
      expect(response.body.facts.os.release).toBeUndefined();
    } else {
      expect(response.body.facts.os.kernel_build).toBe(os.version());
      expect(response.body.facts.os.release.id).toBeTruthy();
    }
    // Numbers cross the wire as numbers here, unlike in the string-valued
    // tag map - that is half the reason the document exists.
    expect(typeof response.body.facts.hardware.cpu_cores).toBe("number");
    expect(response.body.facts.hardware.cpu_cores).toBeGreaterThan(0);
    expect(typeof response.body.facts.hardware.memory_gb).toBe("number");
  });

  it("reports the SMBIOS UUID join key only where it is the machine's own", async () => {
    const response = await request(REST_URL)
      .get("/api/v2/facts")
      .set("Authorization", `Bearer ${key}`)
      .trustLocalhost(true)
      .expect(200);
    const uuid: string | undefined = response.body.facts.hardware.smbios_uuid;
    // One canonical spelling on every platform: lower case, 8-4-4-4-12.
    if (uuid !== undefined) {
      expect(uuid).toMatch(/^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/);
      expect(uuid).not.toMatch(/^[0-]+$/);
    }
    if (onWindows) return;
    if (onDarwin) {
      // No Darwin reader yet.
      expect(uuid).toBeUndefined();
      return;
    }
    // A container sees its host's DMI and must not claim the host's UUID.
    const inContainer = ["/run/systemd/container", "/run/.containerenv", "/.dockerenv"].some((p) =>
      fs.existsSync(p),
    );
    if (inContainer) {
      expect(uuid).toBeUndefined();
      return;
    }
    if (uuid === undefined) return; // no DMI (a microVM), or not root: every source is root only
    // The agent reads the raw table; the kernel prints the same bytes, in the
    // same order from SMBIOS 2.6 on and with the first three fields turned
    // round before that.
    const printed = fs.readFileSync("/sys/class/dmi/id/product_uuid", "utf8").trim().toLowerCase();
    const swapped = printed.replace(/^(..)(..)(..)(..)-(..)(..)-(..)(..)-/, "$4$3$2$1-$6$5-$8$7-");
    expect([printed, swapped]).toContain(uuid);
  });

  it("lists the volumes by the name check_drivesize gives them", async () => {
    const response = await request(REST_URL)
      .get("/api/v2/facts?path=storage.volumes")
      .set("Authorization", `Bearer ${key}`)
      .trustLocalhost(true)
      .expect(200);
    expect(response.body.found).toBe(true);
    const volumes = response.body.facts;
    expect(Array.isArray(volumes)).toBe(true);
    for (const volume of volumes) {
      expect(typeof volume.id).toBe("string");
      expect([
        "fixed",
        "remote",
        "removable",
        "cdrom",
        "ramdisk",
        "unknown",
        "no_root_dir",
      ]).toContain(volume.type);
      // Inventory, not monitoring: the size, never the free space, which
      // would change the document every round.
      expect(Object.keys(volume).filter((k) => /free|used/.test(k))).toEqual([]);
      if (volume.size_bytes !== undefined) expect(volume.size_bytes).toBeGreaterThan(0);
      // Only a remote volume, or a drive without media, goes without.
      if (volume.type === "fixed" && volume.size_bytes !== undefined) {
        expect(volume.options).toMatch(/^r[ow](,|$)/);
        expect(volume.max_file_length).toBeGreaterThan(0);
        if (!onWindows) expect(volume.max_path_length).toBeGreaterThan(0);
      }
    }
    if (onWindows) {
      // The system drive is on every Windows host, named the way
      // check_drivesize names it.
      const system = volumes.find((v: { id: string }) => v.id.toUpperCase() === "C:\\");
      expect(system).toBeDefined();
      expect(system.filesystem).toBeTruthy();
      expect(system.size_bytes).toBeGreaterThan(0);
    } else {
      // Mount points. A container may have no real filesystem at all
      // (overlay is skipped, as check_drivesize drive=* skips it), which is
      // why this cannot insist on "/".
      for (const volume of volumes) expect(volume.id.startsWith("/")).toBe(true);
    }

    // The same ids check_drivesize reports, which is what lets a failing
    // check find its record.
    const check = await request(REST_URL)
      .get(
        "/api/v2/queries/check_drivesize/commands/execute?drive=*&filter=none&warning=none&critical=none&empty-state=ok&top-syntax=${list}&detail-syntax=%25(drive)",
      )
      .set("Authorization", `Bearer ${key}`)
      .trustLocalhost(true)
      .expect(200);
    const reported = check.body.lines.map((l: { message: string }) => l.message).join("");
    for (const volume of volumes) expect(reported).toContain(volume.id);
  });

  it("lists the network interfaces, without the loopback", async () => {
    const response = await request(REST_URL)
      .get("/api/v2/facts?path=network.interfaces")
      .set("Authorization", `Bearer ${key}`)
      .trustLocalhost(true)
      .expect(200);
    expect(response.body.found).toBe(true);
    const interfaces = response.body.facts;
    expect(Array.isArray(interfaces)).toBe(true);
    // A host running a REST server has at least one interface besides the
    // loopback.
    expect(interfaces.length).toBeGreaterThan(0);
    const ids = interfaces.map((i: { id: string }) => i.id);
    expect(new Set(ids).size).toEqual(ids.length);
    expect(ids).not.toContain("lo");
    expect(ids).not.toContain("lo0");
    for (const nic of interfaces) {
      // One spelling of a MAC on every platform.
      if (nic.mac !== undefined) expect(nic.mac).toMatch(/^([0-9a-f]{2}:){5}[0-9a-f]{2}$/);
      if (nic.status !== undefined)
        expect([
          "up",
          "down",
          "testing",
          "unknown",
          "dormant",
          "notpresent",
          "lowerlayerdown",
        ]).toContain(nic.status);
      if (nic.speed_bps !== undefined) expect(nic.speed_bps).toBeGreaterThan(0);
      for (const address of nic.addresses ?? []) expect(address).not.toContain("%");
      // No traffic counters: they would change the document every round.
      expect(Object.keys(nic).filter((k) => /bytes|packets|errors/.test(k))).toEqual([]);
    }
  });

  it("lists the installed software the way the platform records it", async () => {
    const response = await request(REST_URL)
      .get("/api/v2/facts?path=software.installed")
      .set("Authorization", `Bearer ${key}`)
      .trustLocalhost(true)
      .expect(200);
    expect(response.body.found).toBe(true);
    const installed = response.body.facts;
    expect(Array.isArray(installed)).toBe(true);
    // Every host these tests run on has software on it: the registry's
    // Uninstall hives on Windows, the package database on Linux.
    expect(installed.length).toBeGreaterThan(0);

    const ids = installed.map((p: { id: string }) => p.id);
    // Unique, because the core rejects a list whose ids are not - and sorted
    // by name, so an unchanged host is an unchanged document.
    expect(new Set(ids).size).toEqual(ids.length);
    const names = installed.map((p: { name: string }) => p.name);
    expect([...names].sort()).toEqual(names);

    for (const entry of installed) {
      expect(typeof entry.name).toBe("string");
      expect(entry.name).not.toEqual("");
      if (onWindows) {
        expect(entry.source).toEqual("registry");
        expect(["machine", "user"]).toContain(entry.scope);
      } else {
        expect(onDarwin ? ["pkgutil", "bundle", "homebrew"] : ["dpkg", "rpm", "pacman"]).toContain(
          entry.source,
        );
        // Windows only: every unix package is installed for the machine.
        expect(entry.scope).toBeUndefined();
      }
      // One architecture vocabulary on every platform, the `os` set's.
      if (entry.architecture !== undefined) expect(entry.architecture).toMatch(/^[a-z0-9_]+$/);
      // A date, not a timestamp: an inventory does not need the second an
      // install happened.
      if (entry.install_date !== undefined)
        expect(entry.install_date).toMatch(/^\d{4}-\d{2}-\d{2}$/);
      if (entry.size_bytes !== undefined) expect(entry.size_bytes).toBeGreaterThan(0);
      // Inventory, not monitoring: nothing about running processes or
      // services, which would change the document every round.
      expect(Object.keys(entry).filter((k) => /running|pid|status/.test(k))).toEqual([]);
    }

    // A host with more packages than the set ships is truncated, and says so
    // rather than quietly reporting a short inventory.
    const document = await request(REST_URL)
      .get("/api/v2/facts")
      .set("Authorization", `Bearer ${key}`)
      .trustLocalhost(true)
      .expect(200);
    if (document.body.errors.software !== undefined) {
      expect(document.body.errors.software).toMatch(/only the first \d+ are reported/);
    }

    // The names check_installed_software reports, which is what lets a check
    // and the inventory be talked about in the same words. Only the first few
    // are compared: the check reports entries the fact set leaves out (hidden
    // system components on Windows) and the inventory may be truncated.
    const check = await request(REST_URL)
      .get(
        "/api/v2/queries/check_installed_software/commands/execute?filter=none&warning=none&critical=none&empty-state=ok&top-syntax=${list}&detail-syntax=%25(name)&perf-config=*(ignored:true)",
      )
      .set("Authorization", `Bearer ${key}`)
      .trustLocalhost(true)
      .expect(200);
    const reported = check.body.lines.map((l: { message: string }) => l.message).join("");
    for (const entry of installed.slice(0, 20)) expect(reported).toContain(entry.name);
  });

  (onWindows ? it : it.skip)(
    "lists the virtual machines by the name check_hyperv_vms gives them, or says why not",
    async () => {
      // The set is claimed at startup and only collected from the first
      // scheduled, reload or manual round, so the boot thread never waits on
      // the virtualization namespace: until then the document says so under
      // `errors`. A manual refresh collects it. The machines running this
      // suite may or may not carry the Hyper-V role: on one that does not, the
      // refresh reports that instead, again under `errors`; on one that does,
      // the records carry the check's names as ids, unique in the list.
      const startup = await documentClaiming(key, "hyperv");
      expect(startup.enabled).toContain("hyperv");
      // A scheduled round may already have run by now; then the set is either
      // collected or carries that round's error, which the refresh below
      // checks in full.
      if (startup.errors.hyperv !== undefined) {
        expect(startup.errors.hyperv).toMatch(
          /Not collected during startup|Hyper-V|Failed to query/,
        );
      } else {
        expect(startup.facts.hyperv).toBeDefined();
      }

      const document = await request(REST_URL)
        .post("/api/v2/facts/commands/refresh")
        .set("Authorization", `Bearer ${key}`)
        .trustLocalhost(true)
        .expect(200);
      expect(document.body.enabled).toContain("hyperv");
      if (document.body.errors.hyperv !== undefined) {
        // The manual round did collect: whatever it reports is no longer the
        // startup claim. No role, a stopped management service, or (an
        // unelevated run on a Hyper-V host) VMs the account is not allowed to
        // see.
        expect(document.body.errors.hyperv).not.toMatch(/Not collected during startup/);
        expect(document.body.errors.hyperv).toMatch(
          /Hyper-V role is not installed on this host|management classes are missing|none are visible to this account|cannot tell that there are none|Failed to query Hyper-V virtual machines/,
        );
        expect(document.body.facts.hyperv).toBeUndefined();
        return;
      }

      const vms = document.body.facts.hyperv.vms;
      expect(Array.isArray(vms)).toBe(true);
      const ids = vms.map((vm: { id: string }) => vm.id);
      expect(new Set(ids).size).toBe(ids.length);
      for (const vm of vms) {
        expect(vm.id).toBeTruthy();
        expect(vm.vm_id).toMatch(/^[0-9a-f-]{36}$/);
        // The inventory, not the monitoring: nothing that moves every round.
        expect(vm.state).toBeUndefined();
        expect(vm.uptime).toBeUndefined();
      }

      const check = await request(REST_URL)
        .get(
          "/api/v2/queries/check_hyperv_vms/commands/execute?filter=none&warning=none&critical=none&empty-state=ok&top-syntax=${list}&detail-syntax=%25(vm)&perf-config=*(ignored:true)",
        )
        .set("Authorization", `Bearer ${key}`)
        .trustLocalhost(true)
        .expect(200);
      const reported = check.body.lines.map((l: { message: string }) => l.message).join("");
      for (const vm of vms) expect(reported).toContain(vm.name);
    },
  );

  it("describes the agent itself", async () => {
    const response = await request(REST_URL)
      .get("/api/v2/facts?path=agent")
      .set("Authorization", `Bearer ${key}`)
      .trustLocalhost(true)
      .expect(200);
    expect(response.body.found).toBe(true);
    expect(response.body.facts.version).toMatch(/^\d+\.\d+/);
    expect(response.body.facts.modules).toEqual(
      expect.arrayContaining(["CheckDisk", "CheckSystem", "WEBServer"]),
    );
    expect([...response.body.facts.modules].sort()).toEqual(response.body.facts.modules);
    // Yes or no, never which server: this instance was never enrolled.
    expect(response.body.facts.enrolled).toBe(false);
  });

  it("serves a subtree, and says so when nothing produced one", async () => {
    await request(REST_URL)
      .get("/api/v2/facts?path=os.family")
      .set("Authorization", `Bearer ${key}`)
      .trustLocalhost(true)
      .expect(200)
      .then((response) => {
        expect(response.body.path).toEqual("os.family");
        expect(response.body.found).toBe(true);
        expect(response.body.facts).toEqual(onWindows ? "windows" : onDarwin ? "darwin" : "linux");
      });

    // A set nobody produces is not an error: a UI asking for one an operator
    // has not enabled should render "not collected", not a failure.
    await request(REST_URL)
      .get("/api/v2/facts?path=docker")
      .set("Authorization", `Bearer ${key}`)
      .trustLocalhost(true)
      .expect(200)
      .then((response) => {
        expect(response.body.found).toBe(false);
        expect(response.body.facts).toEqual({});
      });
  });

  it("collects on demand, and that is what moves the gathered time", async () => {
    // One round to settle first. `nscp test` loads its console module after
    // the startup round, so the first round after that rightly lists one more
    // module in `agent`. From then on nothing about this host changes.
    await request(REST_URL)
      .post("/api/v2/facts/commands/refresh")
      .set("Authorization", `Bearer ${key}`)
      .trustLocalhost(true)
      .expect(200);

    const before = await request(REST_URL)
      .get("/api/v2/facts")
      .set("Authorization", `Bearer ${key}`)
      .trustLocalhost(true)
      .expect(200);

    const refreshed = await request(REST_URL)
      .post("/api/v2/facts/commands/refresh")
      .set("Authorization", `Bearer ${key}`)
      .trustLocalhost(true)
      .expect(200);

    // The round answers with the document it produced, so a caller does not
    // have to follow up with a GET.
    expect(refreshed.body.facts.os.family).toEqual(
      onWindows ? "windows" : onDarwin ? "darwin" : "linux",
    );
    // A manual refresh is the reason that makes a cached producer read the
    // machine again, so the values are at least as fresh as they were.
    expect(new Date(refreshed.body.gathered.os).getTime()).toBeGreaterThanOrEqual(
      new Date(before.body.gathered.os).getTime(),
    );
    // Nothing about this host changed, so the document did not either.
    expect(refreshed.body.revision).toEqual(before.body.revision);
  });
});

describe("REST facts with no set enabled", () => {
  let nscp: NscpInstance;
  let key: string | undefined = undefined;

  beforeAll(async () => {
    nscp = new NscpInstance();
    await nscp.configure({
      "/modules": {
        WEBServer: "enabled",
        CheckSystem: "enabled",
      },
      "/settings/default": {
        "allowed hosts": "127.0.0.1,::1",
      },
      "/settings/WEB/server/users/admin": {
        role: "full",
        password: "default-password",
      },
    });
    nscp.start();
    await nscp.waitForPort(8443, { timeoutMs: 30_000 });
    await request(REST_URL)
      .get("/api/v2/login")
      .auth("admin", "default-password")
      .trustLocalhost(true)
      .expect(200)
      .then((response) => {
        key = response.body.key;
      });
  });

  afterAll(async () => {
    await nscp?.stop();
  });

  it("reports an empty inventory rather than an error", async () => {
    // The default: an inventory is data an operator did not necessarily agree
    // to ship, so a fresh install collects nothing and says so plainly.
    await request(REST_URL)
      .get("/api/v2/facts")
      .set("Authorization", `Bearer ${key}`)
      .trustLocalhost(true)
      .expect(200)
      .then((response) => {
        expect(response.body.enabled).toEqual([]);
        expect(response.body.facts).toEqual({});
        // Nothing was stored, so the revision never moved off its initial 0.
        // `collected` is when the last round *completed*, and a round with no
        // producer to ask completes like any other - so it carries a
        // timestamp even here.
        expect(response.body.revision).toEqual(0);
      });
  });

  it("answers a client that already holds the document with a 304", async () => {
    const get = (etag?: string) => {
      const call = request(REST_URL)
        .get("/api/v2/facts")
        .set("Authorization", `Bearer ${key}`)
        .trustLocalhost(true);
      return etag ? call.set("If-None-Match", etag) : call;
    };
    // The startup round can land between two reads and move `collected`, so
    // wait until two reads in a row agree before revalidating against them.
    let etag = (await get().expect(200)).headers.etag;
    const deadline = Date.now() + 60_000;
    for (;;) {
      const next = (await get().expect(200)).headers.etag;
      if (next === etag || Date.now() > deadline) break;
      etag = next;
    }
    expect(etag).toMatch(/^"[0-9a-f]{16}"$/);

    const unchanged = await get(etag).expect(304);
    expect(unchanged.text ?? "").toEqual("");
    expect(unchanged.headers.etag).toEqual(etag);
    // A weak comparison: a client (or a proxy) may hand the tag back as W/.
    await get(`W/${etag}`).expect(304);
    await get('"0000000000000000"').expect(200);
  });
});

/**
 * The producers that describe a service rather than the host: CheckDocker
 * and CheckMySQL. Neither service is available to the docker-free suites, so
 * what is asserted here is the contract for that case - the set is claimed
 * (it is enabled), and the failure to reach the service is reported under
 * `errors` instead of the set silently going missing. The live shape of both
 * sets is covered next to their command suites, checkdocker-commands.test.ts
 * and checkmysql-commands.test.ts, which have the daemon and a server.
 */
describe("REST facts from service producers", () => {
  let nscp: NscpInstance;
  let key: string | undefined = undefined;
  // Built where MariaDB Connector/C was found, and loadable only where its
  // runtime DLL sits next to nscp.exe: the CI zip layout has the module
  // without the DLL, and a module that cannot load claims no set.
  const mysqlBuilt = hasModule("CheckMySQL", ["libmariadb.dll"]);

  beforeAll(async () => {
    nscp = new NscpInstance();
    await nscp.configure({
      "/modules": {
        WEBServer: "enabled",
        CheckDocker: "enabled",
        ...(mysqlBuilt ? { CheckMySQL: "enabled" } : {}),
        ...(onWindows ? { CheckMSSQL: "enabled" } : {}),
      },
      "/settings/default": {
        "allowed hosts": "127.0.0.1,::1",
      },
      "/settings/WEB/server/users/admin": {
        role: "full",
        password: "default-password",
      },
      "/settings/docker": {
        timeout: "5",
      },
      "/settings/docker/facts": {
        docker: "true",
        "docker.containers": "true",
        "docker.images": "true",
      },
      ...(mysqlBuilt
        ? {
            // Nothing listens on port 1, so the connection is refused at
            // once on every host rather than found on one that happens to
            // run a server on 3306.
            "/settings/mysql": {
              hostname: "127.0.0.1",
              port: "1",
              timeout: "2",
            },
            "/settings/mysql/facts": {
              mysql: "true",
              "mysql.databases": "true",
            },
          }
        : {}),
      ...(onWindows
        ? {
            // IM002 (driver not found) fails identically on every machine, no
            // network involved - the same deterministic contract
            // checkmssql-commands.test.ts uses.
            "/settings/mssql": {
              hostname: "localhost",
              driver: "No Such Driver 99",
            },
            "/settings/mssql/facts": {
              mssql: "true",
              "mssql.databases": "true",
            },
          }
        : {}),
    });
    nscp.start();
    await nscp.waitForPort(8443, { timeoutMs: 30_000 });
    await request(REST_URL)
      .get("/api/v2/login")
      .auth("admin", "default-password")
      .trustLocalhost(true)
      .expect(200)
      .then((response) => {
        key = response.body.key;
      });
  });

  afterAll(async () => {
    await nscp?.stop();
  });

  it("claims the docker set and either fills it or says why not", async () => {
    // The set is claimed at startup and only collected from the first
    // scheduled, reload or manual round, so the boot thread never waits on
    // the daemon socket: until then the document says so under `errors`. A
    // scheduled round may already have run by now; then the set is either
    // collected or carries that round's error, which the refresh below
    // checks in full.
    const startup = await documentClaiming(key, "docker");
    expect(startup.enabled).toContain("docker");
    if (startup.errors.docker !== undefined) {
      expect(startup.errors.docker).toMatch(/Not collected during startup|docker daemon at '/);
    } else {
      expect(startup.facts.docker).toBeDefined();
    }

    const response = await request(REST_URL)
      .post("/api/v2/facts/commands/refresh")
      .set("Authorization", `Bearer ${key}`)
      .trustLocalhost(true)
      .expect(200);
    // Enabled is a claim, not a result: a set that is switched on but could
    // not be collected is still listed, so a UI can show it as failing rather
    // than as absent.
    expect(response.body.enabled).toContain("docker");
    const docker = response.body.facts.docker;
    if (docker !== undefined) {
      // A host with a reachable daemon (a developer's machine): the real
      // thing, in the shape checkdocker-commands.test.ts checks in full.
      expect(typeof docker.version).toBe("string");
      expect(Array.isArray(docker.containers)).toBe(true);
      expect(Array.isArray(docker.images)).toBe(true);
    } else {
      // No daemon: the reason is reported against the set, naming the
      // endpoint, and nothing pretends to be an empty inventory. The manual
      // round did try, so it is no longer the startup claim.
      expect(response.body.errors.docker).toMatch(/docker daemon at '/);
      expect(response.body.errors.docker).not.toMatch(/Not collected during startup/);
    }
  });

  it("reports a MySQL server it cannot reach against the set", async () => {
    if (!mysqlBuilt) return;
    const response = await request(REST_URL)
      .post("/api/v2/facts/commands/refresh")
      .set("Authorization", `Bearer ${key}`)
      .trustLocalhost(true)
      .expect(200);
    expect(response.body.enabled).toContain("mysql");
    expect(response.body.facts.mysql).toBeUndefined();
    // The target is named, so the operator knows which server is meant; the
    // user and password never are. The manual round did try to connect, so
    // this is the connect failure and no longer the startup claim.
    expect(response.body.errors.mysql).not.toMatch(/Not collected during startup/);
    expect(response.body.errors.mysql).toMatch(
      /^Failed to connect to MySQL server '127\.0\.0\.1:1': /,
    );
  });

  it("reports a SQL Server it cannot reach against the set", async () => {
    if (!onWindows) return;
    const response = await request(REST_URL)
      .post("/api/v2/facts/commands/refresh")
      .set("Authorization", `Bearer ${key}`)
      .trustLocalhost(true)
      .expect(200);
    expect(response.body.enabled).toContain("mssql");
    expect(response.body.facts.mssql).toBeUndefined();
    // The same contract check_mssql reports: the target is named, the driver
    // error is passed through, and the login never is. The manual round did
    // try to connect, so this is no longer the startup claim.
    expect(response.body.errors.mssql).not.toMatch(/Not collected during startup/);
    expect(response.body.errors.mssql).toMatch(/^Failed to connect to SQL Server 'localhost': /);
    expect(response.body.errors.mssql).toMatch(/IM002/);
  });
});
