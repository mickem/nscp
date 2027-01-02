// Which settings the agent takes from its environment (NSCP_SETTINGS_...)
// instead of its configuration. The agent refuses to store a value for such
// a key, so everything that writes settings asks here first: a page says so
// before its reader has typed anything, and a write is refused before the
// first of its keys is sent rather than half way through.
import { useCallback, useMemo } from "react";
import { SettingsDescription, useGetSettingsDescriptionsQuery } from "../../api/api.ts";

const NONE: SettingsDescription[] = [];

// Every key the environment overrides, as the descriptions report them.
export function useEnvOverrides(): SettingsDescription[] {
  const { data } = useGetSettingsDescriptionsQuery();
  return useMemo(() => data?.filter((d) => !!d.overridden_by) ?? NONE, [data]);
}

// The description of `key` under `path` when the environment overrides it.
export function useEnvOverride(path: string, key: string): SettingsDescription | undefined {
  return useEnvOverrides().find((d) => d.path === path && d.key === key);
}

export function overrideNote(variable: string): string {
  return `Set by the environment variable ${variable}, which overrides the configuration.`;
}

interface Write {
  path: string;
  key?: string;
  // null (or no key) removes, which the agent allows for an overridden key.
  value?: string | null;
}

// Why `writes` cannot be made, or null when they can: the first of them that
// would store a value for a key the environment overrides.
export function refusedWrite(overrides: SettingsDescription[], writes: Write[]): string | null {
  for (const w of writes) {
    if (w.key === undefined || w.value === null || w.value === undefined) continue;
    const hit = overrides.find((d) => d.path === w.path && d.key === w.key);
    if (hit)
      return `[${w.path}] ${w.key} is set by the environment variable ${hit.overridden_by} and cannot be changed here. Change the variable and restart the agent.`;
  }
  return null;
}

// Throws for a write the agent would refuse, before any of it is sent.
export function useRefuseOverridden(): (writes: Write[]) => void {
  const overrides = useEnvOverrides();
  return useCallback(
    (writes: Write[]) => {
      const refused = refusedWrite(overrides, writes);
      if (refused !== null) throw new Error(refused);
    },
    [overrides],
  );
}
