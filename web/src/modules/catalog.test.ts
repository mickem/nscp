import { describe, expect, it } from "vitest";
import { existsSync, readdirSync, readFileSync } from "node:fs";
import { join } from "node:path";
import {
  CHECK_TAGS,
  checkIcon,
  checkTags,
  DEFAULT_CHECK_ICON,
  DEFAULT_MODULE_ICON,
  aliasTarget,
  KNOWN_CHECKS,
  moduleIcon,
} from "./catalog";

// The in-tree modules: every folder under modules/ with a module.json.
const MODULES_DIR = join(process.cwd(), "..", "modules");
// Developer modules: built, but not something a user lists checks from.
const NOT_SHIPPED = ["CauseCrashes", "SamplePluginSimple"];
const IN_TREE = readdirSync(MODULES_DIR).filter(
  (d) => existsSync(join(MODULES_DIR, d, "module.json")) && !NOT_SHIPPED.includes(d),
);
// The commands the modules declare. `fallback` is the catch-all a script or
// client module registers, and a name that is not snake_case (checkCpu,
// CheckEventLog) is a legacy spelling the queries list hides.
const DECLARED = new Set(
  IN_TREE.flatMap((m) =>
    Object.keys(JSON.parse(readFileSync(join(MODULES_DIR, m, "module.json"), "utf8")).commands ?? {}),
  ).filter((c) => c !== "fallback" && c === c.toLowerCase()),
);

describe("check catalog", () => {
  it("tags every command an in-tree module declares", () => {
    expect([...DECLARED].filter((c) => checkTags(c).length === 0)).toEqual([]);
  });

  it("names no command that no module declares", () => {
    expect(KNOWN_CHECKS.filter((c) => !DECLARED.has(c))).toEqual([]);
  });

  it("gives a command its own icon, else its first tag's", () => {
    expect(checkIcon("check_drivesize")).toBe(CHECK_TAGS.disk.icon);
    expect(checkIcon("check_temperature")).not.toBe(CHECK_TAGS.hardware.icon);
    expect(checkTags("check_temperature")).toEqual(["hardware"]);
  });

  it("falls back for a command it does not know", () => {
    expect(checkTags("check_my_own")).toEqual([]);
    expect(checkIcon("check_my_own")).toBe(DEFAULT_CHECK_ICON);
    const module = moduleIcon("PythonScript", "script");
    expect(checkIcon("check_my_own", module)).toBe(module);
  });
});

describe("module icons", () => {
  it("gives every in-tree module an icon other than the default", () => {
    const category = (m: string) =>
      JSON.parse(readFileSync(join(MODULES_DIR, m, "module.json"), "utf8")).module?.category;
    expect(IN_TREE.filter((m) => moduleIcon(m, category(m)) === DEFAULT_MODULE_ICON)).toEqual([]);
  });

  it("uses the category for a module it does not know, and the default without one", () => {
    expect(moduleIcon("my_bundle", "server")).toBe(moduleIcon("NRPEServer", "server"));
    expect(moduleIcon("my_bundle")).toBe(DEFAULT_MODULE_ICON);
    expect(moduleIcon(undefined)).toBe(DEFAULT_MODULE_ICON);
  });
});

describe("alias targets", () => {
  it("reads the command out of an alias description", () => {
    expect(aliasTarget("Alias for: check_cpu")).toBe("check_cpu");
    expect(aliasTarget("Alias for: check_files path=$ARG1$ crit=size > $ARG2$ top-syntax=${list}")).toBe("check_files");
    expect(aliasTarget("Alternative name for: check_pdh")).toBe("check_pdh");
  });

  it("looks through a wrapper to the command it runs", () => {
    expect(
      aliasTarget("Alias for: filter_perf sort=normal limit=5 command=check_process arguments warn=working_set > 3G"),
    ).toBe("check_process");
    // A wrapper that names no command stays what it is.
    expect(aliasTarget("Alternative name for: check_negate")).toBe("check_negate");
    // Only a wrapper's command= is looked at.
    expect(aliasTarget("Alias for: check_nrpe command=check_cpu")).toBe("check_nrpe");
  });

  it("has no answer for any other description", () => {
    expect(aliasTarget("Check the CPU load")).toBeUndefined();
    expect(aliasTarget("")).toBeUndefined();
    expect(aliasTarget(undefined)).toBeUndefined();
  });
});
