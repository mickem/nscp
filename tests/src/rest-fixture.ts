/**
 * Shared setup for the REST API scenarios. Replaces the static
 * tests/rest/nsclient.ini that the old `npm run test` sub-project (and
 * its rest-launcher.test.ts wrapper) used to load.
 *
 * Each rest-*.test.ts scenario spins up its own NscpInstance and calls
 * `setupRestNscp(nscp)` in beforeAll, so test files stay independent
 * and the harness gives each one a clean port-8443 server with the same
 * baseline config (admin/client/legacy users, mock.lua script, alias
 * definitions).
 *
 * The historical INI lives in version control at the move's parent
 * commit if you need to diff against the source-of-truth.
 */
import { bundledLuaScript } from "./nscp";
import type { NscpInstance, SettingsTree } from "./nscp";

/** Base URL the supertest suites point at. */
export const REST_URL = "https://127.0.0.1:8443";

/**
 * Apply the REST scenarios' baseline config and start nscp on 8443.
 * Call from beforeAll(). The caller is responsible for `nscp.stop()`
 * in afterAll.
 */
export async function setupRestNscp(nscp: NscpInstance, extra?: SettingsTree): Promise<void> {
  await nscp.configure({
    "/modules": {
      CheckSystem: "disabled",
      WEBServer: "enabled",
      CheckHelpers: "enabled",
      LUAScript: "enabled",
    },
    "/settings/default": {
      password: "default-password",
      "allowed hosts": "127.0.0.1,::1",
    },
    "/settings/lua/scripts": {
      // The original nsclient.ini wrote `mock = mock.lua` and relied on
      // ${scripts} expanding correctly; per-test workdirs make that
      // unreliable, so we always pass the absolute path.
      mock: bundledLuaScript("mock"),
    },
    "/settings/WEB/server/roles": {
      view: "*",
      legacy: "legacy,login.get",
      full: "*",
      client:
        "public,info.get,info.get.version,queries.list,queries.get,queries.execute,aliases.list,login.get,modules.list",
      // The built-in `restricted` role: query execution without arguments,
      // the REST twin of NRPE's `allow arguments = false`.
      restricted: "public,queries.execute.noargs,aliases.list,login.get",
      // The built-in `monitoring` and `metrics` roles, copied verbatim from
      // WEBServer.cpp: the metrics endpoints are gated by `metrics.list` /
      // `openmetrics.list`, and a scraper gets a role that holds those two
      // and no `queries.execute`. `monitoring` also reads the facts inventory
      // (`facts.get`), but cannot make the producers collect (`facts.refresh`).
      monitoring:
        "public,queries.execute,aliases.list,login.get,metrics.list,openmetrics.list,facts.get,exporters.get",
      metrics: "public,metrics.list,openmetrics.list,login.get,exporters.get",
    },
    // CheckHelpers aliases used by the alias-endpoint and queries scenarios:
    // mock_alias is mapped to a real QUERY (so we can confirm QUERY_ALIAS
    // items are returned and that the underlying QUERY is not), and
    // echo_alias proves arguments survive the alias indirection.
    "/settings/check helpers/alias": {
      mock_alias: "mock_query",
      echo_alias: "check_warning message=hello",
    },
    "/settings/WEB/server/users/client": {
      role: "client",
      password: "client-password",
    },
    "/settings/WEB/server/users/legacy": {
      role: "legacy",
      password: "legacy-password",
    },
    "/settings/WEB/server/users/restricted": {
      role: "restricted",
      password: "restricted-password",
    },
    "/settings/WEB/server/users/monitoring": {
      role: "monitoring",
      password: "monitoring-password",
    },
    "/settings/WEB/server/users/metrics": {
      role: "metrics",
      password: "metrics-password",
    },
    // The admin password is set explicitly so the Jest suite's
    // auth("admin", "default-password") calls work. Pre-0.13 the
    // WEBServer overwrote it with /settings/default/password on every
    // boot; 0.13 removed that, so we now pin it here to match the
    // hard-coded literal in the test files. (It also used to be the only
    // thing keeping admin usable at all: "/modules" is written before the
    // shared password above, and the seed then left a row with a role and
    // no password. That is fixed and has a suite of its own,
    // web-admin-seed-order.test.ts, which runs without this pin.)
    "/settings/WEB/server/users/admin": {
      role: "full",
      password: "default-password",
    },
    "/settings/WEB/server/users/default-admin": {
      role: "full",
    },
  });

  // A suite that needs more than the baseline (another module, a second
  // instance of one) adds it on top; later keys win.
  if (extra) await nscp.configure(extra);

  // Every REST suite uses this one port and they run back to back, so make
  // sure the previous suite's agent has let go of it before starting ours -
  // otherwise we bind nothing and talk to a stranger.
  await nscp.waitForPortFree(8443, { timeoutMs: 30_000 });
  nscp.start();
  await nscp.waitForPort(8443, { timeoutMs: 30_000 });
}
