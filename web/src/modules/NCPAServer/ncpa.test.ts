import { describe, expect, it } from "vitest";
import { SettingsDescription } from "../../api/api.ts";
import { treeMetrics } from "./ncpa.ts";

const PATH = "/settings/system/unix/metrics";

function key(k: string, value: string, defaultValue = "", path = PATH): SettingsDescription {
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
    plugins: ["CheckSystem"],
    sample_usage: "",
    title: "",
    value,
  };
}

const levels = (def: string, cpu: string, mem: string, uptime: string) => [
  key("default", def, "full"),
  key("cpu", cpu),
  key("mem", mem),
  key("uptime", uptime),
  key("network", "off"),
];

describe("treeMetrics", () => {
  it("is content when the sections the tree reads inherit full", () => {
    expect(treeMetrics(levels("", "", "", ""))).toEqual({ missing: false, fixes: [] });
  });

  it("ignores a section the tree does not read", () => {
    expect(treeMetrics(levels("full", "full", "", "")).fixes).toEqual([]);
  });

  it("names each section that is not published in full, with the level it is at", () => {
    expect(treeMetrics(levels("", "summary", "off", "")).fixes).toEqual([
      { path: PATH, key: "cpu", level: "summary" },
      { path: PATH, key: "mem", level: "off" },
    ]);
  });

  it("follows the module default for a section without a level of its own", () => {
    expect(treeMetrics(levels("summary", "full", "", "")).fixes).toEqual([
      { path: PATH, key: "mem", level: "summary" },
      { path: PATH, key: "uptime", level: "summary" },
    ]);
  });

  it("reports a missing system module, and is not fooled by another module's levels", () => {
    const disk = [key("default", "", "full", "/settings/disk/metrics"), key("cpu", "off", "", "/settings/disk/metrics")];
    expect(treeMetrics(disk)).toEqual({ missing: true, fixes: [] });
    expect(treeMetrics([])).toEqual({ missing: true, fixes: [] });
  });
});
