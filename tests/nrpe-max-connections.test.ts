/**
 * `max connections` on the socket servers (NRPE, NSCA, check_nt, check_mk).
 *
 * Each connection is bounded by `timeout`, but nothing used to bound how many
 * were open at once: a host inside allowed hosts could open them faster than
 * the timeout closed them, every one holding a read buffer, and a few slow
 * checks kept the thread pool busy for every other poller. A listener now
 * closes a connection over its limit as soon as it is accepted.
 *
 * Driven against the NRPE listener over plain TCP, with raw sockets that
 * connect and then say nothing - which is exactly the connection the limit is
 * for.
 */
import net from "node:net";
import { NscpInstance } from "@fixtures/index";

jest.setTimeout(300_000);

const PORT = 5666;

/** Open a TCP connection and resolve once it is established. */
function connect(): Promise<net.Socket> {
  return new Promise((resolve, reject) => {
    const socket = net.connect({ host: "127.0.0.1", port: PORT }, () => resolve(socket));
    socket.once("error", reject);
  });
}

/** Whether the server closes `socket` within `ms` without being asked. */
function closedWithin(socket: net.Socket, ms: number): Promise<boolean> {
  return new Promise((resolve) => {
    if (socket.destroyed || socket.readableEnded) return resolve(true);
    const timer = setTimeout(() => {
      socket.removeAllListeners("close");
      resolve(false);
    }, ms);
    socket.once("close", () => {
      clearTimeout(timer);
      resolve(true);
    });
    // A reset arrives as an error before the close.
    socket.on("error", () => undefined);
    socket.resume();
  });
}

describe("NRPE max connections", () => {
  let nscp: NscpInstance;
  const held: net.Socket[] = [];

  beforeAll(async () => {
    nscp = new NscpInstance();
    await nscp.configure({
      "/modules": { NRPEServer: "enabled", CheckHelpers: "enabled" },
      "/settings/NRPE/server": {
        "allowed hosts": "127.0.0.1",
        "use ssl": false,
        insecure: true,
        "max connections": 2,
        // Long enough that the held connections outlive the test on their own.
        timeout: 60,
      },
    });
    nscp.start();
    await nscp.waitForPort(PORT, { timeoutMs: 30_000 });
  });

  afterAll(async () => {
    for (const s of held) s.destroy();
    await nscp?.stop();
  });

  it("closes a connection over the limit straight away", async () => {
    held.push(await connect(), await connect());
    // Give the listener a moment to accept both before the third arrives.
    await new Promise((r) => setTimeout(r, 500));

    const third = await connect();
    expect(await closedWithin(third, 5_000)).toBe(true);
    // The two within the limit are still open.
    expect(await closedWithin(held[0], 500)).toBe(false);
    expect(await closedWithin(held[1], 500)).toBe(false);

    const log = nscp.capturedStdout() + nscp.capturedStderr();
    expect(log).toContain("Refused connection from 127.0.0.1: 2 connections are already open (max connections)");
  });

  it("gives the place back when a connection closes", async () => {
    held.shift()?.destroy();
    // The server notices the close on its next read and drops the connection.
    await new Promise((r) => setTimeout(r, 1_000));

    const next = await connect();
    held.push(next);
    expect(await closedWithin(next, 2_000)).toBe(false);
  });
});
