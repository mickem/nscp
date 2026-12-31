// The bar pinned to the bottom of a module page. One button does everything
// a reader means by saving: Save and reload writes this page's changes - its
// fields and the rows its lists have queued - to the running agent, stores
// the agent's settings in its configuration file and reloads it.
//
// The file is written whole, so the click also stores whatever the agent
// holds that the file does not have yet: changes made elsewhere (the raw
// settings page, another REST client), or left behind by a save whose store
// or reload failed. While there are any, a second row says so and shows the
// diff, and the button stays enabled with nothing of the page's own pending,
// which is how a failed store is retried.
//
// The agent reloads some seconds after it is asked to. The click is not over
// until it has: the button spins, a status says what is being waited for and
// Test connection stays off, because a test run before the reload would run
// against the settings the page just replaced. A module that refused the new
// settings is named here; "saved" would be the wrong word for it.
import { Box, Button, Divider, Paper, Stack, Tooltip, Typography } from "@mui/material";
import { useContext, useState } from "react";
import { useGetSettingsQuery } from "../../api/api.ts";
import { reloadIssue, reloadNote } from "../../api/reload.ts";
import NscpAlert from "../../components/atoms/NscpAlert.tsx";
import SettingsDiffDialog from "../../components/atoms/SettingsDiffDialog.tsx";
import { describeChangeFrom, enableModuleChange, pendingChanges, SettingChange } from "./changes.ts";
import RunCheckButton from "./RunCheckButton.tsx";
import { describeOpFrom, StagingContext, useWriteOps } from "./staging.ts";
import { useStoreSettings } from "./useStoreSettings.ts";

export interface PanelTest {
  query: string;
  args?: string[];
  what: string;
}

interface Props {
  moduleId: string;
  // The page's own fields' changes; none on a page that is only lists.
  changes: SettingChange[];
  // Writes the page's own changes (the panel keeps its draft and errors).
  onSaveChanges: (changes: SettingChange[]) => Promise<void>;
  onDiscard?: () => void;
  busy?: boolean;
  error?: string | null;
  // Why the page's changes cannot be saved, or null.
  problem?: string | null;
  saved?: boolean;
  onShowConfig: () => void;
  test?: PanelTest;
}

export default function SaveBar({
  moduleId,
  changes,
  onSaveChanges,
  onDiscard,
  busy: pageBusy = false,
  error: pageError = null,
  problem = null,
  saved: pageSaved = false,
  onShowConfig,
  test,
}: Props) {
  const staging = useContext(StagingContext);
  const ops = staging?.ops ?? [];
  const writeOps = useWriteOps();
  const { data: stored } = useGetSettingsQuery();
  const agent = useStoreSettings();
  const [details, setDetails] = useState(true);
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState<string | null>(null);
  const [saved, setSaved] = useState(false);
  const [diffOpen, setDiffOpen] = useState(false);

  // Configuring a module switches it on, a list row as much as a field.
  const own =
    changes.length > 0 || ops.length === 0
      ? changes
      : pendingChanges(stored, [enableModuleChange(moduleId)]);
  const count = own.length + ops.length;
  const pending = count > 0;
  const working = busy || pageBusy || agent.busy;
  // What the last click's reload left behind, shown until the next click.
  const issue = agent.reloaded ? reloadIssue(agent.reloaded) : null;
  const note = agent.reloaded ? reloadNote(agent.reloaded) : null;
  const done = !agent.reloaded?.confirmed
    ? // Not told: the wait ran out (said above the bar), or this agent does
      // not report its reloads.
      agent.reloaded?.problem
      ? "Saved."
      : "Saved. The agent is reloading its settings."
    : issue
      ? "Saved and reloaded, with problems."
      : "Saved and reloaded.";

  const save = async () => {
    setBusy(true);
    setError(null);
    setSaved(false);
    try {
      if (ops.length > 0) {
        await writeOps(ops);
        staging?.clear();
      }
      if (own.length > 0) await onSaveChanges(own);
      // Only once the agent has everything: a failed write leaves the file
      // and the loaded modules as they were.
      // Resolves when the agent has reloaded, not when it was asked to.
      if (await agent.store()) setSaved(true);
    } catch (e) {
      setError(e instanceof Error ? e.message : JSON.stringify(e));
    } finally {
      setBusy(false);
    }
  };
  const discard = () => {
    staging?.clear();
    onDiscard?.();
    setSaved(false);
  };

  return (
    <Paper
      elevation={6}
      role="region"
      aria-label="Unsaved changes"
      sx={{ p: 1.5, mt: 1, borderTop: 2, borderColor: pending ? "warning.main" : "divider" }}
    >
      <Stack spacing={1}>
        {problem && <NscpAlert severity="warning" text={problem} />}
        {pageError && <NscpAlert severity="error" text={pageError} />}
        {error && <NscpAlert severity="error" text={error} />}
        {agent.staged && <NscpAlert severity="info" text={agent.staged} />}
        {agent.error && (
          <NscpAlert
            severity="error"
            text={`The agent has the changes, but storing or reloading them failed: ${agent.error}`}
          />
        )}
        {issue && !working && <NscpAlert severity="warning" text={issue} />}
        {note && !working && <NscpAlert severity="info" text={note} />}
        <Stack direction="row" spacing={1} sx={{ alignItems: "center" }}>
          <Typography variant="body2" sx={{ flexGrow: 1 }}>
            {pending
              ? `${count} unsaved ${count === 1 ? "change" : "changes"}`
              : working
                ? ""
                : (saved || pageSaved) && !pageError && !agent.error
                  ? done
                  : "No unsaved changes."}
          </Typography>
          <Button size="small" onClick={onShowConfig}>
            Show config
          </Button>
          {test && (
            <Tooltip
              title={
                working
                  ? "Wait for the agent to finish reloading: the test runs against the settings it has loaded."
                  : pending
                    ? "Save and reload first: the test runs against the settings the agent has loaded."
                    : test.what
              }
              describeChild
            >
              <span>
                <RunCheckButton
                  query={test.query}
                  args={test.args ?? []}
                  label="Test connection"
                  above
                  disabled={pending || working}
                  note={`Runs ${test.query} with the settings the agent has loaded.`}
                />
              </span>
            </Tooltip>
          )}
          {pending && (
            <Button size="small" onClick={() => setDetails(!details)}>
              {details ? "Hide changes" : "Show changes"}
            </Button>
          )}
          {working && (
            <Typography variant="body2" role="status" sx={{ color: "text.secondary" }}>
              {agent.phase === "reloading" ? "Reloading\u2026" : "Saving\u2026"}
            </Typography>
          )}
          <Button onClick={discard} disabled={working || !pending}>
            Discard
          </Button>
          <Tooltip
            title="Write the changes to the agent, store them in its configuration file and reload it."
            describeChild
          >
            <span>
              <Button
                variant="contained"
                onClick={() => void save()}
                disabled={working || !(pending || agent.unstored) || !!problem}
                loading={working}
              >
                Save and reload
              </Button>
            </span>
          </Tooltip>
        </Stack>
        {pending && details && (
          <Box
            component="ul"
            sx={{ fontFamily: "monospace", fontSize: 13, my: 0, pl: 3 }}
            aria-label="Pending changes"
          >
            {own.map((c) => (
              <li key={`c ${c.path}/${c.key}`}>{describeChangeFrom(stored, c)}</li>
            ))}
            {ops.map((op, i) => (
              <li key={`o ${i}`}>{describeOpFrom(stored, op)}</li>
            ))}
          </Box>
        )}
        {agent.unstored && (
          <>
            <Divider />
            <Stack direction="row" spacing={1} sx={{ alignItems: "center" }}>
              <Typography variant="body2" sx={{ flexGrow: 1 }}>
                The agent holds changes that are not in its configuration file yet. Save and reload
                stores those too.
              </Typography>
              <Button size="small" onClick={() => setDiffOpen(true)}>
                Show diff
              </Button>
            </Stack>
          </>
        )}
      </Stack>
      <SettingsDiffDialog open={diffOpen} onClose={() => setDiffOpen(false)} />
    </Paper>
  );
}
