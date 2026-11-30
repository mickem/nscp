import { useState } from "react";
import { Alert, Box, Button, Card, CardContent, Chip, Stack, Tooltip, Typography } from "@mui/material";
import DoneAllIcon from "@mui/icons-material/DoneAll";
import { useNavigate } from "react-router";
import {
  DiscoveryRecommendation,
  nsclientApi,
  useEnableModuleMutation,
  useGetDiscoveryRecommendationsQuery,
  useLoadModuleMutation,
} from "../api/api.ts";
import { Toolbar } from "../components/atoms/Toolbar.tsx";
import { Spacing } from "../components/atoms/Spacing.tsx";
import { RefreshButton } from "../components/atoms/RefreshButton.tsx";
import Trail from "../components/atoms/Trail.tsx";
import { useAppDispatch } from "../store/store.ts";
import { discoveryFailure } from "../common/discovery.ts";
import SystemModuleWarning from "../components/SystemModuleWarning.tsx";

/**
 * Suggestions: the modules worth enabling on this host. The agent looks at
 * what is installed and running (the host.services and host.software
 * probes) and suggests the modules that monitor it, then the basic health
 * modules every host wants. Accepting one loads and enables the module; the
 * checks it lists are then a click away.
 */
export default function Suggestions() {
  const dispatch = useAppDispatch();
  const { data, error, isFetching } = useGetDiscoveryRecommendationsQuery();
  const failure = discoveryFailure(error);
  const found = (data?.recommendations ?? []).filter((r) => !r.baseline);
  const baseline = (data?.recommendations ?? []).filter((r) => r.baseline);

  return (
    <Stack direction="column" sx={{ width: "100%" }}>
      <Toolbar>
        <Trail title="Suggestions" />
        <Spacing />
        <RefreshButton
          onRefresh={() => dispatch(nsclientApi.util.invalidateTags(["Discovery"]))}
          isFetching={isFetching}
        />
      </Toolbar>

      <Typography variant="body2" color="text.secondary" sx={{ mx: 2, mb: 2 }}>
        Modules worth enabling on this host, from what is installed and running on it.
      </Typography>

      {!failure && <SystemModuleWarning />}

      {failure && (
        <Alert severity={failure.status === 403 ? "warning" : "error"} sx={{ mx: 2, mb: 2 }}>
          {failure.message}
        </Alert>
      )}

      {data && (
        <Stack spacing={3} sx={{ px: 2, pb: 2 }}>
          <Section
            title="Found on this host"
            empty="Nothing on this host that a module is suggested for."
            suggestions={found}
          />
          <Section title="For every host" empty="" suggestions={baseline} />
          {data.notes.length > 0 && (
            <Alert severity="info">
              Some of the host could not be looked at, so a suggestion may be missing:
              <Box component="ul" sx={{ m: 0, pl: 2 }}>
                {data.notes.map((note) => (
                  <li key={note}>{note}</li>
                ))}
              </Box>
            </Alert>
          )}
        </Stack>
      )}
    </Stack>
  );
}

function Section({
  title,
  empty,
  suggestions,
}: {
  title: string;
  empty: string;
  suggestions: DiscoveryRecommendation[];
}) {
  if (suggestions.length === 0 && !empty) return null;
  return (
    <Stack spacing={1}>
      <Typography variant="h6" component="h2">
        {title}
      </Typography>
      {suggestions.length === 0 && (
        <Typography variant="body2" color="text.secondary">
          {empty}
        </Typography>
      )}
      {suggestions.map((s) => (
        <SuggestionCard key={s.module} suggestion={s} />
      ))}
    </Stack>
  );
}

function SuggestionCard({ suggestion }: { suggestion: DiscoveryRecommendation }) {
  const navigate = useNavigate();
  const [loadModule] = useLoadModuleMutation();
  const [enableModule] = useEnableModuleMutation();
  const [busy, setBusy] = useState(false);
  const [failed, setFailed] = useState<string | undefined>(undefined);
  const dispatch = useAppDispatch();

  // Enable it (so it is loaded after a restart) and load it now. Enabling
  // first is what keeps a failure recoverable: until the load succeeds the
  // card still says "not loaded" and keeps its button, and enabling again is
  // harmless. Loading first could leave it loaded but not enabled, with the
  // button gone.
  const accept = async () => {
    setBusy(true);
    setFailed(undefined);
    try {
      await enableModule(suggestion.module).unwrap();
    } catch {
      setFailed(`Could not enable ${suggestion.module}; see the log.`);
      setBusy(false);
      return;
    }
    dispatch(nsclientApi.util.invalidateTags(["SettingsStatus"]));
    try {
      await loadModule(suggestion.module).unwrap();
    } catch {
      setFailed(`${suggestion.module} is enabled, but loading it failed; see the log.`);
    } finally {
      setBusy(false);
    }
  };

  return (
    <Card variant="outlined">
      <CardContent>
        <Stack direction="row" spacing={1} sx={{ alignItems: "center", mb: 1 }}>
          <Typography variant="subtitle1" component="div" sx={{ fontWeight: 500 }}>
            {suggestion.module}
          </Typography>
          {suggestion.loaded && (
            <Chip size="small" color="success" variant="outlined" icon={<DoneAllIcon />} label="Loaded" />
          )}
          <Spacing />
          <Button size="small" onClick={() => navigate(`/modules/${suggestion.module}`)}>
            Open module
          </Button>
          {!suggestion.loaded && (
            <Button variant="contained" size="small" onClick={accept} loading={busy}>
              Load and enable
            </Button>
          )}
        </Stack>
        <Typography variant="body2" sx={{ mb: 1 }}>
          {suggestion.evidence}
        </Typography>
        {failed && (
          <Alert severity="error" sx={{ mb: 1 }}>
            {failed}
          </Alert>
        )}
        {suggestion.commands.length > 0 && (
          <Stack direction="row" spacing={1} useFlexGap sx={{ alignItems: "center", flexWrap: "wrap" }}>
            <Typography variant="body2" color="text.secondary">
              Checks:
            </Typography>
            {suggestion.commands.map((command) =>
              // A check can be tried only once its module is loaded.
              suggestion.loaded ? (
                <Chip
                  key={command}
                  size="small"
                  label={command}
                  sx={{ fontFamily: "monospace" }}
                  onClick={() => navigate(`/queries/${command}`)}
                />
              ) : (
                <Tooltip key={command} title="Load the module to try this check">
                  <Chip size="small" variant="outlined" label={command} sx={{ fontFamily: "monospace" }} />
                </Tooltip>
              ),
            )}
          </Stack>
        )}
      </CardContent>
    </Card>
  );
}
