import { useState } from "react";
import { Alert, Button, Card, CardContent, Chip, Stack, Tooltip, Typography } from "@mui/material";
import DoneAllIcon from "@mui/icons-material/DoneAll";
import { useNavigate } from "react-router";
import { DiscoveryRecommendation, useGetDiscoveryRecommendationsQuery } from "../api/api.ts";
import { Spacing } from "./atoms/Spacing.tsx";
import { discoveryFailure } from "../common/discovery.ts";
import { useLoadAndEnable } from "../common/hooks/useLoadAndEnable.ts";
import { SuggestionNotes, SuggestionSection } from "./SuggestionSection.tsx";

/**
 * The modules worth enabling on this host: those that monitor what is
 * installed and running, then the basic health modules every host wants.
 * Accepting one loads and enables it.
 */
export default function SuggestedModules() {
  const { data, error } = useGetDiscoveryRecommendationsQuery();
  const failure = discoveryFailure(error);
  const cards = (baseline: boolean) =>
    (data?.recommendations ?? [])
      .filter((r) => r.baseline === baseline)
      .map((r) => <ModuleCard key={r.module} suggestion={r} />);

  return (
    <Stack spacing={3}>
      <Typography variant="body2" color="text.secondary">
        Modules worth enabling on this host, from what is installed and running on it.
      </Typography>
      {failure && <Alert severity={failure.status === 403 ? "warning" : "error"}>{failure.message}</Alert>}
      {data && (
        <>
          <SuggestionSection
            title="Found on this host"
            empty="Nothing on this host that a module is suggested for."
          >
            {cards(false)}
          </SuggestionSection>
          <SuggestionSection title="For every host" empty="">
            {cards(true)}
          </SuggestionSection>
          <SuggestionNotes notes={data.notes} />
        </>
      )}
    </Stack>
  );
}

function ModuleCard({ suggestion }: { suggestion: DiscoveryRecommendation }) {
  const navigate = useNavigate();
  const loadAndEnable = useLoadAndEnable();
  const [busy, setBusy] = useState(false);
  const [failed, setFailed] = useState<string | undefined>(undefined);

  const accept = async () => {
    setBusy(true);
    setFailed(undefined);
    setFailed(await loadAndEnable(suggestion.module));
    setBusy(false);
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
