import { useGetMetricsQuery } from "../../api/api.ts";
import { useAppSelector } from "../../store/store.ts";

/**
 * Keep polling the metrics at the dashboard's refresh rate while the UI is
 * open, whichever page is showing. The store records every snapshot (see
 * dashboardSlice), so the dashboard graphs have no hole for the time spent on
 * another page.
 */
export function useMetricsCollector() {
  const refreshRate = useAppSelector((state) => state.dashboard.refreshRate);
  useGetMetricsQuery(undefined, { pollingInterval: refreshRate || undefined });
}
