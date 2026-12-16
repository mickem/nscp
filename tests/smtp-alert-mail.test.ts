/**
 * Stand-alone e-mail alerts: an agent with a scheduler, a couple of checks
 * and one SMTP target, and no script, no template and no web server.
 *
 * This is the configuration the documentation leads with, so what the suite
 * asserts on is the mail a recipient gets from it - who it is addressed to,
 * what the subject says, that it is readable with and without HTML - rather
 * than on any one function. smtp-protocol.test.ts covers the wire
 * conversation and the argument handling; smtp-send.test.ts covers TLS and
 * AUTH against a real server.
 */
import { FakeSmtpServer, NscpInstance, onDarwin, onWindows, parseMail } from "@fixtures/index";

jest.setTimeout(180_000);

const HOST = "alert-host.example.com";
const RECIPIENTS = ["ops@example.com", "oncall@example.com"];
// The failing check, with a threshold that is always crossed whatever the
// machine holds: a drive where the agent can read them. The macOS build has
// no CheckDisk, so there it is how long the machine has been up.
const DISK_MODULE = onDarwin ? "CheckSystem" : "CheckDisk";
const DISK_CHECK = onDarwin ? "check_uptime" : "check_drivesize";
const DISK_COMMAND = onDarwin
  ? 'check_uptime "crit=uptime > 0"'
  : `check_drivesize drive=${onWindows ? "C:" : "/"} "crit=used >= 0"`;
const DISK_METRIC = onDarwin ? "uptime" : "used";

describe("stand-alone e-mail alerts", () => {
  let nscp: NscpInstance;
  let server: FakeSmtpServer;

  beforeAll(async () => {
    server = await FakeSmtpServer.listen();
    nscp = new NscpInstance();
    await nscp.configure({
      "/modules": {
        [DISK_MODULE]: "enabled",
        CheckHelpers: "enabled",
        Scheduler: "enabled",
        SMTPClient: "enabled",
      },
      // Pinned, so the assertions do not depend on what the test machine is
      // called. Left out, it is the computer's name.
      "/settings/SMTP/client": { hostname: HOST },
      // Everything a mail needs and nothing about what it looks like: the
      // subject, the format and the layout are the agent's defaults.
      "/settings/SMTP/client/targets/default": {
        address: `127.0.0.1:${server.port}`,
        security: "none",
        sender: "alerts@example.com",
        recipient: RECIPIENTS.join(", "),
      },
      // An hour apart and once at startup: each schedule reports exactly once
      // while the suite runs.
      "/settings/scheduler/schedules/default": {
        channel: "SMTP",
        interval: "1h",
        "run on startup": "true",
      },
      // A check that always fails and one whose answer is fixed.
      "/settings/scheduler/schedules/disk": {
        command: DISK_COMMAND,
      },
      "/settings/scheduler/schedules/backup": {
        command: 'check_warning "message=last backup is 3 days old"',
      },
    });
    nscp.start();
  });

  afterAll(async () => {
    await nscp?.stop();
    await server?.close();
  });

  async function mailFor(alias: string) {
    const deadline = Date.now() + 90_000;
    for (;;) {
      const found = server.delivered.find((m) =>
        (m.data ?? "").includes(`Subject: [NSClient++] ${alias} on `),
      );
      if (found) return found;
      if (Date.now() > deadline) {
        throw new Error(
          `no mail for ${alias}; got: ${JSON.stringify(server.delivered.map((m) => /^Subject: .*$/m.exec(m.data ?? "")?.[0]))}`,
        );
      }
      await new Promise((r) => setTimeout(r, 250));
    }
  }

  it("mails a failing scheduled check to every recipient", async () => {
    const mail = await mailFor("disk");

    expect(mail.mailFrom).toBe("alerts@example.com");
    // One RCPT TO each, and both named in the header: a recipient can see
    // who else was told.
    expect(mail.rcptTo).toEqual(RECIPIENTS);
    const { headers } = parseMail(mail.data ?? "");
    expect(headers["to"]).toBe(RECIPIENTS.join(", "));
    expect(headers["from"]).toBe("alerts@example.com");
  });

  it("says in the subject which check, on which host, in which state", async () => {
    const disk = parseMail((await mailFor("disk")).data ?? "");
    const backup = parseMail((await mailFor("backup")).data ?? "");

    expect(disk.headers["subject"]).toBe(`[NSClient++] disk on ${HOST} is CRITICAL`);
    expect(backup.headers["subject"]).toBe(`[NSClient++] backup on ${HOST} is WARNING`);
  });

  it("carries the headers a mail server expects of automated mail", async () => {
    const { headers } = parseMail((await mailFor("disk")).data ?? "");

    expect(headers["message-id"]).toMatch(/^<[0-9a-f]+@example\.com>$/);
    expect(headers["date"]).toMatch(/^\w{3}, \d{2} \w{3} \d{4} \d{2}:\d{2}:\d{2} \+0000$/);
    // RFC 3834: keeps vacation responders and ticket systems from answering.
    expect(headers["auto-submitted"]).toBe("auto-generated");
    expect(headers["mime-version"]).toBe("1.0");
  });

  it("is readable as plain text and as HTML", async () => {
    const { headers, parts } = parseMail((await mailFor("disk")).data ?? "");

    expect(headers["content-type"]).toMatch(/^multipart\/alternative; boundary="/);
    // Plain first: a client shows the last alternative it understands.
    expect(parts.map((p) => p.headers["content-type"])).toEqual([
      "text/plain; charset=utf-8",
      "text/html; charset=utf-8",
    ]);

    const [text, html] = parts.map((p) => p.body);
    expect(text).toContain(`disk on ${HOST} is CRITICAL`);
    expect(text).toContain(`check "${DISK_CHECK}"`);
    // The check's own words, without the performance data pasted on the end.
    expect(text).toMatch(/CRITICAL/);
    expect(text).not.toContain("|");
    // ... which is listed instead, one metric a line.
    expect(text).toMatch(new RegExp(`^ {2}.*${DISK_METRIC}.* = [\\d.]+`, "m"));

    expect(html).toContain("<table");
    expect(html).toContain(`disk on ${HOST} is CRITICAL`);
    // The critical colour of the title bar.
    expect(html).toContain("background:#c62828");
    expect(html).toMatch(new RegExp(`<td[^>]*>[^<]*${DISK_METRIC}[^<]*</td>`));
  });

  it("colours a warning as a warning", async () => {
    const { parts } = parseMail((await mailFor("backup")).data ?? "");

    expect(parts[0].body).toContain("last backup is 3 days old");
    // No performance data, so no table for it and no blank lines where it
    // would have been.
    // The host is compared as text: only the time stamp is a pattern.
    const lead =
      `backup on ${HOST} is WARNING\n\nlast backup is 3 days old\n\n-- \n` +
      `NSClient++ on ${HOST}, check "check_warning", `;
    expect(parts[0].body.startsWith(lead)).toBe(true);
    expect(parts[0].body.slice(lead.length)).toMatch(/^\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\n$/);
    expect(parts[1].body).not.toContain("Metric");
    expect(parts[1].body).toContain("background:#ed6c02");
    expect(parts[1].body).not.toContain("background:#c62828");
  });

  describe("nscp smtp test", () => {
    it("sends a sample alert through the configured target and says so", async () => {
      const before = server.delivered.length;
      const r = await nscp.run(["smtp", "test"]);

      expect(r.exitCode).toBe(0);
      expect(r.stdout).toContain(
        `Test mail sent to ${RECIPIENTS.join(", ")} through 127.0.0.1:${server.port}`,
      );
      const sent = (await server.waitForDelivered(before + 1, 10_000)).slice(before);
      expect(sent).toHaveLength(1);
      expect(sent[0].rcptTo).toEqual(RECIPIENTS);
      const { headers, parts } = parseMail(sent[0].data ?? "");
      expect(headers["subject"]).toBe(`[NSClient++] test alert on ${HOST} is WARNING`);
      expect(parts[0].body).toContain("This is a test alert");
      expect(parts[0].body).toContain("C: used = 91%, warn 85%, crit 95%");
      expect(parts[1].body).toContain("<td");
    });

    it("has a counterpart the web interface can run: submit_smtp with single-token arguments", async () => {
      // "Send test mail" on a target's row runs this query over REST, which
      // passes each argument as one key=value token.
      const before = server.delivered.length;
      const r = await nscp.run([
        "client",
        "--module",
        "SMTPClient",
        "--boot",
        "--query",
        "submit_smtp",
        "target=default",
        "command=test alert",
        "result=WARNING",
        "message=This is a test alert sent from the web interface. Nothing is wrong.",
      ]);

      expect(r.stdout).toContain("Email sent successfully");
      const sent = (await server.waitForDelivered(before + 1, 10_000)).slice(before);
      expect(sent).toHaveLength(1);
      expect(sent[0].rcptTo).toEqual(RECIPIENTS);
      const { headers, parts } = parseMail(sent[0].data ?? "");
      expect(headers["subject"]).toBe(`[NSClient++] test alert on ${HOST} is WARNING`);
      expect(parts[0].body).toContain("sent from the web interface");
    });

    it("refuses a target that is not configured instead of using the default", async () => {
      const before = server.delivered.length;
      const r = await nscp.run(["smtp", "test", "--target", "nosuch"], { allowFailure: true });

      expect(r.exitCode).not.toBe(0);
      expect(`${r.stdout}${r.stderr}`).toContain("There is no target called 'nosuch'");
      expect(server.delivered).toHaveLength(before);
    });

    it("reports why the mail was not sent", async () => {
      const closed = await FakeSmtpServer.listen();
      const port = closed.port;
      await closed.close();
      await nscp.configure({
        "/settings/SMTP/client/targets/unreachable": {
          address: `127.0.0.1:${port}`,
          security: "none",
          recipient: "ops@example.com",
        },
      });
      const r = await nscp.run(["smtp", "test", "--target", "unreachable"], { allowFailure: true });

      expect(r.exitCode).not.toBe(0);
      expect(`${r.stdout}${r.stderr}`).toContain(
        `The test mail to ops@example.com through 127.0.0.1:${port} was not sent:`,
      );
    });
  });
});

describe("SMTP message content", () => {
  let nscp: NscpInstance;

  beforeAll(() => {
    nscp = new NscpInstance();
  });

  afterAll(async () => {
    await nscp?.stop();
  });

  function submit(server: FakeSmtpServer, extra: string[], allowFailure = false) {
    return nscp.run(
      [
        "smtp",
        "--host=127.0.0.1",
        `--port=${server.port}`,
        "--security=none",
        "--sender=agent@example.com",
        "--command",
        "mycheck",
        "--result",
        "2",
        ...extra,
      ],
      { allowFailure },
    );
  }

  it("delivers to nobody when the server refuses one recipient", async () => {
    // Half a recipient list would be reported as a failure, and the retry
    // would then reach the half that already has the mail.
    const server = await FakeSmtpServer.listen({ rejectRecipients: ["gone@example.com"] });
    try {
      const r = await submit(
        server,
        ["--recipient=ops@example.com, gone@example.com", "--message", "disk is full"],
        true,
      );

      expect(r.exitCode).not.toBe(0);
      expect(`${r.stdout}${r.stderr}`).toContain("RCPT TO <gone@example.com> rejected");
      expect(server.delivered).toHaveLength(0);
    } finally {
      await server.close();
    }
  });

  it("sends the plain text alone with format=text", async () => {
    const server = await FakeSmtpServer.listen();
    try {
      await submit(server, [
        "--recipient=ops@example.com",
        "--format=text",
        "--message",
        "disk is full",
      ]);

      const { headers, parts } = parseMail(server.seen.data ?? "");
      expect(headers["content-type"]).toBe("text/plain; charset=utf-8");
      expect(parts).toHaveLength(1);
      expect(parts[0].body).toContain("disk is full");
      expect(parts[0].body).not.toContain("<");
    } finally {
      await server.close();
    }
  });

  it("escapes what a check printed in the HTML and leaves it alone in the text", async () => {
    // The output of a check is whatever the thing it looked at contained: an
    // event log record, a file name, a process command line.
    const hostile = '<script>alert("x")</script> & <img src=x onerror=y>';
    const server = await FakeSmtpServer.listen();
    try {
      await submit(server, ["--recipient=ops@example.com", "--message", hostile]);

      const { parts } = parseMail(server.seen.data ?? "");
      expect(parts[0].body).toContain(hostile);
      expect(parts[1].body).not.toContain("<script>");
      expect(parts[1].body).not.toContain("<img");
      expect(parts[1].body).toContain(
        "&lt;script&gt;alert(&quot;x&quot;)&lt;/script&gt; &amp; &lt;img src=x onerror=y&gt;",
      );
    } finally {
      await server.close();
    }
  });

  it("keeps a long line and non-ASCII output intact", async () => {
    // Longer than the 998 bytes a line of a mail may be, and not US-ASCII:
    // what goes out is quoted-printable, and what arrives is what was sent.
    const long = `${"x".repeat(1500)} Diskanvändning är för hög = 96%`;
    const server = await FakeSmtpServer.listen();
    try {
      await submit(server, [
        "--recipient=ops@example.com",
        "--subject",
        "Diskanvändning på ${host}",
        "--message",
        long,
      ]);

      const data = server.seen.data ?? "";
      expect(Math.max(...data.split("\n").map((l) => l.length))).toBeLessThanOrEqual(76);
      // The headers travel as US-ASCII.
      // eslint-disable-next-line no-control-regex
      expect(data.split("\n\n")[0]).toMatch(/^[\x00-\x7f]*$/);
      const { headers, parts } = parseMail(data);
      expect(headers["subject"]).toMatch(/^=\?utf-8\?B\?/);
      expect(parts[0].body).toContain(long);
    } finally {
      await server.close();
    }
  });
});
