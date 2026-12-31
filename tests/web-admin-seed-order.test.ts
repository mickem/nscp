/**
 * The built-in `admin` web user is seeded from /settings/default/password, and
 * the order the configuration is written in must not decide whether that
 * works.
 *
 * WEBServer seeds the row whenever it loads and finds no
 * [/settings/WEB/server/users/admin] section - and `nscp settings --set`
 * loads the enabled modules too. Enabling the module *before* writing the
 * password therefore ran the seed with an empty password: the role was stored,
 * the (empty) password was not, and the section was saved. From then on the
 * section existed, so no later start seeded it, and admin was refused with 403
 * whatever /settings/default/password said.
 *
 * The seed now leaves the section alone until there is a password to put in
 * it. A section that already lacks a password is NOT filled in from the shared
 * one - the agent says so in its log instead (second case below).
 */
import * as fs from "fs";
import request from "supertest";
import { NscpInstance, iniValue, storedHashMatches } from "@fixtures/index";

jest.setTimeout(120_000);

const ADMIN = "/settings/WEB/server/users/admin";
const PASSWORD = "default-password";

const set = (nscp: NscpInstance, path: string, key: string, value: string) =>
  nscp.run(["settings", "--path", path, "--key", key, "--set", value]);

const hasSection = (nscp: NscpInstance, section: string) =>
  fs
    .readFileSync(nscp.settingsFile, "utf8")
    .split(/\r?\n/)
    .some((line) => line.trim() === `[${section}]`);

/** Start the agent on a port of our own (HTTPS, on the certificate it generates). */
async function serve(nscp: NscpInstance, port: number): Promise<void> {
  await set(nscp, "/settings/WEB/server", "port", String(port));
  await nscp.waitForPortFree(port, { timeoutMs: 30_000 });
  nscp.start();
  await nscp.waitForPort(port, { timeoutMs: 30_000 });
}

const login = (port: number, user: string, password: string) =>
  request(`https://127.0.0.1:${port}`)
    .get("/api/v2/login")
    .auth(user, password)
    .trustLocalhost(true);

describe("WEBServer admin seeding does not depend on the order settings are written in", () => {
  it("module enabled before the password: admin still logs in with the shared password", async () => {
    const port = 18471;
    const nscp = new NscpInstance();

    await set(nscp, "/modules", "WEBServer", "enabled");
    await set(nscp, "/settings/default", "password", PASSWORD);
    // The two loads so far had no password to seed from, and must not have
    // left a row behind for the later ones to trip over.
    expect(hasSection(nscp, ADMIN)).toBe(false);
    await set(nscp, "/settings/default", "allowed hosts", "127.0.0.1");

    // Never a role on its own. (This last load did have the password, so it
    // may well have seeded the whole row - which is fine, if it is whole.)
    if (hasSection(nscp, ADMIN)) {
      expect(storedHashMatches(iniValue(nscp.settingsFile, ADMIN, "password"), PASSWORD)).toBe(
        true,
      );
    }

    await serve(nscp, port);
    try {
      const ok = await login(port, "admin", PASSWORD);
      expect(ok.status).toBe(200);
      expect(ok.body.user).toBe("admin");

      const wrong = await login(port, "admin", "not-the-password");
      expect(wrong.status).toBe(403);
    } finally {
      await nscp.stop();
    }
  });

  it("an admin section without a password is left as it is, and the log says why login fails", async () => {
    const port = 18472;
    const nscp = new NscpInstance();

    // What an agent from before the fix left behind.
    await set(nscp, ADMIN, "role", "full");
    await set(nscp, "/modules", "WEBServer", "enabled");
    await set(nscp, "/settings/default", "password", PASSWORD);
    await set(nscp, "/settings/default", "allowed hosts", "127.0.0.1");
    expect(iniValue(nscp.settingsFile, ADMIN, "password") ?? "").toBe("");

    await serve(nscp, port);
    try {
      const res = await login(port, "admin", PASSWORD);
      expect(res.status).toBe(403);
      expect(nscp.capturedStdout() + nscp.capturedStderr()).toContain(
        "WEB user 'admin' has no password and cannot log in",
      );
    } finally {
      await nscp.stop();
    }

    // The documented way out.
    await nscp.run(["web", "password", "--set", PASSWORD, "--only-web"]);
    expect(storedHashMatches(iniValue(nscp.settingsFile, ADMIN, "password"), PASSWORD)).toBe(true);
  });
});
