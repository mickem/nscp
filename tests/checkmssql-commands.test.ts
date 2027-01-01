/**
 * Exercises the CheckMSSQL module end-to-end against the real nscp binary.
 *
 * Each case runs a one-shot client query — `nscp client --module CheckMSSQL
 * --boot --query <cmd> ...` — which loads the module, runs the check and prints
 * the Nagios-style result line. None of the commands read the background
 * collector, so no REST server is needed.
 *
 * Two blocks:
 *  - "contract" tests run everywhere on Windows (and on Linux under
 *    NSCP_TEST_MSSQL=1, see below): they assert the documented
 *    no-server behaviour (UNKNOWN + "Failed to connect to SQL Server ...") and
 *    REST-style single-token argument parsing, so they pass with and without a
 *    reachable SQL Server.
 *  - the docker-gated live block starts a SQL Server 2022 container and runs
 *    the commands for real over SQL authentication. If the installed ODBC
 *    driver cannot talk to SQL Server 2022 (ancient sqlsrv32-only hosts), the
 *    block relaxes to the connect-failure contract instead of failing. It
 *    also runs on Linux when NSCP_TEST_MSSQL=1 says unixODBC and Microsoft's
 *    driver are installed, and there it does not relax: the Windows CI
 *    runners cannot start a Linux container, so that run is the one that
 *    reads a real server.
 */
import request from "supertest";
import {
  NscpInstance,
  REST_URL,
  dockerOrSkip,
  GenericContainer,
  Wait,
  type StartedTestContainer,
  onWindows,
} from "@fixtures/index";

jest.setTimeout(600_000);

// Matches the module's stable error contract for unreachable servers.
const CONNECT_FAILED = /Failed to connect to SQL Server/;
// A check either produced a real status line or hit the connect contract.
const STATUS_OR_CONNECT_FAILED = /(^|\n)(OK|WARNING|CRITICAL)|Failed to connect to SQL Server/;

// Starts `web` (an instance configured with WEBServer and CheckMSSQL), logs
// in and returns a function scraping /api/v2/openmetrics as text.
async function openMetricsScraper(web: NscpInstance): Promise<() => Promise<string>> {
  web.start();
  await web.waitForPort(8443, { timeoutMs: 30_000 });
  const login = await request(REST_URL)
    .get("/api/v2/login")
    .auth("admin", "default-password")
    .trustLocalhost(true)
    .expect(200);
  const key = login.body.key;
  return async () => {
    const res = await request(REST_URL)
      .get("/api/v2/openmetrics")
      .set("Authorization", `Bearer ${key}`)
      .set("Accept", "application/openmetrics-text;version=1.0.0")
      .trustLocalhost(true)
      .buffer(true)
      .parse((r, callback) => {
        let data = "";
        r.on("data", (chunk: Buffer) => (data += chunk.toString()));
        r.on("end", () => callback(null, data));
      })
      .expect(200);
    return res.body as string;
  };
}

// Scrapes until `done` matches or `timeoutMs` passes; returns the last text.
async function scrapeUntil(
  scrape: () => Promise<string>,
  done: RegExp,
  timeoutMs: number,
): Promise<string> {
  let text = "";
  for (const deadline = Date.now() + timeoutMs; Date.now() < deadline;) {
    text = await scrape();
    if (done.test(text)) break;
    await new Promise((r) => setTimeout(r, 500));
  }
  return text;
}

const WEB_WITH_MSSQL = {
  "/modules": {
    WEBServer: "enabled",
    CheckMSSQL: "enabled",
  },
  "/settings/default": {
    "allowed hosts": "127.0.0.1,::1",
  },
  "/settings/WEB/server/users/admin": {
    role: "full",
    password: "default-password",
  },
  // The core asks every producer for metrics this often; the module's own
  // sampler keeps its `metrics interval`.
  "/settings/core": { "metrics interval": "1s" },
};

// Everywhere the module can load: Windows, and Linux where NSCP_TEST_MSSQL=1
// says unixODBC and a driver are installed (see the live block below).
const contractDescribe =
  onWindows || process.env.NSCP_TEST_MSSQL === "1" ? describe : describe.skip;

contractDescribe("CheckMSSQL contract (no SQL Server required)", () => {
  let nscp: NscpInstance;

  async function query(command: string, args: string[] = []): Promise<string> {
    const r = await nscp.run(
      ["client", "--module", "CheckMSSQL", "--boot", "--query", command, ...args],
      {
        allowFailure: true,
      },
    );
    return r.all ?? `${r.stdout}\n${r.stderr}`;
  }

  beforeAll(() => {
    nscp = new NscpInstance();
  });

  it("check_mssql reports the server state or the documented connect failure", async () => {
    const out = await query("check_mssql", ["timeout=5"]);
    expect(out).toMatch(STATUS_OR_CONNECT_FAILED);
  });

  it("check_mssql with a nonexistent driver hits the connect contract deterministically", async () => {
    // IM002 (driver not found) fails identically on every machine, no network involved.
    // A SQL login of the request's own: naming server= or driver= describes
    // a connection of the request's own, which never gets the configured
    // credentials (here, integrated authentication as the agent's account).
    const out = await query("check_mssql", [
      "server=localhost",
      "driver=No Such Driver 99",
      "user=nobody",
      "password=nothing",
    ]);
    expect(out).toMatch(/UNKNOWN|Failed to connect/);
    expect(out).toMatch(/Failed to connect to SQL Server 'localhost'/);
    // The Windows driver manager answers IM002; unixODBC takes the name for
    // a library path and says it cannot open it.
    expect(out).toMatch(onWindows ? /IM002/ : /IM002|Can't open lib 'No Such Driver 99'/);
  });

  it("refuses a connection the request names without its own SQL login", async () => {
    // Nothing configured, so the configured connection is integrated
    // authentication as the agent's account - which must not travel to a
    // server, driver or transport the request chose. Nothing is contacted,
    // which is why there is no "Failed to connect" here.
    for (const args of [
      ["server=attacker.invalid"],
      ["driver=SQL Server"],
      ["encrypt=no"],
      ["trust-cert=false"],
    ]) {
      const out = await query("check_mssql", args);
      expect(out).toMatch(/user= and password=/);
      expect(out).not.toMatch(CONNECT_FAILED);
    }
  });

  it("reaches a request's own server over TCP only, never a named pipe", async () => {
    // A named pipe is SMB, which authenticates as the agent's account
    // whatever SQL login the request brought.
    for (const server of [
      "np:\\\\attacker.invalid\\pipe\\sql\\query",
      "\\\\attacker.invalid\\pipe\\sql\\query",
    ]) {
      const out = await query("check_mssql", [
        `server=${server}`,
        "user=nobody",
        "password=nothing",
      ]);
      expect(out).toMatch(/named pipe/);
      expect(out).not.toMatch(CONNECT_FAILED);
    }
  });

  it("refuses an empty login, which would select integrated authentication", async () => {
    const out = await query("check_mssql", ["user=", "password="]);
    expect(out).toMatch(/integrated authentication/);
    expect(out).not.toMatch(CONNECT_FAILED);
  });

  it("does not take a connection string from the request", async () => {
    const out = await query("check_mssql", [
      "connection-string=Server=attacker.invalid;Trusted_Connection=yes;",
    ]);
    expect(out).not.toMatch(CONNECT_FAILED);
    expect(out).toMatch(/connection-string/);
  });

  it("refuses an encrypt value that would inject connection attributes", async () => {
    const out = await query("check_mssql", [
      "server=attacker.invalid",
      "user=nobody",
      "password=nothing",
      "encrypt=no;Trusted_Connection=yes",
    ]);
    expect(out).toMatch(/Invalid encrypt value/);
    expect(out).not.toMatch(CONNECT_FAILED);
  });

  it("lets a request with its own SQL login choose the server", async () => {
    // .invalid never resolves, so this is the connect contract, not the refusal.
    const out = await query("check_mssql", [
      "server=attacker.invalid",
      "user=nobody",
      "password=nothing",
      "timeout=2",
    ]);
    expect(out).not.toMatch(/user= and password=/);
    expect(out).toMatch(CONNECT_FAILED);
  });

  it("accepts REST-style single-token key=value arguments (valued boolean)", async () => {
    // trust-cert=true as one token is how REST passes booleans; bool_switch
    // would reject it with "does not take any arguments". trust-cert names a
    // connection of the request's own, so it brings a server and a login too.
    const out = await query("check_mssql", [
      "timeout=5",
      "server=localhost",
      "trust-cert=true",
      "user=nobody",
      "password=nothing",
    ]);
    expect(out).not.toMatch(/does not take any arguments/i);
    expect(out).toMatch(STATUS_OR_CONNECT_FAILED);
  });

  it("check_mssql_query without a query returns the documented error", async () => {
    const out = await query("check_mssql_query", []);
    expect(out).toMatch(/No query specified/);
  });

  it("check_mssql_databases parses its options and hits a server or the contract", async () => {
    const out = await query("check_mssql_databases", [
      "timeout=5",
      "warning=none",
      "critical=state = 'SUSPECT'",
    ]);
    expect(out).not.toMatch(/does not take any arguments|invalid expression/i);
    expect(out).toMatch(STATUS_OR_CONNECT_FAILED);
  });

  it("check_mssql_backup parses its options and hits a server or the contract", async () => {
    const out = await query("check_mssql_backup", [
      "timeout=5",
      "warning=none",
      "critical=full_age < 0",
    ]);
    expect(out).not.toMatch(/does not take any arguments|invalid expression/i);
    expect(out).toMatch(STATUS_OR_CONNECT_FAILED);
  });

  it("check_mssql_jobs parses its options and hits a server or the contract", async () => {
    const out = await query("check_mssql_jobs", ["timeout=5", "filter=enabled = 1"]);
    expect(out).not.toMatch(/does not take any arguments|invalid expression/i);
    expect(out).toMatch(STATUS_OR_CONNECT_FAILED);
  });

  it("check_mssql_blocking parses its options and hits a server or the contract", async () => {
    const out = await query("check_mssql_blocking", [
      "timeout=5",
      "warning=wait_time > 30s",
      "critical=wait_time > 5m",
    ]);
    expect(out).not.toMatch(/does not take any arguments|invalid expression/i);
    expect(out).toMatch(STATUS_OR_CONNECT_FAILED);
  });

  it("check_mssql_transactions parses its options and hits a server or the contract", async () => {
    const out = await query("check_mssql_transactions", [
      "timeout=5",
      "warning=transaction_age > 30m",
      "critical=is_idle = 1 and transaction_age > 1h",
    ]);
    expect(out).not.toMatch(/does not take any arguments|invalid expression/i);
    expect(out).toMatch(STATUS_OR_CONNECT_FAILED);
  });

  it("check_mssql_integrity parses its options and hits a server or the contract", async () => {
    const out = await query("check_mssql_integrity", [
      "timeout=5",
      "warning=checkdb_age > 14d or checkdb_age = -1",
      "critical=suspect_pages > 0",
    ]);
    expect(out).not.toMatch(/does not take any arguments|invalid expression/i);
    expect(out).toMatch(STATUS_OR_CONNECT_FAILED);
  });

  it("check_mssql_tempdb parses its options and hits a server or the contract", async () => {
    const out = await query("check_mssql_tempdb", [
      "timeout=5",
      "warning=used_pct > 80",
      "critical=volume_free < 1.5G and volume_free >= 0",
    ]);
    expect(out).not.toMatch(/does not take any arguments|invalid expression/i);
    expect(out).toMatch(STATUS_OR_CONNECT_FAILED);
  });

  it("check_mssql_waits parses its options and hits a server or the contract", async () => {
    const out = await query("check_mssql_waits", [
      "timeout=5",
      "warning=work_queue > 0",
      "critical=signal_wait_pct > 50",
    ]);
    expect(out).not.toMatch(/does not take any arguments|invalid expression/i);
    expect(out).toMatch(STATUS_OR_CONNECT_FAILED);
  });

  it("check_mssql_availability_groups parses its options and hits a server or the contract", async () => {
    const out = await query("check_mssql_availability_groups", [
      "timeout=5",
      "warning=redo_queue > 500M",
      "critical=log_send_queue > 1G",
    ]);
    expect(out).not.toMatch(/does not take any arguments|invalid expression/i);
    expect(out).toMatch(STATUS_OR_CONNECT_FAILED);
  });

  it("check_mssql_counters parses its options and hits a server or the contract", async () => {
    const out = await query("check_mssql_counters", [
      "timeout=5",
      "warning=(hit_ratio >= 0 and hit_ratio < 95) or (page_life_expectancy >= 0 and page_life_expectancy < 300)",
      "critical=(hit_ratio >= 0 and hit_ratio < 85) or (page_life_expectancy >= 0 and page_life_expectancy < 60)",
    ]);
    expect(out).not.toMatch(/does not take any arguments|invalid expression/i);
    expect(out).toMatch(STATUS_OR_CONNECT_FAILED);
  });

  it("check_mssql_sessions parses its options and hits a server or the contract", async () => {
    const out = await query("check_mssql_sessions", [
      "timeout=5",
      "warning=sessions > 500",
      "critical=max_idle > 2h",
    ]);
    expect(out).not.toMatch(/does not take any arguments|invalid expression/i);
    expect(out).toMatch(STATUS_OR_CONNECT_FAILED);
  });

  it("publishes nothing by default: the metrics are opt-in", async () => {
    // With `metrics` left off no thread is started and nothing logs in to
    // SQL Server on the module's own initiative.
    const web = new NscpInstance();
    await web.configure({ ...WEB_WITH_MSSQL, "/settings/mssql": { timeout: "5" } });
    try {
      const scrape = await openMetricsScraper(web);
      // Long enough for a sampler to have connected, failed and said so.
      await new Promise((r) => setTimeout(r, 10_000));
      expect(await scrape()).not.toMatch(/^mssql_/m);
    } finally {
      await web.stop();
    }
  });

  it("publishes mssql_up with metrics = true", async () => {
    // The module samples the configured server (localhost, as the agent's
    // account) and says whether that worked. With a SQL Server here the
    // answer is 1, without one 0 - never silence.
    const web = new NscpInstance();
    await web.configure({
      ...WEB_WITH_MSSQL,
      "/settings/mssql": { timeout: "5", metrics: "true" },
    });
    try {
      const scrape = await openMetricsScraper(web);
      const text = await scrapeUntil(scrape, /^mssql_up [01]$/m, 60_000);
      expect(text).toMatch(/^# TYPE mssql_up gauge$/m);
      expect(text).toMatch(/^mssql_up [01]$/m);
      if (/^mssql_up 0$/m.test(text)) {
        // No read has succeeded: no counters, and never the check's -1.
        expect(text).not.toMatch(/^mssql_counters_/m);
      }
    } finally {
      await web.stop();
    }
  });
});

// Off Windows the module needs unixODBC and Microsoft's ODBC driver, which a
// package install does not bring: the job that installs them says so with
// NSCP_TEST_MSSQL=1. There the block must really reach the server - relaxing
// to the connect contract would leave every query below unread again.
const liveRequired = process.env.NSCP_TEST_MSSQL === "1";
const dockerDescribe = onWindows || liveRequired ? dockerOrSkip() : describe.skip;

dockerDescribe("CheckMSSQL live (SQL Server 2022 container)", () => {
  const SA_PASSWORD = "Nscp!Test2026";
  let nscp: NscpInstance;
  let container: StartedTestContainer;
  let server: string;
  // False when the host's ODBC driver cannot complete a handshake with SQL
  // Server 2022 (legacy sqlsrv32-only hosts): tests then assert the contract.
  let live = false;

  function connArgs(): string[] {
    return [`server=${server}`, "user=sa", `password=${SA_PASSWORD}`];
  }

  async function query(command: string, args: string[] = []): Promise<string> {
    const r = await nscp.run(
      ["client", "--module", "CheckMSSQL", "--boot", "--query", command, ...connArgs(), ...args],
      {
        allowFailure: true,
        timeout: 120_000,
      },
    );
    return r.all ?? `${r.stdout}\n${r.stderr}`;
  }

  beforeAll(async () => {
    nscp = new NscpInstance();
    container = await new GenericContainer("mcr.microsoft.com/mssql/server:2022-latest")
      .withEnvironment({ ACCEPT_EULA: "Y", MSSQL_SA_PASSWORD: SA_PASSWORD })
      .withExposedPorts(1433)
      .withWaitStrategy(Wait.forLogMessage(/SQL Server is now ready for client connections/))
      .start();
    server = `127.0.0.1,${container.getMappedPort(1433)}`;

    // The readiness log line precedes full recovery; retry until the health
    // check answers (or give up and fall back to the contract assertions).
    // An answer is not the end of recovery either: msdb can still be
    // RECOVERING and the startup sessions can still block each other, so keep
    // waiting for both to clear. `live` is set by the answer alone: a server
    // that never settles must fail the tests below, not relax them.
    const deadline = Date.now() + 120_000;
    let out = "";
    let settled = false;
    while (Date.now() < deadline) {
      if (!live) {
        out = await query("check_mssql", ["timeout=5"]);
        live = /^OK/m.test(out);
      }
      if (live) {
        out = await query("check_mssql_databases", ["timeout=5"]);
        if (/^OK.*databases are ONLINE/m.test(out)) {
          out = await query("check_mssql_blocking", ["timeout=5"]);
          settled = /^OK.*No blocked sessions/m.test(out);
        }
        if (settled) break;
      }
      // IM002 (driver not found) is the one permanently fatal case: this host
      // has no usable ODBC driver, so retrying cannot help - give up now and
      // relax to the contract assertions. Everything else is transient while
      // the container recovers (08001/08S01 handshake errors, login failures,
      // login timeouts) and must keep being retried until the deadline;
      // bailing out on those silently downgraded the entire live block to
      // "expect a connect failure", which is how a real threshold bug shipped.
      if (!live && /IM002/.test(out)) break;
      await new Promise((r) => setTimeout(r, 3_000));
    }
    if (live && !settled)
      console.warn(`[checkmssql] SQL Server answered but never finished starting up: ${out}`);
    if (!live && liveRequired)
      throw new Error(`NSCP_TEST_MSSQL=1 but the SQL Server container never answered: ${out}`);
    if (!live)
      console.warn(
        "[checkmssql] container not reachable over ODBC; live assertions relaxed to the connect contract",
      );
  });

  afterAll(async () => {
    await container?.stop();
  });

  it("check_mssql reports version, edition and uptime", async () => {
    const out = await query("check_mssql");
    if (!live) return expect(out).toMatch(CONNECT_FAILED);
    expect(out).toMatch(/^OK/m);
    expect(out).toMatch(/SQL Server 16\./); // 2022 = product version 16.x
    expect(out).toMatch(/uptime \d+s/);
  });

  it("check_mssql emits uptime perfdata when uptime is referenced", async () => {
    // Perfdata is only emitted for keywords referenced in an expression.
    const out = await query("check_mssql", ["warning=uptime < 0"]);
    if (!live) return expect(out).toMatch(CONNECT_FAILED);
    expect(out).toMatch(/_uptime'?=\d+s/);
  });

  it("check_mssql_query runs user SQL and exposes columns as keywords", async () => {
    const out = await query("check_mssql_query", [
      "query=SELECT name, database_id FROM sys.databases",
    ]);
    if (!live) return expect(out).toMatch(CONNECT_FAILED);
    expect(out).toMatch(/name=master/);
    expect(out).toMatch(/database_id=1/);
  });

  it("check_mssql_query skips leading row-count results in a batch", async () => {
    // Without SQLMoreResults the INSERT's row count is the "first result",
    // which has no columns, and the SELECT was silently dropped -> empty OK.
    const out = await query("check_mssql_query", [
      "query=CREATE TABLE #t(i int); INSERT INTO #t VALUES(1),(2); SELECT COUNT(*) AS n FROM #t;",
      "top-syntax=${status}: ${list}",
    ]);
    if (!live) return expect(out).toMatch(CONNECT_FAILED);
    expect(out).toMatch(/n=2/);
  });

  it("check_mssql_query reports a statement with no result set instead of a silent OK", async () => {
    const out = await query("check_mssql_query", ["query=DECLARE @i int = 1;"]);
    if (!live) return expect(out).toMatch(CONNECT_FAILED);
    expect(out).toMatch(/no result set/i);
    expect(out).not.toMatch(/^OK/m);
  });

  it("check_mssql_query thresholds on a returned column", async () => {
    const out = await query("check_mssql_query", [
      "query=SELECT COUNT(*) AS db_count FROM sys.databases",
      "critical=db_count < 1",
    ]);
    if (!live) return expect(out).toMatch(CONNECT_FAILED);
    expect(out).toMatch(/db_count=\d+/);
    expect(out).not.toMatch(/CRITICAL/);
  });

  it("check_mssql_databases reports all system databases ONLINE", async () => {
    const out = await query("check_mssql_databases");
    if (!live) return expect(out).toMatch(CONNECT_FAILED);
    expect(out).toMatch(/^OK/m);
    expect(out).toMatch(/All \d+ databases are ONLINE/);
  });

  it("check_mssql_databases reports growth headroom with size units", async () => {
    // The container's files are uncapped with autogrowth on, so headroom is
    // the (large, positive) volume free space and never trips these. The
    // `>= 0` guard excludes the -1 unknown sentinel. The built-in byte-size
    // type accepts both plain integers and fractional unit literals.
    const out = await query("check_mssql_databases", [
      "warning=data_headroom < 1.5K and data_headroom >= 0",
      "critical=log_headroom < 1K and log_headroom >= 0",
    ]);
    if (!live) return expect(out).toMatch(CONNECT_FAILED);
    expect(out).not.toMatch(/invalid expression|is not valid/i);
    expect(out).toMatch(/^OK/m);
    expect(out).toMatch(/master_data_headroom'?=\d+B/); // real volume-derived value
  });

  it("check_mssql_databases matches the -1 headroom sentinel exactly", async () => {
    // Volume stats work in the container, so nothing reports unknown: the
    // expression must parse and not fire.
    const out = await query("check_mssql_databases", [
      "warning=data_headroom = -1",
      "critical=none",
    ]);
    if (!live) return expect(out).toMatch(CONNECT_FAILED);
    expect(out).not.toMatch(/invalid expression|is not valid/i);
    expect(out).toMatch(/^OK/m);
  });

  it("check_mssql_databases collects headroom for extra perfdata without thresholds", async () => {
    const out = await query("check_mssql_databases", [
      "filter=name = 'master'",
      "warning=none",
      "critical=none",
      "perf-config=extra(data_headroom;log_headroom)",
    ]);
    if (!live) return expect(out).toMatch(CONNECT_FAILED);
    expect(out).toMatch(/^OK/m);
    expect(out).toMatch(/master_data_headroom'?=\d+B/);
    expect(out).toMatch(/master_log_headroom'?=\d+B/);
  });

  it("check_mssql_databases bounds headroom by the volume, counting it once", async () => {
    // Two regressions in one assertion, both about headroom that ignores the
    // disk. tempdb has one data file per core in a single filegroup on a single
    // volume, so counting each file's volume free space reported 8x the disk;
    // and a log file with unlimited growth still carries the engine's 2TB cap,
    // so reporting distance-to-cap claimed ~2.2TB of room on a ~924GB volume.
    // Both now report the volume's free space, so all three values agree.
    const out = await query("check_mssql_databases", [
      "warning=data_headroom < 1K and log_headroom < 1K",
      "critical=none",
    ]);
    if (!live) return expect(out).toMatch(CONNECT_FAILED);
    const value = (key: string): number => {
      const m = out.match(new RegExp(`'?${key}'?=(\\d+)B`));
      expect(m).not.toBeNull();
      return Number(m![1]);
    };
    const masterData = value("master_data_headroom");
    expect(masterData).toBeGreaterThan(0);
    // Same volume, so within rounding of each other rather than 8x / 2.2x off.
    expect(value("tempdb_data_headroom") / masterData).toBeCloseTo(1, 2);
    expect(value("master_log_headroom") / masterData).toBeCloseTo(1, 2);
  });

  it("check_mssql_databases emits size perfdata when size keywords are referenced", async () => {
    // Perfdata is emitted for variables referenced in expressions; type_size
    // keywords accept unit suffixes like 100G.
    const out = await query("check_mssql_databases", ["warning=data_size > 100G", "critical=none"]);
    if (!live) return expect(out).toMatch(CONNECT_FAILED);
    expect(out).toMatch(/master_data'?=\d+/);
  });

  it("check_mssql_backup goes CRITICAL on a never-backed-up server by default", async () => {
    const out = await query("check_mssql_backup");
    if (!live) return expect(out).toMatch(CONNECT_FAILED);
    // Fresh container: master/model/msdb have never been backed up (full_age = -1).
    expect(out).toMatch(/^CRITICAL/m);
  });

  it("check_mssql_backup is OK when thresholds are cleared and reports -1 for never", async () => {
    // full_age < -2 never triggers (minimum is -1) but references the keyword,
    // so its perfdata is emitted and shows the never-backed-up marker.
    const out = await query("check_mssql_backup", ["warning=none", "critical=full_age < -2"]);
    if (!live) return expect(out).toMatch(CONNECT_FAILED);
    expect(out).toMatch(/^OK/m);
    expect(out).toMatch(/_full_age'?=-1s/); // never-backed-up contract in perfdata
  });

  it("check_mssql_backup matches the -1 never sentinel exactly", async () => {
    // Regression guard: full_age is a type_custom_int_1 keyword with a
    // duration converter, so a negative literal goes through parse_time. If
    // parse_time hands "-1" to stox_as_time_sec it throws and the converter
    // silently yields 0, turning this into `full_age = 0` - which never fires
    // and would report a never-backed-up database as OK.
    const out = await query("check_mssql_backup", ["warning=none", "critical=full_age = -1"]);
    if (!live) return expect(out).toMatch(CONNECT_FAILED);
    expect(out).toMatch(/^CRITICAL/m);
    expect(out).not.toMatch(/Invalid time specification/);
  });

  it("check_mssql_backup ignores COPY_ONLY backups unless asked to include them", async () => {
    // A copy-only backup is not part of the scheduled restore chain, so it must
    // not make full_age look fresh and mask a failing backup job.
    await query("check_mssql_query", [
      "query=IF DB_ID('copydb') IS NULL CREATE DATABASE copydb;",
      "top-syntax=${status}",
    ]);
    await query("check_mssql_query", [
      "query=BACKUP DATABASE copydb TO DISK='/tmp/copydb_co.bak' WITH COPY_ONLY; SELECT 1 AS done;",
      "top-syntax=${status}",
    ]);

    const excluded = await query("check_mssql_backup", ["filter=name = 'copydb'"]);
    if (!live) return expect(excluded).toMatch(CONNECT_FAILED);
    // Still listed (the predicate is in the JOIN, not the WHERE) but counted as never.
    expect(excluded).toMatch(/^CRITICAL/m);
    expect(excluded).toMatch(/copydb/);
    expect(excluded).toMatch(/_full_age'?=-1s/);

    const included = await query("check_mssql_backup", [
      "filter=name = 'copydb'",
      "include-copy-only=true",
    ]);
    expect(included).toMatch(/^OK/m);
    expect(included).not.toMatch(/_full_age'?=-1s/);
  });

  it("check_mssql_databases with a filter that matches nothing returns UNKNOWN", async () => {
    // The #1499 shape: the default warn/crit on `state` are force-evaluated
    // with no database bound once nothing matched.
    const out = await query("check_mssql_databases", ["filter=name = 'nosuchdb-1499'"]);
    if (!live) return expect(out).toMatch(CONNECT_FAILED);
    expect(out).toMatch(/^UNKNOWN/m);
    expect(out).toMatch(/No databases found/);
  });

  it("check_mssql_backup with a filter that matches nothing returns UNKNOWN", async () => {
    const out = await query("check_mssql_backup", ["filter=name = 'nosuchdb-1499'"]);
    if (!live) return expect(out).toMatch(CONNECT_FAILED);
    expect(out).toMatch(/^UNKNOWN/m);
    expect(out).toMatch(/No databases found/);
  });

  it("check_mssql_jobs exposes is_running and keeps last_run_status for completed runs", async () => {
    const out = await query("check_mssql_jobs", [
      "warning=none",
      "critical=none",
      "filter=none",
      "detail-syntax=${name}: running=${is_running} status=${last_run_status}",
      "show-all",
    ]);
    if (!live) return expect(out).toMatch(CONNECT_FAILED);
    // The keyword must parse and render even when the Agent has no jobs.
    expect(out).not.toMatch(/Invalid expression|does not take any arguments/i);
  });

  it("check_mssql_jobs reports OK when no Agent jobs exist (empty-state contract)", async () => {
    // SQL Agent is disabled in the Linux container by default: sysjobs exists
    // and is empty, which must be OK, not an error (Express has no Agent either).
    const out = await query("check_mssql_jobs");
    if (!live) return expect(out).toMatch(CONNECT_FAILED);
    expect(out).toMatch(/^OK/m);
    expect(out).toMatch(/No enabled SQL Agent jobs/);
  });

  it("check_mssql_sessions reports the monitoring session itself", async () => {
    // The check's own connection is a user session, so at least one
    // (database, login) group always exists on a live server.
    const out = await query("check_mssql_sessions");
    if (!live) return expect(out).toMatch(CONNECT_FAILED);
    expect(out).toMatch(/^OK/m);
    expect(out).toMatch(/\/sa: \d+ sessions \(\d+ running\)/);
  });

  it("check_mssql_sessions emits session perfdata when referenced", async () => {
    const out = await query("check_mssql_sessions", ["warning=sessions > 500"]);
    if (!live) return expect(out).toMatch(CONNECT_FAILED);
    expect(out).toMatch(/^OK/m);
    expect(out).toMatch(/_sessions'?=\d+/);
  });

  it("check_mssql_sessions accepts time units on max_idle (REST-style token)", async () => {
    const out = await query("check_mssql_sessions", ["critical=max_idle > 12h"]);
    if (!live) return expect(out).toMatch(CONNECT_FAILED);
    expect(out).not.toMatch(/Invalid time specification|invalid expression/i);
    expect(out).toMatch(/^OK/m);
  });

  it("check_mssql_blocking reports OK with no blocked sessions", async () => {
    const out = await query("check_mssql_blocking");
    if (!live) return expect(out).toMatch(CONNECT_FAILED);
    expect(out).toMatch(/^OK/m);
    expect(out).toMatch(/No blocked sessions/);
  });

  it("check_mssql_blocking accepts time units and the blocker keywords", async () => {
    const out = await query("check_mssql_blocking", [
      "warning=wait_time > 30s and blocker_idle = 1",
      "critical=wait_time > 5m",
      "detail-syntax=${session_id} blocked by ${root_blocker}",
    ]);
    if (!live) return expect(out).toMatch(CONNECT_FAILED);
    expect(out).not.toMatch(/Invalid time specification|invalid expression/i);
    expect(out).toMatch(/^OK/m);
  });

  it("check_mssql_counters reports rates and emits perfdata by default", async () => {
    const out = await query("check_mssql_counters");
    if (!live) return expect(out).toMatch(CONNECT_FAILED);
    expect(out).toMatch(/^OK/m);
    expect(out).toMatch(/hit ratio/);
    // Default perf-config emits all counters without any threshold.
    expect(out).toMatch(/mssql_page_life_expectancy'?=\d+s/);
    expect(out).toMatch(/mssql_batch_requests'?=/);
    // The 1s sampling window ran: batch rate is a finite number, not -1.
    expect(out).not.toMatch(/mssql_batch_requests'?=-1/);
  });

  it("check_mssql_counters thresholds on the health keywords", async () => {
    // The keywords have to parse and evaluate; their values are whatever a
    // container seconds old has. Its buffer cache may not have been touched
    // yet, and hit_ratio is then -1 (unavailable, as documented) - so the
    // warning bound sits below that rather than at 0.
    const out = await query("check_mssql_counters", [
      "warning=hit_ratio < -1",
      "critical=page_life_expectancy < 0 or deadlocks > 1000",
    ]);
    if (!live) return expect(out).toMatch(CONNECT_FAILED);
    expect(out).not.toMatch(/invalid expression/i);
    expect(out).toMatch(/^OK/m);
  });

  it("check_mssql_counters reads the average latch wait", async () => {
    // Both latch counters exist on every instance, so the value is a real
    // average (0 on an idle container) and never the 'unknown' no-value marker.
    // Referencing the keyword in a threshold is what puts it in the perfdata.
    const out = await query("check_mssql_counters", [
      "warning=latch_wait_ms < 0",
      "critical=latch_wait_ms > 600000",
      "detail-syntax=latch wait ${latch_wait_ms}ms",
    ]);
    if (!live) return expect(out).toMatch(CONNECT_FAILED);
    expect(out).not.toMatch(/invalid expression/i);
    expect(out).toMatch(/^OK/m);
    expect(out).toMatch(/latch wait \d+ms/);
    expect(out).toMatch(/mssql_latch_wait_ms'?=\d+ms/);
  });

  it("check_mssql_availability_groups reports the documented no-AG contract", async () => {
    // The test container has no availability groups: the check must report
    // the documented OK + message, not an error or a skip.
    const out = await query("check_mssql_availability_groups");
    if (!live) return expect(out).toMatch(CONNECT_FAILED);
    expect(out).toMatch(/^OK/m);
    expect(out).toMatch(/No availability groups found/);
  });

  it("check_mssql_availability_groups honors empty-state for must-have-AG hosts", async () => {
    const out = await query("check_mssql_availability_groups", ["empty-state=critical"]);
    if (!live) return expect(out).toMatch(CONNECT_FAILED);
    expect(out).toMatch(/^CRITICAL/m);
    expect(out).toMatch(/No availability groups found/);
  });

  it("check_mssql_waits reports scheduler pressure and the wait profile", async () => {
    const out = await query("check_mssql_waits");
    if (!live) return expect(out).toMatch(CONNECT_FAILED);
    expect(out).toMatch(/^OK/m);
    expect(out).toMatch(/runnable tasks on \d+ schedulers/);
    // Default perf-config emits the whole wait profile without thresholds.
    expect(out).toMatch(/mssql_total_waits'?=/);
    expect(out).toMatch(/mssql_runnable_tasks'?=\d+/);
  });

  it("check_mssql_waits thresholds on scheduler pressure deterministically", async () => {
    // An idle container has no THREADPOOL starvation: work_queue is 0.
    const out = await query("check_mssql_waits", [
      "warning=work_queue > 0",
      "critical=runnable_tasks > 10000",
    ]);
    if (!live) return expect(out).toMatch(CONNECT_FAILED);
    expect(out).not.toMatch(/invalid expression/i);
    expect(out).toMatch(/^OK/m);
  });

  it("check_mssql_tempdb reports the space split and emits perfdata by default", async () => {
    const out = await query("check_mssql_tempdb");
    if (!live) return expect(out).toMatch(CONNECT_FAILED);
    expect(out).toMatch(/^OK/m);
    expect(out).toMatch(/tempdb \d+% used/);
    expect(out).toMatch(/tempdb_size'?=\d+B/);
    expect(out).toMatch(/tempdb_version_store'?=\d+B/);
    // The Linux container exposes volume stats: headroom is a real number.
    expect(out).toMatch(/tempdb_volume_free'?=\d+B/);
  });

  it("check_mssql_tempdb thresholds with size units deterministically", async () => {
    const out = await query("check_mssql_tempdb", [
      "warning=used_pct > 100",
      "critical=size > 10T",
    ]);
    if (!live) return expect(out).toMatch(CONNECT_FAILED);
    expect(out).not.toMatch(/invalid expression/i);
    expect(out).toMatch(/^OK/m);
  });

  it("check_mssql_tempdb matches the -1 volume_free sentinel exactly", async () => {
    // Built-in byte sizes accept the unknown sentinel as well as unit literals.
    // Working volume stats in the container must not match the sentinel.
    const out = await query("check_mssql_tempdb", [
      "warning=volume_free = -1",
      "critical=volume_free < 1G and volume_free >= 0",
    ]);
    if (!live) return expect(out).toMatch(CONNECT_FAILED);
    expect(out).not.toMatch(/invalid expression|is not valid/i);
    expect(out).toMatch(/^OK/m);
  });

  it("check_mssql_integrity warns on never-checked databases by default", async () => {
    // A fresh container has never run CHECKDB: checkdb_age = -1 must warn.
    const out = await query("check_mssql_integrity");
    if (!live) return expect(out).toMatch(CONNECT_FAILED);
    expect(out).toMatch(/^WARNING/m);
    expect(out).not.toMatch(/^CRITICAL/m); // no suspect pages on a fresh instance
  });

  it("check_mssql_integrity reports a fresh CHECKDB age after one runs", async () => {
    await query("check_mssql_query", [
      "query=DBCC CHECKDB('master') WITH NO_INFOMSGS; SELECT 1 AS done;",
      "top-syntax=${status}",
    ]);
    const out = await query("check_mssql_integrity", [
      "filter=name = 'master'",
      "warning=checkdb_age > 1h or checkdb_age < 0",
      "critical=suspect_pages > 0",
    ]);
    if (!live) return expect(out).toMatch(CONNECT_FAILED);
    expect(out).toMatch(/^OK/m);
    expect(out).toMatch(/master_checkdb_age'?=\d+s/); // a real, recent timestamp
  });

  it("check_mssql_integrity reads CHECKDB age for Unicode names containing quotes", async () => {
    if (!live) return expect(await query("check_mssql_integrity")).toMatch(CONNECT_FAILED);

    // The default container collation cannot represent these characters in a
    // varchar literal. The batched DBCC must preserve both Unicode and quotes.
    const name = "nscp_integrity_\u6570\u636e\u5e93_'\u6d4b\u8bd5";
    const literal = name.replace(/'/g, "''");
    const created = await query("check_mssql_query", [
      `query=CREATE DATABASE [${name}]; SELECT 1 AS done;`,
      "top-syntax=${status}",
    ]);
    expect(created).toMatch(/^OK/m);
    try {
      const checked = await query("check_mssql_query", [
        `query=DBCC CHECKDB(N'${literal}') WITH NO_INFOMSGS; SELECT 1 AS done;`,
        "top-syntax=${status}",
      ]);
      expect(checked).toMatch(/^OK/m);
      const out = await query("check_mssql_integrity", [
        `filter=name = str(${name})`,
        "warning=checkdb_age > 1h",
        "critical=checkdb_age < 0",
        "top-syntax=${status}: ${list}",
        "detail-syntax=age=${checkdb_age}",
      ]);
      expect(out).toMatch(/^OK: age=\d+/m);
      expect(out).not.toMatch(/batched DBCC DBINFO failed/i);
    } finally {
      const dropped = await query("check_mssql_query", [
        `query=DROP DATABASE [${name}]; SELECT 1 AS done;`,
        "top-syntax=${status}",
      ]);
      expect(dropped).toMatch(/^OK/m);
    }
  });

  it("check_mssql_integrity degrades per keyword without msdb or sysadmin", async () => {
    // The suspect_pages half used to live in the same query as the database
    // list, so a login that cannot reach msdb turned the whole check UNKNOWN.
    // Each half now degrades to its own sentinel and the check still answers.
    // The check has to run as the low-privilege login itself - sa bypasses the
    // DENY - and msdb's guest user grants access by default, hence the DENY.
    const setup = [
      "IF SUSER_ID('lowpriv') IS NULL CREATE LOGIN lowpriv WITH PASSWORD = 'L0wPriv!Pass', CHECK_POLICY = OFF;",
      "GRANT VIEW ANY DEFINITION TO lowpriv;",
      "USE msdb; DENY SELECT ON dbo.suspect_pages TO guest;",
      "SELECT 1 AS done;",
    ].join(" ");
    await query("check_mssql_query", [`query=${setup}`, "top-syntax=${status}"]);
    try {
      const r = await nscp.run(
        [
          "client",
          "--module",
          "CheckMSSQL",
          "--boot",
          "--query",
          "check_mssql_integrity",
          `server=${server}`,
          "user=lowpriv",
          "password=L0wPriv!Pass",
          "warning=none",
          "critical=none",
          "detail-syntax=${name}=${checkdb_age}/${suspect_pages}",
          "top-syntax=${status}: ${list}",
          "show-all",
        ],
        { allowFailure: true, timeout: 120_000 },
      );
      const out = r.all ?? `${r.stdout}\n${r.stderr}`;
      if (!live) return expect(out).toMatch(CONNECT_FAILED);
      expect(out).toMatch(/^OK/m); // not UNKNOWN: the check still answers
      expect(out).toMatch(/master=-?\d+\/-1/); // suspect_pages unknown, not a reassuring 0
      expect(out).toMatch(/=-2\//); // at least one database's CHECKDB age is unreadable
    } finally {
      await query("check_mssql_query", [
        "query=USE msdb; REVOKE SELECT ON dbo.suspect_pages TO guest; SELECT 1 AS done;",
        "top-syntax=${status}",
      ]);
    }
  });

  it("check_mssql_transactions reports OK when nothing is open", async () => {
    // The check excludes its own session, so an idle server reports the
    // empty-state contract.
    const out = await query("check_mssql_transactions");
    if (!live) return expect(out).toMatch(CONNECT_FAILED);
    expect(out).toMatch(/^OK/m);
    expect(out).not.toMatch(/invalid expression/i);
  });

  it("check_mssql_transactions accepts time units and the idle keyword", async () => {
    const out = await query("check_mssql_transactions", [
      "warning=is_idle = 1 and transaction_age > 5m",
      "critical=transaction_age > 2h",
      "detail-syntax=${session_id}: ${transaction_name} ${request_age}",
    ]);
    if (!live) return expect(out).toMatch(CONNECT_FAILED);
    expect(out).not.toMatch(/Invalid time specification|invalid expression/i);
    expect(out).toMatch(/^OK/m);
  });

  it("rejects a wrong SA password with the connect contract (SQL auth path)", async () => {
    const r = await nscp.run(
      [
        "client",
        "--module",
        "CheckMSSQL",
        "--boot",
        "--query",
        "check_mssql",
        `server=${server}`,
        "user=sa",
        "password=WrongPassword1!",
        "timeout=5",
      ],
      { allowFailure: true, timeout: 120_000 },
    );
    const out = r.all ?? `${r.stdout}\n${r.stderr}`;
    expect(out).toMatch(CONNECT_FAILED);
  });

  it("publishes the mssql fact set from the configured connection", async () => {
    // The facts producer has no request to take credentials from, so this
    // instance is pointed at the container through [/settings/mssql] and
    // read over REST from an `nscp test`.
    const web = new NscpInstance();
    await web.configure({
      "/modules": {
        WEBServer: "enabled",
        CheckMSSQL: "enabled",
      },
      "/settings/default": {
        "allowed hosts": "127.0.0.1,::1",
      },
      "/settings/WEB/server/users/admin": {
        role: "full",
        password: "default-password",
      },
      "/settings/mssql": {
        hostname: server,
        user: "sa",
        password: SA_PASSWORD,
      },
      "/settings/mssql/facts": {
        mssql: "true",
        "mssql.databases": "true",
      },
    });
    try {
      web.start();
      await web.waitForPort(8443, { timeoutMs: 30_000 });
      const login = await request(REST_URL)
        .get("/api/v2/login")
        .auth("admin", "default-password")
        .trustLocalhost(true)
        .expect(200);
      const key = login.body.key;
      // Collect now: the startup round may still be running.
      const response = await request(REST_URL)
        .post("/api/v2/facts/commands/refresh")
        .set("Authorization", `Bearer ${key}`)
        .trustLocalhost(true)
        .expect(200);
      expect(response.body.enabled).toContain("mssql");
      // `live` was decided at the end of the readiness loop; a server that
      // was still recovering then can be up by now, so ask it again rather
      // than assert on a stale answer.
      const up = live || /^OK/m.test(await query("check_mssql", ["timeout=5"]));
      if (!up) {
        // No usable ODBC driver, or a server still down: the set is claimed
        // and the reason reported, in the words the checks use.
        expect(response.body.facts.mssql).toBeUndefined();
        return expect(response.body.errors.mssql).toMatch(CONNECT_FAILED);
      }
      expect(response.body.errors.mssql).toBeUndefined();
      const mssql = response.body.facts.mssql;
      expect(mssql.version).toMatch(/^16\./); // 2022 = product version 16.x
      expect(mssql.server_name).toBeTruthy();
      expect(mssql.edition).toBeTruthy();
      expect(["standard", "enterprise", "express", "personal"]).toContain(mssql.engine_edition);
      expect(["windows", "mixed"]).toContain(mssql.authentication);
      expect(typeof mssql.clustered).toBe("boolean");
      // Inventory, not monitoring - and never the configuration: no uptime,
      // and nothing from [/settings/mssql].
      expect(
        Object.keys(mssql).filter((k) => /uptime|user|password|driver|connection/.test(k)),
      ).toEqual([]);

      const databases: Record<string, any>[] = mssql.databases;
      expect(Array.isArray(databases)).toBe(true);
      const ids = databases.map((d) => d.id);
      expect(new Set(ids).size).toEqual(ids.length);
      expect([...ids].sort()).toEqual(ids);
      expect(ids).toEqual(expect.arrayContaining(["master", "model", "msdb", "tempdb"]));
      const master = databases.find((d) => d.id === "master");
      expect(master!.recovery_model).toEqual("SIMPLE");
      expect(master!.collation).toBeTruthy();
      expect(master!.compatibility_level).toBeGreaterThan(0);
      expect(master!.create_date).toMatch(/^\d{4}-\d{2}-\d{2}$/);
      for (const database of databases) {
        // No state, no data or log size: those change every round and
        // belong to check_mssql_databases.
        expect(Object.keys(database).filter((k) => /state|size|bytes/.test(k))).toEqual([]);
      }
    } finally {
      await web.stop();
    }
  });

  it("publishes the engine counters on /api/v2/openmetrics", async () => {
    const web = new NscpInstance();
    await web.configure({
      ...WEB_WITH_MSSQL,
      "/settings/mssql": {
        hostname: server,
        user: "sa",
        password: SA_PASSWORD,
        metrics: "true",
        // The minimum: a rate needs two reads.
        "metrics interval": "10",
      },
    });
    try {
      const scrape = await openMetricsScraper(web);
      const up = live || /^OK/m.test(await query("check_mssql", ["timeout=5"]));
      if (!up) {
        // No usable ODBC driver, or a server still down: down is said, and
        // no counter is made up.
        const text = await scrapeUntil(scrape, /^mssql_up 0$/m, 60_000);
        expect(text).toMatch(/^mssql_up 0$/m);
        return expect(text).not.toMatch(/^mssql_counters_/m);
      }
      // The first read: point-in-time values. The second, an interval later:
      // the rates.
      const text = await scrapeUntil(scrape, /^mssql_counters_batch_requests /m, 90_000);
      expect(text).toMatch(/^mssql_up 1$/m);
      expect(text).toMatch(/^# UNIT mssql_last_success_age_seconds seconds$/m);
      expect(text).toMatch(/^# TYPE mssql_counters_page_life_expectancy_seconds gauge$/m);
      expect(text).toMatch(/^mssql_counters_page_life_expectancy_seconds \d+$/m);
      expect(text).toMatch(/^# TYPE mssql_counters_batch_requests gauge$/m);
      expect(text).toMatch(/^mssql_counters_batch_requests \d/m);
      expect(text).toMatch(/^mssql_counters_lazy_writes \d/m);
      expect(text).toMatch(/^mssql_counters_latch_wait_milliseconds \d/m);
      // Unavailable is no series, never the check's -1.
      expect(text).not.toMatch(/^mssql_counters_\S+ -1$/m);
      expect(text).not.toContain(SA_PASSWORD);
    } finally {
      await web.stop();
    }
  });
});
