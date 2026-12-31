/**
 * System health, served by WEBServer.
 *
 * The core keeps the current state of every check that passes through it -
 * unlike the failed-check log, OK results included, so a check recovers - and
 * /api/v2/health serves the worst of them as the overall status:
 *
 *   GET /api/v2/health            the overall status and the failing checks (health.get)
 *   GET /api/v2/health?all=true   the same with every check
 *
 * An active check is its command and its arguments, so the check that has to
 * fail and recover here is one whose arguments stay the same while the answer
 * changes: check_single_file on a file that grows and shrinks. Several agents,
 * since most of the behaviour is configured.
 */
import * as fs from "fs";
import * as os from "os";
import * as path from "path";
import request from "supertest";

import { NscpInstance, REST_URL } from "@fixtures/index";

jest.setTimeout(300_000);

interface Check {
  id: number;
  name: string;
  command: string;
  kind: string;
  status: number;
  result: string;
  confirmed: boolean;
  previous_result: string | null;
  message: string;
  duration: number;
  arguments: string[];
}
interface Health {
  enabled: boolean;
  state: string;
  status: number;
  result: string;
  revision: number;
  counts: Record<string, number>;
  remove_after: number;
  checks: Check[];
}
interface NscpEvent {
  event: string;
  data: Record<string, string>;
}

type Config = Record<string, Record<string, string>>;

function config(health: Record<string, string>, extra: Config = {}): Config {
  return {
    ...extra,
    "/modules": {
      WEBServer: "enabled",
      CheckHelpers: "enabled",
      CheckDisk: "enabled",
      ...(extra["/modules"] ?? {}),
    },
    "/settings/default": {
      password: "default-password",
      "allowed hosts": "127.0.0.1,::1",
    },
    "/settings/core/health": health,
    "/settings/WEB/server/roles": {
      full: "*",
      reader: "health.get,login.get",
      // May run checks and read the failed-check log, but not the health.
      runner: "queries.execute,failures.list,login.get",
    },
    "/settings/WEB/server/users/admin": { role: "full", password: "default-password" },
    "/settings/WEB/server/users/reader": { role: "reader", password: "reader-password" },
    "/settings/WEB/server/users/runner": { role: "runner", password: "runner-password" },
  };
}

async function login(user: string, password: string): Promise<string> {
  const response = await request(REST_URL).get("/api/v2/login").auth(user, password).trustLocalhost(true).expect(200);
  return response.body.key as string;
}

async function startAgent(
  health: Record<string, string>,
  extra: Config = {},
): Promise<{ nscp: NscpInstance; key: string }> {
  const nscp = new NscpInstance();
  await nscp.configure(config(health, extra));
  await nscp.waitForPortFree(8443, { timeoutMs: 30_000 });
  nscp.start();
  await nscp.waitForPort(8443, { timeoutMs: 30_000 });
  return { nscp, key: await login("admin", "default-password") };
}

async function run(key: string, command: string, args: Record<string, string> = {}): Promise<number> {
  const response = await request(REST_URL)
    .get(`/api/v2/queries/${command}/commands/execute`)
    .query(args)
    .set("Authorization", `Bearer ${key}`)
    .trustLocalhost(true)
    .expect(200);
  return response.body.result as number;
}

async function health(key: string, all = false): Promise<Health> {
  const response = await request(REST_URL)
    .get(`/api/v2/health${all ? "?all=true" : ""}`)
    .set("Authorization", `Bearer ${key}`)
    .trustLocalhost(true)
    .expect(200);
  return response.body as Health;
}

/** The health events the agent has sent so far, oldest first. */
async function healthEvents(key: string): Promise<NscpEvent[]> {
  const response = await request(REST_URL)
    .get("/api/v2/events")
    .set("Authorization", `Bearer ${key}`)
    .trustLocalhost(true)
    .expect(200);
  return (response.body as NscpEvent[]).filter((e) => e.event.startsWith("health:"));
}

/** Poll until `probe` answers something `accept`s, and return it. */
async function until<T>(probe: () => Promise<T>, accept: (value: T) => boolean, timeoutMs = 30_000): Promise<T> {
  const deadline = Date.now() + timeoutMs;
  for (;;) {
    const value = await probe();
    if (accept(value)) return value;
    if (Date.now() > deadline) throw new Error(`Timed out, last seen: ${JSON.stringify(value)}`);
    await new Promise((resolve) => setTimeout(resolve, 250));
  }
}

describe("REST system health", () => {
  describe("with the defaults", () => {
    let nscp: NscpInstance;
    let key: string;
    let scratch: string;
    let file: string;

    beforeAll(async () => {
      scratch = fs.mkdtempSync(path.join(os.tmpdir(), "health-it-"));
      file = path.join(scratch, "watched.log").replace(/\\/g, "/");
      fs.writeFileSync(file, "small\n");
      ({ nscp, key } = await startAgent({}));
    });

    afterAll(async () => {
      await nscp?.stop();
      fs.rmSync(scratch, { recursive: true, force: true });
    });

    const watch = () => run(key, "check_single_file", { file, critical: "size > 100" });

    it("is ok, and tracks nothing, before a check has run", async () => {
      const h = await health(key, true);
      expect(h.enabled).toBe(true);
      expect(h.state).toEqual("ok");
      expect(h.status).toEqual(0);
      expect(h.counts.total).toEqual(0);
      expect(h.remove_after).toEqual(3600);
      expect(h.checks).toEqual([]);
    });

    it("degrades when a check fails, and is restored when the same check passes", async () => {
      expect(await watch()).toEqual(0);
      let h = await health(key);
      expect(h.state).toEqual("ok");
      expect(h.checks).toEqual([]);
      const before = h.revision;

      fs.writeFileSync(file, "x".repeat(500));
      expect(await watch()).toEqual(2);
      h = await health(key);
      expect(h.state).toEqual("degraded");
      expect(h.result).toEqual("CRITICAL");
      expect(h.revision).toBeGreaterThan(before);
      expect(h.counts).toMatchObject({ total: 1, critical: 1, ok: 0 });
      expect(h.checks).toHaveLength(1);
      expect(h.checks[0]).toMatchObject({
        name: "check_single_file",
        kind: "active",
        result: "CRITICAL",
        previous_result: "OK",
        confirmed: true,
      });
      expect(h.checks[0].message).toContain("watched.log");
      expect(h.checks[0].arguments).toContain("critical=size > 100");

      // Failing again is not news.
      const degraded = h.revision;
      expect(await watch()).toEqual(2);
      expect((await health(key)).revision).toEqual(degraded);
      const events = await until(() => healthEvents(key), (e) => e.length >= 1);
      expect(events).toHaveLength(1);
      expect(events[0].event).toEqual("health:degraded");
      expect(events[0].data).toMatchObject({
        status: "CRITICAL",
        previous_status: "OK",
        failing: "check_single_file (CRITICAL)",
        failing_count: "1",
      });

      fs.writeFileSync(file, "small\n");
      expect(await watch()).toEqual(0);
      h = await health(key);
      expect(h.state).toEqual("ok");
      expect(h.checks).toEqual([]);
      expect(h.revision).toBeGreaterThan(degraded);
      const after = await until(() => healthEvents(key), (e) => e.length >= 2);
      expect(after[1].event).toEqual("health:restored");
      expect(after[1].data).toMatchObject({ status: "OK", previous_status: "CRITICAL", reason: "result" });
    });

    it("lists the checks that are fine when asked for all", async () => {
      const h = await health(key, true);
      expect(h.checks.map((c) => [c.name, c.result])).toEqual([["check_single_file", "OK"]]);
    });

    it("takes the worst status, and the same command with other arguments as another check", async () => {
      expect(await run(key, "check_warning", { message: "a" })).toEqual(1);
      expect(await run(key, "check_warning", { message: "b" })).toEqual(1);
      expect((await health(key)).result).toEqual("WARNING");
      expect(await run(key, "check_critical", { message: "c" })).toEqual(2);
      const h = await health(key);
      expect(h.result).toEqual("CRITICAL");
      expect(h.counts).toMatchObject({ ok: 1, warning: 2, critical: 1 });
      expect(h.checks.map((c) => c.name)).toEqual(["check_critical", "check_warning", "check_warning"]);
    });

    it("does not count a check that another check runs", async () => {
      const before = (await health(key)).counts.total;
      await run(key, "check_multi", { command: "check_critical message=inner" });
      const h = await health(key);
      expect(h.counts.total).toEqual(before + 1);
      expect(h.checks.filter((c) => c.message.includes("inner")).map((c) => c.name)).toEqual(["check_multi"]);
    });

    it("counts a forwarded check under its alias, whatever source it is sent as", async () => {
      // The result is counted when the wrapped command runs, so a `source`
      // that is not this host does not make it look relayed. What
      // check_and_forward answers itself is whether the forwarding worked.
      expect(
        await run(key, "check_and_forward", {
          command: "check_critical",
          arguments: "message=forwarded",
          alias: "fwd",
          channel: "noop",
          source: "some-other-host",
        }),
      ).toEqual(0);
      const h = await health(key, true);
      expect(h.checks.filter((c) => c.message.includes("forwarded")).map((c) => [c.name, c.result])).toEqual([
        ["fwd", "CRITICAL"],
      ]);
      expect(h.checks.filter((c) => c.name === "check_and_forward").map((c) => c.result)).toEqual(["OK"]);
    });

    it("needs a grant of its own", async () => {
      const get = async (token?: string) => {
        const pending = request(REST_URL).get("/api/v2/health").trustLocalhost(true);
        return (await (token ? pending.set("Authorization", `Bearer ${token}`) : pending)).status;
      };
      expect(await get()).toEqual(403);
      expect(await get(await login("runner", "runner-password"))).toEqual(403);
      expect(await get(await login("reader", "reader-password"))).toEqual(200);
    });

    it("is listed in the API index and refuses a value it does not know", async () => {
      const index = await request(REST_URL)
        .get("/api/v2")
        .set("Authorization", `Bearer ${key}`)
        .trustLocalhost(true)
        .expect(200);
      expect(index.body.health_url).toMatch(/\/api\/v2\/health$/);
      await request(REST_URL)
        .get("/api/v2/health?all=maybe")
        .set("Authorization", `Bearer ${key}`)
        .trustLocalhost(true)
        .expect(400);
    });
  });

  describe("with checks that stop reporting", () => {
    let nscp: NscpInstance;
    let key: string;

    beforeAll(async () => {
      ({ nscp, key } = await startAgent({ "remove after": "3s" }));
    });

    afterAll(async () => {
      await nscp?.stop();
    });

    it("removes them, and is restored", async () => {
      expect(await run(key, "check_critical", { message: "gone" })).toEqual(2);
      expect((await health(key)).state).toEqual("degraded");
      const h = await until(
        () => health(key, true),
        (v) => v.counts.total === 0,
      );
      expect(h.state).toEqual("ok");
      const events = await until(() => healthEvents(key), (e) => e.length >= 2);
      expect(events[1].event).toEqual("health:restored");
      expect(events[1].data).toMatchObject({ reason: "removed", check: "check_critical" });
    });
  });

  describe("with a scheduled check", () => {
    let nscp: NscpInstance;
    let key: string;

    beforeAll(async () => {
      ({ nscp, key } = await startAgent(
        {},
        {
          "/modules": { Scheduler: "enabled" },
          "/settings/scheduler/schedules/heartbeat": {
            command: "check_critical message=scheduled",
            interval: "1s",
            channel: "NOWHERE",
          },
        },
      ));
    });

    afterAll(async () => {
      await nscp?.stop();
    });

    it("counts it once, under the alias of the schedule", async () => {
      await until(
        () => health(key, true),
        (v) => v.counts.total > 0,
      );
      // Time for the submission, and for further rounds.
      await new Promise((resolve) => setTimeout(resolve, 3_000));
      const h = await health(key, true);
      expect(h.checks.map((c) => [c.name, c.command, c.kind, c.result])).toEqual([
        ["heartbeat", "check_critical", "active", "CRITICAL"],
      ]);
    });
  });

  describe("switched off", () => {
    let nscp: NscpInstance;
    let key: string;

    beforeAll(async () => {
      ({ nscp, key } = await startAgent({ enabled: "false" }));
    });

    afterAll(async () => {
      await nscp?.stop();
    });

    it("says so, and never that all is well", async () => {
      await run(key, "check_critical");
      const h = await health(key, true);
      expect(h.enabled).toBe(false);
      expect(h.state).toEqual("disabled");
      expect(h.result).toEqual("UNKNOWN");
      expect(h.checks).toEqual([]);
    });
  });
});
