import { Card, CardContent, Link, Stack, Table, TableBody, TableCell, TableRow, Tooltip, Typography } from "@mui/material";
import Grid from "@mui/material/Grid";
import { Link as RouterLink } from "react-router";
import { HealthCheck, SystemHealth, useGetHealthQuery } from "../api/api.ts";
import { useAppSelector } from "../store/store.ts";
import { QueryResultChip } from "./atoms/QueryResultChip.tsx";
import { formatDuration } from "../common/formatDuration.ts";

/** How many failing checks the card names, worst first. */
const MAX_CHECKS = 10;
/** Checks run whether or not the graphs are refreshing, so "Off" still polls. */
const FALLBACK_POLL_MS = 10_000;

function summarize({ state, counts, duration }: SystemHealth): string {
  if (counts.total === 0) return "No check has run yet.";
  const failing = counts.warning + counts.critical + counts.unknown;
  if (state === "ok") {
    const lasted = `for ${formatDuration(duration)}`;
    return `No check is failing (${counts.total} tracked), ${lasted}.`;
  }
  return `${failing} of ${counts.total} checks failing, for ${formatDuration(duration)}.`;
}

/** What tells two checks of the same command apart. */
function describe(check: HealthCheck): string {
  const command = check.command === check.name ? "" : check.command;
  return [command, ...check.arguments].filter(Boolean).join(" ");
}

/**
 * System health (experimental): the worst status of every check that passes
 * through the agent, and the ones that are failing right now. The failed-check
 * log next to it is history; a check leaves this list when it recovers.
 *
 * Renders its own grid cell, and nothing on an agent without the endpoint,
 * with tracking switched off, or for a role without `health.get`.
 */
export default function HealthWidget() {
  const refreshRate = useAppSelector((state) => state.dashboard.refreshRate);
  const { currentData: health } = useGetHealthQuery(undefined, { pollingInterval: refreshRate || FALLBACK_POLL_MS });

  if (!health?.enabled) return null;
  const shown = health.checks.slice(0, MAX_CHECKS);
  const hidden = health.checks.length - shown.length;

  return (
    <Grid size={12}>
      <Card variant="outlined">
        <CardContent>
          <Stack direction="row" sx={{ alignItems: "baseline", justifyContent: "space-between" }}>
            <Stack direction="row" spacing={2} sx={{ alignItems: "center" }}>
              <Typography variant="h5" component="div">
                System health
              </Typography>
              <QueryResultChip result={health.status} />
            </Stack>
            <Link component={RouterLink} to="/failures" variant="body2">
              Failed checks log
            </Link>
          </Stack>
          <Typography variant="body2" sx={{ color: "text.secondary", mt: 1 }}>
            {summarize(health)}
          </Typography>
          {shown.length > 0 && (
            <Table size="small" aria-label="failing checks" sx={{ mt: 1 }}>
              <TableBody>
                {shown.map((check) => (
                  <TableRow key={check.id}>
                    <TableCell sx={{ width: 100, pl: 0 }}>
                      <QueryResultChip result={check.status} />
                    </TableCell>
                    <TableCell sx={{ fontFamily: "monospace" }}>
                      {check.name}
                      <Typography
                        variant="caption"
                        component="div"
                        sx={{ fontFamily: "inherit", color: "text.secondary", wordBreak: "break-word" }}
                      >
                        {describe(check)}
                      </Typography>
                    </TableCell>
                    <TableCell sx={{ wordBreak: "break-word" }}>{check.message || "—"}</TableCell>
                    <TableCell sx={{ whiteSpace: "nowrap", color: "text.secondary", pr: 0 }} align="right">
                      <Tooltip title={`Last result ${formatDuration(check.age)} ago`}>
                        <span>for {formatDuration(check.duration)}</span>
                      </Tooltip>
                    </TableCell>
                  </TableRow>
                ))}
              </TableBody>
            </Table>
          )}
          {hidden > 0 && (
            <Typography variant="body2" sx={{ color: "text.secondary", mt: 1 }}>
              and {hidden} more
            </Typography>
          )}
        </CardContent>
      </Card>
    </Grid>
  );
}
