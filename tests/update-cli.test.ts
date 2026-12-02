/**
 * Exercises `nscp update` against the real nscp binary and a local fake
 * release server standing in for the GitHub releases API.
 *
 * Only the read-only half: looking a release up, picking the installer of the
 * running build and deciding whether it is an update. Nothing here can start
 * an installer - where an install is asked for, the test asserts the refusal
 * that comes before any download (no installer for a Linux build, no
 * MSI-installed copy on a Windows runner that runs the build tree, a release
 * that publishes no digest). The download, digest and signature rules are
 * covered against a scripted server in service/self_update_test.cpp.
 */
import http from "http";
import { AddressInfo } from "net";
import fs from "fs";
import os from "os";
import path from "path";
import { NscpInstance, onWindows } from "@fixtures/index";

jest.setTimeout(120_000);

describe("nscp update (self update CLI)", () => {
  let server: http.Server;
  let baseUrl: string;
  let requests: { url: string; headers: http.IncomingHttpHeaders }[];
  /** path -> JSON body; anything else answers 404. */
  let releases: Record<string, unknown>;

  const FLAVOURS = ["x64", "Win32", "ARM64", "Win32-legacy-xp"];

  /** A release as the GitHub API lists it, with an MSI for every flavour. */
  function release(tag: string, opts: { prerelease?: boolean; digest?: boolean } = {}) {
    return {
      tag_name: tag,
      draft: false,
      prerelease: opts.prerelease ?? false,
      html_url: `https://example.invalid/releases/${tag}`,
      assets: FLAVOURS.map((flavour) => ({
        name: `NSCP-${tag}-${flavour}.msi`,
        browser_download_url: `${baseUrl}/download/NSCP-${tag}-${flavour}.msi`,
        size: 1234,
        ...(opts.digest === false ? {} : { digest: `sha256:${"ab".repeat(32)}` }),
      })),
    };
  }

  beforeAll(async () => {
    server = http.createServer((req, res) => {
      requests.push({ url: req.url ?? "", headers: req.headers });
      const body = releases[req.url ?? ""];
      if (body === undefined) {
        res.writeHead(404, { "Content-Type": "application/json" });
        res.end(JSON.stringify({ message: "Not Found" }));
        return;
      }
      res.writeHead(200, { "Content-Type": "application/json" });
      res.end(JSON.stringify(body));
    });
    await new Promise<void>((resolve) => server.listen(0, "127.0.0.1", resolve));
    baseUrl = `http://127.0.0.1:${(server.address() as AddressInfo).port}`;
  });

  afterAll(async () => {
    await new Promise<void>((resolve) => server.close(() => resolve()));
  });

  beforeEach(() => {
    requests = [];
    releases = {};
  });

  /**
   * A sandbox of its own: a settings file nothing else writes to, and a
   * boot.ini that says whether a plain http release server is acceptable.
   */
  function sandbox(allowPlaintext: boolean) {
    const root = fs.mkdtempSync(path.join(os.tmpdir(), "nscp-update-"));
    const bootIni = path.join(root, "boot.ini");
    fs.writeFileSync(bootIni, allowPlaintext ? "[tls]\nallow plaintext = true\n" : "");
    const nscp = new NscpInstance({
      workDir: root,
      settingsFile: path.join(root, "nsclient.ini"),
      pathOverrides: { "shared-path": root, "boot-conf": bootIni },
    });
    fs.writeFileSync(nscp.settingsFile, "");
    return nscp;
  }

  async function update(args: string[], allowPlaintext = true) {
    const r = await sandbox(allowPlaintext).run(["update", "--url", `${baseUrl}/releases`, ...args], { allowFailure: true });
    return { code: r.exitCode, out: r.all ?? `${r.stdout}\n${r.stderr}` };
  }

  it("reports a newer release and never downloads on a check", async () => {
    releases["/releases/latest"] = release("99.1.0");
    const { code, out } = await update([]);
    expect(code).toBe(0);
    expect(out).toMatch(/Running:\s+\d+\.\d+/);
    expect(out).toMatch(/Newest:\s+99\.1\.0/);
    expect(out).toContain("Update available: 99.1.0 is newer than the running");
    if (onWindows) {
      // The installer of the build that is running, and no other flavour's.
      expect(out).toMatch(/Installer: NSCP-99\.1\.0-(x64|Win32|ARM64|Win32-legacy-xp)\.msi/);
      expect(out).toContain(`SHA-256:   ${"ab".repeat(32)}`);
      expect(out).toContain("nscp update --install");
    } else {
      expect(out).toContain("install 99.1.0 with the package manager");
    }
    // The API requires a User-Agent, and a check asks for the metadata only.
    expect(requests.map((r) => r.url)).toEqual(["/releases/latest"]);
    expect(requests[0].headers["user-agent"]).toMatch(/^NSClient\+\+\/\d/);
  });

  it("has nothing to do when the newest release is not newer", async () => {
    releases["/releases/latest"] = release("0.0.1");
    const { code, out } = await update([]);
    expect(code).toBe(0);
    expect(out).toContain("Nothing to do: 0.0.1 is older than the running");
  });

  it("takes pre-releases only with --experimental, and then the newest of the list", async () => {
    releases["/releases/latest"] = release("99.1.0");
    releases["/releases"] = [release("99.1.0"), release("99.2.0", { prerelease: true }), release("98.0.0")];
    expect((await update([])).out).toMatch(/Newest:\s+99\.1\.0/);
    const { code, out } = await update(["--experimental"]);
    expect(code).toBe(0);
    expect(out).toMatch(/Newest:\s+99\.2\.0 \(pre-release\)/);
  });

  it("looks up a release by tag and says so when there is none", async () => {
    releases["/releases/tags/99.0.5"] = release("99.0.5");
    const found = await update(["--release", "99.0.5"]);
    expect(found.code).toBe(0);
    expect(found.out).toMatch(/Release:\s+99\.0\.5/);

    const missing = await update(["--release", "99.9.9"]);
    expect(missing.code).not.toBe(0);
    expect(missing.out).toContain("there is no release 99.9.9");

    // A tag is put into a url: nothing that is not a tag gets that far.
    const before = requests.length;
    const hostile = await update(["--release", "../../other"]);
    expect(hostile.code).not.toBe(0);
    expect(hostile.out).toContain("not a release tag");
    expect(requests.length).toBe(before);
  });

  it("refuses a plain http release server without the boot.ini opt-in", async () => {
    releases["/releases/latest"] = release("99.1.0");
    const { code, out } = await update([], false);
    expect(code).not.toBe(0);
    expect(out).toContain("refusing the unencrypted url");
    expect(out).toContain("allow plaintext");
    expect(requests).toEqual([]);
  });

  it("refuses to install before anything is downloaded", async () => {
    // No digest published: the one refusal that holds on every platform and
    // for every way the binary under test got onto the machine.
    releases["/releases/latest"] = release("99.1.0", { digest: false });
    const { code, out } = await update(["--install"]);
    expect(code).not.toBe(0);
    expect(out).toContain("Cannot install 99.1.0");
    if (onWindows) {
      // Either there is no MSI-installed copy to upgrade (a build tree), the
      // prompt is not elevated, or - on an installed, elevated runner - the
      // missing digest. All three come before the download.
      expect(out).toMatch(/not installed by the MSI|elevated prompt|publishes no SHA-256/);
    } else {
      expect(out).toContain("there is no installer for this build");
    }
    expect(requests.map((r) => r.url)).toEqual(["/releases/latest"]);
  });

  it("does not install the running or an older version without --force", async () => {
    releases["/releases/latest"] = release("0.0.1");
    const { code, out } = await update(["--install"]);
    expect(code).toBe(0);
    expect(out).toContain("Nothing to install");
    expect(out).toContain("--force");
    expect(requests.map((r) => r.url)).toEqual(["/releases/latest"]);
  });

  it("rejects --check together with --install", async () => {
    const { code, out } = await update(["--check", "--install"]);
    expect(code).not.toBe(0);
    expect(out).toContain("cannot be combined");
    expect(requests).toEqual([]);
  });
});
