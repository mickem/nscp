import * as fs from "fs";
import * as os from "os";
import * as net from "net";
import * as path from "path";
import execa from "execa";

import { registerFailureDumper } from "./log-on-fail";
import { onUnix, onWindows } from "./platform";

type ExecaChildProcess = execa.ExecaChildProcess;
type ExecaReturnValue = execa.ExecaReturnValue;

export function nscpBin(): string {
  if (!process.env.NSCP_BIN) {
    throw new Error("NSCP_BIN not set; global-setup did not run");
  }
  return process.env.NSCP_BIN;
}

/**
 * Pull any AddressSanitizer / LeakSanitizer / UBSan report block out of
 * a captured stderr stream. Returns the concatenated reports (each one
 * being the `==N==` header through the matching `==N==ABORTING` or
 * `SUMMARY:` line), or an empty string if nothing matched. The aim is
 * "definitive — if there was a sanitizer hit, this returns it" rather
 * than "exactly the bytes the sanitizer wrote" — small framing slop is
 * acceptable.
 */
function extractSanitizerReport(stderr: string): string {
  if (!stderr) return "";
  // Sanitizer banners always start with `==NNNN==` and one of the
  // sanitizer names; SUMMARY: is the universal report footer.
  if (
    !/=================================================================\s*\n==\d+==(?:ERROR|WARNING)|^==\d+==(?:ERROR|WARNING|LeakSanitizer)/m.test(
      stderr,
    )
  ) {
    return "";
  }
  const lines = stderr.split("\n");
  const out: string[] = [];
  let inReport = false;
  for (const line of lines) {
    if (/^=+$/.test(line) || /^==\d+==/.test(line)) inReport = true;
    if (inReport) out.push(line);
    if (inReport && /^SUMMARY:|^==\d+==ABORTING/.test(line)) {
      out.push(""); // blank separator between consecutive reports
      inReport = false;
    }
  }
  return out.join("\n");
}

/**
 * The layouts a bundled asset (modules/, lua script, security file, …) can
 * live in, in the order they are tried:
 *
 *   1. `$NSCP_SHARED_DIR/<rel>` — explicit override for unusual installs.
 *   2. `<bindir>/<rel>`         — build tree (scripts/ + security/ sit next
 *                                 to nscp in CMake's output dir).
 *   3. `<bindir>/../lib/nsclient/<rel>` — Debian/RPM install: nscp lives at
 *                                 /usr/sbin/nscp and shared files at
 *                                 /usr/lib/nsclient/ (UNIX_SHARED_PATH_FOLDER
 *                                 in CMakeLists.txt:811). This is the path
 *                                 that fails the bin-relative lookup.
 *   4. `/usr/lib/nsclient/<rel>` — absolute fallback in case the bin dir
 *                                 ever moves but the shared dir doesn't.
 *   5. `/usr/local/lib/nsclient/<rel>` — the same fallback for the macOS
 *                                 package, whose prefix is /usr/local.
 */
function sharedCandidates(rel: string): string[] {
  const binDir = path.dirname(nscpBin());
  const candidates: string[] = [];
  if (process.env.NSCP_SHARED_DIR) {
    candidates.push(path.join(process.env.NSCP_SHARED_DIR, rel));
  }
  candidates.push(path.join(binDir, rel));
  candidates.push(path.join(binDir, "..", "lib", "nsclient", rel));
  if (onUnix) {
    candidates.push(path.join("/usr/lib/nsclient", rel));
    // The macOS package: nscp is /usr/local/sbin/nscp and the shared files
    // sit in /usr/local/lib/nsclient, which the bin-relative lookup above
    // already finds. Listed for the same reason as the Linux path.
    candidates.push(path.join("/usr/local/lib/nsclient", rel));
  }
  return candidates;
}

/** First layout that actually has `rel`, or undefined if none of them do. */
function findSharedOptional(rel: string): string | undefined {
  return sharedCandidates(rel).find((c) => fs.existsSync(c));
}

/** As `findSharedOptional`, but throws (with the search list) when missing. */
function findShared(rel: string): string {
  const found = findSharedOptional(rel);
  if (found) return found;
  throw new Error(
    `Bundled file ${rel} not found. Searched:\n  - ${sharedCandidates(rel).join("\n  - ")}`,
  );
}

/**
 * True when the named module is present in this install and can load.
 * PythonScript and the other optional modules are built only where their
 * dependencies were found (Boost.Python, libpython), so a test that needs one
 * has to ask rather than assume, or it fails on a perfectly good package that
 * simply omits it.
 *
 * `windowsRuntimeDlls` names the runtime DLLs the module needs on Windows
 * (`libmariadb.dll` for CheckMySQL). The plugin loader opens a module with a
 * full-path LoadLibrary, which does not search `modules/`, so such a DLL has
 * to sit next to nscp.exe - the MSI puts it there, a bare zip or build tree
 * may not - and a module whose DLL is missing is built but cannot load.
 */
export function hasModule(name: string, windowsRuntimeDlls: string[] = []): boolean {
  // `.so` on macOS too: CMake gives a MODULE library that suffix on Darwin,
  // and the loader (include/dll/impl_unix.hpp) asks for it by that name.
  const file = onWindows ? `${name}.dll` : `lib${name}.so`;
  if (findSharedOptional(path.join("modules", file)) === undefined) return false;
  if (onUnix) return true;
  const binDir = path.dirname(nscpBin());
  return windowsRuntimeDlls.every((dll) => fs.existsSync(path.join(binDir, dll)));
}

/**
 * Absolute path to a Lua script bundled next to the nscp binary
 * (`<build>/scripts/lua/<name>.lua` in a build tree;
 * `/usr/lib/nsclient/scripts/lua/<name>.lua` on Debian/RPM). Tests pass
 * this to `lua add --script` so the lookup doesn't depend on `${scripts}`
 * expanding to the right place inside a per-test workDir.
 */
export function bundledLuaScript(name: string): string {
  const withExt = name.endsWith(".lua") ? name : `${name}.lua`;
  return findShared(path.join("scripts", "lua", withExt));
}

/**
 * Absolute path to a security file bundled next to the nscp binary
 * (`<build>/security/<name>` in a build tree;
 * `/usr/lib/nsclient/security/<name>` on Debian/RPM) — e.g.
 * `nrpe_dh_2048.pem`. Use to pin NRPEServer's `dh` setting at the file
 * that actually exists in this build, since the per-test
 * `certificate-path` override points at an empty scratch dir where the
 * DH params aren't generated.
 */
export function bundledSecurityFile(name: string): string {
  return findShared(path.join("security", name));
}

export interface NscpInstanceOptions {
  /** Per-test working directory. Defaults to an os.tmpdir() entry. */
  workDir?: string;
  /** Extra args to append to `nscp test`. */
  extraTestArgs?: string[];
  /** Override the settings file path. Defaults to `<workDir>/nsclient.ini`. */
  settingsFile?: string;
  /** When `true`, log the spawned nscp's stdout/stderr to the test runner. */
  logOutput?: boolean;
  /**
   * Extra / override `--path-override KEY=VALUE` pairs applied to every
   * nscp invocation (both one-shot `run()` and the background `start()`).
   *
   * By default `certificate-path` is pinned to `<workDir>/security` so
   * `nrpe install` / `web install` write generated certs into a writable
   * scratch dir instead of /etc/nsclient/security/ (which needs root).
   * Pass `{ "certificate-path": "/custom/dir" }` to point somewhere else,
   * or add more keys (`module-path`, `scripts-path`, …) on top.
   */
  pathOverrides?: Record<string, string>;
  /**
   * Environment variables for the background agent (`start()`), on top of
   * the test runner's own. One-shot `run()` calls take theirs per call.
   */
  env?: Record<string, string>;
}

export type NscpRunOptions = {
  /** Maximum runtime; defaults to 30s. */
  timeout?: number;
  /** Don't throw on non-zero exit. The caller inspects `.exitCode`. */
  allowFailure?: boolean;
  /**
   * Text to write to the process's stdin, which is then closed. Use for the
   * subcommands that read it - `nscp test` takes commands line by line this
   * way. Without it stdin is inherited.
   */
  input?: string;
  /** Environment variables for this run, on top of the test runner's own. */
  env?: Record<string, string>;
};

export type NscpRunResult = ExecaReturnValue;

/**
 * Per-test NSClient++ harness.
 *
 *   const nscp = new NscpInstance({ workDir });
 *   await nscp.configure({ "/modules": { CheckSystem: "enabled" } });
 *   await nscp.run(["nrpe", "install", "--insecure"]);
 *   await nscp.start();          // spawn `nscp test`
 *   await nscp.waitForPort(5666);
 *   const r = await nscp.run(["nrpe", "--host", "127.0.0.1", "--command", "x"]);
 *   await nscp.stop();
 */
export class NscpInstance {
  readonly workDir: string;
  readonly settingsFile: string;
  /** Resolved `--path-override` map (caller overrides merged on top of defaults). */
  readonly pathOverrides: Record<string, string>;
  private readonly extraTestArgs: string[];
  private readonly env: Record<string, string>;
  private readonly logOutput: boolean;
  private proc?: ExecaChildProcess;
  private stopping = false;
  /** Set when the background nscp died on its own; see `start()`. */
  private earlyExit = "";
  private stdoutBuf = "";
  private stderrBuf = "";

  constructor(opts: NscpInstanceOptions = {}) {
    this.workDir = opts.workDir ?? fs.mkdtempSync(path.join(os.tmpdir(), "nscp-it-"));
    fs.mkdirSync(this.workDir, { recursive: true });
    this.settingsFile = opts.settingsFile ?? path.join(this.workDir, "nsclient.ini");
    this.extraTestArgs = opts.extraTestArgs ?? [];
    this.env = opts.env ?? {};
    this.logOutput = opts.logOutput ?? false;
    if (!fs.existsSync(this.settingsFile)) {
      fs.writeFileSync(this.settingsFile, "");
    }
    // Pre-create the default certificate-path scratch dir so nscp can
    // immediately drop generated CA / server / DH files into it.
    const defaultSecurityDir = path.join(this.workDir, "security");
    fs.mkdirSync(defaultSecurityDir, { recursive: true });
    // Point `${scripts}` at the build's scripts dir next to the nscp
    // binary. Without this it defaults to /usr/lib/nsclient/scripts
    // (the install location) which doesn't exist in dev — modules that
    // resolve scripts through `${scripts}` (LUAScript, CheckMKServer's
    // auto-loaded default_check_mk.lua, …) then silently fail to find
    // their files.
    //
    // Pin `${module-path}` for the same reason, but it matters more: nscp
    // looks for modules in exactly two places, `${module-path}` (an installed
    // agent) and `${exe-path}/modules` (a build tree). On Unix `${module-path}`
    // defaults to `${shared-path}/modules`, so a test that relocates
    // `shared-path` (the fleet suites do, for the managed config directory)
    // moves the modules folder along with it — and an installed agent then
    // finds no modules at all, not even CommandClient, so `nscp test` boots
    // and exits again. Point it at this build's real modules folder instead of
    // leaving it to chance.
    // `${data-path}` is where writable per-machine state lives, and on Unix it
    // defaults to the install's /var/lib/nsclient. The fleet enrollment manifest
    // and the fleet managed directory resolve through it, so without this a test
    // would enroll into the real system state directory (and need root to do
    // it). Pointing it at the work dir keeps `<workDir>/security/agent-state.json`
    // and `<workDir>/fleet` inside the sandbox on every platform.
    const modulesDir = findSharedOptional("modules");
    // Resolved the same way as bundledLuaScript(), not hardcoded to
    // <bindir>/scripts. Those agree in a build tree and do not on a package,
    // where nscp is /usr/sbin/nscp and the scripts live in
    // /usr/lib/nsclient/scripts: the hardcoded form declared ${scripts} to be
    // /usr/sbin/scripts, a directory that does not exist, while the fixtures
    // went on passing absolute paths out of the real one. Nothing noticed
    // until scripts had to sit inside ${scripts} to load, at which point
    // every Lua-backed REST fixture lost mock.lua at once.
    const scriptsDir = findSharedOptional("scripts");
    this.pathOverrides = {
      "certificate-path": defaultSecurityDir,
      "data-path": this.workDir,
      // The core's store. Follows ${data-path} on unix only: on Windows it is
      // ${shared-path}/storage, which would be the installation's own.
      "storage-path": opts.pathOverrides?.["data-path"] ?? this.workDir,
      scripts: scriptsDir ?? path.join(path.dirname(nscpBin()), "scripts"),
      ...(modulesDir ? { "module-path": modulesDir } : {}),
      ...(opts.pathOverrides ?? {}),
    };
    // Register once. The dumper closes over `this` and reads the latest
    // buffer at dump time, so each `start()` reset still surfaces the
    // current run's output without re-registering.
    registerFailureDumper(() => {
      if (!this.stdoutBuf && !this.stderrBuf && !this.earlyExit) return "";
      let out = this.earlyExit ? `--- ${this.earlyExit} ---\n` : "";
      out += "--- nscp test stdout ---\n" + this.stdoutBuf;
      if (!out.endsWith("\n")) out += "\n";
      if (this.stderrBuf) {
        out += "--- nscp test stderr ---\n" + this.stderrBuf;
        if (!out.endsWith("\n")) out += "\n";
      }
      return out;
    });
  }

  /** Flatten `pathOverrides` into the CLI form `--path-override K=V …`. */
  private pathOverrideArgs(): string[] {
    const out: string[] = [];
    for (const [k, v] of Object.entries(this.pathOverrides)) {
      out.push("--path-override", `${k}=${v}`);
    }
    return out;
  }

  /** Path to a per-instance scratch sub-directory; created on first call. */
  scratch(name: string): string {
    const p = path.join(this.workDir, name);
    fs.mkdirSync(p, { recursive: true });
    return p;
  }

  /**
   * Run a one-shot nscp subcommand against this instance's settings file.
   * Throws on non-zero exit unless `allowFailure: true`.
   */
  async run(args: string[], opts: NscpRunOptions = {}): Promise<NscpRunResult> {
    if (args.length === 0) throw new Error("nscp.run: args must include a subcommand");
    // nscp requires the subcommand as the first arg; --settings is a
    // common option that must come after it.
    const [sub, ...rest] = args;
    return execa(
      nscpBin(),
      [sub, "--settings", this.settingsFile, ...this.pathOverrideArgs(), ...rest],
      {
        cwd: this.workDir,
        timeout: opts.timeout ?? 30_000,
        reject: !opts.allowFailure,
        all: true,
        ...(opts.input === undefined ? {} : { input: opts.input }),
        env: { ...process.env, ...opts.env },
      },
    );
  }

  /**
   * Bulk-apply a settings tree via `nscp settings --path ... --key ... --set ...`.
   * Keys whose values are objects are recursed into.
   */
  async configure(tree: SettingsTree): Promise<void> {
    for (const [pathStr, kvs] of flattenSettings(tree)) {
      for (const [key, value] of Object.entries(kvs)) {
        await this.run(["settings", "--path", pathStr, "--key", key, "--set", String(value)]);
      }
    }
  }

  /** Spawn `nscp test` in the background. Resolves immediately. */
  start(): void {
    if (this.proc) throw new Error("nscp already started");
    this.stdoutBuf = "";
    this.stderrBuf = "";
    this.stopping = false;
    this.earlyExit = "";
    this.proc = execa(
      nscpBin(),
      ["test", "--settings", this.settingsFile, ...this.pathOverrideArgs(), ...this.extraTestArgs],
      {
        cwd: this.workDir,
        reject: false,
        all: false,
        buffer: false,
        // Closing stdin keeps nscp's CommandClient REPL from holding
        // back the stdout pipe — without this we never see any output
        // until shutdown.
        stdin: "ignore",
        env: { ...process.env, ...this.env },
      },
    );
    this.proc.stdout?.on("data", (b: Buffer) => {
      this.stdoutBuf += b.toString();
      if (this.logOutput) process.stdout.write(b);
    });
    this.proc.stderr?.on("data", (b: Buffer) => {
      this.stderrBuf += b.toString();
      if (this.logOutput) process.stderr.write(b);
    });
    // An agent that dies on its own (a failed boot, a crash) otherwise shows
    // up only as every later assertion timing out — minutes per suite, with
    // nothing saying the process is gone. Say it once, immediately.
    const started = this.proc;
    const startedAt = Date.now();
    void started
      .then((r) => {
        if (this.stopping || this.proc !== started) return;
        const alive = ((Date.now() - startedAt) / 1000).toFixed(1);
        this.earlyExit = `nscp test exited on its own after ${alive}s (code ${r.exitCode}, signal ${r.signal ?? "none"})`;
        console.error(`[integration] ${this.earlyExit}`);
      })
      .catch((err: unknown) => {
        // reject:false means this only fires when the child never ran at all
        // (spawn failure) — worth the same loud diagnostic as an early exit.
        if (this.stopping || this.proc !== started) return;
        this.earlyExit = `nscp test failed to start: ${err instanceof Error ? err.message : String(err)}`;
        console.error(`[integration] ${this.earlyExit}`);
      });
  }

  /** Stop the background nscp test process. Idempotent.
   *
   * After the process exits, scans the captured stderr for sanitizer
   * markers (AddressSanitizer / LeakSanitizer / UndefinedBehaviorSanitizer)
   * and throws if any are found. This is the only way a passing assertion
   * can still surface a memory bug — the failure dumper only fires when
   * an `it()` already failed, so without this an LSan leak report on a
   * passing test would be captured into `stderrBuf` and never displayed.
   */
  async stop(opts: { signal?: NodeJS.Signals; timeout?: number } = {}): Promise<void> {
    if (!this.proc) return;
    this.stopping = true;
    const proc = this.proc;
    const signal = opts.signal ?? (onWindows ? "SIGKILL" : "SIGTERM");
    const timeout = opts.timeout ?? 5_000;
    const waitExit = (ms: number) => {
      let timer: NodeJS.Timeout | undefined;
      const sleep = new Promise<void>((r) => {
        timer = setTimeout(r, ms);
      });
      return Promise.race([
        proc
          .catch(() => undefined)
          .then(() => {
            if (timer) clearTimeout(timer);
          }),
        sleep,
      ]);
    };
    try {
      try {
        proc.kill(signal);
      } catch {
        /* already exited */
      }
      await waitExit(timeout);
      // `proc.killed` only reports that *a* signal was sent, not that the
      // child actually died — escalate if it's still alive.
      if (proc.exitCode === null && proc.signalCode === null) {
        try {
          proc.kill("SIGKILL");
        } catch {
          /* already exited */
        }
        await waitExit(2_000);
      }
    } finally {
      this.proc = undefined;
    }

    const sanitizerReport = extractSanitizerReport(this.stderrBuf);
    if (sanitizerReport) {
      // Print to the test runner's stderr so it's visible even when
      // Jest doesn't dump the per-test capture buffer, then throw so
      // the test fails loudly. Don't swallow this in the harness —
      // a sanitizer hit is a real bug, not a flake.
      process.stderr.write(
        "\n----- nscp sanitizer report -----\n" +
          sanitizerReport +
          "----- end sanitizer report -----\n",
      );
      throw new Error(
        `nscp emitted a sanitizer report on shutdown (likely a leak/UB). ` +
          `Full report printed to stderr above. First marker: ` +
          (sanitizerReport.match(
            /(?:AddressSanitizer|LeakSanitizer|UndefinedBehaviorSanitizer)[^\n]*/,
          )?.[0] ?? "(none)"),
      );
    }
  }

  /**
   * OS process id of the running `nscp test`, or undefined when it is not
   * running. The stress harness samples the agent's RSS and thread count by it.
   */
  get pid(): number | undefined {
    return this.proc?.pid;
  }

  /**
   * Why the background `nscp test` is gone, when it exited on its own (a crash,
   * a failed boot) rather than through `stop()`; "" while it is running or was
   * stopped by the test. A test that waits on the agent polls this so a dead
   * agent fails at once, with the exit code, instead of running its wait out
   * against a port nothing listens on.
   */
  exitedEarly(): string {
    return this.earlyExit;
  }

  /** Collected stdout from the running `nscp test` process so far. */
  capturedStdout(): string {
    return this.stdoutBuf;
  }
  capturedStderr(): string {
    return this.stderrBuf;
  }

  /** Wait for a TCP port on localhost to start accepting connections. */
  /**
   * Wait until nothing is listening on `port` - i.e. until it can be bound.
   *
   * Every REST suite starts its agent on the same fixed port, and they run
   * back to back. Without this a suite can start while the previous one's
   * agent is still shutting down: the new agent logs "Failed to bind ...:
   * Address already in use" and dies quietly, waitForPort() below is happy
   * because *something* is accepting, and the suite then talks to the
   * previous agent - which answers UNKNOWN for every command it has no module
   * for, and then starts refusing connections when it finally exits. Call this
   * before start() so the port is known to be ours.
   */
  async waitForPortFree(
    port: number,
    opts: { host?: string; timeoutMs?: number } = {},
  ): Promise<void> {
    // 0.0.0.0, the address nscp itself binds: a listener there also blocks a
    // 127.0.0.1 bind, so checking the loopback alone would miss it.
    const host = opts.host ?? "0.0.0.0";
    const timeoutMs = opts.timeoutMs ?? 30_000;
    const deadline = Date.now() + timeoutMs;
    let lastErr: unknown;
    for (;;) {
      try {
        await new Promise<void>((resolve, reject) => {
          const probe = net.createServer();
          probe.once("error", reject);
          probe.listen(port, host, () => probe.close(() => resolve()));
        });
        return;
      } catch (e) {
        lastErr = e;
        if (Date.now() >= deadline) break;
        await new Promise((r) => setTimeout(r, 250));
      }
    }
    throw new Error(
      `Port ${host}:${port} was still in use after ${timeoutMs}ms - something else is listening ` +
        `(a leftover nscp from an earlier run?): ${(lastErr as Error)?.message}`,
    );
  }

  async waitForPort(port: number, opts: { host?: string; timeoutMs?: number } = {}): Promise<void> {
    const host = opts.host ?? "127.0.0.1";
    const deadline = Date.now() + (opts.timeoutMs ?? 30_000);
    let lastErr: unknown;
    while (Date.now() < deadline) {
      // A listener that could not bind never will, and waiting the full
      // timeout only to report "did not start accepting" hides the reason.
      const bindError = this.stdoutBuf
        .split(/\r?\n/)
        .find((l) => /Failed to (bind|listen)/i.test(l));
      if (bindError) throw new Error(`nscp could not open its listener: ${bindError.trim()}`);
      try {
        await new Promise<void>((resolve, reject) => {
          const s = new net.Socket();
          const fail = (e: Error) => {
            s.destroy();
            reject(e);
          };
          s.setTimeout(1000);
          s.once("error", fail);
          s.once("timeout", () => fail(new Error("timeout")));
          s.connect(port, host, () => {
            s.end();
            resolve();
          });
        });
        return;
      } catch (e) {
        lastErr = e;
        await new Promise((r) => setTimeout(r, 250));
      }
    }
    throw new Error(
      `Port ${host}:${port} did not start accepting connections within ${opts.timeoutMs ?? 30_000}ms: ${(lastErr as Error)?.message}`,
    );
  }
}

export type SettingsTree = {
  [path: string]: Record<string, string | number | boolean> | SettingsTree;
};

/** Resolve a SettingsTree to a flat list of `[path, {key: value}]` pairs. */
function flattenSettings(
  tree: SettingsTree,
  prefix = "",
): Array<[string, Record<string, string | number | boolean>]> {
  const out: Array<[string, Record<string, string | number | boolean>]> = [];
  for (const [k, v] of Object.entries(tree)) {
    const fullPath = k.startsWith("/") ? k : `${prefix}/${k}`.replace(/\/+/g, "/");
    if (v && typeof v === "object" && !isLeaf(v)) {
      out.push(...flattenSettings(v as SettingsTree, fullPath));
    } else {
      out.push([fullPath, v as Record<string, string | number | boolean>]);
    }
  }
  return out;
}

function isLeaf(obj: Record<string, unknown>): boolean {
  return Object.values(obj).every(
    (v) => typeof v === "string" || typeof v === "number" || typeof v === "boolean",
  );
}

/** Convenience: spawn nscp with explicit args, not bound to an instance. */
export async function nscp(args: string[], opts: NscpRunOptions = {}): Promise<NscpRunResult> {
  return execa(nscpBin(), args, {
    timeout: opts.timeout ?? 30_000,
    reject: !opts.allowFailure,
    all: true,
    env: { ...process.env, ...opts.env },
  });
}
