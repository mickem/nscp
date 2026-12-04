/**
 * Exercises the CheckScreen module end-to-end (Windows only) via one-shot
 * client queries: `nscp client --module CheckScreen --boot --query <cmd> ...`.
 * No server/port needed, and `k=v` arguments travel as single tokens,
 * exercising the same REST-style argument parsing as the web API.
 *
 * What the capture sees depends on the machine: a runner may have a user
 * logged in at the console (the helper then really captures), nobody there
 * (the documented "No interactive console session" contract), or a test
 * account that may not start a process in another session (the documented
 * "Screen capture failed" answer). Every capture case accepts exactly those
 * three and checks the one it got; the argument and configuration errors
 * are decided before the helper runs, so they are asserted exactly.
 * Client-query output is the raw Nagios message with no status-word prefix.
 */
import { NscpInstance, describeOnWindows } from "@fixtures/index";

jest.setTimeout(120_000);

const OK = 0;
const CRITICAL = 2;
const UNKNOWN = 3;

const NO_SESSION = /No interactive console session/;
const SCREEN_FAILED = /Screen capture failed: /;
const WINDOWS_FAILED = /Window listing failed: /;

describeOnWindows("CheckScreen commands", () => {
  let nscp: NscpInstance;

  async function query(
    command: string,
    args: string[] = [],
  ): Promise<{ out: string; code: number }> {
    const r = await nscp.run(
      ["client", "--module", "CheckScreen", "--boot", "--query", command, ...args],
      {
        allowFailure: true,
      },
    );
    return { out: r.all ?? `${r.stdout}\n${r.stderr}`, code: r.exitCode };
  }

  beforeAll(async () => {
    nscp = new NscpInstance();
  });

  // --- decided before any capture --------------------------------------------

  it("check_screen with no regions configured says how to add one", async () => {
    const { out, code } = await query("check_screen");
    expect(out).toMatch(
      /No screen regions are configured: add one under \/settings\/screen\/regions/,
    );
    expect(code).toBe(UNKNOWN);
  });

  it("refuses an unknown no-session state", async () => {
    const { out, code } = await query("check_window", ["no-session=sometimes"]);
    expect(out).toMatch(/Invalid no-session: sometimes \(use ok, warning, critical or unknown\)/);
    expect(code).toBe(UNKNOWN);
  });

  describe("with regions configured", () => {
    beforeAll(async () => {
      await nscp.configure({
        // The one-line form: name = area, on the primary monitor.
        "/settings/screen/regions": { full: "0%,0%,100%,100%" },
        "/settings/screen/regions/broken": { area: "50%,0%,60%,100%" },
      });
    });

    it("names a region that is not configured", async () => {
      const { out, code } = await query("check_screen", ["region=nosuch"]);
      expect(out).toMatch(/Unknown region: nosuch/);
      expect(code).toBe(UNKNOWN);
    });

    it("reports a region whose area reaches past the edge", async () => {
      const { out, code } = await query("check_screen", ["region=broken"]);
      expect(out).toMatch(/Region 'broken': invalid area: .*reaches past the edge/);
      expect(code).toBe(UNKNOWN);
    });

    it("check_screen measures the region or answers with a documented contract", async () => {
      // Pinned thresholds: OK whatever the screen shows, so a real capture is
      // told apart from the contracts by its output, not its state.
      const { out, code } = await query("check_screen", [
        "region=full",
        "warning=none",
        "critical=none",
      ]);
      if (NO_SESSION.test(out)) {
        expect(code).toBe(UNKNOWN);
        return;
      }
      if (SCREEN_FAILED.test(out)) {
        expect(code).toBe(UNKNOWN);
        return;
      }
      expect(out).toMatch(/full: similarity \d+%, brightness \d+%, [a-z]+/);
      expect(out).toMatch(/'full_brightness'=\d+%/);
      expect(code).toBe(OK);
    });

    it("check_screen raises the no-session state when asked (REST-style token)", async () => {
      const { out, code } = await query("check_screen", [
        "region=full",
        "no-session=critical",
        "warning=none",
        "critical=none",
      ]);
      if (NO_SESSION.test(out)) {
        expect(code).toBe(CRITICAL);
        return;
      }
      if (SCREEN_FAILED.test(out)) return;
      expect(out).toMatch(/full: similarity \d+%/);
      expect(code).toBe(OK);
    });
  });

  // --- check_window -----------------------------------------------------------

  it("check_window lists the console's windows or answers with a documented contract", async () => {
    const { out, code } = await query("check_window", ["warning=none", "critical=none"]);
    if (NO_SESSION.test(out)) {
      expect(code).toBe(UNKNOWN);
      return;
    }
    if (WINDOWS_FAILED.test(out)) {
      expect(code).toBe(UNKNOWN);
      return;
    }
    // A logged-in console always has at least the shell's windows, and an
    // empty result is ok by default either way.
    expect(out).toMatch(/OK: \d+ window\(s\) ok|No matching windows/);
    expect(code).toBe(OK);
  });

  it("check_window takes a filter and no-session=critical as single tokens", async () => {
    const { out, code } = await query("check_window", [
      "filter=is_hung = 1",
      "no-session=critical",
      "warning=none",
      "critical=none",
    ]);
    if (NO_SESSION.test(out)) {
      expect(code).toBe(CRITICAL);
      return;
    }
    if (WINDOWS_FAILED.test(out)) return;
    expect(code).toBe(OK);
  });
});
