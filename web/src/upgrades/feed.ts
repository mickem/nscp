import { z } from "zod";

/**
 * The upgrade notes as data: `upgrades.json` at the root of the documentation
 * site, written by docs/hooks/notes.py from docs/upgrades/<version>/<slug>.md.
 * Its shape is described in docs/upgrades/README.md ("The feed"); keep the
 * two, and `select()` below, in step - a command line client reads the same
 * file and is meant to pick the same notes.
 */
export const FEED_URL = "https://nsclient.org/upgrades.json";

/** The feed layout this reader understands (`schema` in the file). */
export const FEED_SCHEMA = 1;

/** The bucket for changes that have not shipped; sorts above every release. */
export const UNRELEASED = "next";

const noteSchema = z.object({
  id: z.string(),
  title: z.string(),
  icon: z.string().default(""),
  modules: z.array(z.string()),
  action: z.enum(["required", "conditional", "none"]),
  security: z.boolean().default(false),
  body: z.string(),
});

const versionSchema = z.object({
  version: z.string(),
  released: z.boolean().default(true),
  notes: z.array(noteSchema),
});

export const feedSchema = z.object({
  schema: z.number(),
  page: z.string(),
  areas: z.object({
    service: z.array(z.string()),
    docs: z.array(z.string()).default([]),
  }),
  // Tags that are not the name the agent reports for the module: the tag is
  // the module's directory, and CheckSystemUnix builds as "CheckSystem".
  names: z.record(z.string(), z.string()).default({}),
  versions: z.array(versionSchema),
});

export type UpgradeNote = z.infer<typeof noteSchema>;
export type UpgradeVersion = z.infer<typeof versionSchema>;
export type UpgradeFeed = z.infer<typeof feedSchema>;

/** Parse what the site served; throws with a message fit for the reader. */
export function parseFeed(data: unknown): UpgradeFeed {
  const result = feedSchema.safeParse(data);
  if (!result.success) {
    throw new Error("The upgrade notes are not in a format this version of the web UI understands.");
  }
  if (result.data.schema > FEED_SCHEMA) {
    throw new Error("The upgrade notes are published in a newer format than this version of the web UI understands.");
  }
  return result.data;
}

/**
 * The version number out of what the agent reports, which is the number
 * followed by the build date (`0.30.2 2026-12-01`). Undefined when it does
 * not start with one.
 */
export function agentVersion(reported: string | undefined): string | undefined {
  return reported?.trim().match(/^\d+(\.\d+)*/)?.[0];
}

// Keep in step with version_key() in docs/hooks/notes.py. A finite sentinel:
// the comparison subtracts, and Infinity - Infinity is NaN.
function versionKey(version: string): number[] {
  if (version === UNRELEASED) return [Number.MAX_SAFE_INTEGER];
  return version.split(".").map((part) => parseInt(part, 10) || 0);
}

/** Negative, zero or positive as `a` is older than, the same as or newer than `b`. */
export function compareVersions(a: string, b: string): number {
  const ka = versionKey(a);
  const kb = versionKey(b);
  for (let i = 0; i < Math.max(ka.length, kb.length); i++) {
    const d = (ka[i] ?? 0) - (kb[i] ?? 0);
    if (d !== 0) return d;
  }
  return 0;
}

export function versionLabel(version: string): string {
  return version === UNRELEASED ? "Unreleased" : version;
}

/** The newest release the feed knows, leaving out what has not shipped. */
export function latestRelease(feed: UpgradeFeed): string | undefined {
  return feed.versions
    .filter((v) => v.released && v.version !== UNRELEASED)
    .map((v) => v.version)
    .sort(compareVersions)
    .pop();
}

export interface Selection {
  /** The version being upgraded from; its own notes are behind the reader. */
  from: string;
  /** The version being upgraded to, inclusive. */
  to: string;
  /** Names of the modules the agent runs (module directory names). */
  modules: string[];
  /** Keep every note in the range, whatever modules it concerns. */
  allModules?: boolean;
  /** Leave out notes that need nothing from the reader. */
  actionOnly?: boolean;
  /** Leave out notes that are not security-relevant. */
  securityOnly?: boolean;
}

/**
 * Whether a note's tag concerns an agent running `modules`: it is one of the
 * feed's `service` areas (the agent itself, which every installation runs),
 * or a module the agent reports - under the name the agent gives it, which
 * `names` knows where it is not the tag. Two tags can share a name (the
 * Windows and the Unix system checks are both "CheckSystem"), and the agent
 * does not say which it has, so it is shown the notes of both.
 */
export function concerns(feed: UpgradeFeed, modules: string[]): (tag: string) => boolean {
  const running = new Set(modules);
  const service = new Set(feed.areas.service);
  return (tag) => service.has(tag) || running.has(feed.names[tag] ?? tag);
}

/**
 * The notes someone upgrading has to read: those of every version after
 * `from` up to and including `to`, that concern the agent (see `concerns`).
 * Newest version first, versions without a match left out.
 */
export function select(feed: UpgradeFeed, selection: Selection): UpgradeVersion[] {
  const concerned = concerns(feed, selection.modules);
  return feed.versions
    .filter((v) => compareVersions(v.version, selection.from) > 0 && compareVersions(v.version, selection.to) <= 0)
    .map((v) => ({
      ...v,
      notes: v.notes.filter(
        (note) =>
          (selection.allModules || note.modules.some(concerned)) &&
          (!selection.actionOnly || note.action !== "none") &&
          (!selection.securityOnly || note.security),
      ),
    }))
    .filter((v) => v.notes.length > 0)
    .sort((a, b) => compareVersions(b.version, a.version));
}

export interface Summary {
  total: number;
  required: number;
  conditional: number;
  security: number;
}

export function summarize(versions: UpgradeVersion[]): Summary {
  const notes = versions.flatMap((v) => v.notes);
  return {
    total: notes.length,
    required: notes.filter((n) => n.action === "required").length,
    conditional: notes.filter((n) => n.action === "conditional").length,
    security: notes.filter((n) => n.security).length,
  };
}
