/**
 * `nscp setup` (service/setup_client.cpp): the setup wizard from the command
 * line - pick the monitoring system, pick the modules, accept the checks
 * proposed for what was found on the host (the proposals themselves are
 * covered by discovery-suggest-checks.test.ts). The plan is worked out by libs/discovery
 * (discovery/setup.hpp), whose unit tests cover every target; this covers
 * the command: what it asks the agent, what it prints and, above all, that
 * nothing reaches the settings file before --yes.
 *
 * Each case is a one-shot command against a throwaway settings file: no
 * server, port or docker.
 */
import * as fs from "fs";
import { NscpInstance } from "@fixtures/index";

jest.setTimeout(120_000);

/** An nsclient.ini as {section: {key: value}}. */
function readIni(iniPath: string): Record<string, Record<string, string>> {
  const out: Record<string, Record<string, string>> = {};
  let section = "";
  for (const raw of fs.readFileSync(iniPath, "utf8").split(/\r?\n/)) {
    const line = raw.trim();
    if (line === "" || line.startsWith(";") || line.startsWith("#")) continue;
    const head = line.match(/^\[(.*)\]$/);
    if (head) {
      section = head[1];
      out[section] = out[section] ?? {};
      continue;
    }
    const m = line.match(/^([^=]+?)\s*=\s*(.*)$/);
    if (m && section !== "") out[section][m[1]] = m[2];
  }
  return out;
}

interface Proposal {
  id: string;
  module: string;
  command: string;
  arguments: string;
  why: string;
  tier: string;
  interval: string;
  baseline: boolean;
}

interface Plan {
  target: { id: string; name: string };
  checks: Proposal[];
  changes: { path: string; key: string; value: string; previous?: string; secret: boolean }[];
  notes: string[];
}

const ALIASES = "/settings/check helpers/alias";

describe("nscp setup", () => {
  it("lists the targets and the settings each takes", async () => {
    const nscp = new NscpInstance();
    const text = await nscp.run(["setup", "--list-targets"]);
    expect(text.stdout).toContain("nrpe: NRPE");
    expect(text.stdout).toContain("--set address=");
    const targets = JSON.parse((await nscp.run(["setup", "--list-targets", "--json"])).stdout) as {
      id: string;
      settings: { id: string; secret: boolean; required: boolean }[];
    }[];
    expect(targets.map((t) => t.id)).toEqual(
      expect.arrayContaining(["nrpe", "nsca", "nrdp", "checkmk", "icinga2-agent", "icinga2-passive", "op5", "prometheus", "graphite"]),
    );
    const nsca = targets.find((t) => t.id === "nsca");
    expect(nsca?.settings.find((s) => s.id === "password")?.secret).toBe(true);
    expect(nsca?.settings.find((s) => s.id === "address")?.required).toBe(true);
  });

  it("refuses to guess the target, an unknown one, an unknown setting and a stray argument", async () => {
    const nscp = new NscpInstance();
    const none = await nscp.run(["setup"], { allowFailure: true });
    expect(none.exitCode).toBe(1);
    expect(none.stderr).toContain("--target");
    const unknown = await nscp.run(["setup", "--target", "zabbix"], { allowFailure: true });
    expect(unknown.exitCode).toBe(1);
    expect(unknown.stderr).toContain("No target called zabbix");
    const icinga = await nscp.run(["setup", "--target", "icinga2"], { allowFailure: true });
    expect(icinga.stderr).toContain("icinga2-agent");
    expect(icinga.stderr).toContain("icinga2-passive");
    const typo = await nscp.run(["setup", "--target", "nsca", "--set", "server=mon.example.com", "--yes"], { allowFailure: true });
    expect(typo.exitCode).toBe(1);
    expect(typo.stderr).toContain("no setting called server");
    const stray = await nscp.run(["setup", "--target", "nrpe", "--yes", "now"], { allowFailure: true });
    expect(stray.exitCode).toBe(1);
    expect(stray.stderr).toContain("Unrecognised argument: now");
    expect(readIni(nscp.settingsFile)["/modules"] ?? {}).toEqual({});
  });

  it("names what a target still needs, and writes nothing until it has it", async () => {
    const nscp = new NscpInstance();
    const r = await nscp.run(["setup", "--target", "nsca", "--yes"], { allowFailure: true });
    expect(r.exitCode).toBe(1);
    expect(r.stderr).toContain("--set address=");
    expect(readIni(nscp.settingsFile)["/modules"] ?? {}).toEqual({});
  });

  it("sets nothing up less securely than it could unless told to", async () => {
    const nscp = new NscpInstance();
    // NRPE with nothing said is two-way TLS, which needs a CA: no plan, and
    // the lower modes are named as something to ask for.
    const nrpe = await nscp.run(["setup", "--target", "nrpe", "--yes"], { allowFailure: true });
    expect(nrpe.exitCode).toBe(1);
    expect(nrpe.stderr).toContain("--set ca=<file>");
    expect(nrpe.stderr).toContain("--set tls=encrypted");
    expect(nrpe.stderr).toContain("--set tls=legacy");
    // NSCA without a password is a key everybody knows.
    const nsca = await nscp.run(["setup", "--target", "nsca", "--set", "address=mon.example.com", "--yes"], { allowFailure: true });
    expect(nsca.exitCode).toBe(1);
    expect(nsca.stderr).toContain("--set password=");
    expect(nsca.stderr).toContain("--set encryption=none");
    expect(readIni(nscp.settingsFile)["/modules"] ?? {}).toEqual({});

    // With a CA and nothing else, callers are verified.
    const ok = await nscp.run(["setup", "--target", "nrpe", "--set", "ca=/etc/nscp/ca.pem", "--checks", "none", "--yes"]);
    expect(ok.exitCode).toBe(0);
    const server = readIni(nscp.settingsFile)["/settings/NRPE/server"];
    expect(server["verify mode"]).toBe("peer-cert");
    expect(server.insecure).toBe("false");
    // Run again without naming anything: the mode is kept, not reset.
    const again = await nscp.run(["setup", "--target", "nrpe", "--checks", "none", "--yes"]);
    expect(again.stdout).toContain("No changes");
  });

  it("shows the whole plan and leaves the configuration alone without --yes", async () => {
    const nscp = new NscpInstance();
    const before = fs.readFileSync(nscp.settingsFile, "utf8");
    const dry = await nscp.run(["setup", "--target", "nrpe", "--set", "allowed-hosts=10.0.0.5", "--set", "tls=encrypted", "--dry-run", "--json"]);
    const plan = JSON.parse(dry.stdout) as Plan;
    expect(plan.target.id).toBe("nrpe");
    // Only what was found on this host is preselected: never a check every
    // host is offered, such as check_cpu.
    for (const c of plan.checks) {
      expect(c.tier).toBe("recommended");
      expect(c.baseline).toBe(false);
    }
    expect(plan.checks.find((c) => c.id === "cpu")).toBeUndefined();
    const change = (path: string, key: string) => plan.changes.find((c) => c.path === path && c.key === key)?.value;
    expect(change("/modules", "NRPEServer")).toBe("enabled");
    expect(change("/modules", "CheckHelpers")).toBe("enabled");
    expect(change("/modules", "CheckSystem")).toBe("enabled");
    expect(change("/settings/default", "allowed hosts")).toBe("10.0.0.5");
    expect(change(ALIASES, "cpu")).toBeUndefined();
    // Aliases need no arguments, so NRPE keeps refusing them.
    expect(change("/settings/NRPE/server", "allow arguments")).toBe("false");
    expect(fs.readFileSync(nscp.settingsFile, "utf8")).toBe(before);

    // Without --dry-run and without --yes, away from a terminal: the plan on
    // stdout, and a sentence on stderr saying nothing was written. A check
    // every host is offered is added by naming it.
    const shown = await nscp.run(["setup", "--target", "nrpe", "--set", "allowed-hosts=10.0.0.5", "--set", "tls=encrypted", "--checks", "cpu"]);
    expect(shown.stdout).toContain("Target: NRPE");
    expect(shown.stdout).toContain("[/settings/check helpers/alias]");
    expect(shown.stdout).toContain("+ cpu = check_cpu");
    expect(shown.stderr).toContain("Nothing was written");
    expect(fs.readFileSync(nscp.settingsFile, "utf8")).toBe(before);
  });

  it("writes the plan with --yes, exports what the server needs, and has nothing left to do the second time", async () => {
    const nscp = new NscpInstance();
    const args = ["setup", "--target", "nrpe", "--set", "allowed-hosts=10.0.0.5", "--set", "tls=encrypted", "--checks", "cpu,memory"];
    const first = await nscp.run([...args, "--yes"]);
    expect(first.exitCode).toBe(0);
    expect(first.stderr).toContain("Restart the service");
    const ini = readIni(nscp.settingsFile);
    expect(ini["/modules"].NRPEServer).toBe("enabled");
    expect(ini["/modules"].CheckHelpers).toBe("enabled");
    expect(ini["/modules"].CheckSystem).toBe("enabled");
    expect(ini[ALIASES]).toEqual({ cpu: "check_cpu", memory: "check_memory" });
    expect(ini["/settings/default"]["allowed hosts"]).toBe("10.0.0.5");
    expect(ini["/settings/NRPE/server"]["allow arguments"]).toBe("false");

    const exported = await nscp.run(["setup", "--export", "--target", "nrpe"]);
    expect(exported.stdout).toContain("check_command           check_nrpe!cpu");
    expect(exported.stdout).toContain("check_command           check_nrpe!memory");

    // The answers are read back from the configuration: nothing to name
    // again, and nothing to change.
    const second = await nscp.run(["setup", "--target", "nrpe", "--checks", "cpu,memory", "--yes"]);
    expect(second.stdout).toContain("No changes");
    expect(readIni(nscp.settingsFile)).toEqual(ini);
  });

  it("delivers checks to a passive target as schedule entries, and never prints the key", async () => {
    const nscp = new NscpInstance();
    const r = await nscp.run([
      "setup", "--target", "nsca", "--set", "address=mon.example.com", "--set", "password=s3cret-key", "--checks", "cpu", "--yes",
    ]);
    expect(r.all).not.toContain("s3cret-key");
    expect(r.stdout).toContain("password = ***");
    const ini = readIni(nscp.settingsFile);
    expect(ini["/modules"].NSCAClient).toBe("enabled");
    expect(ini["/modules"].Scheduler).toBe("enabled");
    expect(ini["/settings/NSCA/client/targets/default"].address).toBe("mon.example.com");
    expect(ini["/settings/NSCA/client/targets/default"].password).toBe("s3cret-key");
    expect(ini["/settings/scheduler/schedules/cpu"]).toEqual({ command: "check_cpu", interval: "5m", channel: "NSCA" });

    const exported = await nscp.run(["setup", "--export", "--target", "nsca"]);
    expect(exported.stdout).toContain("service_description     cpu");
    expect(exported.stdout).toContain("freshness_threshold     600");
  });

  it("does not enable a module a second time when it is loaded under another name, and keeps `allow arguments = yes`", async () => {
    const nscp = new NscpInstance();
    await nscp.run(["settings", "--path", "/modules", "--key", "sched", "--set", "Scheduler"]);
    const r = await nscp.run([
      "setup", "--target", "nsca", "--set", "address=mon.example.com", "--set", "password=s3cret-key", "--checks", "none", "--yes",
    ]);
    expect(r.exitCode).toBe(0);
    const modules = readIni(nscp.settingsFile)["/modules"];
    expect(modules.sched).toBe("Scheduler");
    expect(modules.Scheduler).toBeUndefined();
    expect(modules.NSCAClient).toBe("enabled");

    // The server reads `yes` as true, so the wizard does too.
    await nscp.run(["settings", "--path", "/settings/NRPE/server", "--key", "allow arguments", "--set", "yes"]);
    const nrpe = await nscp.run(["setup", "--target", "nrpe", "--set", "tls=encrypted", "--checks", "none", "--yes"]);
    expect(nrpe.stdout).toContain("keeps accepting arguments");
    expect(readIni(nscp.settingsFile)["/settings/NRPE/server"]["allow arguments"]).not.toBe("false");
  });

  it("leaves a module the configuration disables alone, with the checks that need it", async () => {
    const nscp = new NscpInstance();
    await nscp.run(["settings", "--path", "/modules", "--key", "CheckSystem", "--set", "disabled"]);
    const r = await nscp.run(["setup", "--target", "nrpe", "--set", "tls=encrypted", "--checks", "all", "--yes"]);
    expect(r.stdout).toContain('CheckSystem is left alone: the configuration says "CheckSystem = disabled"');
    const ini = readIni(nscp.settingsFile);
    expect(ini["/modules"].CheckSystem).toBe("disabled");
    expect((ini[ALIASES] ?? {}).cpu).toBeUndefined();
  });

  it("asks for what was not given with --interactive, and writes only after a yes", async () => {
    const nscp = new NscpInstance();
    // Target, then its settings in order (address, port, password,
    // encryption, hostname), the modules, the checks, and the confirmation.
    const answers = ["nsca", "mon.example.com", "", "s3cret-key", "", "", "CheckSystem", "cpu"];
    const declined = await nscp.run(["setup", "--interactive"], { input: [...answers, "n"].join("\n") + "\n" });
    expect(declined.stdout).toContain("Which monitoring system receives the checks?");
    expect(declined.stdout).toContain("Modules that fit this host and are not enabled:");
    expect(declined.stdout).toContain("Proposed checks:");
    expect(declined.stderr).toContain("Nothing was written");
    expect(readIni(nscp.settingsFile)["/modules"] ?? {}).toEqual({});

    const accepted = await nscp.run(["setup", "--interactive"], { input: [...answers, "y"].join("\n") + "\n" });
    expect(accepted.all).not.toContain("s3cret-key");
    const ini = readIni(nscp.settingsFile);
    expect(ini["/settings/NSCA/client/targets/default"].address).toBe("mon.example.com");
    expect(ini["/settings/scheduler/schedules/cpu"].channel).toBe("NSCA");
    // Only the module that was named is enabled beside the target's own.
    expect(Object.keys(ini["/modules"]).sort()).toEqual(["CheckSystem", "NSCAClient", "Scheduler"]);
  });
});
