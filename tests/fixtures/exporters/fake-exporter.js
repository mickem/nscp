// A stand-in for a Prometheus exporter, for prometheus-exporters.test.ts.
//
//   node fake-exporter.js <port>
//
// Serves /metrics on 127.0.0.1:<port> in the format the Accept header asks
// for, and says which process it is.
const http = require("http");

const port = Number(process.argv[2]);

console.log(`fake exporter listening on 127.0.0.1:${port}`);

http
  .createServer((req, res) => {
    if (req.url !== "/metrics") {
      res.statusCode = 404;
      res.end("not here\n");
      return;
    }
    const open = /application\/openmetrics-text/.test(req.headers["accept"] || "");
    const lines = [
      "# HELP fake_exporter_up Whether the fake exporter is up.",
      "# TYPE fake_exporter_up gauge",
      "fake_exporter_up 1",
      "# TYPE fake_exporter_pid gauge",
      `fake_exporter_pid ${process.pid}`,
    ];
    if (open) lines.push("# EOF");
    res.setHeader(
      "Content-Type",
      open
        ? "application/openmetrics-text; version=1.0.0; charset=utf-8"
        : "text/plain; version=0.0.4; charset=utf-8",
    );
    res.end(lines.join("\n") + "\n");
  })
  .listen(port, "127.0.0.1");
