import Stack from "@mui/material/Stack";
import {
  nsclientApi,
  useGetSettingsDescriptionsQuery,
  useGetSettingsProblemsQuery,
  useGetSettingsStatusQuery,
  useSettingsCommandMutation,
} from "../api/api.ts";
import {
  Alert,
  Badge,
  ButtonGroup,
  Chip,
  FormControlLabel,
  IconButton,
  InputAdornment,
  Snackbar,
  Switch,
  TextField,
  Typography,
} from "@mui/material";
import { Toolbar } from "../components/atoms/Toolbar.tsx";
import { Spacing } from "../components/atoms/Spacing.tsx";
import { RefreshButton } from "../components/atoms/RefreshButton.tsx";
import { useAppDispatch, useAppSelector } from "../store/store.ts";
import { setHideDefaults } from "../common/dashboardSlice.ts";
import SearchIcon from "@mui/icons-material/Search";
import ClearIcon from "@mui/icons-material/Clear";
import Button from "@mui/material/Button";
import SettingsList from "../components/SettingsList.tsx";
import SettingsProblemsDialog from "../components/atoms/SettingsProblemsDialog.tsx";
import { useMemo, useState } from "react";
import { apiErrorText, readOnlyRefusal, reloadIssue, useReloadAgent } from "../api/reload.ts";

export default function Settings() {
  const dispatch = useAppDispatch();
  const [busy, setBusy] = useState<boolean>(false);
  const [error, setError] = useState<string | undefined>(undefined);
  // The message is the agent saying it staged the changes, not a failure.
  const [staged, setStaged] = useState(false);
  const [filter, setFilter] = useState<string>("");
  const hideDefaults = useAppSelector((state) => state.dashboard.hideDefaults);

  const { data: settings } = useGetSettingsDescriptionsQuery();
  const [settingsCommand] = useSettingsCommandMutation();
  const reloadAgent = useReloadAgent();
  const { data: settingsStatus } = useGetSettingsStatusQuery();
  const { data: settingsProblems } = useGetSettingsProblemsQuery();
  const [problemsOpen, setProblemsOpen] = useState(false);

  const onRefresh = () => {
    dispatch(nsclientApi.util.invalidateTags(["Settings", "SettingsDescriptions"]));
  };

  // Filter settings on path/key/title/description (case-insensitive).
  const needle = filter.trim().toLowerCase();
  const filteredSettings = useMemo(() => {
    if (!settings) return [];
    if (!needle) return settings;
    return settings.filter((s) =>
      [s.path, s.key, s.title, s.description].some((f) => (f ?? "").toLowerCase().includes(needle)),
    );
  }, [settings, needle]);

  const paths = [...new Set(filteredSettings.map((s) => s.path))];
  const totalPaths = new Set(settings?.map((s) => s.path) ?? []).size;

  const saveSettings = async () => {
    setBusy(true);
    try {
      await settingsCommand({ command: "save" }).unwrap();
    } catch (error) {
      // An agent that may not write its configuration file staged the
      // changes instead; its answer says where and what to run.
      const refusal = readOnlyRefusal(error);
      setError(refusal?.pending_file ? refusal.message : `Failed to save settings: ${apiErrorText(error)}`);
      setStaged(!!refusal?.pending_file);
    }
    setBusy(false);
  };
  const loadSettings = async () => {
    setBusy(true);
    try {
      await settingsCommand({ command: "load" }).unwrap();
    } catch (error) {
      setError(`Failed to load settings: ${apiErrorText(error)}`);
    }
    setBusy(false);
  };
  const reloadSettings = async () => {
    setBusy(true);
    try {
      // Resolves once the agent has reloaded, so the button spins until then.
      const issue = reloadIssue(await reloadAgent());
      if (issue) setError(issue);
    } catch (error) {
      setError(`Failed to reload settings: ${apiErrorText(error)}`);
    }
    setBusy(false);
  };
  const handleCloseError = () => {
    setError(undefined);
    setStaged(false);
  };

  return (
    <Stack direction="column" spacing={3}>
      <Toolbar>
        <Chip label={settingsStatus?.context} size="small" variant="outlined" />
        <ButtonGroup size="small" variant="outlined">
          <Button onClick={loadSettings} loading={busy}>
            Load
          </Button>
          <Button onClick={saveSettings} loading={busy}>
            Save
          </Button>
        </ButtonGroup>
        <Spacing />
        <TextField
          size="small"
          placeholder="Filter settings"
          value={filter}
          onChange={(e) => setFilter(e.target.value)}
          sx={{ minWidth: 260 }}
          slotProps={{
            input: {
              startAdornment: (
                <InputAdornment position="start">
                  <SearchIcon fontSize="small" />
                </InputAdornment>
              ),
              endAdornment: filter ? (
                <InputAdornment position="end">
                  <IconButton size="small" onClick={() => setFilter("")} aria-label="clear filter">
                    <ClearIcon fontSize="small" />
                  </IconButton>
                </InputAdornment>
              ) : null,
            },
          }}
        />
        {needle && (
          <Typography variant="body2" color="text.secondary">
            {paths.length}/{totalPaths} sections · {filteredSettings.length} matches
          </Typography>
        )}
        <FormControlLabel
          control={
            <Switch
              size="small"
              checked={hideDefaults}
              onChange={(e) => dispatch(setHideDefaults(e.target.checked))}
            />
          }
          label="Hide defaults"
        />
        <Badge badgeContent={settingsProblems?.warnings ?? 0} color="warning">
          <Button size="small" variant="outlined" onClick={() => setProblemsOpen(true)}>
            Problems
          </Button>
        </Badge>
        <Button size="small" variant="outlined" onClick={reloadSettings} loading={busy}>
          Reload service
        </Button>
        <RefreshButton onRefresh={onRefresh} />
      </Toolbar>
      <SettingsList
        settings={filteredSettings}
        forceExpanded={!!needle}
        emptyMessage={needle ? `No settings match “${filter}”.` : undefined}
      />
      <SettingsProblemsDialog open={problemsOpen} onClose={() => setProblemsOpen(false)} />
      <Snackbar open={!!error} autoHideDuration={staged ? null : 6000} onClose={handleCloseError}>
        <Alert onClose={handleCloseError} severity={staged ? "info" : "error"}>
          {error}
        </Alert>
      </Snackbar>
    </Stack>
  );
}
