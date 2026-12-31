// Reloading the agent, and waiting until it has.
//
// POST /v2/settings/command {command: "reload"} only queues the reload: the
// agent answers before anything has been applied, from a module (WEBServer)
// that the reload is about to restart. The answer names the reload
// generation to wait for, and GET /v2/settings/status says which one the
// agent has reached and how its last reload went. So "reload" here means: ask,
// then poll the status until that generation is there.
//
// While the agent reloads, the listener that answers the poll goes away and
// comes back. A status request that fails or hangs in that window is not an
// error, it is asked again; only running out of time is reported.
import { useCallback } from "react";
import { useAppDispatch } from "../store/store.ts";
import { nsclientApi, SettingsReadOnly, SettingsStatus, useSettingsCommandMutation } from "./api.ts";

export interface ReloadResult {
  // The agent said it finished the reload. False when it never did within
  // the wait, when the session was lost to the reload, and for an agent
  // that does not count its reloads.
  confirmed: boolean;
  // Why not, when it was the wait that ran out or the session that went.
  problem: string | null;
  // False when the reload itself failed (it threw in the agent).
  success: boolean;
  // Modules that refused the new settings and were removed from the agent.
  failed: string[];
  // Modules reloaded while a check was still running inside them.
  raced: string[];
}

// Tests shorten these. A reload is queued for a few seconds before it runs,
// and a module that is busy can hold it for ten more.
export const reloadTiming = { interval: 500, timeout: 60_000 };

const sleep = (ms: number) => new Promise((resolve) => setTimeout(resolve, ms));

const unconfirmed = (problem: string | null): ReloadResult => ({
  confirmed: false,
  problem,
  success: true,
  failed: [],
  raced: [],
});

// `read` resolves to the status, to undefined when the agent could not be
// asked right now, and to "forbidden" when the session is no longer valid.
export async function waitForReload(
  read: () => Promise<SettingsStatus | undefined | "forbidden">,
  generation: number,
  timing = reloadTiming,
): Promise<ReloadResult> {
  const deadline = Date.now() + timing.timeout;
  for (;;) {
    let status: SettingsStatus | undefined | "forbidden";
    try {
      status = await read();
    } catch {
      status = undefined;
    }
    // Asking again with a session the agent has dropped only counts as
    // failed logins against this address.
    if (status === "forbidden") {
      return unconfirmed("The session ended while the agent was reloading. Log in again.");
    }
    if (status) {
      // An agent that does not count its reloads: nothing to wait for.
      if (!status.reload) return unconfirmed(null);
      if (status.reload.generation >= generation) {
        return {
          confirmed: true,
          problem: null,
          success: status.reload.success,
          failed: status.reload.failed ?? [],
          raced: status.reload.raced ?? [],
        };
      }
    }
    if (Date.now() >= deadline) {
      return unconfirmed(
        `The agent did not report that it finished reloading within ${Math.round(timing.timeout / 1000)} seconds. ` +
          "It may still be reloading, or the reload may have failed: check the agent's log.",
      );
    }
    await sleep(timing.interval);
  }
}

// What the reload can have changed, refetched once it is over. Doing this
// when the command is answered would refetch from an agent that has not
// reloaded yet, and leave the lists stale once it has.
const AFTER_RELOAD = [
  "Settings",
  "SettingsStatus",
  "SettingsDescriptions",
  "Queries",
  "Modules",
] as const;

// Asks the agent to reload and resolves once it has, or once it is clear it
// will not say so. Rejects only when the reload could not be asked for.
export function useReloadAgent() {
  const dispatch = useAppDispatch();
  const [settingsCommand] = useSettingsCommandMutation();
  return useCallback(async (): Promise<ReloadResult> => {
    const answer = await settingsCommand({ command: "reload" }).unwrap();
    const generation = (answer as { reload_generation?: unknown } | null)?.reload_generation;
    try {
      if (typeof generation !== "number") return unconfirmed(null);
      return await waitForReload(async () => {
        const result = await dispatch(
          nsclientApi.endpoints.getSettingsStatus.initiate(undefined, {
            forceRefetch: true,
            subscribe: false,
          }),
        );
        if (result.isError) {
          return (result.error as { status?: unknown }).status === 403 ? "forbidden" : undefined;
        }
        return result.data;
      }, generation);
    } finally {
      dispatch(nsclientApi.util.invalidateTags([...AFTER_RELOAD]));
    }
  }, [dispatch, settingsCommand]);
}

const names = (modules: string[]) => modules.join(", ");

// What went wrong with a reload, in words, or null when nothing did.
export function reloadIssue(result: ReloadResult): string | null {
  if (result.problem) return result.problem;
  if (result.failed.length === 1) {
    return `${names(result.failed)} did not load with the new settings and is not running. The agent's log says why.`;
  }
  if (result.failed.length > 1) {
    return `These modules did not load with the new settings and are not running: ${names(result.failed)}. The agent's log says why.`;
  }
  if (!result.success) return "The agent reported that the reload failed. Its log says why.";
  return null;
}

// Something worth knowing about a reload that worked, or null. Not a
// problem with the settings: under `nscp test` the console module is always
// inside a call, and is reloaded under it every time.
export function reloadNote(result: ReloadResult): string | null {
  if (result.raced.length === 0) return null;
  return `A check was still running in ${names(result.raced)} when it was reloaded; run it again if its result looks wrong.`;
}

// The text of a failed request. The agent answers an error with plain text,
// which RTK Query reports as a body it could not parse.
export function apiErrorText(e: unknown): string {
  if (e instanceof Error) return e.message;
  if (e && typeof e === "object") {
    const data = (e as { data?: unknown }).data;
    if (typeof data === "string" && data) return data;
    const inner = (data as { error?: unknown } | null | undefined)?.error;
    if (typeof inner === "string" && inner) return inner;
    const message = (data as { message?: unknown } | null | undefined)?.message;
    if (typeof message === "string" && message) return message;
    const error = (e as { error?: unknown }).error;
    if (typeof error === "string" && error) return error;
  }
  return JSON.stringify(e);
}

// The answer to a `save` the agent refused because it may not write its
// configuration file, or null for any other failure.
export function readOnlyRefusal(e: unknown): SettingsReadOnly | null {
  if (!e || typeof e !== "object") return null;
  const data = (e as { data?: unknown }).data;
  if (data && typeof data === "object" && (data as { status?: unknown }).status === "read-only") {
    return data as SettingsReadOnly;
  }
  return null;
}
