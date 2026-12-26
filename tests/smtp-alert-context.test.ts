/**
 * E-mail alerts that say what the machine looked like: a target with
 * `include context = diagnostics` adds the tables of the core's diagnostics
 * snapshot to a mail about a problem.
 *
 * The core collects diagnostics on an interval (`capture diagnostics`, here
 * every two seconds) and records every failed check with the latest
 * snapshot. One table is the core's own and needs no module and no hardware:
 * `failures.recent`, the last failed checks. A check that fails every two
 * seconds is therefore in it by the second round, whatever the machine is,
 * and that is the table the suite looks for. The first mails, sent before a
 * snapshot exists, go without context - which is the documented contract,
 * and why the suite waits for a mail that has one rather than reading the
 * first.
 *
 * What is cut, escaped and left out is unit tested
 * (include/notification/notification_test.cpp, the SmtpContext cases of
 * modules/SMTPClient/smtp_client_test.cpp and smtp_module_test.cpp).
 */
import { FakeSmtpServer, NscpInstance, parseMail } from "@fixtures/index";
import type { SmtpConversation } from "@fixtures/index";

jest.setTimeout(180_000);

const HOST = "context-host.example.com";
const HEADING = "Diagnostics of the agent's machine, taken ";
const sleep = (ms: number) => new Promise((r) => setTimeout(r, ms));

const subjectOf = (m: SmtpConversation) => parseMail(m.data ?? "").headers["subject"] ?? "";
const partsOf = (m: SmtpConversation) => parseMail(m.data ?? "").parts.map((p) => p.body);

describe("e-mail alerts with the machine's diagnostics", () => {
  let nscp: NscpInstance;
  let server: FakeSmtpServer;

  const mailsFor = (alias: string) =>
    server.delivered.filter((m) => subjectOf(m).startsWith(`[NSClient++] ${alias} on `));

  beforeAll(async () => {
    server = await FakeSmtpServer.listen();
    nscp = new NscpInstance();
    await nscp.configure({
      "/modules": {
        CheckHelpers: "enabled",
        Scheduler: "enabled",
        SMTPClient: "enabled",
      },
      // Off by default: nothing is collected, and a failure is recorded with
      // nothing to show.
      "/settings/core": { "diagnostics interval": "2s" },
      "/settings/core/failed checks": { "capture diagnostics": "true" },
      "/settings/SMTP/client": { hostname: HOST },
      "/settings/SMTP/client/targets/default": {
        address: `127.0.0.1:${server.port}`,
        security: "none",
        sender: "alerts@example.com",
        recipient: "ops@example.com",
        "include context": "diagnostics",
      },
      // The same server and the same results, without the setting.
      "/settings/SMTP/client/targets/plain": {
        recipient: "plain@example.com",
        "include context": "none",
      },
      "/settings/scheduler/schedules/default": { channel: "SMTP", interval: "2s" },
      "/settings/scheduler/schedules/cpu": { command: 'check_critical "message=CPU is critical"' },
      "/settings/scheduler/schedules/quiet": {
        command: 'check_critical "message=CPU is critical"',
        target: "plain",
      },
      "/settings/scheduler/schedules/fine": { command: 'check_ok "message=All is well"' },
    });
    nscp.start();
  });

  afterAll(async () => {
    await nscp?.stop();
    await server?.close();
  });

  // A row of the core's table about the failing check.
  const ROW =
    /\n {2}\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ +check_critical +CRITICAL +\S+ +CPU is critical\n/;

  /**
   * The first mail about `alias` that carries a context with the failing
   * check in it. The first snapshot can be older than the first failure, and
   * its table is then empty: "(no rows)".
   */
  async function mailWithContext(alias: string, timeoutMs = 90_000) {
    const deadline = Date.now() + timeoutMs;
    for (;;) {
      const found = mailsFor(alias).find((m) => {
        const text = partsOf(m)[0] ?? "";
        return text.includes(HEADING) && ROW.test(text);
      });
      if (found) return found;
      if (Date.now() > deadline) {
        throw new Error(
          `no mail for ${alias} with the failing check in its context among ${mailsFor(alias).length}; the last one:\n` +
            (partsOf(mailsFor(alias).slice(-1)[0] ?? { data: "" })[0] ?? "(none)"),
        );
      }
      await sleep(250);
    }
  }

  it("puts the tables of the diagnostics snapshot in a problem mail", async () => {
    const mail = await mailWithContext("cpu");
    const [text, html] = partsOf(mail);

    // After the check's own output, before the signature.
    const lead = `cpu on ${HOST} is CRITICAL\n\nCPU is critical\n\n${HEADING}`;
    expect(text.startsWith(lead)).toBe(true);
    expect(text.slice(lead.length)).toMatch(/^\d{4}-\d\d-\d\d \d\d:\d\d:\d\d:\n\n/);
    expect(text).toMatch(
      /\n\n-- \nNSClient\+\+ on context-host\.example\.com, check "check_critical", /,
    );

    // The core's own table: its title, its columns, and this very check among
    // its rows - failing every two seconds, it was there before the snapshot.
    expect(text).toContain("\nThe last failed checks, newest first\n");
    expect(text).toMatch(/\n {2}time +command +status +subject +message\n/);
    expect(text).toMatch(ROW);

    expect(html).toContain(`${HEADING}`);
    expect(html).toContain(">The last failed checks, newest first</div>");
    expect(html).toMatch(/<th[^>]*>time<\/th><th[^>]*>command<\/th><th[^>]*>status<\/th>/);
    expect(html).toMatch(/<td[^>]*>check_critical<\/td><td[^>]*>CRITICAL<\/td>/);
  });

  it("leaves it out of a mail about a result that is OK", async () => {
    await mailWithContext("cpu");
    // Results of the same rounds, to the same target.
    const fine = mailsFor("fine");
    expect(fine.length).toBeGreaterThan(0);
    for (const m of fine) {
      const [text, html] = partsOf(m);
      expect(text).not.toContain("Diagnostics");
      expect(html).not.toContain("Diagnostics");
      expect(text).not.toContain("check_critical");
    }
  });

  it("leaves it out for a target that does not ask for it", async () => {
    await mailWithContext("cpu");
    // One more round, so `quiet` has failed with a snapshot to show too.
    const before = mailsFor("quiet").length;
    const deadline = Date.now() + 30_000;
    while (mailsFor("quiet").length <= before && Date.now() < deadline) await sleep(250);
    const quiet = mailsFor("quiet");
    expect(quiet.length).toBeGreaterThan(before);
    for (const m of quiet) {
      expect(m.rcptTo).toEqual(["plain@example.com"]);
      const [text, html] = partsOf(m);
      const lead = `quiet on ${HOST} is CRITICAL\n\nCPU is critical\n\n-- \nNSClient++ on ${HOST}, check "check_critical", `;
      expect(text.startsWith(lead)).toBe(true);
      expect(html).not.toContain("Diagnostics");
    }
  });
});
