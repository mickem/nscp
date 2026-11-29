// CheckMSSQL's named servers: name = server. A caller's target=<name> connects
// to that server with the login configured on the page (odbc_query.cpp,
// resolve_request_mode).
import KeyValueCard from "../kit/KeyValueCard.tsx";
import RunCheckButton from "../kit/RunCheckButton.tsx";
import ValueField from "../kit/ValueField.tsx";
import { useStagedSettings } from "../kit/staging.ts";
import { MSSQL_TARGETS } from "./mssql.ts";

export default function MssqlTargets() {
  const { stored } = useStagedSettings();
  const rows = (stored ?? [])
    .filter((s) => s.path === MSSQL_TARGETS && s.key !== "")
    .map((s) => ({ key: s.key, value: s.value }))
    .sort((a, b) => a.key.localeCompare(b.key));
  return (
    <KeyValueCard
      collectionPath={MSSQL_TARGETS}
      title="Other servers"
      subheader="Servers a check may reach with the login configured above, by name (target=<name>). A check that names a server of its own has to bring its own login."
      noun="server"
      keyLabel="Name"
      keyHelp="What a caller passes as target=."
      valueLabel="Server"
      emptyText="No other servers are defined: checks use the server configured above, or one they bring a login for."
      rows={rows}
      rowAction={(row) => (
        <RunCheckButton
          query="check_mssql"
          args={[`target=${row.key}`]}
          note="Run by name, as the agent loaded it: a server saved since the last reload is not known yet."
        />
      )}
      problem={(_, v) => (v.trim() ? null : "Give the server.")}
      renderValue={(value, onChange) => (
        <ValueField
          label="Server"
          kind="text"
          value={value}
          onChange={onChange}
          help="host, host\INSTANCE or host,port: DBSRV01\SQLEXPRESS"
        />
      )}
    />
  );
}
