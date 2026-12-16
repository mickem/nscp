/**
 * Runs the certificate migration the Debian, RPM and macOS install scripts
 * share (files/unix/migrate-certificates.sh.in) without installing a package.
 * The fragment is rendered the way CMake renders it, with the package
 * directory and the configuration directory pointed into a temporary tree,
 * and run under /bin/sh with `set -e`, as the Debian postinst runs it.
 *
 * No nscp binary is involved: this is the upgrade path of an install whose
 * certificates are still in the package directory, which a fresh package
 * install in CI never has.
 */
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";

import { onWindows } from "@fixtures/index";

const TEMPLATE = path.resolve(__dirname, "..", "files", "unix", "migrate-certificates.sh.in");

const describeOnUnix = onWindows ? describe.skip : describe;

describeOnUnix("package scripts: certificate migration", () => {
  let root: string;
  let oldDir: string;
  let newDir: string;
  let etc: string;

  beforeEach(() => {
    root = fs.mkdtempSync(path.join(os.tmpdir(), "nscp-migrate-certs-"));
    oldDir = path.join(root, "lib", "security");
    etc = path.join(root, "etc");
    newDir = path.join(etc, "security");
    fs.mkdirSync(oldDir, { recursive: true });
    fs.mkdirSync(etc, { recursive: true });
    // What every package ships: it must never travel.
    fs.writeFileSync(path.join(oldDir, "nrpe_dh_2048.pem"), "DH");
  });

  afterEach(() => {
    fs.rmSync(root, { recursive: true, force: true });
  });

  function migrate(): { status: number | null; stdout: string; stderr: string } {
    const fragment = fs
      .readFileSync(TEMPLATE, "utf8")
      .split("@NSCP_PKGLIBDIR@")
      .join(path.join(root, "lib"))
      .split("@NSCP_PKGSYSCONFDIR@")
      .join(etc);
    expect(fragment).not.toMatch(/@[A-Z_]+@/);
    // No group: the test is not root, so there is nobody to hand the folder to.
    const script = `set -e\n${fragment}\nnscp_migrate_certificates ""\n`;
    const r = spawnSync("/bin/sh", ["-c", script], { encoding: "utf8" });
    return { status: r.status, stdout: r.stdout, stderr: r.stderr };
  }

  const put = (dir: string, name: string, content: string, mode = 0o644) => {
    fs.mkdirSync(dir, { recursive: true });
    fs.writeFileSync(path.join(dir, name), content, { mode });
  };
  const read = (dir: string, name: string) => fs.readFileSync(path.join(dir, name), "utf8");
  const has = (dir: string, name: string) => fs.existsSync(path.join(dir, name));

  it("moves the certificate, its key and the client-certificate CA, and keeps the shipped DH parameters", () => {
    put(oldDir, "certificate.pem", "CERT+KEY", 0o600);
    put(oldDir, "certificate_key.pem", "KEY", 0o600);
    put(oldDir, "ca.pem", "CLIENT-CA");
    put(oldDir, "ca-key.pem", "CA-KEY", 0o600);
    put(path.join(oldDir, "icinga"), "agent.crt", "ICINGA");

    const r = migrate();
    expect(r.status).toBe(0);

    for (const name of ["certificate.pem", "certificate_key.pem", "ca.pem", "ca-key.pem"]) {
      expect(has(newDir, name)).toBe(true);
      expect(has(oldDir, name)).toBe(false);
    }
    expect(read(newDir, "certificate.pem")).toBe("CERT+KEY");
    expect(read(path.join(newDir, "icinga"), "agent.crt")).toBe("ICINGA");
    // A private key keeps the mode it had: it is moved, not copied.
    expect(fs.statSync(path.join(newDir, "certificate.pem")).mode & 0o777).toBe(0o600);
    expect(fs.statSync(newDir).mode & 0o777).toBe(0o750);

    expect(has(oldDir, "nrpe_dh_2048.pem")).toBe(true);
    expect(has(newDir, "nrpe_dh_2048.pem")).toBe(false);
  });

  it("creates the folder on a fresh install and moves nothing", () => {
    const r = migrate();
    expect(r.status).toBe(0);
    expect(r.stdout + r.stderr).toBe("");
    expect(fs.readdirSync(newDir)).toEqual([]);
    expect(fs.readdirSync(oldDir)).toEqual(["nrpe_dh_2048.pem"]);
  });

  it("is safe to run again: a certificate already at the destination wins", () => {
    put(oldDir, "certificate.pem", "FIRST");
    expect(migrate().status).toBe(0);
    put(oldDir, "certificate.pem", "STRAY");

    const r = migrate();
    expect(r.status).toBe(0);
    expect(read(newDir, "certificate.pem")).toBe("FIRST");
    expect(read(oldDir, "certificate.pem")).toBe("STRAY");
    expect(r.stderr).toContain("already there");
  });

  it("leaves a file nsclient.ini names by its full path, and moves the rest", () => {
    put(oldDir, "certificate.pem", "CERT");
    put(oldDir, "ca.pem", "CLIENT-CA");
    fs.writeFileSync(
      path.join(etc, "nsclient.ini"),
      `[/settings/NRPE/server]\ncertificate = ${path.join(oldDir, "certificate.pem")}\ndh = ${path.join(oldDir, "nrpe_dh_2048.pem")}\n`,
    );

    const r = migrate();
    expect(r.status).toBe(0);
    expect(has(oldDir, "certificate.pem")).toBe(true);
    expect(has(newDir, "certificate.pem")).toBe(false);
    expect(read(newDir, "ca.pem")).toBe("CLIENT-CA");
    expect(r.stderr).toContain("nsclient.ini names");
  });

  it.each(["certificate-path = /srv/pki", "  shared-path=/srv/nscp"])("moves nothing when boot.ini sets %s", (line) => {
    put(oldDir, "certificate.pem", "CERT");
    fs.writeFileSync(path.join(etc, "boot.ini"), `[paths]\n${line}\n`);

    const r = migrate();
    expect(r.status).toBe(0);
    expect(has(oldDir, "certificate.pem")).toBe(true);
    expect(has(newDir, "certificate.pem")).toBe(false);
    expect(r.stderr).toContain("boot.ini");
  });
});
