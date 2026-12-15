import { describe, expect, it } from "vitest";
import { parseMetrics } from "../metric_parser";
import { extractSample } from "./dashboardSlice";
import { diskIoInstances, networkInstances } from "./dashboardInstances";

// What the Disk I/O and Network cards offer at each metrics level: the
// instances at `full`, and the agent's aggregate alone at `summary`, where it
// is all the section publishes.
describe("dashboard instances", () => {
  it("offers the disks and leaves _Total out beside them", () => {
    const { metrics } = parseMetrics({
      "disk.io.sda.read_bytes_per_sec": 10,
      "disk.io.sdb.read_bytes_per_sec": 20,
      "disk.io._Total.read_bytes_per_sec": 30,
    });
    expect(diskIoInstances(metrics)).toEqual(["sda", "sdb"]);
  });

  it("offers _Total when a summary publishes nothing else", () => {
    const payload = { "disk.io._Total.read_bytes_per_sec": 30, "disk.io._Total.write_bytes_per_sec": 5 };
    expect(diskIoInstances(parseMetrics(payload).metrics)).toEqual(["_Total"]);
    // ...and the history has a series for it to draw.
    expect(extractSample(payload, 0)?.disks["_Total"]).toEqual({ read: 30, write: 5 });
  });

  it("offers no disk without disk I/O metrics", () => {
    expect(diskIoInstances(parseMetrics({ "disk.free.C:.total": 1 }).metrics)).toEqual([]);
  });

  it("offers the adapters by connection name and leaves the total out beside them", () => {
    const { metrics } = parseMetrics({
      "system.network.Intel.NetConnectionID": "Ethernet",
      "system.network.Intel.BytesReceivedPersec": 100,
      "system.network.total.BytesReceivedPersec": 100,
    });
    expect([...networkInstances(metrics)]).toEqual([["Intel", "Ethernet"]]);
  });

  it("offers the total when a summary publishes nothing else", () => {
    const payload = { "system.network.total.BytesReceivedPersec": 100, "system.network.total.BytesSentPersec": 40 };
    expect([...networkInstances(parseMetrics(payload).metrics)]).toEqual([["total", "All adapters"]]);
    expect(extractSample(payload, 0)?.nics["total"]).toEqual({ received: 100, sent: 40 });
  });

  it("offers no adapter without network metrics", () => {
    expect(networkInstances(parseMetrics({ "system.cpu.total.user": 1 }).metrics).size).toBe(0);
  });
});
