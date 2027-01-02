/**
 * Failure-context reports: the fleet sync sends the server a failed check,
 * with the metrics and diagnostics snapshots it was recorded with, once per
 * interval.
 *
 * The contract (service/fleet_sync.cpp, onboarding::failure_context_pacer):
 *
 *  - the server opts in on its desired-state answers with
 *    `X-Failure-Context: accept`; without it nothing is sent;
 *  - at most one POST /agent/v1/failure-context per `failure context
 *    interval`, whatever fails: the failure sent is the newest one whose
 *    snapshot is still held, and every other failure since the previous report
 *    is summarised in `suppressed`;
 *  - the time of the last report is kept in applied-state.json, so a restart
 *    inside the interval sends nothing;
 *  - the diagnostics snapshot rides on the same opt-in, as a `diagnostics`
 *    object beside `context`;
 *  - a report refused as too large (413) is given up on; any other report
 *    that does not land - an error status, a missing route, a cut connection -
 *    is paced, said once, and never re-sent on every poll.
 *
 * Failures are produced by running CheckHelpers' check_critical / check_warning
 * over REST, so their number is exact. The fake server speaks plain http, like
 * fleet-sync.test.ts; the agent is enrolled with --insecure.
 */
import http from "http";
import { AddressInfo } from "net";
import crypto from "crypto";
import fs from "fs";
import os from "os";
import path from "path";
import request from "supertest";
import { NscpInstance, REST_URL, makeCertPem, FLEET_TENANT_ID } from "@fixtures/index";

jest.setTimeout(240_000);

/** The interval the agent is configured with: short, so a test sees two windows. */
const INTERVAL_SECONDS = 15;

interface SeenRequest {
  method: string;
  url: string;
  body: any;
  at: number;
}

describe("fleet failure-context reports", () => {
  let nscp: NscpInstance;
  let workDir: string;
  let server: http.Server;
  let baseUrl: string;
  let requests: SeenRequest[] = [];
  let key = "";

  /** Whether desired-state answers carry `X-Failure-Context: accept`. */
  let advertise = true;
  /**
   * Polls still to answer with the full desired state rather than a 304: a
   * restarted agent only learns the 1s poll interval from a body.
   */
  let fullAnswers = 0;
  /**
   * What the fake server does with a report: the status it answers with, any
   * extra headers, or `reset` to cut the connection without answering.
   */
  type ReportAnswer = { status: number; headers?: Record<string, string> } | "reset";
  let reportAnswer = { status: 202 } as ReportAnswer;

  const signingKeys = crypto.generateKeyPairSync("ed25519");
  const signingPubPem = signingKeys.publicKey.export({ type: "spki", format: "pem" }).toString();
  const agentCertPem = makeCertPem(90);

  const reports = () =>
    requests.filter((r) => r.method === "POST" && r.url === "/agent/v1/failure-context");
  const polls = () => requests.filter((r) => r.url.startsWith("/agent/v1/desired-state")).length;

  async function waitFor(
    what: string,
    predicate: () => boolean,
    timeoutMs = 60_000,
  ): Promise<void> {
    const started = Date.now();
    while (!predicate()) {
      if (Date.now() - started > timeoutMs) throw new Error(`Timed out waiting for ${what}`);
      await new Promise((r) => setTimeout(r, 150));
    }
  }

  /** Let the loop run `count` more poll cycles. */
  async function settle(count = 3): Promise<void> {
    const target = polls() + count;
    await waitFor(`${count} more polls`, () => polls() >= target);
  }

  /** Whole seconds from a snapshot to the failure recorded with it, never negative. */
  const ageOf = (failedAt: string, capturedAt: string): number => {
    const seconds = Math.round((Date.parse(failedAt) - Date.parse(capturedAt)) / 1000);
    expect(Number.isFinite(seconds)).toBe(true);
    return Math.max(0, seconds);
  };

  async function login(): Promise<string> {
    const response = await request(REST_URL)
      .get("/api/v2/login")
      .auth("admin", "default-password")
      .trustLocalhost(true)
      .expect(200);
    return response.body.key as string;
  }

  async function run(command: string, message: string): Promise<void> {
    await request(REST_URL)
      .get(`/api/v2/queries/${command}/commands/execute?message=${message}`)
      .set("Authorization", `Bearer ${key}`)
      .trustLocalhost(true)
      .expect(200);
  }

  /**
   * Wait until the core has collected a metrics snapshot - the WEBServer is
   * handed the same one the core keeps - so the next failure is recorded with
   * it. Produces no failures of its own.
   */
  async function waitForSnapshot(): Promise<void> {
    const deadline = Date.now() + 30_000;
    for (;;) {
      const metrics = await request(REST_URL)
        .get("/api/v2/metrics")
        .set("Authorization", `Bearer ${key}`)
        .trustLocalhost(true);
      if (metrics.status === 200 && Object.keys(metrics.body ?? {}).length > 0) break;
      if (Date.now() > deadline) throw new Error("no metrics snapshot was collected");
      await new Promise((r) => setTimeout(r, 500));
    }
    // The core stores its copy right after the submitters ran.
    await new Promise((r) => setTimeout(r, 1500));
  }

  /**
   * Start the agent and log in once the sync has settled. The first apply of
   * a desired state reloads the modules - the web server with them, taking
   * any session along - so the login waits for a poll the server answered
   * with 304, after which nothing reloads.
   */
  async function startAgent(): Promise<void> {
    const seen = requests.length;
    fullAnswers = 1;
    nscp.start();
    await waitFor(
      "a settled sync",
      () => requests.slice(seen).filter((r) => r.url.includes("current_hash=h-empty")).length >= 2,
    );
    await nscp.waitForPort(8443, { timeoutMs: 30_000 });
    for (let attempt = 0; ; ++attempt) {
      try {
        key = await login();
        return;
      } catch (e) {
        if (attempt >= 20) throw e;
        await new Promise((r) => setTimeout(r, 500));
      }
    }
  }

  beforeAll(async () => {
    workDir = fs.mkdtempSync(path.join(os.tmpdir(), "nscp-fleet-fc-"));
    nscp = new NscpInstance({ workDir, pathOverrides: { "shared-path": workDir } });
    await nscp.configure({
      "/modules": { WEBServer: "enabled", CheckHelpers: "enabled" },
      "/settings/default": { password: "default-password", "allowed hosts": "127.0.0.1,::1" },
      "/settings/WEB/server/roles": { full: "*" },
      "/settings/WEB/server/users/admin": { role: "full", password: "default-password" },
      // A snapshot every second, kept with each failure - and the
      // diagnostics, collected with the metrics round.
      "/settings/core": { "metrics interval": "1s" },
      "/settings/core/failed checks": { "capture metrics": "true", "capture diagnostics": "true" },
      "/settings/fleet": { "failure context interval": `${INTERVAL_SECONDS}s` },
    });

    server = http.createServer((req, res) => {
      let raw = "";
      req.on("data", (chunk) => (raw += chunk));
      req.on("end", () => {
        let body: any = raw;
        try {
          body = JSON.parse(raw);
        } catch {
          /* keep raw */
        }
        requests.push({ method: req.method ?? "", url: req.url ?? "", body, at: Date.now() });
        const parsed = new URL(req.url ?? "/", "http://x");
        if (req.method === "POST" && parsed.pathname === "/enroll/v1") {
          res.writeHead(200, { "Content-Type": "application/json" });
          res.end(
            JSON.stringify({
              cert_pem: agentCertPem,
              ca_pem: "CA-PEM",
              bundle_signing_pub_pem: signingPubPem,
              server_url: baseUrl,
              mtls_url: baseUrl,
              mtls_server_cert_pem: "MTLS-PIN",
            }),
          );
        } else if (parsed.pathname === "/agent/v1/desired-state") {
          const headers: Record<string, string> = { "Content-Type": "application/json" };
          if (advertise) headers["X-Failure-Context"] = "accept";
          if (fullAnswers > 0) {
            --fullAnswers;
          } else if (parsed.searchParams.get("current_hash") === "h-empty") {
            res.writeHead(304, headers);
            res.end(JSON.stringify({ next_poll_in_seconds: 1 }));
            return;
          }
          res.writeHead(200, headers);
          res.end(
            JSON.stringify({
              tenant_id: FLEET_TENANT_ID,
              state_hash: "h-empty",
              next_poll_in_seconds: 1,
              merged_config_json: {},
              bundles: [],
            }),
          );
        } else if (req.method === "POST" && parsed.pathname === "/agent/v1/failure-context") {
          if (reportAnswer === "reset") {
            // A proxy that passes the small calls and resets the large POST.
            req.socket.destroy();
            return;
          }
          res.writeHead(reportAnswer.status, {
            "Content-Type": "application/json",
            ...(reportAnswer.headers ?? {}),
          });
          res.end(reportAnswer.status < 300 ? "{}" : JSON.stringify({ error: "refused" }));
        } else if (
          parsed.pathname === "/agent/v1/heartbeat" ||
          parsed.pathname === "/agent/v1/state-report" ||
          parsed.pathname === "/agent/v1/renew"
        ) {
          res.writeHead(200, { "Content-Type": "application/json" });
          res.end("{}");
        } else {
          res.writeHead(404);
          res.end("not found");
        }
      });
    });
    await new Promise<void>((resolve) => server.listen(0, "127.0.0.1", resolve));
    baseUrl = `http://127.0.0.1:${(server.address() as AddressInfo).port}`;

    const enrolled = await nscp.run(
      ["enroll", "--server", baseUrl, "--token", "tok-fleet", "--insecure"],
      { allowFailure: true },
    );
    expect(enrolled.exitCode).toBe(0);
    await nscp.waitForPortFree(8443, { timeoutMs: 30_000 });
    await startAgent();
  });

  afterAll(async () => {
    await nscp?.stop();
    await new Promise<void>((resolve) => server.close(() => resolve()));
  });

  it("sends one report per interval, with the snapshot and the rest summarised", async () => {
    await waitForSnapshot();
    // Three failures while the server is not asking, so none of them goes
    // before the others are recorded; then it asks, and one report covers all
    // three.
    advertise = false;
    await settle(2);
    await run("check_critical", "one");
    await run("check_critical", "two");
    await run("check_warning", "three");
    advertise = true;
    await waitFor("the first report", () => reports().length >= 1);
    await settle(3);
    expect(reports()).toHaveLength(1);
    const first = reports()[0];
    expect(typeof first.body.sent_at).toBe("string");
    // The format is versioned, the report is named (a ULID), and every time
    // is also there as unix seconds, which is what a server joins on.
    expect(first.body.version).toBe(1);
    expect(first.body.report_id).toMatch(/^[0-9A-HJKMNP-TV-Z]{26}$/);
    expect(Math.abs(first.body.sent_at_unix * 1000 - first.at)).toBeLessThan(10_000);
    expect(first.body.sent_at_unix * 1000).toBe(Date.parse(first.body.sent_at));
    expect(first.body.context.captured_at_unix * 1000).toBe(
      Date.parse(first.body.context.captured_at),
    );
    expect(first.body.suppressed.since_unix * 1000).toBe(Date.parse(first.body.suppressed.since));
    // `record arguments` is left at its default.
    expect(first.body.arguments_mode).toEqual("safe");
    // The newest failure with a snapshot is the one sent ...
    expect(first.body.failure.command).toEqual("check_warning");
    expect(first.body.failure.message).toEqual("three");
    expect(first.body.failure.result).toEqual("WARNING");
    expect(first.body.failure.subject).toEqual("WEBServer:admin");
    expect(first.body.context.state).toEqual("captured");
    // The age is how far the failure is from its snapshot, and that is all it
    // is checked for. How fresh a snapshot is depends on when the last metrics
    // round finished: nominally a second here, but a round that a busy runner
    // held up made it six, and a bound in seconds failed on that.
    expect(first.body.context.age_seconds).toEqual(
      ageOf(first.body.failure.date, first.body.context.captured_at),
    );
    // The core's own bundle is always in the snapshot, whatever is loaded.
    expect(
      Object.keys(first.body.context.metrics).some((k: string) => k.startsWith("workers.")),
    ).toBe(true);
    expect(first.body.context.metadata).toBeDefined();
    // The diagnostics snapshot travels beside it, never inside the entry.
    expect(first.body.failure.diagnostics).toBeUndefined();
    expect(first.body.diagnostics.state).toEqual("captured");
    expect(typeof first.body.diagnostics.captured_at).toBe("string");
    expect(first.body.diagnostics.age_seconds).toEqual(
      ageOf(first.body.failure.date, first.body.diagnostics.captured_at),
    );
    const recent = first.body.diagnostics.sections["failures.recent"];
    expect(recent.source).toEqual("core");
    expect(recent.columns.map((c: { name: string }) => c.name)).toEqual([
      "time",
      "command",
      "status",
      "subject",
      "message",
    ]);
    // ... and the other two are counted, grouped by check and status.
    expect(first.body.suppressed.count).toBe(2);
    expect(first.body.suppressed.evicted).toBe(0);
    expect(first.body.suppressed.by_check).toEqual([
      expect.objectContaining({ command: "check_critical", status: 2, count: 2 }),
    ]);

    // A failure inside the window waits for it to pass.
    await run("check_critical", "four");
    await settle(3);
    expect(reports()).toHaveLength(1);
    await waitFor("the second report", () => reports().length > 1, (INTERVAL_SECONDS + 15) * 1000);
    const second = reports()[1];
    expect(second.at - first.at).toBeGreaterThanOrEqual((INTERVAL_SECONDS - 1) * 1000);
    expect(second.body.failure.message).toEqual("four");
    expect(second.body.suppressed.count).toBe(0);
    expect(second.body.suppressed.since).toEqual(first.body.sent_at);
    expect(second.body.suppressed.since_unix).toBe(first.body.sent_at_unix);
    // Another report, so another id.
    expect(second.body.report_id).not.toEqual(first.body.report_id);
  });

  it("keeps the last report time across a restart", async () => {
    const state = JSON.parse(
      fs.readFileSync(path.join(workDir, "fleet", "applied-state.json"), "utf8"),
    );
    expect(typeof state.failure_context_sent_at).toBe("number");

    // Restarted inside the interval: a fresh failure waits for the window the
    // previous process opened rather than going at once.
    const last = reports()[reports().length - 1];
    await nscp.stop();
    await nscp.waitForPortFree(8443, { timeoutMs: 30_000 });
    await startAgent();
    const before = reports().length;
    await waitForSnapshot();
    await run("check_critical", "after-restart");
    await waitFor(
      "a report after the restart",
      () => reports().length > before,
      (INTERVAL_SECONDS + 20) * 1000,
    );
    // Judged by when the report arrived, not by counting reports at a moment
    // inside the window. The agent keeps the time of its last report in whole
    // seconds, taken when the poll turn starts, before the POST, so its window
    // can close up to a second before `last.at + interval` by this server's
    // clock, and the next 1s poll sends the report. Checking for "still none"
    // two polls after a failure that ran near the end of the window raced that
    // second and failed on a slow runner. A restart that lost the time would
    // instead report at the first poll after the failure; this tells the two
    // apart whenever the failure ran more than a couple of seconds before the
    // window closed - the restart takes well under the interval.
    expect(reports()[before].at - last.at).toBeGreaterThanOrEqual((INTERVAL_SECONDS - 2) * 1000);
  });

  it("sends nothing to a server that stops asking", async () => {
    advertise = false;
    await settle(2);
    const before = reports().length;
    await run("check_critical", "unheard");
    // Past a whole interval: still nothing.
    await new Promise((r) => setTimeout(r, (INTERVAL_SECONDS + 3) * 1000));
    await settle(2);
    expect(reports().length).toBe(before);
  });

  const said = (line: string) => nscp.capturedStdout().split(line).length - 1;

  it("gives up on a report the server refuses as too large, and moves on to the next failure", async () => {
    // "unheard" is still waiting from the case above, and the interval since
    // the last report has long passed: it goes as soon as the server asks.
    const before = reports().length;
    reportAnswer = { status: 413 };
    advertise = true;
    await waitFor("the refused report", () => reports().length > before);
    expect(reports()[before].body.failure.message).toEqual("unheard");
    await waitFor("the too-large log line", () => said("refused a failure report as too large") > 0);
    // It would be too large every time, so it is not sent again ...
    await settle(4);
    expect(reports()).toHaveLength(before + 1);
    expect(said("refused a failure report as too large")).toBe(1);

    // ... and it does not hold up the next failure, which is reported on its
    // own: the one given up on is not summarised into it either.
    reportAnswer = { status: 202 };
    await run("check_critical", "after-too-large");
    await waitFor("the next report", () => reports().length > before + 1);
    const next = reports()[before + 1];
    expect(next.body.failure.message).toEqual("after-too-large");
    expect(next.body.suppressed.count).toBe(0);
  });

  // A report that does not land is retried a minute later at the earliest
  // (the pacer's rule, and its unit tests' business), so each case below gets
  // a fresh agent - a fresh pacer - rather than a minute's wait.
  const rejections: {
    what: string;
    answer: ReportAnswer;
    logged: RegExp;
  }[] = [
    {
      what: "a server that advertises reports but has no route for them (404)",
      answer: { status: 404 },
      logged: /advertises failure reports but has no \/agent\/v1\/failure-context route \(404\)/g,
    },
    {
      what: "a rate limit with a Retry-After (503)",
      answer: { status: 503, headers: { "Retry-After": "30" } },
      logged: /Failure report to the fleet server failed: 503 /g,
    },
    {
      what: "a plain server error (500)",
      answer: { status: 500 },
      logged: /Failure report to the fleet server failed: 500 /g,
    },
    {
      what: "a connection cut before the answer",
      answer: "reset",
      // No status: the transport's own error text follows the colon.
      logged: /Failure report to the fleet server failed: (?!\d{3} )/g,
    },
  ];

  it.each(rejections)("paces the report after $what", async ({ answer, logged }) => {
    await nscp.stop();
    await nscp.waitForPortFree(8443, { timeoutMs: 30_000 });
    reportAnswer = answer;
    advertise = true;
    await startAgent();
    const before = reports().length;
    await run("check_critical", "rejected");
    // The last report that landed may be less than an interval old.
    await waitFor(
      "the rejected report",
      () => reports().length > before,
      (INTERVAL_SECONDS + 20) * 1000,
    );
    await waitFor("the log line", () => (nscp.capturedStdout().match(logged) ?? []).length > 0);
    // Every poll since still advertises reports, and none of them brings the
    // report back: it is not re-sent each turn, nor logged again.
    await settle(5);
    expect(reports()).toHaveLength(before + 1);
    expect((nscp.capturedStdout().match(logged) ?? []).length).toBe(1);
    // The sync itself is untouched by the report's trouble.
    expect(nscp.capturedStdout()).not.toContain("connection restored");
    reportAnswer = { status: 202 };
  });

  // Last, because it turns capture off for the agent.
  it("sends nothing while capture is off, and says so once", async () => {
    await nscp.stop();
    await nscp.waitForPortFree(8443, { timeoutMs: 30_000 });
    await nscp.configure({
      "/settings/core/failed checks": { "capture metrics": "false", "capture diagnostics": "false" },
    });
    reportAnswer = { status: 202 };
    advertise = true;
    await startAgent();
    const before = reports().length;
    const notice = "Not reporting failed checks to the fleet server";
    await run("check_critical", "no-snapshot-one");
    await waitFor("the notice", () => said(notice) > 0);
    // Past a whole interval, with another failure on top: a failure without a
    // snapshot is never reported, and the operator is told once.
    await run("check_critical", "no-snapshot-two");
    await new Promise((r) => setTimeout(r, (INTERVAL_SECONDS + 3) * 1000));
    await settle(2);
    expect(reports().length).toBe(before);
    expect(said(notice)).toBe(1);
  });
});
