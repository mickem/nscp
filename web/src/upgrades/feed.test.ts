import { describe, expect, it } from "vitest";
import { agentVersion, compareVersions, latestRelease, parseFeed, select, summarize, UpgradeFeed } from "./feed";
import { sampleFeed } from "./testFeed";

const feed: UpgradeFeed = parseFeed(sampleFeed);

describe("agentVersion", () => {
  it("takes the number off the front of what the agent reports", () => {
    expect(agentVersion("0.30.1 2026-12-01")).toBe("0.30.1");
    expect(agentVersion("0.30.1")).toBe("0.30.1");
    expect(agentVersion("unknown")).toBeUndefined();
    expect(agentVersion(undefined)).toBeUndefined();
  });
});

describe("compareVersions", () => {
  it("compares part by part, numerically", () => {
    expect(compareVersions("0.9.0", "0.30.0")).toBeLessThan(0);
    expect(compareVersions("0.30", "0.30.0")).toBe(0);
    expect(compareVersions("0.30.2.7", "0.30.2")).toBeGreaterThan(0);
  });

  it("sorts the unreleased bucket above every release, and equal to itself", () => {
    expect(compareVersions("next", "99.0.0")).toBeGreaterThan(0);
    expect(compareVersions("next", "next")).toBe(0);
  });
});

describe("parseFeed", () => {
  it("refuses a file that is not the feed", () => {
    expect(() => parseFeed({ versions: "no" })).toThrow(/format/);
  });

  it("refuses a newer layout rather than misreading it", () => {
    expect(() => parseFeed({ ...sampleFeed, schema: 2 })).toThrow(/newer format/);
  });
});

describe("select", () => {
  it("names the newest release, not the unreleased bucket", () => {
    expect(latestRelease(feed)).toBe("0.31.0");
  });

  it("keeps the versions after the one installed, up to the target", () => {
    const versions = select(feed, { from: "0.30.1", to: "0.31.0", modules: ["CheckSystem", "NRPEServer"] });
    expect(versions.map((v) => v.version)).toEqual(["0.31.0", "0.30.2"]);
  });

  it("drops notes for modules the agent does not run, and keeps the agent's own", () => {
    const versions = select(feed, { from: "0.30.1", to: "0.31.0", modules: ["CheckSystem"] });
    const ids = versions.flatMap((v) => v.notes.map((n) => n.id));
    expect(ids).toEqual(["cpu-keywords", "settings-engine"]);
  });

  it("never counts a documentation note against an agent", () => {
    const ids = select(feed, { from: "0.30.1", to: "next", modules: [] }).flatMap((v) => v.notes.map((n) => n.id));
    expect(ids).not.toContain("docs-build");
    expect(ids).toContain("settings-engine");
  });

  it("matches a note on the name the agent reports for the module, not on its tag", () => {
    // CheckSystemUnix is a directory; the module it builds reports "CheckSystem".
    const ids = (modules: string[]) =>
      select(feed, { from: "0.31.0", to: "next", modules }).flatMap((v) => v.notes.map((n) => n.id));
    expect(ids(["CheckSystem"])).toEqual(["unix-memory"]);
    expect(ids(["CheckDisk"])).toEqual([]);
  });

  it("reads a feed that names no modules", () => {
    const { names: _names, ...older } = sampleFeed;
    expect(parseFeed(older).names).toEqual({});
  });

  it("shows everything in the range on request", () => {
    const all = select(feed, { from: "0.30.1", to: "next", modules: [], allModules: true });
    expect(summarize(all).total).toBe(5);
  });

  it("narrows to what needs action and to what is security-relevant", () => {
    const base = { from: "0.30.1", to: "0.31.0", modules: ["CheckSystem", "NRPEServer"] };
    expect(summarize(select(feed, base))).toEqual({ total: 3, required: 1, conditional: 1, security: 1 });
    expect(select(feed, { ...base, actionOnly: true }).flatMap((v) => v.notes.map((n) => n.id))).toEqual([
      "cpu-keywords",
      "nrpe-hardening",
    ]);
    expect(select(feed, { ...base, securityOnly: true }).flatMap((v) => v.notes.map((n) => n.id))).toEqual([
      "nrpe-hardening",
    ]);
  });

  it("has nothing for an agent that is already on the target", () => {
    expect(select(feed, { from: "0.31.0", to: "0.31.0", modules: ["CheckSystem"] })).toEqual([]);
  });
});
