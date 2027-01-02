// Prometheus exporters (modules/PrometheusExporters): other exporters whose
// metrics the web server fronts at /api/v2/exporters/<name>/metrics. Each is
// a line `<name> = <url>` under the targets path, or a section there when it
// has a timeout of its own. The agent does not start them: they run as
// services of their own.
import type { ModulePage } from "../types.ts";
import ExportersEditor from "./ExportersEditor.tsx";

const TARGETS = "/settings/exporters/targets";

const PrometheusExporters: ModulePage = {
  id: "PrometheusExporters",
  collections: { [TARGETS]: { kind: "instances", Editor: ExportersEditor } },
};

export default PrometheusExporters;
