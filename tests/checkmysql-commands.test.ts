/**
 * Exercises the CheckMySQL module end-to-end against a real MariaDB server
 * started with testcontainers.
 *
 * Each case runs a one-shot client query — `nscp client --module CheckMySQL
 * --boot --query <cmd> ...` — which passes k=v as single tokens (same as
 * REST), so this exercises the same argument parsing the REST API uses.
 * Output is the raw Nagios "message|perfdata" line without a status-word
 * prefix.
 *
 * The module is optional (it needs MariaDB Connector/C at build time), so the
 * suite skips itself when the binary was built without it. It also needs a
 * docker daemon for the server container (NSCP_SKIP_DOCKER=1 skips).
 */
import request from "supertest";
import { NscpInstance, REST_URL, hasModule } from "@fixtures/index";
import { dockerOrSkip, GenericContainer, Wait, type StartedTestContainer } from "./src/docker";

jest.setTimeout(300_000);

const ROOT_PASSWORD = "nscp-integration-test";

// Built where MariaDB Connector/C was found, and loadable only where its
// runtime DLL sits next to nscp.exe (see hasModule).
function moduleBuilt(): boolean {
  return hasModule("CheckMySQL", ["libmariadb.dll"]);
}

dockerOrSkip()("CheckMySQL commands", () => {
  let nscp: NscpInstance;
  let mariadb: StartedTestContainer | undefined;
  let host = "";
  let port = 0;

  /** Run a CheckMySQL query and return the combined output. */
  async function query(command: string, args: string[] = []): Promise<string> {
    const r = await nscp.run(
      ["client", "--module", "CheckMySQL", "--boot", "--query", command, ...args],
      {
        allowFailure: true,
      },
    );
    return r.all ?? `${r.stdout}\n${r.stderr}`;
  }

  /** Connection arguments for the containerized server. */
  function conn(): string[] {
    return [`host=${host}`, `port=${port}`, "user=root", `password=${ROOT_PASSWORD}`];
  }

  beforeAll(async () => {
    if (!moduleBuilt()) return; // cases below turn into cheap no-ops via guards
    nscp = new NscpInstance();
    // The mariadb entrypoint starts a bootstrap server first; "ready for
    // connections" only counts when the real server (with networking) is up,
    // which is the second occurrence.
    mariadb = await new GenericContainer("mariadb:11")
      .withEnvironment({ MARIADB_ROOT_PASSWORD: ROOT_PASSWORD })
      .withExposedPorts(3306)
      .withWaitStrategy(Wait.forLogMessage(/ready for connections/, 2))
      .start();
    host = mariadb.getHost();
    port = mariadb.getMappedPort(3306);
  });

  afterAll(async () => {
    await mariadb?.stop();
  });

  it("check_mysql reports a healthy server with flavor, uptime and connections", async () => {
    if (!moduleBuilt()) return;
    const out = await query("check_mysql", conn());
    expect(out).toMatch(/mariadb \d+\.\d+.*MariaDB/i);
    expect(out).toMatch(/uptime \d+s/);
    expect(out).toMatch(/connections \d+\/\d+ \(\d+%\)/);
  });

  it("check_mysql uptime threshold trips and emits perf data", async () => {
    if (!moduleBuilt()) return;
    // The container started seconds ago, so warning on "< 1000d" must trip.
    const out = await query("check_mysql", [...conn(), "warning=uptime < 1000d"]);
    expect(out).toMatch(/^WARNING/m);
    expect(out).toMatch(/uptime'?=\d+s/);
  });

  it("check_mysql accepts tls=true as a valued boolean (REST k=v token path)", async () => {
    if (!moduleBuilt()) return;
    // The container may or may not speak TLS; the regression under test is the
    // argument parsing (bool_switch would reject the k=v form outright).
    const out = await query("check_mysql", [...conn(), "tls=true"]);
    expect(out).not.toMatch(/does not take any arguments/i);
  });

  it("check_mysql_query exposes result columns as keywords with thresholds", async () => {
    if (!moduleBuilt()) return;
    const out = await query("check_mysql_query", [
      ...conn(),
      "query=SELECT COUNT(*) AS tables_count FROM information_schema.tables",
      "critical=tables_count > 5",
      "detail-syntax=tables=%(tables_count)",
      "top-syntax=${list}",
      // Like CheckWMI/CheckMSSQL, generic query checks emit perf data only
      // once a perf-syntax is chosen (there is no meaningful default alias).
      "perf-syntax=tables",
    ]);
    // information_schema alone holds far more than 5 tables.
    expect(out).toMatch(/tables=\d\d+/);
    expect(out).toMatch(/'tables_counttables'=\d+;;5/); // perf data from the threshold; no warning, so that field stays empty
  });

  it("check_mysql_query rejects a missing query with a clear message", async () => {
    if (!moduleBuilt()) return;
    const out = await query("check_mysql_query", conn());
    expect(out).toMatch(/No query specified/);
  });

  it("rejects bad credentials with the connect-failure contract", async () => {
    if (!moduleBuilt()) return;
    const out = await query("check_mysql", [
      `host=${host}`,
      `port=${port}`,
      "user=root",
      "password=wrong",
    ]);
    expect(out).toMatch(/Failed to connect to MySQL server/);
    expect(out).toMatch(/Access denied/);
  });

  it("reports an unreachable server distinctly", async () => {
    if (!moduleBuilt()) return;
    const out = await query("check_mysql", [
      "host=127.0.0.1",
      "port=1",
      "user=root",
      "password=wrong",
      "timeout=2",
    ]);
    expect(out).toMatch(/Failed to connect to MySQL server '127\.0\.0\.1:1'/);
  });

  it("check_mysql_query show-query prints the query without running it or the password", async () => {
    if (!moduleBuilt()) return;
    // The statement would create a table if it ran.
    const out = await query("check_mysql_query", [
      ...conn(),
      "query=CREATE TABLE mysql.show_query_ran (id INT)",
      "warning=id > 1",
      "show-query",
    ]);
    expect(out).toContain('"query=CREATE TABLE mysql.show_query_ran (id INT)" ');
    expect(out).toContain('"warning=id > 1" ');
    expect(out).toContain('"password=***" ');
    expect(out).not.toContain(ROOT_PASSWORD);
    const tables = await query("check_mysql_query", [
      ...conn(),
      "query=SELECT COUNT(*) AS n FROM information_schema.tables WHERE table_name = 'show_query_ran'",
      "detail-syntax=n=%(n)",
    ]);
    expect(tables).toContain("n=0");
  });

  it("check_mysql_query show-query does not contact the server", async () => {
    if (!moduleBuilt()) return;
    const out = await query("check_mysql_query", [
      "host=127.0.0.1",
      "port=1",
      "timeout=2",
      "query=SELECT 1",
      "show-query",
    ]);
    expect(out).not.toMatch(/Failed to connect/);
    expect(out).toContain('"query=SELECT 1" ');
  });
});

/**
 * Target mode / inline mode: with credentials configured in [/settings/mysql],
 * a request that names its own host, port or tls is refused before anything
 * is contacted unless it brings its own user and password. No server is
 * needed - the point is that none is contacted - so this is not docker-gated.
 */
describe("CheckMySQL inline connections", () => {
  let nscp: NscpInstance;

  async function query(command: string, args: string[] = []): Promise<string> {
    const r = await nscp.run(
      ["client", "--module", "CheckMySQL", "--boot", "--query", command, ...args],
      {
        allowFailure: true,
      },
    );
    return r.all ?? `${r.stdout}\n${r.stderr}`;
  }

  beforeAll(async () => {
    if (!moduleBuilt()) return;
    nscp = new NscpInstance();
    await nscp.configure({
      "/modules": { CheckMySQL: "enabled" },
      "/settings/mysql": {
        hostname: "127.0.0.1",
        port: "1",
        user: "monitor",
        password: "configured-secret",
        timeout: "2",
      },
      "/settings/mysql/targets": { nowhere: "127.0.0.2:1" },
    });
  });

  it("refuses to send the configured password to a connection the request names", async () => {
    if (!moduleBuilt()) return;
    for (const [command, args] of [
      ["check_mysql", ["host=127.0.0.2"]],
      ["check_mysql", ["port=3306"]],
      ["check_mysql", ["tls=true"]],
      ["check_mysql_query", ["host=127.0.0.2", "query=SELECT 1"]],
    ] as const) {
      const out = await query(command, [...args]);
      expect(out).toMatch(/user= and password=/);
      expect(out).not.toMatch(/Failed to connect/);
      expect(out).not.toContain("configured-secret");
    }
  });

  it("lets a request with its own credentials choose the host", async () => {
    if (!moduleBuilt()) return;
    const out = await query("check_mysql", [
      "host=127.0.0.1",
      "port=1",
      "user=other",
      "password=its-own",
    ]);
    expect(out).not.toMatch(/user= and password=/);
    expect(out).toMatch(/Failed to connect to MySQL server '127\.0\.0\.1:1'/);
  });

  it("takes the configured credentials to a server listed in targets", async () => {
    if (!moduleBuilt()) return;
    const out = await query("check_mysql", ["target=nowhere"]);
    expect(out).toMatch(/Failed to connect to MySQL server '127\.0\.0\.2:1'/);
    const unknown = await query("check_mysql", ["target=elsewhere"]);
    expect(unknown).toMatch(/Unknown target 'elsewhere'/);
  });

  it("uses the configured connection when the request names none", async () => {
    if (!moduleBuilt()) return;
    const out = await query("check_mysql", ["database=app"]);
    expect(out).not.toMatch(/user= and password=/);
    expect(out).toMatch(/Failed to connect to MySQL server '127\.0\.0\.1:1'/);
  });
});

/**
 * The `mysql` fact set, read over REST from an `nscp test` pointed at the
 * containerized server through [/settings/mysql] - the only place a facts
 * round can take its credentials from.
 */
dockerOrSkip()("CheckMySQL facts", () => {
  let nscp: NscpInstance;
  let mariadb: StartedTestContainer | undefined;
  let key: string | undefined = undefined;

  beforeAll(async () => {
    if (!moduleBuilt()) return;
    mariadb = await new GenericContainer("mariadb:11")
      .withEnvironment({ MARIADB_ROOT_PASSWORD: ROOT_PASSWORD, MARIADB_DATABASE: "nscp_inventory" })
      .withExposedPorts(3306)
      .withWaitStrategy(Wait.forLogMessage(/ready for connections/, 2))
      .start();

    nscp = new NscpInstance();
    await nscp.configure({
      "/modules": {
        WEBServer: "enabled",
        CheckMySQL: "enabled",
      },
      "/settings/default": {
        "allowed hosts": "127.0.0.1,::1",
      },
      "/settings/WEB/server/users/admin": {
        role: "full",
        password: "default-password",
      },
      "/settings/mysql": {
        hostname: mariadb.getHost(),
        port: String(mariadb.getMappedPort(3306)),
        user: "root",
        password: ROOT_PASSWORD,
      },
      "/settings/mysql/facts": {
        mysql: "true",
        "mysql.databases": "true",
      },
    });
    nscp.start();
    await nscp.waitForPort(8443, { timeoutMs: 30_000 });
    await request(REST_URL)
      .get("/api/v2/login")
      .auth("admin", "default-password")
      .trustLocalhost(true)
      .expect(200)
      .then((response) => {
        key = response.body.key;
      });
  });

  afterAll(async () => {
    await nscp?.stop();
    await mariadb?.stop();
  });

  it("describes the server the way it describes itself, without its load or its credentials", async () => {
    if (!moduleBuilt()) return;
    // Collect now: the startup round may still be running.
    const response = await request(REST_URL)
      .post("/api/v2/facts/commands/refresh")
      .set("Authorization", `Bearer ${key}`)
      .trustLocalhost(true)
      .expect(200);
    expect(response.body.enabled).toContain("mysql");
    expect(response.body.errors.mysql).toBeUndefined();
    const mysql = response.body.facts.mysql;
    expect(mysql.flavor).toEqual("mariadb");
    expect(mysql.version).toMatch(/MariaDB/);
    // What the server reports about itself: its own port inside the
    // container, not the mapped one the agent connected to.
    expect(mysql.port).toEqual(3306);
    expect(mysql.hostname).toBeTruthy();
    expect(mysql.character_set).toBeTruthy();
    expect(mysql.architecture).toMatch(/^[a-z0-9_]+$/);
    // Inventory, not monitoring - and never the configuration: no uptime or
    // connection counts, and nothing from [/settings/mysql].
    expect(
      Object.keys(mysql).filter((k) => /uptime|connections|user|password|socket/.test(k)),
    ).toEqual([]);

    const databases: Record<string, any>[] = mysql.databases;
    expect(Array.isArray(databases)).toBe(true);
    const ids = databases.map((d) => d.id);
    expect(new Set(ids).size).toEqual(ids.length);
    expect([...ids].sort()).toEqual(ids);
    // System schemas are databases too, and the one the container created.
    expect(ids).toEqual(expect.arrayContaining(["information_schema", "mysql", "nscp_inventory"]));
    const created = databases.find((d) => d.id === "nscp_inventory");
    expect(created!.character_set).toBeTruthy();
    expect(created!.collation).toBeTruthy();
  });

  // The same databases, asked for on demand: the discovery probe reads them
  // over the configured connection and keeps nothing.
  it("answers the mysql.databases discovery probe from the configured connection", async () => {
    if (!moduleBuilt()) return;
    const response = await request(REST_URL)
      .post("/api/v2/discovery/mysql.databases")
      .set("Authorization", `Bearer ${key}`)
      .trustLocalhost(true)
      .expect(200);
    expect(response.body.module).toBe("CheckMySQL");
    const ids = response.body.records.map((r: { id: string }) => r.id);
    expect(ids).toEqual(expect.arrayContaining(["information_schema", "mysql", "nscp_inventory"]));
    const created = response.body.records.find((r: { id: string }) => r.id === "nscp_inventory");
    expect(created.collation).toBeTruthy();
  });
});
