/** What a failed discovery call means, for the page to say in words. */
export interface DiscoveryFailure {
  status?: number;
  message: string;
  /** 409: the modules that answer the probe, one per instance, to choose from. */
  candidates?: DiscoveryCandidate[];
}

/** One module (instance) that answers a probe, from a 409. */
export interface DiscoveryCandidate {
  module: string;
  instance: string;
}

/**
 * A discovery call's error, as RTK hands it over: `{ status, data }`, where
 * `data` is the `{ error, status }` the shared response handler makes of the
 * agent's plain-text reason.
 */
export function discoveryFailure(error: unknown): DiscoveryFailure | undefined {
  if (error === undefined || error === null) return undefined;
  if (typeof error !== "object") return { message: String(error) };
  const e = error as { status?: unknown; data?: unknown; error?: unknown };
  const status = typeof e.status === "number" ? e.status : undefined;
  let message = "";
  if (e.data && typeof e.data === "object" && "error" in e.data) message = String((e.data as { error: unknown }).error);
  else if (typeof e.data === "string") message = e.data;
  else if (typeof e.error === "string") message = e.error;
  switch (status) {
    case 403:
      return {
        status,
        message:
          "Discovery needs the discovery.run privilege, which your role does not have. Only the built-in full role holds it.",
      };
    case 404:
      return { status, message: message || "No loaded module answers this probe." };
    case 409: {
      // Several modules answer and none was named: the body is JSON naming them.
      try {
        const body = JSON.parse(message) as { error?: string; candidates?: DiscoveryCandidate[] };
        const candidates = body.candidates ?? [];
        return {
          status,
          message: body.error || `Several modules answer this probe (${candidates.map((c) => c.instance).join(", ")}).`,
          candidates,
        };
      } catch {
        return { status, message: message || "Several modules answer this probe." };
      }
    }
    case 429:
      return { status, message: message || "The probe is already running; try again in a moment." };
    default:
      return { status, message: message || `The request failed${status ? ` (HTTP ${status})` : ""}.` };
  }
}

export type DiscoveryRecord = { id: string } & Record<string, unknown>;

/** How many matching rows are put in the DOM: a full counter list runs to thousands. */
export const DISCOVERY_ROW_LIMIT = 200;

/**
 * The columns a probe's records use: `id` first, then every other key in the
 * order it is first met. Records of one probe share a shape, but nothing makes
 * them, so a key only some records carry still gets its column.
 */
export function recordColumns(records: DiscoveryRecord[]): string[] {
  const seen = new Set<string>(["id"]);
  const columns = ["id"];
  for (const record of records) {
    for (const key of Object.keys(record)) {
      if (!seen.has(key)) {
        seen.add(key);
        columns.push(key);
      }
    }
  }
  return columns;
}

export function cellText(value: unknown): string {
  if (value === undefined || value === null) return "";
  if (typeof value === "object") return JSON.stringify(value);
  return String(value);
}

/**
 * Every whitespace-separated word of the filter must appear, case
 * insensitively, somewhere in the record - the way `pdh --list --filter`
 * narrows the command-line listing.
 */
export function matchesFilter(record: DiscoveryRecord, filter: string): boolean {
  const words = filter.toLowerCase().split(/\s+/).filter(Boolean);
  if (words.length === 0) return true;
  const text = Object.values(record).map(cellText).join(" ").toLowerCase();
  return words.every((w) => text.includes(w));
}

/** The checks a counter path is an argument of. */
export const PDH_CHECKS = ["check_pdh", "check_counter"];

/**
 * A counter as a check_pdh argument. The argument line treats a backslash as
 * an escape (so `\"` is a quote inside a quoted value), and every counter path
 * is full of them, so each is doubled; the whole thing is quoted because the
 * names have spaces.
 */
export function counterArgument(path: string): string {
  return `"counter=${path.replace(/\\/g, "\\\\").replace(/"/g, '\\"')}"`;
}

/**
 * Why a field's suggestions are not there, in words for the line under it.
 * The field stays free text either way, so this only explains the gap.
 */
export function probeFieldReason(error: unknown, module: string): string {
  const failure = discoveryFailure(error);
  if (!failure) return "";
  switch (failure.status) {
    case 403:
      return "No suggestions: listing needs the discovery.run privilege.";
    case 404:
      return `No suggestions until ${module} is loaded: save the page, then open the list again.`;
    case 409:
      return `No suggestions: ${module} is loaded more than once; pick one on the Discovery page.`;
    default:
      return `No suggestions: ${failure.message}`;
  }
}
