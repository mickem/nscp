/**
 * The registered default of a key is not masked the way its value is, so a
 * password key must not have one.
 *
 * An agent with a shared password under /settings/default and no admin user
 * section has its admin user seeded by WEBServer on boot. WEBServer registers
 * that user's `password` key with the stored hash as the default, and
 * GET /api/v2/settings/descriptions used to return the hash in `default_value`,
 * beside a `value` of "***", to any role holding settings.get. The descriptions
 * now leave out the default of a key whose value they mask.
 *
 * The shared REST fixture writes the admin section itself, so nothing is
 * seeded there: this suite configures its own agent without one.
 */
import * as fs from "fs";
import request from "supertest";
import { NscpInstance, REST_URL } from "@fixtures/index";

interface KeyDescription {
  path: string;
  key: string;
  type: string;
  value?: string;
  default_value: string;
}

describe("a password key is described without a default", () => {
  const PASSWORD = "default-password";
  let nscp: NscpInstance;
  let keys: KeyDescription[];

  beforeAll(async () => {
    nscp = new NscpInstance();
    // Written as a file rather than with configure(): that runs `nscp settings
    // --set` once per key, which loads WEBServer and saves the admin section it
    // seeds, and an agent that finds the section on disk seeds nothing.
    fs.writeFileSync(
      nscp.settingsFile,
      [
        "[/modules]",
        "WEBServer = enabled",
        "",
        "[/settings/default]",
        `password = ${PASSWORD}`,
        "allowed hosts = 127.0.0.1,::1",
        "",
      ].join("\n"),
    );
    await nscp.waitForPortFree(8443, { timeoutMs: 30_000 });
    nscp.start();
    await nscp.waitForPort(8443, { timeoutMs: 30_000 });

    const response = await request(REST_URL)
      .get("/api/v2/settings/descriptions")
      .auth("admin", PASSWORD)
      .trustLocalhost(true)
      .expect(200);
    keys = response.body;
  }, 90_000);

  afterAll(async () => {
    await nscp?.stop();
  });

  it("seeds the admin user and masks its password", () => {
    const admin = keys.find(
      (n) => n.path === "/settings/WEB/server/users/admin" && n.key === "password",
    );
    expect(admin).toBeDefined();
    expect(admin?.type).toEqual("password");
    expect(admin?.value).toEqual("***");
  });

  it("gives no default for any password key", () => {
    const leaking = keys
      .filter((n) => n.type === "password" && n.default_value !== "")
      .map((n) => `${n.path}.${n.key}`);
    expect(leaking).toEqual([]);
  });

  it("carries no stored hash anywhere in the response", () => {
    // A stored hash, not the "pbkdf2-sha256$..." a description mentions.
    expect(JSON.stringify(keys)).not.toMatch(/pbkdf2-sha256\$\d+\$/);
    expect(JSON.stringify(keys)).not.toContain(PASSWORD);
  });
});
