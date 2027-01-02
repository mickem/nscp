import { useCallback, useMemo, useSyncExternalStore } from "react";
import { useGetModulesQuery, useGetUpgradeFeedQuery, useGetVersionQuery } from "../api/api.ts";
import { agentVersion, latestRelease, UpgradeFeed } from "./feed.ts";

/**
 * Whether this browser may download the notes without being asked.
 *
 * The request goes from the browser to nsclient.org, and a cross-origin
 * request names the page it comes from - here the address of the agent. So
 * nothing is fetched until the reader asks for it once; that answer is kept
 * per browser, and can be taken back on the Upgrade notes page.
 */
const STORAGE_KEY = "nscp.upgradeNotes.allowed";
const listeners = new Set<() => void>();

function readAllowed(): boolean {
  try {
    return window.localStorage.getItem(STORAGE_KEY) === "1";
  } catch {
    return false;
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
    if (value) window.localStorage.setItem(STORAGE_KEY, "1");
    else window.localStorage.removeItem(STORAGE_KEY);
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
  /** The reader has let this browser fetch the notes. */
  allowed: boolean;
  allow: () => void;
  disallow: () => void;
  /** The version the agent runs, when it reports one. */
  installed?: string;
  /** Names of the modules the agent has enabled or loaded. */
  modules: string[];
  feed?: UpgradeFeed;
  /** The newest release in the feed. */
  latest?: string;
  isLoading: boolean;
  error?: string;
  retry: () => void;
}

/** What the widget and the page share: the agent's side, and the feed once allowed. */
export function useUpgradeNotes(): UpgradeNotes {
  const isAllowed = useSyncExternalStore(subscribe, getAllowed);
  const { data: version } = useGetVersionQuery();
  const { data: moduleList } = useGetModulesQuery({ all: true });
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
