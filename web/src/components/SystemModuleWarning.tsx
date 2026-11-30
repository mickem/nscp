import { useState } from "react";
import { Alert, Button } from "@mui/material";
import { nsclientApi, useEnableModuleMutation, useGetModulesQuery, useLoadModuleMutation } from "../api/api.ts";
import { useAppDispatch } from "../store/store.ts";

/**
 * Warns when CheckSystem is not loaded. It answers the presence probes
 * (host.services, host.software) - and on Windows pdh.counters - so without
 * it discovery has next to nothing to report and nothing to suggest from.
 * Silent while the module list is loading, when it cannot be read, and on a
 * build without CheckSystem at all.
 */
export default function SystemModuleWarning() {
  const dispatch = useAppDispatch();
  const { data: modules } = useGetModulesQuery({ all: true });
  const [loadModule] = useLoadModuleMutation();
  const [enableModule] = useEnableModuleMutation();
  const [busy, setBusy] = useState(false);
  const [failed, setFailed] = useState<string | undefined>(undefined);

  const system = modules?.find((m) => m.id === "CheckSystem");
  if (!system || system.loaded) return null;

  // Enable it (so it is there after a restart) and then load it: this
  // warning goes away once it is loaded, so the step that can leave it
  // half-done has to come first, while the warning can still say so.
  const loadAndEnable = async () => {
    setBusy(true);
    setFailed(undefined);
    try {
      await enableModule(system.id).unwrap();
    } catch {
      setFailed("Enabling it failed; see the log.");
      setBusy(false);
      return;
    }
    dispatch(nsclientApi.util.invalidateTags(["SettingsStatus"]));
    try {
      await loadModule(system.id).unwrap();
    } catch {
      setFailed("It is enabled, but loading it failed; see the log.");
    } finally {
      setBusy(false);
    }
  };

  return (
    <Alert
      severity="warning"
      sx={{ mx: 2, mb: 2 }}
      action={
        <Button color="inherit" size="small" onClick={loadAndEnable} loading={busy}>
          Load and enable
        </Button>
      }
    >
      CheckSystem is not loaded. It is what tells discovery which services run and which software is installed, so
      without it discovery finds next to nothing and has nothing to suggest modules from.
      {failed && ` ${failed}`}
    </Alert>
  );
}
