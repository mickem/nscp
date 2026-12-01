/**
 * `nscp discovery` (service/discovery_client.cpp): the discovery API from the
 * command line - list the probes, run one, show the suggested modules and
 * enable them. What it answers is worked out by libs/discovery, which the
 * web server shares (tests/rest-discovery.test.ts covers that side).
 *
 * Each case is a one-shot command against a throwaway settings file: no
 * server, port or docker. The point most worth guarding is that the command
 * loads CheckSystem itself when the configuration does not enable it, because
 * the suggestions are built from its presence probes and the command is
 * meant to work on a fresh install.
 */
import * as fs from "fs";
import { NscpInstance } from "@fixtures/index";

jest.setTimeout(120_000);

/** The module keys set to `enabled` in an nsclient.ini's [/modules] section. */
function enabledModules(iniPath: string): Set<string> {
  const enabled = new Set<string>();
  let inModules = false;
  for (const raw of fs.readFileSync(iniPath, "utf8").split(/\r?\n/)) {
    const line = raw.trim();
    if (line === "" || line.startsWith(";")) continue;
    if (line.startsWith("[")) {
      inModules = line === "[/modules]";
      continue;
    }
    if (!inModules) continue;
    const m = line.match(/^(\S+)\s*=\s*(\S+)/);
    if (m && m[2] === "enabled") enabled.add(m[1]);
  }
  return enabled;
}

interface Suggestions {
  recommendations: {
    module: string;
    loaded: boolean;
    enabled: boolean;
    commands: string[];
    evidence: string;
    baseline: boolean;
  }[];
  notes: string[];
}

describe("nscp discovery", () => {
  it("lists the system module's probes with nothing enabled", async () => {
    const nscp = new NscpInstance();
    const r = await nscp.run(["discovery", "--list"]);
    expect(r.exitCode).toBe(0);
    expect(r.stdout).toContain("host.services");
    expect(r.stdout).toContain("host.software");
    // Loading it for the run is not enabling it.
    expect(enabledModules(nscp.settingsFile).has("CheckSystem")).toBe(false);
  });

  it("lists the probes as the JSON the REST API answers, without urls", async () => {
    const nscp = new NscpInstance();
    const r = await nscp.run(["discovery", "--list", "--json"]);
    const probes = JSON.parse(r.stdout) as { name: string; module: string; url?: string }[];
    const services = probes.find((p) => p.name === "host.services");
    expect(services?.module).toBe("CheckSystem");
    expect(services?.url).toBeUndefined();
  });

  it("runs a probe and prints its records", async () => {
    const nscp = new NscpInstance();
    // host.software: host.services has nothing to read in a container
    // without a service manager, and then fails by design.
    const r = await nscp.run(["discovery", "--run", "host.software", "--json"], { allowFailure: true });
    if (r.exitCode === 0) {
      const body = JSON.parse(r.stdout) as { probe: string; module: string; records: { id: string }[] };
      expect(body.probe).toBe("host.software");
      expect(body.module).toBe("CheckSystem");
      expect(Array.isArray(body.records)).toBe(true);
    } else {
      // No package manager this host has a reader for: a refusal on stderr
      // and nothing on stdout for a script to mistake for an answer.
      expect(r.stdout.trim()).toBe("");
      expect(r.stderr).not.toBe("");
    }
  });

  it("refuses a probe nothing answers, with exit code 1", async () => {
    const nscp = new NscpInstance();
    const r = await nscp.run(["discovery", "--run", "no.such"], { allowFailure: true });
    expect(r.exitCode).toBe(1);
    expect(r.stderr).toContain("no.such");
    expect(r.stderr).toContain("nscp discovery --list");
  });

  it("refuses to guess when no action, or more than one, is given", async () => {
    const nscp = new NscpInstance();
    const none = await nscp.run(["discovery"], { allowFailure: true });
    expect(none.exitCode).toBe(1);
    expect(none.stderr).toContain("--enable-suggested");
    const two = await nscp.run(["discovery", "--list", "--suggest"], { allowFailure: true });
    expect(two.exitCode).toBe(1);
    expect(two.stderr).toContain("Only one of");
    // A stray token beside an option that changes the configuration is
    // refused, and nothing is enabled.
    const stray = await nscp.run(["discovery", "--enable-suggested", "CheckSystem"], { allowFailure: true });
    expect(stray.exitCode).toBe(1);
    expect(stray.stderr).toContain("Unrecognised argument: CheckSystem");
    expect(enabledModules(nscp.settingsFile).size).toBe(0);
  });

  it("suggests the modules every host wants on a fresh install, as not enabled", async () => {
    const nscp = new NscpInstance();
    const r = await nscp.run(["discovery", "--suggest", "--json"]);
    const body = JSON.parse(r.stdout) as Suggestions;
    const system = body.recommendations.find((s) => s.module === "CheckSystem");
    expect(system?.baseline).toBe(true);
    // Loaded for this run, which is what answered the probes - and exactly
    // why `enabled` is reported apart from `loaded`.
    expect(system?.loaded).toBe(true);
    expect(system?.enabled).toBe(false);
    // The probes were asked: a note is only ever about one that failed on
    // this host, never "no loaded module answers".
    for (const note of body.notes) expect(note).not.toMatch(/No loaded module/);
    // Showing is not changing.
    expect(enabledModules(nscp.settingsFile).size).toBe(0);
  });

  it("prints the suggestions as text, with how to accept them", async () => {
    const nscp = new NscpInstance();
    const r = await nscp.run(["discovery", "--suggest"]);
    expect(r.stdout).toContain("For every host:");
    expect(r.stdout).toContain("CheckSystem (loaded, not enabled)");
    expect(r.stdout).toContain("nscp discovery --enable-suggested");
  });

  it("enables every suggested module, and has nothing left to do the second time", async () => {
    const nscp = new NscpInstance();
    const suggested = JSON.parse((await nscp.run(["discovery", "--suggest", "--json"])).stdout) as Suggestions;
    const wanted = new Set(suggested.recommendations.map((s) => s.module));
    expect(wanted.has("CheckSystem")).toBe(true);

    const first = await nscp.run(["discovery", "--enable-suggested"]);
    expect(first.exitCode).toBe(0);
    expect(first.stdout).toContain("CheckSystem: enabled.");
    expect(first.stdout).toContain("Restart the service");
    expect(enabledModules(nscp.settingsFile)).toEqual(wanted);

    const after = JSON.parse((await nscp.run(["discovery", "--suggest", "--json"])).stdout) as Suggestions;
    for (const s of after.recommendations) expect(s.enabled).toBe(true);

    const second = await nscp.run(["discovery", "--enable-suggested"]);
    expect(second.exitCode).toBe(0);
    expect(second.stdout).toContain("CheckSystem: already enabled");
    expect(second.stdout).toContain("Nothing to enable.");
    expect(enabledModules(nscp.settingsFile)).toEqual(wanted);
  });

  it("leaves a module the configuration disables explicitly alone, and says so", async () => {
    const nscp = new NscpInstance();
    await nscp.run(["settings", "--path", "/modules", "--key", "CheckSystem", "--set", "disabled"]);
    const r = await nscp.run(["discovery", "--enable-suggested"], { allowFailure: true });
    expect(r.stdout).toContain('CheckSystem: left alone, the configuration says "CheckSystem = disabled"');
    expect(r.stdout).not.toContain("CheckSystem: enabled");
    expect(enabledModules(nscp.settingsFile).has("CheckSystem")).toBe(false);
    expect(fs.readFileSync(nscp.settingsFile, "utf8")).toMatch(/^CheckSystem\s*=\s*disabled/m);
  });

  it("does not enable a second time a module enabled under an alias", async () => {
    const nscp = new NscpInstance();
    await nscp.run(["settings", "--path", "/modules", "--key", "sys", "--set", "CheckSystem"]);
    const r = await nscp.run(["discovery", "--enable-suggested"], { allowFailure: true });
    expect(r.stdout).toContain("CheckSystem: already enabled (under another name)");
    expect(enabledModules(nscp.settingsFile).has("CheckSystem")).toBe(false);
  });

  it("reports nothing as enabled when the configuration cannot be saved", async () => {
    // Root writes through a read-only mode, so there is nothing to observe.
    if (process.platform === "win32" || process.getuid?.() === 0) return;
    const nscp = new NscpInstance();
    fs.chmodSync(nscp.settingsFile, 0o444);
    try {
      const r = await nscp.run(["discovery", "--enable-suggested"], { allowFailure: true });
      expect(r.exitCode).toBe(1);
      expect(r.stdout).not.toContain(": enabled.");
      expect(r.stderr).not.toContain("Unable to parse command line");
    } finally {
      fs.chmodSync(nscp.settingsFile, 0o644);
    }
  });

  it("leaves modules that were already enabled alone", async () => {
    const nscp = new NscpInstance();
    await nscp.run(["settings", "--activate-module", "CheckHelpers"]);
    await nscp.run(["discovery", "--enable-suggested"]);
    const enabled = enabledModules(nscp.settingsFile);
    expect(enabled.has("CheckHelpers")).toBe(true);
    expect(enabled.has("CheckSystem")).toBe(true);
  });
});
