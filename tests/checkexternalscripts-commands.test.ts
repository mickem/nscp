/**
 * Exercises the CheckExternalScripts module end-to-end against the real nscp
 * binary, over the one-shot CLI / client-query path (no server/port/docker).
 *
 * These cover the security-relevant behaviour of the module: the `ext-scr
 * install` argument-lockdown tool (cross-platform), and — on the Unix launcher —
 * These cover the security-relevant behaviour of the module: the `ext-scr
 * install` argument-lockdown tool (cross-platform), and — on the Unix launcher —
 * the command timeout on a runaway script, the shell-fallback metacharacter
 * guard, and the refusal of the Windows-only run-as (`user`/`password`) keys;
 * plus output capture on the Windows launcher.
 *
 * The Unix launcher has a gtest of its own that pins the captured bytes
 * exactly, `include/process/execute_process_unix_test.cpp`. Its CMake target
 * is built `if(NOT WIN32)` and there is no w32 counterpart, so the Windows
 * block at the bottom is the only thing standing between a launcher change
 * and a silent loss of check output on Windows.
 */
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { performance } from "node:perf_hooks";

import execa from "execa";
import request from "supertest";

import {
  CRITICAL,
  NscpInstance,
  OK,
  REST_URL,
  UNKNOWN,
  WARNING,
  bundledLuaScript,
  describeOnUnix,
  describeOnWindows,
  executeQuery,
  messageOf,
  nscpBin,
  onWindows,
  setupQueryNscp,
} from "@fixtures/index";

jest.setTimeout(120_000);

// The timeout / shell-fallback cases drive the POSIX launcher (fork/execvp,
// /bin/sh, /bin/echo), so they run only on Unix (`describeOnUnix`), and the
// capture cases drive the Windows one (CreatePipe, the STARTUPINFOEX inherit
// list, the chunked ReadFile drain), so they run only there (`describeOnWindows`).
describe("CheckExternalScripts — ext-scr install argument lockdown (settings path)", () => {
  let nscp: NscpInstance;

  beforeAll(() => {
    nscp = new NscpInstance();
  });

  /** Read a single settings value back from the store. */
  async function getSetting(settingsPath: string, key: string): Promise<string> {
    const r = await nscp.run(["settings", "--show", "--path", settingsPath, "--key", key], {
      allowFailure: true,
    });
    return (r.all ?? `${r.stdout}\n${r.stderr}`).trim();
  }

  it("`ext-scr install --arguments=false` actually disables arguments on the path the module reads", async () => {
    // Start from a permissive config written where the module actually reads it.
    await nscp.configure({
      "/settings/external scripts": { "allow arguments": "true", "allow nasty characters": "true" },
    });

    // The lockdown tool must clear it on the same path. Before the fix it wrote
    // to `/settings/external scripts/server`, which nothing reads, so the
    // permissive value below stayed in force — a fail-dangerous no-op.
    const r = await nscp.run(["ext-scr", "install", "--arguments=false"], { allowFailure: true });
    const out = r.all ?? `${r.stdout}\n${r.stderr}`;
    expect(out).toMatch(/Arguments are NOT allowed/i);

    expect(await getSetting("/settings/external scripts", "allow arguments")).toMatch(/false/i);
    expect(await getSetting("/settings/external scripts", "allow nasty characters")).toMatch(
      /false/i,
    );
  });

  it("`ext-scr install --arguments=safe` enables arguments but not nasty characters", async () => {
    await nscp.configure({
      "/settings/external scripts": {
        "allow arguments": "false",
        "allow nasty characters": "false",
      },
    });

    const r = await nscp.run(["ext-scr", "install", "--arguments=safe"], { allowFailure: true });
    const out = r.all ?? `${r.stdout}\n${r.stderr}`;
    expect(out).toMatch(/SAFE Arguments are allowed/i);

    expect(await getSetting("/settings/external scripts", "allow arguments")).toMatch(/true/i);
    expect(await getSetting("/settings/external scripts", "allow nasty characters")).toMatch(
      /false/i,
    );
  });
});

describe("CheckExternalScripts — `script root = ${scripts}`, the key's old default written out", () => {
  // The key names the scripts folder, defaulting to ${scripts}, and the
  // documentation once told operators to write that line out. Written out it
  // is still the default, not a configured root (include/scripts/script_root.hpp
  // compares the expanded value against ${scripts}): the sandbox stays on
  // ${scripts}, and on Windows the built-in layout keeps the installation
  // directory as the start directory even under a `[paths] scripts` override.
  it("keeps the show sandbox on ${scripts}", async () => {
    const nscp = new NscpInstance();
    await nscp.configure({ "/settings/external scripts": { "script root": "${scripts}" } });
    const r = await nscp.run(["ext-scr", "show", "--script", bundledLuaScript("mock")], {
      allowFailure: true,
    });
    const out = r.all ?? `${r.stdout}\n${r.stderr}`;
    expect(out).not.toContain("Not allowed outside");
    expect(out).toContain("Registry");
    expect(r.exitCode).toBe(0);
  });
});

describeOnUnix("CheckExternalScripts — command timeout enforcement (POSIX launcher)", () => {
  // A runaway script must be killed at the configured timeout and reported, not
  // left running. On Unix the shell-fallback path used to run through popen(),
  // which hid the child pid and blocked forever with the timeout unenforced;
  // both paths now go through the same fork/exec + deadline machinery.
  let nscp: NscpInstance;
  let scriptsDir: string;

  beforeAll(() => {
    scriptsDir = fs.mkdtempSync(path.join(os.tmpdir(), "nscp-extscr-"));
    fs.writeFileSync(path.join(scriptsDir, "sleeper.sh"), "#!/bin/sh\nsleep 30\necho done\n", {
      mode: 0o755,
    });
    fs.writeFileSync(path.join(scriptsDir, "hello.sh"), "#!/bin/sh\necho hello-from-script\n", {
      mode: 0o755,
    });

    nscp = new NscpInstance();
  });

  afterAll(() => {
    fs.rmSync(scriptsDir, { recursive: true, force: true });
  });

  /** Boot the module and run one script command via the client-query path. */
  async function query(command: string) {
    const r = await nscp.run(
      ["client", "--module", "CheckExternalScripts", "--boot", "--query", command],
      { allowFailure: true },
    );
    return { out: r.all ?? `${r.stdout}\n${r.stderr}`, code: r.exitCode };
  }

  it("runs the script in the folder above ${scripts}, the directory `scripts/x.sh` is spelled from", async () => {
    // The default layout: the scripts folder's parent is where a script starts
    // (the installation directory on Windows, the folder the shipped unit
    // sets on Linux), and the agent now sets it itself rather than leaving the
    // child wherever the service happened to be started.
    await nscp.configure({
      "/modules": { CheckExternalScripts: "enabled" },
      "/settings/external scripts/scripts": { check_where: "/bin/sh -c pwd" },
    });
    const { out } = await query("check_where");
    const scripts = fs.realpathSync(nscp.pathOverrides.scripts);
    expect(out.trim().split("\n").pop()).toContain(path.dirname(scripts));
  });

  it("kills a script that exceeds the timeout and reports it", async () => {
    await nscp.configure({
      "/modules": { CheckExternalScripts: "enabled" },
      "/settings/external scripts": { timeout: "2" },
      "/settings/external scripts/scripts": {
        check_sleeper: `/bin/sh ${path.join(scriptsDir, "sleeper.sh")}`,
      },
    });

    const started = Date.now();
    const { out } = await query("check_sleeper");
    const elapsed = (Date.now() - started) / 1000;

    // Enforced near the 2s timeout, nowhere near the script's 30s sleep.
    expect(elapsed).toBeLessThan(20);
    expect(out).toMatch(/did.?n.?t terminate|timeout/i);
  });

  it("runs a fast script to completion and returns its output", async () => {
    await nscp.configure({
      "/modules": { CheckExternalScripts: "enabled" },
      "/settings/external scripts": { timeout: "10" },
      "/settings/external scripts/scripts": {
        check_hello: `/bin/sh ${path.join(scriptsDir, "hello.sh")}`,
      },
    });

    const { out } = await query("check_hello");
    expect(out).toMatch(/hello-from-script/);
  });

  it("hands the script only its own stdio, not the service's descriptors", async () => {
    // The pipe is created close-on-exec and the child closes everything above
    // stderr before the exec, so nothing the service holds (sockets, the log
    // file, another script's pipe) is the script's to read or write. `ls` lists
    // its own descriptor table: 0-2 plus the directory it is reading (3).
    if (!fs.existsSync("/proc/self/fd")) return;
    fs.writeFileSync(path.join(scriptsDir, "fds.sh"), "#!/bin/sh\nls /proc/self/fd\n", {
      mode: 0o755,
    });
    await nscp.configure({
      "/modules": { CheckExternalScripts: "enabled" },
      "/settings/external scripts": { timeout: "10" },
      "/settings/external scripts/scripts": {
        check_fds: `/bin/sh ${path.join(scriptsDir, "fds.sh")}`,
      },
    });

    const { out } = await query("check_fds");

    const fds = out
      .split(/\r?\n/)
      .map((line) => line.trim())
      .filter((line) => /^\d+$/.test(line))
      .map(Number);
    expect(fds).toEqual(expect.arrayContaining([0, 1, 2]));
    expect(fds.filter((fd) => fd > 3)).toEqual([]);
  });
});

describeOnUnix("CheckExternalScripts — shell-fallback metacharacter guard (POSIX launcher)", () => {
  // When a command template is not argv-safe (e.g. it contains a backslash the
  // tokeniser rejects), the command degrades to the shell fallback and the
  // stricter SHELL_METACHARS set is applied to user arguments. `%` and `^`
  // (cmd.exe variable expansion / escape) must be blocked there.
  let nscp: NscpInstance;

  beforeAll(() => {
    nscp = new NscpInstance();
    // A backslash escape (`\x`) makes the template tokeniser throw, forcing the
    // shell-fallback path where the SHELL_METACHARS guard runs. Arguments are
    // allowed but nasty characters are not. CSimpleIni stores values verbatim,
    // so the backslash survives into the stored command template.
    const ini = [
      "[/modules]",
      "CheckExternalScripts = enabled",
      "",
      "[/settings/external scripts]",
      "allow arguments = true",
      "allow nasty characters = false",
      "",
      "[/settings/external scripts/scripts]",
      "check_fallback = /bin/echo not\\xargv $ARG1$",
      "",
    ].join("\n");
    fs.writeFileSync(nscp.settingsFile, ini);
  });

  async function query(arg: string) {
    const r = await nscp.run(
      ["client", "--module", "CheckExternalScripts", "--boot", "--query", "check_fallback", arg],
      { allowFailure: true },
    );
    return r.all ?? `${r.stdout}\n${r.stderr}`;
  }

  it.each(["pct%val", "car^et"])(
    "rejects an argument containing a cmd.exe metacharacter (%s)",
    async (arg) => {
      const out = await query(arg);
      expect(out).toMatch(/illegal characters/i);
    },
  );

  it("still runs a clean argument through the shell fallback", async () => {
    const out = await query("plainvalue");
    expect(out).toMatch(/plainvalue/);
    expect(out).not.toMatch(/illegal characters/i);
  });
});

describeOnUnix("CheckExternalScripts — run-as user settings are refused (POSIX launcher)", () => {
  // `user`, `domain` and `password` are implemented by the Windows launcher
  // only. The Unix launcher used to ignore them silently, so a script an
  // operator had sandboxed with `user = nobody` ran as the service identity.
  // The command must now fail with a message pointing at sudo, and the script
  // must not run at all.
  let nscp: NscpInstance;
  let scriptsDir: string;
  let marker: string;

  beforeAll(() => {
    scriptsDir = fs.mkdtempSync(path.join(os.tmpdir(), "nscp-extscr-runas-"));
    marker = path.join(scriptsDir, "ran.marker");
    fs.writeFileSync(
      path.join(scriptsDir, "hello.sh"),
      `#!/bin/sh\ntouch "${marker}"\necho hello-from-script\n`,
      { mode: 0o755 },
    );
    nscp = new NscpInstance();
  });

  afterAll(() => {
    fs.rmSync(scriptsDir, { recursive: true, force: true });
  });

  async function query(command: string) {
    const r = await nscp.run(
      ["client", "--module", "CheckExternalScripts", "--boot", "--query", command],
      { allowFailure: true },
    );
    return r.all ?? `${r.stdout}\n${r.stderr}`;
  }

  /**
   * Write the ini directly (rather than `nscp settings --set`, which only adds
   * keys) so each case starts from exactly the script section it names.
   */
  function configure(extra: string[]) {
    const ini = [
      "[/modules]",
      "CheckExternalScripts = enabled",
      "",
      "[/settings/external scripts]",
      "timeout = 10",
      "",
      "[/settings/external scripts/scripts/check_as_user]",
      `command = /bin/sh ${path.join(scriptsDir, "hello.sh")}`,
      ...extra,
      "",
    ].join("\n");
    fs.writeFileSync(nscp.settingsFile, ini);
  }

  it("refuses a script configured with `user` and points at sudo", async () => {
    configure(["user = nobody"]);
    const out = await query("check_as_user");
    expect(out).toMatch(/only supported on Windows/i);
    expect(out).toMatch(/sudo/);
    expect(out).not.toMatch(/hello-from-script/);
    expect(fs.existsSync(marker)).toBe(false);
  });

  it("refuses a script configured with only a `password`, without echoing it", async () => {
    configure(["password = s3cr3t-run-as"]);
    const out = await query("check_as_user");
    expect(out).toMatch(/only supported on Windows/i);
    expect(out).not.toMatch(/s3cr3t-run-as/);
    expect(out).not.toMatch(/hello-from-script/);
    expect(fs.existsSync(marker)).toBe(false);
  });

  it("still runs the same script once the run-as keys are removed", async () => {
    configure([]);
    const out = await query("check_as_user");
    expect(out).toMatch(/hello-from-script/);
    expect(out).not.toMatch(/only supported on Windows/i);
  });
});

describeOnWindows("CheckExternalScripts — output capture (Windows launcher)", () => {
  // Everything here asserts on the *content* the agent read back, not merely
  // that the command succeeded: a launcher that hands the child the wrong
  // pipe end, or that stops draining early, still "works" by every other
  // measure while returning truncated or empty output.
  let nscp: NscpInstance;
  let scriptsDir: string;

  const MARKER = "nscp-win-capture-7c1f";
  // Comfortably past the launcher's ~4 KiB read chunk, so the drain loop has
  // to run many times and stitch the pieces back together in order.
  const BIG_LINES = 200;
  const BIG_FILL = "A".repeat(200);
  const lineTag = (n: number) => `LINE${String(n).padStart(3, "0")}`;

  const script = (name: string) => path.join(scriptsDir, name);

  beforeAll(() => {
    scriptsDir = fs.mkdtempSync(path.join(os.tmpdir(), "nscp-extscr-win-"));
    fs.writeFileSync(script("hello.bat"), `@echo off\r\necho OK: ${MARKER}\r\n`);
    fs.writeFileSync(script("stderr.bat"), `@echo off\r\necho ${MARKER}-on-stderr 1>&2\r\n`);
    fs.writeFileSync(
      script("critical.bat"),
      `@echo off\r\necho ${MARKER}-critical\r\nexit /b 2\r\n`,
    );
    const big = ["@echo off"];
    for (let i = 1; i <= BIG_LINES; i++) {
      big.push(`echo ${lineTag(i)}-${BIG_FILL}`);
    }
    fs.writeFileSync(script("big.bat"), `${big.join("\r\n")}\r\n`);
    // ping is the batch-file sleep that needs no console: -n 31 waits ~30s.
    fs.writeFileSync(
      script("sleeper.bat"),
      `@echo off\r\nping -n 31 127.0.0.1 >nul\r\necho done\r\n`,
    );
    nscp = new NscpInstance();
  });

  afterAll(() => {
    fs.rmSync(scriptsDir, { recursive: true, force: true });
  });

  async function configure(scripts: Record<string, string>, timeout = "30", killTree = false) {
    await nscp.configure({
      "/modules": { CheckExternalScripts: "enabled" },
      "/settings/external scripts": { timeout, "kill tree": killTree ? "true" : "false" },
      "/settings/external scripts/scripts": scripts,
    });
  }

  /** Boot the module and run one script command via the client-query path.
   *  `timeout` is how long the harness lets the client run (default 30s):
   *  it must exceed the script timeout, or the client is killed before it
   *  can report the timeout. */
  async function query(command: string, timeout?: number) {
    const r = await nscp.run(
      ["client", "--module", "CheckExternalScripts", "--boot", "--query", command],
      {
        allowFailure: true,
        timeout,
      },
    );
    return { out: r.all ?? `${r.stdout}\n${r.stderr}`, code: r.exitCode };
  }

  it("reads a script's output back verbatim", async () => {
    await configure({ check_hello: `cmd /c ${script("hello.bat")}` });

    const { out, code } = await query("check_hello");

    expect(out).toContain(`OK: ${MARKER}`);
    expect(code).toBe(0);
  });

  it("reads output from a script the launcher starts directly", async () => {
    // No `cmd /c` and no backslash, so the template tokenises and the argv
    // path is taken: CreateProcess with lpApplicationName and the inherit
    // list, rather than the legacy single-string command line.
    await configure({ check_direct: script("hello.bat").replace(/\\/g, "/") });

    const { out } = await query("check_direct");

    expect(out).toContain(`OK: ${MARKER}`);
  });

  it("reads output far larger than one read buffer, complete and in order", async () => {
    await configure({ check_big: `cmd /c ${script("big.bat")}` });

    const { out } = await query("check_big");

    // Every line is present exactly once, so nothing was dropped between two
    // reads of the pipe...
    expect(out.match(/LINE\d{3}-/g) ?? []).toHaveLength(BIG_LINES);
    // ...the first and the last both survived...
    expect(out).toContain(`${lineTag(1)}-${BIG_FILL}`);
    expect(out).toContain(`${lineTag(BIG_LINES)}-${BIG_FILL}`);
    // ...and they came back in the order the script printed them.
    expect(out.indexOf(`${lineTag(1)}-`)).toBeLessThan(out.indexOf(`${lineTag(BIG_LINES)}-`));
  });

  it("captures what a script writes to stderr", async () => {
    await configure({ check_stderr: `cmd /c ${script("stderr.bat")}` });

    const { out } = await query("check_stderr");

    expect(out).toContain(`${MARKER}-on-stderr`);
  });

  it("maps a script's exit code to the check status", async () => {
    await configure({ check_critical: `cmd /c ${script("critical.bat")}` });

    const { out, code } = await query("check_critical");

    expect(out).toContain(`${MARKER}-critical`);
    expect(code).toBe(2); // CRITICAL
  });

  it("kills a script that exceeds the timeout and reports it", async () => {
    await configure({ check_sleeper: `cmd /c ${script("sleeper.bat")}` }, "2");

    const started = Date.now();
    const { out } = await query("check_sleeper");
    const elapsed = (Date.now() - started) / 1000;

    // Enforced near the 2s timeout, nowhere near the script's 30s ping.
    expect(elapsed).toBeLessThan(25);
    expect(out).toMatch(/did.?n.?t terminate|timeout/i);
  });

  it("ends the processes a timed-out script started, not only the script (Ticket #133)", async () => {
    // The script starts a ping that outlives it and records its PID. With
    // `kill tree` the script runs in a job object, which ends the ping with
    // it. The timeout leaves room for PowerShell to start and write the PID
    // file first: a cold start on a busy runner took most of the 10s this
    // used to allow, and the script was ended before it had written it.
    const pidFile = script("timeout-grandchild.pid");
    fs.writeFileSync(script("spawner-timeout.ps1"), spawnerScript(pidFile));
    await configure({ check_spawner: powershell(script("spawner-timeout.ps1")) }, "30", true);

    // The harness must outlast the 30s script timeout plus boot and the
    // tree kill; its own default is also 30s, which killed the client first.
    const { out } = await query("check_spawner", 90_000);

    expect(out).toMatch(/did.?n.?t terminate|timeout/i);
    const pid = readPid(pidFile);
    try {
      expect(await waitUntilGone(pid)).toBe(true);
    } finally {
      endIfAlive(pid);
    }
  });
});

/** A PowerShell script that starts a 4-minute ping, writes the ping's PID to
 *  `pidFile` and then sleeps for two minutes. */
function spawnerScript(pidFile: string): string {
  return [
    "$p = Start-Process -FilePath ping.exe -ArgumentList '-n','240','127.0.0.1' -PassThru -WindowStyle Hidden",
    `Set-Content -Path '${pidFile}' -Value $p.Id`,
    "Start-Sleep -Seconds 120",
    "",
  ].join("\r\n");
}

function powershell(file: string): string {
  return `powershell.exe -NoProfile -ExecutionPolicy Bypass -NonInteractive -File ${file}`;
}

function readPid(pidFile: string): number {
  expect(fs.existsSync(pidFile)).toBe(true);
  const pid = Number.parseInt(fs.readFileSync(pidFile, "utf8").trim(), 10);
  expect(pid).toBeGreaterThan(0);
  return pid;
}

function isAlive(pid: number): boolean {
  try {
    process.kill(pid, 0);
    return true;
  } catch {
    return false;
  }
}

/** True once `pid` is gone; ending a job is not instantaneous. */
async function waitUntilGone(pid: number, timeoutMs = 5_000): Promise<boolean> {
  const deadline = performance.now() + timeoutMs;
  while (isAlive(pid)) {
    if (performance.now() >= deadline) return false;
    await new Promise((r) => setTimeout(r, 100));
  }
  return true;
}

function endIfAlive(pid: number): void {
  if (isAlive(pid)) process.kill(pid);
}

describeOnWindows("CheckExternalScripts — stopping the agent ends a running script's process tree (Ticket #205)", () => {
  // A script still running at shutdown is a call in flight inside the module,
  // so its unload was refused after a 5s wait and the script - and the
  // PowerShell children it started - outlived the agent. The fixture's stop()
  // is a hard kill on Windows, which never reaches shutdown, so this starts
  // its own `nscp test` and ends it with `exit` on stdin, the way the console
  // does, while a REST query has the script running.
  let nscp: NscpInstance;
  let scriptsDir: string;
  let pidFile: string;
  let agent: execa.ExecaChildProcess | undefined;

  beforeAll(async () => {
    scriptsDir = fs.mkdtempSync(path.join(os.tmpdir(), "nscp-extscr-stop-"));
    pidFile = path.join(scriptsDir, "stop-grandchild.pid");
    const spawner = path.join(scriptsDir, "spawner-stop.ps1");
    fs.writeFileSync(spawner, spawnerScript(pidFile));
    nscp = new NscpInstance();
    await nscp.configure({
      "/modules": { CheckExternalScripts: "enabled", WEBServer: "enabled" },
      "/settings/default": { password: "default-password", "allowed hosts": "127.0.0.1,::1" },
      "/settings/WEB/server/roles": { full: "*" },
      "/settings/WEB/server/users/admin": { role: "full", password: "default-password" },
      // Far past the test's own budget: only the shutdown may end the script.
      // `kill tree` puts the script in the job that ends its children too.
      "/settings/external scripts": { timeout: "600", "kill tree": "true" },
      "/settings/external scripts/scripts": { check_spawner: powershell(spawner) },
    });
  });

  afterAll(async () => {
    if (agent && agent.exitCode === null) agent.kill("SIGKILL");
    fs.rmSync(scriptsDir, { recursive: true, force: true });
  });

  it("ends the script and what it started, and the agent exits", async () => {
    await nscp.waitForPortFree(8443, { timeoutMs: 30_000 });
    const overrides = Object.entries(nscp.pathOverrides).flatMap(([k, v]) => ["--path-override", `${k}=${v}`]);
    agent = execa(nscpBin(), ["test", "--settings", nscp.settingsFile, ...overrides], {
      cwd: nscp.workDir,
      reject: false,
      stdin: "pipe",
      all: true,
    });
    let console_ = "";
    agent.all?.on("data", (b: Buffer) => {
      console_ += b.toString();
    });
    await nscp.waitForPort(8443, { timeoutMs: 30_000 });
    const login = await request(REST_URL)
      .get("/api/v1/login")
      .auth("admin", "default-password")
      .trustLocalhost(true)
      .expect(200);
    const key = login.body.key as string;

    // The agent goes away under this request, so it may fail; only the
    // script's fate is asserted.
    const pending = executeQuery(key, "check_spawner").catch((e: unknown) => e);
    const deadline = performance.now() + 30_000;
    while (!fs.existsSync(pidFile) && performance.now() < deadline) {
      await new Promise((r) => setTimeout(r, 200));
    }
    const pid = readPid(pidFile);
    try {
      agent.stdin?.write("exit\n");
      agent.stdin?.end();
      // Generous: a fleet-enrolled build directory spends ~60s stopping fleet
      // sync before shutdown reaches the modules.
      await Promise.race([agent, new Promise((r) => setTimeout(r, 120_000))]);

      // The console tail says where shutdown stopped, should it not finish.
      // Before `pending`: that query cannot return while the agent lives.
      if (agent.exitCode === null) throw new Error(`nscp test did not exit after 'exit':\n${console_.slice(-3000)}`);
      await pending;
      expect(await waitUntilGone(pid)).toBe(true);
    } finally {
      endIfAlive(pid);
    }
  }, 240_000);
});

describe("CheckExternalScripts — argument substitution, lockdown and command names", () => {
  // Port of scripts/python/test_external_script.py. A `check_test` script echoes
  // its first three arguments and maps $1 to an exit code, so the message shows
  // exactly what reached argv and the status shows the script ran. The same
  // cases run against a shell script on Unix and a batch file on Windows.
  //
  // The Windows command is written with backslashes, as the legacy test's
  // `scripts\check_test.bat` was: that is what an operator writes, and it takes
  // the launcher's single-string path (the tokeniser rejects the backslash)
  // rather than the argv one. On that path NSCP re-quotes each argument and
  // cmd's `%n` echoes the quotes back, so the expected messages keep them.
  // On Unix the template tokeniser consumes the quotes before argv is built.
  let nscp: NscpInstance;
  let scriptsDir: string;

  const DIGITS = "0123456789".repeat(10);
  const ext = onWindows ? "bat" : "sh";
  const script = (name: string) => path.join(scriptsDir, `${name}.${ext}`);
  /** How a quoted template argument reads once it reaches the script. */
  const q = (s: string) => (onWindows ? `"${s}"` : s);

  beforeAll(() => {
    scriptsDir = fs.mkdtempSync(path.join(os.tmpdir(), "nscp-extscr-args-"));
    if (onWindows) {
      const exits = ["CRIT 2", "WARN 1", "UNKNOWN 3"].map((e) => {
        const [arg, code] = e.split(" ");
        return `IF "%1" == "${arg}" exit /B ${code}`;
      });
      fs.writeFileSync(
        script("check_ok"),
        "@echo OK: Everything is going to be fine\r\n@exit 0\r\n",
      );
      fs.writeFileSync(
        script("check_test"),
        [
          "@echo off",
          "echo Test arguments are: (%1 %2 %3)",
          // One echo per line: inside `( a & b )` cmd keeps the space before
          // each `&`, so every line would end in a trailing blank.
          'IF NOT "%1" == "LONG" GOTO :SHORT',
          ...Array.from({ length: 11 }, () => `echo ${DIGITS}`),
          ":SHORT",
          ...exits,
          "exit /B 0",
          "",
        ].join("\r\n"),
      );
    } else {
      fs.writeFileSync(
        script("check_ok"),
        "#!/bin/sh\necho OK: Everything is going to be fine\nexit 0\n",
        {
          mode: 0o755,
        },
      );
      fs.writeFileSync(
        script("check_test"),
        [
          "#!/bin/sh",
          'echo "Test arguments are: ($1 $2 $3)"',
          `if [ "$1" = "LONG" ]; then for i in 1 2 3 4 5 6 7 8 9 10 11; do echo ${DIGITS}; done; fi`,
          'if [ "$1" = "CRIT" ]; then exit 2; fi',
          'if [ "$1" = "WARN" ]; then exit 1; fi',
          'if [ "$1" = "UNKNOWN" ]; then exit 3; fi',
          "exit 0",
          "",
        ].join("\n"),
        { mode: 0o755 },
      );
    }
    nscp = new NscpInstance();
  });

  afterAll(() => {
    fs.rmSync(scriptsDir, { recursive: true, force: true });
  });

  /**
   * Write the ini directly so each block starts from exactly the lockdown
   * flags it names (`nscp settings --set` only adds keys).
   */
  function configure(allowArguments: boolean, allowNasty: boolean) {
    const ini = [
      "[/modules]",
      "CheckExternalScripts = enabled",
      "",
      "[/settings/external scripts]",
      "timeout = 30",
      `allow arguments = ${allowArguments}`,
      `allow nasty characters = ${allowNasty}`,
      "",
      "[/settings/external scripts/scripts]",
      `tes_UPPER_lower = ${script("check_ok")}`,
      `tes_script_ok = ${script("check_ok")}`,
      `tes_script_test = ${script("check_test")}`,
      `tes_sa_test = ${script("check_test")} "ARG1" "ARG 2" "A R G 3"`,
      `tes_sca = ${script("check_test")} $ARG1$ "$ARG2$" "$ARG3$"`,
      "",
      "[/settings/external scripts/alias]",
      "alias_UPPER_lower = tes_UPPER_lower",
      "",
    ].join("\n");
    fs.writeFileSync(nscp.settingsFile, ini);
  }

  /** Run one command; the message is stdout with line endings normalised. */
  async function query(
    command: string,
    args: string[] = [],
  ): Promise<{ message: string; code: number }> {
    // `--log critical` keeps the module's own error lines (a refused argument
    // is logged as well as returned) out of the stdout the message is read from.
    const r = await nscp.run(
      [
        "client",
        "--log",
        "critical",
        "--module",
        "CheckExternalScripts",
        "--boot",
        "--query",
        command,
        ...args,
      ],
      { allowFailure: true },
    );
    const message = r.stdout.replace(/\r/g, "\n").replace(/\n+/g, "\n").trim();
    return { message, code: r.exitCode };
  }

  describe("with arguments not allowed", () => {
    beforeAll(() => configure(false, false));

    it("runs a script with no arguments", async () => {
      expect(await query("tes_script_ok")).toEqual({
        message: "OK: Everything is going to be fine",
        code: OK,
      });
      expect(await query("tes_script_test")).toEqual({
        message: "Test arguments are: (  )",
        code: OK,
      });
    });

    it("passes the arguments fixed in the template", async () => {
      expect(await query("tes_sa_test")).toEqual({
        message: `Test arguments are: (${q("ARG1")} ${q("ARG 2")} ${q("A R G 3")})`,
        code: OK,
      });
    });

    it("refuses caller-supplied arguments", async () => {
      expect(await query("tes_script_test", ["NOT ALLOWED"])).toEqual({
        message: "Arguments not allowed see the agent log for details",
        code: UNKNOWN,
      });
    });
  });

  describe("with arguments allowed", () => {
    beforeAll(() => configure(true, false));

    it.each([
      ["OK", OK],
      ["WARN", WARNING],
      ["CRIT", CRITICAL],
      ["UNKNOWN", UNKNOWN],
    ])("substitutes $ARG1$=%s and leaves unsupplied $ARGn$ verbatim", async (arg, code) => {
      // Argument isolation (0.13+): an unsubstituted `$ARGn$` reaches the script
      // as-is instead of being expanded to nothing by a shell.
      expect(await query("tes_sca", [arg])).toEqual({
        message: `Test arguments are: (${arg} ${q("$ARG2$")} ${q("$ARG3$")})`,
        code,
      });
    });

    it("keeps an argument with spaces as one argument", async () => {
      expect(
        await query("tes_sca", ["OK", "String with space", "A long long option with many spaces"]),
      ).toEqual({
        message: `Test arguments are: (OK ${q("String with space")} ${q("A long long option with many spaces")})`,
        code: OK,
      });
    });

    it("returns multi-line output whole", async () => {
      const expected = [
        `Test arguments are: (LONG ${q("$ARG2$")} ${q("$ARG3$")})`,
        ...Array(11).fill(DIGITS),
      ];
      expect(await query("tes_sca", ["LONG"])).toEqual({ message: expected.join("\n"), code: OK });
    });

    it("refuses nasty characters", async () => {
      expect(await query("tes_sca", ["OK", "$$$ \\ \\", "$$$ \\ \\"])).toEqual({
        message:
          "Request contained illegal characters set /settings/external scripts/allow nasty characters=true!",
        code: UNKNOWN,
      });
    });
  });

  describe("command names over REST", () => {
    // Over REST (and NRPE) the core lowercases the name before the module
    // looks it up. The one-shot client-query path hands it over as typed, so
    // this block needs a running agent.
    let agent: NscpInstance;
    let key: string;

    beforeAll(async () => {
      agent = new NscpInstance();
      key = await setupQueryNscp(agent, "CheckExternalScripts", {
        "/settings/external scripts/scripts": { tes_UPPER_lower: script("check_ok") },
        "/settings/external scripts/alias": { alias_UPPER_lower: "tes_UPPER_lower" },
      });
    });

    afterAll(async () => {
      await agent?.stop();
    });

    it.each(["tes_upper_LOWER", "TES_UPPER_LOWER", "ALIAS_upper_LOWER"])(
      "finds %s whatever its case",
      async (command) => {
        const r = await executeQuery(key, command);
        expect({ result: r.result, message: messageOf(r) }).toEqual({
          result: OK,
          message: "OK: Everything is going to be fine",
        });
      },
    );
  });

  describe("with nasty characters allowed", () => {
    beforeAll(() => configure(true, true));

    it("passes each nasty argument through as one argv element, unmangled", async () => {
      // No shell sits between the template and the script on Unix, so `$` and
      // `\` arrive verbatim.
      const nasty = onWindows ? "$$$ \\ \\" : "$ \\ \\";
      expect(await query("tes_sca", ["OK", nasty, nasty])).toEqual({
        message: `Test arguments are: (OK ${q(nasty)} ${q(nasty)})`,
        code: OK,
      });
    });
  });
});
