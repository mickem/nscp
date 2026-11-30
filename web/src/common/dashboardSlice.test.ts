import { describe, expect, it, vi } from "vitest";
import {
  HISTORY_MAX_SAMPLES,
  HISTORY_RETENTION_MS,
  dashboardSlice,
  extractSample,
  samplesInWindow,
} from "./dashboardSlice";
import { Metrics, nsclientApi } from "../api/api";
import { makeStore } from "../test/test-utils";

const { reducer, actions } = dashboardSlice;
const initial = reducer(undefined, { type: "@@INIT" });

/** The action RTK Query dispatches when a /v2/metrics poll comes back. */
function metricsFulfilled(payload: Metrics, t: number) {
  return {
    type: `${nsclientApi.reducerPath}/executeQuery/fulfilled`,
    payload,
    meta: {
      fulfilledTimeStamp: t,
      requestStatus: "fulfilled",
      requestId: `r${t}`,
      arg: { endpointName: "getMetrics", originalArgs: undefined, queryCacheKey: "getMetrics(undefined)" },
    },
  };
}

const SNAPSHOT: Metrics = {
  "system.cpu.total.kernel": 12,
  "system.cpu.total.user": 34,
  "system.mem.physical.used": 4,
  "system.mem.physical.total": 16,
  "disk.io.C:.read_bytes_per_sec": 100,
  "disk.io.C:.write_bytes_per_sec": 200,
  "disk.io.D:.read_bytes_per_sec": 300,
  "disk.io.D:.write_bytes_per_sec": 400,
  "system.network.eth0.NetConnectionID": "LAN",
  "system.network.eth0.BytesReceivedPersec": 1000,
  "system.network.eth0.BytesSentPersec": 2000,
  "system.network.eth1.BytesReceivedPersec": 3000,
};

describe("extractSample", () => {
  it("records cpu, memory and every disk and adapter", () => {
    expect(extractSample(SNAPSHOT, 42)).toEqual({
      t: 42,
      cpu: { kernel: 12, user: 34 },
      mem: 25,
      disks: { "C:": { read: 100, write: 200 }, "D:": { read: 300, write: 400 } },
      nics: { eth0: { received: 1000, sent: 2000 }, eth1: { received: 3000 } },
    });
  });

  it("returns nothing for a snapshot without graphed metrics", () => {
    expect(extractSample({}, 1)).toBeUndefined();
    expect(extractSample(undefined, 1)).toBeUndefined();
    expect(extractSample({ "system.uptime.uptime": "3d", "system.cpu.total.kernel": "n/a" }, 1)).toBeUndefined();
  });
});

describe("samplesInWindow", () => {
  const samples = [1000, 2000, 3000, 4000].map((t) => ({ t, disks: {}, nics: {} }));

  it("keeps the samples within the window of the newest one", () => {
    expect(samplesInWindow(samples, 2000).map((s) => s.t)).toEqual([2000, 3000, 4000]);
    expect(samplesInWindow(samples, 60000)).toBe(samples);
    expect(samplesInWindow([], 1000)).toEqual([]);
  });
});

describe("dashboardSlice", () => {
  it("defaults to a 10s refresh rate and an empty history", () => {
    expect(initial.refreshRate).toBe(10000);
    expect(initial.samples).toEqual([]);
    expect(initial.hideDefaults).toBe(false);
  });

  it("records a sample for every metrics snapshot received", () => {
    let state = reducer(initial, metricsFulfilled(SNAPSHOT, 1000));
    state = reducer(state, metricsFulfilled({ ...SNAPSHOT, "system.cpu.total.user": 50 }, 2000));
    expect(state.samples.map((s) => s.t)).toEqual([1000, 2000]);
    expect(state.samples[1].cpu).toEqual({ kernel: 12, user: 50 });
  });

  it("ignores other endpoints, empty snapshots and replayed timestamps", () => {
    let state = reducer(initial, metricsFulfilled(SNAPSHOT, 1000));
    state = reducer(state, metricsFulfilled(SNAPSHOT, 1000));
    state = reducer(state, metricsFulfilled({}, 2000));
    const other = metricsFulfilled(SNAPSHOT, 3000);
    other.meta.arg.endpointName = "getDescribedMetrics";
    state = reducer(state, other);
    expect(state.samples.map((s) => s.t)).toEqual([1000]);
  });

  it("drops samples older than the retention period", () => {
    let state = reducer(initial, metricsFulfilled(SNAPSHOT, 1000));
    state = reducer(state, metricsFulfilled(SNAPSHOT, 2000));
    state = reducer(state, metricsFulfilled(SNAPSHOT, 1500 + HISTORY_RETENTION_MS));
    expect(state.samples.map((s) => s.t)).toEqual([2000, 1500 + HISTORY_RETENTION_MS]);
  });

  it("caps the number of samples", () => {
    let state = initial;
    for (let i = 1; i <= HISTORY_MAX_SAMPLES + 5; i++) {
      state = reducer(state, metricsFulfilled(SNAPSHOT, i));
    }
    expect(state.samples).toHaveLength(HISTORY_MAX_SAMPLES);
    expect(state.samples[0].t).toBe(6);
  });

  it("keeps the history when the refresh rate, disk or adapter changes", () => {
    let state = reducer(initial, metricsFulfilled(SNAPSHOT, 1000));
    state = reducer(state, actions.setRefreshRate(5000));
    state = reducer(state, actions.setSelectedNic("eth1"));
    state = reducer(state, actions.setSelectedDisk("D:"));
    expect(state.refreshRate).toBe(5000);
    expect(state.selectedNic).toBe("eth1");
    expect(state.selectedDisk).toBe("D:");
    expect(state.samples).toHaveLength(1);
  });

  it("records through the real store when the metrics query resolves", async () => {
    vi.stubGlobal("fetch", vi.fn(async () => new Response(JSON.stringify(SNAPSHOT), {
      status: 200,
      headers: { "Content-Type": "application/json" },
    })));
    const store = makeStore();
    await store.dispatch(nsclientApi.endpoints.getMetrics.initiate());
    expect(store.getState().dashboard.samples).toHaveLength(1);
    expect(store.getState().dashboard.samples[0].disks["D:"]).toEqual({ read: 300, write: 400 });
  });

  it("toggles hideDefaults", () => {
    let state = reducer(initial, actions.toggleHideDefaults());
    expect(state.hideDefaults).toBe(true);
    state = reducer(state, actions.toggleHideDefaults());
    expect(state.hideDefaults).toBe(false);
    state = reducer(state, actions.setHideDefaults(true));
    expect(state.hideDefaults).toBe(true);
  });
});
