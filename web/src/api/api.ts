import { createApi, fetchBaseQuery, FetchBaseQueryMeta } from "@reduxjs/toolkit/query/react";
import { BaseQueryFn, FetchArgs, FetchBaseQueryError } from "@reduxjs/toolkit/query";
import { RootState } from "../store/store.ts";
import { authSlice } from "../common/authSlice.ts";
import { FEED_URL, parseFeed, UpgradeFeed } from "../upgrades/feed.ts";

type EndpointList = { [key: string]: string };

export interface Page<Type> {
  content: Type;
  page: number;
  pages: number;
  limit: number;
  count: number;
}

export interface PaginatedQuery {
  page?: number;
  size?: number;
}

export interface LogQuery extends PaginatedQuery {
  level?: string;
}

export type Metrics = { [key: string]: string | number };
export type ApiErrorResponse = { error: string; status: number };

export const responseHandler = (response: Response): Promise<ApiErrorResponse | unknown> => {
  if (
    response.status === 400 ||
    response.status === 401 ||
    response.status === 403 ||
    response.status === 404 ||
    response.status === 409 ||
    response.status === 429 ||
    response.status === 500
  ) {
    return new Promise((resolve) => {
      response.text().then((text) => {
        resolve({ error: text, status: response.status });
      });
    });
  }
  return Promise.resolve(response.json());
};

/**
 * A settings path as it travels in a URL. The agent percent-decodes the path
 * a settings route names, so every segment is escaped: a section holding a
 * `%41` would otherwise be decoded into another section's name - and DELETE
 * is recursive - while a `?` or `#` would end the path early. `/` is the
 * separator and stays.
 */
export function settingsUrlPath(path: string): string {
  return path.split("/").map(encodeURIComponent).join("/");
}

export function transformPaginatedResponse<T>(apiResponse: T, meta: FetchBaseQueryMeta) {
  const count = +(meta?.response?.headers.get("X-Pagination-Count") || 0);
  const page = +(meta?.response?.headers.get("X-Pagination-Page") || 0);
  const limit = +(meta?.response?.headers.get("X-Pagination-Limit") || 0);
  const pages = Math.ceil(count / limit);
  return {
    content: apiResponse,
    page,
    limit,
    count,
    pages,
  } as Page<T>;
}

const encodeArgs = (args: string[]) => {
  return args
    .map((value) => {
      if (value === "") {
        return "";
      }
      if (value.includes("=")) {
        return value
          .split("=")
          .map((v) => `${encodeURIComponent(v)}`)
          .join("=");
      }
      return `${encodeURIComponent(value)}`;
    })
    .join("&");
};

interface Info {
  name: string;
  version: string;
  version_url: string;
}

/** Host tags: key=value facts contributed by modules (e.g. drives=c:,d:). */
export type Tags = { [key: string]: string };

/**
 * A node of the host-facts document. The tree the agent collects is made of
 * objects, lists and scalars, and a list holds either records (each with an
 * `id`) or plain strings — so a renderer has to handle all three rather than
 * assume the flat map tags can.
 */
export type FactValue = string | number | boolean | FactValue[] | { [key: string]: FactValue };

export interface Facts {
  /** Monotonic change counter; 0 is the empty document a fresh install reports. */
  revision: number;
  /** When the last round completed, ISO 8601 UTC; empty until one has. */
  collected: string;
  /** The subtree that was asked for, "" for the whole document. */
  path: string;
  /** Whether anything produced it — a set nobody enabled is absent, not an error. */
  found: boolean;
  /** The sets the loaded producers are configured to collect. */
  enabled: string[];
  /** Per-set collection errors from the last round; the set keeps its last value. */
  errors: { [set: string]: string };
  /**
   * When each set's values were read off the machine, keyed by set id. This is
   * what to show a reader: `collected` is when the core last *asked*, and a
   * producer that caches its snapshot answers every round with values that are
   * as old as the last real read.
   */
  gathered: { [set: string]: string };
  /** The document itself, or the subtree at `path`. */
  facts: FactValue;
}

interface Version {
  version: string;
}

export interface LogRecord {
  date: string;
  file: string;
  level: "critical" | "error" | "warning" | "info" | "success" | "debug" | "unknown";
  line: number;
  message: string;
}

export interface LogStatus {
  errors: number;
  last_error: string;
}

interface ModulesQuery {
  all: boolean;
}

export interface ModuleListItem {
  id: string;
  name: string;
  title: string;
  description: string;
  enabled: boolean;
  loaded: boolean;
  /** The module declared itself experimental: usable, but still moving. */
  experimental: boolean;
  metadata: {
    alias: string;
    plugin_id: string;
    /** What kind of module it is (module.json "category"), when it says. */
    category?: string;
  };
  load_url: string;
  unload_url: string;
  module_url: string;
}

interface Module {
  id: string;
  name: string;
  title: string;
  enabled: boolean;
  description: string;
  loaded: boolean;
  /** The module declared itself experimental: usable, but still moving. */
  experimental: boolean;
  metadata: {
    alias: string;
    plugin_id: string;
  };
  load_url: string;
  unload_url: string;
  disable_url: string;
  enable_url: string;
}

interface QueryListItem {
  name: string;
  title: string;
  plugin: string;
  description: string;
  /** The command declared itself experimental: usable, but still moving. */
  experimental: boolean;
  query_url: string;
}

export interface AliasListItem {
  name: string;
  title: string;
  plugin: string;
  description: string;
  /** Inherited from the command the alias stands for. */
  experimental: boolean;
  alias_url: string;
}

interface Query {
  name: string;
  title: string;
  plugin: string;
  description: string;
  /** The command declared itself experimental: usable, but still moving. */
  experimental: boolean;
  execute_nagios_url: string;
  execute_url: string;
}

/**
 * One option a query accepts, as the module described it to the registry.
 * `default_value` is the value the check uses when the option is left out;
 * `content_type` is "bool" for a flag and "string" for everything else.
 */
export interface QueryParameterHelp {
  name: string;
  default_value: string;
  required: boolean;
  repeatable: boolean;
  content_type: string;
  short_description: string;
  long_description: string;
}

/**
 * One filter keyword a query offers. The name carries a trailing "()" when the
 * keyword is a filter function rather than a variable - that suffix is how the
 * registry spells the difference, and it is passed on verbatim so the client
 * can split them the same way the interactive console does.
 */
export interface QueryFieldHelp {
  name: string;
  short_description: string;
  long_description: string;
}

/** Everything the agent knows about how to call one query. */
export interface QueryHelp {
  name: string;
  /**
   * The command the filter keywords belong to. Differs from `name` only for an
   * alias, which declares none of its own and borrows the target's.
   */
  keyword_source: string;
  parameters: QueryParameterHelp[];
  fields: QueryFieldHelp[];
}

export interface ExecuteQueryArgs {
  query: string;
  args: string[];
}

export interface QueryExecutionResultLinePerf {
  // `warning` / `critical` are JSON numbers for plain-numeric thresholds
  // (the historical case) and JSON strings when the upstream plugin used
  // Nagios range syntax (e.g. "4:5", ":10", "@0:90", "~:10"). See GitHub
  // issue #748 - the backend used to silently truncate ranges to their
  // numeric lower bound; consumers that did arithmetic on these fields
  // now need to guard against the string case (typeof === "number").
  critical: number | string;
  maximum: number;
  minimum: number;
  unit: string;
  value: number;
  warning: number | string;
}

export interface QueryExecutionResultLine {
  message: string;
  perf: {
    [key: string]: QueryExecutionResultLinePerf;
  };
}

export interface QueryExecutionResult {
  command: string;
  result: 0 | 1 | 2 | 3;
  lines: QueryExecutionResultLine[];
}

interface Script {}

// The agent's reload count and how its last reload went (see reload.ts).
export interface ReloadStatus {
  // Reloads finished since the agent started.
  generation: number;
  // Reloads asked for: finished, queued or running.
  requested: number;
  // When the last one finished, in seconds since the epoch; 0 before the first.
  finished: number;
  scope: string;
  success: boolean;
  failed: string[];
  raced: string[];
}

export interface SettingsStatus {
  context: string;
  type: string;
  has_changed: boolean;
  // Absent from an agent that does not count its reloads.
  reload?: ReloadStatus;
  // Whether `save` can work. False on a host where the agent may read its
  // configuration file and not write it (a packaged Linux or macOS install),
  // with the file and the reason in `read_only`. Absent from an older agent,
  // which is to be read as writable.
  writable?: boolean;
  read_only?: { file: string; reason: string; enable_command: string };
  // A configuration an earlier save staged, waiting for an administrator.
  pending?: { file: string; apply_command: string };
}

// What `save` answers (409) on an agent that may not write its
// configuration: nothing was saved, and - with `pending_file` - the
// configuration was staged there for an administrator to install.
export interface SettingsReadOnly {
  status: "read-only";
  message: string;
  file: string;
  reason: string;
  pending_file?: string;
  apply_command?: string;
  enable_command: string;
}

export interface Settings {
  key: string;
  path: string;
  value: string;
}

export interface SettingsCommand {
  command: "load" | "save" | "reload";
}

export interface SettingsCommandResult {
  status?: string;
  // Only for `reload`: the reload generation that says this reload has
  // been applied (ReloadStatus.generation).
  reload_generation?: number;
}

export type SettingsDiffChangeType =
  | "modified"
  | "added"
  | "removed"
  | "path_added"
  | "path_removed";

export interface SettingsDiffEntry {
  path: string;
  key: string;
  old_value: string;
  new_value: string;
  change_type: SettingsDiffChangeType;
  is_sensitive: boolean;
}

export interface SettingsDiff {
  entries: SettingsDiffEntry[];
  count: number;
}

// What GET /v2/settings/problems reports: sections and keys in the saved
// configuration that nothing reads. A `warning` is certainly wrong (a section
// without its leading '/', a misspelled section or key); an `info` entry is
// only unused by the modules that are loaded, and may belong to one that is
// not enabled.
export type SettingsProblemKind =
  | "orphan_key"
  | "relative_path"
  | "unknown_path"
  | "unknown_key"
  | "unused_path"
  | "unused_key";

export interface SettingsProblem {
  kind: SettingsProblemKind;
  severity: "warning" | "info";
  /** The file (or store) the entry is in. */
  source: string;
  path: string;
  key: string;
  /** The section or key the entry most likely meant, when there is one. */
  suggestion: string;
  message: string;
}

export interface SettingsProblems {
  problems: SettingsProblem[];
  count: number;
  warnings: number;
  /** The caller lacks settings.get: the report is left empty, not clean. */
  restricted?: boolean;
}

// Normalized shape for metadata autocomplete endpoints (counters, channels…).
// `value` is what's persisted; `label` is what the dropdown displays.
export interface MetadataOption {
  value: string;
  label: string;
}

// One probe a loaded module answers (GET /api/v2/discovery).
export interface DiscoveryProbe {
  name: string;
  /** "presence": what is installed and running; "detail": what a loaded module sees. */
  kind: string;
  description: string;
  module: string;
  /** The alias the module was loaded under, or its name: what `module` picks when a module is loaded twice. */
  instance: string;
  url: string;
}

// One discovery probe's answer (POST /api/v2/discovery/<probe>): records in
// the shape fact records have, each with an `id`.
export interface DiscoveryAnswer {
  probe: string;
  module: string;
  instance: string;
  warning?: string;
  records: ({ id: string } & Record<string, unknown>)[];
}

// One module the agent suggests from what is installed and running
// (GET /api/v2/discovery/recommendations).
export interface DiscoveryRecommendation {
  module: string;
  /** Loaded now: accepting means adding checks rather than loading it. */
  loaded: boolean;
  /** Enabled in the configuration, so it is loaded when the agent starts. Absent from an agent that predates the field. */
  enabled?: boolean;
  /** The check commands in it that apply. */
  commands: string[];
  /** Why, in a sentence for the user. */
  evidence: string;
  /** Suggested for every host (the basic health checks), not for anything found on this one. */
  baseline: boolean;
}

export interface DiscoveryRecommendations {
  recommendations: DiscoveryRecommendation[];
  /** A presence probe that could not be asked, and why. */
  notes: string[];
}

export interface EventEntry {
  index: number;
  event: string;
  date: string;
  data: { [key: string]: string };
}

/**
 * One entry of the core's failed-check log (/api/v2/failures): a query that
 * came back WARNING, CRITICAL or UNKNOWN, with the result as the check
 * produced it. `arguments` is only present when the agent records them
 * (`record arguments` under [/settings/core/failed checks] is `safe`, the
 * default, or `all`); under `safe` it holds the allow-listed options only.
 */
export interface FailedCheck {
  index: number;
  timestamp: number;
  date: string;
  age: number;
  /** Who dispatched the query: the module and, when known, the user (`WEBServer:admin`). */
  subject: string;
  /** 0 for a check a client asked for; 1+ for one run on behalf of another check. */
  depth: number;
  command: string;
  alias: string;
  status: 0 | 1 | 2 | 3;
  result: "OK" | "WARNING" | "CRITICAL" | "UNKNOWN";
  message: string;
  lines: QueryExecutionResultLine[];
  arguments?: string[];
  context: FailedCheckContextRef;
  /** The diagnostics snapshot it was recorded with. Absent from an agent that predates diagnostics. */
  diagnostics?: FailedCheckContextRef;
}

/**
 * Whether an entry was recorded with a metrics snapshot: `captured` when the
 * snapshot is still held (fetch it from /failures/<index>/context),
 * `disabled` when `capture metrics` was off, `evicted` when it was released
 * to stay within the budget, `too_large` when it was over the size cap and
 * `none` when the agent had not collected one yet.
 */
export type FailedCheckContextState = "captured" | "evicted" | "too_large" | "disabled" | "none";

export interface FailedCheckContextRef {
  state: FailedCheckContextState;
  snapshot_id?: number;
  captured_at?: number;
  /** Seconds between the snapshot and the failure. */
  age_at_failure?: number;
  size?: number;
}

/** Per-key metadata, as /api/v2/metrics?meta=1 describes it. */
export interface MetricMetadata {
  type: string;
  help?: string;
  unit?: string;
  labels?: { [key: string]: string };
}

/** GET /api/v2/metrics?meta=1: the values and, keyed alike, what each one means. */
export interface DescribedMetrics {
  metrics: Metrics;
  metadata: { [key: string]: MetricMetadata };
}

/** What `prune metrics` and `prune pattern` took out of a snapshot before it was kept. */
export interface FailedCheckContextPruned {
  rules: string;
  zeros: number;
  empty: number;
  duplicates: number;
  /** The `prune pattern` entries (lower-cased) and how many metrics they excluded. */
  patterns: string[];
  excluded: number;
  /** Each collapsed instance prefix and the instance it was identical to. */
  collapsed: { [key: string]: string };
}

/** One column of a diagnostics section. */
export interface DiagnosticsColumn {
  name: string;
  type: "string" | "int" | "float" | "timestamp" | "bool";
  unit?: string;
  description?: string;
}

/**
 * One diagnostics section: a small table, its rows objects keyed by column
 * name. Timestamps (`captured_at`, a `timestamp` cell) are ISO 8601 UTC; a
 * missing cell is null. `error` is set when the producer could not collect it.
 */
export interface DiagnosticsSection {
  source: string;
  description?: string;
  captured_at: string;
  truncated: boolean;
  error?: string;
  columns: DiagnosticsColumn[];
  rows: { [column: string]: string | number | boolean | null }[];
}

/** The diagnostics a failure was recorded with; `sections` only when `state` is `captured`. */
export interface FailedCheckDiagnostics extends FailedCheckContextRef {
  sections?: { [name: string]: DiagnosticsSection };
}

/** One section of GET /api/v2/diagnostics: what the table is, without its rows. */
export interface DiagnosticsSectionSummary {
  name: string;
  source: string;
  description?: string;
  captured_at: string;
  truncated: boolean;
  error?: string;
  /** The number of rows the section holds. */
  rows: number;
}

/**
 * GET /api/v2/diagnostics: the sections of the latest snapshot. `enabled`
 * false with no sections means `capture diagnostics` is off, not idle;
 * `snapshot_id` is 0 before the first round.
 */
export interface DiagnosticsList {
  enabled: boolean;
  snapshot_id: number;
  captured_at: string;
  max_rows: number;
  /** Sections left out over the per-snapshot cap or as a duplicate name. */
  dropped: number;
  /** Sections `prune pattern` left out. */
  excluded: string[];
  count: number;
  sections: DiagnosticsSectionSummary[];
}

/** GET /api/v2/diagnostics/<section>: one section of the latest snapshot. */
export interface DiagnosticsSectionResponse extends DiagnosticsSection {
  name: string;
  snapshot_id: number;
}

export interface DiagnosticsSectionArgs {
  name: string;
  /**
   * The snapshot the list named. Not sent: it only keys the cache, so a
   * section is fetched again when the snapshot moved on and not otherwise.
   */
  snapshotId: number;
}

/**
 * Passed as an endpoint's `extraOptions` to keep the session on a 403. The
 * server answers a missing grant with the same 403 as an expired token; for a
 * grant no built-in role holds, logging the user out is the wrong reading.
 * An expired token is still caught by the shell's own polling.
 */
interface ApiExtraOptions {
  keepSessionOn403?: boolean;
}

/** GET /api/v2/failures/<index>/context. `metrics` only when `state` is `captured`. */
export interface FailedCheckContext extends FailedCheckContextRef {
  index: number;
  timestamp: number;
  metrics?: Metrics;
  metadata?: { [key: string]: MetricMetadata };
  pruned?: FailedCheckContextPruned;
  /** Absent from an agent that predates diagnostics. */
  diagnostics?: FailedCheckDiagnostics;
}

/** The log and how it is configured, so the UI can say "off" or "no arguments". */
export interface FailedChecks {
  enabled: boolean;
  max_entries: number;
  arguments_recorded: boolean;
  /**
   * `record arguments`: `none`, `safe` (only allow-listed options are kept)
   * or `all`. Absent from an agent that predates the setting's modes.
   */
  arguments_mode?: "none" | "safe" | "all";
  statuses: string;
  last_index: number;
  dropped: number;
  capture_metrics: boolean;
  context_budget: number;
  max_context_size: number;
  context_bytes_used: number;
  /** Absent from an agent that predates diagnostics. */
  capture_diagnostics?: boolean;
  diagnostics_rows?: number;
  count: number;
  entries: FailedCheck[];
}

export interface FailedChecksArgs {
  limit?: number;
}

export interface SettingsDescription {
  default_value: string;
  description: string;
  icon: string;
  is_advanced_key: boolean;
  is_object: boolean;
  is_sample_key: boolean;
  is_template_key: boolean;
  key: string;
  path: string;
  type: string;
  plugins: string[];
  sample_usage: string;
  title: string;
  value: string;
  /**
   * The environment variable of the agent that supplies `value`, when one
   * overrides the configuration. The agent refuses to store a value for such
   * a key. Absent otherwise, and from an agent that predates the overrides.
   */
  overridden_by?: string;
}

const baseQuery = fetchBaseQuery({
  baseUrl: "/api",
  prepareHeaders: (headers, { getState }) => {
    if (!headers.has("authorization")) {
      const token = (getState() as RootState).auth.token;
      headers.set("authorization", `Bearer ${token}`);
    }
    if (!headers.has("Content-Type")) {
      headers.set("Content-Type", "application/json");
    }
    return headers;
  },
  validateStatus: (response) => {
    return response.status >= 200 && response.status <= 299;
  },
  responseHandler: (response: Response): Promise<ApiErrorResponse | unknown> => {
    if (response.status === 400 || response.status === 401 || response.status === 403 || response.status === 404) {
      return new Promise((resolve) => {
        response.text().then((text) => {
          resolve({ error: text, status: response.status });
        });
      });
    }
    return Promise.resolve(response.json());
  },
});

const baseQueryWithAuthFail: BaseQueryFn<string | FetchArgs, unknown, FetchBaseQueryError> = async (
  args,
  api,
  extraOptions,
) => {
  const result = await baseQuery(args, api, extraOptions);
  const keepSession = (extraOptions as ApiExtraOptions | undefined)?.keepSessionOn403 === true;
  if (result.error && result.error.status === 403 && !keepSession) {
    api.dispatch(authSlice.actions.removeToken());
    // Drop every cached response from the previous session so a re-login
    // doesn't show stale data while the new requests are in flight.
    api.dispatch(nsclientApi.util.resetApiState());
  }
  return result;
};

// Every cache tag in the API. Mutations that touch state across the whole
// service (module load/unload, etc.) invalidate this list so all queries
// refetch instead of having to enumerate the affected tags by hand.
export const ALL_API_TAGS = [
  "Endpoints",
  "Info",
  "Tags",
  "Facts",
  "Version",
  "Logs",
  "Modules",
  "Module",
  "Query",
  "Queries",
  "Aliases",
  "Scripts",
  "Settings",
  "SettingsStatus",
  "SettingsDescriptions",
  "SettingsProblems",
  "LogStatus",
  "Metrics",
  "Events",
  "Failures",
  "Diagnostics",
  "Discovery",
] as const;

export const nsclientApi = createApi({
  reducerPath: "api",
  baseQuery: baseQueryWithAuthFail,
  tagTypes: [
    "Endpoints",
    "Info",
    "Tags",
    "Facts",
    "Version",
    "Logs",
    "Modules",
    "Module",
    "Query",
    "Queries",
    "Aliases",
    "Scripts",
    "Settings",
    "SettingsStatus",
    "SettingsDescriptions",
    "SettingsProblems",
    "LogStatus",
    "Metrics",
    "Events",
    "Failures",
    "Diagnostics",
    "Discovery",
  ],
  endpoints: (builder) => ({
    getEndpoints: builder.query<EndpointList, void>({
      query: () => ({
        url: "/v2",
      }),
      providesTags: ["Endpoints"],
    }),
    getInfo: builder.query<Info, void>({
      query: () => ({
        url: "/v2/info",
      }),
      providesTags: ["Info"],
    }),
    getVersion: builder.query<Version, void>({
      query: () => ({
        url: "/v2/info/version",
      }),
      providesTags: ["Version"],
    }),
    getTags: builder.query<Tags, void>({
      query: () => ({
        url: "/v2/tags",
      }),
      providesTags: ["Tags"],
    }),
    getFacts: builder.query<Facts, void>({
      query: () => ({
        url: "/v2/facts",
      }),
      providesTags: ["Facts"],
    }),
    refreshFacts: builder.mutation<Facts, void>({
      query: () => ({
        url: "/v2/facts/commands/refresh",
        method: "POST",
      }),
      // The round may change any set, so let the cached document go rather
      // than trusting the body this returns to be what the next reader wants.
      invalidatesTags: ["Facts"],
    }),
    getLogs: builder.query<Page<LogRecord[]>, LogQuery>({
      query: ({ page, size, level }) => ({
        url: `/v2/logs?page=${page || 0}&size=${size || 10}${level ? `&level=${level}` : ""}`,
        responseHandler,
      }),
      providesTags: ["Logs"],
      transformResponse: transformPaginatedResponse<LogRecord[]>,
    }),
    getLogStatus: builder.query<LogStatus, void>({
      query: () => ({
        url: "/v2/logs/status",
        responseHandler,
      }),
      providesTags: ["LogStatus"],
    }),
    resetLogStatus: builder.mutation<void, void>({
      query: () => ({
        url: "/v2/logs/status",
        method: "DELETE",
        // The answer has an empty body, which is not JSON.
        responseHandler: "text",
      }),
      // Reading the log does not imply logs.delete, which this needs.
      extraOptions: { keepSessionOn403: true } satisfies ApiExtraOptions,
      invalidatesTags: ["LogStatus", "Logs"],
    }),
    getModules: builder.query<ModuleListItem[], ModulesQuery>({
      query: ({ all }) => ({
        url: `/v2/modules?all=${all ? "true" : "false"}`,
      }),
      providesTags: ["Modules"],
    }),
    // The same list, for a reader that can do without it (the upgrade notes,
    // on every user's dashboard): a role without modules.list is told the
    // list is unavailable rather than logged out.
    getModulesIfAllowed: builder.query<ModuleListItem[], void>({
      query: () => ({
        url: "/v2/modules?all=true",
      }),
      providesTags: ["Modules"],
      extraOptions: { keepSessionOn403: true } satisfies ApiExtraOptions,
    }),
    getModule: builder.query<Module, string>({
      query: (id) => ({
        url: `/v2/modules/${id}`,
      }),
      providesTags: (_result, _error, id) => [{ type: "Module", id }],
    }),
    loadModule: builder.mutation<string, string>({
      query: (id) => ({
        url: `/v2/modules/${id}/commands/load`,
        method: "GET",
      }),
      // Loading a module exposes new endpoints, queries, settings, metrics,
      // etc. — refetch everything rather than listing the affected tags.
      invalidatesTags: () => [...ALL_API_TAGS],
    }),
    unloadModule: builder.mutation<string, string>({
      query: (id) => ({
        url: `/v2/modules/${id}/commands/unload`,
        method: "GET",
      }),
      // Unloading similarly removes endpoints/queries/settings — full refetch.
      invalidatesTags: () => [...ALL_API_TAGS],
    }),
    enableModule: builder.mutation<string, string>({
      query: (id) => ({
        url: `/v2/modules/${id}/commands/enable`,
        method: "GET",
      }),
      invalidatesTags: (_result, _error, id) => [{ type: "Module", id }, { type: "Modules" }],
    }),
    disableModule: builder.mutation<string, string>({
      query: (id) => ({
        url: `/v2/modules/${id}/commands/disable`,
        method: "GET",
      }),
      invalidatesTags: (_result, _error, id) => [{ type: "Module", id }, { type: "Modules" }],
    }),
    getQueries: builder.query<QueryListItem[], void>({
      query: () => ({
        url: "/v2/queries",
      }),
      providesTags: ["Queries"],
    }),
    getAliases: builder.query<AliasListItem[], void>({
      query: () => ({
        url: "/v2/aliases",
      }),
      providesTags: ["Aliases"],
    }),
    getQuery: builder.query<Query, string>({
      query: (id) => ({
        url: `/v2/queries/${id}`,
      }),
      providesTags: (_result, _error, id) => [{ type: "Query", id }],
    }),
    getQueryHelp: builder.query<QueryHelp, string>({
      query: (id) => ({
        url: `/v2/queries/${id}/help`,
      }),
      providesTags: (_result, _error, id) => [{ type: "Query", id }],
    }),
    executeQuery: builder.mutation<QueryExecutionResult, ExecuteQueryArgs>({
      query: ({ query, args }) => ({
        url: `/v2/queries/${query}/commands/execute?${encodeArgs(args)}`,
        method: "GET",
      }),
      invalidatesTags: ["Logs"],
    }),
    executeNagiosQuery: builder.mutation<EndpointList, string>({
      query: (id) => ({
        url: `/v2/queries/${id}/commands/execute_nagios`,
        method: "GET",
      }),
      invalidatesTags: ["Logs"],
    }),
    getScripts: builder.query<Script[], void>({
      query: () => ({
        url: "/v2/scripts",
      }),
      providesTags: ["Scripts"],
    }),
    getSettingsStatus: builder.query<SettingsStatus, void>({
      query: () => ({
        url: "/v2/settings/status",
      }),
      providesTags: ["SettingsStatus"],
    }),
    getSettingsDiff: builder.query<SettingsDiff, void>({
      query: () => ({
        url: "/v2/settings/diff",
      }),
      providesTags: ["SettingsStatus", "Settings"],
    }),
    // Recomputed whenever the configuration or the set of loaded modules
    // changes: either can make an entry used or unused.
    getSettingsProblems: builder.query<SettingsProblems, void>({
      query: () => ({
        url: "/v2/settings/problems",
      }),
      providesTags: ["SettingsProblems", "Settings", "Modules"],
    }),
    getSettings: builder.query<Settings[], void>({
      query: () => ({
        url: "/v2/settings",
      }),
      providesTags: ["Settings"],
    }),
    getSettingsDescriptions: builder.query<SettingsDescription[], void>({
      query: () => ({
        url: "/v2/settings/descriptions",
      }),
      providesTags: ["SettingsDescriptions"],
    }),
    updateSettings: builder.mutation<string, Settings>({
      query: (settings) => ({
        url: `/v2/settings`,
        method: "PUT",
        body: {
          ...settings,
        },
      }),
      invalidatesTags: () => [
        { type: "Settings" },
        { type: "SettingsStatus" },
        { type: "SettingsDescriptions" },
      ],
    }),
    // DELETE /v2/settings<path>            -> remove the entire path
    // DELETE /v2/settings<path>?key=<name> -> remove a single key
    deleteSettings: builder.mutation<void, { path: string; key?: string }>({
      query: ({ path, key }) => ({
        url: `/v2/settings${settingsUrlPath(path)}${key ? `?key=${encodeURIComponent(key)}` : ""}`,
        method: "DELETE",
        // The settings DELETE endpoint may return an empty body or plain text
        // on success. The default responseHandler calls response.json() which
        // throws on an empty body — handle both cases gracefully.
        responseHandler: async (response: Response) => {
          const text = await response.text();
          if (!text) return undefined;
          try {
            return JSON.parse(text);
          } catch {
            return text;
          }
        },
      }),
      invalidatesTags: () => [
        { type: "Settings" },
        { type: "SettingsStatus" },
        { type: "SettingsDescriptions" },
      ],
    }),
    settingsCommand: builder.mutation<SettingsCommandResult | null, SettingsCommand>({
      query: (settings) => ({
        url: `/v2/settings/command`,
        method: "POST",
        body: {
          ...settings,
        },
      }),
      // Not for `reload`: it is only queued when this is answered, so a
      // refetch now would read the agent as it was. useReloadAgent()
      // (reload.ts) invalidates once the reload has finished - use that
      // rather than sending `reload` through here.
      invalidatesTags: (_result, _error, { command }) =>
        command === "reload"
          ? []
          : [
              { type: "Settings" },
              { type: "SettingsStatus" },
              { type: "SettingsDescriptions" },
              { type: "Queries" },
              { type: "Modules" },
            ],
    }),
    login: builder.mutation<string, { username: string; password: string }>({
      query: ({ username, password }) => ({
        headers: {
          Authorization: `Basic ${btoa(`${username}:${password}`)}`,
        },
        url: "/v2/login",
        method: "GET",
        responseHandler: async (response: Response) => {
          if (!response.ok) {
            throw new Error("Failed to login");
          }
          const payload = await response.json();
          return payload.key;
        },
      }),
    }),
    // Revoking the session token server-side is the other half of logging
    // out: without it the bearer stays valid for its full eight hours, so a
    // token captured from a shared machine, a browser profile backup or a
    // proxy log keeps full access long after the admin pressed "log out".
    // Errors are not surfaced - the client-side state is cleared either way,
    // and a token the server has already forgotten (or a server that is gone)
    // must not leave the UI logged in.
    logout: builder.mutation<void, void>({
      query: () => ({
        url: "/v2/login",
        method: "DELETE",
        responseHandler: async () => undefined,
      }),
    }),
    getMetrics: builder.query<Metrics, void>({
      query: () => ({
        url: "/v2/metrics",
      }),
      providesTags: ["Metrics"],
    }),
    getDescribedMetrics: builder.query<DescribedMetrics, void>({
      query: () => ({
        url: "/v2/metrics?meta=1",
        // The body is empty until the agent has collected its first snapshot,
        // which is "no metrics yet" rather than a failed request.
        responseHandler: async (response: Response) => {
          const text = await response.text();
          if (!response.ok) return { error: text, status: response.status };
          return text.trim() ? JSON.parse(text) : {};
        },
      }),
      transformResponse: (body: Partial<DescribedMetrics> | null) => ({
        metrics: body?.metrics ?? {},
        metadata: body?.metadata ?? {},
      }),
      providesTags: ["Metrics"],
    }),
    getEvents: builder.query<EventEntry[], void>({
      query: () => ({
        url: "/v2/events",
      }),
      providesTags: ["Events"],
    }),
    clearEvents: builder.mutation<void, void>({
      query: () => ({
        url: "/v2/events",
        method: "DELETE",
        responseHandler: async (response: Response) => {
          const text = await response.text();
          if (!text) return undefined;
          try {
            return JSON.parse(text);
          } catch {
            return text;
          }
        },
      }),
      invalidatesTags: ["Events"],
    }),
    getFailures: builder.query<FailedChecks, FailedChecksArgs | void>({
      query: (args) => ({
        url: args && args.limit ? `/v2/failures?limit=${args.limit}` : "/v2/failures",
      }),
      providesTags: ["Failures"],
    }),
    getFailureContext: builder.query<FailedCheckContext, number>({
      query: (index) => ({
        url: `/v2/failures/${index}/context`,
      }),
      providesTags: ["Failures"],
    }),
    clearFailures: builder.mutation<void, void>({
      query: () => ({
        url: "/v2/failures",
        method: "DELETE",
      }),
      invalidatesTags: ["Failures"],
    }),
    getDiagnostics: builder.query<DiagnosticsList, void>({
      query: () => ({
        url: "/v2/diagnostics",
      }),
      providesTags: ["Diagnostics"],
      extraOptions: { keepSessionOn403: true } satisfies ApiExtraOptions,
    }),
    getDiagnosticsSection: builder.query<DiagnosticsSectionResponse, DiagnosticsSectionArgs>({
      query: ({ name }) => ({
        url: `/v2/diagnostics/${encodeURIComponent(name)}`,
      }),
      providesTags: ["Diagnostics"],
      extraOptions: { keepSessionOn403: true } satisfies ApiExtraOptions,
    }),
    // The probes the loaded modules answer. Behind discovery.run, which most
    // roles lack, so a 403 is an answer for the page to explain rather than
    // a reason to end the session.
    getDiscoveryProbes: builder.query<DiscoveryProbe[], void>({
      query: () => ({
        url: "/v2/discovery",
        responseHandler,
      }),
      providesTags: ["Discovery"],
      extraOptions: { keepSessionOn403: true } satisfies ApiExtraOptions,
    }),
    // Run one probe now. A mutation: every call runs it again on the agent,
    // and the agent keeps nothing, so there is no cached answer to share.
    // `module` (an instance or module name) picks the answering module when
    // several answer the probe; without it the agent refuses with 409 rather
    // than guess.
    runDiscoveryProbe: builder.mutation<DiscoveryAnswer, { probe: string; module?: string }>({
      query: ({ probe, module }) => ({
        url: `/v2/discovery/${encodeURIComponent(probe)}${module ? `?module=${encodeURIComponent(module)}` : ""}`,
        method: "POST",
        responseHandler,
      }),
      extraOptions: { keepSessionOn403: true } satisfies ApiExtraOptions,
    }),
    // The modules worth enabling on this host. Runs the two presence probes
    // on the agent, so the answer is kept for a few minutes rather than asked
    // again on every visit to the module list.
    getDiscoveryRecommendations: builder.query<DiscoveryRecommendations, void>({
      query: () => ({
        url: "/v2/discovery/recommendations",
        responseHandler,
      }),
      providesTags: ["Discovery"],
      keepUnusedDataFor: 300,
      extraOptions: { keepSessionOn403: true } satisfies ApiExtraOptions,
    }),
    // The performance counters on this host: the pdh.counters discovery
    // probe (CheckSystem, Windows). A POST because a probe runs when asked;
    // it takes no arguments and the agent keeps nothing it returns.
    getCounterMetadata: builder.query<MetadataOption[], void>({
      query: () => ({
        url: "/v2/discovery/pdh.counters",
        method: "POST",
      }),
      transformResponse: (raw: DiscoveryAnswer) =>
        Array.isArray(raw?.records) ? raw.records.map((r) => ({ value: r.id, label: r.id })) : [],
    }),
    getChannelMetadata: builder.query<MetadataOption[], void>({
      query: () => ({
        url: "/v2/metadata/channels",
      }),
      transformResponse: (raw: { name: string; plugins?: string[] }[]) => {
        const channels = Array.isArray(raw)
          ? raw.map((c) => ({
              value: c.name,
              label:
                c.plugins && c.plugins.length > 0
                  ? `${c.name} (${c.plugins.join(", ")})`
                  : c.name,
            }))
          : [];
        // Synthetic destinations (not registered as channels) — surface them
        // at the top so users can find them without scrolling.
        return [
          { value: "noop", label: "noop (drop the message)" },
          { value: "event", label: "event (raise an event)" },
          ...channels,
        ];
      },
    }),
    // The one request that does not go to the agent: the upgrade notes, from
    // the documentation site. It is made with a bare fetch on purpose - the
    // base query would hand the agent's session token to another host - and
    // without credentials or a referrer. See upgrades/useUpgradeNotes.ts for
    // how a reader turns it off.
    getUpgradeFeed: builder.query<UpgradeFeed, void>({
      queryFn: async () => {
        try {
          const response = await fetch(FEED_URL, {
            credentials: "omit",
            referrerPolicy: "no-referrer",
            headers: { Accept: "application/json" },
          });
          if (!response.ok) {
            return { error: { status: "CUSTOM_ERROR", error: `nsclient.org answered ${response.status}.` } };
          }
          return { data: parseFeed(await response.json()) };
        } catch (e) {
          const error =
            e instanceof Error && !(e instanceof TypeError) && !(e instanceof SyntaxError)
              ? e.message
              : "The upgrade notes could not be downloaded from nsclient.org. This browser may have no way out to the internet.";
          return { error: { status: "CUSTOM_ERROR", error } };
        }
      },
      // The notes change with a release, not while someone reads them.
      keepUnusedDataFor: 3600,
    }),
  }),
});

export const {
  useGetEndpointsQuery,
  useGetInfoQuery,
  useGetVersionQuery,
  useGetTagsQuery,
  useGetFactsQuery,
  useRefreshFactsMutation,
  useGetLogsQuery,
  useGetModulesQuery,
  useGetModuleQuery,
  useGetQueriesQuery,
  useGetAliasesQuery,
  useGetQueryQuery,
  useGetQueryHelpQuery,
  useExecuteQueryMutation,
  useExecuteNagiosQueryMutation,
  useGetScriptsQuery,
  useGetSettingsStatusQuery,
  useGetSettingsQuery,
  useGetSettingsDescriptionsQuery,
  useGetSettingsDiffQuery,
  useGetSettingsProblemsQuery,
  useUpdateSettingsMutation,
  useDeleteSettingsMutation,
  useSettingsCommandMutation,
  useUnloadModuleMutation,
  useLoadModuleMutation,
  useEnableModuleMutation,
  useDisableModuleMutation,
  useGetLogStatusQuery,
  useResetLogStatusMutation,
  useLoginMutation,
  useLogoutMutation,
  useGetMetricsQuery,
  useGetDescribedMetricsQuery,
  useGetCounterMetadataQuery,
  useGetDiscoveryProbesQuery,
  useRunDiscoveryProbeMutation,
  useGetDiscoveryRecommendationsQuery,
  useGetChannelMetadataQuery,
  useGetUpgradeFeedQuery,
  useGetModulesIfAllowedQuery,
  useGetEventsQuery,
  useClearEventsMutation,
  useGetFailuresQuery,
  useGetFailureContextQuery,
  useClearFailuresMutation,
  useGetDiagnosticsQuery,
  useGetDiagnosticsSectionQuery,
} = nsclientApi;
