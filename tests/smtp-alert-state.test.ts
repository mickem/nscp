/**
 * E-mail alerts that follow a check's state: a target with `notify = changes`
 * sends one mail when a check breaks, a reminder while it stays broken, one
 * when it recovers, and keeps the mails of one incident in one thread.
 *
 * The checks run every second and say what a file in the work directory
 * tells them to (a Lua query, so the suite runs the same on every platform):
 * the suite breaks and mends a check by writing and removing that file, and
 * asserts on the mail that arrives at a fake SMTP server - and on the mail
 * that does not.
 *
 * smtp-alert-mail.test.ts covers a target that sends every result (the
 * default); the decisions themselves (confirm, minimum status, flapping,
 * restarts) are unit tested in include/client/notification_tracker_test.cpp.
 */
import * as fs from "fs";
import * as os from "os";
import * as path from "path";

import { FakeSmtpServer, NscpInstance, onWindows, parseMail } from "@fixtures/index";
import type { SmtpConversation } from "@fixtures/index";

jest.setTimeout(180_000);

const HOST = "state-host.example.com";
const sleep = (ms: number) => new Promise((r) => setTimeout(r, ms));

// A check whose status is whatever <flags>/<name> says, OK when it is not
// there.
const FLAG_SCRIPT = (flags: string) => `
local flags = [[${flags}]]
local turns = {}
local function check_flag(command, args)
  local name = args[1] or 'flag'
  local f = io.open(flags .. '/' .. name, 'r')
  if not f then return 'ok', name .. ' is fine', '' end
  local s = f:read('*l') or 'critical'
  f:close()
  -- WARNING and CRITICAL in turn, one per run.
  if s == 'alternate' then
    turns[name] = (turns[name] or 0) + 1
    if turns[name] % 2 == 1 then s = 'warning' else s = 'critical' end
  end
  return s, name .. ' says ' .. s, ''
end
Registry():simple_function('check_flag', check_flag, 'The status a file in the test directory names')
`;

const subjectOf = (m: SmtpConversation) => parseMail(m.data ?? "").headers["subject"] ?? "";

describe("e-mail alerts on changes only", () => {
  let nscp: NscpInstance;
  let server: FakeSmtpServer;
  // A second server for the target whose mail has to be retried.
  let flaky: FakeSmtpServer;
  let flags: string;

  const setFlag = (name: string, status: string) =>
    fs.writeFileSync(path.join(flags, name), `${status}\n`);
  const clearFlag = (name: string) => fs.rmSync(path.join(flags, name), { force: true });

  /** The mails `srv` got whose subject starts `[KIND] alias on `. */
  const mails = (srv: FakeSmtpServer, kind: string, alias: string) =>
    srv.delivered.filter((m) => subjectOf(m).startsWith(`[${kind}] ${alias} on `));
  /** Every mail `srv` got about `alias`, whatever its kind. */
  const allFor = (srv: FakeSmtpServer, alias: string) =>
    srv.delivered.filter((m) => / (\S+) on /.exec(subjectOf(m))?.[1] === alias);

  async function waitForMail(srv: FakeSmtpServer, kind: string, alias: string, timeoutMs = 30_000) {
    const deadline = Date.now() + timeoutMs;
    for (;;) {
      const found = mails(srv, kind, alias);
      if (found.length > 0) return found[0];
      if (Date.now() > deadline) {
        throw new Error(
          `no ${kind} mail for ${alias}; got: ${JSON.stringify(srv.delivered.map(subjectOf))}`,
        );
      }
      await sleep(100);
    }
  }

  beforeAll(async () => {
    server = await FakeSmtpServer.listen();
    flaky = await FakeSmtpServer.listen();
    // Down from the start: the first attempt is refused.
    flaky.refusing = true;

    const workDir = fs.mkdtempSync(path.join(os.tmpdir(), "nscp-smtp-state-"));
    const scripts = path.join(workDir, "scripts");
    flags = path.join(workDir, "flags");
    fs.mkdirSync(path.join(scripts, "lua"), { recursive: true });
    fs.mkdirSync(flags, { recursive: true });
    // Forward slashes: Lua's io.open takes them on Windows too.
    fs.writeFileSync(
      path.join(scripts, "lua", "check_flag.lua"),
      FLAG_SCRIPT(flags.replace(/\\/g, "/")),
    );
    // Broken before the agent starts: their first result is a problem.
    setFlag("nag", "critical");
    setFlag("retry", "critical");
    setFlag("alt", "alternate");
    setFlag("pulse", "critical");

    nscp = new NscpInstance({ workDir, pathOverrides: { scripts } });
    await nscp.configure({
      "/modules": {
        CheckHelpers: "enabled",
        LUAScript: "enabled",
        Scheduler: "enabled",
        SMTPClient: "enabled",
      },
      "/settings/lua/scripts": { check_flag: "check_flag.lua" },
      "/settings/SMTP/client": { hostname: HOST },
      "/settings/SMTP/client/targets/default": {
        address: `127.0.0.1:${server.port}`,
        security: "none",
        sender: "alerts@example.com",
        recipient: "ops@example.com",
        notify: "changes",
      },
      // Inherits the rest from default.
      "/settings/SMTP/client/targets/remind": { "remind every": "2s" },
      "/settings/SMTP/client/targets/outage": { address: `127.0.0.1:${flaky.port}` },
      // Two results in a row before a problem counts, to its own recipient.
      "/settings/SMTP/client/targets/confirm2": {
        confirm: "2",
        recipient: "confirm@example.com",
      },
      "/settings/scheduler/schedules/default": { channel: "SMTP", interval: "1s" },
      "/settings/scheduler/schedules/flip": { command: "check_flag flip" },
      "/settings/scheduler/schedules/nag": { command: "check_flag nag", target: "remind" },
      "/settings/scheduler/schedules/retry": { command: "check_flag retry", target: "outage" },
      "/settings/scheduler/schedules/alt": { command: "check_flag alt", target: "confirm2" },
      // Runs once, at startup: one CRITICAL, handed to confirm2 under two
      // names and to default, which mails it so we know it arrived.
      "/settings/scheduler/schedules/once": {
        command: "check_critical",
        target: "confirm2,confirm2,default",
        interval: "1h",
        "run on startup": "true",
      },
      // Forgets a check silent for 3s, and mails its removal.
      "/settings/SMTP/client/targets/removal": {
        "forget after": "3s",
        "notify removed": "true",
        recipient: "removed@example.com",
      },
      // Runs once, at startup, and then not for an hour: as good as removed.
      "/settings/scheduler/schedules/gone": {
        command: "check_critical",
        target: "removal",
        interval: "1h",
        "run on startup": "true",
      },
      // The same, for a check that was fine.
      "/settings/scheduler/schedules/quiet": {
        command: "check_ok",
        target: "removal",
        interval: "1h",
        "run on startup": "true",
      },
      // Mails a summary every 3s, to its own recipient: one check broken,
      // one fine. Its alert body is a one-line template of its own, which
      // the heartbeat does not use.
      "/settings/SMTP/client/targets/beat": {
        heartbeat: "3s",
        recipient: "beat@example.com",
        template: "alert: ${alias} is ${status}",
      },
      "/settings/scheduler/schedules/pulse": { command: "check_flag pulse", target: "beat" },
      "/settings/scheduler/schedules/calm": { command: "check_flag calm", target: "beat" },
    });
    nscp.start();
  });

  afterAll(async () => {
    await nscp?.stop();
    await server?.close();
    await flaky?.close();
  });

  it("sends nothing while a check is OK", async () => {
    // The nag schedule is up and mailing, so the agent is running checks.
    await waitForMail(server, "PROBLEM", "nag");
    await sleep(2_000);
    expect(allFor(server, "flip")).toHaveLength(0);
  });

  it("sends one problem mail when a check breaks, however often it runs", async () => {
    setFlag("flip", "critical");
    const problem = await waitForMail(server, "PROBLEM", "flip");
    expect(subjectOf(problem)).toBe(`[PROBLEM] flip on ${HOST} is CRITICAL`);
    expect(problem.rcptTo).toEqual(["ops@example.com"]);

    // Three more runs at least.
    await sleep(3_500);
    expect(allFor(server, "flip")).toHaveLength(1);
  });

  it("sends a recovery when it is OK again, in the problem's thread", async () => {
    clearFlag("flip");
    const recovery = await waitForMail(server, "RECOVERY", "flip");
    const problem = (await waitForMail(server, "PROBLEM", "flip")).data ?? "";

    const p = parseMail(problem);
    const r = parseMail(recovery.data ?? "");
    expect(r.headers["subject"]).toBe(`[RECOVERY] flip on ${HOST} is OK`);
    // The problem mail opens the thread; the recovery answers it.
    expect(p.headers["message-id"]).toMatch(/^<nscp-incident-[0-9a-f]+@example\.com>$/);
    expect(p.headers["in-reply-to"]).toBeUndefined();
    expect(r.headers["in-reply-to"]).toBe(p.headers["message-id"]);
    expect(r.headers["references"]).toBe(p.headers["message-id"]);
    expect(r.headers["message-id"]).not.toBe(p.headers["message-id"]);
    // What it was, and since when.
    expect(r.parts[0].body).toMatch(
      /Was CRITICAL; in this state since \d{4}-\d\d-\d\d \d\d:\d\d:\d\d \(\d+s\)\./,
    );
    expect(r.parts[1].body).toContain(", was CRITICAL</td>");

    await sleep(2_500);
    expect(allFor(server, "flip")).toHaveLength(2);
  });

  it("reminds while a problem lasts, in the same thread", async () => {
    const problem = parseMail((await waitForMail(server, "PROBLEM", "nag")).data ?? "");
    const reminder = parseMail((await waitForMail(server, "REMINDER", "nag")).data ?? "");

    expect(reminder.headers["subject"]).toBe(`[REMINDER] nag on ${HOST} is CRITICAL`);
    expect(reminder.headers["in-reply-to"]).toBe(problem.headers["message-id"]);
    expect(reminder.headers["references"]).toBe(problem.headers["message-id"]);
    expect(reminder.parts[0].body).toContain("nag says critical");
    expect(reminder.parts[0].body).toMatch(/\nIn this state since /);
  });

  it("retries a mail the server refused until it is taken, and sends it once", async () => {
    const deadline = Date.now() + 30_000;
    while (flaky.refused === 0 && Date.now() < deadline) await sleep(100);
    expect(flaky.refused).toBeGreaterThan(0);
    expect(flaky.delivered).toHaveLength(0);

    flaky.refusing = false;
    const problem = await waitForMail(flaky, "PROBLEM", "retry");
    expect(subjectOf(problem)).toBe(`[PROBLEM] retry on ${HOST} is CRITICAL`);

    // Owed once, sent once: neither the failed attempt nor the results that
    // kept coming meanwhile turn into a second mail.
    await sleep(2_500);
    expect(allFor(flaky, "retry")).toHaveLength(1);
  });

  it("still sends `nscp smtp test` at once, as a result rather than a change", async () => {
    const before = server.delivered.length;
    const r = await nscp.run(["smtp", "test"]);

    expect(r.exitCode).toBe(0);
    expect(r.stdout).toContain(
      `Test mail sent to ops@example.com through 127.0.0.1:${server.port}`,
    );
    const sent = (await server.waitForDelivered(before + 1, 10_000))
      .slice(before)
      .filter((m) => subjectOf(m).includes("test alert"));
    expect(sent).toHaveLength(1);
    expect(subjectOf(sent[0])).toBe(`[NSClient++] test alert on ${HOST} is WARNING`);
  });

  it("mails a check alternating between WARNING and CRITICAL once, with confirm = 2", async () => {
    const problem = await waitForMail(server, "PROBLEM", "alt");
    expect(problem.rcptTo).toEqual(["confirm@example.com"]);
    // Still alternating: a change of severity needs two in a row of its own.
    await sleep(3_000);
    expect(allFor(server, "alt")).toHaveLength(1);
  });

  it("counts a result once for a target named twice", async () => {
    // default (confirm = 1) mails the one result; confirm2 must not, since
    // one result is not two.
    const problem = await waitForMail(server, "PROBLEM", "once");
    expect(problem.rcptTo).toEqual(["ops@example.com"]);
    await sleep(2_000);
    expect(allFor(server, "once")).toHaveLength(1);
  });

  it("mails a check that stopped reporting as removed, in its incident's thread", async () => {
    const problem = parseMail((await waitForMail(server, "PROBLEM", "gone")).data ?? "");
    const removedMail = await waitForMail(server, "REMOVED", "gone");
    const removed = parseMail(removedMail.data ?? "");

    expect(removedMail.rcptTo).toEqual(["removed@example.com"]);
    expect(removed.headers["subject"]).toBe(`[REMOVED] gone on ${HOST} is UNKNOWN`);
    expect(removed.headers["in-reply-to"]).toBe(problem.headers["message-id"]);
    expect(removed.headers["references"]).toBe(problem.headers["message-id"]);
    expect(removed.parts[0].body).toMatch(/has not reported for \d+s and is no longer tracked/);
    expect(removed.parts[0].body).toContain("Last output seen, when it was CRITICAL:");

    // Told once, then forgotten: nothing more about it.
    await sleep(6_000);
    expect(allFor(server, "gone")).toHaveLength(2);
  });

  it("mails a check that was OK and stopped reporting as removed, in a mail of its own", async () => {
    const removedMail = await waitForMail(server, "REMOVED", "quiet");
    const removed = parseMail(removedMail.data ?? "");

    expect(removedMail.rcptTo).toEqual(["removed@example.com"]);
    expect(removed.headers["subject"]).toBe(`[REMOVED] quiet on ${HOST} is UNKNOWN`);
    // No incident to thread on.
    expect(removed.headers["in-reply-to"]).toBeUndefined();
    expect(removed.headers["references"]).toBeUndefined();
    expect(removed.headers["message-id"]).not.toMatch(/nscp-incident/);
    expect(removed.parts[0].body).toMatch(/has not reported for \d+s and is no longer tracked\. /);
    expect(removed.parts[0].body).toContain("Last output seen, when it was OK:");
    expect(removed.parts[0].body).not.toContain("recovery");
    // Nothing else about it: an OK check sends no other mail.
    expect(allFor(server, "quiet")).toHaveLength(1);
  });

  it("mails a heartbeat that summarises the target, in no thread", async () => {
    const subject = `[Heartbeat] NSClient++ on ${HOST}: 2 checks, 1 problem`;
    const deadline = Date.now() + 30_000;
    let beat: SmtpConversation | undefined;
    // The first may go out before both checks have reported.
    while (!(beat = server.delivered.find((m) => subjectOf(m) === subject))) {
      if (Date.now() > deadline) {
        throw new Error(`no heartbeat; got: ${JSON.stringify(server.delivered.map(subjectOf))}`);
      }
      await sleep(100);
    }
    expect(beat.rcptTo).toEqual(["beat@example.com"]);
    const mail = parseMail(beat.data ?? "");
    expect(mail.headers["in-reply-to"]).toBeUndefined();
    expect(mail.headers["references"]).toBeUndefined();
    expect(mail.headers["message-id"]).not.toMatch(/nscp-incident/);
    expect(mail.parts[0].body).toContain(`NSClient++ on ${HOST} is running: 2 checks, 1 problem.`);
    expect(mail.parts[0].body).toMatch(
      /\nOpen problems:\n {2}pulse is CRITICAL since \d{4}-\d\d-\d\d \d\d:\d\d:\d\d \(\d+s\)\n/,
    );
    expect(mail.parts[0].body).toContain("A heartbeat is mailed every 3s while the agent runs.");
    expect(mail.parts[1].body).toContain("is running: 2 checks, 1 problem");
    expect(mail.parts[1].body).toContain("#c62828");

    // The problem itself was mailed once, with the target's alert template;
    // the heartbeats keep coming without mailing it again.
    await sleep(4_000);
    const problems = mails(server, "PROBLEM", "pulse");
    expect(problems).toHaveLength(1);
    expect(parseMail(problems[0].data ?? "").parts[0].body).toContain("alert: pulse is CRITICAL");
    const beats = server.delivered.filter((m) => subjectOf(m).startsWith("[Heartbeat] "));
    expect(beats.length).toBeGreaterThan(1);
    expect(beats.every((m) => m.rcptTo.join() === "beat@example.com")).toBe(true);
  });
});

/**
 * What a target knows is handed to the agent's storage when the agent stops
 * and read back when it starts: a problem that was mailed is not mailed again
 * by the next agent, and its recovery lands in the same thread.
 *
 * Not on Windows, where the suite can only stop the agent by killing it: an
 * agent that did not exit saved nothing, which is the documented cost of a
 * crash and not what this is about.
 */
describe("e-mail alerts on changes only, across a restart", () => {
  let nscp: NscpInstance;
  let server: FakeSmtpServer;
  let flags: string;

  const about = (kind: string) =>
    server.delivered.filter((m) => subjectOf(m).startsWith(`[${kind}] broken on `));
  async function waitFor(kind: string, timeoutMs = 30_000) {
    const deadline = Date.now() + timeoutMs;
    while (about(kind).length === 0) {
      if (Date.now() > deadline) {
        throw new Error(`no ${kind} mail; got: ${JSON.stringify(server.delivered.map(subjectOf))}`);
      }
      await sleep(100);
    }
    return about(kind)[0];
  }

  beforeAll(async () => {
    if (onWindows) return;
    server = await FakeSmtpServer.listen();
    const workDir = fs.mkdtempSync(path.join(os.tmpdir(), "nscp-smtp-restart-"));
    const scripts = path.join(workDir, "scripts");
    flags = path.join(workDir, "flags");
    fs.mkdirSync(path.join(scripts, "lua"), { recursive: true });
    fs.mkdirSync(flags, { recursive: true });
    fs.writeFileSync(path.join(scripts, "lua", "check_flag.lua"), FLAG_SCRIPT(flags));
    fs.writeFileSync(path.join(flags, "broken"), "critical\n");

    nscp = new NscpInstance({ workDir, pathOverrides: { scripts } });
    await nscp.configure({
      "/modules": { LUAScript: "enabled", Scheduler: "enabled", SMTPClient: "enabled" },
      "/settings/lua/scripts": { check_flag: "check_flag.lua" },
      "/settings/SMTP/client": { hostname: HOST },
      "/settings/SMTP/client/targets/default": {
        address: `127.0.0.1:${server.port}`,
        security: "none",
        sender: "alerts@example.com",
        recipient: "ops@example.com",
        notify: "changes",
      },
      "/settings/scheduler/schedules/default": { channel: "SMTP", interval: "1s" },
      "/settings/scheduler/schedules/broken": { command: "check_flag broken" },
    });
    nscp.start();
  });

  afterAll(async () => {
    await nscp?.stop();
    await server?.close();
  });

  it("does not mail an open problem again, and threads its recovery", async () => {
    if (onWindows) return;
    const problem = parseMail((await waitFor("PROBLEM")).data ?? "");

    await nscp.stop();
    nscp.start();
    // Long enough for the check to have run several times in the new agent.
    await sleep(6_000);
    expect(about("PROBLEM")).toHaveLength(1);

    fs.rmSync(path.join(flags, "broken"), { force: true });
    const recovery = parseMail((await waitFor("RECOVERY")).data ?? "");
    expect(recovery.headers["in-reply-to"]).toBe(problem.headers["message-id"]);
    expect(about("PROBLEM")).toHaveLength(1);
  });
});
