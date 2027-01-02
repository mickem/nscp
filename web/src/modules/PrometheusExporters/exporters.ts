// What an exporter is made of, and what the agent refuses of it
// (modules/PrometheusExporters/exporter_config.hpp).
export const EXPORTER_KEYS = ["url", "timeout"] as const;

// The two `nscp exporters add --preset` knows (exporter_config.hpp).
export const EXPORTER_PRESETS = [
  {
    label: "node_exporter",
    description: "Linux and macOS host metrics, on 127.0.0.1:9100",
    name: "node",
    url: "http://127.0.0.1:9100/metrics",
  },
  {
    label: "windows_exporter",
    description: "Windows host metrics, on 127.0.0.1:9182",
    name: "windows",
    url: "http://127.0.0.1:9182/metrics",
  },
];

// What the agent refuses (exporter_config.hpp), said before it is saved.
export function nameProblem(name: string): string | null {
  if (!name) return "Give the exporter a name.";
  if (name === "default") return "'default' is not a name an exporter can have.";
  if (name.length > 64 || !/^[A-Za-z0-9][A-Za-z0-9_-]*$/.test(name))
    return "A name is letters, digits, '-' and '_', starting with a letter or a digit.";
  return null;
}
export function urlProblem(url: string): string | null {
  if (!url) return "Say where the exporter serves its metrics.";
  if (/^https:\/\//i.test(url))
    return "https is not supported: the exporter is read over plain http, and the agent's web server adds the TLS.";
  if (!/^http:\/\/[^/\s@]+(\/\S*)?$/i.test(url))
    return "The URL starts with http://, and holds no spaces or credentials.";
  return null;
}
export function timeoutProblem(timeout: string): string | null {
  if (timeout === "") return null;
  const n = Number(timeout);
  return /^\d+$/.test(timeout) && n >= 1 && n <= 300 ? null : "The timeout is 1 to 300 seconds.";
}
