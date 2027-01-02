/**
 * Exercises `nscp update` (self-update) end-to-end against the real nscp
 * binary and a local fake release server.
 *
 * The server stands in for the GitHub releases API and its asset downloads:
 * a release listing, a manifest signed with an Ed25519 key generated here
 * (passed to the agent with --public-key), and a package. Everything up to
 * the installer is covered - finding the release, following the download
 * redirect, verifying the manifest signature, choosing the package, and
 * verifying its size and SHA-256 - through `--check` and `--download-only`.
 * The install step itself replaces the agent on the host that runs it, so it
 * is not run here; its command line is covered by the unit test
 * (libs/update/update_test.cpp).
 */
import http from "http";
import { AddressInfo } from "net";
import crypto from "crypto";
import fs from "fs";
import os from "os";
import path from "path";
import { execFileSync } from "child_process";
import { NscpInstance, nscpBin } from "@fixtures/index";

jest.setTimeout(120_000);

const SUFFIX = "test-any.pkgfile";
const DOMAIN = Buffer.concat([Buffer.from("nsclient-release/manifest/v1"), Buffer.from([0])]);

describe("nscp update (self-update CLI)", () => {
  let nscp: NscpInstance;
  let server: http.Server;
  let baseUrl: string;
  let requests: string[];
  let userAgents: string[];
  let httpVersions: string[];
  /** The manifest bytes of the release published last. */
  let lastManifest: Buffer;
  // What the fake server answers a path with: data, not a handler, so a
  // request never chooses what code runs.
  interface Route {
    status: number;
    headers: http.OutgoingHttpHeaders;
    body?: Buffer | string;
  }
  let routes: Map<string, Route>;
  let running: string;
  let newer: string;
  let older: string;
  let keyFile: string;
  let otherKeyFile: string;
  let workDir: string;
  let privateKey: crypto.KeyObject;
  let otherPrivateKey: crypto.KeyObject;

  const sign = (manifest: Buffer, key: crypto.KeyObject = privateKey) =>
    crypto.sign(null, Buffer.concat([DOMAIN, manifest]), key).toString("base64") + "\n";

  const send = (body: Buffer | string, type = "application/octet-stream"): Route => ({
    status: 200,
    headers: { "Content-Type": type, "Content-Length": Buffer.byteLength(body) },
    body,
  });

  interface ReleaseOptions {
    version: string;
    payload?: Buffer;
    /** What the manifest claims, when it should differ from the payload. */
    manifestSha?: string;
    manifestSize?: number;
    manifestVersion?: string;
    signWith?: crypto.KeyObject;
    signature?: string;
    withoutManifest?: boolean;
    prerelease?: boolean;
    /** Serve the listing at /releases/tags/<version> instead of /releases/latest. */
    tagged?: boolean;
  }

  /** Publish one release on the fake server and return its package bytes. */
  function publish(o: ReleaseOptions): Buffer {
    const payload = o.payload ?? crypto.randomBytes(300_000);
    const manifestVersion = o.manifestVersion ?? o.version;
    const assetName = `NSCP-${o.version}-${SUFFIX}`;
    const manifestName = `NSCP-${o.version}-manifest.json`;
    const manifest = Buffer.from(
      JSON.stringify({
        schema: 1,
        product: "nsclient++",
        version: manifestVersion,
        assets: [
          {
            name: `NSCP-${manifestVersion}-${SUFFIX}`,
            sha256: o.manifestSha ?? crypto.createHash("sha256").update(payload).digest("hex"),
            size: o.manifestSize ?? payload.length,
          },
        ],
      })
    );
    lastManifest = manifest;
    const assets = [{ name: assetName, browser_download_url: `${baseUrl}/download/${assetName}` }];
    if (!o.withoutManifest) {
      assets.push({ name: manifestName, browser_download_url: `${baseUrl}/download/${manifestName}` });
      assets.push({ name: `${manifestName}.sig`, browser_download_url: `${baseUrl}/download/${manifestName}.sig` });
    }
    const listing = JSON.stringify({ tag_name: o.version, draft: false, prerelease: !!o.prerelease, assets });
    routes.set(o.tagged ? `/releases/tags/${o.version}` : "/releases/latest", send(listing, "application/json"));
    routes.set("/releases", send(`[${listing}]`, "application/json"));
    routes.set(`/download/${manifestName}`, send(manifest));
    routes.set(`/download/${manifestName}.sig`, send(o.signature ?? sign(manifest, o.signWith)));
    // Like GitHub: the download url answers with a redirect to where the
    // bytes actually are.
    routes.set(`/download/${assetName}`, { status: 302, headers: { Location: `/blob/${assetName}` } });
    routes.set(`/blob/${assetName}`, send(payload));
    return payload;
  }

  async function update(extra: string[], key: string = keyFile) {
    return nscp.run(["update", "--url", `${baseUrl}/releases`, "--public-key", key, "--asset", SUFFIX, ...extra], { allowFailure: true });
  }

  const output = (r: { stdout: string; stderr: string }) => `${r.stdout}\n${r.stderr}`;

  function bump(version: string, by: number): string {
    const parts = version.split(".").map(Number);
    parts[1] += by;
    return parts.join(".");
  }

  beforeAll(async () => {
    nscp = new NscpInstance();
    // `--version` is only answered as the sole argument, so not through
    // NscpInstance.run, which adds the settings and path overrides.
    const version = execFileSync(nscpBin(), ["--version"], { encoding: "utf8" });
    const match = /Version: (\d+(?:\.\d+){1,3})/.exec(version);
    if (!match) throw new Error(`cannot read the running version from: ${version}`);
    running = match[1];
    newer = bump(running, 1);
    older = bump(running, -1);

    workDir = fs.mkdtempSync(path.join(os.tmpdir(), "nscp-update-test-"));
    const pair = crypto.generateKeyPairSync("ed25519");
    privateKey = pair.privateKey;
    keyFile = path.join(workDir, "release.pub.pem");
    fs.writeFileSync(keyFile, pair.publicKey.export({ type: "spki", format: "pem" }));
    const other = crypto.generateKeyPairSync("ed25519");
    otherPrivateKey = other.privateKey;
    otherKeyFile = path.join(workDir, "other.pub.pem");
    fs.writeFileSync(otherKeyFile, other.publicKey.export({ type: "spki", format: "pem" }));

    server = http.createServer((req, res) => {
      requests.push(req.url ?? "");
      userAgents.push(String(req.headers["user-agent"]));
      httpVersions.push(req.httpVersion);
      const route = routes.get(req.url ?? "");
      if (route) {
        res.writeHead(route.status, route.headers);
        res.end(route.body);
      } else {
        res.writeHead(404, { "Content-Type": "application/json" });
        res.end('{"message":"Not Found"}');
      }
    });
    await new Promise<void>((resolve) => server.listen(0, "127.0.0.1", resolve));
    baseUrl = `http://127.0.0.1:${(server.address() as AddressInfo).port}`;
  });

  afterAll(async () => {
    await new Promise<void>((resolve) => server.close(() => resolve()));
    fs.rmSync(workDir, { recursive: true, force: true });
  });

  beforeEach(() => {
    requests = [];
    userAgents = [];
    httpVersions = [];
    routes = new Map();
  });

  /** A fresh, empty download directory per case. */
  function downloadDir(): string {
    return fs.mkdtempSync(path.join(workDir, "dl-"));
  }

  it("--check reports a newer release without downloading anything", async () => {
    publish({ version: newer });
    const result = await update(["--check"]);
    expect(result.exitCode).toBe(0);
    expect(result.stdout).toContain(`Update available: ${running} -> ${newer}`);
    expect(requests).toEqual(["/releases/latest"]);
  });

  it("reads a release listing the server sends in chunks", async () => {
    // What the GitHub API does with an answer it has not cached: no length,
    // the body in chunks. Asked with HTTP/1.0 such an answer is only ended
    // by the connection closing, and arrives cut short.
    publish({ version: newer });
    const listing = routes.get("/releases/latest")!;
    routes.set("/releases/latest", { status: 200, headers: { "Content-Type": "application/json" }, body: listing.body });
    const result = await update(["--check"]);
    expect(output(result)).toContain(`Update available: ${running} -> ${newer}`);
    expect(result.exitCode).toBe(0);
    expect(httpVersions).toEqual(["1.1"]);
  });

  it("does not install on Linux, and says so before asking the server anything", async () => {
    if (process.platform !== "linux") return;
    publish({ version: newer });
    const result = await update([]);
    expect(output(result)).toContain("nscp update does not install packages on this platform");
    expect(output(result)).toContain("--download-only");
    expect(result.exitCode).toBe(1);
    expect(requests).toEqual([]);
  });

  it("reports up to date when the latest release is the running version", async () => {
    publish({ version: running });
    const result = await update(["--download-only", "--dir", downloadDir()]);
    expect(result.exitCode).toBe(0);
    expect(result.stdout).toContain(`NSClient++ ${running} is up to date.`);
    expect(requests).toEqual(["/releases/latest"]);
  });

  it("downloads the package through the redirect and verifies it", async () => {
    const payload = publish({ version: newer });
    const dir = downloadDir();
    const result = await update(["--download-only", "--dir", dir]);
    expect(output(result)).toContain("Verified");
    expect(result.exitCode).toBe(0);
    const file = path.join(dir, `NSCP-${newer}-${SUFFIX}`);
    expect(fs.readFileSync(file).equals(payload)).toBe(true);
    expect(requests).toContain(`/blob/NSCP-${newer}-${SUFFIX}`);
  });

  it("identifies itself to the release server", async () => {
    publish({ version: newer });
    await update(["--check"]);
    expect(userAgents).toEqual([`NSClient++/${running} nscp-update`]);
  });

  it("refuses a manifest signed by another key, before downloading the package", async () => {
    publish({ version: newer, signWith: otherPrivateKey });
    const dir = downloadDir();
    const result = await update(["--download-only", "--dir", dir]);
    expect(result.exitCode).toBe(1);
    expect(result.stderr).toContain("not signed by the release key");
    expect(fs.readdirSync(dir)).toEqual([]);
    expect(requests.some((u) => u.startsWith("/blob/"))).toBe(false);
  });

  it("refuses a signature made without the manifest domain prefix", async () => {
    publish({ version: newer });
    // Re-sign the served manifest the way any other use of the key would.
    const manifestName = `NSCP-${newer}-manifest.json`;
    routes.set(`/download/${manifestName}.sig`, send(crypto.sign(null, lastManifest, privateKey).toString("base64")));
    const result = await update(["--download-only", "--dir", downloadDir()]);
    expect(result.exitCode).toBe(1);
    expect(result.stderr).toContain("not signed by the release key");
  });

  it("refuses a release without a signed manifest", async () => {
    publish({ version: newer, withoutManifest: true });
    const result = await update(["--download-only", "--dir", downloadDir()]);
    expect(result.exitCode).toBe(1);
    expect(result.stderr).toContain("has no signed manifest");
  });

  it("refuses a package whose bytes are not the ones the manifest lists", async () => {
    publish({ version: newer, manifestSha: "0".repeat(64) });
    const dir = downloadDir();
    const result = await update(["--download-only", "--dir", dir]);
    expect(result.exitCode).toBe(1);
    expect(result.stderr).toContain("the signed manifest lists " + "0".repeat(64));
    // The rejected file is not left behind for someone to install by hand.
    expect(fs.readdirSync(dir)).toEqual([]);
  });

  it("stops a download that is larger than the manifest says", async () => {
    publish({ version: newer, manifestSize: 1000 });
    const dir = downloadDir();
    const result = await update(["--download-only", "--dir", dir]);
    expect(result.exitCode).toBe(1);
    expect(result.stderr).toContain("larger than the 1000 bytes the manifest lists");
    expect(fs.readdirSync(dir)).toEqual([]);
  });

  it("reports a download that ends early", async () => {
    publish({ version: newer, manifestSize: 400_000 });
    const dir = downloadDir();
    const result = await update(["--download-only", "--dir", dir]);
    expect(result.exitCode).toBe(1);
    expect(result.stderr).toContain("the download ended after 300000 of 400000 bytes");
    // Nothing unverified stays behind under any name.
    expect(fs.readdirSync(dir)).toEqual([]);
  });

  it("refuses a validly signed manifest of another release served under a newer tag", async () => {
    // The replay that would turn a downgrade into an "update": an old,
    // genuinely signed manifest offered as the newest release.
    publish({ version: newer, manifestVersion: older });
    const result = await update(["--download-only", "--dir", downloadDir()]);
    expect(result.exitCode).toBe(1);
    expect(result.stderr).toContain(`its manifest is for ${older}`);
  });

  it("never installs an older release on its own", async () => {
    publish({ version: older });
    const result = await update(["--download-only", "--dir", downloadDir()]);
    expect(result.exitCode).toBe(0);
    expect(result.stdout).toContain(`is up to date (the latest release is ${older})`);
    expect(requests).toEqual(["/releases/latest"]);
  });

  it("--to an older version needs --allow-downgrade", async () => {
    publish({ version: older, tagged: true });
    const refused = await update(["--to", older, "--download-only", "--dir", downloadDir()]);
    expect(refused.exitCode).toBe(1);
    expect(refused.stderr).toContain("--allow-downgrade");

    const dir = downloadDir();
    const allowed = await update(["--to", older, "--allow-downgrade", "--download-only", "--dir", dir]);
    expect(output(allowed)).toContain(`Downgrade: ${running} -> ${older}`);
    expect(allowed.exitCode).toBe(0);
    expect(fs.existsSync(path.join(dir, `NSCP-${older}-${SUFFIX}`))).toBe(true);
    expect(requests).toContain(`/releases/tags/${older}`);
  });

  it("--to installs the release named, not another one the server answers with", async () => {
    // A listing that answers a request for one version with another signed
    // release: --allow-downgrade must not let that through.
    publish({ version: newer, tagged: true });
    routes.set(`/releases/tags/${older}`, routes.get(`/releases/tags/${newer}`)!);
    const result = await update(["--to", older, "--allow-downgrade", "--download-only", "--dir", downloadDir()]);
    expect(result.exitCode).toBe(1);
    expect(result.stderr).toContain(`Asked for release ${older}, but the server answered with ${newer}`);
    expect(requests).toEqual([`/releases/tags/${older}`]);
  });

  it("refuses an option it does not know instead of updating without it", async () => {
    publish({ version: newer });
    for (const stray of ["--chekc", "check"]) {
      const result = await update([stray]);
      expect(result.exitCode).toBe(1);
      expect(result.stderr).toContain(`Unrecognised argument: ${stray}`);
    }
    expect(requests).toEqual([]);
  });

  it("skips pre-releases unless asked", async () => {
    publish({ version: newer, prerelease: true });
    const stable = await update(["--check"]);
    expect(stable.exitCode).toBe(1);
    expect(stable.stderr).toContain("pre-release");

    const pre = await update(["--check", "--prerelease"]);
    expect(pre.exitCode).toBe(0);
    expect(pre.stdout).toContain(`Update available: ${running} -> ${newer}`);
  });

  it("reports a package the release was not built with", async () => {
    publish({ version: newer });
    const result = await nscp.run(
      ["update", "--url", `${baseUrl}/releases`, "--public-key", keyFile, "--asset", "plan9-mips.tar", "--download-only", "--dir", downloadDir()],
      { allowFailure: true }
    );
    expect(result.exitCode).toBe(1);
    expect(result.stderr).toContain(`has no NSCP-${newer}-plan9-mips.tar in its manifest`);
  });

  it("reports a server error with the url it came from", async () => {
    const result = await update(["--check"]);
    expect(result.exitCode).toBe(1);
    expect(result.stderr).toContain(`HTTP 404 from ${baseUrl}/releases/latest`);
  });

  it("rejects option combinations that make no sense", async () => {
    const both = await update(["--check", "--download-only"]);
    expect(both.exitCode).toBe(1);
    expect(both.stderr).toContain("cannot be combined");

    const downgrade = await update(["--allow-downgrade"]);
    expect(downgrade.exitCode).toBe(1);
    expect(downgrade.stderr).toContain("--allow-downgrade needs --to");

    const badVersion = await update(["--to", "latest"]);
    expect(badVersion.exitCode).toBe(1);
    expect(badVersion.stderr).toContain("--to takes a release version");
  });

  it("does not trust a key it was not given", async () => {
    publish({ version: newer });
    const result = await update(["--download-only", "--dir", downloadDir()], otherKeyFile);
    expect(result.exitCode).toBe(1);
    expect(result.stderr).toContain("not signed by the release key");
  });
});
