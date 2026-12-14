import { useMemo } from "react";
import { Box, Card, CardContent, LinearProgress, Stack } from "@mui/material";
import Typography from "@mui/material/Typography";
import { Metric } from "../metric_parser.ts";
import { ShowMore } from "./atoms/ShowMore.tsx";
import { useCapped } from "./atoms/useCapped.ts";

function formatBytes(bytes: number): string {
  if (bytes >= 1024 ** 4) return `${(bytes / 1024 ** 4).toFixed(1)} TB`;
  if (bytes >= 1024 ** 3) return `${(bytes / 1024 ** 3).toFixed(1)} GB`;
  if (bytes >= 1024 ** 2) return `${(bytes / 1024 ** 2).toFixed(1)} MB`;
  return `${(bytes / 1024).toFixed(1)} KB`;
}

/** How many volumes the widget shows before it offers the rest. */
const PREVIEW_VOLUMES = 8;

interface DiskFreeWidgetProps {
  metrics: Metric[];
}

export default function DiskFreeWidget({ metrics }: DiskFreeWidgetProps) {
  const disks = useMemo(() => {
    const diskMetrics = metrics.filter((m) => m.module === "disk" && m.type === "free");
    const all = [...new Set(diskMetrics.map((m) => m.instance).filter(Boolean))];
    // `total` is the agent's sum of every volume (disk.free.total.*), not a
    // volume: left out beside the volumes it adds up, the way the I/O widget
    // leaves out `_Total`, and shown on its own when it is all there is - a
    // section published as a summary.
    const volumes = all.filter((instance) => instance !== "total");
    const instances = volumes.length > 0 ? volumes : all;
    return instances
      .map((instance) => {
        const get = (metric: string) =>
          diskMetrics.find((m) => m.instance === instance && m.metric === metric)?.value as number | undefined;
        return {
          name: instance!,
          total: get("total") ?? 0,
          free: get("free") ?? 0,
          used: get("used") ?? 0,
          usedPct: get("used_pct") ?? 0,
        };
      })
      .filter((d) => d.total > 0)
      .sort((a, b) => a.name.localeCompare(b.name));
  }, [metrics]);

  // A file server has dozens of volumes and this is one cell of a dashboard,
  // so the widget shows the first few and offers the rest.
  const { shown, hidden, showAll, toggle } = useCapped(disks, PREVIEW_VOLUMES);

  if (disks.length === 0) return null;

  return (
    <Card variant="outlined" sx={{ height: "100%" }}>
      <CardContent>
        <Typography gutterBottom variant="h5" component="div">
          Disk Space
        </Typography>
        <Stack spacing={2}>
          {shown.map((disk) => {
            const barColor = disk.usedPct > 90 ? "error.main" : disk.usedPct > 75 ? "warning.main" : "success.main";
            return (
              <Box key={disk.name}>
                <Box sx={{ display: "flex", justifyContent: "space-between", alignItems: "baseline", mb: 0.5 }}>
                  <Box sx={{ display: "flex", alignItems: "baseline", gap: 1 }}>
                    <Typography variant="body2" sx={{ fontWeight: "bold" }}>
                      {disk.name}
                    </Typography>
                    <Typography variant="body2" color={barColor} sx={{ fontWeight: "bold" }}>
                      {Math.round(disk.usedPct)}%
                    </Typography>
                  </Box>
                  <Typography variant="body2" color="text.secondary">
                    {formatBytes(disk.used)} used · {formatBytes(disk.free)} free · {formatBytes(disk.total)} total
                  </Typography>
                </Box>
                <LinearProgress
                  variant="determinate"
                  value={disk.usedPct}
                  sx={{
                    height: 20,
                    borderRadius: 1,
                    backgroundColor: "action.hover",
                    "& .MuiLinearProgress-bar": { backgroundColor: barColor },
                  }}
                />
              </Box>
            );
          })}
          <ShowMore hidden={hidden} showAll={showAll} onToggle={toggle} />
        </Stack>
      </CardContent>
    </Card>
  );
}
