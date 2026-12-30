import { useGetSettingsStatusQuery, useSettingsCommandMutation } from "../../api/api.ts";
import { Alert, Box, Button, Stack } from "@mui/material";
import WarningIcon from "@mui/icons-material/Warning";
import { useAppSelector } from "../../store/store.ts";
import { useState } from "react";
import SettingsDiffDialog from "./SettingsDiffDialog.tsx";
import { apiErrorText, readOnlyRefusal, reloadIssue, useReloadAgent } from "../../api/reload.ts";

export default function SettingsChangedWidget() {
  const refreshRate = useAppSelector((state) => state.dashboard.refreshRate);
  const { data: status } = useGetSettingsStatusQuery(undefined, {
    pollingInterval: refreshRate || undefined,
  });
  const [settingsCommand] = useSettingsCommandMutation();
  const [diffOpen, setDiffOpen] = useState(false);
  const reloadAgent = useReloadAgent();
  const [busy, setBusy] = useState(false);
  const [problem, setProblem] = useState<string | null>(null);

  // What the agent answered when it staged the configuration instead of
  // saving it; null until that has happened.
  const [staged, setStaged] = useState<string | null>(null);
  const [hideReadOnly, setHideReadOnly] = useState(false);

  const hasChanged = status?.has_changed || false;
  // An agent that may read its configuration file and not write it: a
  // packaged Linux or macOS install, unless an administrator allowed it. An
  // older agent does not say, and is taken to be able to.
  const readOnly = status?.writable === false;
  const pending = status?.pending;

  const saveSettings = async () => {
    setBusy(true);
    setProblem(null);
    setStaged(null);
    try {
      await settingsCommand({ command: "save" }).unwrap();
      // Resolves once the agent has reloaded, not when it has been asked to.
      setProblem(reloadIssue(await reloadAgent()));
    } catch (e) {
      // Not reloaded on purpose: that would put the agent on a
      // configuration its file does not have, to lose it again at the next
      // restart. The administrator who installs the staged file restarts.
      const refusal = readOnlyRefusal(e);
      if (refusal?.pending_file) setStaged(refusal.message);
      else setProblem(`Storing or reloading the settings failed: ${apiErrorText(e)}`);
    } finally {
      setBusy(false);
    }
  };
  return (
    <>
      {hasChanged && (
        <Box sx={{ paddingBottom: 3 }}>
          <Alert
            icon={<WarningIcon fontSize="inherit" />}
            severity="warning"
            action={
              <Stack direction="row" spacing={1}>
                <Button
                  color="inherit"
                  size="small"
                  onClick={() => setDiffOpen(true)}
                >
                  Show changes
                </Button>
                <Button
                  color="inherit"
                  size="small"
                  onClick={() => void saveSettings()}
                  loading={busy}
                >
                  {readOnly ? "Stage for an administrator" : "Save and reload"}
                </Button>
              </Stack>
            }
          >
            {readOnly
              ? `You have unsaved configuration, and this agent may not write its configuration file (${status?.read_only?.file}). It can stage the changes for an administrator to install.`
              : "You have unsaved configuration"}
          </Alert>
        </Box>
      )}
      {staged && (
        <Box sx={{ paddingBottom: 3 }}>
          <Alert severity="info" onClose={() => setStaged(null)}>
            {staged}
          </Alert>
        </Box>
      )}
      {!staged && pending && (
        <Box sx={{ paddingBottom: 3 }}>
          <Alert severity="info">
            A configuration is staged at {pending.file} and has not been installed. Run <code>{pending.apply_command}</code>{" "}
            as an administrator on the host, then restart the service.
          </Alert>
        </Box>
      )}
      {readOnly && !hasChanged && !pending && !staged && !hideReadOnly && (
        <Box sx={{ paddingBottom: 3 }}>
          <Alert severity="info" onClose={() => setHideReadOnly(true)}>
            This agent may not write its configuration file ({status?.read_only?.file}), so changes made here are staged
            for an administrator instead of saved. To let it save them itself, run <code>{status?.read_only?.enable_command}</code> as
            an administrator on the host.
          </Alert>
        </Box>
      )}
      {problem && (
        <Box sx={{ paddingBottom: 3 }}>
          <Alert severity="error" onClose={() => setProblem(null)}>
            {problem}
          </Alert>
        </Box>
      )}
      <SettingsDiffDialog open={diffOpen} onClose={() => setDiffOpen(false)} />
    </>
  );
}
