import { Alert, Button, Card, CardActions, CardContent, Chip, CircularProgress, Stack } from "@mui/material";
import Grid from "@mui/material/Grid";
import Typography from "@mui/material/Typography";
import { useNavigate } from "react-router";
import { useUpgradeNotes } from "../upgrades/useUpgradeNotes.ts";
import { compareVersions, select, summarize } from "../upgrades/feed.ts";

/**
 * What upgrading this agent would change for it: the upgrade notes of every
 * release newer than the one it runs, narrowed to the modules it has enabled.
 * The list comes from nsclient.org and is fetched by the browser, so the card
 * asks before the first request; see useUpgradeNotes. Renders its own grid
 * cell, and none until the agent has said which version it runs.
 */
export default function UpgradeNotesWidget() {
  const notes = useUpgradeNotes();
  const navigate = useNavigate();
  const { installed, feed, latest } = notes;

  if (!installed) return null;

  const newer = feed && latest && compareVersions(latest, installed) > 0;
  const summary = newer ? summarize(select(feed, { from: installed, to: latest, modules: notes.modules })) : undefined;

  return (
    <Grid size={{ xs: 12, md: 6 }}>
      <Card variant="outlined" sx={{ height: "100%" }}>
        <CardContent>
          <Typography gutterBottom variant="h5" component="div">
            Upgrade notes
          </Typography>
          {!notes.allowed && (
            <Typography variant="body2" color="text.secondary">
              This agent runs {installed}. See what a newer release would change for the modules it has enabled. The
              list is downloaded from nsclient.org by your browser, not by the agent.
            </Typography>
          )}
          {notes.isLoading && <CircularProgress size={20} aria-label="Loading the upgrade notes" />}
          {notes.error && !notes.isLoading && <Alert severity="warning">{notes.error}</Alert>}
          {feed && !newer && (
            <Typography variant="body2" color="text.secondary">
              This agent runs {installed}, and no newer release has been published.
            </Typography>
          )}
          {summary && (
            <>
              <Typography variant="body2" sx={{ mb: 1 }}>
                {latest} is available; this agent runs {installed}.{" "}
                {summary.total === 0
                  ? "None of its upgrade notes concern the modules this agent has enabled."
                  : `${summary.total} upgrade ${summary.total === 1 ? "note concerns" : "notes concern"} the modules this agent has enabled.`}
              </Typography>
              <Stack direction="row" spacing={1} useFlexGap sx={{ flexWrap: "wrap" }}>
                {summary.required > 0 && (
                  <Chip size="small" color="error" label={`${summary.required} action required`} />
                )}
                {summary.conditional > 0 && (
                  <Chip size="small" color="warning" label={`${summary.conditional} to check`} />
                )}
                {summary.security > 0 && (
                  <Chip size="small" variant="outlined" label={`${summary.security} security-relevant`} />
                )}
              </Stack>
            </>
          )}
        </CardContent>
        <CardActions>
          {!notes.allowed && (
            <Button size="small" onClick={notes.allow}>
              Check for upgrade notes
            </Button>
          )}
          {notes.error && !notes.isLoading && (
            <Button size="small" onClick={notes.retry}>
              Try again
            </Button>
          )}
          {feed && (
            <Button size="small" onClick={() => navigate("/upgrades")}>
              {summary && summary.total > 0 ? "Review" : "Browse the notes"}
            </Button>
          )}
        </CardActions>
      </Card>
    </Grid>
  );
}
