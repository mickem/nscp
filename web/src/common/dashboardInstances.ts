import { Metric } from "../metric_parser.ts";

/**
 * The disks the widget offers. `_Total` is the agent's aggregate of every
 * disk, not a disk: left out beside the disks it adds up, and offered on its
 * own when it is all there is - a section published as a summary.
 */
export function diskIoInstances(metrics: Metric[]): string[] {
  const all = [
    ...new Set(metrics.filter((m) => m.module === "disk" && m.type === "io" && m.instance).map((m) => m.instance!)),
  ].sort();
  const disks = all.filter((instance) => instance !== "_Total");
  return disks.length > 0 ? disks : all;
}

/**
 * The adapters the widget offers, instance to the name shown for it. An
 * adapter is known by its `NetConnectionID`; `total` is the agent's sum of
 * them (system.network.total.*), which carries rates and no strings. It is
 * left out beside the adapters it adds up, and offered on its own when it is
 * all there is - a section published as a summary.
 */
export function networkInstances(metrics: Metric[]): Map<string, string> {
  const cards = new Map<string, string>();
  const network = metrics.filter((m) => m.type === "network" && m.instance);
  network.filter((m) => m.metric === "NetConnectionID").forEach((m) => cards.set(m.instance!, m.value as string));
  if (cards.size === 0 && network.some((m) => m.instance === "total" && m.metric === "BytesReceivedPersec")) {
    cards.set("total", "All adapters");
  }
  return cards;
}
