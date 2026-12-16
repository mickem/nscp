// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

/**
 * `nscp nrpe make-cert` and the life of the certificate it generates (#1645).
 *
 * The generated certificate used to be valid for one year, and nothing renewed
 * it: the install scripts run `make-cert --if-missing`, which keeps what is
 * there, so a year after the install every client that verifies it refused it.
 * What is pinned here:
 *
 *   - the certificate is valid for ten years unless `--days` says otherwise;
 *   - `--renew-within N` generates a missing certificate, replaces one that
 *     expires within N days, keeps one with time left, and never touches a
 *     certificate NSClient++ did not generate - and its exit code tells a
 *     scheduled renewal (nsclient-cert-renew.service) whether to restart the
 *     service: 2 when it wrote a certificate, 0 when nothing needed doing;
 *   - a listener whose certificate is close to expiry says so when it starts.
 *
 * The CLI runs against scratch files only; the last case starts `nscp test`.
 */
import { X509Certificate } from "node:crypto";
import fs from "node:fs";
import path from "node:path";

import { NscpInstance, bundledSecurityFile, describeOnUnix, generateCertChain } from "@fixtures/index";

jest.setTimeout(120_000);

/** Off the 5666 default and the ports the other NRPE suites use. */
const NRPE_PORT = 25766;
const DAY_MS = 24 * 60 * 60 * 1000;

/** Whole days until the certificate in `file` expires (a PEM that may also hold the key). */
function daysLeft(file: string): number {
  const pem = fs.readFileSync(file, "utf8");
  const block = pem.match(/-----BEGIN CERTIFICATE-----[\s\S]+?-----END CERTIFICATE-----/);
  if (!block) throw new Error(`${file} holds no certificate`);
  return Math.floor((new Date(new X509Certificate(block[0]).validTo).getTime() - Date.now()) / DAY_MS);
}

// The key handoff and the folder permissions differ on Windows, and the
// renewal timer this serves is systemd's; the command itself is the same.
describeOnUnix("nscp nrpe make-cert", () => {
  let nscp: NscpInstance;
  let dir: string;

  beforeAll(() => {
    nscp = new NscpInstance();
    dir = nscp.scratch("make-cert");
  });

  afterAll(async () => {
    await nscp?.stop();
  });

  const makeCert = (args: string[]) => nscp.run(["nrpe", "make-cert", ...args], { allowFailure: true });

  it("generates a certificate valid for ten years by default", async () => {
    const cert = path.join(dir, "default.pem");
    const r = await makeCert([`--certificate=${cert}`]);
    expect(r.exitCode).toBe(0);
    expect(r.all).toContain("valid for 3650 days");
    expect(daysLeft(cert)).toBeGreaterThanOrEqual(3649);
  });

  it("takes the validity from --days", async () => {
    const cert = path.join(dir, "days.pem");
    const r = await makeCert([`--certificate=${cert}`, "--days=90"]);
    expect(r.exitCode).toBe(0);
    expect(daysLeft(cert)).toBeGreaterThanOrEqual(89);
    expect(daysLeft(cert)).toBeLessThanOrEqual(90);
  });

  it("--renew-within generates a missing certificate and exits 2", async () => {
    const cert = path.join(dir, "renew.pem");
    const r = await makeCert([`--certificate=${cert}`, "--renew-within=60"]);
    expect(r.exitCode).toBe(2);
    expect(r.all).toContain("generated");
    expect(r.all).toContain("Restart the service");
    expect(fs.existsSync(cert)).toBe(true);
  });

  it("--renew-within keeps a certificate with time left and exits 0", async () => {
    const cert = path.join(dir, "renew.pem");
    const before = fs.readFileSync(cert, "utf8");
    const r = await makeCert([`--certificate=${cert}`, "--renew-within=60"]);
    expect(r.exitCode).toBe(0);
    expect(r.all).toContain("kept: it expires in");
    expect(fs.readFileSync(cert, "utf8")).toBe(before);
  });

  it("--renew-within replaces a generated certificate inside the window and exits 2", async () => {
    const cert = path.join(dir, "short.pem");
    expect((await makeCert([`--certificate=${cert}`, "--days=30"])).exitCode).toBe(0);
    const before = fs.readFileSync(cert, "utf8");

    const r = await makeCert([`--certificate=${cert}`, "--renew-within=60"]);
    expect(r.exitCode).toBe(2);
    expect(r.all).toContain("renewed");
    expect(r.all).toContain("peer-cert");
    expect(fs.readFileSync(cert, "utf8")).not.toBe(before);
    expect(daysLeft(cert)).toBeGreaterThanOrEqual(3649);
  });

  it("--renew-within honours --days for the replacement", async () => {
    const cert = path.join(dir, "cycle.pem");
    expect((await makeCert([`--certificate=${cert}`, "--days=30"])).exitCode).toBe(0);
    const r = await makeCert([`--certificate=${cert}`, "--days=365", "--renew-within=60"]);
    expect(r.exitCode).toBe(2);
    expect(daysLeft(cert)).toBeGreaterThanOrEqual(364);
    expect(daysLeft(cert)).toBeLessThanOrEqual(365);
  });

  it("--renew-within never replaces a certificate NSClient++ did not generate", async () => {
    // Issued by a CA and about to expire: renewing it with a self-signed
    // certificate would break every client that trusts the CA.
    const bundle = generateCertChain({
      outDir: nscp.scratch("operator"),
      days: 5,
      signed: { agent: { commonName: "agent.example.com", isServer: true } },
    });
    const cert = path.join(dir, "operator.pem");
    fs.writeFileSync(
      cert,
      fs.readFileSync(bundle.signed.agent.keyPath, "utf8") + fs.readFileSync(bundle.signed.agent.certPath, "utf8"),
    );
    const before = fs.readFileSync(cert, "utf8");

    const r = await makeCert([`--certificate=${cert}`, "--renew-within=60"]);
    expect(r.exitCode).toBe(0);
    expect(r.all).toContain("not a certificate NSClient++ generated");
    expect(fs.readFileSync(cert, "utf8")).toBe(before);
  });

  it("--renew-within keeps a certificate with a separate key", async () => {
    const bundle = generateCertChain({ outDir: nscp.scratch("split"), days: 5, signed: { agent: { commonName: "agent" } } });
    const r = await makeCert([
      `--certificate=${bundle.signed.agent.certPath}`,
      `--certificate-key=${bundle.signed.agent.keyPath}`,
      "--renew-within=60",
    ]);
    expect(r.exitCode).toBe(0);
    expect(r.all).toContain("separate key");
  });

  it("refuses a window that is not shorter than the validity", async () => {
    // Otherwise every scheduled run would renew, and restart the service.
    const r = await makeCert([`--certificate=${path.join(dir, "never.pem")}`, "--days=30", "--renew-within=30"]);
    expect(r.exitCode).toBe(3);
    expect(r.all).toContain("shorter than the validity");
    expect(fs.existsSync(path.join(dir, "never.pem"))).toBe(false);
  });

  it("refuses --renew-within together with --force", async () => {
    const r = await makeCert([`--certificate=${path.join(dir, "renew.pem")}`, "--renew-within=60", "--force"]);
    expect(r.exitCode).toBe(3);
    expect(r.all).toContain("do not go together");
  });

  it("refuses a validity outside 1-36500 days", async () => {
    const r = await makeCert([`--certificate=${path.join(dir, "zero.pem")}`, "--days=0"]);
    expect(r.exitCode).toBe(3);
    expect(fs.existsSync(path.join(dir, "zero.pem"))).toBe(false);
  });

  it("a listener warns at start-up when its certificate is about to expire", async () => {
    const cert = path.join(dir, "listener.pem");
    expect((await makeCert([`--certificate=${cert}`, "--days=10"])).exitCode).toBe(0);
    await nscp.configure({
      "/modules": { NRPEServer: "enabled" },
      "/settings/NRPE/server": {
        port: NRPE_PORT,
        certificate: cert,
        "allowed hosts": "127.0.0.1",
        dh: bundledSecurityFile("nrpe_dh_2048.pem"),
      },
    });
    nscp.start();
    await nscp.waitForPort(NRPE_PORT, { timeoutMs: 30_000 });
    const log = nscp.capturedStdout() + nscp.capturedStderr();
    expect(log).toMatch(/The certificate .*listener\.pem expires in (9|10) days/);
    expect(log).toContain("--renew-within 30");
  });
});
