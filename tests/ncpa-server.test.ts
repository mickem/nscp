/**
 * NCPAServer: the Nagios NCPA HTTP API on port 5693, driven over HTTPS the way
 * check_ncpa.py drives it (GET /api/<node path>/<arg>/<arg>?token=...&check=1),
 * without Docker. Covers the token gate (primary, backup, wrong, missing, none
 * configured), the XI wizard's `/testconnect/`, the `plugins/` node (listing,
 * dispatch, argument handling and the `allow arguments` / `plugins` policies),
 * the built-in node tree (cpu, memory, disk, interface, services, processes,
 * system, user: walks, checks, units, aggregate), `nscp ncpa install`, the
 * NCPA error shapes, a POST form body, `allowed hosts`, `bind to`, the refusal to serve the token in
 * clear when there is no certificate (and plain HTTP when asked for it), and
 * the hashed form of the token that `nscp ncpa token --set` stores.
 *
 * NCPA answers authentication and lookup failures with HTTP 200 and a JSON
 * body (check_ncpa.py turns `{"error": ...}` into CRITICAL). A host outside
 * `allowed hosts` gets no answer at all: its connection is dropped as it is
 * accepted, before the TLS handshake.
 */
import { execFileSync, spawn } from "child_process";
import * as fs from "fs";
import * as net from "net";
import * as os from "os";
import * as path from "path";
import request from "supertest";
import {
  NscpInstance,
  OK,
  executeQuery,
  iniValue,
  isStoredHash,
  onDarwin,
  onWindows,
  pbkdf2StoredForm,
  setupQueryNscp,
  storedHashMatches,
} from "@fixtures/index";

jest.setTimeout(900_000);

const PORT = 5693;
const URL = `https://127.0.0.1:${PORT}`;
const TOKEN = "ncpa-primary-token";
const BACKUP = "ncpa-backup-token";
// Where CheckSystem's fact sets are switched on; system/* reads the `os` set.
const FACTS = onWindows ? "/settings/system/windows/facts" : "/settings/system/unix/facts";
// On Windows the external scripts are .bat files run as `cmd /c <path>`, as
// in the other suites: a command line with no path in it is started with
// CreateProcess("cmd ..."), which does not search PATH for `cmd`.
const winScripts = onWindows ? fs.mkdtempSync(path.join(os.tmpdir(), "nscp-ncpa-")) : "";
function winScript(name: string, body: string): string {
  const file = path.join(winScripts, `${name}.bat`);
  fs.writeFileSync(file, `@echo off\r\n${body}\r\n`);
  return `cmd /c ${file}`;
}
const SCRIPT = "ncpa_echo";
const SCRIPT_COMMAND = onWindows
  ? winScript(SCRIPT, "echo script-output")
  : "/bin/echo script-output";
// Prints its first two arguments, to see what order they arrive in.
const ARGS_SCRIPT = "ncpa_args";
const ARGS_COMMAND = onWindows
  ? `${winScript(ARGS_SCRIPT, "echo first=%1 second=%2")} $ARG1$ $ARG2$`
  : "/bin/echo first=$ARG1$ second=$ARG2$";
// Takes a few seconds, like an external script near its timeout.
const SLOW_SCRIPT = "ncpa_slow";
const SLOW_COMMAND = onWindows
  ? winScript(SLOW_SCRIPT, "ping -n 4 127.0.0.1 >nul")
  : "/bin/sleep 3";
const ALIAS = "ncpa_alias";

type Settings = Record<string, Record<string, string | number | boolean>>;

/** Configure from scratch and start an agent serving NCPA; resolves once it listens. */
async function startNcpa(
  server: Record<string, string | number | boolean>,
  extra: Settings = {},
  // Other ports the agent will bind, waited free first (the REST suites share 8443).
  alsoBinds: number[] = [],
): Promise<NscpInstance> {
  const nscp = new NscpInstance();
  await nscp.configure({
    "/modules": { NCPAServer: "enabled", CheckHelpers: "enabled", CheckExternalScripts: "enabled" },
    "/settings/default": { "allowed hosts": "127.0.0.1,::1" },
    "/settings/external scripts": { "allow arguments": true },
    "/settings/external scripts/scripts": {
      [SCRIPT]: SCRIPT_COMMAND,
      [ARGS_SCRIPT]: ARGS_COMMAND,
      [SLOW_SCRIPT]: SLOW_COMMAND,
    },
    // A query alias: the registry lists these apart from the queries.
    "/settings/check helpers/alias": { [ALIAS]: "check_ok message=via-alias" },
    // The suite probes wrong tokens on purpose.
    "/settings/NCPA/server": { "auth rate limit max failures": 0, ...server },
    ...extra,
  });
  for (const port of [PORT, ...alsoBinds]) await nscp.waitForPortFree(port, { timeoutMs: 30_000 });
  nscp.start();
  await nscp.waitForPort(PORT, { timeoutMs: 30_000 });
  return nscp;
}

const get = (target: string) => request(URL).get(target).trustLocalhost(true);

/** Poll the agent's output until `text` shows up (or give up after 30 s). */
async function waitForLog(nscp: NscpInstance, text: string): Promise<void> {
  const deadline = Date.now() + 30_000;
  while (Date.now() < deadline && !nscp.capturedStdout().includes(text)) {
    await new Promise((r) => setTimeout(r, 250));
  }
}

describe("NCPA server", () => {
  describe("with a token and the defaults", () => {
    let nscp: NscpInstance;

    beforeAll(async () => {
      nscp = await startNcpa({ token: TOKEN, "backup token": BACKUP });
    });

    afterAll(async () => {
      await nscp?.stop();
    });

    it("refuses a wrong token with the NCPA error body", async () => {
      const res = await get("/api/plugins?token=wrong").expect(200);
      expect(res.body).toEqual({ error: "Incorrect credentials given." });
    });

    it("refuses a missing token the same way", async () => {
      const res = await get("/api/plugins/check_ok?check=1").expect(200);
      expect(res.body).toEqual({ error: "Incorrect credentials given." });
    });

    it("never echoes the token back", async () => {
      const res = await get(`/api/plugins/no_such_plugin?token=${TOKEN}`).expect(200);
      expect(res.text).not.toContain(TOKEN);
    });

    it("logs one refused request per address per minute, not one per request", async () => {
      // A host in allowed hosts looping wrong tokens could otherwise fill the
      // log at wire speed. The refusals above and these all fall in the same
      // minute, so the whole suite so far has produced exactly one line.
      for (let i = 0; i < 10; i++) {
        await get(`/api/plugins?token=wrong-${i}`).expect(200);
      }
      const lines = nscp
        .capturedStdout()
        .split(/\r?\n/)
        .filter((l) => l.includes("NCPA: rejected request from"));
      expect(lines).toHaveLength(1);
    });

    it("lists the registered queries under plugins", async () => {
      const res = await get(`/api/plugins?token=${TOKEN}`).expect(200);
      expect(res.headers["content-type"]).toContain("application/json");
      expect(Array.isArray(res.body.plugins)).toBe(true);
      expect(res.body.plugins).toEqual(
        expect.arrayContaining(["check_ok", "check_critical", SCRIPT]),
      );
      expect([...res.body.plugins].sort()).toEqual(res.body.plugins);
    });

    it("lists the plugins node at the root too", async () => {
      const res = await get(`/api?token=${TOKEN}`).expect(200);
      expect(res.body.root.plugins).toEqual(expect.arrayContaining(["check_ok"]));
    });

    it("runs a check in check mode (the trailing slash check_ncpa adds is ignored)", async () => {
      const res = await get(
        `/api/plugins/check_critical/?token=${TOKEN}&check=1&delta=False&units=G`,
      ).expect(200);
      expect(res.body.returncode).toBe(2);
      expect(typeof res.body.stdout).toBe("string");
    });

    it("runs a check without check=1 as well, as NCPA does for plugins", async () => {
      const res = await get(`/api/plugins/check_ok?token=${TOKEN}`).expect(200);
      expect(res.body.returncode).toBe(0);
    });

    it("accepts check=true as a valued boolean", async () => {
      const res = await get(`/api/plugins/check_ok?token=${TOKEN}&check=true`).expect(200);
      expect(res.body.returncode).toBe(0);
    });

    it("accepts the backup token", async () => {
      const res = await get(`/api/plugins/check_ok?token=${BACKUP}&check=1`).expect(200);
      expect(res.body.returncode).toBe(0);
    });

    it("refuses path arguments while allow arguments is false", async () => {
      const res = await get(`/api/plugins/check_warning/hello?token=${TOKEN}&check=1`).expect(200);
      expect(res.body.returncode).toBe(3);
      expect(res.body.stdout).toContain("Arguments are not allowed");
    });

    it("refuses args= parameters while allow arguments is false", async () => {
      const res = await get(`/api/plugins/check_warning?token=${TOKEN}&check=1&args=hello`).expect(
        200,
      );
      expect(res.body.returncode).toBe(3);
      expect(res.body.stdout).toContain("Arguments are not allowed");
    });

    it("answers an unknown plugin like NCPA, in list and in check mode", async () => {
      const walk = await get(`/api/plugins/no_such_plugin?token=${TOKEN}`).expect(200);
      expect(walk.body.error).toMatchObject({
        code: 100,
        plugin: "no_such_plugin",
        message: "The plugin requested does not exist.",
        path: "/api/plugins/no_such_plugin",
      });
      const check = await get(`/api/plugins/no_such_plugin?token=${TOKEN}&check=1`).expect(200);
      expect(check.body).toEqual({
        returncode: 3,
        stdout: "UNKNOWN: The plugin (no_such_plugin) requested does not exist.",
      });
    });

    it("answers a node that is not served as a missing node", async () => {
      // NCPA's Windows event log node, which this does not serve.
      const res = await get(`/api/logs?token=${TOKEN}&check=1`).expect(200);
      expect(res.body.returncode).toBe(3);
      expect(res.body.stdout).toContain("The node (logs) requested does not exist.");
    });

    it("hints at the node a missing name is close to, as NCPA 3.5 does", async () => {
      const check = await get(`/api/cpus?token=${TOKEN}&check=1`).expect(200);
      expect(check.body).toEqual({
        returncode: 3,
        stdout: "UNKNOWN: The node (cpus) requested does not exist. You may be trying to access the 'cpu' node.",
      });
      const list = await get(`/api/cpus?token=${TOKEN}`).expect(200);
      expect(list.body.error.message).toBe(
        "The node requested does not exist. You may be trying to access the 'cpu' node.",
      );
    });

    it("answers the XI wizard's connection test, in NCPA's words", async () => {
      expect((await get(`/testconnect/?token=${TOKEN}`).expect(200)).body).toEqual({
        value: "Success.",
      });
      expect((await get(`/testconnect?token=${BACKUP}`).expect(200)).body).toEqual({
        value: "Success.",
      });
      expect((await get("/testconnect/?token=wrong").expect(200)).body).toEqual({
        error: "Bad token.",
      });
      await get(`/testconnectx?token=${TOKEN}`).expect(404);
    });

    it("takes the token and parameters from a POST form body", async () => {
      const res = await request(URL)
        .post("/api/plugins/check_critical")
        .trustLocalhost(true)
        .type("form")
        .send({ token: TOKEN, check: "1" })
        .expect(200);
      expect(res.body.returncode).toBe(2);
    });

    it("runs an external script", async () => {
      const res = await get(`/api/plugins/${SCRIPT}?token=${TOKEN}&check=1`).expect(200);
      expect(res.body).toEqual({ returncode: 0, stdout: "script-output" });
    });

    it("lists and runs query aliases", async () => {
      const list = await get(`/api/plugins?token=${TOKEN}`).expect(200);
      expect(list.body.plugins).toContain(ALIAS);
      const res = await get(`/api/plugins/${ALIAS}?token=${TOKEN}&check=1`).expect(200);
      expect(res.body.returncode).toBe(0);
      expect(res.body.stdout).toContain("via-alias");
    });

    it("keeps answering while a slow check runs", async () => {
      // Checks used to run on the listener's only thread: one slow external
      // script stalled every other poll on the port.
      const slow = get(`/api/plugins/${SLOW_SCRIPT}?token=${TOKEN}&check=1`).then((r) => r);
      await new Promise((r) => setTimeout(r, 300));
      const started = Date.now();
      const fast = await get(`/api/plugins/check_ok?token=${TOKEN}&check=1`).expect(200);
      const elapsed = Date.now() - started;
      expect(fast.body.returncode).toBe(0);
      expect(elapsed).toBeLessThan(1500);
      expect((await slow).body.returncode).toBe(0);
    });

    it("does not answer outside /api", async () => {
      await get(`/apix?token=${TOKEN}`).expect(404);
    });
  });

  // The built-in tree is answered by the agent's checks (check_cpu,
  // check_drivesize, check_network, ...) and the `os`
  // facts. The expected shapes and lines are those of a real NCPA 3.1.2 agent,
  // captured under fixtures/ncpa-golden.
  describe("the built-in tree", () => {
    let nscp: NscpInstance;
    const SYSTEM = "CheckSystem";

    /**
     * On Windows the collector measures a process between two of its ticks:
     * until the second one, the agent's own CPU use is left out as not known.
     */
    async function ownCpuIsKnown(): Promise<boolean> {
      const res = await get(`/api/processes?token=${TOKEN}`);
      const rows = (res.body.processes ?? []) as { name: string; cpu_percent?: unknown }[];
      const exe = onWindows ? "nscp.exe" : "nscp";
      return rows.some((p) => p.name === exe && p.cpu_percent !== undefined);
    }

    /** Poll until the collectors have warmed up and the first facts round ran. */
    async function waitForTree(): Promise<void> {
      const deadline = Date.now() + 60_000;
      while (Date.now() < deadline) {
        // Each part has its own source: memory answers at once, while the CPU
        // collector needs its first samples (on Windows, after PDH opens).
        const mem = await get(`/api/memory/virtual/total?token=${TOKEN}`);
        const cpu = await get(`/api/cpu/count?token=${TOKEN}`);
        const sys = await get(`/api/system?token=${TOKEN}`);
        const net = await get(`/api/interface?token=${TOKEN}`);
        if (
          mem.body.total !== undefined &&
          cpu.body.count !== undefined &&
          sys.body.system?.system !== undefined &&
          Object.keys(net.body.interface ?? {}).length > 0 &&
          (!onWindows || (await ownCpuIsKnown()))
        )
          return;
        await new Promise((r) => setTimeout(r, 500));
      }
      throw new Error(
        "the NCPA tree never got its data: the collectors or the os facts did not answer",
      );
    }

    beforeAll(async () => {
      nscp = await startNcpa(
        { token: TOKEN },
        {
          "/modules": {
            NCPAServer: "enabled",
            CheckHelpers: "enabled",
            CheckExternalScripts: "enabled",
            [SYSTEM]: "enabled",
            CheckSecurity: "enabled",
            CheckDisk: "enabled",
          },
          [FACTS]: { os: "true" },
          "/settings/disk/facts": { "storage.volumes": "true" },
          // The processes' CPU use is the collector's on Windows.
          ...(onWindows ? { "/settings/system/windows": { "process cpu": true } } : {}),
        },
      );
      await waitForTree();
    });

    afterAll(async () => {
      await nscp.stop();
    });

    it("lists the tree and the plugins at the root", async () => {
      const res = await get(`/api?token=${TOKEN}`).expect(200);
      expect(Object.keys(res.body)).toEqual(["root"]);
      // NCPA's root on Linux (golden root-keys.json).
      expect(Object.keys(res.body.root).sort()).toEqual([
        "cpu",
        "disk",
        "interface",
        "memory",
        "plugins",
        "processes",
        "services",
        "system",
        "user",
      ]);
      expect(res.body.root.plugins).toContain("check_ok");
      // Where NCPA lists it: after interface.
      const keys = Object.keys(res.body.root);
      expect(keys.indexOf("plugins")).toBe(keys.indexOf("interface") + 1);
    });

    it("refuses a check on the root and on a node without a check, as NCPA does", async () => {
      const root = await get(`/api?token=${TOKEN}&check=1`).expect(200);
      expect(root.body).toEqual({
        returncode: 3,
        stdout: "UNKNOWN: Unable to run check on node without check method. Requested 'root' node.",
      });
      const cpu = await get(`/api/cpu?token=${TOKEN}&check=1`).expect(200);
      expect(cpu.body.stdout).toBe(
        "UNKNOWN: Unable to run check on node without check method. Requested 'cpu' node.",
      );
    });

    it("walks cpu as per-core lists", async () => {
      const res = await get(`/api/cpu?token=${TOKEN}`).expect(200);
      const cpu = res.body.cpu;
      expect(Object.keys(cpu)).toEqual(["count", "idle", "percent", "system", "user"]);
      const cores = cpu.count[0][0];
      expect(cores).toBe(os.cpus().length);
      expect(cpu.count[1]).toBe("cores");
      for (const key of ["idle", "percent", "system", "user"]) {
        expect(cpu[key][0]).toHaveLength(cores);
        expect(cpu[key][1]).toBe("%");
      }
    });

    it("checks cpu/percent per core, and as one value with aggregate=avg", async () => {
      const each = await get(
        `/api/cpu/percent/?token=${TOKEN}&check=1&warning=101&critical=102`,
      ).expect(200);
      expect(each.body.returncode).toBe(0);
      expect(each.body.stdout).toMatch(/^OK: Percent was \d+\.\d\d %/);
      expect(each.body.stdout).toContain(os.cpus().length > 1 ? "'percent_0'=" : "'percent'=");
      // What the Nagios XI wizard sends.
      const avg = await get(
        `/api/cpu/percent/?token=${TOKEN}&check=1&warning=101&critical=102&aggregate=avg`,
      ).expect(200);
      expect(avg.body.stdout).toMatch(
        /^OK: Percent was \d+\.\d\d % \| 'percent'=\d+\.\d\d%;101;102;$/,
      );
    });

    it("trips a threshold", async () => {
      // A core count is never above a million and never below zero.
      const crit = await get(`/api/cpu/count?token=${TOKEN}&check=1&critical=1000000:`).expect(200);
      expect(crit.body.returncode).toBe(2);
      expect(crit.body.stdout).toMatch(/^CRITICAL: Count was \d+ cores \| 'count'=\d+;;1000000:;$/);
      const warn = await get(`/api/cpu/count?token=${TOKEN}&check=true&warning=@1:1000000`).expect(
        200,
      );
      expect(warn.body.returncode).toBe(1);
    });

    it("answers a malformed threshold as NCPA does", async () => {
      const res = await get(`/api/cpu/percent?token=${TOKEN}&check=1&warning=abc`).expect(200);
      expect(res.body).toEqual({ returncode: 3, stdout: "Improper warning/critical format." });
    });

    it("reports memory in GiB by default, as a stock NCPA agent", async () => {
      const res = await get(`/api/memory/virtual?token=${TOKEN}`).expect(200);
      const v = res.body.virtual;
      expect(Object.keys(v)).toEqual(["available", "total", "percent", "free", "used"]);
      expect(v.total[1]).toBe("GiB");
      expect(v.total[0]).toBeCloseTo(os.totalmem() / 2 ** 30, 0);
      expect(v.percent[1]).toBe("%");
    });

    // As psutil: available is MemAvailable, free is MemFree, and the share in
    // use is measured against what is available, not what is free.
    (process.platform === "linux" ? it : it.skip)(
      "measures memory/virtual against MemAvailable on Linux, as NCPA does",
      async () => {
        const res = await get(`/api/memory/virtual?token=${TOKEN}&units=Mi`).expect(200);
        const v = res.body.virtual;
        const meminfo = fs.readFileSync("/proc/meminfo", "utf8");
        const mib = (key: string) =>
          Number(new RegExp(`^${key}:\\s+(\\d+) kB$`, "m").exec(meminfo)![1]) / 1024;
        const total = mib("MemTotal");
        // Memory moves between the two reads; allow 5% of the total.
        const slack = total * 0.05;
        expect(Math.abs(v.available[0] - mib("MemAvailable"))).toBeLessThan(slack);
        expect(Math.abs(v.free[0] - mib("MemFree"))).toBeLessThan(slack);
        expect(Math.abs(v.used[0] - (v.total[0] - v.available[0]))).toBeLessThan(1);
        expect(v.percent[0]).toBeCloseTo((100 * v.used[0]) / v.total[0], 0);
      },
    );

    it("checks memory/virtual with the line and perfdata of the real agent", async () => {
      const res = await get(
        `/api/memory/virtual/?token=${TOKEN}&check=1&warning=101&critical=102`,
      ).expect(200);
      expect(res.body.returncode).toBe(0);
      expect(res.body.stdout).toMatch(
        /^OK: Memory usage was \d+\.\d\d % \(Available: \d+\.\d\d GiB, Total: \d+\.\d\d GiB, Free: \d+\.\d\d GiB, Used: \d+\.\d\d GiB\) \| 'available'=\d+\.\d\dGiB;;; 'total'=\d+\.\d\dGiB;;; 'percent'=\d+\.\d\d%;101;102; 'free'=\d+\.\d\dGiB;;; 'used'=\d+\.\d\dGiB;;;$/,
      );
    });

    it("lets check_ncpa -u override the default units", async () => {
      const res = await get(`/api/memory/virtual/total?token=${TOKEN}&check=1&units=M`).expect(200);
      expect(res.body.stdout).toMatch(/^OK: Total was \d+\.\d\d MB \| 'total'=\d+\.\d\dMB;;;$/);
    });

    it("serves memory/swap", async () => {
      const res = await get(`/api/memory/swap?token=${TOKEN}`).expect(200);
      // NCPA serves what was swapped off Windows only.
      expect(Object.keys(res.body.swap)).toEqual(
        onWindows
          ? ["used", "total", "percent", "free"]
          : ["used", "swapped_out", "swapped_in", "total", "percent", "free"],
      );
      const check = await get(`/api/memory/swap?token=${TOKEN}&check=1`).expect(200);
      expect(check.body.stdout).toMatch(/^OK: Swap usage was \d+\.\d\d % \(Used: /);
      expect(check.body.stdout).not.toContain("Swapped");
    });

    (onWindows ? it.skip : it)("checks the bytes swapped since boot", async () => {
      const res = await get(
        `/api/memory/swap/swapped_in?token=${TOKEN}&check=1&units=Mi&critical=0:`,
      ).expect(200);
      expect(res.body.returncode).toBe(0);
      expect(res.body.stdout).toMatch(
        /^OK: Swapped_in was [\d.]+ MiB \| 'swapped_in'=[\d.]+MiB;;0:;$/,
      );
    });

    it("reads a literal delta=False as no delta", async () => {
      // Some check_ncpa.py versions send it when -d is not given.
      const res = await get(`/api/cpu/count?token=${TOKEN}&check=1&delta=False`).expect(200);
      expect(res.body.stdout).toMatch(/^OK: Count was \d+ cores \|/);
    });

    it("walks system and checks the uptime as words", async () => {
      const res = await get(`/api/system?token=${TOKEN}`).expect(200);
      const system = res.body.system;
      // NCPA's keys and order; it reads os-release where there is such a file.
      expect(Object.keys(system)).toEqual([
        "node",
        "machine",
        "uptime",
        "version",
        "time",
        "release",
        "timezone",
        "agent_version",
        "system",
        "processor",
        ...(os.type() === "Linux" ? ["os_release"] : []),
      ]);
      const processor = { x64: "x86_64", arm64: "aarch64" }[os.arch() as "x64" | "arm64"];
      if (onWindows) expect(system.processor).toBe(process.env.PROCESSOR_IDENTIFIER);
      else if (onDarwin) expect(system.processor).toMatch(/^(arm|i386)$/);
      else expect(system.processor).toBe(processor);
      // time.tzname: the names of standard and of daylight time.
      expect(system.timezone).toHaveLength(2);
      expect(system.timezone.every((zone: string) => zone !== "")).toBe(true);
      if (onWindows) {
        expect(system.release).toMatch(/^(\d+|\d{4}Server(R2)?)$/);
      } else {
        expect(system.version).toBe(os.version());
        expect(system.release).toBe(os.release());
      }
      if (os.type() === "Linux") {
        expect(system.os_release.id).toMatch(/^[a-z0-9._-]+$/);
        const id = await get(`/api/system/os_release/id?token=${TOKEN}&check=1`).expect(200);
        expect(id.body.stdout).toContain(`OK: Id was ${system.os_release.id}`);
      }
      expect(system.node.toLowerCase()).toBe(os.hostname().toLowerCase());
      // platform.machine(): AMD64 / ARM64 on Windows, uname -m elsewhere.
      const windowsMachine: Record<string, string> = { x86_64: "AMD64", arm64: "ARM64" };
      expect(system.machine).toBe(onWindows ? windowsMachine[os.machine()] : os.machine());
      expect(system.system).toBe(onWindows ? "Windows" : os.type());
      expect(system.uptime[1]).toBe("s");
      expect(Math.abs(system.time - Date.now() / 1000)).toBeLessThan(60);
      expect(system.agent_version).toMatch(/^\d+(\.\d+)+\S*$/);
      const check = await get(`/api/system/uptime?token=${TOKEN}&check=1`).expect(200);
      expect(check.body.stdout).toMatch(
        /^OK: Uptime was .*\d+ (second|minute|hour|day)s? .*\| 'uptime'=\d+\.00s;;;$/,
      );
    });

    it("walks and checks user", async () => {
      const res = await get(`/api/user?token=${TOKEN}`).expect(200);
      expect(res.body.user.count[1]).toBe("users");
      expect(res.body.user.list[0]).toHaveLength(res.body.user.count[0]);
      const check = await get(
        `/api/user/count?token=${TOKEN}&check=1&warning=100000&critical=100000`,
      ).expect(200);
      expect(check.body.stdout).toMatch(/^OK: Count was \d+ users \| 'count'=\d+;100000;100000;$/);
    });

    // What the Nagios XI NCPA wizard reads after its connection test: each
    // answer, unwrapped one level as the wizard does, without an error.
    it("answers every node the XI wizard reads", async () => {
      const unwrap = (body: Record<string, unknown>): unknown => {
        expect(body).not.toHaveProperty("error");
        const keys = Object.keys(body);
        expect(keys).toHaveLength(1);
        return body[keys[0]];
      };
      const disk = unwrap((await get(`/api/disk?token=${TOKEN}`).expect(200)).body) as {
        logical: Record<string, { device_name: string[]; total: [number, string] }>;
      };
      expect(Object.keys(disk.logical).length).toBeGreaterThan(0);
      for (const [name, d] of Object.entries(disk.logical ?? {})) {
        expect(name).not.toMatch(/[\\/]/);
        expect(d.device_name).toHaveLength(1);
        // Scaled by the agent's default units (Gi, as a stock NCPA has it).
        expect(d.total[1]).toMatch(/B$/);
      }
      const ifaces = unwrap(
        (await get(`/api/interface?token=${TOKEN}`).expect(200)).body,
      ) as Record<string, { bytes_sent: [number, string]; status: number }>;
      expect(Object.keys(ifaces).length).toBeGreaterThan(0);
      // A / would split the node path (an adapter name on Windows can hold one).
      for (const name of Object.keys(ifaces)) expect(name).not.toContain("/");
      for (const i of Object.values(ifaces)) {
        expect(i.bytes_sent[1]).toMatch(/B$/);
        expect(Object.keys(i)).toEqual([
          "packets_sent",
          "dropin",
          "bytes_recv",
          "packets_recv",
          "errin",
          "dropout",
          "bytes_sent",
          "errout",
          "status",
        ]);
        expect([0, 2, 3]).toContain(i.status);
      }
      const processes = unwrap((await get(`/api/processes?token=${TOKEN}`).expect(200)).body) as {
        name: string;
        pid: number;
        username?: string;
      }[];
      expect(processes.length).toBeGreaterThan(0);
      expect(processes[0]).toEqual(
        expect.objectContaining({ name: expect.any(String), pid: expect.any(Number) }),
      );
      // The agent can read all of its own process.
      const own = processes.find((p) => p.name === (onWindows ? "nscp.exe" : "nscp"));
      const user = os.userInfo().username;
      if (onWindows) expect(own?.username?.toLowerCase()).toContain(user.toLowerCase());
      else expect(own?.username).toBe(user);
      expect(own).toEqual(
        expect.objectContaining({
          cmd: expect.stringMatching(/nscp/),
          cpu_percent: [expect.any(Number), "%"],
          mem_percent: [expect.any(Number), "%"],
          mem_vms: [expect.any(Number), "GiB"],
          mem_rss: [expect.any(Number), "GiB"],
        }),
      );
      // A machine without systemd (a container) has no services to list: the
      // node is then empty rather than an error.
      const services = unwrap((await get(`/api/services?token=${TOKEN}`).expect(200)).body);
      for (const state of Object.values(services as Record<string, string>)) {
        expect(["running", "stopped"]).toContain(state);
      }
      expect(unwrap((await get(`/api/plugins?token=${TOKEN}`).expect(200)).body)).toEqual(
        expect.arrayContaining(["check_cpu"]),
      );
    });

    it("counts the users with their names in the text", async () => {
      const user = (await get(`/api/user?token=${TOKEN}`).expect(200)).body.user;
      expect(user.countlist).toEqual([user.count[0], `[${user.list[0].join(",")}] users`]);
      const res = await get(
        `/api/user/countlist?token=${TOKEN}&check=1&warning=1000&critical=2000`,
      ).expect(200);
      expect(res.body.stdout).toMatch(
        /^OK: Countlist was \d+ \[.*\] users \| 'countlist'=\d+;1000;2000;$/,
      );
    });

    it("shows the mount options and the name limits of the disks the facts list", async () => {
      type Disk = {
        fstype: string;
        opts?: string;
        max_file_length?: number;
        max_path_length?: number;
      };
      // A container may have no such file system, and then nothing to look at.
      const stored = async () =>
        Object.values(
          (await get(`/api/disk/logical?token=${TOKEN}`).expect(200)).body.logical as Record<
            string,
            Disk
          >,
        ).filter((d) => ["ext4", "xfs", "btrfs", "NTFS"].includes(d.fstype));
      // The facts round that reads them can still be running.
      const deadline = Date.now() + 30_000;
      let disks = await stored();
      while (Date.now() < deadline && disks.some((d) => d.opts === undefined)) {
        await new Promise((r) => setTimeout(r, 500));
        disks = await stored();
      }
      if (onWindows) expect(disks.length).toBeGreaterThan(0);
      for (const d of disks) {
        expect(d.opts).toMatch(/^r[ow](,|$)/);
        expect(d.max_file_length).toBe(255);
        if (onWindows) expect(d.max_path_length).toBeUndefined();
        else expect(d.max_path_length).toBe(4096);
      }
    });

    (onWindows ? it : it.skip)(
      "names Windows' own processes and disks as psutil does",
      async () => {
        const processes = (await get(`/api/processes?token=${TOKEN}`).expect(200)).body
          .processes as { name: string; pid: number }[];
        const named = (pid: number) => processes.find((p) => p.pid === pid)?.name;
        expect(named(0)).toBe("System Idle Process");
        expect(named(4)).toBe("System");
        // A disk is named by its drive, not its volume label.
        const disk = (await get(`/api/disk/logical?token=${TOKEN}`).expect(200)).body
          .logical as Record<string, { device_name: string[] }>;
        for (const [name, d] of Object.entries(disk)) {
          expect(d.device_name[0]).toMatch(/\\$/);
          expect(d.device_name[0].replace(/[\\/]+/g, "|")).toBe(name);
        }
      },
    );

    // NCPA lists every mount; drive=* would hide the APFS volumes, among them
    // the one the user's files are on.
    (onDarwin ? it : it.skip)("lists the macOS data volume, as NCPA does", async () => {
      const disk = (await get(`/api/disk/logical?token=${TOKEN}`).expect(200)).body.logical;
      expect(Object.keys(disk)).toEqual(expect.arrayContaining(["|", "|System|Volumes|Data"]));
      const res = await get(
        `/api/disk/logical/%7CSystem%7CVolumes%7CData?token=${TOKEN}&check=1&warning=101&critical=102`,
      ).expect(200);
      expect(res.body.returncode).toBe(0);
    });

    it("runs the disk check the XI wizard generates", async () => {
      const disk = (await get(`/api/disk/logical?token=${TOKEN}`).expect(200)).body.logical;
      const name = encodeURIComponent(Object.keys(disk)[0]);
      // -M 'disk/logical/<name>' -w 70 -c 90, with bounds no disk crosses.
      const ok = await get(
        `/api/disk/logical/${name}?token=${TOKEN}&check=1&warning=101&critical=102`,
      ).expect(200);
      expect(ok.body.returncode).toBe(0);
      expect(ok.body.stdout).toMatch(
        /^OK: Used disk space was [\d.]+ % \(Used: [\d.]+ GiB, Free: [\d.]+ GiB, Total: [\d.]+ GiB\) \| 'used'=/,
      );
      // check_drivesize judges it: a bound every disk with data crosses.
      const crit = await get(
        `/api/disk/logical/${name}/total?token=${TOKEN}&check=1&critical=0`,
      ).expect(200);
      expect(crit.body.returncode).toBe(2);
      // A mount point that is not there is a missing node, as in NCPA.
      const missing = await get(
        `/api/disk/logical/%7Cno%7Csuch?token=${TOKEN}&check=1&warning=70`,
      ).expect(200);
      expect(missing.body.returncode).toBe(3);
      // A | in a check line would start the perfdata, so it is written as /,
      // hint and all: NCPA 3.5 points at a listed mount the name holds (the
      // root file system, when the agent lists it).
      expect(missing.body.stdout).toMatch(
        /^UNKNOWN: The node \(\/no\/such\) requested does not exist\.( You may be trying to access the '\/[^'|]*' node\.)?$/,
      );
    });

    it("serves the interface counters since boot, and with delta their rates", async () => {
      type Values = Record<string, [number, string]>;
      const read = async (query: string) =>
        (await get(`/api/interface?token=${TOKEN}&units=B${query}`).expect(200)).body
          .interface as Record<string, Values>;
      const before = await read("");
      // The requests here go over the loopback, which NCPA lists too (not on
      // Windows, where only adapters are listed).
      const busy = onWindows ? undefined : Object.keys(before).find((n) => /^lo\d*$/.test(n));
      for (const values of Object.values(await read("&delta=1"))) {
        expect(values.bytes_recv[1]).toBe("B/s");
        expect(values.dropin[1]).toBe("packets/s");
      }
      const after = await read("");
      for (const name of Object.keys(before)) {
        for (const value of ["bytes_sent", "bytes_recv", "packets_sent", "packets_recv"])
          expect(after[name][value][0]).toBeGreaterThanOrEqual(before[name][value][0]);
      }
      if (busy !== undefined) {
        expect(before[busy].bytes_recv[0]).toBeGreaterThan(0);
        expect(before[busy].packets_recv[0]).toBeGreaterThan(0);
      }
      const name = encodeURIComponent(Object.keys(before)[0]);
      const check = await get(
        `/api/interface/${name}/bytes_recv?token=${TOKEN}&check=1&units=B&warning=0:`,
      ).expect(200);
      expect(check.body.returncode).toBe(0);
      // A range no counter is in: check_network judges the total.
      const crit = await get(
        `/api/interface/${name}/dropin?token=${TOKEN}&check=1&critical=@0:`,
      ).expect(200);
      expect(crit.body.returncode).toBe(2);
    });

    // A container may have no disk of its own to count.
    it("serves the I/O counters of the physical disks", async () => {
      const disks = (await get(`/api/disk/physical?token=${TOKEN}&units=B`).expect(200)).body
        .physical as Record<string, Record<string, [number, string]>>;
      if (onWindows) {
        expect(disks).toEqual({});
        return;
      }
      for (const [name, values] of Object.entries(disks)) {
        expect(name).not.toBe("_Total");
        expect(Object.keys(values)).toEqual([
          "read_time",
          "read_bytes",
          "write_count",
          "write_time",
          "write_bytes",
          "read_count",
          ...(onDarwin ? [] : ["busy_time"]),
        ]);
        expect(values.read_bytes[1]).toBe("B");
        expect(values.read_time[1]).toBe("ms");
        expect(values.read_count[1]).toBe("c");
      }
      const first = Object.keys(disks)[0];
      if (first === undefined) return;
      const res = await get(
        `/api/disk/physical/${first}/read_count?token=${TOKEN}&check=1&critical=@0:`,
      ).expect(200);
      expect(res.body.returncode).toBe(2);
      expect(res.body.stdout).toMatch(
        /^CRITICAL: Read_count was \d+ c \| 'read_count'=\d+c;;@0:;$/,
      );
    });

    it("runs the bandwidth check the XI wizard generates", async () => {
      const ifaces = (await get(`/api/interface?token=${TOKEN}`).expect(200)).body.interface;
      const name = encodeURIComponent(Object.keys(ifaces)[0]);
      // -M 'interface/<name>/bytes_sent' -d -u M -w 10 -c 100
      const res = await get(
        `/api/interface/${name}/bytes_sent?token=${TOKEN}&check=1&delta=1&units=M&warning=100000&critical=100001`,
      ).expect(200);
      expect(res.body.returncode).toBe(0);
      expect(res.body.stdout).toMatch(
        /^OK: Bytes_sent was [\d.]+ MB\/s \| 'bytes_sent'=[\d.]+;100000;100001;$/,
      );
    });

    it("runs the process and service checks the XI wizard generates", async () => {
      // -M processes -q 'name=<n>' -c 1: this agent's own process is there.
      const exe = onWindows ? "nscp.exe" : "nscp";
      const own = await get(`/api/processes?token=${TOKEN}&check=1&name=${exe}&critical=1:`).expect(
        200,
      );
      expect(own.body.returncode).toBe(0);
      expect(own.body.stdout).toMatch(
        new RegExp(
          "^OK: Process count for processes named nscp(\\.exe)? was [1-9]\\d* \\n" +
            "Processes Matched\\nPID: Name: Username: Exe: Memory: CPU\\n-{35}\\n" +
            "(\\d+: nscp(\\.exe)?: [^\\n]+: [\\d.]+ % \\(VMS [\\d.]+ GiB, RSS [\\d.]+ GiB\\): [\\d.]+ %\\n)+" +
            "\\nTotal Memory: [\\d.]+ % \\(VMS [\\d.]+ GiB, RSS [\\d.]+ GiB\\)\\nTotal CPU: [\\d.]+ %\\n" +
            " \\|  'process_count'=\\d+;;1:; 'cpu'=[\\d.]+%;;; 'memory'=[\\d.]+%;;; " +
            "'memory_vms'=[\\d.]+GiB;;; 'memory_rss'=[\\d.]+GiB;;;$",
        ),
      );
      const none = await get(
        `/api/processes?token=${TOKEN}&check=1&name=no-such-process&critical=1:`,
      ).expect(200);
      expect(none.body.returncode).toBe(2);
      // -M services -q 'service=<n>,status=running', for one that is not there.
      const svc = await get(
        `/api/services?token=${TOKEN}&check=1&service=no-such-service&status=running`,
      ).expect(200);
      expect(svc.body.returncode).toBe(3);
      expect(svc.body.stdout).toMatch(/^UNKNOWN: /);
    });

    it("selects processes by owner, command line, CPU and memory", async () => {
      const exe = onWindows ? "nscp.exe" : "nscp";
      const user = os.userInfo().username;
      const count = async (query: string) => {
        const res = await get(
          `/api/processes?token=${TOKEN}&check=1&short_output=1&units=M&name=${exe}&${query}`,
        ).expect(200);
        expect(res.body.stdout).toMatch(/^OK: Process count for processes named nscp/);
        if (!/ was 0 /.test(res.body.stdout)) {
          expect(res.body.stdout).toContain("\nShort output enabled, skipping process details.\n");
        }
        return Number(/ was (\d+) /.exec(res.body.stdout)?.[1]);
      };
      // Windows names the owner with the domain in front, and match= is one
      // for the whole request.
      expect(
        await count(`username=${encodeURIComponent(user)}${onWindows ? "&match=search" : ""}`),
      ).toBeGreaterThan(0);
      expect(await count("username=no-such-user")).toBe(0);
      // It was started as `nscp test`.
      expect(await count("cmd=test&match=search")).toBeGreaterThan(0);
      expect(await count("cmd=no-such-argument&match=search")).toBe(0);
      expect(await count("mem_rss=1&mem_vms=1&mem_percent=0&cpu_percent=0")).toBeGreaterThan(0);
      // Every process passes 0, so with combiner=or the name no longer narrows it.
      expect(await count("mem_percent=0&combiner=or")).toBeGreaterThan(await count("mem_percent=0"));
      expect(await count("mem_rss=100000000")).toBe(0);
      expect(await count("mem_percent=100")).toBe(0);
      expect(await count("cpu_percent=100.5")).toBe(0);
      const refused = await get(`/api/processes?token=${TOKEN}&check=1&mem_rss=lots`).expect(200);
      expect(refused.body).toEqual({
        returncode: 3,
        stdout: "UNKNOWN: The processes filter mem_rss= takes a number, not lots.",
      });
    });

    it("does not take the separators in a process name for its own (Linux)", async () => {
      if (onWindows || onDarwin) return;
      // Any user can name a program like this: a path and a second process, if
      // the server read it with separators the name can hold.
      const dir = fs.mkdtempSync(path.join(os.tmpdir(), "ncpa-name-"));
      const name = "a\x1fforged\x1e1\x1froot\x1f0\x1f0\x1f0B\x1f0B\x1f0\x1fghost";
      const file = path.join(dir, name);
      fs.copyFileSync("/bin/sleep", file);
      fs.chmodSync(file, 0o755);
      const child = spawn(file, ["60"], { stdio: "ignore" });
      try {
        await new Promise((resolve, reject) => {
          child.once("spawn", resolve);
          child.once("error", reject);
        });
        const res = await get(`/api/processes?token=${TOKEN}`).expect(200);
        type Row = { pid: number; name: string; exe: string };
        const rows = res.body.processes as Row[];
        const mine = rows.filter((p) => p.pid === child.pid);
        expect(mine).toHaveLength(1);
        expect(mine[0].name).toBe(name);
        expect(mine[0].exe).toBe(fs.realpathSync(file));
        expect(rows.filter((p) => p.name === "ghost")).toEqual([]);
      } finally {
        child.kill("SIGKILL");
        fs.rmSync(dir, { recursive: true, force: true });
      }
    });

    it("answers valid JSON whatever bytes a process is named with (Linux)", async () => {
      if (onWindows || onDarwin) return;
      const dir = fs.mkdtempSync(path.join(os.tmpdir(), "ncpa-name-"));
      // A lone 0xFF is no UTF-8. A path is text here, so the shell makes it.
      const child = spawn(
        "/bin/sh",
        ["-c", 'f="$1/$(printf "bad\\377name")"; cp /bin/sleep "$f"; exec "$f" 60', "sh", dir],
        { stdio: "ignore" },
      );
      const body = async (query: string) => {
        const res = await get(`/api/processes?token=${TOKEN}${query}`)
          .buffer(true)
          .parse((stream, done) => {
            const chunks: Buffer[] = [];
            stream.on("data", (chunk) => chunks.push(Buffer.from(chunk)));
            stream.on("end", () => done(null, Buffer.concat(chunks)));
          })
          .expect(200);
        // The decoder refuses invalid bytes, where reading it as text would
        // replace them.
        return JSON.parse(new TextDecoder("utf-8", { fatal: true }).decode(res.body as Buffer));
      };
      try {
        const deadline = Date.now() + 15_000;
        let stdout = "";
        while (!stdout.includes("bad\ufffdname") && Date.now() < deadline) {
          stdout = (await body("&check=1")).stdout;
        }
        expect(stdout).toContain(`\n${child.pid}: bad\ufffdname: `);
        const rows = (await body("")).processes as { pid: number; name: string }[];
        expect(rows.find((p) => p.pid === child.pid)?.name).toBe("bad\ufffdname");
      } finally {
        child.kill("SIGKILL");
        // Node cannot name the file either.
        execFileSync("rm", ["-rf", dir]);
      }
    });

    it("answers a child that does not exist like NCPA, in list and in check mode", async () => {
      const list = await get(`/api/cpu/nosuchchild?token=${TOKEN}`).expect(200);
      expect(list.body).toEqual({
        error: {
          path: "/api/cpu/nosuchchild",
          code: 100,
          message: "The node requested does not exist.",
          node: "nosuchchild",
        },
      });
      const check = await get(`/api/cpu/nosuchchild?token=${TOKEN}&check=1`).expect(200);
      expect(check.body).toEqual({
        returncode: 3,
        stdout: "UNKNOWN: The node (nosuchchild) requested does not exist.",
      });
    });

    it("does not serve the tree without the token", async () => {
      const res = await get(`/api/cpu/percent?token=nope`).expect(200);
      expect(res.body).toEqual({ error: "Incorrect credentials given." });
    });
  });

  describe("the built-in tree with other settings", () => {
    let nscp: NscpInstance;

    beforeAll(async () => {
      nscp = await startNcpa(
        { token: TOKEN, "default units": "B", "expose version": false },
        {
          "/modules": {
            NCPAServer: "enabled",
            CheckHelpers: "enabled",
            CheckExternalScripts: "enabled",
            ["CheckSystem"]: "enabled",
          },
        },
      );
    });

    afterAll(async () => {
      await nscp.stop();
    });

    it("reports whole bytes with default units = B", async () => {
      const deadline = Date.now() + 60_000;
      let body: { total?: [number, string] } = {};
      while (Date.now() < deadline && body.total === undefined) {
        body = (await get(`/api/memory/virtual/total?token=${TOKEN}`)).body;
        if (body.total === undefined) await new Promise((r) => setTimeout(r, 500));
      }
      expect(body.total?.[1]).toBe("B");
      expect(Number.isInteger(body.total?.[0])).toBe(true);
    });

    it("hides the version but keeps the node", async () => {
      const res = await get(`/api/system/agent_version?token=${TOKEN}`).expect(200);
      expect(res.body).toEqual({ agent_version: "hidden" });
    });
  });

  describe("nscp ncpa install", () => {
    let nscp: NscpInstance;

    beforeAll(() => {
      nscp = new NscpInstance();
    });

    afterAll(async () => {
      await nscp.stop();
    });

    it("enables the modules and the facts the tree reads, and stores the token hashed", async () => {
      const r = await nscp.run([
        "ncpa",
        "install",
        "--token",
        TOKEN,
        "--allowed-hosts",
        "127.0.0.1",
      ]);
      expect(r.all).toContain("Enabled NCPAServer");
      expect(r.all).not.toContain(TOKEN);
      expect(iniValue(nscp.settingsFile, "/modules", "NCPAServer")).toBe("enabled");
      expect(iniValue(nscp.settingsFile, "/modules", "CheckSystem")).toBe("enabled");
      expect(iniValue(nscp.settingsFile, "/modules", "CheckSecurity")).toBe("enabled");
      expect(iniValue(nscp.settingsFile, "/modules", "CheckDisk")).toBe("enabled");
      expect(iniValue(nscp.settingsFile, FACTS, "os")).toBe("true");
      expect(iniValue(nscp.settingsFile, "/settings/disk/facts", "storage.volumes")).toBe("true");
      if (onWindows) {
        expect(iniValue(nscp.settingsFile, "/settings/system/windows", "process cpu")).toBe("true");
      }
      expect(
        storedHashMatches(iniValue(nscp.settingsFile, "/settings/NCPA/server", "token"), TOKEN),
      ).toBe(true);
      expect(iniValue(nscp.settingsFile, "/settings/default", "allowed hosts")).toBe("127.0.0.1");
    });

    it("the agent then serves the tree", async () => {
      await nscp.waitForPortFree(PORT, { timeoutMs: 30_000 });
      nscp.start();
      await nscp.waitForPort(PORT, { timeoutMs: 30_000 });
      // The collectors need a moment after start.
      const deadline = Date.now() + 60_000;
      let stdout = "";
      while (Date.now() < deadline && !stdout.startsWith("OK: Memory usage was")) {
        stdout = (await get(`/api/memory/virtual?token=${TOKEN}&check=1`)).body.stdout ?? "";
        if (!stdout.startsWith("OK: Memory usage was"))
          await new Promise((r) => setTimeout(r, 1000));
      }
      expect(stdout).toMatch(/^OK: Memory usage was \d+\.\d\d % \(Available: \d+\.\d\d GiB/);
    });
  });

  describe("with allow arguments and a plugins list", () => {
    let nscp: NscpInstance;

    beforeAll(async () => {
      nscp = await startNcpa({
        token: TOKEN,
        "allow arguments": true,
        plugins: `check_warning, CHECK_OK, ${ARGS_SCRIPT}`,
      });
    });

    afterAll(async () => {
      await nscp?.stop();
    });

    it("lists only the exposed queries", async () => {
      const res = await get(`/api/plugins?token=${TOKEN}`).expect(200);
      expect(res.body).toEqual({ plugins: ["check_ok", "check_warning", ARGS_SCRIPT] });
    });

    it("re-splits quoted path segments the way NCPA does", async () => {
      // What check_ncpa.py sends for -a '"message=hello world"': its non-POSIX
      // shlex keeps the quotes in the segment, and the server's second split
      // removes them.
      const res = await get(
        `/api/plugins/check_warning/%22message%3Dhello%20world%22?token=${TOKEN}&check=1`,
      ).expect(200);
      expect(res.body.returncode).toBe(1);
      expect(res.body.stdout).toContain("hello world");
    });

    it("splits an args= value like a shell", async () => {
      const res = await get(
        `/api/plugins/check_warning?token=${TOKEN}&check=1&args=${encodeURIComponent('"message=from args"')}`,
      ).expect(200);
      expect(res.body.returncode).toBe(1);
      expect(res.body.stdout).toContain("from args");
    });

    it("puts args= values before the path segments, as NCPA does", async () => {
      const res = await get(
        `/api/plugins/${ARGS_SCRIPT}/from-path?token=${TOKEN}&check=1&args=from-args`,
      ).expect(200);
      expect(res.body.returncode).toBe(0);
      expect(res.body.stdout).toBe("first=from-args second=from-path");
    });

    it("keeps backslashes in an argument", async () => {
      // A Windows path: NCPA on Windows splits with posix=False and keeps them.
      const arg = encodeURIComponent("message=C:\\Windows\\Temp");
      const res = await get(`/api/plugins/check_ok/${arg}?token=${TOKEN}&check=1`).expect(200);
      expect(res.body.stdout).toContain("C:\\Windows\\Temp");
    });

    it("keeps a filter's own single quotes", async () => {
      const arg = encodeURIComponent("message=core='total'");
      const res = await get(`/api/plugins/check_ok/${arg}?token=${TOKEN}&check=1`).expect(200);
      expect(res.body.stdout).toContain("core='total'");
    });

    it("answers a registered but unlisted query as missing", async () => {
      const res = await get(`/api/plugins/check_critical?token=${TOKEN}&check=1`).expect(200);
      expect(res.body).toEqual({
        returncode: 3,
        stdout: "UNKNOWN: The plugin (check_critical) requested does not exist.",
      });
    });
  });

  describe("with plugins = scripts", () => {
    let nscp: NscpInstance;

    beforeAll(async () => {
      nscp = await startNcpa({ token: TOKEN, plugins: "scripts" });
    });

    afterAll(async () => {
      await nscp?.stop();
    });

    it("exposes the external scripts and nothing else", async () => {
      const res = await get(`/api/plugins?token=${TOKEN}`).expect(200);
      expect(res.body.plugins).toContain(SCRIPT);
      expect(res.body.plugins).not.toContain("check_ok");
      const check = await get(`/api/plugins/check_ok?token=${TOKEN}&check=1`).expect(200);
      expect(check.body.returncode).toBe(3);
    });
  });

  describe("with plugins = scripts and CheckExternalScripts loaded under an alias", () => {
    let nscp: NscpInstance;

    beforeAll(async () => {
      // The registry names a query's owner by the module's alias; the policy
      // has to see through it.
      nscp = await startNcpa(
        { token: TOKEN, plugins: "scripts" },
        {
          "/modules": {
            NCPAServer: "enabled",
            CheckHelpers: "enabled",
            myscripts: "CheckExternalScripts",
          },
          "/settings/myscripts/scripts": { [SCRIPT]: SCRIPT_COMMAND },
        },
      );
      // The aliased module loads after NCPAServer has opened its port.
      await waitForLog(nscp, "Started!");
    });

    afterAll(async () => {
      await nscp?.stop();
    });

    it("still exposes the external scripts", async () => {
      const res = await get(`/api/plugins?token=${TOKEN}`).expect(200);
      expect(res.body.plugins).toContain(SCRIPT);
      expect(res.body.plugins).not.toContain("check_ok");
      const check = await get(`/api/plugins/${SCRIPT}?token=${TOKEN}&check=1`).expect(200);
      expect(check.body).toEqual({ returncode: 0, stdout: "script-output" });
    });
  });

  describe("with the token rate limit on", () => {
    let nscp: NscpInstance;

    beforeAll(async () => {
      nscp = await startNcpa({
        token: TOKEN,
        "auth rate limit max failures": 3,
        "auth rate limit block seconds": 60,
      });
    });

    afterAll(async () => {
      await nscp?.stop();
    });

    it("counts parallel guesses one at a time", async () => {
      // Answered by several workers at once, guesses used to all pass the block
      // check before any of them was counted.
      const answers = await Promise.all(
        Array.from({ length: 10 }, (_, i) => get(`/api/plugins/check_ok?token=wrong-${i}&check=1`)),
      );
      const errors = answers.map((r) => r.body.error);
      expect(errors.filter((e) => e === "Incorrect credentials given.")).toHaveLength(3);
      expect(
        errors.filter((e) => e === "Too many failed authentication attempts, try again later."),
      ).toHaveLength(7);
      // Blocked means blocked: the right token is refused too, for now.
      const res = await get(`/api/plugins/check_ok?token=${TOKEN}&check=1`).expect(200);
      expect(res.body.error).toBe("Too many failed authentication attempts, try again later.");
    });
  });

  describe("with the token rate limit on, across a settings reload", () => {
    let nscp: NscpInstance;
    let key: string;
    // Reloads NCPAServer from a REST call: a blocked address cannot ask NCPA.
    const LUA = `
local function reload_ncpa(command, args)
  Core():reload('NCPAServer')
  return 'ok', 'reload requested'
end
Registry():simple_function('reload_ncpa', reload_ncpa, 'reload the NCPA server')
`;
    // Counts the listener coming up: once at start, once per reload.
    const listens = () =>
      nscp
        .capturedStdout()
        .split(/\r?\n/)
        .filter((l) => l.includes("NCPA: listening on")).length;

    beforeAll(async () => {
      nscp = new NscpInstance();
      const script = path.join(nscp.scratch("lua"), "reload_ncpa.lua");
      fs.writeFileSync(script, LUA);
      await nscp.waitForPortFree(PORT, { timeoutMs: 30_000 });
      key = await setupQueryNscp(nscp, "LUAScript", {
        "/modules": {
          LUAScript: "enabled",
          WEBServer: "enabled",
          NCPAServer: "enabled",
          CheckHelpers: "enabled",
        },
        "/settings/lua/scripts": { reload_ncpa: script },
        "/settings/NCPA/server": {
          token: TOKEN,
          "auth rate limit max failures": 3,
          "auth rate limit block seconds": 600,
        },
      });
      await nscp.waitForPort(PORT, { timeoutMs: 30_000 });
    });

    afterAll(async () => {
      await nscp?.stop();
    });

    it("keeps a blocked address blocked", async () => {
      // The limiter belonged to the controller, which a reload rebuilds: every
      // reload handed a blocked guesser a fresh set of tries.
      for (let i = 0; i < 3; i++)
        await get(`/api/plugins/check_ok?token=wrong-${i}&check=1`).expect(200);
      const blocked = "Too many failed authentication attempts, try again later.";
      expect((await get(`/api/plugins/check_ok?token=${TOKEN}&check=1`)).body.error).toBe(blocked);

      const before = listens();
      const r = await executeQuery(key, "reload_ncpa");
      expect(r.result).toBe(OK);
      const deadline = Date.now() + 60_000;
      while (listens() <= before) {
        if (Date.now() >= deadline) throw new Error("NCPAServer did not come back within 60s");
        await new Promise((res) => setTimeout(res, 100));
      }
      // Answered by the new controller, which still refuses.
      const res = await get(`/api/plugins/check_ok?token=${TOKEN}&check=1`).expect(200);
      expect(res.body.error).toBe(blocked);
    });
  });

  describe("without a token", () => {
    let nscp: NscpInstance;

    beforeAll(async () => {
      nscp = await startNcpa({});
    });

    afterAll(async () => {
      await nscp?.stop();
    });

    it("refuses every request, whatever token is sent", async () => {
      for (const token of ["", "mytoken", TOKEN]) {
        const res = await get(`/api/plugins/check_ok?token=${token}&check=1`).expect(200);
        expect(res.body).toEqual({ error: "Incorrect credentials given." });
      }
      expect(nscp.capturedStdout()).toContain("no token is configured");
    });
  });

  describe("from a host outside allowed hosts", () => {
    let nscp: NscpInstance;

    beforeAll(async () => {
      nscp = await startNcpa({ token: TOKEN, "allowed hosts": "192.0.2.10" });
    });

    afterAll(async () => {
      await nscp?.stop();
    });

    it("drops the connection before the TLS handshake, whatever the request", async () => {
      // Checked as the connection is accepted, so a refused host gets no
      // handshake, no worker and no answer - not even to a verb no route
      // handles.
      for (const verb of ["get", "put", "head"] as const) {
        await expect(
          request(URL)[verb](`/api/plugins?token=${TOKEN}`).trustLocalhost(true),
        ).rejects.toThrow();
      }
      expect(nscp.capturedStdout()).toContain("not in allowed hosts (192.0.2.10)");
    });

    it("logs one line per refused address per minute, not one per connection", async () => {
      // Anyone who can reach the port can make it refuse; logged unthrottled,
      // that was a way to flood the log from the accept thread.
      for (let i = 0; i < 10; i++) {
        await expect(get(`/api/plugins?token=${TOKEN}`)).rejects.toThrow();
      }
      const lines = nscp
        .capturedStdout()
        .split(/\r?\n/)
        .filter((l) => l.includes("NCPA: Rejected connection from:"));
      expect(lines).toHaveLength(1);
    });
  });

  describe("without a certificate", () => {
    let nscp: NscpInstance | undefined;

    afterAll(async () => {
      await nscp?.stop();
    });

    it("refuses to serve the token in clear", async () => {
      nscp = new NscpInstance();
      await nscp.configure({
        "/modules": { NCPAServer: "enabled" },
        "/settings/default": { "allowed hosts": "127.0.0.1" },
        // Not named certificate.pem, so no default one is generated in its place.
        "/settings/NCPA/server": {
          token: TOKEN,
          certificate: "${certificate-path}/no-such-cert.crt",
        },
      });
      await nscp.waitForPortFree(PORT, { timeoutMs: 30_000 });
      nscp.start();
      await waitForLog(nscp, "NCPA listener has NOT been started");
      expect(nscp.capturedStdout()).toContain(
        "refusing to start the NCPA listener in cleartext HTTP",
      );
      await expect(nscp.waitForPort(PORT, { timeoutMs: 2_000 })).rejects.toThrow();
    });
  });

  describe("alongside the WEB server", () => {
    let nscp: NscpInstance;
    const WEB_PORT = 8443;

    beforeAll(async () => {
      // Two HTTP servers in one agent: each has its own listener, its own
      // credentials and (on the mongoose backend) its own log routing.
      nscp = await startNcpa(
        { token: TOKEN },
        {
          "/modules": { NCPAServer: "enabled", CheckHelpers: "enabled", WEBServer: "enabled" },
          "/settings/WEB/server/users/admin": { role: "full", password: "web-password" },
        },
        [WEB_PORT],
      );
      await nscp.waitForPort(WEB_PORT, { timeoutMs: 30_000 });
    });

    afterAll(async () => {
      await nscp?.stop();
    });

    it("both answer, each with its own credentials", async () => {
      const ncpa = get(`/api/plugins/check_ok?token=${TOKEN}&check=1`);
      const web = request(`https://127.0.0.1:${WEB_PORT}`)
        .get("/api/v2/info")
        .auth("admin", "web-password")
        .trustLocalhost(true);
      const [n, w] = await Promise.all([ncpa, web]);
      expect(n.body.returncode).toBe(0);
      expect(w.status).toBe(200);
      // The NCPA token opens nothing on the WEB server.
      await request(`https://127.0.0.1:${WEB_PORT}`)
        .get(`/api/v2/info?token=${TOKEN}`)
        .trustLocalhost(true)
        .expect(403);
    });
  });

  describe("with a certificate that does not load", () => {
    let nscp: NscpInstance | undefined;

    afterAll(async () => {
      await nscp?.stop();
    });

    it("refuses to fall back to cleartext", async () => {
      // The file exists, so the old check (does the file exist?) passed, the
      // certificate then failed to load and the listener served plain HTTP.
      nscp = new NscpInstance();
      const junk = path.join(nscp.workDir, "junk.pem");
      fs.writeFileSync(junk, "this is not a certificate\n");
      await nscp.configure({
        "/modules": { NCPAServer: "enabled" },
        "/settings/default": { "allowed hosts": "127.0.0.1" },
        "/settings/NCPA/server": { token: TOKEN, certificate: junk },
      });
      await nscp.waitForPortFree(PORT, { timeoutMs: 30_000 });
      nscp.start();
      await waitForLog(nscp, "NCPA listener has NOT been started");
      expect(nscp.capturedStdout()).toContain(
        "could not be loaded: refusing to start the NCPA listener in cleartext HTTP",
      );
      await expect(nscp.waitForPort(PORT, { timeoutMs: 2_000 })).rejects.toThrow();
    });
  });

  describe("with a certificate that does not load and allow insecure", () => {
    let nscp: NscpInstance | undefined;

    afterAll(async () => {
      await nscp?.stop();
    });

    it("still refuses to fall back to cleartext: the flag covers a missing certificate only", async () => {
      // As on the WEB server. An operator who set the flag for a proxied
      // setup must not find the token on the wire the day the certificate
      // file is damaged.
      nscp = new NscpInstance();
      const junk = path.join(nscp.workDir, "junk.pem");
      fs.writeFileSync(junk, "this is not a certificate\n");
      await nscp.configure({
        "/modules": { NCPAServer: "enabled", CheckHelpers: "enabled" },
        "/settings/default": { "allowed hosts": "127.0.0.1" },
        "/settings/NCPA/server": { token: TOKEN, certificate: junk, "allow insecure": true },
      });
      await nscp.waitForPortFree(PORT, { timeoutMs: 30_000 });
      nscp.start();
      await waitForLog(nscp, "NCPA listener has NOT been started");
      expect(nscp.capturedStdout()).toContain("'allow insecure' covers a missing certificate only");
      await expect(nscp.waitForPort(PORT, { timeoutMs: 2_000 })).rejects.toThrow();
    });
  });

  describe("with no certificate configured and allow insecure", () => {
    let nscp: NscpInstance | undefined;

    afterAll(async () => {
      await nscp?.stop();
    });

    it("serves plain HTTP, the documented setup behind a TLS-terminating proxy", async () => {
      // An empty `certificate` is what keeps the default one from being
      // generated; `allow insecure` alone would still serve HTTPS.
      nscp = new NscpInstance();
      await nscp.configure({
        "/modules": { NCPAServer: "enabled", CheckHelpers: "enabled" },
        "/settings/default": { "allowed hosts": "127.0.0.1" },
        "/settings/NCPA/server": { token: TOKEN, certificate: "EMPTY", "allow insecure": true },
      });
      // `nscp settings --set ""` drops the key, so the empty value is written
      // into the file the way an operator would.
      const ini = fs.readFileSync(nscp.settingsFile, "utf8");
      fs.writeFileSync(
        nscp.settingsFile,
        ini.replace(/^certificate\s*=\s*EMPTY$/m, "certificate = "),
      );
      await nscp.waitForPortFree(PORT, { timeoutMs: 30_000 });
      nscp.start();
      await nscp.waitForPort(PORT, { timeoutMs: 30_000 });
      const res = await request(`http://127.0.0.1:${PORT}`)
        .get(`/api/plugins/check_ok?token=${TOKEN}&check=1`)
        .expect(200);
      expect(res.body.returncode).toBe(0);
      expect(nscp.capturedStdout()).toContain("no certificate is configured");
    });
  });

  describe("with a hashed token", () => {
    // What `nscp ncpa token --set` stores: a pbkdf2-sha256 hash, verified
    // against the clear text check_ncpa.py sends. Written here by hand, so
    // the server side is tested apart from the command that writes it.
    let nscp: NscpInstance;

    beforeAll(async () => {
      nscp = await startNcpa({
        token: pbkdf2StoredForm(TOKEN),
        "backup token": pbkdf2StoredForm(BACKUP),
      });
    });

    afterAll(async () => {
      await nscp.stop();
    });

    it("accepts the clear-text token the hash was made from", async () => {
      const res = await get(`/api/plugins/check_ok?token=${TOKEN}&check=1`).expect(200);
      expect(res.body.returncode).toBe(0);
    });

    it("accepts the clear-text backup token", async () => {
      const res = await get(`/api/plugins/check_ok?token=${BACKUP}&check=1`).expect(200);
      expect(res.body.returncode).toBe(0);
    });

    it("refuses a wrong token, and the stored hash itself", async () => {
      const wrong = await get(`/api/plugins/check_ok?token=not-it&check=1`).expect(200);
      expect(wrong.body).toEqual({ error: "Incorrect credentials given." });
      // Someone who read the configuration has the hash, not the token.
      const hash = encodeURIComponent(
        iniValue(nscp.settingsFile, "/settings/NCPA/server", "token") ?? "",
      );
      const asToken = await get(`/api/plugins/check_ok?token=${hash}&check=1`).expect(200);
      expect(asToken.body).toEqual({ error: "Incorrect credentials given." });
    });
  });

  describe("nscp ncpa token --set", () => {
    const SECTION = "/settings/NCPA/server";
    let nscp: NscpInstance;
    const token = () => iniValue(nscp.settingsFile, SECTION, "token");
    const backup = () => iniValue(nscp.settingsFile, SECTION, "backup token");

    beforeAll(() => {
      nscp = new NscpInstance();
    });

    afterAll(async () => {
      await nscp.stop();
    });

    it("stores a hash of the token, not the token", async () => {
      const r = await nscp.run(["ncpa", "token", "--set", TOKEN]);
      expect(r.all).toContain("stored hashed");
      expect(r.all).not.toContain(TOKEN);
      expect(isStoredHash(token())).toBe(true);
      expect(storedHashMatches(token(), TOKEN)).toBe(true);
    });

    it("--backup stores the backup token the same way and leaves the token alone", async () => {
      const before = token();
      const r = await nscp.run(["ncpa", "token", "--set", BACKUP, "--backup"]);
      expect(r.all).toContain("backup token");
      expect(token()).toBe(before);
      expect(isStoredHash(backup())).toBe(true);
      expect(storedHashMatches(backup(), BACKUP)).toBe(true);
    });

    it("stores a value that already is a hash as it is", async () => {
      // Copied from another agent: hashing it again would lock the poller out.
      const copied = pbkdf2StoredForm("copied-token");
      await nscp.run(["ncpa", "token", "--set", copied]);
      expect(token()).toBe(copied);
      // Back to the suite's token for the end-to-end check below.
      await nscp.run(["ncpa", "token", "--set", TOKEN]);
      expect(storedHashMatches(token(), TOKEN)).toBe(true);
    });

    it("the agent then verifies check_ncpa's clear-text token against the hash", async () => {
      await nscp.configure({
        "/modules": { NCPAServer: "enabled", CheckHelpers: "enabled" },
        "/settings/default": { "allowed hosts": "127.0.0.1" },
        [SECTION]: { "auth rate limit max failures": 0 },
      });
      await nscp.waitForPortFree(PORT, { timeoutMs: 30_000 });
      nscp.start();
      await nscp.waitForPort(PORT, { timeoutMs: 30_000 });
      const primary = await get(`/api/plugins/check_ok?token=${TOKEN}&check=1`).expect(200);
      expect(primary.body.returncode).toBe(0);
      const second = await get(`/api/plugins/check_ok?token=${BACKUP}&check=1`).expect(200);
      expect(second.body.returncode).toBe(0);
      const wrong = await get(`/api/plugins/check_ok?token=${TOKEN}x&check=1`).expect(200);
      expect(wrong.body).toEqual({ error: "Incorrect credentials given." });
    });
  });

  describe("with bind to", () => {
    let nscp: NscpInstance;
    // A local address other than loopback, when the host has one: allowed, so
    // only the bind can keep it out.
    const other = Object.values(os.networkInterfaces())
      .flat()
      .find((i) => i && i.family === "IPv4" && !i.internal)?.address;

    beforeAll(async () => {
      nscp = await startNcpa(
        { token: TOKEN },
        {
          "/settings/default": {
            "allowed hosts": other ? `127.0.0.1,${other}` : "127.0.0.1",
            "bind to": "127.0.0.1",
          },
        },
      );
    });

    afterAll(async () => {
      await nscp?.stop();
    });

    it("answers on the address it is bound to", async () => {
      const res = await get(`/api/plugins/check_ok?token=${TOKEN}&check=1`).expect(200);
      expect(res.body.returncode).toBe(0);
    });

    it("does not listen on any other interface", async () => {
      if (!other) return;
      // Refused by the kernel, not accepted and dropped by the allow-list.
      const code = await new Promise<string | undefined>((resolve) => {
        const socket = net.connect(PORT, other);
        socket.once("connect", () => {
          socket.destroy();
          resolve("connected");
        });
        socket.once("error", (e: NodeJS.ErrnoException) => resolve(e.code));
      });
      expect(code).toBe("ECONNREFUSED");
    });
  });

  describe("with a certificate path the file system refuses", () => {
    let nscp: NscpInstance | undefined;

    afterAll(async () => {
      await nscp?.stop();
    });

    it("reports it and keeps the module loaded", async () => {
      // A symlink loop: looking at the path fails with an error (ELOOP) rather
      // than "not found", the way an unreadable certificate folder does for a
      // service account. The certificate checks ran outside the module's own
      // error handling, so that error escaped loading and the plugin manager
      // unloaded the module, where no reload could bring it back. The checks
      // no longer throw at all: the error is reported in words and the
      // listener refuses to start in the clear, with the module still loaded.
      if (onWindows) return;
      nscp = new NscpInstance();
      const loop = path.join(nscp.workDir, "loop");
      fs.symlinkSync(loop, loop);
      await nscp.configure({
        "/modules": { NCPAServer: "enabled" },
        "/settings/default": { "allowed hosts": "127.0.0.1" },
        "/settings/NCPA/server": { token: TOKEN, certificate: path.join(loop, "certificate.pem") },
      });
      await nscp.waitForPortFree(PORT, { timeoutMs: 30_000 });
      nscp.start();
      await waitForLog(nscp, "NCPA listener has NOT been started");
      const out = nscp.capturedStdout();
      expect(out).toContain(
        `Could not check the certificate ${path.join(loop, "certificate.pem")}`,
      );
      expect(out).not.toMatch(
        /refused to load|Failed to load|Unknown exception in: NSLoadModuleEx/,
      );
    });
  });

  describe("when the port is taken", () => {
    let nscp: NscpInstance | undefined;
    let squatter: net.Server | undefined;

    afterAll(async () => {
      await nscp?.stop();
      await new Promise<void>((r) => (squatter ? squatter.close(() => r()) : r()));
    });

    it("says the listener did not start", async () => {
      nscp = new NscpInstance();
      await nscp.configure({
        "/modules": { NCPAServer: "enabled" },
        "/settings/default": { "allowed hosts": "127.0.0.1" },
        "/settings/NCPA/server": { token: TOKEN },
      });
      await nscp.waitForPortFree(PORT, { timeoutMs: 30_000 });
      squatter = net.createServer();
      await new Promise<void>((r) => squatter!.listen(PORT, "0.0.0.0", () => r()));
      nscp.start();
      // It used to log "listening on port 5693" here.
      await waitForLog(nscp, "NCPA listener has NOT been started on port");
      expect(nscp.capturedStdout()).not.toContain("NCPA: listening on");
    });
  });
});
