// The exporters the agent fronts: a name and the URL its metrics are read
// from. An exporter is one line, `<name> = <url>`, under the targets path,
// and a section of its own only when it has a timeout - which is what
// `nscp exporters add` writes too, so the list reads and writes both forms
// (kit/entries.ts) and never leaves a name configured twice.
import {
  Button,
  Card,
  CardContent,
  CardHeader,
  Dialog,
  DialogActions,
  DialogContent,
  DialogTitle,
  IconButton,
  ListItemText,
  Menu,
  MenuItem,
  Stack,
  Table,
  TableBody,
  TableCell,
  TableHead,
  TableRow,
  TextField,
  Tooltip,
  Typography,
} from "@mui/material";
import AddIcon from "@mui/icons-material/Add";
import DeleteOutlineIcon from "@mui/icons-material/DeleteOutlined";
import EditIcon from "@mui/icons-material/Edit";
import { useMemo, useState } from "react";
import NscpAlert from "../../components/atoms/NscpAlert.tsx";
import { deleteEntry, Entry, entryWrites, readEntries, Write } from "../kit/entries.ts";
import { useStagedSettings } from "../kit/staging.ts";
import type { InstanceEditorProps } from "../types.ts";
import { EXPORTER_KEYS, EXPORTER_PRESETS, nameProblem, timeoutProblem, urlProblem } from "./exporters.ts";

interface Editing {
  original: Entry | null;
  name: string;
  values: Record<string, string>;
}

export default function ExportersEditor({ collectionPath }: InstanceEditorProps) {
  const { stored, write } = useStagedSettings();
  const [editing, setEditing] = useState<Editing | null>(null);
  const [deleting, setDeleting] = useState<Entry | null>(null);
  const [menu, setMenu] = useState<HTMLElement | null>(null);
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState<string | null>(null);

  const exporters = useMemo(() => readEntries(stored, collectionPath, "url"), [stored, collectionPath]);
  const taken = new Set(exporters.map((e) => e.name));

  const open = (e: Editing) => {
    setError(null);
    setEditing(e);
  };
  const add = (name: string, url: string) => {
    let free = name;
    for (let i = 2; free !== "" && taken.has(free); ++i) free = `${name}_${i}`;
    open({ original: null, name: free, values: { url, timeout: "" } });
  };

  const run = async (writes: Write[], done: () => void) => {
    setBusy(true);
    setError(null);
    try {
      for (const w of writes) {
        if (w.kind === "put") await write([{ kind: "set", path: w.path, key: w.key ?? "", value: w.value ?? "" }]);
        else if (w.kind === "delete" && w.key !== undefined)
          await write([{ kind: "delete", path: w.path, key: w.key }]);
        else await write([{ kind: "deletePath", path: w.path }]);
      }
      done();
    } catch (e) {
      setError(e instanceof Error ? e.message : JSON.stringify(e));
    } finally {
      setBusy(false);
    }
  };

  const name = editing?.name.trim() ?? "";
  const url = editing?.values.url.trim() ?? "";
  const timeout = editing?.values.timeout.trim() ?? "";
  const problem = !editing
    ? null
    : (nameProblem(name) ??
      (name !== editing.original?.name && taken.has(name)
        ? "An exporter with that name exists."
        : (urlProblem(url) ?? timeoutProblem(timeout))));

  const save = () => {
    if (!editing) return;
    void run(entryWrites(collectionPath, EXPORTER_KEYS, "url", editing.original, name, { url, timeout }), () =>
      setEditing(null),
    );
  };

  return (
    <Card>
      <CardHeader
        title={<Typography variant="h6">Exporters</Typography>}
        subheader="Each is served at /api/v2/exporters/<name>/metrics. The agent does not start them: an exporter runs as a service of its own, listening on 127.0.0.1."
        action={
          <>
            <Button startIcon={<AddIcon />} onClick={(e) => setMenu(e.currentTarget)}>
              Add exporter
            </Button>
            <Menu anchorEl={menu} open={menu !== null} onClose={() => setMenu(null)}>
              {EXPORTER_PRESETS.map((p) => (
                <MenuItem
                  key={p.label}
                  onClick={() => {
                    setMenu(null);
                    add(p.name, p.url);
                  }}
                >
                  <ListItemText primary={p.label} secondary={p.description} />
                </MenuItem>
              ))}
              <MenuItem
                onClick={() => {
                  setMenu(null);
                  add("", "");
                }}
              >
                <ListItemText primary="Another exporter" secondary="A name and a URL of your own" />
              </MenuItem>
            </Menu>
          </>
        }
      />
      <CardContent sx={{ p: 0, "&:last-child": { pb: 0 } }}>
        {exporters.length === 0 ? (
          <Typography variant="body2" color="text.secondary" sx={{ px: 2, pb: 2 }}>
            No exporters are configured.
          </Typography>
        ) : (
          <Table size="small" aria-label="Exporters">
            <TableHead>
              <TableRow>
                <TableCell>Name</TableCell>
                <TableCell>Metrics URL</TableCell>
                <TableCell>Timeout</TableCell>
                <TableCell />
              </TableRow>
            </TableHead>
            <TableBody>
              {exporters.map((e) => (
                <TableRow key={e.name} hover>
                  <TableCell sx={{ fontFamily: "monospace", whiteSpace: "nowrap" }}>{e.name}</TableCell>
                  <TableCell sx={{ fontFamily: "monospace", wordBreak: "break-all" }}>{e.values.url ?? ""}</TableCell>
                  <TableCell sx={{ whiteSpace: "nowrap" }}>
                    {e.values.timeout ? `${e.values.timeout} s` : "10 s"}
                  </TableCell>
                  <TableCell align="right" sx={{ whiteSpace: "nowrap" }}>
                    <Tooltip title="Edit">
                      <IconButton
                        size="small"
                        aria-label={`Edit ${e.name}`}
                        onClick={() =>
                          open({
                            original: e,
                            name: e.name,
                            values: { url: e.values.url ?? "", timeout: e.values.timeout ?? "" },
                          })
                        }
                      >
                        <EditIcon fontSize="small" />
                      </IconButton>
                    </Tooltip>
                    <Tooltip title="Delete">
                      <IconButton
                        size="small"
                        aria-label={`Delete ${e.name}`}
                        onClick={() => {
                          setError(null);
                          setDeleting(e);
                        }}
                      >
                        <DeleteOutlineIcon fontSize="small" />
                      </IconButton>
                    </Tooltip>
                  </TableCell>
                </TableRow>
              ))}
            </TableBody>
          </Table>
        )}
      </CardContent>

      <Dialog open={editing !== null} onClose={() => !busy && setEditing(null)} maxWidth="sm" fullWidth>
        <DialogTitle>{editing?.original ? `Exporter ${editing.original.name}` : "Add exporter"}</DialogTitle>
        <DialogContent>
          {editing && (
            <Stack spacing={2} sx={{ pt: 1 }}>
              <TextField
                variant="standard"
                label="Name"
                value={editing.name}
                onChange={(e) => setEditing({ ...editing, name: e.target.value })}
                helperText="The <name> of /api/v2/exporters/<name>/metrics."
                autoFocus={editing.original === null}
              />
              <TextField
                variant="standard"
                label="Metrics URL"
                value={editing.values.url}
                onChange={(e) => setEditing({ ...editing, values: { ...editing.values, url: e.target.value } })}
                helperText="Where the exporter serves its metrics, for example http://127.0.0.1:9100/metrics."
              />
              <TextField
                variant="standard"
                label="Timeout (seconds)"
                value={editing.values.timeout}
                onChange={(e) => setEditing({ ...editing, values: { ...editing.values, timeout: e.target.value } })}
                helperText="How long a scrape waits for the exporter, 1 to 300. Empty: 10."
              />
              {problem && (name !== "" || url !== "") && <NscpAlert severity="warning" text={problem} />}
              {error && <NscpAlert severity="error" text={error} />}
            </Stack>
          )}
        </DialogContent>
        <DialogActions>
          <Button onClick={() => setEditing(null)} disabled={busy}>
            Cancel
          </Button>
          <Button variant="contained" onClick={save} disabled={busy || !!problem} loading={busy}>
            Save
          </Button>
        </DialogActions>
      </Dialog>

      <Dialog open={deleting !== null} onClose={() => !busy && setDeleting(null)}>
        <DialogTitle>Delete exporter {deleting?.name}?</DialogTitle>
        <DialogContent>
          <Typography variant="body2">
            A scraper that still asks for it gets a 404. The exporter itself keeps running.
          </Typography>
          {error && <NscpAlert severity="error" text={error} />}
        </DialogContent>
        <DialogActions>
          <Button onClick={() => setDeleting(null)} disabled={busy}>
            Cancel
          </Button>
          <Button
            color="error"
            variant="contained"
            loading={busy}
            onClick={() => deleting && void run([deleteEntry(collectionPath, deleting)], () => setDeleting(null))}
          >
            Delete
          </Button>
        </DialogActions>
      </Dialog>
    </Card>
  );
}
