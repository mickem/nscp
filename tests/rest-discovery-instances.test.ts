/**
 * REST discovery with one module loaded twice: CheckSystem, and the same
 * module again under the alias `sys2` (`[/modules] sys2 = CheckSystem`). Both
 * answer `pdh.counters`, so a run has to say which one it means:
 *
 *   - with no `module`, the agent refuses with 409 and lists both;
 *   - `?module=sys2` and `?module=CheckSystem` each run on that instance.
 *
 * CheckSystem and its PDH probe are Windows only. The first counter listing
 * after start can take half a minute, hence the generous timeout.
 */
import request from "supertest";
import { NscpInstance, REST_URL, describeOnWindows, setupRestNscp } from "@fixtures/index";

jest.setTimeout(900_000);

describeOnWindows("REST discovery with a module loaded twice", () => {
  let nscp: NscpInstance;
  let admin: string;

  beforeAll(async () => {
    nscp = new NscpInstance();
    await setupRestNscp(nscp, { "/modules": { CheckSystem: "enabled", sys2: "CheckSystem" } });
    const response = await request(REST_URL)
      .get("/api/v2/login")
      .auth("admin", "default-password")
      .trustLocalhost(true)
      .expect(200);
    admin = response.body.key;
  });

  afterAll(async () => {
    await nscp?.stop();
  });

  it("lists the probe once per instance", async () => {
    const response = await request(REST_URL)
      .get("/api/v2/discovery")
      .set("Authorization", `Bearer ${admin}`)
      .trustLocalhost(true)
      .expect(200);
    const pdh = response.body.filter((p: { name: string }) => p.name === "pdh.counters");
    expect(pdh.map((p: { instance: string }) => p.instance).sort()).toEqual(["CheckSystem", "sys2"]);
    for (const p of pdh) expect(p.module).toBe("CheckSystem");
  });

  it("refuses to pick an instance when none is named", async () => {
    const response = await request(REST_URL)
      .post("/api/v2/discovery/pdh.counters")
      .set("Authorization", `Bearer ${admin}`)
      .trustLocalhost(true)
      .expect(409);
    const body = JSON.parse(response.text);
    expect(body.probe).toBe("pdh.counters");
    expect(body.candidates.map((c: { instance: string }) => c.instance).sort()).toEqual(["CheckSystem", "sys2"]);
  });

  it.each(["sys2", "CheckSystem"])("runs on the instance named %s", async (instance) => {
    const response = await request(REST_URL)
      .post(`/api/v2/discovery/pdh.counters?module=${instance}`)
      .set("Authorization", `Bearer ${admin}`)
      .trustLocalhost(true)
      .expect(200);
    expect(response.body.probe).toBe("pdh.counters");
    expect(response.body.module).toBe("CheckSystem");
    expect(response.body.instance).toBe(instance);
    expect(response.body.records.length).toBeGreaterThan(0);
  });
});
