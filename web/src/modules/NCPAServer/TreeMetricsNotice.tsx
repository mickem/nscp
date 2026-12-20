// Says whether the metrics the built-in tree is answered from are published,
// and sets them when they are not. The levels belong to the system module, so
// this writes its settings rather than staging them with the page's own.
import { Alert, AlertTitle, Button } from "@mui/material";
import { useState } from "react";
import { useGetSettingsDescriptionsQuery, useUpdateSettingsMutation } from "../../api/api.ts";
import { treeMetrics } from "./ncpa.ts";

export default function TreeMetricsNotice() {
  const { data: descriptions } = useGetSettingsDescriptionsQuery();
  const [updateSettings] = useUpdateSettingsMutation();
  const [busy, setBusy] = useState(false);
  if (descriptions === undefined) return null;
  const state = treeMetrics(descriptions);

  if (state.missing) {
    return (
      <Alert severity="warning" role="alert">
        <AlertTitle>No system module is loaded</AlertTitle>
        cpu, memory and system/uptime are answered from the metrics CheckSystem publishes. Load it, or run nscp ncpa
        install, which enables it.
      </Alert>
    );
  }
  if (state.fixes.length === 0) {
    return (
      <Alert severity="success" variant="outlined">
        The system module publishes cpu, mem and uptime in full, which is what cpu, memory and system are answered from.
      </Alert>
    );
  }

  const fix = async () => {
    setBusy(true);
    try {
      for (const f of state.fixes) await updateSettings({ path: f.path, key: f.key, value: "full" }).unwrap();
    } finally {
      setBusy(false);
    }
  };
  const what = state.fixes.map((f) => `${f.key} (${f.level})`).join(", ");
  return (
    <Alert
      severity="warning"
      role="alert"
      action={
        <Button color="inherit" size="small" disabled={busy} onClick={() => void fix()}>
          Publish in full
        </Button>
      }
    >
      <AlertTitle>Some nodes have no data to answer from</AlertTitle>
      cpu, memory and system/uptime are answered from the system module's metrics, and these sections are not published
      in full: {what}. The change takes effect when the configuration is saved and reloaded.
    </Alert>
  );
}
