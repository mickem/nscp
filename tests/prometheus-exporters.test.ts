/**
 * The PrometheusExporters module end to end: the agent serves the metrics of
 * an exporter that runs beside it at /api/v2/exporters/<name>/metrics, behind
 * the web server's own grants.
 *
 * The exporter is a node script (fixtures/exporters/fake-exporter.js) this
 * suite starts, so it runs wherever the agent does and needs no node_exporter
 * binary. Two exporters are configured:
 *
 *   node  answers; configured as a single `name = url` line
 *   dead  nothing listens there; a section of its own, for its timeout
 *
 * REST is the point here: the proxy route only exists on the web server.
 */
import { spawn, type ChildProcess } from "child_process";
import * as net from "net";
import * as path from "path";
import request from "supertest";
import {
  CRITICAL,
  NscpInstance,
  OK,
  REST_URL,
  executeQuery,
  hasModule,
  messageOf,
  putSettings,
  setupRestNscp,
} from "@fixtures/index";

jest.setTimeout(180_000);

const FAKE = path.resolve(__dirname, "fixtures", "exporters", "fake-exporter.js");

/** A port nothing listens on right now. */
function freePort(): Promise<number> {
  return new Promise((resolve, reject) => {
    const server = net.createServer();
    server.once("error", reject);
    server.listen(0, "127.0.0.1", () => {
      const { port } = server.address() as net.AddressInfo;
      server.close(() => resolve(port));
    });
  });
}

function portOpen(port: number): Promise<boolean> {
  return new Promise((resolve) => {
    const socket = net.connect(port, "127.0.0.1");
    socket.once("connect", () => {
      socket.destroy();
      resolve(true);
    });
    socket.once("error", () => resolve(false));
  });
}

async function until(what: () => Promise<boolean>, timeoutMs = 30_000): Promise<boolean> {
  const deadline = Date.now() + timeoutMs;
  for (;;) {
    if (await what()) return true;
    if (Date.now() > deadline) return false;
    await new Promise((r) => setTimeout(r, 250));
  }
}

const maybeDescribe = hasModule("PrometheusExporters") ? describe : describe.skip;

maybeDescribe("PrometheusExporters", () => {
  let nscp: NscpInstance;
  let exporter: ChildProcess | undefined;
  let exporterPort = 0;
  let deadPort = 0;
  let admin = "";
  let metrics = "";
  let client = "";

  const login = async (user: string, password: string): Promise<string> => {
    const res = await request(REST_URL)
      .get("/api/v2/login")
      .auth(user, password)
      .trustLocalhost(true)
      .expect(200);
    return res.body.key as string;
  };
  const get = (url: string, key: string) =>
    request(REST_URL).get(url).set("Authorization", `Bearer ${key}`).trustLocalhost(true);
  /** One exporter's metrics, asked for as the Prometheus text format. */
  const scrape = (name: string, key: string) =>
    get(`/api/v2/exporters/${name}/metrics`, key)
      .set("Accept", "text/plain;version=0.0.4")
      .buffer(true);
  const metricOf = (body: string, name: string): number => {
    const m = new RegExp(`^${name} (\\S+)$`, "m").exec(body);
    return m ? Number(m[1]) : NaN;
  };

  beforeAll(async () => {
    exporterPort = await freePort();
    deadPort = await freePort();

    exporter = spawn(process.execPath, [FAKE, String(exporterPort)], { stdio: "ignore" });
    expect(await until(() => portOpen(exporterPort))).toBe(true);

    nscp = new NscpInstance();
    await setupRestNscp(nscp, {
      "/modules": { PrometheusExporters: "enabled" },
      "/settings/exporters/targets": {
        node: `http://127.0.0.1:${exporterPort}/metrics`,
      },
      "/settings/exporters/targets/dead": {
        url: `http://127.0.0.1:${deadPort}/metrics`,
        timeout: "2",
      },
    });
    admin = await login("admin", "default-password");
    metrics = await login("metrics", "metrics-password");
    client = await login("client", "client-password");
  });

  afterAll(async () => {
    await nscp?.stop();
    exporter?.kill();
  });

  it("serves an exporter's metrics to the metrics role", async () => {
    const res = await scrape("node", metrics).expect(200);
    expect(res.headers["content-type"]).toMatch(/^text\/plain; version=0\.0\.4/);
    expect(res.text).toMatch(/^fake_exporter_up 1$/m);
    expect(res.text).toMatch(/^# TYPE fake_exporter_up gauge$/m);
    expect(metricOf(res.text, "fake_exporter_pid")).toBe(exporter?.pid);
  });

  it("passes the scraper's Accept on, and the exporter's Content-Type back", async () => {
    const res = await get("/api/v2/exporters/node/metrics", metrics)
      .set("Accept", "application/openmetrics-text;version=1.0.0,text/plain;q=0.5")
      .buffer(true)
      .parse((r, done) => {
        let data = "";
        r.setEncoding("utf8");
        r.on("data", (c: string) => (data += c));
        r.on("end", () => done(null, data));
      })
      .expect(200);
    expect(res.headers["content-type"]).toMatch(/^application\/openmetrics-text; version=1\.0\.0/);
    expect(res.body as string).toMatch(/# EOF\n$/);
  });

  it("asks the exporter for text when the scraper prefers protobuf", async () => {
    const res = await get("/api/v2/exporters/node/metrics", metrics)
      .set(
        "Accept",
        "application/vnd.google.protobuf;proto=io.prometheus.client.MetricFamily;encoding=delimited;q=0.6,text/plain;version=0.0.4;q=0.4",
      )
      .buffer(true)
      .expect(200);
    expect(res.headers["content-type"]).toMatch(/^text\/plain; version=0\.0\.4/);
  });

  it("refuses a caller without exporters.get", async () => {
    await get("/api/v2/exporters/node/metrics", client).expect(403);
    await request(REST_URL).get("/api/v2/exporters/node/metrics").trustLocalhost(true).expect(403);
  });

  it("keeps the list of exporters from a role that only scrapes", async () => {
    await get("/api/v2/exporters", metrics).expect(403);
    const res = await get("/api/v2/exporters", admin).expect(200);
    expect(res.body).toEqual([
      {
        name: "dead",
        url: `http://127.0.0.1:${deadPort}/metrics`,
        timeout: 2,
        metrics: "/api/v2/exporters/dead/metrics",
      },
      {
        name: "node",
        url: `http://127.0.0.1:${exporterPort}/metrics`,
        timeout: 10,
        metrics: "/api/v2/exporters/node/metrics",
      },
    ]);
  });

  it("answers 404 for an exporter that is not configured and 400 for a name that is not one", async () => {
    await get("/api/v2/exporters/nosuch/metrics", metrics).expect(404);
    await get("/api/v2/exporters/a.b/metrics", metrics).expect(400);
    await get("/api/v2/exporters/--help/metrics", metrics).expect(400);
  });

  it("answers 502 for an exporter that does not answer", async () => {
    const res = await scrape("dead", metrics).expect(502);
    expect(res.text).toMatch(/Exporter 'dead' could not be read/);
    // Where the exporter lives is for exporters.list, not for a scraper.
    expect(res.text).not.toContain(String(deadPort));
  });

  it("check_exporter is OK for an exporter that answers", async () => {
    const q = await executeQuery(admin, "check_exporter", { exporter: "node" });
    expect(messageOf(q)).toMatch(/node: \d+ lines in \d+ ms/);
    expect(q.result).toBe(OK);
  });

  it("check_exporter is CRITICAL for an exporter that does not answer", async () => {
    const q = await executeQuery(admin, "check_exporter", {});
    expect(q.result).toBe(CRITICAL);
    expect(messageOf(q)).toMatch(/dead: scrape failed: /);
  });

  it("check_exporter takes thresholds on the scrape", async () => {
    const q = await executeQuery(admin, "check_exporter", {
      exporter: "node",
      warning: "lines < 1000",
      critical: "none",
    });
    expect(messageOf(q)).toMatch(/node: /);
    expect(q.result).toBe(1);
  });

  it("reports the scrape time without being asked for a threshold", async () => {
    const q = await executeQuery(admin, "check_exporter", { exporter: "node" });
    expect(JSON.stringify(q)).toContain("node scrape_time");
  });

  it("picks up an exporter added to the settings at a reload, without a restart", async () => {
    await get("/api/v2/exporters/added/metrics", admin).expect(404);
    await putSettings(admin, "/settings/exporters/targets", {
      added: `http://127.0.0.1:${exporterPort}/metrics`,
      tls: "https://127.0.0.1:9100/metrics",
    });
    // Saved first: a reload re-reads the settings from disk.
    for (const command of ["save", "reload"]) {
      await request(REST_URL)
        .post("/api/v2/settings/command")
        .set("Authorization", `Bearer ${admin}`)
        .send({ command })
        .trustLocalhost(true)
        .expect(200);
    }
    // The reload is scheduled, and takes the listener and its sessions down
    // with it: keep asking, logging in again, until the exporter is served.
    const served = await until(async () => {
      try {
        admin = await login("admin", "default-password");
        const res = await scrape("added", admin);
        return res.status === 200;
      } catch {
        return false;
      }
    }, 60_000);
    expect(served).toBe(true);
    metrics = await login("metrics", "metrics-password");
  });

  // Added at the reload above. Left out of the list it would be a 404 and no
  // check would mention it.
  it("reports an exporter whose url it cannot use as down, with the reason", async () => {
    await scrape("tls", metrics).expect(502);
    const q = await executeQuery(admin, "check_exporter", { exporter: "tls" });
    expect(messageOf(q)).toMatch(/tls: .*https is not supported/);
    expect(q.result).toBe(CRITICAL);
  });

  it("does not start or stop the exporter", async () => {
    await nscp.stop();
    expect(await portOpen(exporterPort)).toBe(true);
  });
});

/**
 * The module loaded under an alias. Its settings move to the alias' section,
 * and the web server is told which module to serve with `exporters module`.
 */
maybeDescribe("PrometheusExporters under an alias", () => {
  let nscp: NscpInstance;
  let exporter: ChildProcess | undefined;
  let port = 0;
  let admin = "";

  const get = (url: string, key: string) =>
    request(REST_URL).get(url).set("Authorization", `Bearer ${key}`).trustLocalhost(true);

  beforeAll(async () => {
    port = await freePort();
    exporter = spawn(process.execPath, [FAKE, String(port)], { stdio: "ignore" });
    expect(await until(() => portOpen(port))).toBe(true);
    nscp = new NscpInstance();
    await setupRestNscp(nscp, {
      "/modules": { second: "PrometheusExporters" },
      "/settings/WEB/server": { "exporters module": "second" },
      "/settings/second/targets": {
        aliased: `http://127.0.0.1:${port}/metrics`,
      },
      // The default section belongs to a module that is not loaded here.
      "/settings/exporters/targets": {
        stray: `http://127.0.0.1:${port}/metrics`,
      },
    });
    const res = await request(REST_URL)
      .get("/api/v2/login")
      .auth("admin", "default-password")
      .trustLocalhost(true)
      .expect(200);
    admin = res.body.key as string;
  });

  afterAll(async () => {
    await nscp?.stop();
    exporter?.kill();
  });

  it("serves the exporter configured under the alias' section", async () => {
    const res = await get("/api/v2/exporters/aliased/metrics", admin)
      .set("Accept", "text/plain;version=0.0.4")
      .buffer(true)
      .expect(200);
    expect(res.text).toMatch(/^fake_exporter_up 1$/m);
  });

  it("leaves the default section alone", async () => {
    const list = await get("/api/v2/exporters", admin).expect(200);
    expect((list.body as { name: string }[]).map((e) => e.name)).toEqual(["aliased"]);
    await get("/api/v2/exporters/stray/metrics", admin).expect(404);
  });

  it("check_exporter reports the aliased module's exporter", async () => {
    const res = await executeQuery(admin, "check_exporter", {});
    expect(res.result).toBe(OK);
    expect(messageOf(res)).toMatch(/aliased/);
  });
});
