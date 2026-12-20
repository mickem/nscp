/**
 * `nscp discovery --suggest-checks` (service/discovery_client.cpp): the
 * checks worth adding on this host, worked out from what the presence probes
 * report by the check recommender in libs/discovery, whose unit tests cover
 * the rules. This covers the command: that it loads the modules that report
 * the facts, what it prints, and that it writes nothing.
 *
 * Each case is a one-shot command against a throwaway settings file: no
 * server, port or docker.
 */
import * as fs from "fs";
import { NscpInstance, itWithModules } from "@fixtures/index";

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

describe("nscp discovery --suggest-checks", () => {
  it("proposes checks for what it found on the host, and only offers the ones every host could have", async () => {
    const nscp = new NscpInstance();
    const r = await nscp.run(["discovery", "--suggest-checks", "--json"]);
    const body = JSON.parse(r.stdout) as { checks: Proposal[]; notes: string[] };
    // check_cpu says nothing about this host: it is offered, flagged as
    // being for every host, and not recommended.
    const cpu = body.checks.find((c) => c.id === "cpu");
    expect(cpu?.module).toBe("CheckSystem");
    expect(cpu?.command).toBe("check_cpu");
    expect(cpu?.baseline).toBe(true);
    expect(cpu?.tier).toBe("optional");
    for (const c of body.checks) {
      // An id is never a command's own name, or the alias it becomes would
      // call itself.
      expect(c.id).toMatch(/^[a-z0-9_]+$/);
      expect(c.id).not.toBe(c.command);
      expect(c.why).not.toBe("");
      if (c.baseline) expect(c.tier).toBe("optional");
    }
    // What was found depends on the host, so its shape is asserted: a
    // service check names its service, a drive check its drive, and each
    // says what it was proposed for. CheckDisk is asked for the volumes
    // though nothing enables it.
    const found = body.checks.filter((c) => !c.baseline);
    for (const c of found.filter((p) => p.id.startsWith("service_"))) {
      expect(c.command).toBe("check_service");
      expect(c.arguments).toMatch(/service=/);
      expect(c.why).toContain("starts automatically");
    }
    for (const c of found.filter((p) => p.id.startsWith("disk_"))) {
      expect(c.module).toBe("CheckDisk");
      expect(c.command).toBe("check_drivesize");
      expect(c.arguments).toMatch(/^drive=/);
      expect(c.why).toContain("volume");
    }
    // Only the general drive check gives way to what was found (when every
    // volume got a check of its own): one found service or event check is
    // not every service, so those two general checks are always offered.
    const general = body.checks.filter((p) => p.baseline).map((c) => c.command);
    expect(general).toContain("check_service");
    if (!found.some((c) => c.command === "check_drivesize")) expect(general).toContain("check_drivesize");
    // Everything found comes before what every host is offered.
    const firstBaseline = body.checks.findIndex((c) => c.baseline);
    expect(body.checks.slice(firstBaseline).every((c) => c.baseline)).toBe(true);
    expect(readIni(nscp.settingsFile)["/modules"] ?? {}).toEqual({});
  });

  // CheckDisk has no volume reader on macOS yet, and is not built there.
  itWithModules("CheckDisk")("reads the volumes as facts from CheckDisk: the probe the drive checks are worked out from", async () => {
    const nscp = new NscpInstance();
    await nscp.run(["settings", "--path", "/modules", "--key", "CheckDisk", "--set", "enabled"]);
    const r = await nscp.run(["discovery", "--run", "host.volumes", "--json"]);
    const body = JSON.parse(r.stdout) as { probe: string; module: string; records: { id: string; type?: string }[] };
    expect(body.probe).toBe("host.volumes");
    expect(body.module).toBe("CheckDisk");
    expect(body.records.length).toBeGreaterThan(0);
    for (const v of body.records) {
      expect(v.id).not.toBe("");
      expect(["fixed", "remote", "removable", "cdrom", "ramdisk", "unknown"]).toContain(v.type);
    }
    // Every fixed volume with a drive an alias can carry is a proposed check.
    const proposed = JSON.parse((await nscp.run(["discovery", "--suggest-checks", "--json"])).stdout) as { checks: Proposal[] };
    const drives = proposed.checks.filter((c) => c.id.startsWith("disk_")).map((c) => c.arguments);
    for (const v of body.records.filter((x) => x.type === "fixed" && /^(\/[^\s"'\\]*|[A-Za-z]:\\?)$/.test(x.id))) {
      expect(drives).toContain("drive=" + (v.id.startsWith("/") ? v.id : v.id.slice(0, 2)));
    }
  });

  it("prints them as text, what was found apart from what every host is offered", async () => {
    const nscp = new NscpInstance();
    const r = await nscp.run(["discovery", "--suggest-checks"]);
    expect(r.stdout).toContain("Found on this host:");
    expect(r.stdout).toContain("For every host:");
    expect(r.stdout).toMatch(/\n  cpu: check_cpu\r?\n/);
    expect(r.stdout).not.toContain("nscp setup");
    expect(r.stdout.indexOf("Found on this host:")).toBeLessThan(r.stdout.indexOf("For every host"));
  });
});
