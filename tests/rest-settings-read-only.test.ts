/**
 * A configuration file the agent may read but not write.
 *
 * That is how the Linux and macOS packages install nsclient.ini (root-owned,
 * readable by the service account through its group), and it left the web UI's
 * Save with nowhere to go. The contract pinned here:
 *
 *   GET  /api/v2/settings/status   -> writable: false, with the file and why
 *   POST /api/v2/settings/command {command: "save"}
 *                                  -> 409, and the configuration staged in
 *                                     ${storage-path}/nsclient.ini.pending
 *   nscp settings --apply-pending  -> installs the staged file, keeping the
 *                                     mode of the file it replaces
 *
 * Needs an unprivileged account: root writes through any mode, so as root
 * there is no read-only file to observe. (`nscp settings --service-writable`
 * is the other way round - it needs root - and is covered by the unit tests
 * of what it relies on rather than here.)
 */
import * as fs from "fs";
import * as path from "path";
import request from "supertest";
import { NscpInstance, REST_URL, setupQueryNscp } from "@fixtures/index";

jest.setTimeout(300_000);

const unprivileged = process.platform !== "win32" && process.getuid?.() !== 0;
const suite = unprivileged ? describe : describe.skip;

suite("REST settings on a read-only configuration", () => {
  let nscp: NscpInstance;
  let key: string;
  let staged: string;
  const TEST_PATH = "/settings/rest-test/read-only";

  const mode = (file: string) => fs.statSync(file).mode & 0o777;

  beforeAll(async () => {
    nscp = new NscpInstance();
    key = await setupQueryNscp(nscp, "CheckHelpers");
    staged = path.join(nscp.workDir, "nsclient.ini.pending");
    // After the agent has started, as it is on a packaged host: it could
    // read the file, and may not write it.
    fs.chmodSync(nscp.settingsFile, 0o440);
  });

  afterAll(async () => {
    await nscp?.stop();
  });

  it("says so in the status, before anything is saved", async () => {
    const res = await request(REST_URL)
      .get("/api/v2/settings/status")
      .set("Authorization", `Bearer ${key}`)
      .trustLocalhost(true)
      .expect(200);

    expect(res.body.writable).toBe(false);
    expect(res.body.read_only.file).toBe(nscp.settingsFile);
    expect(res.body.read_only.reason).toMatch(/errno=13/);
    expect(res.body.read_only.enable_command).toBe("nscp settings --service-writable on");
    expect(res.body.pending).toBeUndefined();
  });

  it("stages the configuration instead of saving it", async () => {
    await request(REST_URL)
      .put(`/api/v2/settings${TEST_PATH}`)
      .set("Authorization", `Bearer ${key}`)
      .send([{ key: "marker", value: "staged-by-the-agent" }])
      .trustLocalhost(true)
      .expect(200);

    const res = await request(REST_URL)
      .post("/api/v2/settings/command")
      .set("Authorization", `Bearer ${key}`)
      .send({ command: "save" })
      .trustLocalhost(true)
      .expect(409);

    expect(res.body.status).toBe("read-only");
    expect(res.body.file).toBe(nscp.settingsFile);
    expect(res.body.pending_file).toBe(staged);
    expect(res.body.apply_command).toBe("nscp settings --apply-pending");
    expect(res.body.message).toMatch(/nothing was saved/);

    // The whole configuration with the change in it, for this account only...
    expect(fs.readFileSync(staged, "utf8")).toContain("staged-by-the-agent");
    expect(mode(staged)).toBe(0o600);
    // ...and the real file as it was.
    expect(fs.readFileSync(nscp.settingsFile, "utf8")).not.toContain("staged-by-the-agent");
  });

  it("goes on reporting the change as unsaved, and the staged file as waiting", async () => {
    const res = await request(REST_URL)
      .get("/api/v2/settings/status")
      .set("Authorization", `Bearer ${key}`)
      .trustLocalhost(true)
      .expect(200);

    expect(res.body.has_changed).toBe(true);
    expect(res.body.pending).toEqual({ file: staged, apply_command: "nscp settings --apply-pending" });
  });

  it("installs the staged configuration with nscp settings --apply-pending", async () => {
    // Names only: the values are what the file's permissions protect.
    const dry = await nscp.run(["settings", "--apply-pending", "--dry-run"]);
    expect(dry.all).toContain(`+ [${TEST_PATH}] marker`);
    expect(dry.all).not.toContain("staged-by-the-agent");
    expect(fs.readFileSync(nscp.settingsFile, "utf8")).not.toContain("staged-by-the-agent");
    expect(fs.existsSync(staged)).toBe(true);

    const applied = await nscp.run(["settings", "--apply-pending"]);
    expect(applied.all).toContain(`Installed ${staged} as ${nscp.settingsFile}`);

    expect(fs.readFileSync(nscp.settingsFile, "utf8")).toContain("staged-by-the-agent");
    // Who may read the credentials did not change because a setting did.
    expect(mode(nscp.settingsFile)).toBe(0o440);
    expect(fs.existsSync(staged)).toBe(false);

    const again = await nscp.run(["settings", "--apply-pending"]);
    expect(again.all).toContain("Nothing is staged");
  });
});
