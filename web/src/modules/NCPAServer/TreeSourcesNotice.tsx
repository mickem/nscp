// Says whether what the built-in tree is answered from is there - the system
// module, CheckDisk, CheckSecurity and the `os` facts - and switches the facts on when
// they are off. The facts key belongs to the system module, so this writes its
// settings rather than staging them with the page's own.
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
  // The key is off because a variable of the agent says so: not ours to flip.
  const factsVariable =
    facts === null ? undefined : descriptions.find((d) => d.path === facts.path && d.key === "os")?.overridden_by;

  if (!state.systemMissing && !state.usersMissing && !state.diskMissing && facts === null) {
    return (
      <Alert severity="success" variant="outlined">
        cpu, memory, interface, services, processes and system are answered by CheckSystem's checks and os facts, disk
        by CheckDisk, user by CheckSecurity.
      </Alert>
    );
  }

  const collect = async (path: string) => {
    setBusy(true);
    try {
      await updateSettings({ path, key: "os", value: "true" }).unwrap();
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
            factsVariable ? undefined : (
              <Button color="inherit" size="small" disabled={busy} onClick={() => void collect(facts.path)}>
                Collect OS facts
              </Button>
            )
          }
        >
          <AlertTitle>system shows only part of what it can</AlertTitle>
          Its operating system values (system, release or version, machine, processor) come from CheckSystem's os facts,
          which are not collected.{" "}
          {factsVariable
            ? `They are switched off by the environment variable ${factsVariable}; change it and restart the agent.`
            : "The change takes effect when the configuration is saved and reloaded."}
        </Alert>
      )}
    </Stack>
  );
}
