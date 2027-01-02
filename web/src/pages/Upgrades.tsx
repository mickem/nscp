import { useState } from "react";
import {
  Accordion,
  AccordionDetails,
  AccordionSummary,
  Alert,
  Box,
  Button,
  Chip,
  CircularProgress,
  FormControl,
  FormControlLabel,
  InputLabel,
  Link,
  MenuItem,
  Select,
  Stack,
  Switch,
} from "@mui/material";
import Typography from "@mui/material/Typography";
import ExpandMoreIcon from "@mui/icons-material/ExpandMore";
import Markdown from "../components/atoms/Markdown.tsx";
import { useUpgradeNotes } from "../upgrades/useUpgradeNotes.ts";
import { compareVersions, concerns, select, summarize, UpgradeNote, versionLabel } from "../upgrades/feed.ts";

const ACTION_CHIP = {
  required: { label: "Action required", color: "error" },
  conditional: { label: "Check your setup", color: "warning" },
} as const;

function Note({ note, running }: { note: UpgradeNote; running: (tag: string) => boolean }) {
  const action = note.action === "none" ? undefined : ACTION_CHIP[note.action];
  return (
    <Accordion variant="outlined" disableGutters slotProps={{ transition: { unmountOnExit: true } }}>
      <AccordionSummary expandIcon={<ExpandMoreIcon />}>
        <Stack direction="row" spacing={1} useFlexGap sx={{ flexWrap: "wrap", alignItems: "center" }}>
          <Typography variant="body1">
            {note.icon ? `${note.icon} ` : ""}
            {note.title}
          </Typography>
          {action && <Chip size="small" color={action.color} label={action.label} />}
          {note.modules.map((m) => (
            <Chip key={m} size="small" variant="outlined" color={running(m) ? "primary" : "default"} label={m} />
          ))}
        </Stack>
      </AccordionSummary>
      <AccordionDetails>
        <Markdown>{note.body}</Markdown>
      </AccordionDetails>
    </Accordion>
  );
}

/**
 * The upgrade notes between two versions, narrowed to what this agent runs:
 * by default from the version it has installed to the newest release.
 */
export default function Upgrades() {
  const notes = useUpgradeNotes();
  const { installed, feed, latest } = notes;
  const [from, setFrom] = useState<string>();
  const [to, setTo] = useState<string>();
  const [allModules, setAllModules] = useState(false);
  const [actionOnly, setActionOnly] = useState(false);
  const [securityOnly, setSecurityOnly] = useState(false);

  const header = (
    <Typography variant="h4" component="div" gutterBottom>
      Upgrade notes
    </Typography>
  );

  if (!notes.allowed) {
    return (
      <Box sx={{ maxWidth: 900 }}>
        {header}
        <Typography variant="body1" sx={{ mb: 2 }}>
          See what changes between the version this agent runs{installed ? ` (${installed})` : ""} and a newer one,
          narrowed to the modules it has enabled.
        </Typography>
        <Alert severity="info" sx={{ mb: 2 }}>
          Downloading the notes is turned off in this browser. They are published on nsclient.org and downloaded by your
          browser; the agent itself makes no connection. The request tells nsclient.org the address you reach this agent
          on, as every request from one site to another does.
        </Alert>
        <Button variant="contained" onClick={notes.allow}>
          Check for upgrade notes
        </Button>
      </Box>
    );
  }

  if (!feed || notes.modulesState === "loading") {
    return (
      <Box sx={{ maxWidth: 900 }}>
        {header}
        {(notes.isLoading || feed) && <CircularProgress aria-label="Loading the upgrade notes" />}
        {notes.error && !notes.isLoading && (
          <Alert
            severity="warning"
            action={
              <Button color="inherit" size="small" onClick={notes.retry}>
                Try again
              </Button>
            }
          >
            {notes.error}
          </Alert>
        )}
      </Box>
    );
  }

  // Oldest first is how a range reads; the agent's own version joins the
  // list when no release carries a note (or when it is a build in between).
  const known = feed.versions.map((v) => v.version);
  const choices = [...new Set(installed ? [...known, installed] : known)].sort(compareVersions);
  const fromValue = from ?? installed ?? choices[0];
  // "to" only offers what the feed has notes for. An agent newer than all of
  // it (a build from main) has nothing to upgrade to: the newest one is then
  // still the value, and the line below says to pick a newer one.
  const targets = choices.filter((v) => known.includes(v));
  const toValue = to ?? (latest && compareVersions(latest, fromValue) > 0 ? latest : targets[targets.length - 1]);
  const label = (v: string) => versionLabel(v) + (v === installed ? " (installed)" : "");

  const selection = { from: fromValue, to: toValue, modules: notes.modules };
  // Where the agent will not say which modules it runs there is nothing to
  // narrow by: every module's notes are listed, and the switch says why.
  const unfiltered = notes.modulesState === "unavailable";
  const shown = select(feed, { ...selection, allModules: allModules || unfiltered, actionOnly, securityOnly });
  const summary = summarize(shown);
  const inRange = summarize(select(feed, { ...selection, allModules: true })).total;
  const running = concerns(feed, notes.modules);

  return (
    <Box sx={{ maxWidth: 1100 }}>
      {header}
      <Stack direction="row" spacing={2} useFlexGap sx={{ flexWrap: "wrap", alignItems: "center", mb: 1 }}>
        <FormControl size="small" sx={{ minWidth: 180 }}>
          <InputLabel id="upgrade-from-label">Upgrading from</InputLabel>
          <Select
            labelId="upgrade-from-label"
            label="Upgrading from"
            value={fromValue}
            onChange={(e) => setFrom(e.target.value)}
          >
            {choices.map((v) => (
              <MenuItem key={v} value={v}>
                {label(v)}
              </MenuItem>
            ))}
          </Select>
        </FormControl>
        <FormControl size="small" sx={{ minWidth: 180 }}>
          <InputLabel id="upgrade-to-label">to</InputLabel>
          <Select labelId="upgrade-to-label" label="to" value={toValue} onChange={(e) => setTo(e.target.value)}>
            {targets.map((v) => (
              <MenuItem key={v} value={v}>
                {label(v)}
              </MenuItem>
            ))}
          </Select>
        </FormControl>
        <FormControlLabel
          control={<Switch checked={actionOnly} onChange={(e) => setActionOnly(e.target.checked)} />}
          label="May need action only"
        />
        <FormControlLabel
          control={<Switch checked={securityOnly} onChange={(e) => setSecurityOnly(e.target.checked)} />}
          label="Security-relevant only"
        />
        <FormControlLabel
          control={
            <Switch
              checked={allModules || unfiltered}
              disabled={unfiltered}
              onChange={(e) => setAllModules(e.target.checked)}
            />
          }
          label="Include modules this agent does not run"
        />
      </Stack>

      {unfiltered && (
        <Alert severity="info" sx={{ mb: 2 }}>
          Which modules this agent runs is not available to you, so the notes of every module are listed.
        </Alert>
      )}
      <Typography variant="body2" color="text.secondary" sx={{ mb: 2 }}>
        {compareVersions(toValue, fromValue) <= 0
          ? "Pick a version newer than the one you are upgrading from."
          : `Showing ${summary.total} of the ${inRange} upgrade notes between ${versionLabel(fromValue)} and ${versionLabel(toValue)}` +
            (summary.total > 0
              ? `: ${summary.required} need action, ${summary.conditional} to check, ${summary.security} security-relevant.`
              : ".")}{" "}
        The{" "}
        <Link href={feed.page} target="_blank" rel="noopener noreferrer">
          full list
        </Link>{" "}
        is on nsclient.org.{" "}
        <Link component="button" type="button" onClick={notes.disallow} sx={{ verticalAlign: "baseline" }}>
          Stop downloading it in this browser
        </Link>
        .
      </Typography>

      {shown.map((version) => (
        <Box key={version.version} sx={{ mb: 3 }}>
          <Typography variant="h6" component="h2" gutterBottom>
            {versionLabel(version.version)}
          </Typography>
          {version.notes.map((note) => (
            <Note key={note.id} note={note} running={running} />
          ))}
        </Box>
      ))}
    </Box>
  );
}
