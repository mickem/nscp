/**
 * The docker.containers diagnostics table, end-to-end against the real local
 * docker daemon (the same one the test-suite's testcontainers use).
 *
 * CheckDocker produces the table from a collector thread that lists every
 * container and inspects each one every `containers interval`; the core
 * copies what the collector last produced into each diagnostics round and
 * WEBServer serves the latest round on GET /api/v2/diagnostics/docker.containers
 * (see rest-diagnostics.test.ts for the routes themselves).
 *
 * The suite needs the standard /var/run/docker.sock to exist, which is where
 * the module's default endpoint points. Two containers of its own stand in
 * for a host in trouble: one that sleeps (running) and one that exits with 1
 * right away, which the table must rank first.
 */
import { execFileSync } from "node:child_process";
import * as fs from "fs";
import request from "supertest";
import { NscpInstance, REST_URL, onLinux } from "@fixtures/index";
import { skipDocker, GenericContainer, type StartedTestContainer } from "./src/docker";

jest.setTimeout(300_000);

type Json = Record<string, unknown>;

const DOCKER_SOCKET = "/var/run/docker.sock";
const canRun = !skipDocker() && onLinux && fs.existsSync(DOCKER_SOCKET);
const maybeDescribe = canRun ? describe : describe.skip;

async function login(user: string, password: string): Promise<string> {
  const response = await request(REST_URL)
    .get("/api/v2/login")
    .auth(user, password)
    .trustLocalhost(true)
    .expect(200);
  return response.body.key as string;
}

/** Poll `probe` until it returns a value, or fail after `timeoutMs`. */
async function until<T>(
  what: string,
  probe: () => Promise<T | undefined>,
  timeoutMs = 90_000,
): Promise<T> {
  const deadline = Date.now() + timeoutMs;
  for (;;) {
    const value = await probe();
    if (value !== undefined) return value;
    if (Date.now() > deadline) throw new Error(`Timed out waiting for ${what}`);
    await new Promise((resolve) => setTimeout(resolve, 1_000));
  }
}

maybeDescribe("CheckDocker diagnostics", () => {
  let nscp: NscpInstance;
  let key = "";
  let probe: StartedTestContainer;
  let runningName = "";
  const exitedName = `nscp-diag-exited-${process.pid}-${Date.now()}`;

  /** The live table, once a round holds rows for both of our containers. */
  async function table(): Promise<Json> {
    return until("the docker.containers table with both probe containers", async () => {
      const response = await request(REST_URL)
        .get("/api/v2/diagnostics/docker.containers")
        .set("Authorization", `Bearer ${key}`)
        .trustLocalhost(true);
      if (response.status !== 200) return undefined;
      const body = response.body as Json;
      const names = (body.rows as Json[]).map((r) => r.name);
      return names.includes(runningName) && names.includes(exitedName) ? body : undefined;
    });
  }

  beforeAll(async () => {
    // A long-sleeping container guarantees a known running container, and a
    // container that exits with 1 a known one in trouble. The latter is
    // started with the docker CLI: testcontainers waits for a container to
    // come up, and this one is meant to be down.
    probe = await new GenericContainer("alpine:3").withCommand(["sleep", "600"]).start();
    runningName = probe.getName().replace(/^\//, "");
    execFileSync("docker", ["run", "-d", "--name", exitedName, "alpine:3", "sh", "-c", "exit 1"], {
      stdio: "pipe",
    });

    nscp = new NscpInstance();
    await nscp.configure({
      "/settings/core": { "metrics interval": "1s" },
      "/modules": { WEBServer: "enabled", CheckDocker: "enabled" },
      "/settings/default": { password: "default-password", "allowed hosts": "127.0.0.1,::1" },
      "/settings/core/failed checks": { "capture diagnostics": "true", "diagnostics rows": "50" },
      // The shortest interval the module accepts, so the second round is
      // within the test's patience too.
      "/settings/docker/diagnostics": { containers: "true", "containers interval": "10s" },
      "/settings/WEB/server/roles": { full: "*" },
      "/settings/WEB/server/users/admin": { role: "full", password: "default-password" },
    });
    await nscp.waitForPortFree(8443, { timeoutMs: 30_000 });
    nscp.start();
    await nscp.waitForPort(8443, { timeoutMs: 30_000 });
    key = await login("admin", "default-password");
  });

  afterAll(async () => {
    await nscp?.stop();
    await probe?.stop();
    try {
      execFileSync("docker", ["rm", "-f", exitedName], { stdio: "pipe" });
    } catch {
      // Already gone.
    }
  });

  it("serves the documented columns from CheckDocker", async () => {
    const body = await table();
    expect(body.source).toBe("CheckDocker");
    expect(body.error).toBeUndefined();
    const columns = (body.columns as Json[]).map((c) => [c.name, c.type]);
    expect(columns).toEqual([
      ["name", "string"],
      ["image", "string"],
      ["state", "string"],
      ["status", "string"],
      ["restart_count", "int"],
      ["exit_code", "int"],
      ["oom_killed", "bool"],
      ["started", "timestamp"],
    ]);
    for (const row of body.rows as Json[]) {
      // Never a command line, environment or mount.
      expect(Object.keys(row).sort()).toEqual([
        "exit_code",
        "image",
        "name",
        "oom_killed",
        "restart_count",
        "started",
        "state",
        "status",
      ]);
    }
  });

  it("describes a running container with its inspect details", async () => {
    const rows = (await table()).rows as Json[];
    const row = rows.find((r) => r.name === runningName)!;
    expect(row.image).toBe("alpine:3");
    expect(row.state).toBe("running");
    expect(row.status as string).toMatch(/^Up /);
    expect(row.restart_count).toBe(0);
    expect(row.exit_code).toBe(0);
    expect(row.oom_killed).toBe(false);
    // An ISO timestamp from the last few minutes.
    expect(row.started as string).toMatch(/^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ$/);
    expect(Date.parse(row.started as string)).toBeGreaterThan(Date.now() - 10 * 60_000);
  });

  it("ranks a container that exited with an error before the running ones", async () => {
    const rows = (await table()).rows as Json[];
    const exited = rows.find((r) => r.name === exitedName)!;
    expect(exited.state).toBe("exited");
    expect(exited.status as string).toMatch(/^Exited \(1\)/);
    expect(exited.exit_code).toBe(1);
    expect(exited.oom_killed).toBe(false);
    expect(exited.restart_count).toBe(0);
    const names = rows.map((r) => r.name);
    expect(names.indexOf(exitedName)).toBeLessThan(names.indexOf(runningName));
    // ...and every running container comes after every one that is not.
    const states = rows.map((r) => r.state);
    const firstRunning = states.indexOf("running");
    expect(states.slice(firstRunning).every((s) => s === "running")).toBe(true);
  });

  it("is listed among the sections of the snapshot", async () => {
    await table();
    const response = await request(REST_URL)
      .get("/api/v2/diagnostics")
      .set("Authorization", `Bearer ${key}`)
      .trustLocalhost(true)
      .expect(200);
    const body = response.body as Json;
    expect(body.enabled).toBe(true);
    const section = (body.sections as Json[]).find((s) => s.name === "docker.containers")!;
    expect(section.source).toBe("CheckDocker");
    expect(section.rows as number).toBeGreaterThanOrEqual(2);
  });
});
