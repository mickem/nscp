import { useCallback } from "react";
import { nsclientApi, useEnableModuleMutation, useLoadModuleMutation } from "../../api/api.ts";
import { useAppDispatch } from "../../store/store.ts";

/**
 * Enable a module (so it is loaded after a restart) and load it now. Resolves
 * to what went wrong, in words, or to undefined when nothing did.
 *
 * Enabling first is what keeps a failure recoverable: until the load succeeds
 * the module still says "not loaded" and keeps its button, and enabling again
 * is harmless. Loading first could leave it loaded but not enabled, with the
 * button gone.
 */
export function useLoadAndEnable(): (module: string) => Promise<string | undefined> {
  const dispatch = useAppDispatch();
  const [loadModule] = useLoadModuleMutation();
  const [enableModule] = useEnableModuleMutation();
  return useCallback(
    async (module: string) => {
      try {
        await enableModule(module).unwrap();
      } catch {
        return `Could not enable ${module}; see the log.`;
      }
      dispatch(nsclientApi.util.invalidateTags(["SettingsStatus"]));
      try {
        await loadModule(module).unwrap();
      } catch {
        return `${module} is enabled, but loading it failed; see the log.`;
      }
      return undefined;
    },
    [dispatch, enableModule, loadModule],
  );
}
