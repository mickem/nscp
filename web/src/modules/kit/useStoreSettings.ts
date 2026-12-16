// Whether the agent holds changes its configuration file does not have yet,
// and the step that stores and applies them: the same as the "Save and
// reload" of the banner at the top of the app. A page's Save writes its
// changes to the running agent and then runs this, as one click.
import { useState } from "react";
import { useGetSettingsStatusQuery, useSettingsCommandMutation } from "../../api/api.ts";

export function useStoreSettings() {
  const { data: status } = useGetSettingsStatusQuery();
  const [settingsCommand] = useSettingsCommandMutation();
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState<string | null>(null);
  // Resolves to whether it worked; the reason it did not is in `error`.
  const store = async (): Promise<boolean> => {
    setBusy(true);
    setError(null);
    try {
      await settingsCommand({ command: "save" }).unwrap();
      await settingsCommand({ command: "reload" }).unwrap();
      return true;
    } catch (e) {
      setError(e instanceof Error ? e.message : JSON.stringify(e));
      return false;
    } finally {
      setBusy(false);
    }
  };
  return { unstored: status?.has_changed ?? false, store, busy, error };
}
