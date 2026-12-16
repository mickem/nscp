// Waiting for a reload, without an agent.
import { describe, expect, it } from "vitest";
import { SettingsStatus } from "./api";
import { apiErrorText, reloadIssue, reloadNote, waitForReload } from "./reload";

const fast = { interval: 1, timeout: 500 };
const at = (generation: number, more: object = {}): SettingsStatus => ({
  context: "",
  type: "ini",
  has_changed: false,
  reload: {
    generation,
    requested: generation,
    finished: 0,
    scope: "service",
    success: true,
    failed: [],
    raced: [],
    ...more,
  },
});

describe("waitForReload", () => {
  it("waits for the generation the reload was given", async () => {
    const answers = [at(6), at(6), at(7)];
    let asked = 0;
    const result = await waitForReload(async () => answers[asked++], 7, fast);
    expect(result.confirmed).toBe(true);
    expect(asked).toBe(3);
  });

  it("is done at once when the reload has already run", async () => {
    let asked = 0;
    const result = await waitForReload(async () => (asked++, at(9)), 7, fast);
    expect(result.confirmed).toBe(true);
    expect(asked).toBe(1);
  });

  it("asks again after a request that failed or said nothing", async () => {
    let asked = 0;
    const result = await waitForReload(
      async () => {
        asked++;
        if (asked === 1) throw new TypeError("Failed to fetch");
        if (asked === 2) return undefined;
        return at(7);
      },
      7,
      fast,
    );
    expect(result).toMatchObject({ confirmed: true, problem: null });
    expect(asked).toBe(3);
  });

  it("gives up with a reason when the agent never gets there", async () => {
    const result = await waitForReload(async () => at(6), 7, { interval: 1, timeout: 20 });
    expect(result.confirmed).toBe(false);
    expect(result.problem).toMatch(/did not report that it finished reloading/);
  });

  it("stops asking once the session is gone", async () => {
    let asked = 0;
    const result = await waitForReload(async () => (asked++, "forbidden" as const), 7, fast);
    expect(result.confirmed).toBe(false);
    expect(result.problem).toMatch(/Log in again/);
    expect(asked).toBe(1);
  });

  it("does not wait for an agent that does not count its reloads", async () => {
    const result = await waitForReload(
      async () => ({ context: "", type: "ini", has_changed: false }),
      7,
      fast,
    );
    expect(result).toMatchObject({ confirmed: false, problem: null });
  });

  it("hands back what the reload left behind", async () => {
    const result = await waitForReload(
      async () => at(7, { failed: ["NRPEServer"], raced: ["CheckDisk"] }),
      7,
      fast,
    );
    expect(result.failed).toEqual(["NRPEServer"]);
    expect(result.raced).toEqual(["CheckDisk"]);
  });
});

describe("reloadIssue", () => {
  const ok = { confirmed: true, problem: null, success: true, failed: [], raced: [] };
  it("has nothing to say about a clean reload", () => {
    expect(reloadIssue(ok)).toBeNull();
  });
  it("names the modules that are no longer running", () => {
    expect(reloadIssue({ ...ok, failed: ["NRPEServer"] })).toMatch(
      /^NRPEServer did not load with the new settings and is not running\./,
    );
    expect(reloadIssue({ ...ok, failed: ["NRPEServer", "CheckDisk"] })).toMatch(
      /are not running: NRPEServer, CheckDisk\./,
    );
  });
  it("does not count a module reloaded under a running check as a problem", () => {
    expect(reloadIssue({ ...ok, raced: ["CheckDisk"] })).toBeNull();
    expect(reloadNote({ ...ok, raced: ["CheckDisk"] })).toMatch(/still running in CheckDisk/);
    expect(reloadNote(ok)).toBeNull();
  });
  it("reports a reload that failed as a whole", () => {
    expect(reloadIssue({ ...ok, success: false })).toMatch(/reload failed/);
  });
});

describe("apiErrorText", () => {
  it("reads the agent's plain-text error out of a response that did not parse", () => {
    expect(
      apiErrorText({
        status: "PARSING_ERROR",
        originalStatus: 500,
        data: "Settings error: Failed to save file",
        error: "SyntaxError: Unexpected token",
      }),
    ).toBe("Settings error: Failed to save file");
  });
  it("reads an error body the API layer already unwrapped", () => {
    expect(apiErrorText({ status: 404, data: { error: "Unknown command: x", status: 404 } })).toBe(
      "Unknown command: x",
    );
  });
});
