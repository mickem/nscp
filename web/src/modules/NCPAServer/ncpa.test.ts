import { describe, expect, it } from "vitest";
import { SettingsDescription } from "../../api/api.ts";
import { treeSources } from "./ncpa.ts";

const PATH = "/settings/system/unix/facts";

function key(k: string, value: string, defaultValue = "", path = PATH, plugin = "CheckSystem"): SettingsDescription {
  return {
    default_value: defaultValue,
    description: "",
    icon: "",
    is_advanced_key: false,
    is_object: false,
    is_sample_key: false,
    is_template_key: false,
    key: k,
    path,
    type: "string",
    plugins: [plugin],
    sample_usage: "",
    title: "",
    value,
  };
}

// What CheckSystem and CheckSecurity register when both are loaded, with the
// `os` facts key at `os`.
const loaded = (os: string) => [
  key("os", os, "false"),
  key("hardware", "", "false"),
  key("files", "", "", "/settings/security", "CheckSecurity"),
];

describe("treeSources", () => {
  it("is content when both modules are loaded and the os facts are on", () => {
    expect(treeSources(loaded("true"))).toEqual({ systemMissing: false, usersMissing: false, osFactsOff: null });
  });

  it("names where the os facts are switched on when they are off", () => {
    expect(treeSources(loaded("")).osFactsOff).toEqual({ path: PATH });
    expect(treeSources(loaded("false")).osFactsOff).toEqual({ path: PATH });
  });

  it("follows the default when the key holds no value", () => {
    const on = [key("os", "", "true"), key("files", "", "", "/settings/security", "CheckSecurity")];
    expect(treeSources(on).osFactsOff).toBeNull();
  });

  it("reports a missing system module, and is not fooled by another module's facts", () => {
    const disk = [key("os", "true", "", "/settings/disk/facts", "CheckDisk")];
    expect(treeSources(disk)).toEqual({ systemMissing: true, usersMissing: true, osFactsOff: null });
    expect(treeSources([])).toEqual({ systemMissing: true, usersMissing: true, osFactsOff: null });
  });

  it("reports a missing CheckSecurity", () => {
    expect(treeSources([key("os", "true")]).usersMissing).toBe(true);
  });
});
