/**
 * A reload asked for over REST is queued: the request is answered before
 * anything has been applied, by a module that is itself about to be reloaded.
 * So the agent counts its reloads, and the answer says which count to wait
 * for:
 *
 *   POST /api/v2/settings/command {command: "reload"} -> {reload_generation: N}
 *   GET  /api/v2/settings/status -> {reload: {generation, failed, raced, ...}}
 *
 * The reload has been applied once `reload.generation` has reached N. This is
 * what the web UI's Save and reload waits for before it lets go of its
 * spinner and enables Test connection.
 *
 * Runs over REST: it is the REST contract being tested, inside one
 * long-lived agent.
 */
import request from "supertest";
import {
  NscpInstance,
  OK,
  REST_URL,
  UNKNOWN,
  executeQuery,
  messageOf,
  pbkdf2StoredForm,
  setupQueryNscp,
} from "@fixtures/index";

jest.setTimeout(180_000);

const ALIASES = "/settings/check helpers/alias";

interface ReloadStatus {
  generation: number;
  requested: number;
  finished: number;
  scope: string;
  success: boolean;
  failed: string[];
  raced: string[];
}

describe("reload over REST", () => {
  const nscp = new NscpInstance();
  let key: string;
  // How often the session was lost to a reload and had to be replaced.
  let logins = 0;

  beforeAll(async () => {
    // A stored hash, as `nscp web install` writes it. A cleartext password
    // is salted afresh every time WEBServer loads, which invalidates every
    // session at each reload; with a hash the session a browser holds is
    // carried over, and that is the client this contract is for.
    key = await setupQueryNscp(nscp, "CheckHelpers", {
      "/settings/WEB/server/users/admin": {
        role: "full",
        password: pbkdf2StoredForm("default-password"),
      },
    });
  });

  afterAll(async () => {
    await nscp?.stop();
  });

  async function login(): Promise<string | undefined> {
    try {
      const res = await request(REST_URL)
        .get("/api/v1/login")
        .auth("admin", "default-password")
        .trustLocalhost(true);
      return res.status === 200 ? (res.body.key as string) : undefined;
    } catch {
      return undefined;
    }
  }

  /**
   * The reload status, or undefined while the agent cannot say: the reload
   * restarts the listener that answers this. A client has to put up with
   * that; it should not have to log in again, which the last test checks.
   */
  async function reloadStatus(): Promise<ReloadStatus | undefined> {
    try {
      const res = await request(REST_URL)
        .get("/api/v2/settings/status")
        .set("Authorization", `Bearer ${key}`)
        .trustLocalhost(true);
      if (res.status === 200) return res.body.reload as ReloadStatus;
      if (res.status === 403) {
        const fresh = await login();
        if (fresh) {
          key = fresh;
          logins++;
        }
      }
    } catch {
      // Listener down: ask again.
    }
    return undefined;
  }

  async function currentStatus(): Promise<ReloadStatus> {
    const deadline = Date.now() + 60_000;
    for (;;) {
      const status = await reloadStatus();
      if (status) return status;
      if (Date.now() > deadline) throw new Error("no settings status within 60 s");
      await new Promise((r) => setTimeout(r, 100));
    }
  }

  async function command(name: string): Promise<request.Response> {
    return request(REST_URL)
      .post("/api/v2/settings/command")
      .set("Authorization", `Bearer ${key}`)
      .send({ command: name })
      .trustLocalhost(true);
  }

  /** Ask for a reload and wait for the generation the answer names. */
  async function reloadAndWait(): Promise<ReloadStatus> {
    const res = await command("reload");
    expect(res.status).toBe(200);
    expect(res.body.status).toBe("success");
    const waitFor = res.body.reload_generation as number;
    expect(typeof waitFor).toBe("number");

    const deadline = Date.now() + 60_000;
    for (;;) {
      const status = await reloadStatus();
      if (status && status.generation >= waitFor) return status;
      if (Date.now() > deadline) throw new Error(`reload ${waitFor} did not finish within 60 s`);
      await new Promise((r) => setTimeout(r, 100));
    }
  }

  it("reports the reload count with the settings status", async () => {
    const res = await request(REST_URL)
      .get("/api/v2/settings/status")
      .set("Authorization", `Bearer ${key}`)
      .trustLocalhost(true)
      .expect(200);

    expect(typeof res.body.has_changed).toBe("boolean");
    // The test agent owns its configuration file, so a save can work and
    // nothing is staged. (An agent that may not write it answers false, with
    // the file and the reason in `read_only`.)
    expect(res.body.writable).toBe(true);
    expect(res.body.read_only).toBeUndefined();
    const reload = res.body.reload as ReloadStatus;
    expect(typeof reload.generation).toBe("number");
    expect(reload.requested).toBeGreaterThanOrEqual(reload.generation);
    expect(reload.failed).toEqual([]);
    expect(reload.raced).toEqual([]);
  });

  it("names a generation to wait for, and reaches it", async () => {
    const before = await currentStatus();

    const after = await reloadAndWait();

    expect(after.generation).toBeGreaterThan(before.generation);
    expect(after.scope).toBe("service");
    expect(after.success).toBe(true);
    expect(after.failed).toEqual([]);
    expect(after.finished).toBeGreaterThan(0);
  });

  it("has applied the new settings by the time the generation is reached", async () => {
    expect((await executeQuery(key, "tsr_new")).result).toBe(UNKNOWN);

    await request(REST_URL)
      .put("/api/v2/settings")
      .set("Authorization", `Bearer ${key}`)
      .send({ path: ALIASES, key: "tsr_new", value: "check_ok message=applied" })
      .trustLocalhost(true)
      .expect(200);
    expect((await command("save")).status).toBe(200);
    await reloadAndWait();

    // Asked once, with no retry: this is the Test connection a user clicks
    // the moment the button is enabled.
    const result = await executeQuery(key, "tsr_new");
    expect(result.result).toBe(OK);
    expect(messageOf(result)).toContain("applied");
  });

  it("counts every reload", async () => {
    const first = await reloadAndWait();
    const second = await reloadAndWait();
    expect(second.generation).toBeGreaterThan(first.generation);
  });

  it("still refuses a command it does not know", async () => {
    expect((await command("explode")).status).toBe(404);
  });

  it("kept the session through every reload", () => {
    expect(logins).toBe(0);
  });
});
