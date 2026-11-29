// CheckMySQL's named servers: name = host or host:port. A caller's
// target=<name> connects to that server with the credentials configured on
// the page (mysql_client.cpp, resolve_request_mode).
import KeyValueCard from "../kit/KeyValueCard.tsx";
import RunCheckButton from "../kit/RunCheckButton.tsx";
import ValueField from "../kit/ValueField.tsx";
import { useStagedSettings } from "../kit/staging.ts";
import { MYSQL_TARGETS } from "./mysql.ts";

export default function MysqlTargets() {
  const { stored } = useStagedSettings();
  const rows = (stored ?? [])
    .filter((s) => s.path === MYSQL_TARGETS && s.key !== "")
    .map((s) => ({ key: s.key, value: s.value }))
    .sort((a, b) => a.key.localeCompare(b.key));
  return (
    <KeyValueCard
      collectionPath={MYSQL_TARGETS}
      title="Other servers"
      subheader="Servers a check may reach with the login configured above, by name (target=<name>). A check that names a host of its own has to bring its own login."
      noun="server"
      keyLabel="Name"
      keyHelp="What a caller passes as target=."
      valueLabel="Server"
      emptyText="No other servers are defined: checks use the server configured above, or one they bring a login for."
      rows={rows}
      rowAction={(row) => (
        <RunCheckButton
          query="check_mysql"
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
          help="host or host:port, reached over TCP: db2.example.com:3307"
        />
      )}
    />
  );
}
