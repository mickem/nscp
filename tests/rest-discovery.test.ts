/**
 * REST discovery: GET /api/v2/discovery and POST /api/v2/discovery/<probe>
 * (modules/WEBServer/discovery_controller.cpp).
 *
 * Discovery lists what the loaded modules can answer about this host and runs
 * one probe on demand; nothing is kept. Both routes sit behind
 * `discovery.run`, which only the `full` role (`*`) holds, so the `client`
 * user - which can run checks and list modules - is refused.
 *
 * The shared fixture disables CheckSystem, so on every platform no module
 * answers `pdh.counters` until the Windows-only case loads it.
 */
import request from "supertest";
import { NscpInstance, REST_URL, setupRestNscp, onWindows } from "@fixtures/index";

jest.setTimeout(900_000);

async function login(user: string, password: string): Promise<string> {
  const response = await request(REST_URL).get("/api/v2/login").auth(user, password).trustLocalhost(true).expect(200);
  return response.body.key;
}

describe("REST discovery controller", () => {
  let nscp: NscpInstance;
  let admin: string;
  let client: string;

  beforeAll(async () => {
    nscp = new NscpInstance();
    await setupRestNscp(nscp);
    admin = await login("admin", "default-password");
    client = await login("client", "client-password");
  });

  afterAll(async () => {
    await nscp?.stop();
  });

  describe("access", () => {
    it("refuses an anonymous caller", async () => {
      await request(REST_URL).get("/api/v2/discovery").trustLocalhost(true).expect(403);
      await request(REST_URL).post("/api/v2/discovery/pdh.counters").trustLocalhost(true).expect(403);
    });

    it("refuses a role without discovery.run, even one that runs checks", async () => {
      await request(REST_URL).get("/api/v2/discovery").set("Authorization", `Bearer ${client}`).trustLocalhost(true).expect(403);
      await request(REST_URL)
        .post("/api/v2/discovery/pdh.counters")
        .set("Authorization", `Bearer ${client}`)
        .trustLocalhost(true)
        .expect(403);
    });
  });

  describe("GET /api/v2/discovery", () => {
    it("lists the probes the loaded modules answer", async () => {
      const response = await request(REST_URL)
        .get("/api/v2/discovery")
        .set("Authorization", `Bearer ${admin}`)
        .trustLocalhost(true)
        .expect(200);
      expect(Array.isArray(response.body)).toBe(true);
      for (const probe of response.body) {
        expect(probe.name).toMatch(/^[a-z][a-z0-9_]*(\.[a-z][a-z0-9_]*)+$/);
        expect(["presence", "detail"]).toContain(probe.kind);
        expect(typeof probe.module).toBe("string");
        expect(typeof probe.instance).toBe("string");
        expect(probe.url.endsWith(`/api/v2/discovery/${probe.name}`)).toBe(true);
      }
      // CheckSystem is disabled in the fixture, so its probe is not offered.
      expect(response.body.map((p: { name: string }) => p.name)).not.toContain("pdh.counters");
    });
  });

  describe("POST /api/v2/discovery/<probe>", () => {
    it("answers 404 for a probe no loaded module answers", async () => {
      const response = await request(REST_URL)
        .post("/api/v2/discovery/pdh.counters")
        .set("Authorization", `Bearer ${admin}`)
        .trustLocalhost(true)
        .expect(404);
      expect(response.text).toMatch(/pdh\.counters/);
    });

    it("answers 404 when the named module does not answer the probe", async () => {
      const response = await request(REST_URL)
        .post("/api/v2/discovery/pdh.counters?module=CheckMSSQL")
        .set("Authorization", `Bearer ${admin}`)
        .trustLocalhost(true)
        .expect(404);
      expect(response.text).toMatch(/CheckMSSQL/);
    });

    it("answers 404 for a name that is not a probe name", async () => {
      await request(REST_URL)
        .post("/api/v2/discovery/NotAProbe")
        .set("Authorization", `Bearer ${admin}`)
        .trustLocalhost(true)
        .expect(404);
    });
  });

  // LUAScript is enabled in the shared fixture, so its probe is there on
  // every platform: the scripts under the configured root, by name.
  describe("scripts.lua", () => {
    it("is listed while LUAScript is loaded", async () => {
      const response = await request(REST_URL)
        .get("/api/v2/discovery")
        .set("Authorization", `Bearer ${admin}`)
        .trustLocalhost(true)
        .expect(200);
      const probe = response.body.find((p: { name: string }) => p.name === "scripts.lua");
      expect(probe).toBeDefined();
      expect(probe.module).toBe("LUAScript");
    });

    it("answers records named below the script root, never above it", async () => {
      const response = await request(REST_URL)
        .post("/api/v2/discovery/scripts.lua")
        .set("Authorization", `Bearer ${admin}`)
        .trustLocalhost(true)
        .expect(200);
      expect(Array.isArray(response.body.records)).toBe(true);
      for (const record of response.body.records) {
        expect(record.id).not.toMatch(/^(\/|[A-Za-z]:|\.\.)/);
        expect(record.id.endsWith(record.name)).toBe(true);
        expect(typeof record.script).toBe("string");
      }
    });
  });

  describe("the hard-wired counter route is gone", () => {
    it("GET /api/v2/metadata/counters is not routed any more", async () => {
      await request(REST_URL)
        .get("/api/v2/metadata/counters")
        .set("Authorization", `Bearer ${admin}`)
        .trustLocalhost(true)
        .expect(404);
    });
  });

  // pdh.counters is CheckSystem's, which is Windows only.
  (onWindows ? describe : describe.skip)("pdh.counters (Windows)", () => {
    beforeAll(async () => {
      await request(REST_URL)
        .get("/api/v2/modules/CheckSystem/commands/load")
        .set("Authorization", `Bearer ${admin}`)
        .trustLocalhost(true)
        .expect(200);
    });

    afterAll(async () => {
      await request(REST_URL)
        .get("/api/v2/modules/CheckSystem/commands/unload")
        .set("Authorization", `Bearer ${admin}`)
        .trustLocalhost(true);
    });

    it("is listed once CheckSystem is loaded", async () => {
      const response = await request(REST_URL)
        .get("/api/v2/discovery")
        .set("Authorization", `Bearer ${admin}`)
        .trustLocalhost(true)
        .expect(200);
      const probe = response.body.find((p: { name: string }) => p.name === "pdh.counters");
      expect(probe).toBeDefined();
      expect(probe.kind).toBe("detail");
      expect(probe.module).toBe("CheckSystem");
    });

    it("answers the counters as records with an id", async () => {
      const response = await request(REST_URL)
        .post("/api/v2/discovery/pdh.counters")
        .set("Authorization", `Bearer ${admin}`)
        .trustLocalhost(true)
        .expect(200);
      expect(response.body.probe).toBe("pdh.counters");
      expect(response.body.module).toBe("CheckSystem");
      expect(response.body.instance).toBe("CheckSystem");
      expect(Array.isArray(response.body.records)).toBe(true);
      expect(response.body.records.length).toBeGreaterThan(0);
      for (const record of response.body.records.slice(0, 50)) {
        expect(record.id).toBe(`\\${record.object}\\${record.counter}`);
      }
    });
  });

  describe("GET /api/v2/discovery/recommendations", () => {
    type Recommendations = {
      recommendations: { module: string; loaded: boolean; enabled: boolean; commands: string[]; evidence: string; baseline: boolean }[];
      notes: string[];
    };
    const recommendations = async (): Promise<Recommendations> =>
      (
        await request(REST_URL)
          .get("/api/v2/discovery/recommendations")
          .set("Authorization", `Bearer ${admin}`)
          .trustLocalhost(true)
          .expect(200)
      ).body;

    it("refuses a role without discovery.run", async () => {
      await request(REST_URL)
        .get("/api/v2/discovery/recommendations")
        .set("Authorization", `Bearer ${client}`)
        .trustLocalhost(true)
        .expect(403);
    });

    it("says why it has nothing to go on while no system module is loaded", async () => {
      const body = await recommendations();
      // Nothing found, but the basic health modules are offered to every
      // host. CheckSystem is built on every platform (CheckDisk is not built
      // on macOS); the fixture disables it, so it is offered as not loaded.
      expect(body.recommendations.filter((r) => !r.baseline)).toEqual([]);
      const system = body.recommendations.find((r) => r.module === "CheckSystem");
      expect(system?.baseline).toBe(true);
      expect(system?.loaded).toBe(false);
      expect(system?.enabled).toBe(false);
      expect(system?.commands).toContain("check_cpu");
      expect(body.notes.some((n) => n.startsWith("host.services:"))).toBe(true);
      expect(body.notes.some((n) => n.startsWith("host.software:"))).toBe(true);
    });

    describe("with CheckSystem loaded", () => {
      beforeAll(async () => {
        await request(REST_URL)
          .get("/api/v2/modules/CheckSystem/commands/load")
          .set("Authorization", `Bearer ${admin}`)
          .trustLocalhost(true)
          .expect(200);
      });

      afterAll(async () => {
        await request(REST_URL)
          .get("/api/v2/modules/CheckSystem/commands/unload")
          .set("Authorization", `Bearer ${admin}`)
          .trustLocalhost(true);
      });

      it("lists the presence probes", async () => {
        const response = await request(REST_URL)
          .get("/api/v2/discovery")
          .set("Authorization", `Bearer ${admin}`)
          .trustLocalhost(true)
          .expect(200);
        for (const name of ["host.services", "host.software"]) {
          const probe = response.body.find((p: { name: string }) => p.name === name);
          expect(probe).toBeDefined();
          expect(probe.kind).toBe("presence");
          expect(probe.module).toBe("CheckSystem");
        }
      });

      // A host may lack the source (no systemd in a container, no package
      // manager): the contract then is a 500 that says why, never a crash.
      it.each(["host.services", "host.software"])("answers %s with named records or a reason", async (probe) => {
        const response = await request(REST_URL)
          .post(`/api/v2/discovery/${probe}`)
          .set("Authorization", `Bearer ${admin}`)
          .trustLocalhost(true);
        expect([200, 500]).toContain(response.status);
        if (response.status === 500) {
          expect(response.text.length).toBeGreaterThan(0);
          return;
        }
        expect(response.body.module).toBe("CheckSystem");
        for (const record of response.body.records.slice(0, 50)) {
          expect(typeof record.id).toBe("string");
          expect(record.id.length).toBeGreaterThan(0);
        }
      });

      // Overlapping requests run the same presence probes; WEBServer waits for
      // the one already running instead of answering with a "busy" note and
      // no suggestions, which the web UI would then keep for minutes.
      it("answers overlapping requests in full rather than with a busy note", async () => {
        const answers = await Promise.all([recommendations(), recommendations(), recommendations()]);
        for (const body of answers) {
          for (const note of body.notes) expect(note).not.toMatch(/already running/);
          expect(body.recommendations.some((r) => r.module === "CheckSystem")).toBe(true);
        }
      });

      it("answers suggestions in the documented shape, with a note only for a probe that failed", async () => {
        const body = await recommendations();
        expect(Array.isArray(body.recommendations)).toBe(true);
        for (const r of body.recommendations) {
          expect(r.module).toMatch(/^Check/);
          expect(typeof r.loaded).toBe("boolean");
          expect(typeof r.enabled).toBe("boolean");
          expect(r.commands.length).toBeGreaterThan(0);
          expect(r.evidence).toMatch(/\.$/);
          expect(typeof r.baseline).toBe("boolean");
        }
        // Each note names the presence probe it is about.
        for (const note of body.notes) expect(note).not.toMatch(/already running/);
        for (const note of body.notes) expect(note).toMatch(/^host\.(services|software): /);
        expect(body.notes.length).toBeLessThanOrEqual(2);
      });
    });
  });

  describe("GET /api/v2/discovery/checks", () => {
    type Checks = {
      checks: {
        id: string;
        module: string;
        command: string;
        arguments: string;
        why: string;
        tier: string;
        interval: string;
        baseline: boolean;
      }[];
      notes: string[];
    };
    const checks = async (): Promise<Checks> =>
      (
        await request(REST_URL)
          .get("/api/v2/discovery/checks")
          .set("Authorization", `Bearer ${admin}`)
          .trustLocalhost(true)
          .expect(200)
      ).body;

    it("refuses a role without discovery.run, and an anonymous caller", async () => {
      await request(REST_URL)
        .get("/api/v2/discovery/checks")
        .set("Authorization", `Bearer ${client}`)
        .trustLocalhost(true)
        .expect(403);
      await request(REST_URL).get("/api/v2/discovery/checks").trustLocalhost(true).expect(403);
    });

    it("offers the checks for every host, and says why there is no more, while no system module is loaded", async () => {
      const body = await checks();
      const cpu = body.checks.find((c) => c.id === "cpu");
      expect(cpu).toMatchObject({ module: "CheckSystem", command: "check_cpu", arguments: "", tier: "optional", baseline: true });
      expect(body.notes.some((n) => n.startsWith("host.services:"))).toBe(true);
      expect(body.notes.some((n) => n.startsWith("host.software:"))).toBe(true);
    });

    it("proposes a check per fixed volume once CheckDisk is loaded, each of which runs", async () => {
      const module = async (verb: string) =>
        request(REST_URL)
          .get(`/api/v2/modules/CheckDisk/commands/${verb}`)
          .set("Authorization", `Bearer ${admin}`)
          .trustLocalhost(true)
          .expect(200);
      await module("load");
      try {
        const body = await checks();
        for (const c of body.checks) {
          expect(c.id).toMatch(/^[a-z0-9_]+$/);
          expect(["recommended", "optional"]).toContain(c.tier);
          expect(c.why).not.toBe("");
          expect(typeof c.interval).toBe("string");
        }
        const volumes = (
          await request(REST_URL)
            .post("/api/v2/discovery/host.volumes")
            .set("Authorization", `Bearer ${admin}`)
            .trustLocalhost(true)
            .expect(200)
        ).body.records as { id: string; type?: string }[];
        const drives = body.checks.filter((c) => c.id.startsWith("disk_") && c.tier === "recommended");
        for (const v of volumes.filter((x) => x.type === "fixed" && /^(\/[^\s"'\\]*|[A-Za-z]:\\?)$/.test(x.id))) {
          expect(drives.map((c) => c.arguments)).toContain("drive=" + (v.id.startsWith("/") ? v.id : v.id.slice(0, 2)));
        }
        // What the web UI's Run does with one.
        for (const c of drives.slice(0, 1)) {
          const result = await request(REST_URL)
            .get(`/api/v2/queries/${c.command}/commands/execute?${encodeURIComponent(c.arguments.split("=")[0])}=${encodeURIComponent(c.arguments.split("=")[1])}`)
            .set("Authorization", `Bearer ${admin}`)
            .trustLocalhost(true)
            .expect(200);
          expect([0, 1, 2]).toContain(result.body.result);
        }
      } finally {
        await module("unload");
      }
    });
  });
});
