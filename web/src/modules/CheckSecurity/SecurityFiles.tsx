// CheckSecurity's named paths: name = path. A caller's path=<name> (or file=)
// uses the path, whatever the access mode allows.
import KeyValueCard from "../kit/KeyValueCard.tsx";
import RunCheckButton from "../kit/RunCheckButton.tsx";
import ValueField from "../kit/ValueField.tsx";
import { SECURITY_FILES } from "./security.ts";
import { useStagedSettings } from "../kit/staging.ts";

export default function SecurityFiles() {
  const { stored } = useStagedSettings();
  const rows = (stored ?? [])
    .filter((s) => s.path === SECURITY_FILES && s.key !== "")
    .map((s) => ({ key: s.key, value: s.value }))
    .sort((a, b) => a.key.localeCompare(b.key));
  return (
    <KeyValueCard
      collectionPath={SECURITY_FILES}
      title="Named paths"
      subheader="Files and folders callers use by name (path=<name> or file=<name>), whatever the access setting allows."
      noun="path"
      keyLabel="Name"
      keyHelp="What a caller passes as path= or file=."
      valueLabel="Path"
      emptyText="No named paths are defined."
      rows={rows}
      rowAction={(row) => (
        // By name, as a caller uses it: what the agent has loaded.
        <RunCheckButton
          query="check_file_security"
          args={[`path=${row.key}`]}
          note="Run by name, as the agent loaded it: a path saved since the last reload is not known yet."
        />
      )}
      problem={(_, v) => (v.trim() ? null : "Give the path.")}
      renderValue={(value, onChange) => (
        <ValueField
          label="Path"
          kind="text"
          value={value}
          onChange={onChange}
          help="A file or a folder: C:\ProgramData\app, /etc/myapp"
        />
      )}
    />
  );
}
