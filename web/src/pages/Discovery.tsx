import { useEffect, useState } from "react";
import { Alert, Box, Button, Card, CardContent, Chip, Stack, Tooltip, Typography } from "@mui/material";
import PlayArrowIcon from "@mui/icons-material/PlayArrow";
import { useNavigate } from "react-router";
import {
  DiscoveryAnswer,
  DiscoveryProbe,
  nsclientApi,
  useGetDiscoveryProbesQuery,
  useRunDiscoveryProbeMutation,
} from "../api/api.ts";
import { Toolbar } from "../components/atoms/Toolbar.tsx";
import { Spacing } from "../components/atoms/Spacing.tsx";
import { RefreshButton } from "../components/atoms/RefreshButton.tsx";
import Trail from "../components/atoms/Trail.tsx";
import DiscoveryRecords from "../components/DiscoveryRecords.tsx";
import { useAppDispatch } from "../store/store.ts";
import { discoveryFailure } from "../common/discovery.ts";
import SystemModuleWarning from "../components/SystemModuleWarning.tsx";

/**
 * Discovery: what the loaded modules can say about this host, asked on
 * demand. Unlike facts nothing is collected in the background and nothing is
 * kept - pressing Run is what runs the probe, and the answer lives only on
 * this page. How many records came back and how long the agent took are shown
 * with each answer, because that is what decides whether a probe is fit to
 * back a picker.
 */
export default function Discovery() {
  const dispatch = useAppDispatch();
  const { data: probes, error, isFetching } = useGetDiscoveryProbesQuery();
  const failure = discoveryFailure(error);

  return (
    <Stack direction="column" sx={{ width: "100%" }}>
      <Toolbar>
        <Trail title="Discovery" />
        <Spacing />
        <RefreshButton
          onRefresh={() => dispatch(nsclientApi.util.invalidateTags(["Discovery"]))}
          isFetching={isFetching}
        />
      </Toolbar>

      <Typography variant="body2" color="text.secondary" sx={{ mx: 2, mb: 2 }}>
        Ask the agent what is on this host. A probe runs when you press Run, answers, and nothing is kept.
      </Typography>

      {!failure && <SystemModuleWarning />}

      {failure && (
        <Alert severity={failure.status === 403 ? "warning" : "error"} sx={{ mx: 2, mb: 2 }}>
          {failure.message}
        </Alert>
      )}

      {probes !== undefined && probes.length === 0 && (
        <Alert severity="info" sx={{ mx: 2, mb: 2 }}>
          No loaded module answers a probe. Probes belong to the module that reads the data: <code>pdh.counters</code>{" "}
          is answered by CheckSystem on Windows once it is loaded.
        </Alert>
      )}

      <Stack spacing={2} sx={{ px: 2, pb: 2 }}>
        {(probes ?? []).map((probe) => (
          <ProbeCard key={`${probe.instance || probe.module}/${probe.name}`} probe={probe} />
        ))}
      </Stack>
    </Stack>
  );
}

interface Ran {
  answer?: DiscoveryAnswer;
  error?: unknown;
  /** Round trip as the browser saw it, in milliseconds. */
  elapsed: number;
  at: Date;
}

function ProbeCard({ probe }: { probe: DiscoveryProbe }) {
  const navigate = useNavigate();
  const [runProbe, { isLoading }] = useRunDiscoveryProbeMutation();
  const [ran, setRan] = useState<Ran | undefined>(undefined);
  // Seconds since Run was pressed, while the probe runs: some take long the
  // first time (pdh.counters can take half a minute), and a ticking count is
  // what tells a slow probe from a stuck page.
  const [runningFor, setRunningFor] = useState(0);
  useEffect(() => {
    if (!isLoading) return;
    const started = Date.now();
    const timer = setInterval(() => setRunningFor(Math.floor((Date.now() - started) / 1000)), 1000);
    return () => {
      clearInterval(timer);
      setRunningFor(0);
    };
  }, [isLoading]);

  const run = async () => {
    const started = performance.now();
    const result = await runProbe({ probe: probe.name, module: probe.instance });
    const elapsed = Math.round(performance.now() - started);
    setRan(
      "data" in result
        ? { answer: result.data, elapsed, at: new Date() }
        : { error: result.error, elapsed, at: new Date() },
    );
  };

  const failure = discoveryFailure(ran?.error);

  return (
    <Card variant="outlined">
      <CardContent>
        <Stack direction="row" spacing={1} sx={{ alignItems: "center", mb: 1 }}>
          <Typography variant="h6" component="div" sx={{ fontFamily: "monospace" }}>
            {probe.name}
          </Typography>
          <Tooltip
            title={
              probe.kind === "presence"
                ? "What is installed and running on this host"
                : probe.kind === "suggest"
                  ? "The checks this module proposes for this host"
                  : "What this module sees through its own settings"
            }
          >
            <Chip size="small" variant="outlined" label={probe.kind} />
          </Tooltip>
          <Chip size="small" label={probe.module} onClick={() => navigate("/modules/" + probe.module)} />
          {/* A module loaded under an alias - possibly twice, each with its
              own settings - answers as that instance, and this card asks it. */}
          {probe.instance && probe.instance !== probe.module && (
            <Tooltip title="The alias this module was loaded under; this card asks that instance">
              <Chip size="small" variant="outlined" label={`as ${probe.instance}`} />
            </Tooltip>
          )}
          <Spacing />
          {isLoading && (
            <Typography variant="caption" color="text.secondary">
              running… {runningFor} s
            </Typography>
          )}
          {ran && !isLoading && (
            <Typography variant="caption" color="text.secondary">
              {ran.answer ? `${ran.answer.records.length} records` : "failed"} in {ran.elapsed} ms ·{" "}
              {ran.at.toLocaleTimeString()}
            </Typography>
          )}
          <Button variant="contained" size="small" startIcon={<PlayArrowIcon />} onClick={run} loading={isLoading}>
            {ran ? "Run again" : "Run"}
          </Button>
        </Stack>
        {probe.description && (
          <Typography variant="body2" sx={{ mb: ran ? 2 : 0 }}>
            {probe.description}
          </Typography>
        )}
        {failure && (
          <Alert severity={failure.status === 429 ? "info" : "error"} sx={{ mb: 2 }}>
            {failure.message}
          </Alert>
        )}
        {ran?.answer?.warning && (
          <Alert severity="warning" sx={{ mb: 2 }}>
            {ran.answer.warning}
          </Alert>
        )}
        {ran?.answer && (
          <Box>
            <DiscoveryRecords records={ran.answer.records} />
          </Box>
        )}
      </CardContent>
    </Card>
  );
}
