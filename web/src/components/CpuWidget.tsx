import { useMemo } from "react";
import { Box, Card, CardContent } from "@mui/material";
import Typography from "@mui/material/Typography";
import { LineChart } from "@mui/x-charts/LineChart";
import type { ComponentProps } from "react";
import type { DashboardSample } from "../common/dashboardSlice.ts";

interface CpuWidgetProps {
  /** The recorded history to draw, oldest first; lines up with `xAxis`. */
  samples: DashboardSample[];
  xAxis: NonNullable<ComponentProps<typeof LineChart>["xAxis"]>;
}

export default function CpuWidget({ samples, xAxis }: CpuWidgetProps) {
  const kernel = useMemo(() => samples.map((s) => s.cpu?.kernel ?? null), [samples]);
  const user = useMemo(() => samples.map((s) => s.cpu?.user ?? null), [samples]);

  return (
    <Card variant="outlined" sx={{ height: "100%" }}>
      <CardContent>
        <Typography gutterBottom variant="h5" component="div">
          CPU Load
        </Typography>
        <Box sx={{ width: "100%" }}>
          <LineChart
            xAxis={xAxis}
            series={[
              { id: "Kernel", label: "Kernel time (%)", data: kernel, stack: "total", area: true },
              { id: "User", label: "User time (%)", data: user, stack: "total", area: true },
            ]}
            grid={{ vertical: true, horizontal: true }}
            height={300}
            yAxis={[{ min: 0, max: 100, label: "%" }]}
          />
        </Box>
      </CardContent>
    </Card>
  );
}
