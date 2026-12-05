/**
 * Exercises the `nscp test` console (the CommandClient module) over its
 * non-interactive path: stdin fed from a string, stdout captured.
 *
 * There is no pty here, so the prompt itself — line editing, history,
 * completion, colours — is not what these tests cover; that half only exists
 * when stdin and stdout are both a terminal. What they do cover is everything
 * the non-interactive path has to keep doing:
 *
 *   * commands read from stdin actually run (on Windows they did not: the
 *     readiness check used GetNumberOfConsoleInputEvents, which fails on a
 *     file or pipe handle, so a redirected `nscp test` sat there silently),
 *   * log output reaches stdout as it happens rather than sitting in a buffer
 *     until something else flushes it (which on Windows used to be the next
 *     keystroke),
 *   * `exit` shuts the process down,
 *   * with stdin at end of input the process stays up, because that is how the
 *     agent is normally started under a supervisor — and how every other suite
 *     in this directory runs it.
 */
import execa from "execa";
import { NscpInstance, commandsDeclaring, moduleManifest, onWindows, itWithModules } from "@fixtures/index";

jest.setTimeout(120_000);

describe("nscp test console", () => {
  let nscp: NscpInstance;

  /** Run `nscp test`, feed it `input` on stdin, return everything it printed. */
  async function runConsole(input: string, timeout = 60_000): Promise<string> {
    const r = await nscp.run(["test"], { input, timeout, allowFailure: true });
    return r.all ?? `${r.stdout}\n${r.stderr}`;
  }

  beforeAll(async () => {
    nscp = new NscpInstance();
    // CheckHelpers gives us check_ok, which is deterministic everywhere.
    await nscp.configure({ "/modules": { CheckHelpers: "enabled" } });
  });

  it("runs a query typed on stdin", async () => {
    const out = await runConsole("check_ok\nexit\n");
    expect(out).toMatch(/OK/);
  });

  it("passes arguments through in REST style (key=value as one token)", async () => {
    const out = await runConsole("check_ok message=hello-from-stdin\nexit\n");
    expect(out).toContain("hello-from-stdin");
  });

  it("single quotes pass their content literally, double quotes keep escapes", async () => {
    // A Windows path is the case that hurts: inside "..." every backslash
    // must be doubled, inside '...' nothing is special.
    const out = await runConsole(
      [
        "check_ok 'message=C:\\temp\\x y'",
        "check_ok message='a b'",
        'check_ok "message=say \\"hi\\""',
        "check_ok message=it's",
        "exit",
        "",
      ].join("\n"),
    );
    expect(out).toContain("OK: C:\\temp\\x y");
    expect(out).toContain("OK: a b");
    expect(out).toContain('OK: say "hi"');
    expect(out).toContain("OK: it's");
  });

  itWithModules("CheckDisk")("marks experimental commands in the listings and in desc", async () => {
    // Which of CheckDisk's commands are experimental is read from its
    // module.json rather than written down here: the flag is meant to come
    // off as a command settles, and a test that names today's answers would
    // fail on that alone.
    const manifest = moduleManifest("CheckDisk");
    const experimental = commandsDeclaring(manifest, true);
    const stable = commandsDeclaring(manifest, false);
    expect(stable.length).toBeGreaterThan(0);

    await nscp.configure({ "/modules": { CheckHelpers: "enabled", CheckDisk: "enabled" } });
    const described = [experimental[0], stable[0]].filter(Boolean);
    const out = await runConsole(
      ["queries", ...described.map((c) => `desc ${c}`), "exit", ""].join("\n"),
    );

    // Registration comes from the manifest and does not depend on the platform,
    // so every command it declares is in the listing - marked exactly as it is
    // declared. The listing lowercases names, hence the case-insensitive match.
    const lower = out.toLowerCase();
    const shown = (command: string) => ({
      command,
      listed: lower.includes(command.toLowerCase()),
      marked: lower.includes(`${command.toLowerCase()} (experimental)`),
    });
    for (const command of experimental) {
      expect(shown(command)).toEqual({ command, listed: true, marked: true });
    }
    for (const command of stable) {
      expect(shown(command)).toEqual({ command, listed: true, marked: false });
    }

    // `desc` says it in words, since that is where the reader decides whether
    // to build a check on it - and says nothing for a settled command.
    const status = /Status:\s+Experimental - options, keywords and output may still change/g;
    expect(out.match(status)?.length ?? 0).toBe(described[0] && experimental.length ? 1 : 0);
  });

  it("exec passes dashed options to the module without promoting one to the command", async () => {
    // `exec CheckSystem --list SQL --all` used to send "--list" as the command
    // and every module refused it: a module's command line starts with its
    // options, exactly as `nscp sys --list SQL --all` sends them.
    await nscp.configure({ "/modules": { CheckExternalScripts: "enabled" } });
    const help = await runConsole("exec CheckExternalScripts help\nexit\n");
    expect(help).toContain("Usage: nscp ext-scr [add|list|show|install|delete] --help");
    if (onWindows) {
      await nscp.configure({ "/modules": { CheckSystem: "enabled" } });
      const out = await runConsole("exec CheckSystem --help\nexit\n");
      expect(out).toContain("List counters and/or instances");
      expect(out).not.toContain("Failed to execute command on CheckSystem");
      // The reported case. Inside nscp test the collector thread refreshes
      // counters while this enumerates them, which used to surface as
      // PdhEnumObjects failing with PDH_MORE_DATA.
      const listed = await runConsole("exec CheckSystem --list SQL --all\nexit\n", 90_000);
      expect(listed).toMatch(/Listed \d+ of \d+ counters/);
      expect(listed).not.toContain("PdhEnumObjects failed");
      await nscp.configure({ "/modules": { CheckSystem: "disabled" } });
    }
    const nothing = await runConsole("exec CheckExternalScripts no-such-thing\nexit\n");
    expect(nothing).toMatch(/CheckExternalScripts did not answer the command 'no-such-thing'|Usage: nscp ext-scr/);
    expect(await runConsole("exec\nexit\n")).toContain("Usage: exec <module>");
    expect(await runConsole("exec CheckExternalScripts\nexit\n")).toContain("Usage: nscp ext-scr");
    await nscp.configure({ "/modules": { CheckExternalScripts: "disabled" } });
  });

  it("prints the built-in command list for help", async () => {
    const out = await runConsole("help\nexit\n");
    // Rendered from client::builtin_commands(), which is also the list the
    // prompt completes and highlights — so this pins the two against each
    // other. The old hard-coded help text listed barely half of them.
    expect(out).toContain("Commands:");
    for (const verb of ["help", "exit", "queries", "aliases", "plugins", "desc", "load", "unload", "reload", "settings", "metrics"]) {
      expect(out).toMatch(new RegExp(`\\b${verb}\\b`));
    }
    expect(out).toContain("<any other command>");
  });

  it("lists registered queries", async () => {
    const out = await runConsole("queries\nexit\n");
    expect(out).toContain("check_ok");
  });

  describe("aligned listings", () => {
    // A long alias name and a command with a multi-line description are the
    // two things that broke the old tab-separated layout.
    const longAlias = "alias_with_a_rather_long_name";
    beforeAll(async () => {
      await nscp.configure({
        "/settings/check helpers/alias": {
          alias_ok: "check_ok message=hi there",
          [longAlias]: "check_ok message=long",
        },
      });
    });

    /** The rows the prompt printed for `verb` that match `row`. The first
     * line of every answer carries the log prefix ("L   cli "), which is
     * stripped so columns can be compared across rows; log lines from the
     * core (a "D  core" line naming a module, say) are not rows and are
     * dropped. */
    async function listing(verb: string, row: RegExp): Promise<string[]> {
      const out = await runConsole(`${verb}\nexit\n`);
      return out
        .split(/\r?\n/)
        .filter((l) => !/^[A-Z]\s+(core|settings)\s/.test(l))
        .map((l) => l.replace(/^[A-Z]\s+cli\s/, ""))
        .filter((l) => row.test(l));
    }

    it("aliases: one line per entry, columns padded, no tabs", async () => {
      const lines = await listing("aliases", /Alias for:/);
      const ok = lines.find((l) => /(^|\s)alias_ok\s/.test(l))!;
      const long = lines.find((l) => l.includes(longAlias))!;
      expect(ok).toBeDefined();
      expect(long).toBeDefined();
      expect(ok).not.toContain("\t");
      expect(ok).toContain("Alias for: check_ok message=hi there");
      // The description column starts at the same offset on every row.
      expect(ok.indexOf("Alias for:")).toBe(long.indexOf("Alias for:"));
      expect(ok.indexOf("Alias for:")).toBeGreaterThan(longAlias.length);
    });

    it("alias is the same listing as aliases", async () => {
      // "aliases" is a word nobody types right the first time.
      expect(await listing("alias", /Alias for:/)).toEqual(await listing("aliases", /Alias for:/));
    });

    it("queries and list: the description is one line, and list shows both kinds", async () => {
      const queries = await listing("queries", /(^|\s)check_ok\s/);
      const okLine = queries.find((l) => /(^|\s)check_ok\s/.test(l))!;
      expect(okLine).toMatch(/check_ok\s{2,}Just return OK/);
      expect(okLine).not.toContain("\t");
      const list = await listing("list", /(^|\s)(check_ok|alias_ok)\s/);
      expect(list.some((l) => /(^|\s)check_ok\s{2,}Just return OK/.test(l))).toBe(true);
      expect(list.some((l) => /(^|\s)alias_ok\s{2,}Alias for: check_ok/.test(l))).toBe(true);
    });

    it("plugins: loaded marker, name and description as columns", async () => {
      const lines = await listing("plugins", /^\[[X ]\]\s/);
      const helpers = lines.find((l) => l.includes("CheckHelpers"))!;
      expect(helpers).toMatch(/^\[X\]\s{2,}CheckHelpers\s{2,}Various helper/);
    });

    it("desc shows the parameters with their defaults, untruncated", async () => {
      const out = await runConsole("desc check_ok\nexit\n");
      expect(out).toMatch(/Command:\s+check_ok/);
      expect(out).toMatch(/Description:\s+Just return OK/);
      // The command with every default spelled out, as `check_ok show-default`
      // prints it: what a bare call does.
      expect(out).toMatch(/Default:\s+check_ok "message=No message"/);
      // The old renderer dropped the last character before a line break.
      expect(out).toContain("Show help screen (this screen)");
      expect(out).not.toContain("\t");
    });

    it("desc of an alias shows the command it runs and that command's parameters", async () => {
      const out = await runConsole("desc alias_ok\nexit\n");
      expect(out).toMatch(/Command:\s+alias_ok/);
      expect(out).toMatch(/Runs:\s+check_ok message=hi there/);
      expect(out).toMatch(/Description:\s+Just return OK/);
      expect(out).toMatch(/Default:\s+check_ok "message=No message"/);
      expect(out).toContain("Parameters (of check_ok):");
      expect(out).toMatch(/\smessage\s+Message to return/);
    });

    itWithModules("CheckSystem")("keywords lists a filter check's keywords with their descriptions", async () => {
      // check_cpu is a filter check on every platform. Nothing is executed:
      // the list is the help payload's field list, so it cannot fail the way
      // rendering a value can (the filter functions are listed too).
      await nscp.configure({ "/modules": { CheckSystem: "enabled" } });
      const out = await runConsole("keywords check_cpu\nexit\n");
      expect(out).toContain("Filter keywords of check_cpu:");
      expect(out).toMatch(/KEYWORD\s+DESCRIPTION/);
      expect(out).toMatch(/\bcore\s{2,}The core to check/);
      expect(out).toMatch(/\btime\s{2,}The time frame to check/);
      expect(out).toMatch(/\bcount\s{2,}Number of items matching the filter/);
      expect(out).not.toContain("\t");
    });

    it("keywords says so for a check without a filter, and for an unknown one", async () => {
      expect(await runConsole("keywords check_ok\nexit\n")).toContain("check_ok has no filter keywords");
      expect(await runConsole("keywords no_such_query\nexit\n")).toContain("Command not found: no_such_query");
      expect(await runConsole("keywords\nexit\n")).toContain("Usage: keywords <query>");
    });

    it("desc of an unknown query says so", async () => {
      const out = await runConsole("desc no_such_query\nexit\n");
      expect(out).toContain("Command not found: no_such_query");
    });
  });

  it("settings shows what is configured, not every registered key", async () => {
    // The dump used to come from the registry: every key any loaded module
    // declares, nearly all of them printed as a bare `key=` because nothing
    // set them. Now it walks the settings store, so only what the
    // configuration actually says is listed.
    await nscp.configure({ "/settings/log": { level: "info" } });
    const out = await runConsole("settings\nexit\n");
    expect(out).toContain("/modules/CheckHelpers=enabled");
    expect(out).toContain("/settings/log/level=info");
    // Registered by CommandClient itself and never set: must not appear.
    expect(out).not.toContain("/settings/cli/color=");
    expect(out).not.toContain("/settings/cli/history file=");
  });

  it("settings masks keys their module registered as sensitive", async () => {
    // The dump ends up in tickets and chat windows. A key registered with
    // add_password (here the script object's run-as password) must print as
    // "***", the same masking the REST read paths and `nscp settings --list`
    // apply. Registration is per loaded module: an unloaded module declares
    // nothing, so its keys are not covered - the same contract as REST. The
    // exception is the core-owned shared password, below.
    await nscp.configure({
      "/modules": { CheckExternalScripts: "enabled" },
      "/settings/external scripts/scripts": { secretive: "cmd /c echo hi" },
      "/settings/external scripts/scripts/secretive": { user: "someone", password: "hunter2" },
    });
    try {
      const out = await runConsole("settings\nexit\n");
      expect(out).toContain("/settings/external scripts/scripts/secretive/password=***");
      expect(out).toContain("/settings/external scripts/scripts/secretive/user=someone");
      expect(out).not.toContain("hunter2");
    } finally {
      await nscp.configure({ "/modules": { CheckExternalScripts: "disabled" } });
    }
  });

  it("settings masks the shared password with no server module loaded", async () => {
    // /settings/default/password is the secret NRPE, NSCA, NSClient and the
    // web server all fall back to, but only some of them declare it with
    // add_password - so on an agent running none of them nothing marked it
    // sensitive and the dump printed it in the clear. The core seeds it, so
    // the masking no longer depends on which consumer happens to be enabled:
    // here only CheckHelpers is loaded.
    await nscp.configure({
      "/modules": { CheckExternalScripts: "disabled", NRPEServer: "disabled", NSCAServer: "disabled", NSClientServer: "disabled", WEBServer: "disabled" },
      "/settings/default": { password: "shared-secret-value", "allowed hosts": "127.0.0.1" },
    });
    try {
      const out = await runConsole("settings\nexit\n");
      expect(out).toContain("/settings/default/password=***");
      expect(out).not.toContain("shared-secret-value");
      // Seeding is an exact (path, key) entry, not a match on the name.
      expect(out).toContain("/settings/default/allowed hosts=127.0.0.1");
    } finally {
      await nscp.configure({ "/settings/default": { password: "" } });
    }
  });

  it("describes a query and its parameters", async () => {
    const out = await runConsole("desc check_ok\nexit\n");
    expect(out).toContain("check_ok");
    expect(out).toMatch(/Parameters/i);
  });

  it("keeps running commands after a module reload", async () => {
    // A settings reload re-enters CommandClient::loadModuleEx on the live
    // module while the console is up. It used to replace the client object
    // the console was built on, leaving the prompt's completion hooks with a
    // freed pointer: the first refresh after a reload - a fleet configuration
    // push being what hit it - took the process down. The completion hooks
    // only exist with a terminal and cannot be driven through a pipe, so this
    // pins the half that can be: the reload lands while the console is
    // running, and what is typed afterwards still runs on an intact client.
    const overrides: string[] = [];
    for (const [k, v] of Object.entries(nscp.pathOverrides))
      overrides.push("--path-override", `${k}=${v}`);
    const proc = execa(
      process.env.NSCP_BIN as string,
      ["test", "--settings", nscp.settingsFile, ...overrides],
      {
        cwd: nscp.workDir,
        all: true,
        timeout: 60_000,
        reject: false,
        env: process.env,
      },
    );
    const stdin = proc.stdin;
    if (!stdin) throw new Error("no stdin pipe");
    stdin.write("reload\n");
    // The reload is queued ("delayed,service") and runs on a core thread a
    // moment later; give it time to complete before typing the next command
    // so that command really does run after loadModuleEx has been re-entered.
    await new Promise((resolve) => setTimeout(resolve, 5_000));
    stdin.write("check_ok message=after-reload\nexit\n");
    stdin.end();
    const r = await proc;
    const out = r.all ?? `${r.stdout}\n${r.stderr}`;
    expect(out).toContain("after-reload");
    expect(r.timedOut).toBe(false);
    expect(r.exitCode).toBe(0);
  });

  it("finishes a reload that is still running when exit is typed", async () => {
    // The reload runs on the core's maintenance thread, and shutdown stops
    // that thread with an interrupt. Every boost join or wait a module makes
    // while it reloads is an interruption point - CheckSystem joining its
    // collector is one - so an `exit` landing mid-reload used to abort that
    // module's reload half way, and the core then purged and loaded it again
    // under the shutdown: the test above died with an access violation on
    // Windows when its `exit` happened to land there. The reload is now run
    // to the end before shutdown proceeds.
    //
    // The test above only overlaps a reload by chance: the delayed reload
    // waits for the maintenance thread's next round, which is the metrics
    // round, up to ten seconds out. A short metrics interval makes it start
    // at once, and typing `exit` as soon as the reload is logged puts the
    // two together deterministically: the reload is then waiting on this
    // very console (it is a call into CommandClient that never returns while
    // the console is up), which holds it open until `exit` releases it.
    await nscp.configure({ "/settings/core": { "metrics interval": "1s" } });
    try {
      const overrides: string[] = [];
      for (const [k, v] of Object.entries(nscp.pathOverrides))
        overrides.push("--path-override", `${k}=${v}`);
      const proc = execa(
        process.env.NSCP_BIN as string,
        ["test", "--settings", nscp.settingsFile, ...overrides],
        { cwd: nscp.workDir, all: true, timeout: 60_000, reject: false, env: process.env },
      );
      const stdin = proc.stdin;
      const all = proc.all;
      if (!stdin || !all) throw new Error("no stdio pipes");
      let seen = "";
      const reloading = new Promise<void>((resolve) => {
        all.on("data", (chunk: Buffer) => {
          seen += chunk.toString();
          if (seen.includes("Reloading all modules")) resolve();
        });
      });
      stdin.write("reload\n");
      await Promise.race([reloading, new Promise((resolve) => setTimeout(resolve, 30_000))]);
      stdin.write("check_ok message=during-reload\nexit\n");
      stdin.end();
      const r = await proc;
      // What the listener collected, not r.all: once a listener has the
      // stream flowing, execa's buffer misses what was read before it.
      const out = seen;
      expect(out).toContain("Reloading all modules");
      expect(out).toContain("during-reload");
      // An interrupted reload shows up as a module refusing to load.
      expect(out).not.toMatch(/refused to load|Failed to load|Unknown exception in: NSLoadModuleEx/);
      expect(r.timedOut).toBe(false);
      expect(r.exitCode).toBe(0);
    } finally {
      await nscp.configure({ "/settings/core": { "metrics interval": "10s" } });
    }
  });

  // Facts are opt-in and nothing in this configuration produces any, so what
  // these cover is the empty-install contract — which is every install until
  // a fact set is enabled: each verb has to say what is going on rather than
  // print an empty result.
  it("reports that no inventory is collected when no fact set is enabled", async () => {
    const out = await runConsole("facts\nexit\n");
    expect(out).toMatch(/Revision: 0/);
    expect(out).toMatch(/Enabled: \(none/);
    expect(out).toMatch(/no facts collected/);
  });

  it("answers a path nothing produced rather than printing an empty tree", async () => {
    const out = await runConsole("facts os.family\nexit\n");
    expect(out).toMatch(/No facts at: os\.family/);
  });

  it("refreshes the inventory on demand", async () => {
    const out = await runConsole("facts refresh\nexit\n");
    expect(out).toMatch(/Revision: 0/);
    expect(out).toMatch(/no facts collected/);
  });

  // Both read CheckDisk's `storage.volumes` switch, and CheckDisk has no data
  // source on macOS yet, so it is not built there.
  itWithModules("CheckDisk")("lists the fact sets the loaded modules can produce, all off by default", async () => {
    await nscp.configure({ "/modules": { CheckHelpers: "enabled", CheckDisk: "enabled" } });
    const out = await runConsole("facts list\nexit\n");
    expect(out).toMatch(/SET\s+STATE\s+PRODUCER\s+SECTION/);
    // CheckDisk registers its switch in its own settings, and the core
    // registers `agent` in [/settings/facts]; neither is on until an operator
    // turns it on.
    expect(out).toMatch(/storage\.volumes\s+disabled\s+CheckDisk\s+\/settings\/disk\/facts/);
    expect(out).toMatch(/agent\s+disabled\s+core\s+\/settings\/facts/);
    // The core's pacing keys sit in the same section but are not sets.
    expect(out).not.toMatch(/^interval\s/m);
  });

  itWithModules("CheckDisk")("reads a switch turned on in the configuration", async () => {
    await nscp.configure({
      "/modules": { CheckHelpers: "enabled", CheckDisk: "enabled" },
      "/settings/disk/facts": { "storage.volumes": "true" },
    });
    // A typed command can run before the startup round has completed. That
    // is "not collected yet", never a switch waiting on a reload: nothing
    // here needs one.
    const early = await runConsole("facts list\nexit\n");
    expect(early).toMatch(/storage\.volumes\s+enabled( \(not collected yet\))?\s+CheckDisk/);
    expect(early).not.toMatch(/reload/);
    // A manual round settles it either way.
    const out = await runConsole("facts refresh\nfacts list\nexit\n");
    expect(out).toMatch(/storage\.volumes\s+enabled\s+CheckDisk/);
    expect(out).toMatch(/agent\s+disabled\s+core/);
  });

  it("reads a path named like a facts verb through `facts get`", async () => {
    // `facts list` is the table, so a fact set called `list` needs another
    // way in. Nothing produces one here, which the path form says outright
    // instead of printing the table.
    const out = await runConsole("facts get list\nexit\n");
    expect(out).toMatch(/No facts at: list/);
    expect(out).not.toMatch(/SET\s+STATE\s+PRODUCER/);
  });

  it("offers facts in the built-in help", async () => {
    const out = await runConsole("help\nexit\n");
    expect(out).toMatch(/facts \[path\|refresh\|list\|get <path>\]/);
  });

  // Discovery: the probes the loaded modules answer, or one run now. Which
  // modules this console has loaded varies by platform, so the listing is
  // either a list or the "nothing answers" line - never empty output.
  it("lists the discovery probes, or says nothing answers", async () => {
    const out = await runConsole("discover\nexit\n");
    expect(out).toMatch(/Probes:|No loaded module answers any discovery probe\./);
  });

  it("says so when no loaded module answers a probe", async () => {
    const out = await runConsole("discover no.such\nexit\n");
    expect(out).toMatch(/No loaded module answers the probe no\.such \(see: discover\)/);
  });

  it("says so when the named module does not answer a probe", async () => {
    const out = await runConsole("discover no.such SomeModule\nexit\n");
    expect(out).toMatch(/No loaded module SomeModule answers the probe no\.such \(see: discover\)/);
  });

  it("takes at most a probe and a module", async () => {
    const out = await runConsole("discover a.b c d\nexit\n");
    expect(out).toMatch(/Usage: discover \[probe \[module\]\]/);
  });

  it("offers discover in the built-in help", async () => {
    const out = await runConsole("help\nexit\n");
    expect(out).toMatch(/discover \[probe \[module\]\]/);
  });

  // Diagnostics are off unless `capture diagnostics` is on, which this
  // configuration leaves alone: the verb says so rather than printing nothing.
  it("says diagnostics are disabled when capture is off", async () => {
    const out = await runConsole("diagnostics\nexit\n");
    expect(out).toMatch(/Diagnostics are disabled/);
  });

  it("offers diagnostics in the built-in help", async () => {
    const out = await runConsole("help\nexit\n");
    expect(out).toMatch(/diagnostics \[section\]/);
  });

  it("exits on the exit command instead of running to the timeout", async () => {
    const r = await nscp.run(["test"], { input: "exit\n", timeout: 30_000, allowFailure: true });
    expect(r.timedOut).toBe(false);
  });

  it("streams the boot log to stdout, and stays up, with stdin already at EOF", async () => {
    // Two things at once, because one run shows both.
    //
    // The log: the console logger installs a 64k buffer on std::cout, and
    // nothing used to flush it. On Windows the whole boot log therefore sat in
    // that buffer until something else flushed the tied stream — in practice
    // the next read from stdin, i.e. the next keystroke. Here the process is
    // killed by the timeout without ever reading a command, so anything we can
    // see was flushed as it was logged.
    //
    // Staying up: end of input is not a reason to stop. Every other suite here
    // starts the agent with stdin closed and expects it to keep serving.
    const r = await nscp.run(["test"], { input: "", timeout: 15_000, allowFailure: true });
    const out = r.all ?? `${r.stdout}\n${r.stderr}`;
    expect(out).toMatch(/Started!/);
    expect(r.timedOut).toBe(true);
  });
});
