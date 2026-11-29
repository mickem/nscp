import { useState } from "react";
import { Alert, Button, Dialog, DialogActions, DialogContent, DialogTitle, Stack, Typography } from "@mui/material";
import ManageSearchIcon from "@mui/icons-material/ManageSearch";
import { DiscoveryAnswer, useRunDiscoveryProbeMutation } from "../api/api.ts";
import DiscoveryRecords from "./DiscoveryRecords.tsx";
import { counterArgument, discoveryFailure } from "../common/discovery.ts";

interface Props {
  /** Called with the argument to add, already quoted for the line. */
  onPick: (argument: string) => void;
}

/**
 * Pick a counter for check_pdh from the `pdh.counters` discovery probe. The
 * probe runs when the dialog first opens and its answer is kept for this page
 * only, so picking a second counter does not enumerate PDH again.
 */
export default function PdhCounterPicker({ onPick }: Props) {
  const [open, setOpen] = useState(false);
  const [runProbe, { isLoading }] = useRunDiscoveryProbeMutation();
  const [answer, setAnswer] = useState<DiscoveryAnswer | undefined>(undefined);
  const [error, setError] = useState<unknown>(undefined);
  const [elapsed, setElapsed] = useState<number | undefined>(undefined);
  // The instance to ask, once chosen: CheckSystem loaded twice (under an
  // alias) answers pdh.counters twice, and the agent refuses to pick one.
  const [module, setModule] = useState<string | undefined>(undefined);

  const load = async (from: string | undefined = module) => {
    setError(undefined);
    setModule(from);
    const started = performance.now();
    const result = await runProbe({ probe: "pdh.counters", module: from });
    setElapsed(Math.round(performance.now() - started));
    if ("data" in result) setAnswer(result.data);
    else setError(result.error);
  };

  const onOpen = () => {
    setOpen(true);
    if (answer === undefined && !isLoading) void load();
  };

  const failure = discoveryFailure(error);

  return (
    <>
      <Button startIcon={<ManageSearchIcon />} onClick={onOpen}>
        Pick a counter
      </Button>
      <Dialog open={open} onClose={() => setOpen(false)} fullWidth maxWidth="md">
        <DialogTitle>Pick a performance counter</DialogTitle>
        <DialogContent>
          <Stack spacing={2}>
            <Typography variant="body2" color="text.secondary">
              The counters on this host, from the <code>pdh.counters</code> discovery probe. Click one to add it to the
              arguments; instances are not listed, so replace <code>\Object\</code> with <code>\Object(instance)\</code>{" "}
              where you need one.
              {elapsed !== undefined && answer && ` Listed in ${elapsed} ms`}
              {answer && module && ` from ${module}`}
              {elapsed !== undefined && answer && "."}
            </Typography>
            {isLoading && (
              <Alert severity="info">
                Asking the agent for its counters. The first listing after the agent starts can take 30 seconds or more
                while Windows loads its counter providers; later ones are quicker.
              </Alert>
            )}
            {failure && failure.candidates && failure.candidates.length > 0 ? (
              <Alert severity="info">
                More than one module lists performance counters here. Pick the one to list them from:
                <Stack direction="row" spacing={1} sx={{ mt: 1, flexWrap: "wrap" }}>
                  {failure.candidates.map((c) => (
                    <Button key={c.instance} size="small" variant="outlined" onClick={() => load(c.instance)}>
                      {c.instance === c.module ? c.module : `${c.instance} (${c.module})`}
                    </Button>
                  ))}
                </Stack>
              </Alert>
            ) : (
              failure && <Alert severity={failure.status === 403 ? "warning" : "error"}>{failure.message}</Alert>
            )}
            {answer && (
              <DiscoveryRecords
                records={answer.records}
                autoFocus
                maxHeight="55vh"
                onPick={(record) => {
                  onPick(counterArgument(record.id));
                  setOpen(false);
                }}
              />
            )}
          </Stack>
        </DialogContent>
        <DialogActions>
          <Button onClick={() => load()} loading={isLoading}>
            List again
          </Button>
          <Button onClick={() => setOpen(false)}>Close</Button>
        </DialogActions>
      </Dialog>
    </>
  );
}
