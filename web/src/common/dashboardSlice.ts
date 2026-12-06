import { createSlice, PayloadAction } from "@reduxjs/toolkit";
import { Metrics, nsclientApi } from "../api/api.ts";
import { parseMetrics } from "../metric_parser.ts";

/** How many refresh intervals a dashboard graph spans. */
export const HISTORY_SIZE = 30;
/**
 * How long samples are remembered. It covers the widest graph the dashboard
 * can draw (HISTORY_SIZE points at the slowest refresh rate, one minute), so
 * slowing the refresh rate down widens the graph over data already collected.
 */
export const HISTORY_RETENTION_MS = 30 * 60 * 1000;
/** Hard cap, should the clock jump or a caller poll faster than the UI offers. */
export const HISTORY_MAX_SAMPLES = 2000;

/**
 * Everything the dashboard graphs need from one metrics snapshot. Every disk
 * and every network adapter is recorded, not just the one currently shown, so
 * switching between them (or leaving the dashboard) does not lose history.
 */
export interface DashboardSample {
  /** When the snapshot was received (ms since the epoch). */
  t: number;
  cpu?: { kernel?: number; user?: number };
  /** Physical memory in use, percent. */
  mem?: number;
  /** Bytes per second, keyed by disk instance. */
  disks: Record<string, { read?: number; write?: number }>;
  /** Bytes per second, keyed by network adapter instance. */
  nics: Record<string, { received?: number; sent?: number }>;
}

interface DashboardState {
  refreshRate: number;
  selectedNic: string;
  selectedDisk: string;
  /** Oldest first. */
  samples: DashboardSample[];
  // When true, the settings list views hide rows whose stored value matches
  // the schema default (or is empty and therefore falls back to the default).
  // Toggled from the top bar.
  hideDefaults: boolean;
}

const initialState: DashboardState = {
  refreshRate: 10000,
  selectedNic: "",
  selectedDisk: "",
  samples: [],
  hideDefaults: false,
};

function num(value: unknown): number | undefined {
  if (value === undefined || value === null || value === "") return undefined;
  const n = Number(value);
  return Number.isFinite(n) ? n : undefined;
}

/** Pick the graphed values out of a metrics snapshot; undefined when it has none. */
export function extractSample(metrics: Metrics | undefined, t: number): DashboardSample | undefined {
  const sample: DashboardSample = { t, disks: {}, nics: {} };
  let memUsed: number | undefined;
  let memTotal: number | undefined;
  let found = false;
  for (const m of parseMetrics(metrics).metrics) {
    const value = num(m.value);
    if (value === undefined) continue;
    if (m.key === "system.cpu.total.kernel") {
      sample.cpu = { ...sample.cpu, kernel: value };
      found = true;
    } else if (m.key === "system.cpu.total.user") {
      sample.cpu = { ...sample.cpu, user: value };
      found = true;
    } else if (m.key === "system.mem.physical.used") {
      memUsed = value;
    } else if (m.key === "system.mem.physical.total") {
      memTotal = value;
    } else if (m.module === "disk" && m.type === "io" && m.instance) {
      if (m.metric === "read_bytes_per_sec") {
        sample.disks[m.instance] = { ...sample.disks[m.instance], read: value };
        found = true;
      } else if (m.metric === "write_bytes_per_sec") {
        sample.disks[m.instance] = { ...sample.disks[m.instance], write: value };
        found = true;
      }
    } else if (m.type === "network" && m.instance) {
      if (m.metric === "BytesReceivedPersec") {
        sample.nics[m.instance] = { ...sample.nics[m.instance], received: value };
        found = true;
      } else if (m.metric === "BytesSentPersec") {
        sample.nics[m.instance] = { ...sample.nics[m.instance], sent: value };
        found = true;
      }
    }
  }
  if (memUsed !== undefined && memTotal) {
    sample.mem = Math.round((1000 * memUsed) / memTotal) / 10;
    found = true;
  }
  return found ? sample : undefined;
}

/** The samples a graph spanning `windowMs` up to the newest sample shows. */
export function samplesInWindow(samples: DashboardSample[], windowMs: number): DashboardSample[] {
  if (samples.length === 0) return samples;
  const from = samples[samples.length - 1].t - windowMs;
  const first = samples.findIndex((s) => s.t >= from);
  return first <= 0 ? samples : samples.slice(first);
}

export const dashboardSlice = createSlice({
  name: "dashboard",
  initialState,
  reducers: {
    setRefreshRate(state, action: PayloadAction<number>) {
      state.refreshRate = action.payload;
    },
    setSelectedNic(state, action: PayloadAction<string>) {
      state.selectedNic = action.payload;
    },
    setSelectedDisk(state, action: PayloadAction<string>) {
      state.selectedDisk = action.payload;
    },
    toggleHideDefaults(state) {
      state.hideDefaults = !state.hideDefaults;
    },
    setHideDefaults(state, action: PayloadAction<boolean>) {
      state.hideDefaults = action.payload;
    },
  },
  extraReducers: (builder) => {
    // Recorded here rather than by the widgets, so the history keeps growing
    // on every page as long as something polls the metrics (MainPage does).
    builder.addMatcher(nsclientApi.endpoints.getMetrics.matchFulfilled, (state, action) => {
      const t = action.meta.fulfilledTimeStamp;
      const last = state.samples[state.samples.length - 1];
      if (last && t <= last.t) return;
      const sample = extractSample(action.payload, t);
      if (!sample) return;
      state.samples.push(sample);
      let drop = Math.max(0, state.samples.length - HISTORY_MAX_SAMPLES);
      while (drop < state.samples.length && state.samples[drop].t < t - HISTORY_RETENTION_MS) drop++;
      if (drop > 0) state.samples.splice(0, drop);
    });
  },
});

export const {
  setRefreshRate,
  setSelectedNic,
  setSelectedDisk,
  toggleHideDefaults,
  setHideDefaults,
} = dashboardSlice.actions;
