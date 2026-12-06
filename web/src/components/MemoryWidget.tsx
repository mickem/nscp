import { useMemo } from "react";
import { Box, Card, CardContent } from "@mui/material";
import Typography from "@mui/material/Typography";
import { LineChart } from "@mui/x-charts/LineChart";
import type { ComponentProps } from "react";
import type { DashboardSample } from "../common/dashboardSlice.ts";

interface MemoryWidgetProps {
  /** The recorded history to draw, oldest first; lines up with `xAxis`. */
  samples: DashboardSample[];
  xAxis: NonNullable<ComponentProps<typeof LineChart>["xAxis"]>;
}

export default function MemoryWidget({ samples, xAxis }: MemoryWidgetProps) {
  const mem = useMemo(() => samples.map((s) => s.mem ?? null), [samples]);

  return (
    <Card variant="outlined" sx={{ height: "100%" }}>
      <CardContent>
        <Typography gutterBottom variant="h5" component="div">
          Memory Usage
        </Typography>
        <Box sx={{ width: "100%" }}>
          <LineChart
            xAxis={xAxis}
            yAxis={[{ min: 0, max: 100, label: "%" }]}
            series={[{ id: "Memory", label: "Memory (%)", data: mem, area: true }]}
            grid={{ vertical: true, horizontal: true }}
            height={300}
          />
        </Box>
      </CardContent>
    </Card>
  );
}
