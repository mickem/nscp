import { useCallback, useMemo, useSyncExternalStore } from "react";
import { useGetModulesIfAllowedQuery, useGetUpgradeFeedQuery, useGetVersionQuery } from "../api/api.ts";
import { agentVersion, latestRelease, UpgradeFeed } from "./feed.ts";

/**
 * Whether this browser downloads the notes.
 *
 * It does unless the reader has said otherwise. The request goes from the
 * browser to nsclient.org, and a cross-origin request names the page it
 * comes from - here the address of the agent - so the Upgrade notes page
 * lets a reader turn it off; that answer is kept per browser.
 */
const STORAGE_KEY = "nscp.upgradeNotes.off";
const listeners = new Set<() => void>();

function readAllowed(): boolean {
  try {
    return window.localStorage.getItem(STORAGE_KEY) !== "1";
  } catch {
    return true;
  }
}

// Kept beside the stored value so the answer holds for the visit where
// storage is disabled (private mode), and so every component sees a change.
let allowed: boolean | undefined;

function subscribe(listener: () => void) {
  listeners.add(listener);
  return () => listeners.delete(listener);
}

function getAllowed(): boolean {
  if (allowed === undefined) allowed = readAllowed();
  return allowed;
}

function setAllowed(value: boolean) {
  allowed = value;
  try {
    if (value) window.localStorage.removeItem(STORAGE_KEY);
    else window.localStorage.setItem(STORAGE_KEY, "1");
  } catch {
    /* storage disabled: the answer lasts for this visit */
  }
  listeners.forEach((listener) => listener());
}

/** Forget the answer; for tests, which share the module between cases. */
export function resetUpgradeNotesConsent() {
  allowed = undefined;
}

export interface UpgradeNotes {
  /** This browser fetches the notes: the default, until the reader turns it off. */
  allowed: boolean;
  allow: () => void;
  disallow: () => void;
  /** The version the agent runs, when it reports one. */
  installed?: string;
  /** Names of the modules the agent has enabled or loaded. */
  modules: string[];
  /**
   * Whether `modules` is known. It is empty while the list loads and when the
   * agent will not give it (a role without the modules grant) - and an empty
   * list would read as "runs nothing", hiding every module's notes.
   */
  modulesState: "loading" | "unavailable" | "ready";
  feed?: UpgradeFeed;
  /** The newest release in the feed. */
  latest?: string;
  isLoading: boolean;
  error?: string;
  retry: () => void;
}

/** What the widget and the page share: the agent's side, and the feed unless turned off. */
export function useUpgradeNotes(): UpgradeNotes {
  const isAllowed = useSyncExternalStore(subscribe, getAllowed);
  const { data: version } = useGetVersionQuery();
  const { data: moduleList, isError: modulesFailed } = useGetModulesIfAllowedQuery();
  const { data: feed, isFetching, error, refetch } = useGetUpgradeFeedQuery(undefined, { skip: !isAllowed });

  const modules = useMemo(
    () => (moduleList ?? []).filter((m) => m.enabled || m.loaded).map((m) => m.name),
    [moduleList],
  );
  const allow = useCallback(() => setAllowed(true), []);
  const disallow = useCallback(() => setAllowed(false), []);

  return {
    allowed: isAllowed,
    allow,
    disallow,
    installed: agentVersion(version?.version),
    modules,
    modulesState: moduleList ? "ready" : modulesFailed ? "unavailable" : "loading",
    feed: isAllowed ? feed : undefined,
    latest: isAllowed && feed ? latestRelease(feed) : undefined,
    isLoading: isAllowed && isFetching,
    error:
      isAllowed && error
        ? String((error as { error?: string }).error ?? "The upgrade notes could not be loaded.")
        : undefined,
    retry: refetch,
  };
}
