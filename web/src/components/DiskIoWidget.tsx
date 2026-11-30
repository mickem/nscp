import { useMemo } from "react";
import { Box, Card, CardContent, FormControl, InputLabel, MenuItem, Select, SelectChangeEvent } from "@mui/material";
import Typography from "@mui/material/Typography";
import { LineChart } from "@mui/x-charts/LineChart";
import { Metric } from "../metric_parser.ts";
import type { ComponentProps } from "react";
import { useAppDispatch, useAppSelector } from "../store/store.ts";
import { DashboardSample, setSelectedDisk } from "../common/dashboardSlice.ts";

function scaleUnit(bytesPerSec: (number | null)[]): { label: string; divisor: number } {
  const max = bytesPerSec.reduce<number>((acc, v) => (v !== null && v > acc ? v : acc), 0);
  if (max >= 1024 * 1024) return { label: "MB/s", divisor: 1024 * 1024 };
  if (max >= 1024) return { label: "KB/s", divisor: 1024 };
  return { label: "B/s", divisor: 1 };
}

interface DiskIoWidgetProps {
  metrics: Metric[];
  /** The recorded history to draw, oldest first; lines up with `xAxis`. */
  samples: DashboardSample[];
  xAxis: NonNullable<ComponentProps<typeof LineChart>["xAxis"]>;
}

export default function DiskIoWidget({ metrics, samples, xAxis }: DiskIoWidgetProps) {
  const dispatch = useAppDispatch();
  const userSelectedDisk = useAppSelector((state) => state.dashboard.selectedDisk);

  const diskDrives = useMemo(() => {
    return [
      ...new Set(
        metrics
          .filter((m) => m.module === "disk" && m.type === "io" && m.instance && m.instance !== "_Total")
          .map((m) => m.instance!),
      ),
    ].sort();
  }, [metrics]);

  const selectedDisk =
    userSelectedDisk && diskDrives.includes(userSelectedDisk)
      ? userSelectedDisk
      : diskDrives.length > 0
        ? diskDrives[0]
        : "";

  const handleDiskChange = (event: SelectChangeEvent) => {
    dispatch(setSelectedDisk(event.target.value));
  };

  // Every disk is recorded, so switching just reads another series.
  const readBytes = useMemo(() => samples.map((s) => s.disks[selectedDisk]?.read ?? null), [samples, selectedDisk]);
  const writeBytes = useMemo(() => samples.map((s) => s.disks[selectedDisk]?.write ?? null), [samples, selectedDisk]);

  if (diskDrives.length === 0) return null;

  const { label: unit, divisor } = scaleUnit([...readBytes, ...writeBytes]);
  const scaledRead = readBytes.map((v) => (v === null ? null : v / divisor));
  const scaledWrite = writeBytes.map((v) => (v === null ? null : v / divisor));

  return (
    <Card variant="outlined" sx={{ height: "100%" }}>
      <CardContent>
        <Box sx={{ display: "flex", alignItems: "center", gap: 2, mb: 1 }}>
          <Typography variant="h5" component="div" sx={{ flexShrink: 0 }}>
            Disk I/O
          </Typography>
          <FormControl size="small" sx={{ minWidth: 0, flexGrow: 1 }}>
            <InputLabel id="disk-select-label">Disk drive</InputLabel>
            <Select
              labelId="disk-select-label"
              value={selectedDisk}
              label="Disk drive"
              onChange={handleDiskChange}
              sx={{ "& .MuiSelect-select": { overflow: "hidden", textOverflow: "ellipsis", whiteSpace: "nowrap" } }}
            >
              {diskDrives.map((drive) => (
                <MenuItem key={drive} value={drive}>
                  {drive}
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
              { id: "Read", label: `Read (${unit})`, data: scaledRead, area: true },
              { id: "Write", label: `Write (${unit})`, data: scaledWrite, area: true },
            ]}
            grid={{ vertical: true, horizontal: true }}
            height={300}
          />
        </Box>
      </CardContent>
    </Card>
  );
}
