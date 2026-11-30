import { useMemo } from "react";
import { Box, Card, CardContent, FormControl, InputLabel, MenuItem, Select, SelectChangeEvent } from "@mui/material";
import Typography from "@mui/material/Typography";
import { LineChart } from "@mui/x-charts/LineChart";
import { Metric } from "../metric_parser.ts";
import type { ComponentProps } from "react";
import { useAppDispatch, useAppSelector } from "../store/store.ts";
import { DashboardSample, setSelectedNic } from "../common/dashboardSlice.ts";

function scaleUnit(bytesPerSec: (number | null)[]): { label: string; divisor: number } {
  const max = bytesPerSec.reduce<number>((acc, v) => (v !== null && v > acc ? v : acc), 0);
  if (max >= 1024 * 1024) return { label: "MB/s", divisor: 1024 * 1024 };
  if (max >= 1024) return { label: "KB/s", divisor: 1024 };
  return { label: "B/s", divisor: 1 };
}

interface NetworkWidgetProps {
  metrics: Metric[];
  /** The recorded history to draw, oldest first; lines up with `xAxis`. */
  samples: DashboardSample[];
  xAxis: NonNullable<ComponentProps<typeof LineChart>["xAxis"]>;
}

export default function NetworkWidget({ metrics, samples, xAxis }: NetworkWidgetProps) {
  const dispatch = useAppDispatch();
  const userSelectedNic = useAppSelector((state) => state.dashboard.selectedNic);

  const networkCards = useMemo(() => {
    const cards = new Map<string, string>();
    metrics
      .filter((m) => m.type === "network" && m.instance && m.metric === "NetConnectionID")
      .forEach((m) => cards.set(m.instance!, m.value as string));
    return cards;
  }, [metrics]);

  const selectedNic =
    userSelectedNic && networkCards.has(userSelectedNic)
      ? userSelectedNic
      : networkCards.size > 0
        ? Array.from(networkCards.keys())[0]
        : "";

  const handleNicChange = (event: SelectChangeEvent) => {
    dispatch(setSelectedNic(event.target.value));
  };

  // Every adapter is recorded, so switching just reads another series.
  const bytesReceived = useMemo(() => samples.map((s) => s.nics[selectedNic]?.received ?? null), [samples, selectedNic]);
  const bytesSent = useMemo(() => samples.map((s) => s.nics[selectedNic]?.sent ?? null), [samples, selectedNic]);

  if (networkCards.size === 0) return null;

  const { label: unit, divisor } = scaleUnit([...bytesReceived, ...bytesSent]);
  const scaledReceived = bytesReceived.map((v) => (v === null ? null : v / divisor));
  const scaledSent = bytesSent.map((v) => (v === null ? null : v / divisor));

  return (
    <Card variant="outlined" sx={{ height: "100%" }}>
      <CardContent>
        <Box sx={{ display: "flex", alignItems: "center", gap: 2, mb: 1 }}>
          <Typography variant="h5" component="div" sx={{ flexShrink: 0 }}>
            Network
          </Typography>
          <FormControl size="small" sx={{ minWidth: 0, flexGrow: 1 }}>
            <InputLabel id="nic-select-label">Network adapter</InputLabel>
            <Select
              labelId="nic-select-label"
              value={selectedNic}
              label="Network adapter"
              onChange={handleNicChange}
              sx={{ "& .MuiSelect-select": { overflow: "hidden", textOverflow: "ellipsis", whiteSpace: "nowrap" } }}
            >
              {Array.from(networkCards.entries()).map(([instance, friendlyName]) => (
                <MenuItem key={instance} value={instance}>
                  {friendlyName} ({instance})
                </MenuItem>
              ))}
            </Select>
          </FormControl>
        </Box>
        <Box sx={{ width: "100%" }}>
          <LineChart
            xAxis={xAxis}
            yAxis={[{ label: unit }]}
            series={[
              { id: "Received", label: `Received (${unit})`, data: scaledReceived, area: true },
              { id: "Sent", label: `Sent (${unit})`, data: scaledSent, area: true },
            ]}
            grid={{ vertical: true, horizontal: true }}
            height={300}
          />
        </Box>
      </CardContent>
    </Card>
  );
}
