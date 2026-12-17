/**
 * `[/settings/core] disabled checks` removes single checks from the agent.
 *
 * A disabled check is gone rather than denied: it is not listed, and running
 * it answers exactly as a command nothing provides - for a direct call and for
 * an alias that wraps it. Lifting the entry and reloading brings it back.
 *
 * Runs over REST: the listing is a REST resource, and the reload has to happen
 * inside one long-lived agent. The one-shot client at the end loads its module
 * by name instead of from [/modules], which is a different way into the agent.
 */
import request from "supertest";
import {
  CRITICAL,
  NscpInstance,
  OK,
  REST_URL,
  UNKNOWN,
  executeQuery,
  messageOf,
  putSettings,
  setupQueryNscp,
} from "@fixtures/index";

jest.setTimeout(180_000);

describe("core disabled checks", () => {
  const nscp = new NscpInstance();
  let key: string;

  beforeAll(async () => {
    key = await setupQueryNscp(nscp, "CheckHelpers", {
      "/settings/core": {
        // An exact name in another case, and a wildcard.
        "disabled checks": "Check_Critical , check_w*",
      },
      "/settings/check helpers/alias": {
        tdc_wrapped: "check_critical message=wrapped",
      },
    });
  });

  afterAll(async () => {
    await nscp?.stop();
  });

  async function listQueries(): Promise<string[]> {
    const res = await request(REST_URL)
      .get("/api/v1/queries")
      .set("Authorization", `Bearer ${key}`)
      .trustLocalhost(true)
      .expect(200);
    return (res.body as { name: string }[]).map((q) => q.name.toLowerCase());
  }

  /** Log in again once a reload has brought the REST listener back. */
  async function loginWhenUp(): Promise<string> {
    const deadline = Date.now() + 60_000;
    for (;;) {
      try {
        const res = await request(REST_URL)
          .get("/api/v1/login")
          .auth("admin", "default-password")
          .trustLocalhost(true);
        if (res.status === 200) return res.body.key as string;
      } catch (error) {
        const code = (error as NodeJS.ErrnoException).code || "";
        if (!["ECONNREFUSED", "ECONNRESET", "EPIPE"].includes(code)) throw error;
      }
      if (Date.now() > deadline) throw new Error("REST API did not come back after the reload");
      await new Promise((r) => setTimeout(r, 250));
    }
  }

  /** Wait until the agent has applied reload `generation`, logging in again
   *  when the reload has taken the old session with it. */
  async function waitForReload(generation: number): Promise<void> {
    const deadline = Date.now() + 60_000;
    for (;;) {
      try {
        const res = await request(REST_URL)
          .get("/api/v2/settings/status")
          .set("Authorization", `Bearer ${key}`)
          .trustLocalhost(true);
        if (res.status === 200 && (res.body.reload?.generation as number) >= generation) return;
        if (res.status === 401 || res.status === 403) key = await loginWhenUp();
      } catch {
        // Listener down while the reload restarts it: ask again.
      }
      if (Date.now() > deadline) throw new Error(`reload ${generation} did not finish within 60 s`);
      await new Promise((r) => setTimeout(r, 250));
    }
  }

  it("answers a disabled check as an unknown one", async () => {
    for (const command of ["check_critical", "check_warning"]) {
      const q = await executeQuery(key, command, { message: "x" });
      expect(q.result).toBe(UNKNOWN);
      expect(messageOf(q)).toMatch(/Unknown command/);
      // Not the hint an unloaded module's command gets: CheckHelpers is loaded.
      expect(messageOf(q)).not.toMatch(/not loaded|disabled/);
    }
  });

  it("leaves the module's other commands alone", async () => {
    const q = await executeQuery(key, "check_ok", { message: "still here" });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toContain("still here");
  });

  it("does not list a disabled check", async () => {
    const names = await listQueries();
    expect(names).toContain("check_ok");
    expect(names).not.toContain("check_critical");
    expect(names).not.toContain("check_warning");
  });

  it("is gone for an alias that wraps it too", async () => {
    const q = await executeQuery(key, "tdc_wrapped");
    expect(q.result).toBe(UNKNOWN);
    expect(messageOf(q)).not.toContain("wrapped");
  });

  it("brings the command back when the entry is lifted and the settings reloaded", async () => {
    await putSettings(key, "/settings/core", { "disabled checks": "check_w*" });
    // Saved first: reload re-reads the settings from disk.
    await request(REST_URL)
      .post("/api/v2/settings/command")
      .set("Authorization", `Bearer ${key}`)
      .send({ command: "save" })
      .trustLocalhost(true)
      .expect(200);
    const res = await request(REST_URL)
      .post("/api/v2/settings/command")
      .set("Authorization", `Bearer ${key}`)
      .send({ command: "reload" })
      .trustLocalhost(true)
      .expect(200);
    const generation = res.body.reload_generation as number;
    expect(typeof generation).toBe("number");

    // The reload is scheduled rather than immediate, and takes the listener
    // and its sessions down with it. Wait for the generation the answer
    // names: the command coming back is not enough, as the settings are
    // applied before the listener is restarted, so a query can be answered
    // just before the listener goes away.
    await waitForReload(generation);
    const back = await executeQuery(key, "check_critical", { message: "back" });
    expect(back.result).toBe(CRITICAL);
    expect(messageOf(back)).toContain("back");

    // The entry that stayed is still in force.
    expect((await executeQuery(key, "check_warning")).result).toBe(UNKNOWN);
    expect(await listQueries()).toContain("check_critical");
  });
});

describe("core disabled checks (nscp client)", () => {
  const nscp = new NscpInstance();

  beforeAll(async () => {
    await nscp.configure({
      "/settings/core": { "disabled checks": "check_critical" },
    });
  });

  async function query(command: string, args: string[] = []): Promise<string> {
    const r = await nscp.run(["client", "--module", "CheckHelpers", "--boot", "--query", command, ...args], {
      allowFailure: true,
    });
    return r.all ?? `${r.stdout}\n${r.stderr}`;
  }

  it("is gone for a module loaded by name as well", async () => {
    const gone = await query("check_critical", ["message=tdc-ran"]);
    expect(gone).toContain("No handler for command: check_critical");
    expect(gone).not.toContain("tdc-ran");

    expect(await query("check_ok", ["message=tdc-ran"])).toContain("tdc-ran");
  });
});
