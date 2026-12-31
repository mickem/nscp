/**
 * A configuration file the agent may read but not write.
 *
 * That is how the Linux and macOS packages install nsclient.ini (root-owned,
 * readable by the service account through its group), and it left the web UI's
 * Save with nowhere to go. The contract pinned here:
 *
 *   GET  /api/v2/settings/status   -> writable: false, with the file and why
 *   POST /api/v2/settings/command {command: "save"}
 *                                  -> fails, and the file is as it was
 *
 * Needs an unprivileged account: root writes through any mode, so as root
 * there is no read-only file to observe. (`nscp settings --service-writable`
 * is the other way round - it needs root - and is covered by the unit tests
 * of what it relies on rather than here.)
 */
import * as fs from "fs";
import request from "supertest";
import { NscpInstance, REST_URL, setupQueryNscp } from "@fixtures/index";

jest.setTimeout(300_000);

const unprivileged = process.platform !== "win32" && process.getuid?.() !== 0;
const suite = unprivileged ? describe : describe.skip;

suite("REST settings on a read-only configuration", () => {
  let nscp: NscpInstance;
  let key: string;
  const TEST_PATH = "/settings/rest-test/read-only";

  beforeAll(async () => {
    nscp = new NscpInstance();
    key = await setupQueryNscp(nscp, "CheckHelpers");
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
  });

  it("fails a save, and leaves the file as it was", async () => {
    await request(REST_URL)
      .put(`/api/v2/settings${TEST_PATH}`)
      .set("Authorization", `Bearer ${key}`)
      .send([{ key: "marker", value: "changed-in-the-agent" }])
      .trustLocalhost(true)
      .expect(200);

    const res = await request(REST_URL)
      .post("/api/v2/settings/command")
      .set("Authorization", `Bearer ${key}`)
      .send({ command: "save" })
      .trustLocalhost(true);

    expect(res.status).toBeGreaterThanOrEqual(400);
    expect(fs.readFileSync(nscp.settingsFile, "utf8")).not.toContain("changed-in-the-agent");
  });

  it("says it can save once the file is writable again", async () => {
    fs.chmodSync(nscp.settingsFile, 0o640);
    const res = await request(REST_URL)
      .get("/api/v2/settings/status")
      .set("Authorization", `Bearer ${key}`)
      .trustLocalhost(true)
      .expect(200);

    expect(res.body.writable).toBe(true);
    expect(res.body.read_only).toBeUndefined();
  });
});
