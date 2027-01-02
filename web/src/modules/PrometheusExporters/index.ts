// Prometheus exporters (modules/PrometheusExporters): other exporters whose
// metrics the web server fronts at /api/v2/exporters/<name>/metrics. Each is
// a section under the targets path holding the loopback URL its metrics are
// read from. The agent does not start them: they run as services of their own.
//
// The presets are the two `nscp exporters add --preset` knows
// (exporter_config.hpp).
import type { ModulePage } from "../types.ts";

const TARGETS = "/settings/exporters/targets";

const PrometheusExporters: ModulePage = {
  id: "PrometheusExporters",
  collections: {
    [TARGETS]: {
      kind: "instances",
      previewColumn: { key: "url", label: "Metrics URL" },
      // Two keys: nothing for a template to save.
      templates: false,
      fieldGroups: [
        { name: "Exporter", keys: ["url"] },
        { name: "Advanced", keys: ["timeout"] },
      ],
      presets: [
        {
          name: "node_exporter",
          description: "Linux and macOS host metrics, on 127.0.0.1:9100",
          defaultName: "node",
          fields: { url: "http://127.0.0.1:9100/metrics" },
        },
        {
          name: "windows_exporter",
          description: "Windows host metrics, on 127.0.0.1:9182",
          defaultName: "windows",
          fields: { url: "http://127.0.0.1:9182/metrics" },
        },
      ],
    },
  },
};

export default PrometheusExporters;
