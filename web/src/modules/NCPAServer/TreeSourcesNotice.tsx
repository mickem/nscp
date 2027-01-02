// Says whether what the built-in tree is answered from is there - the system
// module, CheckDisk, CheckSecurity and the `os` and `storage.volumes` facts - and
// switches the facts on when they are off. The facts keys belong to the other
// modules, so this writes their settings rather than staging them with the page's own.
import { Alert, AlertTitle, Button, Stack } from "@mui/material";
import { useState } from "react";
import { useGetModulesQuery, useGetSettingsDescriptionsQuery, useUpdateSettingsMutation } from "../../api/api.ts";
import { treeSources } from "./ncpa.ts";

export default function TreeSourcesNotice() {
  const { data: descriptions } = useGetSettingsDescriptionsQuery();
  // Which modules the build has: a build may leave CheckDisk out.
  const { data: modules } = useGetModulesQuery({ all: true });
  const [updateSettings] = useUpdateSettingsMutation();
  const [busy, setBusy] = useState(false);
  if (descriptions === undefined) return null;
  const state = treeSources(
    descriptions,
    modules?.map((m) => m.id),
  );
  const facts = state.osFactsOff;
  const volumes = state.volumeFactsOff;

  if (!state.systemMissing && !state.usersMissing && !state.diskMissing && facts === null && volumes === null) {
    return (
      <Alert severity="success" variant="outlined">
        cpu, memory, interface, services, processes and system are answered by CheckSystem's checks and os facts, disk
        by CheckDisk, user by CheckSecurity.
      </Alert>
    );
  }

  const collect = async (path: string, key: string) => {
    setBusy(true);
    try {
      await updateSettings({ path, key, value: "true" }).unwrap();
    } finally {
      setBusy(false);
    }
  };
  return (
    <Stack spacing={1}>
      {state.systemMissing && (
        <Alert severity="warning" role="alert">
          <AlertTitle>No system module is loaded</AlertTitle>
          cpu, memory, interface, services, processes and system are answered by CheckSystem's checks and facts. Load
          it, or run nscp ncpa install, which enables it.
        </Alert>
      )}
      {state.diskMissing && (
        <Alert severity="warning" role="alert">
          <AlertTitle>CheckDisk is not loaded</AlertTitle>
          disk is answered by its check_drivesize. Load it, or run nscp ncpa install, which enables it.
        </Alert>
      )}
      {state.usersMissing && (
        <Alert severity="warning" role="alert">
          <AlertTitle>CheckSecurity is not loaded</AlertTitle>
          user is answered by its check_users. Load it, or run nscp ncpa install, which enables it.
        </Alert>
      )}
      {facts !== null && (
        <Alert
          severity="warning"
          role="alert"
          action={
            <Button color="inherit" size="small" disabled={busy} onClick={() => void collect(facts.path, "os")}>
              Collect OS facts
            </Button>
          }
        >
          <AlertTitle>system shows only part of what it can</AlertTitle>
          Its operating system values (system, release or version, machine, processor) come from CheckSystem's os facts,
          which are not collected. The change takes effect when the configuration is saved and reloaded.
        </Alert>
      )}
      {volumes !== null && (
        <Alert
          severity="info"
          action={
            <Button
              color="inherit"
              size="small"
              disabled={busy}
              onClick={() => void collect(volumes.path, "storage.volumes")}
            >
              Collect volume facts
            </Button>
          }
        >
          A disk shows no opts, max_file_length and max_path_length: they come from CheckDisk's volume facts, which are
          not collected. The change takes effect when the configuration is saved and reloaded.
        </Alert>
      )}
    </Stack>
  );
}
