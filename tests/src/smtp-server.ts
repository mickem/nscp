/**
 * A minimal SMTP server that records what it is told, for suites that assert
 * on what the SMTP client puts on the wire. It advertises no STARTTLS and no
 * AUTH, so the client talks to it with security=none; delivery over TLS and
 * with a login is smtp-send.test.ts's business, against a real server.
 */
import * as net from "net";

/** Everything the server saw during one session. */
export type SmtpConversation = {
  connected: boolean;
  ehlo?: string;
  mailFrom?: string;
  rcptTo: string[];
  /** The DATA payload: headers, a blank line, then the body. */
  data?: string;
};

export type FakeSmtpOptions = {
  /** Recipients to refuse with a 550, to see what the client does then. */
  rejectRecipients?: string[];
};

export class FakeSmtpServer {
  /** The most recent session - the only one, for a suite that sends once. */
  seen: SmtpConversation = { connected: false, rcptTo: [] };
  /** Every session that got as far as the end of DATA, oldest first. */
  readonly delivered: SmtpConversation[] = [];
  /**
   * While true, every connection is answered with a 421 and closed, the way
   * a server that is down for maintenance answers: to see a client retry.
   */
  refusing = false;
  /** Connections turned away while `refusing` was set. */
  refused = 0;
  private readonly server: net.Server;
  private readonly sockets = new Set<net.Socket>();

  private constructor(
    server: net.Server,
    private readonly options: FakeSmtpOptions,
  ) {
    this.server = server;
  }

  static async listen(options: FakeSmtpOptions = {}): Promise<FakeSmtpServer> {
    const server = net.createServer();
    const fake = new FakeSmtpServer(server, options);
    server.on("connection", (socket) => fake.handle(socket));
    await new Promise<void>((resolve) => server.listen(0, "127.0.0.1", resolve));
    return fake;
  }

  get port(): number {
    return (this.server.address() as net.AddressInfo).port;
  }

  async close(): Promise<void> {
    // An agent still running holds no connection open between mails, but a
    // session cut short by a failing test would keep close() waiting.
    for (const socket of this.sockets) socket.destroy();
    await new Promise<void>((resolve) => this.server.close(() => resolve()));
  }

  /** Wait until `count` mails have been delivered, or give up and return what there is. */
  async waitForDelivered(count: number, timeoutMs: number): Promise<SmtpConversation[]> {
    const deadline = Date.now() + timeoutMs;
    while (this.delivered.length < count && Date.now() < deadline) {
      await new Promise((r) => setTimeout(r, 200));
    }
    return this.delivered;
  }

  private handle(socket: net.Socket): void {
    if (this.refusing) {
      this.refused++;
      socket.on("error", () => {
        /* the client may already be gone */
      });
      socket.end("421 4.3.2 Service not available, closing transmission channel\r\n");
      return;
    }
    const seen: SmtpConversation = { connected: true, rcptTo: [] };
    this.seen = seen;
    this.sockets.add(socket);
    socket.on("close", () => this.sockets.delete(socket));
    let buffer = "";
    let inData = false;
    let body = "";

    socket.write("220 fake.example.com ESMTP\r\n");
    socket.on("error", () => {
      /* the client hanging up mid-session is a case under test */
    });
    socket.on("data", (chunk) => {
      buffer += chunk.toString("latin1");
      for (let nl = buffer.indexOf("\r\n"); nl !== -1; nl = buffer.indexOf("\r\n")) {
        const line = buffer.slice(0, nl);
        buffer = buffer.slice(nl + 2);

        if (inData) {
          if (line === ".") {
            inData = false;
            seen.data = body;
            this.delivered.push(seen);
            socket.write("250 2.0.0 Ok: queued\r\n");
          } else {
            // RFC 5321 transparency: a leading dot was doubled on the wire.
            body += (line.startsWith("..") ? line.slice(1) : line) + "\n";
          }
          continue;
        }

        const upper = line.toUpperCase();
        if (upper.startsWith("EHLO ") || upper.startsWith("HELO ")) {
          seen.ehlo = line.slice(5);
          socket.write("250-fake.example.com\r\n250 HELP\r\n");
        } else if (upper.startsWith("MAIL FROM:")) {
          seen.mailFrom = line.slice("MAIL FROM:".length).replace(/^<|>$/g, "");
          socket.write("250 2.1.0 Ok\r\n");
        } else if (upper.startsWith("RCPT TO:")) {
          const rcpt = line.slice("RCPT TO:".length).replace(/^<|>$/g, "");
          if (this.options.rejectRecipients?.includes(rcpt)) {
            socket.write("550 5.1.1 No such user here\r\n");
          } else {
            seen.rcptTo.push(rcpt);
            socket.write("250 2.1.5 Ok\r\n");
          }
        } else if (upper === "DATA") {
          inData = true;
          body = "";
          socket.write("354 End data with <CR><LF>.<CR><LF>\r\n");
        } else if (upper === "QUIT") {
          socket.write("221 2.0.0 Bye\r\n");
          socket.end();
        } else {
          socket.write("250 2.0.0 Ok\r\n");
        }
      }
    });
  }
}

/** One part of a received mail: its headers (lower-cased names) and its decoded body. */
export type MailPart = { headers: Record<string, string>; body: string };

function parseHeaders(block: string): Record<string, string> {
  const headers: Record<string, string> = {};
  // Unfold first: a continuation line starts with white space.
  for (const line of block.replace(/\n[ \t]+/g, " ").split("\n")) {
    const colon = line.indexOf(":");
    if (colon > 0) headers[line.slice(0, colon).toLowerCase()] = line.slice(colon + 1).trim();
  }
  return headers;
}

function decodeBody(headers: Record<string, string>, body: string): string {
  if ((headers["content-transfer-encoding"] ?? "").toLowerCase() !== "quoted-printable")
    return body;
  const bytes = body
    .replace(/=\n/g, "")
    .replace(/=([0-9A-F]{2})/g, (_, hex: string) => String.fromCharCode(parseInt(hex, 16)));
  return Buffer.from(bytes, "latin1").toString("utf8");
}

/**
 * A received DATA payload taken apart: the message headers, and its parts -
 * one for a single-part mail, one per alternative for multipart/alternative -
 * with the transfer encoding undone, so a suite asserts on what a mail client
 * would show rather than on how it travelled.
 */
export function parseMail(data: string): { headers: Record<string, string>; parts: MailPart[] } {
  const split = data.indexOf("\n\n");
  const headers = parseHeaders(split === -1 ? data : data.slice(0, split));
  const body = split === -1 ? "" : data.slice(split + 2);
  const boundary = /boundary="([^"]+)"/.exec(headers["content-type"] ?? "");
  if (!boundary) return { headers, parts: [{ headers, body: decodeBody(headers, body) }] };
  const parts: MailPart[] = [];
  for (const chunk of body.split(`--${boundary[1]}`).slice(1)) {
    if (chunk.startsWith("--")) break;
    // The line break before a boundary belongs to the boundary, not to the
    // part it ends (RFC 2046 5.1.1).
    const text = chunk.replace(/^\n/, "").replace(/\n$/, "");
    const at = text.indexOf("\n\n");
    const partHeaders = parseHeaders(at === -1 ? text : text.slice(0, at));
    parts.push({
      headers: partHeaders,
      body: decodeBody(partHeaders, at === -1 ? "" : text.slice(at + 2)),
    });
  }
  return { headers, parts };
}
