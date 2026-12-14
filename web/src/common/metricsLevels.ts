import { SettingsDescription } from "../api/api.ts";

/**
 * The metrics publishing levels the agent reads (nscapi_metrics_level.hpp),
 * and how the Metrics page finds and reads the sections that hold them. Kept
 * apart from MetricsLevelsWidget so the component file exports components only.
 */

export const LEVELS = ["off", "summary", "full"] as const;
export type Level = (typeof LEVELS)[number];
/** What a section key shows when it has no level of its own. */
export const INHERIT = "inherit";

/**
 * A level the way the agent reads it (nscapi_metrics_level.hpp): any case,
 * blanks around it ignored, and the boolean spellings accepted. Null for an
 * empty value and for anything the agent would reject.
 */
export function levelOf(value: string): Level | null {
  const v = value.trim().toLowerCase();
  if (["full", "true", "on", "yes", "1"].includes(v)) return "full";
  if (v === "summary") return "summary";
  if (["off", "false", "no", "0"].includes(v)) return "off";
  return null;
}

/** One module's metrics section: its default and its per-section keys. */
export interface LevelSection {
  path: string;
  /** Who registered it: the module name, or "Core" for the core's own. */
  owner: string;
  default: SettingsDescription;
  sections: SettingsDescription[];
}

/** The metrics level sections, in a stable order so the list does not reshuffle on a re-fetch. */
export function groupMetricsLevels(descriptions: SettingsDescription[]): LevelSection[] {
  const byPath = new Map<string, SettingsDescription[]>();
  for (const entry of descriptions) {
    if (!entry.path.endsWith("/metrics") || entry.key === "" || entry.type !== "string") continue;
    byPath.set(entry.path, [...(byPath.get(entry.path) ?? []), entry]);
  }
  const out: LevelSection[] = [];
  for (const [path, keys] of byPath) {
    const def = keys.find((k) => k.key === "default");
    if (def === undefined || levelOf(def.default_value) === null) continue;
    out.push({
      path,
      owner: def.plugins.length > 0 ? def.plugins.join(", ") : "Core",
      default: def,
      sections: keys.filter((k) => k !== def).sort((a, b) => a.key.localeCompare(b.key)),
    });
  }
  return out.sort((a, b) => a.owner.localeCompare(b.owner) || a.path.localeCompare(b.path));
}

/** The level `default` is at: an unset key reads as its default, and a value the agent rejects reads as full. */
export function defaultLevel(entry: SettingsDescription): Level {
  return levelOf(entry.value || entry.default_value) ?? "full";
}

/**
 * What a section key is set to: a level, or inherit when it is empty - and
 * when it holds something the agent rejects, which it logs and then inherits.
 */
export function sectionLevel(entry: SettingsDescription): Level | typeof INHERIT {
  return levelOf(entry.value || entry.default_value) ?? INHERIT;
}
