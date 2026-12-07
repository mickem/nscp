/**
 * REST API discovery scenarios — migrated from tests/rest/api-discovery.test.ts.
 *
 * Covers the api_controller index endpoints:
 *   GET /api          — list available API versions
 *   GET /api/v1       — list endpoints in the legacy API
 *   GET /api/v2       — list endpoints in the current API
 * plus the only legacy_controller endpoint not covered elsewhere:
 *   GET /core/isalive — liveness probe, unauthenticated but held to
 *                       allowed hosts
 */
import request from "supertest";
import { NscpInstance, REST_URL, setupRestNscp } from "@fixtures/index";

jest.setTimeout(900_000);

describe("REST api discovery", () => {
  let nscp: NscpInstance;
  let key: string | undefined;

  beforeAll(async () => {
    nscp = new NscpInstance();
    await setupRestNscp(nscp);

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

  it("GET /api requires authentication", async () => {
    await request(REST_URL).get("/api").trustLocalhost(true).expect(403);
  });

  it("GET /api returns the version index", async () => {
    await request(REST_URL)
      .get("/api")
      .set("Authorization", `Bearer ${key}`)
      .trustLocalhost(true)
      .expect(200)
      .then((response) => {
        expect(response.body.current_api).toEqual("https://127.0.0.1:8443/api/v2");
        expect(response.body.legacy_api).toEqual("https://127.0.0.1:8443/api/v1");
        expect(response.body.beta_api).toEqual("https://127.0.0.1:8443/api/v2");
      });
  });

  it("GET /api/v2 lists the endpoint URLs", async () => {
    await request(REST_URL)
      .get("/api/v2")
      .set("Authorization", `Bearer ${key}`)
      .trustLocalhost(true)
      .expect(200)
      .then((response) => {
        expect(response.body.scripts_url).toMatch(/\/api\/v2\/scripts$/);
        expect(response.body.modules_url).toMatch(/\/api\/v2\/modules$/);
        expect(response.body.queries_url).toMatch(/\/api\/v2\/queries$/);
        expect(response.body.aliases_url).toMatch(/\/api\/v2\/aliases$/);
        expect(response.body.settings_url).toMatch(/\/api\/v2\/settings$/);
        expect(response.body.logs_url).toMatch(/\/api\/v2\/logs$/);
        expect(response.body.info_url).toMatch(/\/api\/v2\/info$/);
      });
  });

  it("GET /api/v1 returns the same endpoint shape (alias)", async () => {
    await request(REST_URL)
      .get("/api/v1")
      .set("Authorization", `Bearer ${key}`)
      .trustLocalhost(true)
      .expect(200)
      .then((response) => {
        expect(response.body.modules_url).toBeDefined();
        expect(response.body.queries_url).toBeDefined();
        expect(response.body.info_url).toBeDefined();
      });
  });

  describe("legacy core endpoints", () => {
    it("GET /core/isalive returns a status object without authentication", async () => {
      // Liveness probe — no credentials needed, so monitoring stacks can call
      // it before any are minted. allowed hosts still applies (below).
      await request(REST_URL)
        .get("/core/isalive")
        .trustLocalhost(true)
        .expect(200)
        .then((response) => {
          expect(response.body.status).toBeDefined();
          expect(typeof response.body.status).toBe("string");
        });
    });
  });
});

describe("REST api discovery from a host outside allowed hosts", () => {
  let nscp: NscpInstance;

  beforeAll(async () => {
    nscp = new NscpInstance();
    // TEST-NET-1: never the address supertest connects from.
    await setupRestNscp(nscp, { "/settings/WEB/server": { "allowed hosts": "192.0.2.10" } });
  });

  afterAll(async () => {
    await nscp?.stop();
  });

  it("GET /core/isalive is refused like every other route", async () => {
    // Unauthenticated is not the same as unfiltered: the status it reports
    // fingerprints the agent and shows when it is reloading, so a host the
    // operator did not allow gets the perimeter's 403.
    await request(REST_URL)
      .get("/core/isalive")
      .trustLocalhost(true)
      .expect(403)
      .then((response) => {
        expect(response.text).toEqual("403 You're not allowed");
      });
  });
});
