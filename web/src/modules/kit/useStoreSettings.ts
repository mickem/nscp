// Whether the agent holds changes its configuration file does not have yet,
// and the step that stores and applies them: the same as the "Save and
// reload" of the banner at the top of the app. A page's Save writes its
// changes to the running agent and then runs this, as one click.
//
// The reload is only queued by the agent when it is asked for, so this does
// not finish until the agent says it has reloaded (api/reload.ts): `busy`
// covers the whole of it, and what the page tests afterwards runs against
// the settings it just saved.
import { useState } from "react";
import { useGetSettingsStatusQuery, useSettingsCommandMutation } from "../../api/api.ts";
import { apiErrorText, readOnlyRefusal, ReloadResult, useReloadAgent } from "../../api/reload.ts";

export type StorePhase = "storing" | "reloading";

export function useStoreSettings() {
  const { data: status } = useGetSettingsStatusQuery();
  const [settingsCommand] = useSettingsCommandMutation();
  const reloadAgent = useReloadAgent();
  const [phase, setPhase] = useState<StorePhase | null>(null);
  const [error, setError] = useState<string | null>(null);
  // What the agent answered when it may not write its configuration file
  // and staged the changes for an administrator instead. Not a failure.
  const [staged, setStaged] = useState<string | null>(null);
  // How the last reload went; null until one has been waited for.
  const [reloaded, setReloaded] = useState<ReloadResult | null>(null);
  // Resolves to how the reload went, or to null when storing or asking for
  // the reload failed; the reason is in `error`.
  const store = async (): Promise<ReloadResult | null> => {
    setPhase("storing");
    setError(null);
    setStaged(null);
    setReloaded(null);
    try {
      await settingsCommand({ command: "save" }).unwrap();
      setPhase("reloading");
      const result = await reloadAgent();
      setReloaded(result);
      return result;
    } catch (e) {
      const refusal = readOnlyRefusal(e);
      if (refusal?.pending_file) setStaged(refusal.message);
      else setError(apiErrorText(e));
      return null;
    } finally {
      setPhase(null);
    }
  };
  return {
    unstored: status?.has_changed ?? false,
    store,
    busy: phase !== null,
    phase,
    error,
    staged,
    reloaded,
  };
}
