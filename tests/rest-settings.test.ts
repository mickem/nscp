/**
 * REST settings scenarios — migrated from tests/rest/settings.test.ts.
 *
 * Covers GET / PUT / DELETE on /api/v2/settings/... plus /status. The
 * DELETE method shipped in commit aad7c3f8 alongside the existing
 * GET / PUT shape; the round-trip test pins that lifecycle. Operates
 * under a dedicated /settings/rest-test/scratch path so it can't
 * perturb anything the rest of the suite relies on.
 */
import * as fs from "fs";
import request from "supertest";
import { NscpInstance, REST_URL, setupRestNscp } from "@fixtures/index";

jest.setTimeout(900_000);

describe("REST settings controller", () => {
  let nscp: NscpInstance;
  let key: string | undefined;
  const TEST_PATH = "/settings/rest-test/scratch";

  beforeAll(async () => {
    nscp = new NscpInstance();
    // A section written without its leading '/', for /problems to find. The
    // `settings --set` calls setupRestNscp makes keep it: they rewrite the
    // file from what they loaded.
    fs.writeFileSync(nscp.settingsFile, "[settings/rest-test/no slash]\nkey = value\n");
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

  describe("auth gating", () => {
    it("GET /api/v2/settings/... requires authentication", async () => {
      await request(REST_URL).get(`/api/v2/settings${TEST_PATH}`).trustLocalhost(true).expect(403);
    });

    it("PUT /api/v2/settings/... requires authentication", async () => {
      await request(REST_URL)
        .put(`/api/v2/settings${TEST_PATH}`)
        .send([{ key: "foo", value: "bar" }])
        .trustLocalhost(true)
        .expect(403);
    });

    it("DELETE /api/v2/settings/... requires authentication", async () => {
      await request(REST_URL)
        .delete(`/api/v2/settings${TEST_PATH}`)
        .trustLocalhost(true)
        .expect(403);
    });
  });

  describe("GET /api/v2/settings/status", () => {
    it("returns a status object", async () => {
      await request(REST_URL)
        .get("/api/v2/settings/status")
        .set("Authorization", `Bearer ${key}`)
        .trustLocalhost(true)
        .expect(200)
        .then((response) => {
          expect(response.body).toBeDefined();
        });
    });
  });

  describe("GET /api/v2/settings/problems", () => {
    it("requires authentication", async () => {
      await request(REST_URL).get("/api/v2/settings/problems").trustLocalhost(true).expect(403);
    });

    // The web UI polls this from every page and takes a 403 for an expired
    // session; a role without settings.get gets an empty report instead.
    it("answers a role without settings.get with an empty, restricted report", async () => {
      const login = await request(REST_URL)
        .get("/api/v2/login")
        .auth("client", "client-password")
        .trustLocalhost(true)
        .expect(200);
      const response = await request(REST_URL)
        .get("/api/v2/settings/problems")
        .set("Authorization", `Bearer ${login.body.key}`)
        .trustLocalhost(true)
        .expect(200);
      expect(response.body).toEqual({ problems: [], count: 0, warnings: 0, restricted: true });
    });

    it("reports a section without its leading slash as a warning", async () => {
      const response = await request(REST_URL)
        .get("/api/v2/settings/problems")
        .set("Authorization", `Bearer ${key}`)
        .trustLocalhost(true)
        .expect(200);

      const problem = response.body.problems.find(
        (p: { path: string }) => p.path === "settings/rest-test/no slash",
      );
      expect(problem).toMatchObject({
        kind: "relative_path",
        severity: "warning",
        key: "",
        suggestion: "/settings/rest-test/no slash",
      });
      expect(problem.source).toContain("nsclient.ini");
      expect(response.body.warnings).toBeGreaterThanOrEqual(1);
      expect(response.body.count).toBe(response.body.problems.length);
      expect(response.body.restricted).toBe(false);
    });
  });

  describe("PUT then GET round-trip", () => {
    it("writes a key via PUT", async () => {
      await request(REST_URL)
        .put(`/api/v2/settings${TEST_PATH}`)
        .set("Authorization", `Bearer ${key}`)
        .send([{ key: "marker", value: "hello-from-rest-test" }])
        .trustLocalhost(true)
        .expect(200)
        .then((response) => {
          expect(response.body.status).toEqual("success");
          expect(response.body.keys).toEqual(1);
        });
    });

    it("reads the key back via GET", async () => {
      await request(REST_URL)
        .get(`/api/v2/settings${TEST_PATH}`)
        .set("Authorization", `Bearer ${key}`)
        .trustLocalhost(true)
        .expect(200)
        .then((response) => {
          expect(Array.isArray(response.body)).toBe(true);
          const node = response.body.find((n: { key: string }) => n.key === "marker");
          expect(node).toBeDefined();
          expect(node.value).toEqual("hello-from-rest-test");
        });
    });
  });

  // Neither HTTP backend decodes the request target; the settings routes do.
  // The unit test hands the controller a URL directly, so this is what pins
  // the whole path - backend, router, controller, store - and would catch a
  // backend that starts decoding too (%2520 would then come back as a space).
  describe("a section with a space, named in the URL", () => {
    const SPACED = "/settings/rest-test/with space";
    const ENCODED = "/settings/rest-test/with%20space";
    const auth = () => `Bearer ${key}`;

    it("is written, read, described and deleted by its percent-encoded path", async () => {
      await request(REST_URL)
        .put(`/api/v2/settings${ENCODED}`)
        .set("Authorization", auth())
        .send([{ key: "marker", value: "spaced" }])
        .trustLocalhost(true)
        .expect(200);

      const read = await request(REST_URL)
        .get(`/api/v2/settings${ENCODED}`)
        .set("Authorization", auth())
        .trustLocalhost(true)
        .expect(200);
      expect(read.body).toEqual([{ path: SPACED, key: "marker", value: "spaced" }]);

      await request(REST_URL)
        .get(`/api/v2/settings/descriptions${ENCODED}`)
        .set("Authorization", auth())
        .trustLocalhost(true)
        .expect(200);

      // No body: the path comes from the URL alone, as the web UI sends it.
      await request(REST_URL)
        .delete(`/api/v2/settings${ENCODED}?key=marker`)
        .set("Authorization", auth())
        .trustLocalhost(true)
        .expect(200);

      const after = await request(REST_URL)
        .get(`/api/v2/settings${ENCODED}`)
        .set("Authorization", auth())
        .trustLocalhost(true)
        .expect(200);
      expect(after.body).toEqual([]);
    });

    it("decodes once: an escaped percent sign stays a percent sign", async () => {
      await request(REST_URL)
        .put("/api/v2/settings/settings/rest-test/pct%2520sign")
        .set("Authorization", auth())
        .send([{ key: "marker", value: "pct" }])
        .trustLocalhost(true)
        .expect(200);

      const read = await request(REST_URL)
        .get("/api/v2/settings/settings/rest-test/pct%2520sign")
        .set("Authorization", auth())
        .trustLocalhost(true)
        .expect(200);
      expect(read.body).toEqual([
        { path: "/settings/rest-test/pct%20sign", key: "marker", value: "pct" },
      ]);

      await request(REST_URL)
        .delete("/api/v2/settings/settings/rest-test/pct%2520sign")
        .set("Authorization", auth())
        .trustLocalhost(true)
        .expect(200);
    });

    it("refuses a path that does not decode to text", async () => {
      await request(REST_URL)
        .get("/api/v2/settings/settings/rest-test/bad%FFbyte")
        .set("Authorization", auth())
        .trustLocalhost(true)
        .expect(400);
    });
  });

  describe("DELETE method (commit aad7c3f8)", () => {
    it("removes a key via DELETE with a body", async () => {
      // Ensure the key exists first so the delete has something to act on.
      await request(REST_URL)
        .put(`/api/v2/settings${TEST_PATH}`)
        .set("Authorization", `Bearer ${key}`)
        .send([{ key: "to-delete", value: "transient" }])
        .trustLocalhost(true)
        .expect(200);

      await request(REST_URL)
        .delete(`/api/v2/settings${TEST_PATH}`)
        .set("Authorization", `Bearer ${key}`)
        .set("Content-Type", "application/json")
        .send([{ key: "to-delete" }])
        .trustLocalhost(true)
        .expect(200);

      // Verify the key is gone.
      await request(REST_URL)
        .get(`/api/v2/settings${TEST_PATH}`)
        .set("Authorization", `Bearer ${key}`)
        .trustLocalhost(true)
        .expect(200)
        .then((response) => {
          const node = response.body.find((n: { key: string }) => n.key === "to-delete");
          expect(node).toBeUndefined();
        });
    });

    it("rejects DELETE with no key and no path (safety net)", async () => {
      // Path-level deletes need either a body (so the intent is explicit)
      // or no body at all — an empty entry in a batch must not silently
      // succeed.
      await request(REST_URL)
        .delete(`/api/v2/settings`)
        .set("Authorization", `Bearer ${key}`)
        .set("Content-Type", "application/json")
        .send([{}])
        .trustLocalhost(true)
        .expect(400);
    });
  });

  // /settings/default/password is the shared secret NRPE, NSCA, NSClient and
  // the web server all fall back to; the core seeds it as sensitive so the
  // masking does not depend on which of those modules is loaded (WEBServer,
  // here, also declares it with add_password). The fixture pins it to
  // "default-password". The read paths must mask it to "***" the way /diff
  // already does, while leaving a non-sensitive sibling key (allowed hosts)
  // untouched. Guards the settings.get -> plaintext-secret disclosure.
  describe("sensitive values are redacted on read", () => {
    it("GET masks a sensitive key but not its neighbours", async () => {
      await request(REST_URL)
        .get("/api/v2/settings/settings/default")
        .set("Authorization", `Bearer ${key}`)
        .trustLocalhost(true)
        .expect(200)
        .then((response) => {
          const password = response.body.find((n: { key: string }) => n.key === "password");
          expect(password).toBeDefined();
          expect(password.value).toEqual("***");
          expect(password.value).not.toContain("default-password");

          const hosts = response.body.find((n: { key: string }) => n.key === "allowed hosts");
          expect(hosts).toBeDefined();
          expect(hosts.value).toEqual("127.0.0.1,::1");
        });
    });

    it("GET /descriptions masks a sensitive key", async () => {
      await request(REST_URL)
        .get("/api/v2/settings/descriptions/settings/default")
        .set("Authorization", `Bearer ${key}`)
        .trustLocalhost(true)
        .expect(200)
        .then((response) => {
          const password = response.body.find((n: { key: string }) => n.key === "password");
          expect(password).toBeDefined();
          expect(password.value).not.toContain("default-password");
        });
    });

    // A default is not masked the way a value is. The fixture has a shared
    // password and no admin row, so WEBServer seeds the row on boot - and it
    // used to register the row's password with the stored hash as its default,
    // which this endpoint then handed to any settings.get role.
    it("GET /descriptions gives no default for a sensitive key", async () => {
      await request(REST_URL)
        .get("/api/v2/settings/descriptions")
        .set("Authorization", `Bearer ${key}`)
        .trustLocalhost(true)
        .expect(200)
        .then((response) => {
          const keys = response.body as { path: string; key: string; type: string; default_value: string }[];
          const admin = keys.find((n) => n.path === "/settings/WEB/server/users/admin" && n.key === "password");
          expect(admin).toBeDefined();
          const leaking = keys
            .filter((n) => n.type === "password" && n.default_value !== "")
            .map((n) => `${n.path}.${n.key}`);
          expect(leaking).toEqual([]);
          expect(JSON.stringify(response.body)).not.toContain("pbkdf2-sha256$");
        });
    });
  });
});
