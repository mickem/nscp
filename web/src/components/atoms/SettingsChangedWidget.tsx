import { useGetSettingsStatusQuery, useSettingsCommandMutation } from "../../api/api.ts";
import { Alert, Box, Button, Stack } from "@mui/material";
import WarningIcon from "@mui/icons-material/Warning";
import { useAppSelector } from "../../store/store.ts";
import { useState } from "react";
import SettingsDiffDialog from "./SettingsDiffDialog.tsx";
import { apiErrorText, reloadIssue, useReloadAgent } from "../../api/reload.ts";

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

  const hasChanged = status?.has_changed || false;

  const saveSettings = async () => {
    setBusy(true);
    setProblem(null);
    try {
      await settingsCommand({ command: "save" }).unwrap();
      // Resolves once the agent has reloaded, not when it has been asked to.
      setProblem(reloadIssue(await reloadAgent()));
    } catch (e) {
      setProblem(`Storing or reloading the settings failed: ${apiErrorText(e)}`);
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
                  Save and reload
                </Button>
              </Stack>
            }
          >
            You have unsaved configuration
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
