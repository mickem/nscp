import { describe, expect, it } from "vitest";
import { SettingsDescription } from "../../api/api";
import { refusedWrite } from "./envOverrides";

const overrides = [
  { path: "/settings/default", key: "password", overridden_by: "NSCP_SETTINGS_DEFAULT_PASSWORD" },
] as SettingsDescription[];

// The agent refuses to store a value for a key its environment overrides, so
// a write that holds one is stopped before the first of its keys is sent.
describe("refusedWrite", () => {
  it("names the key and the variable of a write the agent would refuse", () => {
    const refused = refusedWrite(overrides, [
      { path: "/settings/default", key: "allowed hosts", value: "127.0.0.1" },
      { path: "/settings/default", key: "password", value: "new" },
    ]);
    expect(refused).toContain("[/settings/default] password");
    expect(refused).toContain("NSCP_SETTINGS_DEFAULT_PASSWORD");
  });

  it("lets through writes to other keys, and to the same key elsewhere", () => {
    expect(
      refusedWrite(overrides, [
        { path: "/settings/default", key: "allowed hosts", value: "127.0.0.1" },
        { path: "/settings/NRPE/server", key: "password", value: "x" },
      ]),
    ).toBeNull();
  });

  it("lets a removal through: the agent allows clearing the stored value", () => {
    expect(refusedWrite(overrides, [{ path: "/settings/default", key: "password", value: null }])).toBeNull();
    expect(refusedWrite(overrides, [{ path: "/settings/default" }])).toBeNull();
  });
});
