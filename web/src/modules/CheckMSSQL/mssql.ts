// What the MSSQL page knows about CheckMSSQL's settings
// (modules/CheckMSSQL/CheckMSSQL.cpp, odbc_query.cpp).
import { fixed, KeyTable } from "../kit/keys.ts";
import type { Risk } from "../kit/RiskBanner.tsx";

export const MSSQL_MODULE = "CheckMSSQL";
export const MSSQL_PATH = "/settings/mssql";
export const MSSQL_FACTS = `${MSSQL_PATH}/facts`;
export const MSSQL_TARGETS = `${MSSQL_PATH}/targets`;

export const MSSQL_TABLE: KeyTable = {
  [MSSQL_PATH]: {
    hostname: { builtIn: fixed("localhost") },
    database: { builtIn: fixed("") },
    driver: { builtIn: fixed("") },
    user: { builtIn: fixed("") },
    password: { builtIn: fixed("") },
    "connection string": { builtIn: fixed("") },
    "trust server certificate": { builtIn: fixed("true") },
    encrypt: { builtIn: fixed("") },
    timeout: { builtIn: fixed("10") },
    "query timeout": { builtIn: fixed("30") },
    metrics: { builtIn: fixed("false") },
    "metrics interval": { builtIn: fixed("60") },
  },
  [MSSQL_FACTS]: {
    mssql: { builtIn: fixed("false") },
    "mssql.databases": { builtIn: fixed("false") },
  },
};

// Tried in this order when `driver` is empty (odbc_query.cpp).
export const MSSQL_DRIVERS = [
  "ODBC Driver 18 for SQL Server",
  "ODBC Driver 17 for SQL Server",
  "ODBC Driver 13 for SQL Server",
  "ODBC Driver 11 for SQL Server",
  "SQL Server Native Client 11.0",
  "SQL Server",
];

export type MssqlLogin = "windows" | "sql";

export function loginOf(user: string, password: string): MssqlLogin {
  return user === "" && password === "" ? "windows" : "sql";
}

// The values the agent accepts for `encrypt` (odbc_query.cpp,
// connection_option_error); empty leaves the driver's default.
export const MSSQL_ENCRYPT = ["", "yes", "no", "mandatory", "optional", "strict"];

const on = (v: string) => v.toLowerCase() === "true" || v === "1";

// What a check caller can and cannot do with this connection
// (resolve_request_mode in odbc_query.cpp).
export const CALLER_NOTE = {
  title: "Checks use this connection, or one the caller brings a login for",
  reason:
    "A check that names no server, driver, encrypt or trust-cert connects as configured here - with the login below, or Windows authentication as the agent's account. A check that names any of them must supply its own user and password: the login configured here is never sent to a server the caller chose. List other servers it may go to under Other servers; a check reaches one with target=<name>.",
};

export function trustRisk(trust: string, cs: string): Risk | null {
  if (cs.trim() !== "" || !on(trust)) return null;
  return {
    severity: "warning",
    title: "The server's certificate is not checked",
    reason:
      "Trust server certificate accepts any certificate, so a host that impersonates the server can collect the login. Turn it off once the instance has a certificate this host trusts.",
  };
}

export function connectionStringRisk(cs: string): Risk | null {
  return /(^|;)\s*(pwd|password)\s*=/i.test(cs)
    ? {
        severity: "warning",
        title: "The connection string holds a password",
        reason:
          "It is stored as written and shown to anyone who can read the settings. Prefer Windows authentication, or the separate user and password, which the settings store as a secret.",
      }
    : null;
}
