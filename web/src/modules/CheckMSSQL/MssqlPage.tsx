// The MSSQL page: which server, how the agent logs in, the fact sets and the metrics.
import { Alert, AlertTitle, FormControlLabel, Radio, RadioGroup, Stack } from "@mui/material";
import { useState } from "react";
import { readStored } from "../kit/changes.ts";
import { tableIni } from "../kit/keys.ts";
import PanelShell, { AdvancedSection, KeyField, PanelSection } from "../kit/PanelShell.tsx";
import { ProbeKeyField } from "../kit/ProbeField.tsx";
import RiskBanner from "../kit/RiskBanner.tsx";
import type { FieldSpec } from "../kit/socketServer.ts";
import { usePanel } from "../kit/usePanel.ts";
import {
  CALLER_NOTE,
  connectionStringRisk,
  loginOf,
  MSSQL_DRIVERS,
  MSSQL_ENCRYPT,
  MSSQL_FACTS,
  MSSQL_MODULE,
  MSSQL_PATH,
  MSSQL_TABLE,
  MssqlLogin,
  trustRisk,
} from "./mssql.ts";

type Connection = "fields" | "string";

export default function MssqlPage() {
  const panel = usePanel(MSSQL_MODULE, MSSQL_TABLE);
  const changes = panel.pending();
  const value = (key: string) => panel.value(MSSQL_PATH, key);
  const f = (s: FieldSpec, path = MSSQL_PATH) => (
    <KeyField
      key={`${path}/${s.key}`}
      panel={panel}
      path={path}
      k={s.key}
      label={s.label}
      kind={s.kind}
      help={s.help}
    />
  );
  const [connection, setConnection] = useState<Connection | null>(null);
  const [login, setLogin] = useState<MssqlLogin | null>(null);
  const shownConnection = connection ?? (value("connection string") ? "string" : "fields");
  const shownLogin = login ?? loginOf(value("user"), value("password"));
  const csRisk = connectionStringRisk(value("connection string"));
  const tRisk = trustRisk(value("trust server certificate"), value("connection string"));
  const advancedSet = ["timeout", "query timeout", "metrics interval"].filter(
    (k) => readStored(panel.stored, MSSQL_PATH, k) !== undefined,
  ).length;

  return (
    <PanelShell
      title="Microsoft SQL Server"
      subheader="Checks a SQL Server's health, databases and queries over ODBC (Windows)."
      panel={panel}
      changes={changes}
      problem={
        shownConnection === "string" && !value("connection string").trim()
          ? "Give the connection string, or build the connection from the fields."
          : null
      }
      test={{
        query: "check_mssql",
        what: "Connects with the saved settings and reads the server version: proves the server, driver and login.",
      }}
      ini={(stored, d) => tableIni(stored, MSSQL_MODULE, MSSQL_TABLE, d)}
    >
      <PanelSection title="Server">
        <RadioGroup
          row
          value={shownConnection}
          onChange={(e) => {
            const next = e.target.value as Connection;
            setConnection(next);
            // The connection string replaces every other field: leaving one
            // behind would keep it in charge.
            if (next === "fields") panel.set(MSSQL_PATH, "connection string", "");
          }}
        >
          <FormControlLabel value="fields" control={<Radio size="small" />} label="Server and database" />
          <FormControlLabel value="string" control={<Radio size="small" />} label="ODBC connection string" />
        </RadioGroup>
        {shownConnection === "fields" ? (
          <>
            <Stack direction={{ xs: "column", md: "row" }} spacing={2}>
              <ProbeKeyField
                panel={panel}
                path={MSSQL_PATH}
                k="hostname"
                label="Server"
                help="host, host\INSTANCE or host,port; the instances installed here are offered."
                probe="mssql.instances"
                module={MSSQL_MODULE}
                detail={(r) => [r.instance, r.version, r.edition].filter(Boolean).join(" · ")}
              />
              <ProbeKeyField
                panel={panel}
                path={MSSQL_PATH}
                k="database"
                label="Database"
                help="The login's default database when empty; the databases the saved connection sees are offered."
                probe="mssql.databases"
                module={MSSQL_MODULE}
                detail={(r) => [r.recovery_model, r.read_only === true ? "read-only" : ""].filter(Boolean).join(" · ")}
              />
            </Stack>
            {f({
              key: "driver",
              label: "ODBC driver",
              kind: { options: ["", ...MSSQL_DRIVERS] },
              help: "Empty picks the newest installed: ODBC Driver 18, 17, 13, 11, Native Client 11.0, then SQL Server. Driver 18 encrypts the connection, 17 and older do not.",
            })}
            {tRisk && <RiskBanner risk={tRisk} />}
            <Stack direction={{ xs: "column", md: "row" }} spacing={2}>
              {f({
                key: "trust server certificate",
                label: "Trust server certificate",
                kind: "bool",
                help: "Accept the server's certificate without checking it (TrustServerCertificate). Needed for SQL Server's self-generated certificate; ODBC Driver 11 and newer only.",
              })}
              {f({
                key: "encrypt",
                label: "Encrypt",
                kind: { options: MSSQL_ENCRYPT },
                help: "Empty leaves the driver's default (Driver 18: yes). strict needs Driver 18. ODBC Driver 11 and newer only.",
              })}
            </Stack>
          </>
        ) : (
          <>
            {csRisk && <RiskBanner risk={csRisk} />}
            {f({
              key: "connection string",
              label: "Connection string",
              kind: "text",
              help: "Used as written: server, database, driver and login below are ignored. Driver={ODBC Driver 18 for SQL Server};Server=db1;Trusted_Connection=yes;",
            })}
          </>
        )}
      </PanelSection>

      {shownConnection === "fields" && (
        <PanelSection title="Login">
          <Alert severity="info">
            <AlertTitle>{CALLER_NOTE.title}</AlertTitle>
            {CALLER_NOTE.reason}
          </Alert>
          <RadioGroup
            value={shownLogin}
            onChange={(e) => {
              const next = e.target.value as MssqlLogin;
              setLogin(next);
              if (next === "windows") {
                panel.set(MSSQL_PATH, "user", "");
                panel.set(MSSQL_PATH, "password", "");
              }
            }}
          >
            <FormControlLabel
              value="windows"
              control={<Radio size="small" />}
              label="Windows authentication, as the agent's service account (no password stored)"
            />
            <FormControlLabel value="sql" control={<Radio size="small" />} label="A SQL Server login" />
          </RadioGroup>
          {shownLogin === "sql" && (
            <Stack direction={{ xs: "column", md: "row" }} spacing={2}>
              {f({ key: "user", label: "User", kind: "text" })}
              {f({ key: "password", label: "Password", kind: "secret" })}
            </Stack>
          )}
        </PanelSection>
      )}

      <PanelSection title="Facts">
        {f(
          {
            key: "mssql",
            label: "Report the server",
            kind: "bool",
            help: "Version, edition and the like, as the mssql fact set; collected from the first round after start.",
          },
          MSSQL_FACTS,
        )}
        {f(
          {
            key: "mssql.databases",
            label: "Report its databases",
            kind: "bool",
            help: "Every database the login can see, as mssql.databases.",
          },
          MSSQL_FACTS,
        )}
      </PanelSection>

      <PanelSection title="Metrics">
        {f({
          key: "metrics",
          label: "Publish metrics",
          kind: "bool",
          help: "The engine counters of the server above (buffer cache hit ratio, page life expectancy, batch, compilation and lock rates), as the mssql metrics. Off by default. While on, the agent logs in and reads them every metrics interval for as long as it runs; a server it cannot read is retried less often.",
        })}
      </PanelSection>

      <AdvancedSection count={advancedSet}>
        <Stack direction={{ xs: "column", md: "row" }} spacing={2}>
          {f({ key: "timeout", label: "Login timeout (seconds)", kind: "number" })}
          {f({ key: "query timeout", label: "Query timeout (seconds)", kind: "number" })}
        </Stack>
        {f({
          key: "metrics interval",
          label: "Metrics interval (seconds)",
          kind: "number",
          help: "How often the mssql metrics read the engine counters (at least 10), while Publish metrics is on.",
        })}
      </AdvancedSection>
    </PanelShell>
  );
}
