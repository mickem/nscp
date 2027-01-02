/**
 * Exercises the CheckNet module's recently-added network checks end-to-end
 * against throwaway local servers (net / tls / http / https / dgram), so the
 * suite is self-contained apart from the "against the public internet" block at
 * the end, which is the only place the platform's own CA bundle is exercised:
 *
 *   - check_tcp   — plain + TLS connect, greeting expect, connection refused
 *   - check_ssh   — SSH banner validation
 *   - check_http  — HTTP method, Basic auth, redirect following, chunked
 *                   de-chunk, TLS + ssl_expiry_days certificate keyword
 *   - check_dns   — record-type query against a chosen server (the UDP client)
 *   - check_nsclient_web_online — REST reachability + remote-check passthrough
 *
 * Queries run over the REST API against a long-lived `nscp test` process (see
 * setupQueryNscp). Every check *target* is a separate Node listener on loopback,
 * so a check never re-enters nscp's own WEB server (which would deadlock).
 */
import { execFileSync } from "child_process";
import * as dgram from "dgram";
import * as http from "http";
import * as https from "https";
import type { AddressInfo } from "net";
import * as net from "net";
import * as tls from "tls";

import {
  CRITICAL,
  NscpInstance,
  OK,
  UNKNOWN,
  WARNING,
  type CertPair,
  executeQuery,
  generateCertChain,
  messageOf,
  perfOf,
  perfValue,
  setupQueryNscp,
  itOnDarwin,
} from "@fixtures/index";

jest.setTimeout(120_000);

interface Listener {
  port: number;
  close: () => Promise<void>;
}

/** Servers opened by the current test, torn down in afterEach. */
const openListeners: Listener[] = [];

function track(l: Listener): Listener {
  openListeners.push(l);
  return l;
}

function portOf(srv: net.Server): number {
  return (srv.address() as AddressInfo).port;
}

function closeNetServer(srv: net.Server): () => Promise<void> {
  return () => new Promise<void>((res) => srv.close(() => res()));
}

/**
 * A plain-TCP server that greets each client and closes (FTP/SMTP style).
 * `bind` selects the loopback address, so passing "::1" gives a listener that
 * only an IPv6 connection can reach - which is how the address-family tests
 * prove the flag actually changed the transport.
 */
function startTcpGreeter(greeting: string, bind = "127.0.0.1"): Promise<Listener> {
  return new Promise((resolve) => {
    const srv = net.createServer((sock) => {
      sock.on("error", () => {});
      sock.end(greeting); // write banner then FIN → the check sees a clean EOF
    });
    srv.listen(0, bind, () => resolve(track({ port: portOf(srv), close: closeNetServer(srv) })));
  });
}

/**
 * A server that accepts and then says nothing at all - the peer a check must
 * not wait on forever. Its sockets are destroyed on close, since the check
 * under test may still be holding one open when it fails.
 */
function startSilentServer(): Promise<Listener> {
  return new Promise((resolve) => {
    const sockets = new Set<net.Socket>();
    const srv = net.createServer((sock) => {
      sock.on("error", () => {});
      sockets.add(sock);
      sock.on("close", () => sockets.delete(sock));
    });
    const close = () => {
      for (const sock of sockets) sock.destroy();
      return closeNetServer(srv)();
    };
    srv.listen(0, "127.0.0.1", () => resolve(track({ port: portOf(srv), close })));
  });
}

/** A TLS server that greets over the encrypted channel then closes. */
function startTlsGreeter(greeting: string, cert: CertPair): Promise<Listener> {
  return new Promise((resolve) => {
    const srv = tls.createServer({ key: cert.keyPem, cert: cert.certPem }, (sock) => {
      sock.on("error", () => {});
      sock.end(greeting);
    });
    srv.listen(0, "127.0.0.1", () =>
      resolve(
        track({
          port: portOf(srv as unknown as net.Server),
          close: closeNetServer(srv as unknown as net.Server),
        }),
      ),
    );
  });
}

/** An http or https server driven by the supplied request handler. */
function startHttp(
  handler: http.RequestListener,
  cert?: CertPair,
  bind = "127.0.0.1",
): Promise<Listener> {
  return new Promise((resolve) => {
    const srv = cert
      ? https.createServer({ key: cert.keyPem, cert: cert.certPem }, handler)
      : http.createServer(handler);
    srv.listen(0, bind, () =>
      resolve(
        track({
          port: portOf(srv as unknown as net.Server),
          close: closeNetServer(srv as unknown as net.Server),
        }),
      ),
    );
  });
}

/**
 * A minimal UDP DNS responder: echoes the query's transaction id + question and
 * answers every query with a single A record for the given IPv4 address. Enough
 * to exercise check_dns's DNS-over-UDP client and A-record parser end to end.
 */
function startDnsResponder(
  ip: [number, number, number, number] = [93, 184, 216, 34],
  bind = "127.0.0.1",
): Promise<Listener> {
  return new Promise((resolve) => {
    const sock = dgram.createSocket(bind.includes(":") ? "udp6" : "udp4");
    sock.on("message", (msg, rinfo) => {
      // Question starts at offset 12; walk the length-prefixed labels to the 0.
      let p = 12;
      while (p < msg.length && msg[p] !== 0) p += msg[p] + 1;
      const qEnd = p + 1 + 4; // terminating 0 + qtype(2) + qclass(2)
      const question = msg.subarray(12, qEnd);

      const header = Buffer.alloc(12);
      msg.copy(header, 0, 0, 2); // transaction id
      header.writeUInt16BE(0x8180, 2); // QR=1, RD=1, RA=1, rcode=0
      header.writeUInt16BE(1, 4); // qdcount
      header.writeUInt16BE(1, 6); // ancount

      const answer = Buffer.from([
        0xc0,
        0x0c, // name → compression pointer to the question at offset 12
        0x00,
        0x01,
        0x00,
        0x01, // type A, class IN
        0x00,
        0x00,
        0x00,
        0x3c, // ttl 60
        0x00,
        0x04, // rdlength
        ip[0],
        ip[1],
        ip[2],
        ip[3],
      ]);
      sock.send(Buffer.concat([header, question, answer]), rinfo.port, rinfo.address);
    });
    sock.bind(0, bind, () =>
      resolve(
        track({
          port: (sock.address() as AddressInfo).port,
          close: () => new Promise<void>((r) => sock.close(() => r())),
        }),
      ),
    );
  });
}

interface NtpOptions {
  stratum?: number;
  bind?: string;
  /**
   * Milliseconds added to the served time, cycled per request. A varying series
   * produces jitter; a constant one produces a steady offset with no jitter.
   */
  skewSequenceMs?: number[];
  /** Root delay / root dispersion to advertise, in milliseconds. */
  rootDelayMs?: number;
  rootDispersionMs?: number;
}

/**
 * A minimal UDP NTP responder: answers every request with a server-mode packet
 * carrying the current time at the given stratum. Enough to exercise
 * check_ntp_offset's client end to end without touching a real time server.
 */
function startNtpResponder(opts: NtpOptions = {}): Promise<Listener> {
  const stratum = opts.stratum ?? 2;
  const bind = opts.bind ?? "127.0.0.1";
  const skews = opts.skewSequenceMs ?? [0];
  let call = 0;
  return new Promise((resolve) => {
    const sock = dgram.createSocket(bind.includes(":") ? "udp6" : "udp4");
    sock.on("message", (_msg, rinfo) => {
      const pkt = Buffer.alloc(48);
      pkt[0] = 0x1c; // LI=0, VN=3, mode=4 (server)
      pkt[1] = stratum;
      // Root delay (byte 4) and dispersion (byte 8) are 16.16 fixed-point secs.
      const toShort = (ms: number) => Math.round((ms / 1000) * 65536);
      pkt.writeUInt32BE(toShort(opts.rootDelayMs ?? 0), 4);
      pkt.writeUInt32BE(toShort(opts.rootDispersionMs ?? 0), 8);
      // NTP timestamps are seconds since 1900 plus a 32-bit fraction.
      const skew = skews[call % skews.length];
      call += 1;
      const nowMs = Date.now() + skew;
      const secs = Math.floor(nowMs / 1000) + 2208988800;
      const frac = Math.floor(((nowMs % 1000) / 1000) * 4294967296);
      for (const off of [16, 24, 32, 40]) {
        pkt.writeUInt32BE(secs, off);
        pkt.writeUInt32BE(frac, off + 4);
      }
      sock.send(pkt, rinfo.port, rinfo.address);
    });
    sock.bind(0, bind, () =>
      resolve(
        track({
          port: (sock.address() as AddressInfo).port,
          close: () => new Promise<void>((r) => sock.close(() => r())),
        }),
      ),
    );
  });
}

/** A free loopback port with nothing listening (for the refused-connection case). */
function closedPort(): Promise<number> {
  return new Promise((resolve) => {
    const srv = net.createServer();
    srv.listen(0, "127.0.0.1", () => {
      const port = portOf(srv);
      srv.close(() => resolve(port));
    });
  });
}


/**
 * A line-oriented plaintext server that upgrades to TLS when the client asks.
 * `rules` are tried in order against each received line; the first whose regex
 * matches sends its reply, and the one marked `upgrade` hands the socket to
 * TLS afterwards - which is exactly the shape of SMTP/IMAP/POP3 STARTTLS.
 */
interface StarttlsRule {
  match: RegExp;
  reply: string;
  upgrade?: boolean;
}

function startStarttlsServer(greeting: string, rules: StarttlsRule[], cert: CertPair): Promise<Listener> {
  return new Promise((resolve) => {
    const srv = net.createServer((sock) => {
      sock.on("error", () => {});
      if (greeting) sock.write(greeting);
      let buffered = "";
      const onData = (chunk: Buffer) => {
        buffered += chunk.toString("latin1");
        for (;;) {
          const nl = buffered.indexOf("\n");
          if (nl < 0) break;
          const line = buffered.slice(0, nl).replace(/\r$/, "");
          buffered = buffered.slice(nl + 1);
          const rule = rules.find((r) => r.match.test(line));
          if (!rule) continue;
          sock.write(rule.reply);
          if (rule.upgrade) {
            sock.removeListener("data", onData);
            const upgraded = new tls.TLSSocket(sock, {
              isServer: true,
              key: cert.keyPem,
              cert: cert.certPem,
            });
            upgraded.on("error", () => {});
            upgraded.on("secure", () => upgraded.end());
            return;
          }
        }
      };
      sock.on("data", onData);
    });
    srv.listen(0, "127.0.0.1", () => resolve(track({ port: portOf(srv), close: closeNetServer(srv) })));
  });
}

/**
 * A PostgreSQL listener that answers the 8-byte SSLRequest packet. With a cert
 * it replies 'S' and upgrades; with null it replies 'N', which is what a server
 * built or configured without TLS does.
 */
function startPostgresStarttlsServer(cert: CertPair | null): Promise<Listener> {
  return new Promise((resolve) => {
    const srv = net.createServer((sock) => {
      sock.on("error", () => {});
      sock.once("data", (chunk: Buffer) => {
        const wellFormed =
          chunk.length >= 8 && chunk.readInt32BE(0) === 8 && chunk.readInt32BE(4) === 80877103;
        if (!wellFormed || !cert) {
          sock.end(Buffer.from("N"));
          return;
        }
        sock.write(Buffer.from("S"));
        const upgraded = new tls.TLSSocket(sock, {
          isServer: true,
          key: cert.keyPem,
          cert: cert.certPem,
        });
        upgraded.on("error", () => {});
        upgraded.on("secure", () => upgraded.end());
      });
    });
    srv.listen(0, "127.0.0.1", () => resolve(track({ port: portOf(srv), close: closeNetServer(srv) })));
  });
}


/**
 * A server that accepts the connection and then hangs up, optionally after
 * playing a few scripted lines first. Used to prove a peer that disconnects is
 * reported as a disconnect rather than as a timeout.
 */
function startHangupServer(lines: string[] = []): Promise<Listener> {
  return new Promise((resolve) => {
    const srv = net.createServer((sock) => {
      sock.on("error", () => {});
      if (lines.length === 0) {
        sock.destroy();
        return;
      }
      sock.write(lines[0]);
      let remaining = lines.slice(1);
      sock.on("data", () => {
        if (remaining.length === 0) {
          sock.destroy();
          return;
        }
        sock.write(remaining[0]);
        remaining = remaining.slice(1);
      });
    });
    srv.listen(0, "127.0.0.1", () => resolve(track({ port: portOf(srv), close: closeNetServer(srv) })));
  });
}

/**
 * A listener that reads the TLS ClientHello and resets - a handshake that
 * fails without any certificate ever being presented, so OpenSSL never forms a
 * verdict on a chain.
 */
function startTlsResetServer(): Promise<Listener> {
  return new Promise((resolve) => {
    const srv = net.createServer((sock) => {
      sock.on("error", () => {});
      sock.once("data", () => sock.destroy());
    });
    srv.listen(0, "127.0.0.1", () => resolve(track({ port: portOf(srv), close: closeNetServer(srv) })));
  });
}

/**
 * A server that answers a STARTTLS negotiation with an endless reply line it
 * never terminates. That is what the byte budget exists for: the line engine
 * consumes each complete line as it arrives, so a peer sending unbounded *complete*
 * lines is bounded by the deadline instead - but one that never sends the
 * newline leaves every byte sitting in the buffer, and only a cap on that
 * buffer stops it growing without limit.
 */
function startFloodServer(greeting: string): Promise<Listener> {
  return new Promise((resolve) => {
    const srv = net.createServer((sock) => {
      sock.on("error", () => {});
      // A reply that starts plausibly and then simply never ends: no CR, no LF,
      // so nothing is ever a complete line the engine can consume and discard.
      sock.write(greeting.replace(/\r?\n$/, ""));
      const chunk = "x".repeat(4096);
      const pump = () => {
        while (sock.writable && sock.write(chunk)) {
          /* keep going until the kernel buffer pushes back */
        }
      };
      pump();
      sock.on("drain", pump);
    });
    srv.listen(0, "127.0.0.1", () => resolve(track({ port: portOf(srv), close: closeNetServer(srv) })));
  });
}

describe("CheckNet commands", () => {
  let nscp: NscpInstance;
  let key: string;
  let serverCert: CertPair;
  let caCert: CertPair;

  beforeAll(async () => {
    nscp = new NscpInstance();
    // Self-signed cert with SAN DNS:localhost + IP:127.0.0.1 (365-day validity)
    // used by the TLS test servers below.
    const bundle = generateCertChain({
      outDir: nscp.scratch("checknet_certs"),
      signed: { server: { commonName: "localhost", isServer: true } },
    });
    serverCert = bundle.signed.server;
    caCert = bundle.ca;
    key = await setupQueryNscp(nscp, "CheckNet");
  });

  afterAll(async () => {
    await nscp?.stop();
  });

  afterEach(async () => {
    await Promise.all(openListeners.splice(0).map((l) => l.close()));
  });

  // --- check_tcp ------------------------------------------------------------

  it("check_tcp connects and matches the greeting", async () => {
    const s = await startTcpGreeter("220 service ready\r\n");
    const q = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(s.port),
      expect: "220",
    });
    expect(q.result).toBe(OK);
  });

  it("check_tcp short thresholds are in seconds", async () => {
    const s = await startTcpGreeter("220 service ready\r\n");
    const args = { host: "127.0.0.1", port: String(s.port), expect: "220" };
    // A loopback connect takes less than 30 seconds...
    const ok = await executeQuery(key, "check_tcp", { ...args, w: "30", c: "1m" });
    expect(ok.result).toBe(OK);
    // ...and so lands inside 0..30s. Were the bound read as milliseconds this
    // would still hold, so the perfdata thresholds pin the conversion.
    const warn = await executeQuery(key, "check_tcp", { ...args, w: "@0:30", c: "1m" });
    expect(warn.result).toBe(WARNING);
    const perf = Object.values(perfOf(ok)).find((p) => p.unit === "ms");
    expect(perf?.warning).toBe(30000);
    expect(perf?.critical).toBe(60000);
  });

  it("check_ping keeps the default of a value left out of the list", async () => {
    // "-w ,100%" moves the loss bound only; the perfdata shows the default
    // round trip bound (60ms) is still there.
    const q = await executeQuery(key, "check_ping", { host: "127.0.0.1", w: ",100%", c: "5000,100%" });
    const perf = Object.values(perfOf(q)).find((p) => p.unit === "ms");
    expect(perf?.warning).toBe(60);
    expect(perf?.critical).toBe(5000);
  });

  it("check_ping short thresholds take a duration unit and keep a bare number in milliseconds", async () => {
    // "-w 1s" used to reach the filter as "time > 1s", which the millisecond
    // keyword read as "time > 0": a loopback ping came back WARNING.
    const q = await executeQuery(key, "check_ping", { host: "127.0.0.1", w: "1s,100%", c: "1500,100%" });
    expect(q.result).toBe(OK);
    const perf = Object.values(perfOf(q)).find((p) => p.unit === "ms");
    expect(perf?.warning).toBe(1000);
    expect(perf?.critical).toBe(1500);
  });

  it("check_ping refuses a short threshold range written high to low", async () => {
    const q = await executeQuery(key, "check_ping", { host: "127.0.0.1", w: "2s:500,100%" });
    expect(q.result).toBe(UNKNOWN);
    expect(messageOf(q)).toContain("Invalid threshold");
  });

  it("check_tcp -c moves the time bound and keeps a failed connect critical", async () => {
    const port = await closedPort();
    const q = await executeQuery(key, "check_tcp", { host: "127.0.0.1", port: String(port), w: "30", c: "60" });
    expect(q.result).toBe(CRITICAL);
  });

  it("check_tcp reports no_match when the greeting fails expect", async () => {
    const s = await startTcpGreeter("500 nope\r\n");
    const q = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(s.port),
      expect: "220",
    });
    expect(q.result).toBe(CRITICAL);
    expect(messageOf(q)).toMatch(/no_match/);
  });

  it("check_tcp reports a refused connection", async () => {
    const port = await closedPort();
    const q = await executeQuery(key, "check_tcp", { host: "127.0.0.1", port: String(port) });
    expect(q.result).toBe(CRITICAL);
    expect(messageOf(q)).toMatch(/refused/);
  });

  it("check_tcp --ssl completes a TLS handshake and matches the greeting", async () => {
    const s = await startTlsGreeter("220 secure service\r\n", serverCert);
    const q = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(s.port),
      ssl: "true",
      verify: "none",
      expect: "220",
    });
    expect(q.result).toBe(OK);
  });

  it("check_tcp exposes the peer certificate expiry via ssl_expiry_days", async () => {
    const s = await startTlsGreeter("220 secure service\r\n", serverCert);
    const q = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(s.port),
      ssl: "true",
      verify: "none",
      "top-syntax": "${list}",
      "detail-syntax": "cert=${has_certificate} days=${ssl_expiry_days}",
    });
    expect(q.result).toBe(OK);
    const m = messageOf(q).match(/cert=(\d+) days=(\d+)/);
    expect(m).not.toBeNull();
    expect(Number(m?.[1])).toBe(1); // a certificate was presented
    // The shared fixture cert is valid for 365 days.
    expect(Number(m?.[2])).toBeGreaterThan(300);
  });

  it("check_tcp reads the certificate without verifying it", async () => {
    // The expiry is a property of the certificate the peer served, so it must
    // be readable without a trust decision - verify=none is how you ask for
    // that now that verification is the default (the fixture cert is signed by
    // a CA nscp does not trust).
    const s = await startTlsGreeter("220 secure service\r\n", serverCert);
    const q = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(s.port),
      ssl: "true",
      verify: "none",
      critical: "has_certificate = 0",
    });
    expect(q.result).toBe(OK);
  });

  it("check_tcp alerts on a certificate that expires soon", async () => {
    // A 20-day cert against a 30-day threshold: this is the check the keyword
    // exists for, and it must fire on the real remaining lifetime.
    const shortLived = generateCertChain({
      outDir: nscp.scratch("checknet_shortlived"),
      signed: { server: { commonName: "localhost", isServer: true } },
      days: 20,
    }).signed.server;
    const s = await startTlsGreeter("220 secure service\r\n", shortLived);
    const q = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(s.port),
      ssl: "true",
      verify: "none",
      critical: "has_certificate = 1 and ssl_expiry_days < 30",
      "top-syntax": "${list}",
      "detail-syntax": "expires in ${ssl_expiry_days} days",
    });
    expect(q.result).toBe(CRITICAL);
    // Whole days, with the sub-day remainder dropped, so a cert issued for 20
    // days reads as 20 or 19 depending on where in the second the check lands.
    const days = Number(messageOf(q).match(/expires in (\d+) days/)?.[1]);
    expect(days).toBeGreaterThanOrEqual(19);
    expect(days).toBeLessThanOrEqual(20);
  });

  it("check_tcp emits ssl_expiry_days as perfdata when thresholded", async () => {
    const s = await startTlsGreeter("220 secure service\r\n", serverCert);
    const q = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(s.port),
      ssl: "true",
      verify: "none",
      warning: "ssl_expiry_days < 30",
    });
    expect(q.result).toBe(OK);
    expect(perfValue(q, "127.0.0.1_" + s.port + "_ssl_expiry_days")).toBeGreaterThan(300);
  });

  it("check_tcp reports no certificate on a plain connection", async () => {
    // Without ssl=true there is no certificate at all: has_certificate must be
    // 0 so a threshold can tell that apart from an expired one (both of which
    // would otherwise look like a negative ssl_expiry_days).
    const s = await startTcpGreeter("220 service ready\r\n");
    const q = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(s.port),
      "top-syntax": "${list}",
      "detail-syntax": "cert=${has_certificate} days=${ssl_expiry_days}",
    });
    expect(q.result).toBe(OK);
    // The optional number renders its no-value string on a plain connection.
    expect(messageOf(q)).toBe("cert=0 days=no certificate");
  });

  it("check_tcp expiry thresholds cannot fire on a plain connection", async () => {
    // The trap this feature removes: ssl_expiry_days < 30 used to be true on
    // every non-TLS connection (the -1 sentinel), forcing a has_certificate
    // guard. A missing value now compares false to every number, so the bare
    // threshold is safe; the string form is the explicit presence test.
    const s = await startTcpGreeter("220 service ready\r\n");
    const bare = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(s.port),
      warning: "none",
      critical: "ssl_expiry_days < 30",
    });
    expect(bare.result).toBe(OK);

    const presence = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(s.port),
      warning: "none",
      critical: "ssl_expiry_days = 'no certificate'",
    });
    expect(presence.result).toBe(CRITICAL);
  });

  it("check_tcp certificate keywords work through a service preset", async () => {
    // The s-prefixed presets (spop/simap/ssmtp) imply TLS, so they get the
    // certificate keywords without ssl=true being passed explicitly.
    const s = await startTlsGreeter("+OK ready\r\n", serverCert);
    const q = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(s.port),
      service: "spop",
      verify: "none",
      "top-syntax": "${list}",
      "detail-syntax": "cert=${has_certificate}",
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toBe("cert=1");
  });

  // --- check_tcp: certificate keywords --------------------------------------

  it("check_tcp reports the certificate subject, issuer and SANs", async () => {
    const s = await startTlsGreeter("220 secure service\r\n", serverCert);
    const q = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(s.port),
      ssl: "true",
      verify: "none",
      "top-syntax": "${list}",
      "detail-syntax": "cn=${cert_cn} issuer=${cert_issuer_cn} self=${cert_self_signed} sans=${cert_sans}",
    });
    expect(q.result).toBe(OK);
    const message = messageOf(q);
    expect(message).toContain("cn=localhost");
    // The fixture server cert is issued by the fixture CA, so it is NOT
    // self-signed - the distinction the keyword exists to make.
    expect(message).toContain("issuer=root-ca");
    expect(message).toContain("self=0");
    expect(message).toContain("DNS:localhost");
    expect(message).toContain("IP:127.0.0.1");
  });

  it("check_tcp reports why an untrusted chain did not verify", async () => {
    // cert_verify is recorded even with verify=none: this is the check that
    // reports an untrusted chain without refusing to connect.
    const s = await startTlsGreeter("220 secure service\r\n", serverCert);
    const q = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(s.port),
      ssl: "true",
      verify: "none",
      "top-syntax": "${list}",
      "detail-syntax": "verify=${cert_verify}",
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).not.toBe("verify=ok");
    expect(messageOf(q)).toMatch(/verify=.+/);
  });

  it("check_tcp reports cert_verify=ok once the CA is trusted", async () => {
    const s = await startTlsGreeter("220 secure service\r\n", serverCert);
    const q = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(s.port),
      ssl: "true",
      verify: "peer",
      ca: caCert.certPath,
      sni: "localhost",
      "top-syntax": "${list}",
      "detail-syntax": "verify=${cert_verify}",
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toBe("verify=ok");
  });

  it("check_tcp sni= drives which name the certificate is verified against", async () => {
    const s = await startTlsGreeter("220 secure service\r\n", serverCert);
    // The certificate carries DNS:localhost, so verifying against that name
    // succeeds even though the connection was made to 127.0.0.1.
    const matching = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(s.port),
      ssl: "true",
      verify: "peer",
      ca: caCert.certPath,
      sni: "localhost",
    });
    expect(matching.result).toBe(OK);

    const other = await startTlsGreeter("220 secure service\r\n", serverCert);
    // A name the certificate does not carry must fail the handshake, or sni=
    // would be a way to silently skip hostname verification.
    const mismatched = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(other.port),
      ssl: "true",
      verify: "peer",
      ca: caCert.certPath,
      sni: "wrong.example.com",
      "top-syntax": "${list}",
      "detail-syntax": "${result}",
    });
    expect(mismatched.result).toBe(CRITICAL);
    expect(messageOf(mismatched)).toBe("tls_handshake_failed");
  });

  it("check_tcp accepts a CA directory as well as a bundle file", async () => {
    // /etc/ssl/certs is a hashed directory on every distribution, and
    // load_verify_file() on one fails with an opaque OpenSSL error. The
    // directory here has no hash links, so verification still fails - but it
    // must fail on the chain, not on "failed to load CA".
    const s = await startTlsGreeter("220 secure service\r\n", serverCert);
    const q = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(s.port),
      ssl: "true",
      verify: "peer",
      ca: nscp.scratch("checknet_certs"),
      "top-syntax": "${list}",
      "detail-syntax": "${result}",
    });
    expect(q.result).toBe(CRITICAL);
    expect(messageOf(q)).toBe("tls_handshake_failed");
    expect(messageOf(q)).not.toContain("failed to load CA");
  });

  // --- check_tcp: required subjectAltNames ----------------------------------

  it("check_tcp sans= passes when the certificate covers every name", async () => {
    const s = await startTlsGreeter("220 secure service\r\n", serverCert);
    const q = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(s.port),
      ssl: "true",
      verify: "none",
      sans: "localhost,127.0.0.1",
      "top-syntax": "${list}",
      "detail-syntax": "${result} missing=[${missing_sans}]",
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toBe("ok missing=[]");
  });

  it("check_tcp sans= fails and names what the certificate is missing", async () => {
    const s = await startTlsGreeter("220 secure service\r\n", serverCert);
    const q = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(s.port),
      ssl: "true",
      verify: "none",
      sans: "localhost,mail.example.com",
      "top-syntax": "${list}",
      "detail-syntax": "${result} missing=[${missing_sans}]",
    });
    // The default critical filter is result != 'ok', so san_missing alerts
    // without the operator writing a threshold for it.
    expect(q.result).toBe(CRITICAL);
    expect(messageOf(q)).toBe("san_missing missing=[mail.example.com]");
  });

  // --- check_tcp: STARTTLS ---------------------------------------------------

  it("check_tcp starttls=smtp upgrades a cleartext session and reads the cert", async () => {
    // The multi-line 250 reply is the part that has to be consumed whole:
    // sending STARTTLS into the middle of the capability list would hang.
    const s = await startStarttlsServer(
      "220 mail.example.com ESMTP\r\n",
      [
        { match: /^EHLO/i, reply: "250-mail.example.com\r\n250-PIPELINING\r\n250 STARTTLS\r\n" },
        { match: /^STARTTLS/i, reply: "220 Ready to start TLS\r\n", upgrade: true },
      ],
      serverCert,
    );
    const q = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(s.port),
      starttls: "smtp",
      verify: "none",
      "top-syntax": "${list}",
      "detail-syntax": "${result} cert=${has_certificate} cn=${cert_cn}",
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toBe("ok cert=1 cn=localhost");
  });

  it("check_tcp starttls=imap upgrades on the tagged reply", async () => {
    const s = await startStarttlsServer(
      "* OK [CAPABILITY IMAP4rev1 STARTTLS] Dovecot ready\r\n",
      [{ match: /STARTTLS/i, reply: "a001 OK Begin TLS negotiation now.\r\n", upgrade: true }],
      serverCert,
    );
    const q = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(s.port),
      starttls: "imap",
      verify: "none",
      warning: "ssl_expiry_days < 30",
      "top-syntax": "${list}",
      "detail-syntax": "${result} cert=${has_certificate}",
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toBe("ok cert=1");
  });

  it("check_tcp starttls=pop3 upgrades on STLS", async () => {
    const s = await startStarttlsServer(
      "+OK POP3 ready\r\n",
      [{ match: /^STLS/i, reply: "+OK Begin TLS\r\n", upgrade: true }],
      serverCert,
    );
    const q = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(s.port),
      starttls: "pop3",
      verify: "none",
      "top-syntax": "${list}",
      "detail-syntax": "${result} cert=${has_certificate}",
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toBe("ok cert=1");
  });

  it("check_tcp reports a server that refuses to upgrade", async () => {
    // A refusal is an answer, not a timeout: it has to land as its own result
    // word rather than waiting out the deadline.
    const s = await startStarttlsServer(
      "220 mail.example.com ESMTP\r\n",
      [
        { match: /^EHLO/i, reply: "250 mail.example.com\r\n" },
        { match: /^STARTTLS/i, reply: "454 TLS not available due to temporary reason\r\n" },
      ],
      serverCert,
    );
    const q = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(s.port),
      starttls: "smtp",
      timeout: "4000",
      "top-syntax": "${list}",
      "detail-syntax": "${result} cert=${has_certificate}",
    });
    expect(q.result).toBe(CRITICAL);
    expect(messageOf(q)).toBe("starttls_refused cert=0");
  });

  it("check_tcp starttls=postgres speaks the SSLRequest packet", async () => {
    const s = await startPostgresStarttlsServer(serverCert);
    const q = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(s.port),
      starttls: "postgres",
      verify: "none",
      "top-syntax": "${list}",
      "detail-syntax": "${result} cert=${has_certificate} cn=${cert_cn}",
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toBe("ok cert=1 cn=localhost");
  });

  it("check_tcp reports a postgres server with TLS turned off", async () => {
    const s = await startPostgresStarttlsServer(null);
    const q = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(s.port),
      starttls: "postgres",
      timeout: "4000",
      "top-syntax": "${list}",
      "detail-syntax": "${result}",
    });
    expect(q.result).toBe(CRITICAL);
    expect(messageOf(q)).toBe("starttls_refused");
  });

  it("check_tcp rejects an unknown starttls protocol with the supported list", async () => {
    const q = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: "25",
      starttls: "telepathy",
    });
    expect(q.result).toBe(UNKNOWN);
    expect(messageOf(q)).toContain("Unknown starttls protocol");
    expect(messageOf(q)).toContain("smtp");
  });

  it("check_tcp reports a peer that hangs up rather than calling it a timeout", async () => {
    // An instant disconnect described as a timeout is the slowest-sounding
    // answer for the fastest failure there is.
    const immediate = await startHangupServer();
    const atOnce = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(immediate.port),
      starttls: "smtp",
      timeout: "8000",
      "top-syntax": "${list}",
      "detail-syntax": "${result}",
    });
    expect(atOnce.result).toBe(CRITICAL);
    expect(messageOf(atOnce)).toBe("starttls_disconnected");

    // ...and the same mid-negotiation, after the greeting and the EHLO reply.
    const midway = await startHangupServer(["220 mail.example.com ESMTP\r\n", "250 mail.example.com\r\n"]);
    const later = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(midway.port),
      starttls: "smtp",
      timeout: "8000",
      "top-syntax": "${list}",
      "detail-syntax": "${result}",
    });
    expect(later.result).toBe(CRITICAL);
    expect(messageOf(later)).toBe("starttls_disconnected");
  });

  it("check_tcp refuses starttls= together with a service preset", async () => {
    // The preset waits for a greeting that is never sent again after the
    // upgrade, so the combination would wait out the whole timeout and report
    // read_failed against a healthy server. Say so instead.
    const q = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: "25",
      service: "smtp",
      starttls: "smtp",
    });
    expect(q.result).toBe(UNKNOWN);
    expect(messageOf(q)).toContain("cannot be combined");
  });

  it("check_tcp reports no chain verdict when verification never ran", async () => {
    // OpenSSL reports X509_V_OK when it never verified anything, so an ungated
    // read would stand a clean chain next to a connection that was reset - and
    // crit=cert_verify != 'ok' would stay quiet on it.
    const s = await startTlsResetServer();
    const q = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(s.port),
      ssl: "true",
      timeout: "4000",
      "top-syntax": "${list}",
      "detail-syntax": "${result} verify=[${cert_verify}]",
    });
    expect(q.result).toBe(CRITICAL);
    expect(messageOf(q)).toBe("tls_handshake_failed verify=[]");

    const alerting = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(s.port),
      ssl: "true",
      timeout: "4000",
      critical: "cert_verify != 'ok'",
    });
    expect(alerting.result).toBe(CRITICAL);
  });

  it("check_tcp verifies the certificate by default", async () => {
    // The default is verify=peer against the agent's configured bundle, so a
    // certificate signed by a CA the agent does not trust fails the handshake
    // rather than being quietly accepted. Everything below that reads a
    // certificate without trusting it has to say verify=none.
    const s = await startTlsGreeter("220 secure service\r\n", serverCert);
    const q = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(s.port),
      ssl: "true",
      "top-syntax": "${list}",
      "detail-syntax": "${result}",
    });
    expect(q.result).toBe(CRITICAL);
    expect(messageOf(q)).toBe("tls_handshake_failed");
  });

  it("check_tcp falls back to the system trust store when no bundle is configured", async () => {
    // ca=none means "no configured bundle", which resolves to OpenSSL's own
    // trust store rather than to no trust anchors at all. The fixture CA is in
    // neither, so this still fails - but it must fail on the chain, which is
    // what proves anchors were loaded and the verdict is about them.
    const s = await startTlsGreeter("220 secure service\r\n", serverCert);
    const q = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(s.port),
      ssl: "true",
      ca: "none",
      "top-syntax": "${list}",
      "detail-syntax": "${result} verify=[${cert_verify}]",
    });
    expect(q.result).toBe(CRITICAL);
    expect(messageOf(q)).toContain("tls_handshake_failed");
    expect(messageOf(q)).not.toContain("failed to load");
    expect(messageOf(q)).not.toContain("verify=[]");
  });

  it("check_tcp reports the certificate even when the handshake failed", async () => {
    // A handshake that failed over the certificate is exactly when its details
    // are worth having: an expiry threshold written for an expired certificate
    // must still fire, and an operator needs to see which certificate was
    // rejected. Leaving cert_* empty here silences both.
    const s = await startTlsGreeter("220 secure service\r\n", serverCert);
    const q = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(s.port),
      ssl: "true",
      verify: "peer",
      ca: caCert.certPath,
      sni: "wrong.example.com",
      "top-syntax": "${list}",
      "detail-syntax": "${result} cn=${cert_cn} issuer=${cert_issuer_cn} cert=${has_certificate} days=${ssl_expiry_days}",
    });
    expect(q.result).toBe(CRITICAL);
    const message = messageOf(q);
    expect(message).toContain("tls_handshake_failed");
    expect(message).toContain("cn=localhost");
    expect(message).toContain("issuer=root-ca");
    expect(message).toContain("cert=1");
    expect(message).toMatch(/days=\d+/);
  });

  it("check_tcp expiry thresholds fire on a certificate that failed the handshake", async () => {
    // The consequence of the above, stated as the filter an operator writes:
    // the number has to be there for the threshold to compare against.
    const s = await startTlsGreeter("220 secure service\r\n", serverCert);
    const q = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(s.port),
      ssl: "true",
      verify: "peer",
      ca: caCert.certPath,
      sni: "wrong.example.com",
      warning: "ssl_expiry_days < 100000",
      critical: "none",
      "top-syntax": "${list}",
      "detail-syntax": "days=${ssl_expiry_days}",
    });
    expect(q.result).toBe(WARNING);
    expect(messageOf(q)).toMatch(/days=\d+/);
  });

  // --- check_tcp: options that need TLS to mean anything ---------------------

  it("check_tcp sans= on a plain connection reports the names as missing", async () => {
    // A plain connection served no certificate, so it covers no required name.
    // Reporting ok would pass the check the option exists to fail - and is what
    // forgetting starttls= on port 25 looks like.
    const s = await startTcpGreeter("220 mail.example.com ESMTP\r\n");
    const q = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(s.port),
      sans: "mail.example.com",
      "top-syntax": "${list}",
      "detail-syntax": "${result} missing=[${missing_sans}]",
    });
    expect(q.result).toBe(CRITICAL);
    expect(messageOf(q)).toBe("san_missing missing=[mail.example.com]");
  });

  it("check_tcp rejects sni= without TLS rather than ignoring it", async () => {
    // sni= names the certificate to ask for and to verify against, so with no
    // TLS there is nothing for it to do. Accepting it silently would return OK
    // having asserted nothing, which reads exactly like a passing check.
    const s = await startTcpGreeter("220 mail.example.com ESMTP\r\n");
    const q = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(s.port),
      sni: "mail.example.com",
    });
    expect(q.result).toBe(UNKNOWN);
    expect(messageOf(q)).toContain("sni=");
    expect(messageOf(q)).toContain("ssl=true");
  });

  it("check_tcp sni= is accepted once starttls= turns TLS on", async () => {
    // The other half: the guard must not reject the combination that works.
    const s = await startStarttlsServer(
      "220 mail.example.com ESMTP\r\n",
      [
        { match: /^EHLO/i, reply: "250-mail.example.com\r\n250 STARTTLS\r\n" },
        { match: /^STARTTLS/i, reply: "220 2.0.0 Ready to start TLS\r\n", upgrade: true },
      ],
      serverCert,
    );
    const q = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(s.port),
      starttls: "smtp",
      verify: "none",
      sni: "localhost",
      "top-syntax": "${list}",
      "detail-syntax": "${result} cn=${cert_cn}",
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toBe("ok cn=localhost");
  });

  it("check_tcp reports a flooding peer as an overflow, not a timeout", async () => {
    // A peer that streams an unterminated line puts every byte in the buffer
    // and never lets the engine drain any of it. The budget that runs out is
    // bytes, not milliseconds, so calling it a timeout sends the operator to
    // raise timeout= - which cannot help, and with a generous timeout is
    // exactly the case the cap exists for.
    const s = await startFloodServer("220 mail.example.com ESMTP\r\n");
    const q = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(s.port),
      starttls: "smtp",
      verify: "none",
      timeout: "20000",
      "top-syntax": "${list}",
      "detail-syntax": "${result}",
    });
    expect(q.result).toBe(CRITICAL);
    expect(messageOf(q)).toBe("starttls_overflow");
  });

  it("check_tcp keeps the verdict when the chain is what failed the handshake", async () => {
    // The other half of the gate: a verdict that is NOT ok is the reason the
    // handshake failed, and is exactly what the keyword exists for.
    const s = await startTlsGreeter("220 secure service\r\n", serverCert);
    const q = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(s.port),
      ssl: "true",
      verify: "peer",
      ca: caCert.certPath,
      sni: "wrong.example.com",
      "top-syntax": "${list}",
      "detail-syntax": "${result} verify=[${cert_verify}]",
    });
    expect(q.result).toBe(CRITICAL);
    expect(messageOf(q)).toContain("tls_handshake_failed");
    expect(messageOf(q)).not.toContain("verify=[]");
    expect(messageOf(q)).not.toContain("verify=[ok]");
  });

  // --- check_ssh ------------------------------------------------------------

  it("check_ssh accepts a valid SSH banner", async () => {
    const s = await startTcpGreeter("SSH-2.0-TestServer\r\n");
    const q = await executeQuery(key, "check_ssh", { host: "127.0.0.1", port: String(s.port) });
    expect(q.result).toBe(OK);
  });

  it("check_ssh rejects a non-SSH banner", async () => {
    const s = await startTcpGreeter("HELLO not ssh\r\n");
    const q = await executeQuery(key, "check_ssh", { host: "127.0.0.1", port: String(s.port) });
    expect(q.result).toBe(CRITICAL);
  });

  it("check_ssh splits the identification string into keywords", async () => {
    const s = await startTcpGreeter("SSH-2.0-OpenSSH_9.6p1 Ubuntu-3ubuntu13.5\r\n");
    const q = await executeQuery(key, "check_ssh", {
      host: "127.0.0.1",
      port: String(s.port),
      "top-syntax": "${list}",
      "detail-syntax":
        "proto=${protocol} major=${protocol_major} minor=${protocol_minor} version=${version} sw=${software} swver=${software_version} comments=[${comments}]",
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toBe(
      "proto=2.0 major=2 minor=0 version=OpenSSH_9.6p1 sw=OpenSSH swver=9.6p1 comments=[Ubuntu-3ubuntu13.5]",
    );
  });

  it("check_ssh banner keyword carries the raw identification string", async () => {
    const s = await startTcpGreeter("SSH-2.0-OpenSSH_9.6p1\r\n");
    const q = await executeQuery(key, "check_ssh", {
      host: "127.0.0.1",
      port: String(s.port),
      "top-syntax": "${list}",
      "detail-syntax": "${banner}",
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toBe("SSH-2.0-OpenSSH_9.6p1");
  });

  it("check_ssh can alert on an outdated software version", async () => {
    // The point of the software/version keywords: express "not this build"
    // without hand-writing a regex over the raw banner.
    const s = await startTcpGreeter("SSH-2.0-OpenSSH_7.4\r\n");
    const q = await executeQuery(key, "check_ssh", {
      host: "127.0.0.1",
      port: String(s.port),
      critical: "software = 'OpenSSH' and software_version not like '9.'",
      "top-syntax": "${list}",
      "detail-syntax": "${software} ${software_version} is outdated",
    });
    expect(q.result).toBe(CRITICAL);
    expect(messageOf(q)).toBe("OpenSSH 7.4 is outdated");
  });

  it("check_ssh protocol_major flags an SSHv1-capable server", async () => {
    // "1.99" means the server still speaks the insecure SSHv1.
    const legacy = await startTcpGreeter("SSH-1.99-OpenSSH_3.9p1\r\n");
    const q = await executeQuery(key, "check_ssh", {
      host: "127.0.0.1",
      port: String(legacy.port),
      critical: "protocol_major < 2",
      "top-syntax": "${list}",
      "detail-syntax": "${host} speaks SSH ${protocol}",
    });
    expect(q.result).toBe(CRITICAL);
    expect(messageOf(q)).toBe("127.0.0.1 speaks SSH 1.99");

    // ...and a 2.0-only server passes the same threshold.
    const modern = await startTcpGreeter("SSH-2.0-OpenSSH_9.6p1\r\n");
    const ok = await executeQuery(key, "check_ssh", {
      host: "127.0.0.1",
      port: String(modern.port),
      critical: "protocol_major < 2",
    });
    expect(ok.result).toBe(OK);
  });

  it("check_ssh leaves the banner keywords empty when nothing was read", async () => {
    // Nothing is listening: the check fails on `result`, and the banner
    // keywords must be empty rather than stale.
    const dead = await startTcpGreeter("SSH-2.0-OpenSSH_9.6p1\r\n");
    const port = dead.port;
    await dead.close();
    const q = await executeQuery(key, "check_ssh", {
      host: "127.0.0.1",
      port: String(port),
      "top-syntax": "${list}",
      "detail-syntax": "result=${result} sw=[${software}] major=${protocol_major}",
    });
    expect(q.result).toBe(CRITICAL);
    expect(messageOf(q)).toBe("result=refused sw=[] major=0");
  });

  it("check_ssh still supports the check_tcp keywords", async () => {
    const s = await startTcpGreeter("SSH-2.0-OpenSSH_9.6p1\r\n");
    const q = await executeQuery(key, "check_ssh", {
      host: "127.0.0.1",
      port: String(s.port),
      "top-syntax": "${list}",
      "detail-syntax": "${host}:${port} ${result} connected=${connected}",
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toBe(`127.0.0.1:${s.port} ok connected=1`);
  });

  // --- check_http -----------------------------------------------------------

  it("check_http reports OK for a 200 response", async () => {
    const s = await startHttp((_req, res) => {
      res.writeHead(200, { "Content-Type": "text/plain" });
      res.end("ok");
    });
    const q = await executeQuery(key, "check_http", { url: `http://127.0.0.1:${s.port}/` });
    expect(q.result).toBe(OK);
  });

  it("check_http --method sends the requested verb", async () => {
    // 200 only for HEAD, 400 otherwise: proves the verb reached the server.
    const s = await startHttp((req, res) => {
      res.writeHead(req.method === "HEAD" ? 200 : 400);
      res.end();
    });
    const head = await executeQuery(key, "check_http", {
      url: `http://127.0.0.1:${s.port}/`,
      method: "HEAD",
    });
    expect(head.result).toBe(OK);
    const get = await executeQuery(key, "check_http", { url: `http://127.0.0.1:${s.port}/` });
    expect(get.result).toBe(CRITICAL);
  });

  it("check_http performs HTTP Basic authentication", async () => {
    const s = await startHttp((req, res) => {
      if (req.headers.authorization === "Basic " + Buffer.from("foo:bar").toString("base64")) {
        res.writeHead(200);
        res.end("authorized");
      } else {
        res.writeHead(401);
        res.end("denied");
      }
    });
    const denied = await executeQuery(key, "check_http", { url: `http://127.0.0.1:${s.port}/` });
    expect(denied.result).toBe(CRITICAL);

    const ok = await executeQuery(key, "check_http", {
      url: `http://127.0.0.1:${s.port}/`,
      username: "foo",
      password: "bar",
    });
    expect(ok.result).toBe(OK);
  });

  it("check_http follows redirects only with --onredirect follow", async () => {
    const s = await startHttp((req, res) => {
      if (req.url === "/final") {
        res.writeHead(200);
        res.end("arrived");
      } else {
        res.writeHead(302, { Location: "/final" });
        res.end();
      }
    });
    // Default: the 302 is reported as-is (still OK, but the code is 302).
    const noFollow = await executeQuery(key, "check_http", {
      url: `http://127.0.0.1:${s.port}/`,
      "detail-syntax": "code=${code}",
    });
    expect(messageOf(noFollow)).toMatch(/code=302/);

    // follow: we chase the Location to the final 200.
    const follow = await executeQuery(key, "check_http", {
      url: `http://127.0.0.1:${s.port}/`,
      onredirect: "follow",
      "detail-syntax": "code=${code}",
    });
    expect(messageOf(follow)).toMatch(/code=200/);
  });

  it("check_http de-chunks a Transfer-Encoding: chunked body", async () => {
    // Two res.write() calls with no Content-Length ⇒ Node frames the body as
    // chunked. If the check did NOT de-chunk, hex size markers would split the
    // string and the substring match would fail.
    const s = await startHttp((_req, res) => {
      res.writeHead(200, { "Content-Type": "text/plain" });
      res.write("hello-");
      res.write("chunked");
      res.end();
    });
    const q = await executeQuery(key, "check_http", {
      url: `http://127.0.0.1:${s.port}/`,
      "expected-body": "hello-chunked",
    });
    expect(q.result).toBe(OK);
  });

  it("check_http over TLS exposes the certificate expiry via ssl_expiry_days", async () => {
    const s = await startHttp((_req, res) => {
      res.writeHead(200);
      res.end("secure");
    }, serverCert);
    const q = await executeQuery(key, "check_http", {
      url: `https://127.0.0.1:${s.port}/`,
      verify: "none",
      critical: "ssl_expiry_days < 0", // an in-date cert must not trip this
      "detail-syntax": "days=${ssl_expiry_days}",
    });
    expect(q.result).toBe(OK);
    const m = messageOf(q).match(/days=(\d+)/);
    expect(m).not.toBeNull();
    // The generated cert is valid for 365 days, so a few hundred days remain.
    expect(Number(m?.[1])).toBeGreaterThan(300);
  });

  it("check_http exposes the same certificate keywords as check_tcp", async () => {
    // The vocabulary is shared on purpose: a filter written for one check has
    // to work verbatim against the other.
    const s = await startHttp((_req, res) => {
      res.writeHead(200);
      res.end("secure");
    }, serverCert);
    const q = await executeQuery(key, "check_http", {
      url: `https://127.0.0.1:${s.port}/`,
      verify: "none",
      "detail-syntax": "cn=${cert_cn} issuer=${cert_issuer_cn} sans=${cert_sans}",
    });
    expect(q.result).toBe(OK);
    const message = messageOf(q);
    expect(message).toContain("cn=localhost");
    expect(message).toContain("issuer=root-ca");
    expect(message).toContain("DNS:localhost");
  });

  it("check_http sans= fails on a name the certificate does not cover", async () => {
    const s = await startHttp((_req, res) => {
      res.writeHead(200);
      res.end("secure");
    }, serverCert);

    const covered = await executeQuery(key, "check_http", {
      url: `https://127.0.0.1:${s.port}/`,
      verify: "none",
      sans: "localhost",
      "detail-syntax": "${result} missing=[${missing_sans}]",
    });
    expect(covered.result).toBe(OK);
    expect(messageOf(covered)).toContain("ok missing=[]");

    const missing = await executeQuery(key, "check_http", {
      url: `https://127.0.0.1:${s.port}/`,
      verify: "none",
      sans: "www.example.com",
      "detail-syntax": "${result} code=${code} missing=[${missing_sans}]",
    });
    expect(missing.result).toBe(CRITICAL);
    // The response is still reported alongside the certificate problem: the
    // status code says whether the service itself is up.
    expect(messageOf(missing)).toContain("san_missing code=200 missing=[www.example.com]");
  });

  it("check_http sans= fails when a redirect lands on plain http", async () => {
    // No certificate covers nothing, so a required name is missing - the one
    // case sans= exists to catch, and the one where staying silent reports ok.
    const plain = await startHttp((_req, res) => {
      res.writeHead(200);
      res.end("arrived");
    });
    const secure = await startHttp((_req, res) => {
      res.writeHead(302, { Location: `http://127.0.0.1:${plain.port}/final` });
      res.end();
    }, serverCert);

    const q = await executeQuery(key, "check_http", {
      url: `https://127.0.0.1:${secure.port}/`,
      verify: "none",
      onredirect: "follow",
      sans: "localhost",
      "detail-syntax": "${result} code=${code} missing=[${missing_sans}]",
    });
    expect(q.result).toBe(CRITICAL);
    expect(messageOf(q)).toContain("san_missing code=200 missing=[localhost]");

    // Without a requirement the same redirect is still a perfectly good check.
    const unrequired = await executeQuery(key, "check_http", {
      url: `https://${"127.0.0.1"}:${secure.port}/`,
      verify: "none",
      onredirect: "follow",
      "detail-syntax": "${result} code=${code}",
    });
    expect(unrequired.result).toBe(OK);
    expect(messageOf(unrequired)).toContain("ok code=200");
  });

  it("check_http reports no certificate when a redirect lands on plain http", async () => {
    // The trap: the TLS hop presents a certificate, the hop actually checked
    // does not. Carrying the first hop's expiry forward would report a
    // certificate for a URL that never presented one - and would make
    // `ssl_expiry_days = 'no certificate'` false on a plain-http endpoint.
    const plain = await startHttp((_req, res) => {
      res.writeHead(200);
      res.end("arrived");
    });
    const tls = await startHttp((_req, res) => {
      res.writeHead(302, { Location: `http://127.0.0.1:${plain.port}/final` });
      res.end();
    }, serverCert);

    const q = await executeQuery(key, "check_http", {
      url: `https://127.0.0.1:${tls.port}/`,
      verify: "none",
      onredirect: "follow",
      "detail-syntax": "code=${code} days=${ssl_expiry_days}",
    });
    // check_http's default top-syntax prefixes the status word, so assert the
    // rendering and the status separately rather than pinning the whole line.
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toContain("code=200 days=no certificate");

    // ...and the numeric threshold that the optional number exists to protect
    // must not fire on the plain hop either.
    const bare = await executeQuery(key, "check_http", {
      url: `https://127.0.0.1:${tls.port}/`,
      verify: "none",
      onredirect: "follow",
      warning: "none",
      critical: "ssl_expiry_days < 3650",
    });
    expect(bare.result).toBe(OK);
  });

  it("check_http exposes the HTTP status message as status_message (status stays a deprecated alias)", async () => {
    // The record keyword was renamed from `status`, which clashed with the
    // generic status summary keyword (and shadowed it in filters); the old name
    // stays registered as a deprecated alias so existing filters keep working.
    const s = await startHttp((_req, res) => {
      res.writeHead(200, { "Content-Type": "text/plain" });
      res.end("ok");
    });
    const q = await executeQuery(key, "check_http", {
      url: `http://127.0.0.1:${s.port}/`,
      "top-syntax": "${list}",
      "detail-syntax": "msg=[${status_message}] alias=[${status}]",
    });
    expect(q.result).toBe(OK);
    // The status-line reason phrase is passed through verbatim (including the
    // separator whitespace around it), so compare the two renderings to each
    // other and only pin the trimmed value.
    const m = messageOf(q).match(/msg=\[([\s\S]*?)\] alias=\[([\s\S]*?)\]/);
    expect(m).not.toBeNull();
    expect(m?.[1].trim()).toBe("OK");
    expect(m?.[2]).toBe(m?.[1]);
  });

  it("check_http emits response-time, status-code and size perfdata", async () => {
    const s = await startHttp((_req, res) => {
      res.writeHead(200, { "Content-Type": "text/plain" });
      res.end("hello");
    });
    const q = await executeQuery(key, "check_http", { url: `http://127.0.0.1:${s.port}/` });
    expect(q.result).toBe(OK);
    // Previously these checks emitted no perfdata at all (issue: no graphs).
    expect(perfValue(q, `http://127.0.0.1:${s.port}/`)).toBeGreaterThanOrEqual(0); // time
    expect(perfValue(q, `http://127.0.0.1:${s.port}/_code`)).toBe(200);
    expect(perfValue(q, `http://127.0.0.1:${s.port}/_size`)).toBe(5);
  });

  // --- check_http --json-path ----------------------------------------------

  it("check_http extracts a numeric JSON value and thresholds on it", async () => {
    const s = await startHttp((_req, res) => {
      res.writeHead(200, { "Content-Type": "application/json" });
      res.end(JSON.stringify({ data: { queue: { length: 150 } } }));
    });
    const crit = await executeQuery(key, "check_http", {
      url: `http://127.0.0.1:${s.port}/`,
      "json-path": "qlen:data.queue.length",
      critical: "qlen > 100",
    });
    expect(crit.result).toBe(CRITICAL);
    // The extracted value is emitted as perfdata.
    expect(perfValue(crit, `qlen_http://127.0.0.1:${s.port}/`)).toBe(150);

    const ok = await executeQuery(key, "check_http", {
      url: `http://127.0.0.1:${s.port}/`,
      "json-path": "qlen:data.queue.length",
      critical: "qlen > 1000",
    });
    expect(ok.result).toBe(OK);
  });

  it("check_http matches a string JSON value and honours float precision", async () => {
    const s = await startHttp((_req, res) => {
      res.writeHead(200, { "Content-Type": "application/json" });
      res.end(JSON.stringify({ status: "degraded", ratio: 0.25 }));
    });
    // String comparison: status != 'ok' must trip CRITICAL.
    const str = await executeQuery(key, "check_http", {
      url: `http://127.0.0.1:${s.port}/`,
      "json-path": "st:status",
      critical: "st != 'ok'",
    });
    expect(str.result).toBe(CRITICAL);

    // Float threshold: 0.25 > 0.1 (would be lost if the value were truncated to int).
    const flt = await executeQuery(key, "check_http", {
      url: `http://127.0.0.1:${s.port}/`,
      "json-path": "ratio:ratio",
      critical: "ratio > 0.1",
    });
    expect(flt.result).toBe(CRITICAL);
  });

  // Regression: a whole-number threshold compared the value as an integer, so
  // 100.5 was truncated to 100 and `qlen > 100` stayed OK; the perfdata was
  // truncated the same way.
  it("check_http keeps the fraction of a JSON decimal against an integer threshold", async () => {
    const s = await startHttp((_req, res) => {
      res.writeHead(200, { "Content-Type": "application/json" });
      res.end('{"data":{"queue":{"length":100.5}}}');
    });
    const q = await executeQuery(key, "check_http", {
      url: `http://127.0.0.1:${s.port}/`,
      "json-path": "qlen:data.queue.length",
      critical: "qlen > 100",
    });
    expect(q.result).toBe(CRITICAL);
    expect(perfValue(q, `qlen_http://127.0.0.1:${s.port}/`)).toBe(100.5);
  });

  // A path the body does not have is "no value", not 0: `qlen < 5` must not
  // fire on it, and no metric is plotted for it.
  it("check_http treats a missing JSON path as no value", async () => {
    const s = await startHttp((_req, res) => {
      res.writeHead(200, { "Content-Type": "application/json" });
      res.end('{"data":{}}');
    });
    const q = await executeQuery(key, "check_http", {
      url: `http://127.0.0.1:${s.port}/`,
      "json-path": "qlen:data.queue.length",
      warning: "qlen < 5",
      critical: "qlen > 100",
      "detail-syntax": "qlen=${qlen}",
      "top-syntax": "${list}",
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toMatch(/qlen=missing/);
    expect(perfValue(q, `qlen_http://127.0.0.1:${s.port}/`)).toBeUndefined();

    // The documented presence test lets an operator alert on it.
    const probe = await executeQuery(key, "check_http", {
      url: `http://127.0.0.1:${s.port}/`,
      "json-path": "qlen:data.queue.length",
      critical: "qlen = 'missing'",
    });
    expect(probe.result).toBe(CRITICAL);
  });

  // Regression: the integer view of a JSON value was a raw static_cast of the
  // double, which is undefined for anything past the long long range (and on
  // x86 turns 1e300 into LLONG_MIN, a negative perf value). It saturates now.
  it("check_http saturates a JSON number beyond the integer range", async () => {
    const s = await startHttp((_req, res) => {
      res.writeHead(200, { "Content-Type": "application/json" });
      res.end('{"big":1e300}');
    });
    const q = await executeQuery(key, "check_http", {
      url: `http://127.0.0.1:${s.port}/`,
      "json-path": "big:big",
      warning: "big < 0",
      critical: "big > 100",
    });
    expect(q.result).toBe(CRITICAL);
    expect(perfValue(q, `big_http://127.0.0.1:${s.port}/`)).toBeGreaterThanOrEqual(9e18);
  });

  it("check_http indexes into JSON arrays and quotes dotted keys", async () => {
    const s = await startHttp((_req, res) => {
      res.writeHead(200, { "Content-Type": "application/json" });
      res.end(JSON.stringify({ items: [{ n: "a" }, { n: "b" }], "a.b": { c: 7 } }));
    });
    const q = await executeQuery(key, "check_http", {
      url: `http://127.0.0.1:${s.port}/`,
      "json-path": "second:items.1.n",
      "detail-syntax": "v=${second}",
      "top-syntax": "${list}",
    });
    expect(messageOf(q)).toMatch(/v=b/);
  });

  // --- check_dns ------------------------------------------------------------

  it("check_dns queries a chosen server over UDP and parses the A record", async () => {
    const s = await startDnsResponder([93, 184, 216, 34]);
    const q = await executeQuery(key, "check_dns", {
      host: "example.com",
      type: "A",
      server: "127.0.0.1",
      port: String(s.port),
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toMatch(/93\.184\.216\.34/);
  });

  // Regression: `norecursion` is a boolean option passed over REST as the token
  // `norecursion=true`. It must be po::value<bool>()->implicit_value(true), not
  // po::bool_switch, which rejects a value with "option '--norecursion' does not
  // take any arguments". See docs/design/icinga-windows-parity.md §4.2.
  it("check_dns accepts norecursion=true as a valued boolean over REST", async () => {
    const s = await startDnsResponder([93, 184, 216, 34]);
    const q = await executeQuery(key, "check_dns", {
      host: "example.com",
      type: "A",
      server: "127.0.0.1",
      port: String(s.port),
      norecursion: "true",
    });
    expect(messageOf(q)).not.toMatch(/does not take any arguments/);
    expect(q.result).toBe(OK);
  });

  it("check_dns exposes the record count as records (count stays a deprecated alias)", async () => {
    // Renamed from `count`, which clashed with the generic count summary
    // keyword; the old name stays registered as a deprecated alias.
    const s = await startDnsResponder([93, 184, 216, 34]);
    const q = await executeQuery(key, "check_dns", {
      host: "example.com",
      type: "A",
      server: "127.0.0.1",
      port: String(s.port),
      critical: "records < 1",
      "top-syntax": "${list}",
      "detail-syntax": "records=${records} alias=${count}",
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toBe("records=1 alias=1");
  });

  // --- check_connections ------------------------------------------------------

  // check_connections reads /proc/net on Linux, the IP helper API on Windows
  // and the pcblist sysctls on macOS. Each platform numbers and names the TCP
  // states its own way; the check reports one set of names.
  it("check_connections reports the total bucket via connections/total_connections", async () => {
    // `count`/`total` clashed with the generic summary keywords, so the record
    // keywords are `connections`/`total_connections`; the old names remain as
    // deprecated aliases. Thresholds are pinned so live host state cannot flip
    // the result: the nscp REST connection itself guarantees at least one
    // connection exists.
    const q = await executeQuery(key, "check_connections", {
      warning: "none",
      critical: "total_connections < 1",
      "top-syntax": "${list}",
      "detail-syntax": "c=${connections} t=${total_connections} ac=${count} at=${total}",
    });
    expect(q.result).toBe(OK);
    const m = messageOf(q).match(/^c=(\d+) t=(\d+) ac=(\d+) at=(\d+)$/);
    expect(m).not.toBeNull();
    // On the default 'total' bucket the per-bucket count equals the total, and
    // each deprecated alias must render the same value as its new name.
    expect(Number(m?.[1])).toBeGreaterThan(0);
    expect(m?.[2]).toBe(m?.[1]);
    expect(m?.[3]).toBe(m?.[1]);
    expect(m?.[4]).toBe(m?.[1]);
  });

  it("check_connections names the TCP states the same on every platform", async () => {
    // The agent's own REST listener is a LISTEN socket, whatever else the host
    // is doing, so that bucket must exist and count at least one - under the
    // name LISTEN, which is state 10 on Linux, 1 on macOS and 2 on Windows.
    const q = await executeQuery(key, "check_connections", {
      filter: "protocol = 'tcp' and state = 'LISTEN'",
      warning: "none",
      critical: "connections < 1",
      "top-syntax": "${list}",
      "detail-syntax": "${protocol}/${state}=${connections}",
    });
    expect(q.result).toBe(OK);
    const m = messageOf(q).match(/^tcp\/LISTEN=(\d+)$/);
    expect(m).not.toBeNull();
    expect(Number(m?.[1])).toBeGreaterThan(0);
  });

  itOnDarwin("check_connections agrees with netstat on macOS", async () => {
    // The macOS reader walks the kernel's pcblist_n export, whose layout is in
    // Apple's private headers: the two offsets it reads are spelled out in the
    // code rather than taken from the SDK. netstat reads the same export with
    // Apple's own structures, so it is the reference - if a macOS release
    // moves a field, or the reader goes back to a list that leaves out the
    // userspace network stack's connections, the two stop agreeing here.
    //
    // Sockets come and go between the two reads, so netstat is sampled before
    // and after the check and each count has to land between the two samples;
    // a busy moment gets another try.
    interface Counts {
      tcp4: number;
      tcp6: number;
      udp4: number;
      udp6: number;
      listen: number;
      established: number;
      // Every TCP state as the tool spelled it, for the failure message.
      states: Record<string, number>;
    }
    const netstat = (): Counts => {
      const c: Counts = { tcp4: 0, tcp6: 0, udp4: 0, udp6: 0, listen: 0, established: 0, states: {} };
      for (const proto of ["tcp", "udp"] as const) {
        const out = execFileSync("netstat", ["-an", "-p", proto], { encoding: "utf8" });
        for (const line of out.split("\n")) {
          // "tcp4", "tcp6" or "tcp46": the last is a dual-stack socket, which
          // the check counts as IPv6.
          const m = line.match(/^(tcp|udp)(4|6|46)\s/);
          if (!m) continue;
          const key = `${m[1]}${m[2] === "4" ? "4" : "6"}` as "tcp4" | "tcp6" | "udp4" | "udp6";
          c[key]++;
          if (m[1] !== "tcp") continue;
          const state = line.trim().split(/\s+/).pop() ?? "";
          c.states[state] = (c.states[state] ?? 0) + 1;
          if (state === "LISTEN") c.listen++;
          if (state === "ESTABLISHED") c.established++;
        }
      }
      return c;
    };
    const agent = async (): Promise<Counts> => {
      const q = await executeQuery(key, "check_connections", {
        filter: "none",
        warning: "none",
        critical: "none",
        "top-syntax": "${list}",
        "detail-syntax": "${protocol}/${state}=${connections}",
      });
      expect(q.result).toBe(OK);
      const rows = new Map<string, number>();
      for (const part of messageOf(q).split(", ")) {
        const m = part.match(/^(\S+)=(\d+)$/);
        if (m) rows.set(m[1], Number(m[2]));
      }
      expect(rows.has("tcp/all")).toBe(true);
      const states: Record<string, number> = {};
      for (const [name, n] of rows) {
        if (name.startsWith("tcp/") && name !== "tcp/all") states[name.slice(4)] = n;
      }
      return {
        states,
        tcp4: rows.get("tcp/all") ?? 0,
        tcp6: rows.get("tcp6/all") ?? 0,
        udp4: rows.get("udp/all") ?? 0,
        udp6: rows.get("udp6/all") ?? 0,
        listen: rows.get("tcp/LISTEN") ?? 0,
        established: rows.get("tcp/ESTABLISHED") ?? 0,
      };
    };

    // Hold some connections of our own open, so there is a known floor under
    // the counts: eight loopback connections are sixteen ESTABLISHED sockets
    // (both ends are on this host) and one more listener.
    const held = 8;
    const server = net.createServer((socket) => socket.on("error", () => undefined));
    await new Promise<void>((resolve) => server.listen(0, "127.0.0.1", () => resolve()));
    const port = (server.address() as AddressInfo).port;
    const clients: net.Socket[] = [];
    try {
      for (let i = 0; i < held; i++) {
        clients.push(
          await new Promise<net.Socket>((resolve, reject) => {
            const socket = net.connect(port, "127.0.0.1", () => resolve(socket));
            socket.on("error", reject);
          }),
        );
      }

      // No tolerance downwards: a count has to lie between the two netstat
      // samples, so when the table did not change between them it cannot be
      // below netstat. One connection the reader cannot see is then enough to
      // fail. A round in
      // which sockets came and went is tried again after a pause.
      const keys: Exclude<keyof Counts, "states">[] = ["tcp4", "tcp6", "udp4", "udp6", "listen", "established"];
      let report = "";
      for (let attempt = 0; attempt < 8; attempt++) {
        if (attempt > 0) await new Promise((resolve) => setTimeout(resolve, 300 * attempt));
        const before = netstat();
        const seen = await agent();
        const after = netstat();
        // netstat was understood, and both see the sockets held above.
        expect(before.established).toBeGreaterThanOrEqual(2 * held);
        expect(before.listen).toBeGreaterThanOrEqual(2);
        expect(seen.established).toBeGreaterThanOrEqual(2 * held);
        // The request that runs the check is itself a loopback connection:
        // two sockets the check sees while it runs, which are in the netstat
        // samples only if the connection outlives the request. So those two
        // buckets may be up to two above netstat. Never below: a connection
        // the reader cannot see still fails.
        const own = (k: string) => (k === "tcp4" || k === "established" ? 2 : 0);
        const off = keys.filter((k) => seen[k] < Math.min(before[k], after[k]) || seen[k] > Math.max(before[k], after[k]) + own(k));
        if (off.length === 0) return;
        report =
          off.map((k) => `${k}: check_connections=${seen[k]} netstat=${before[k]}..${after[k]}`).join("; ") +
          `; states by check_connections: ${JSON.stringify(seen.states)}; by netstat: ${JSON.stringify(after.states)}`;
      }
      throw new Error(`check_connections disagrees with netstat: ${report}`);
    } finally {
      for (const socket of clients) socket.destroy();
      await new Promise<void>((resolve) => server.close(() => resolve()));
    }
  });

  it("check_connections with a filter that matches nothing reports no data", async () => {
    // The empty state is 'ignored' here, so the verdict comes from the default
    // thresholds being force-evaluated with no bucket bound (#1499 shape):
    // they cannot resolve, which surfaces as UNKNOWN rather than a silent OK.
    // Pinning the empty state gives the caller the quiet result.
    const args = { filter: "protocol = 'nosuchprotocol-1499'" };
    const q = await executeQuery(key, "check_connections", args);
    expect(q.result).toBe(UNKNOWN);
    expect(messageOf(q)).toMatch(/No connection data/i);
    const relaxed = await executeQuery(key, "check_connections", { ...args, "empty-state": "ok" });
    expect(relaxed.result).toBe(OK);
  });

  // --- check_ntp_offset -----------------------------------------------------

  it("check_ntp_offset reports the server's advertised root delay and dispersion", async () => {
    // These come straight out of the packet header, so they are available from
    // a single sample and say what the server claims about its own accuracy.
    const s = await startNtpResponder({ rootDelayMs: 12, rootDispersionMs: 34 });
    const q = await executeQuery(key, "check_ntp_offset", {
      server: "127.0.0.1",
      port: String(s.port),
      "top-syntax": "${list}",
      "detail-syntax": "delay=${root_delay} disp=${root_dispersion}",
    });
    expect(q.result).toBe(OK);
    // The wire format is 16.16 fixed point, so the millisecond value is
    // truncated on the way back out.
    expect(messageOf(q)).toBe("delay=11 disp=33");
  });

  it("check_ntp_offset reports jitter as unmeasured with a single sample", async () => {
    const s = await startNtpResponder();
    const q = await executeQuery(key, "check_ntp_offset", {
      server: "127.0.0.1",
      port: String(s.port),
      "top-syntax": "${list}",
      "detail-syntax": "samples=${samples} jitter=${jitter}",
    });
    expect(q.result).toBe(OK);
    // One sample is the default, and jitter needs two to mean anything: the
    // optional number renders its no-value string, and no jitter perfdata is
    // emitted (a sentinel would poison the series).
    expect(messageOf(q)).toBe("samples=1 jitter=unknown");
    expect(perfOf(q)["127.0.0.1_jitter"]).toBeUndefined();
  });

  it("check_ntp_offset jitter = 'unknown' is the presence test", async () => {
    const s = await startNtpResponder();
    // Unmeasured: the string comparison fires...
    const unmeasured = await executeQuery(key, "check_ntp_offset", {
      server: "127.0.0.1",
      port: String(s.port),
      warning: "none",
      critical: "jitter = 'unknown'",
    });
    expect(unmeasured.result).toBe(CRITICAL);
    // ...and numeric thresholds cannot: jitter >= 0 matches every measured
    // value but must not match "unknown" (this used to be the -1 trap).
    const numeric = await executeQuery(key, "check_ntp_offset", {
      server: "127.0.0.1",
      port: String(s.port),
      warning: "jitter >= 0",
      critical: "none",
    });
    expect(numeric.result).toBe(OK);
    // With samples the same expressions flip: measured jitter is a number.
    const measured = await executeQuery(key, "check_ntp_offset", {
      server: "127.0.0.1",
      port: String(s.port),
      samples: "5",
      warning: "jitter >= 0",
      critical: "jitter = 'unknown'",
    });
    expect(measured.result).toBe(WARNING);
  });

  it("check_ntp_offset measures jitter across samples", async () => {
    // The server alternates its served time by +/-100ms, so successive offsets
    // differ by ~200ms regardless of how fast loopback is.
    const s = await startNtpResponder({ skewSequenceMs: [100, -100] });
    const q = await executeQuery(key, "check_ntp_offset", {
      server: "127.0.0.1",
      port: String(s.port),
      samples: "6",
      // The swing also moves the offset past its default threshold; this test
      // is about the jitter measurement, so neutralise those.
      warning: "none",
      critical: "none",
      "top-syntax": "${list}",
      "detail-syntax": "samples=${samples} jitter=${jitter}",
    });
    const m = messageOf(q).match(/samples=(\d+) jitter=(\d+)/);
    expect(m).not.toBeNull();
    expect(Number(m?.[1])).toBe(6);
    // ~200ms of swing, allowing for loopback scheduling noise.
    expect(Number(m?.[2])).toBeGreaterThan(150);
    expect(Number(m?.[2])).toBeLessThan(250);
  });

  it("check_ntp_offset separates a steady offset from jitter", async () => {
    // A clock that is consistently 5s wrong is inaccurate but perfectly
    // stable: the offset must be large and the jitter near zero, so the two
    // conditions can be alerted on independently.
    const s = await startNtpResponder({ skewSequenceMs: [5000] });
    const q = await executeQuery(key, "check_ntp_offset", {
      server: "127.0.0.1",
      port: String(s.port),
      samples: "5",
      warning: "none",
      critical: "none",
      "top-syntax": "${list}",
      "detail-syntax": "offset=${offset} jitter=${jitter}",
    });
    const m = messageOf(q).match(/offset=(\d+) jitter=(\d+)/);
    expect(m).not.toBeNull();
    expect(Number(m?.[1])).toBeGreaterThan(4000);
    expect(Number(m?.[2])).toBeLessThan(50);
  });

  it("check_ntp_offset alerts on jitter alone", async () => {
    const s = await startNtpResponder({ skewSequenceMs: [80, -80] });
    const q = await executeQuery(key, "check_ntp_offset", {
      server: "127.0.0.1",
      port: String(s.port),
      samples: "6",
      warning: "none",
      critical: "jitter > 50",
      "top-syntax": "${list}",
      "detail-syntax": "jitter=${jitter}",
    });
    expect(q.result).toBe(CRITICAL);
  });

  it("check_ntp_offset stops sampling at the first failure", async () => {
    // Nothing is listening: a burst must still cost a single timeout, not one
    // per sample, so a dead server does not multiply the check's runtime.
    const port = await closedPort();
    const started = Date.now();
    const q = await executeQuery(key, "check_ntp_offset", {
      server: "127.0.0.1",
      port: String(port),
      samples: "5",
      timeout: "700",
    });
    const elapsed = Date.now() - started;
    expect(q.result).toBe(CRITICAL);
    // One timeout (~700ms), not five (~3500ms).
    expect(elapsed).toBeLessThan(2000);
  });

  // --- address-family (ipv4 / ipv6) -----------------------------------------
  //
  // Each case binds the target to ONE loopback family and then asks the check
  // for that family and the other one. A check that ignored the flag would pass
  // both halves (the resolver would just pick the family that works), so the
  // negative half is what actually proves the transport changed.

  it("check_tcp address-family=ipv6 connects over IPv6", async () => {
    const s = await startTcpGreeter("220 service ready\r\n", "::1");
    const ok = await executeQuery(key, "check_tcp", {
      host: "localhost",
      port: String(s.port),
      "address-family": "ipv6",
      expect: "220",
    });
    expect(ok.result).toBe(OK);

    // Same name and port over IPv4: nothing is listening there.
    const bad = await executeQuery(key, "check_tcp", {
      host: "localhost",
      port: String(s.port),
      "address-family": "ipv4",
    });
    expect(bad.result).toBe(CRITICAL);
  });

  it("check_tcp address-family=ipv4 connects over IPv4", async () => {
    const s = await startTcpGreeter("220 service ready\r\n", "127.0.0.1");
    const ok = await executeQuery(key, "check_tcp", {
      host: "localhost",
      port: String(s.port),
      "address-family": "ipv4",
      expect: "220",
    });
    expect(ok.result).toBe(OK);

    const bad = await executeQuery(key, "check_tcp", {
      host: "localhost",
      port: String(s.port),
      "address-family": "ipv6",
    });
    expect(bad.result).toBe(CRITICAL);
  });

  it("check_tcp accepts the short address-family aliases", async () => {
    const s = await startTcpGreeter("220 service ready\r\n", "::1");
    for (const alias of ["6", "v6", "inet6", "IPv6"]) {
      const q = await executeQuery(key, "check_tcp", {
        host: "localhost",
        port: String(s.port),
        "address-family": alias,
        expect: "220",
      });
      expect(q.result).toBe(OK);
    }
  });

  it("check_tcp rejects an unknown address-family", async () => {
    const s = await startTcpGreeter("220 service ready\r\n");
    const q = await executeQuery(key, "check_tcp", {
      host: "127.0.0.1",
      port: String(s.port),
      "address-family": "ipv64",
    });
    expect(messageOf(q)).toMatch(/Invalid address-family: ipv64/);
  });

  it("check_ping rejects a size/count combination that would flood the target", async () => {
    // size= is caller-controlled up to 64KB and count= is unbounded, so the
    // product decides how many bytes the agent throws at an arbitrary host.
    // The guard runs before any socket is opened, so this case does not need
    // the raw-socket privileges check_ping normally requires.
    const q = await executeQuery(key, "check_ping", {
      host: "127.0.0.1",
      size: "65507",
      count: "5000",
    });
    expect(messageOf(q)).toMatch(/Refusing to send/);
    expect(messageOf(q)).toMatch(/limit is/);
  });

  it("check_ping still accepts an ordinary size and count", async () => {
    // The guard bounds bytes, not count: the same count that is refused with a
    // 64KB payload above must pass with the default ~22 byte one, so existing
    // high-count checks are unaffected.
    //
    // No host is given on purpose. The volume guard runs before the host list
    // is examined, so "No host specified" means execution got past it - and
    // this stays a check that opens no socket, like its sibling above. Actually
    // pinging would need raw-socket privileges, and 5000 sequential pings (each
    // one waiting out its own timeout when loopback ICMP is not answered, as on
    // Windows) take far longer than the suite's timeout, blocking every test
    // that follows on the shared nscp instance.
    const q = await executeQuery(key, "check_ping", {
      count: "5000",
    });
    expect(messageOf(q)).not.toMatch(/Refusing to send/);
    expect(messageOf(q)).toMatch(/No host specified/);
  });

  it("check_ping refuses a count that sends nothing", async () => {
    // count=0 used to skip the send loop entirely and report the host as
    // healthy: nothing sent, "Packet loss = 0%", OK. Like the cases above, the
    // guard runs before any socket is opened.
    for (const count of ["0", "-3"]) {
      const q = await executeQuery(key, "check_ping", {
        host: "127.0.0.1",
        count,
      });
      expect(q.result).toBe(UNKNOWN);
      expect(messageOf(q)).toMatch(
        new RegExp(`Invalid count: ${count} \\(expected 1 or more\\)`),
      );
    }
  });

  // --- real network, real trust store ---------------------------------------
  // Everything else in this file talks to a listener on loopback, and every TLS
  // case passes `verify: none` or an explicit `ca=`. That is deliberate - the
  // suite stays hermetic - but it means one thing is never exercised: the
  // *default* CA bundle, `${ca-path}`, which CheckNet::loadModuleEx resolves
  // once at load and hands to check_http whenever the caller does not override
  // it. ${ca-path} is a single hardcoded path (service/path_manager.cpp) and it
  // is the Debian/Ubuntu one on every non-Windows platform, so on RHEL-family -
  // where the bundle is /etc/pki/tls/certs/ca-bundle.crt - it names a file that
  // does not exist.
  //
  // That is not only a public-internet problem: make_context loads the CA
  // whenever `ca` is non-empty, before verify mode is considered, so
  // --- web/application server status pages ----------------------------------

  const APACHE_AUTO = [
    "localhost",
    "ServerVersion: Apache/2.4.58 (Unix)",
    "Total Accesses: 8341",
    "Total kBytes: 91674",
    "Uptime: 7254",
    "ReqPerSec: 1.14985",
    "BytesPerSec: 12940.7",
    "BusyWorkers: 3",
    "IdleWorkers: 47",
    "Scoreboard: __W_K_____W.....",
    "",
  ].join("\n");

  const NGINX_STUB = [
    "Active connections: 291 ",
    "server accepts handled requests",
    " 16630948 16630946 31070465 ",
    "Reading: 6 Writing: 179 Waiting: 106 ",
    "",
  ].join("\n");

  const PHPFPM_STATUS = [
    "pool:                 www",
    "process manager:      dynamic",
    "accepted conn:        4211",
    "listen queue:         0",
    "max listen queue:     11",
    "listen queue len:     511",
    "idle processes:       7",
    "active processes:     3",
    "total processes:      10",
    "max active processes: 9",
    "max children reached: 0",
    "slow requests:        5",
    "",
  ].join("\n");

  const TOMCAT_XML =
    `<?xml version="1.0" encoding="utf-8"?><status>` +
    `<jvm><memory free='1734127416' total='2147483648' max='4294967296'/></jvm>` +
    `<connector name='"http-nio-8080"'><threadInfo maxThreads="200" currentThreadCount="25" currentThreadsBusy="4"/>` +
    `<requestInfo maxTime="1230" processingTime="55211" requestCount="104211" errorCount="17" bytesReceived="0" bytesSent="1048576000"/></connector>` +
    `<connector name='"ajp-nio-8009"'><threadInfo maxThreads="100" currentThreadCount="0" currentThreadsBusy="0"/>` +
    `<requestInfo maxTime="0" processingTime="0" requestCount="0" errorCount="0" bytesReceived="0" bytesSent="0"/></connector></status>`;

  it("check_apache_status parses the ?auto page (appending ?auto itself)", async () => {
    // The handler only answers the machine-readable format when ?auto is
    // present, so an OK here proves the check appended it to the bare URL.
    const s = await startHttp((req, res) => {
      res.end(req.url?.includes("auto") ? APACHE_AUTO : "<html>Apache Status</html>");
    });
    const q = await executeQuery(key, "check_apache_status", {
      url: `http://127.0.0.1:${s.port}/server-status`,
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toMatch(/3 busy and 47 idle workers/);
    expect(messageOf(q)).toMatch(/1\.14985 req\/s/);
    expect(perfValue(q, "127.0.0.1_busy_workers")).toBe(3);
  });

  it("check_apache_status applies worker thresholds", async () => {
    const s = await startHttp((_req, res) => res.end(APACHE_AUTO));
    const q = await executeQuery(key, "check_apache_status", {
      url: `http://127.0.0.1:${s.port}/server-status`,
      warning: "idle_workers < 50",
    });
    expect(q.result).toBe(WARNING);
  });

  it("check_apache_status is UNKNOWN with parse_error and no perfdata for a non-status body", async () => {
    const s = await startHttp((_req, res) => res.end("<html>not a status page</html>"));
    const q = await executeQuery(key, "check_apache_status", {
      url: `http://127.0.0.1:${s.port}/server-status`,
    });
    expect(q.result).toBe(UNKNOWN);
    expect(messageOf(q)).toBe(`http://127.0.0.1:${s.port}/server-status: parse_error`);
    expect(Object.keys(perfOf(q))).toEqual([]);
  });

  it("check_nginx_status parses stub_status", async () => {
    const s = await startHttp((_req, res) => res.end(NGINX_STUB));
    const q = await executeQuery(key, "check_nginx_status", {
      url: `http://127.0.0.1:${s.port}/nginx_status`,
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toMatch(/291 active \(6 reading, 179 writing, 106 waiting\)/);
    expect(perfValue(q, "127.0.0.1_active")).toBe(291);
  });

  it("check_nginx_status alerts on dropped connections via the derived keyword", async () => {
    // accepts=16630948, handled=16630946 -> dropped=2.
    const s = await startHttp((_req, res) => res.end(NGINX_STUB));
    const q = await executeQuery(key, "check_nginx_status", {
      url: `http://127.0.0.1:${s.port}/nginx_status`,
      warning: "dropped > 0",
    });
    expect(q.result).toBe(WARNING);
  });

  it("check_nginx_status is UNKNOWN without perfdata when the endpoint is unreachable", async () => {
    // No data is UNKNOWN, not a record of zeros: a zero `active` would graph
    // as a drop and trip any "below" threshold.
    const port = await closedPort();
    const q = await executeQuery(key, "check_nginx_status", {
      url: `http://127.0.0.1:${port}/nginx_status`,
    });
    expect(q.result).toBe(UNKNOWN);
    expect(messageOf(q)).toMatch(new RegExp(`^http://127\\.0\\.0\\.1:${port}/nginx_status: error`));
    expect(Object.keys(perfOf(q))).toEqual([]);
  });

  it("check_phpfpm_status is UNKNOWN without perfdata on an HTTP error", async () => {
    const s = await startHttp((_req, res) => {
      res.statusCode = 404;
      res.end("not found");
    });
    const q = await executeQuery(key, "check_phpfpm_status", {
      url: `http://127.0.0.1:${s.port}/status`,
      // A "below" threshold that a stand-in 0 would have tripped.
      warning: "idle_processes < 5",
    });
    expect(q.result).toBe(UNKNOWN);
    expect(messageOf(q)).toBe(`http://127.0.0.1:${s.port}/status: http_404`);
    expect(Object.keys(perfOf(q))).toEqual([]);
  });

  it("check_phpfpm_status parses the FPM status page", async () => {
    const s = await startHttp((_req, res) => res.end(PHPFPM_STATUS));
    const q = await executeQuery(key, "check_phpfpm_status", {
      url: `http://127.0.0.1:${s.port}/status`,
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toMatch(/pool www: 3 active, 7 idle, 0 queued/);
    expect(perfValue(q, "www_active_processes")).toBe(3);
  });

  it("check_phpfpm_status applies thresholds on saturation counters", async () => {
    const s = await startHttp((_req, res) => res.end(PHPFPM_STATUS));
    const q = await executeQuery(key, "check_phpfpm_status", {
      url: `http://127.0.0.1:${s.port}/status`,
      critical: "slow_requests > 4",
    });
    expect(q.result).toBe(CRITICAL);
  });

  it("check_tomcat_status parses the manager XML with Basic auth (appending XML=true itself)", async () => {
    const s = await startHttp((req, res) => {
      const auth = "Basic " + Buffer.from("tomcat:s3cret").toString("base64");
      if (req.headers.authorization !== auth) {
        res.statusCode = 401;
        res.end("unauthorized");
        return;
      }
      res.end(req.url?.includes("XML=true") ? TOMCAT_XML : "<html/>");
    });
    const q = await executeQuery(key, "check_tomcat_status", {
      url: `http://127.0.0.1:${s.port}/manager/status`,
      username: "tomcat",
      password: "s3cret",
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toMatch(/http-nio-8080 ok: 4\/200 threads busy/);
    expect(messageOf(q)).toMatch(/ajp-nio-8009 ok: 0\/100 threads busy/);
    expect(perfValue(q, "http-nio-8080_threads_busy")).toBe(4);
  });

  it("check_tomcat_status is UNKNOWN without perfdata without credentials", async () => {
    const s = await startHttp((_req, res) => {
      res.statusCode = 401;
      res.end("unauthorized");
    });
    const q = await executeQuery(key, "check_tomcat_status", {
      url: `http://127.0.0.1:${s.port}/manager/status`,
    });
    expect(q.result).toBe(UNKNOWN);
    expect(messageOf(q)).toBe(`http://127.0.0.1:${s.port}/manager/status: http_401`);
    expect(Object.keys(perfOf(q))).toEqual([]);
  });

  it("check_tomcat_status applies per-connector thresholds", async () => {
    const s = await startHttp((req, res) => res.end(req.url?.includes("XML=true") ? TOMCAT_XML : "<html/>"));
    const q = await executeQuery(key, "check_tomcat_status", {
      url: `http://127.0.0.1:${s.port}/manager/status`,
      warning: "error_count > 10",
    });
    expect(q.result).toBe(WARNING);
  });

  it("check_tomcat_status reports parse_error for XML without connectors", async () => {
    // A truncated/partial manager response can parse as XML yet carry zero
    // <connector> elements; that must not be reported as "OK: 0/0 threads".
    const jvmOnly = `<?xml version="1.0" encoding="utf-8"?><status><jvm><memory free='1' total='2' max='3'/></jvm></status>`;
    const s = await startHttp((_req, res) => res.end(jvmOnly));
    const q = await executeQuery(key, "check_tomcat_status", {
      url: `http://127.0.0.1:${s.port}/manager/status`,
    });
    expect(q.result).toBe(UNKNOWN);
    expect(messageOf(q)).toMatch(/parse_error: no <connector> elements/);
    expect(Object.keys(perfOf(q))).toEqual([]);
  });

  // A scripted Jolokia agent: answers each read of a bulk POST from a table of
  // MBean values, in request order, the way the real agent does, and keeps
  // the last request so a test can assert what the check asked for.
  const JOLOKIA_MBEANS: Record<string, unknown> = {
    "java.lang:type=Memory": {
      HeapMemoryUsage: { init: 268435456, committed: 536870912, max: 1073741824, used: 268435456 },
      NonHeapMemoryUsage: { init: 7667712, committed: 62914560, max: -1, used: 58720256 },
    },
    "java.lang:type=Threading": { ThreadCount: 42, DaemonThreadCount: 30, PeakThreadCount: 45 },
    "java.lang:type=Runtime": {
      Uptime: 3723000,
      VmName: "OpenJDK 64-Bit Server VM",
      VmVendor: "Eclipse Adoptium",
      VmVersion: "21.0.5+11-LTS",
      SpecVersion: "21",
    },
    "java.lang:type=ClassLoading": { LoadedClassCount: 8123 },
    "java.lang:type=GarbageCollector,name=*": {
      "java.lang:name=G1 Young Generation,type=GarbageCollector": {
        CollectionCount: 17,
        CollectionTime: 120,
      },
      "java.lang:name=G1 Old Generation,type=GarbageCollector": {
        CollectionCount: 1,
        CollectionTime: 80,
      },
    },
    "Catalina:type=Manager,host=localhost,context=/app": { activeSessions: 118 },
    "java.lang:type=OperatingSystem": { ProcessCpuLoad: 0.73, Name: "Linux" },
  };

  function startJolokia(missing: string[] = []): Promise<Listener & { lastRequest: () => unknown[] | undefined }> {
    let last: unknown[] | undefined;
    return startHttp((req, res) => {
      if (req.method !== "POST") {
        res.statusCode = 405;
        res.end("{}");
        return;
      }
      let body = "";
      req.on("data", (c) => (body += c));
      req.on("end", () => {
        const reads = JSON.parse(body) as { mbean: string; attribute: string | string[] }[];
        last = reads;
        const answers = reads.map((r) => {
          const bean = missing.includes(r.mbean)
            ? undefined
            : (JOLOKIA_MBEANS[r.mbean] as Record<string, unknown> | undefined);
          if (!bean) {
            return {
              request: r,
              error_type: "javax.management.InstanceNotFoundException",
              error: `javax.management.InstanceNotFoundException : ${r.mbean}`,
              status: 404,
            };
          }
          const value =
            Array.isArray(r.attribute) || r.mbean.includes("*") ? bean : bean[r.attribute];
          return { request: r, value, status: 200, timestamp: 1732450000 };
        });
        res.setHeader("Content-Type", "application/json");
        res.end(JSON.stringify(answers));
      });
    }).then((l) => ({ ...l, lastRequest: () => last }));
  }

  it("check_jvm reads heap, threads and GC from a Jolokia bulk POST", async () => {
    const s = await startJolokia();
    const q = await executeQuery(key, "check_jvm", { url: `http://127.0.0.1:${s.port}/jolokia/` });
    expect(q.result).toBe(OK);
    // 256 MiB of a 1 GiB maximum heap.
    expect(messageOf(q)).toMatch(
      /ok: heap 256MB of 1GB \(25(\.0+)?%\), 42 threads, 18 collections/,
    );
    expect(perfValue(q, "127.0.0.1_heap_used")).toBe(268435456);
    expect(perfValue(q, "127.0.0.1_threads")).toBe(42);
    expect(perfValue(q, "127.0.0.1_gc_count")).toBe(18);
    expect(perfValue(q, "127.0.0.1_gc_time")).toBe(200);
    const mbeans = (s.lastRequest() ?? []).map((r) => (r as { mbean: string }).mbean);
    expect(mbeans).toContain("java.lang:type=Memory");
    expect(mbeans).toContain("java.lang:type=GarbageCollector,name=*");
  });

  it("check_jvm applies heap thresholds, including the percent shorthand", async () => {
    const s = await startJolokia();
    const url = `http://127.0.0.1:${s.port}/jolokia/`;
    expect((await executeQuery(key, "check_jvm", { url, warning: "heap_usage > 20" })).result).toBe(
      WARNING,
    );
    expect(
      (await executeQuery(key, "check_jvm", { url, critical: "heap_used > 200M" })).result,
    ).toBe(CRITICAL);
    expect((await executeQuery(key, "check_jvm", { url, warning: "uptime < 2h" })).result).toBe(
      WARNING,
    );
    expect((await executeQuery(key, "check_jvm", { url, w: "20", c: "30" })).result).toBe(WARNING);
  });

  it("check_jvm exposes an MBean attribute as a keyword (escaped / in the name)", async () => {
    const s = await startJolokia();
    const q = await executeQuery(key, "check_jvm", {
      url: `http://127.0.0.1:${s.port}/jolokia/`,
      attribute: "sessions=Catalina:type=Manager,host=localhost,context=!/app/activeSessions",
      warning: "sessions > 100",
    });
    expect(q.result).toBe(WARNING);
    expect(perfValue(q, "127.0.0.1_sessions")).toBe(118);
    const custom = (s.lastRequest() ?? []).find((r) =>
      (r as { mbean: string }).mbean.startsWith("Catalina:"),
    ) as { mbean: string; attribute: string } | undefined;
    expect(custom).toEqual(
      expect.objectContaining({
        mbean: "Catalina:type=Manager,host=localhost,context=/app",
        attribute: "activeSessions",
      }),
    );
  });

  it("check_jvm keeps the decimals of an attribute in thresholds and perfdata", async () => {
    const s = await startJolokia();
    const q = await executeQuery(key, "check_jvm", {
      url: `http://127.0.0.1:${s.port}/jolokia/`,
      attribute: "cpu=java.lang:type=OperatingSystem/ProcessCpuLoad",
      warning: "cpu > 0.5",
    });
    // Truncated to an integer, 0.73 would be 0 and not exceed 0.5.
    expect(q.result).toBe(WARNING);
    expect(perfValue(q, "127.0.0.1_cpu")).toBeCloseTo(0.73, 3);
  });

  it("check_jvm does not read an unread attribute as 0", async () => {
    const s = await startJolokia();
    const q = await executeQuery(key, "check_jvm", {
      url: `http://127.0.0.1:${s.port}/jolokia/`,
      attribute: "hits=com.example:type=Gone/Hits",
      warning: "hits < 1",
      critical: "none",
      "detail-syntax": "hits=${hits}",
    });
    // A stand-in 0 would satisfy `hits < 1`; an unread value satisfies nothing.
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toMatch(/hits=unread/);
    expect(Object.keys(perfOf(q))).not.toContain("127.0.0.1_hits");
  });

  it("check_jvm accepts an alias that starts with a filter word", async () => {
    // `notice` used to parse as `not ice`; it is an ordinary keyword now.
    const s = await startJolokia();
    const q = await executeQuery(key, "check_jvm", {
      url: `http://127.0.0.1:${s.port}/jolokia/`,
      attribute: "notice=java.lang:type=OperatingSystem/ProcessCpuLoad",
      warning: "notice > 0.5",
    });
    expect(q.result).toBe(WARNING);
    expect(perfValue(q, "127.0.0.1_notice")).toBeCloseTo(0.73, 3);
  });

  it("check_jvm compares a string attribute as text", async () => {
    const s = await startJolokia();
    const url = `http://127.0.0.1:${s.port}/jolokia/`;
    const attribute = "os=java.lang:type=OperatingSystem/Name";
    expect((await executeQuery(key, "check_jvm", { url, attribute, warning: "os = 'Linux'" })).result).toBe(WARNING);
    // Not a number: no numeric comparison holds, in either direction.
    expect((await executeQuery(key, "check_jvm", { url, attribute, warning: "os > 0 or os <= 0" })).result).toBe(OK);
  });

  it("check_jvm is UNKNOWN with no perfdata when a platform read fails", async () => {
    // Without Threading the record would carry threads=0 and gc_count would
    // still graph; neither may happen on a read that did not return data.
    const s = await startJolokia(["java.lang:type=Threading"]);
    const q = await executeQuery(key, "check_jvm", {
      url: `http://127.0.0.1:${s.port}/jolokia/`,
      warning: "threads < 5",
    });
    expect(q.result).toBe(UNKNOWN);
    expect(messageOf(q)).toMatch(/error: java\.lang:type=Threading: javax\.management\.InstanceNotFoundException/);
    expect(Object.keys(perfOf(q))).toEqual([]);
  });

  it("check_jvm goes CRITICAL naming the MBean Jolokia could not read", async () => {
    const s = await startJolokia();
    const q = await executeQuery(key, "check_jvm", {
      url: `http://127.0.0.1:${s.port}/jolokia/`,
      attribute: "x=com.example:type=Missing/Value",
    });
    expect(q.result).toBe(CRITICAL);
    expect(messageOf(q)).toMatch(
      /error: x: com\.example:type=Missing: javax\.management\.InstanceNotFoundException/,
    );
    // The platform values were read, so they are still reported and graphed.
    expect(perfValue(q, "127.0.0.1_threads")).toBe(42);
  });

  it("check_jvm is UNKNOWN with no perfdata when the agent cannot be reached", async () => {
    const port = await closedPort();
    const url = `http://127.0.0.1:${port}/jolokia/`;
    // Also with a custom critical: there is no JVM state to judge at all.
    const variants: Record<string, string>[] = [{}, { critical: "result != 'ok' or heap_usage > 50" }];
    for (const extra of variants) {
      const q = await executeQuery(key, "check_jvm", { url, ...extra });
      expect(q.result).toBe(UNKNOWN);
      expect(messageOf(q)).toMatch(/error: Failed to connect/);
      expect(Object.keys(perfOf(q))).toEqual([]);
    }
  });

  it("check_jvm is UNKNOWN for a URL it cannot parse", async () => {
    const q = await executeQuery(key, "check_jvm", { url: "http://127.0.0.1:8o80/jolokia/" });
    expect(q.result).toBe(UNKNOWN);
    expect(messageOf(q)).toMatch(/invalid_url/);
  });

  it("check_jvm is UNKNOWN with no perfdata when the server answers with an HTTP error", async () => {
    // Reachable but refusing: no JVM values were read, so there is nothing to
    // judge or graph - not even with a "below" threshold a 0 would meet.
    const s = await startHttp((_req, res) => {
      res.statusCode = 401;
      res.end("unauthorized");
    });
    const q = await executeQuery(key, "check_jvm", {
      url: `http://127.0.0.1:${s.port}/jolokia/`,
      warning: "threads < 5",
    });
    expect(q.result).toBe(UNKNOWN);
    expect(messageOf(q)).toMatch(/http_401/);
    expect(Object.keys(perfOf(q))).toEqual([]);
  });

  it("check_jvm reports parse_error when the endpoint is not Jolokia", async () => {
    const s = await startHttp((_req, res) => res.end("<html>Welcome to Tomcat</html>"));
    const q = await executeQuery(key, "check_jvm", { url: `http://127.0.0.1:${s.port}/jolokia/` });
    expect(q.result).toBe(UNKNOWN);
    expect(messageOf(q)).toMatch(/parse_error/);
    expect(Object.keys(perfOf(q))).toEqual([]);
  });

  it("check_jvm surfaces a top-level Jolokia error answered with HTTP 200", async () => {
    // Jolokia's access policy answers a denied request with 200 and an error
    // object rather than an HTTP error code.
    const s = await startHttp((_req, res) =>
      res.end(
        JSON.stringify({
          error_type: "java.lang.Exception",
          error: "java.lang.Exception : Origin http://x is not allowed",
          status: 403,
        }),
      ),
    );
    const q = await executeQuery(key, "check_jvm", { url: `http://127.0.0.1:${s.port}/jolokia/` });
    expect(q.result).toBe(UNKNOWN);
    expect(messageOf(q)).toMatch(/error: java\.lang\.Exception : Origin http:\/\/x is not allowed/);
    expect(Object.keys(perfOf(q))).toEqual([]);
  });

  it("check_jvm rejects a malformed or clashing attribute alias", async () => {
    const url = "http://127.0.0.1:1/jolokia/";
    let q = await executeQuery(key, "check_jvm", {
      url,
      attribute: "java.lang:type=Memory/HeapMemoryUsage",
    });
    expect(q.result).toBe(UNKNOWN);
    expect(messageOf(q)).toMatch(/Invalid attribute/);
    q = await executeQuery(key, "check_jvm", {
      url,
      attribute: "threads=java.lang:type=Threading/ThreadCount",
    });
    expect(q.result).toBe(UNKNOWN);
    expect(messageOf(q)).toMatch(/already a keyword/);
    // A generic summary name - including `lines`, which a hand-kept list once
    // missed - would resolve to the summary in top-syntax.
    for (const alias of ["count", "lines", "status"]) {
      q = await executeQuery(key, "check_jvm", { url, attribute: `${alias}=java.lang:type=Threading/ThreadCount` });
      expect(q.result).toBe(UNKNOWN);
      expect(messageOf(q)).toMatch(/generic summary name/);
    }
    // A filter-language word is refused by name, rather than failing later
    // in an anonymous expression error.
    for (const alias of ["in", "AND"]) {
      q = await executeQuery(key, "check_jvm", { url, attribute: `${alias}=java.lang:type=Threading/ThreadCount` });
      expect(q.result).toBe(UNKNOWN);
      expect(messageOf(q)).toMatch(new RegExp(`alias ${alias} is a word of the filter language`));
    }
  });

  it("status-page checks report invalid_url for a malformed port instead of throwing", async () => {
    // ":" with nothing after it used to hit an unguarded std::stoll and escape
    // the check as a generic module exception; ":8o80" silently parsed as 8.
    for (const url of ["http://127.0.0.1:/server-status", "http://127.0.0.1:8o80/server-status"]) {
      const q = await executeQuery(key, "check_apache_status", { url });
      expect(q.result).toBe(UNKNOWN);
      expect(messageOf(q)).toMatch(/invalid_url/);
      expect(Object.keys(perfOf(q))).toEqual([]);
    }
  });

  it("status-page checks reject a non-positive timeout", async () => {
    // timeout=-1 used to be cast to unsigned and become a ~136-year timeout.
    const q = await executeQuery(key, "check_nginx_status", {
      url: "http://127.0.0.1/nginx_status",
      timeout: "-1",
    });
    expect(q.result).toBe(UNKNOWN);
    expect(messageOf(q)).toMatch(/timeout must be a positive number of seconds/);
  });

  // `verify=none` against a local self-signed server fails too. On Rocky 10 it
  // takes down four of this file's existing tests (ssl_expiry_days, the
  // redirect-to-plain-http case and both check_nsclient_web_online cases) with
  // "Failed to load CA /etc/ssl/certs/ca-certificates.crt". They pass on Debian,
  // which is the only place this suite used to run.
  //
  // This is the only test here that needs egress, and it asserts reachability
  // rather than latency, so a slow or busy runner cannot turn a working check
  // into a red build.
  describe("against the public internet", () => {
    it("check_http validates a public HTTPS site using the platform CA bundle", async () => {
      const q = await executeQuery(key, "check_http", {
        url: "https://www.google.com",
        // No ca= and no verify=none on purpose: the point is the default.
        critical: "code != 200",
      });
      // Assert the CA failure separately from the result, so a broken trust
      // store reads as itself instead of as a generic CRITICAL. The message no
      // longer names the path or the OpenSSL reason - that detail is a
      // file-existence oracle when `ca=` comes from the request, so it goes to
      // the agent log - but it still says which part of the setup failed.
      expect(messageOf(q)).not.toMatch(/failed to load .*CA bundle/i);
      expect(q.result).toBe(OK);
    });
  });

  it("check_ssh honours address-family", async () => {
    const s = await startTcpGreeter("SSH-2.0-OpenSSH_9.6p1\r\n", "::1");
    const q = await executeQuery(key, "check_ssh", {
      host: "localhost",
      port: String(s.port),
      "address-family": "ipv6",
      "top-syntax": "${list}",
      "detail-syntax": "${software} ${software_version}",
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toBe("OpenSSH 9.6p1");
  });

  it("check_http address-family=ipv6 fetches over IPv6", async () => {
    const s = await startHttp((_req, res) => {
      res.writeHead(200, { "Content-Type": "text/plain" });
      res.end("ok");
    }, undefined, "::1");
    const ok = await executeQuery(key, "check_http", {
      url: `http://localhost:${s.port}/`,
      "address-family": "ipv6",
    });
    expect(ok.result).toBe(OK);

    const bad = await executeQuery(key, "check_http", {
      url: `http://localhost:${s.port}/`,
      "address-family": "ipv4",
    });
    expect(bad.result).toBe(CRITICAL);
  });

  it("check_http accepts a bracketed IPv6 literal URL", async () => {
    // The host is echoed back so the Host header can be asserted: RFC 7230
    // wants the brackets kept there even though the resolver needs them gone.
    const s = await startHttp((req, res) => {
      const body = `host=${req.headers.host}`;
      res.writeHead(200, { "Content-Type": "text/plain" });
      res.end(body);
    }, undefined, "::1");
    const q = await executeQuery(key, "check_http", {
      url: `http://[::1]:${s.port}/`,
      "top-syntax": "${list}",
      "detail-syntax": "${host}|${port}|${code}|${body}",
    });
    expect(q.result).toBe(OK);
    // Brackets are kept in the Host header. (The port is not sent there for any
    // address family - a separate, pre-existing gap, not an IPv6 one.)
    expect(messageOf(q)).toBe(`::1|${s.port}|200|host=[::1]`);
  });

  it("check_dns queries an IPv6 DNS server", async () => {
    // The DNS server itself is reached over IPv6; the record it returns is an
    // ordinary A record, which keeps the two concepts (transport vs record
    // type) visibly separate.
    const s = await startDnsResponder([10, 1, 2, 3], "::1");
    const q = await executeQuery(key, "check_dns", {
      host: "example.com",
      server: "::1",
      port: String(s.port),
      "address-family": "ipv6",
      "top-syntax": "${list}",
      "detail-syntax": "${addresses}",
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toBe("10.1.2.3");
  });

  it("check_ntp_offset queries an IPv6 NTP server", async () => {
    const s = await startNtpResponder({ bind: "::1" });
    const q = await executeQuery(key, "check_ntp_offset", {
      server: "::1",
      port: String(s.port),
      "address-family": "ipv6",
      warning: "stratum >= 16",
      critical: "result != 'ok'",
      "top-syntax": "${list}",
      "detail-syntax": "${result} stratum=${stratum}",
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toBe("ok stratum=2");
  });

  // --- check_nsclient_web_online -------------------------------------------

  it("check_nsclient_web_online reports a reachable REST API", async () => {
    const s = await startHttp((req, res) => {
      res.writeHead(200, { "Content-Type": "application/json" });
      // /api/v1/info reachability probe.
      res.end(JSON.stringify({ version: "test", name: "mock" }));
    }, serverCert);
    // ca= is what makes the default verify=peer succeed against the test CA;
    // the check sends the remote agent's password, so it verifies by default.
    const q = await executeQuery(key, "check_nsclient_web_online", {
      url: `https://127.0.0.1:${s.port}`,
      password: "irrelevant",
      ca: caCert.certPath,
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toMatch(/reachable/i);
  });

  it("check_nsclient_web_online refuses an untrusted certificate by default", async () => {
    // No ca=, so the agent's own bundle is used and the test CA is not in it.
    // The password must not reach a server that could not be authenticated.
    const s = await startHttp((req, res) => {
      res.writeHead(200, { "Content-Type": "application/json" });
      res.end(JSON.stringify({ version: "test", name: "mock" }));
    }, serverCert);
    const q = await executeQuery(key, "check_nsclient_web_online", {
      url: `https://127.0.0.1:${s.port}`,
      password: "irrelevant",
    });
    expect(q.result).toBe(CRITICAL);
  });

  it("check_nsclient_web_online verify=none still reaches an unverified agent", async () => {
    // The documented opt-out for an agent still presenting the self-signed
    // certificate it generates on first start.
    const s = await startHttp((req, res) => {
      res.writeHead(200, { "Content-Type": "application/json" });
      res.end(JSON.stringify({ version: "test", name: "mock" }));
    }, serverCert);
    const q = await executeQuery(key, "check_nsclient_web_online", {
      url: `https://127.0.0.1:${s.port}`,
      password: "irrelevant",
      verify: "none",
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toMatch(/reachable/i);
  });

  it("check_nsclient_web_online gives up on a silent agent after timeout=", async () => {
    // The agent accepts and never answers: the TLS handshake waits for a
    // ServerHello that does not come. timeout= used to be ignored and the
    // HTTP client has no deadline of its own, so this query never returned.
    const s = await startSilentServer();
    const started = Date.now();
    const q = await executeQuery(key, "check_nsclient_web_online", {
      host: "127.0.0.1",
      port: String(s.port),
      password: "irrelevant",
      verify: "none",
      timeout: "1000",
    });
    expect(q.result).toBe(CRITICAL);
    expect(messageOf(q)).toMatch(/Failed to reach/);
    expect(Date.now() - started).toBeLessThan(15000);
  });

  it("check_nsclient_web_online rejects a non-numeric timeout", async () => {
    const q = await executeQuery(key, "check_nsclient_web_online", {
      url: "https://127.0.0.1:1",
      timeout: "soon",
    });
    expect(q.result).toBe(UNKNOWN);
    expect(messageOf(q)).toMatch(/Invalid timeout: soon/);
  });

  it("check_nsclient_web_online passes a remote check result through", async () => {
    const s = await startHttp((req, res) => {
      res.writeHead(200, { "Content-Type": "application/json" });
      if (req.url && req.url.includes("/commands/execute")) {
        // Remote result: nagios code 0 (OK) with a message.
        res.end(JSON.stringify({ result: 0, lines: [{ message: "remote all good" }] }));
      } else {
        res.end(JSON.stringify({ version: "test" }));
      }
    }, serverCert);
    const q = await executeQuery(key, "check_nsclient_web_online", {
      url: `https://127.0.0.1:${s.port}`,
      password: "irrelevant",
      command: "check_ok",
      ca: caCert.certPath,
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toMatch(/remote all good/);
  });
});
