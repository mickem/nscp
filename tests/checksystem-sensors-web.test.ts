/**
 * check_sensors against LibreHardwareMonitor's remote web server.
 *
 * Current LibreHardwareMonitor releases have no WMI provider; the sensors
 * are read from the data.json its web server serves
 * ([/settings/system/windows/sensors] web server url). The helper is stood in
 * for by a local HTTP server, so the fetch, the authentication and the
 * parsing of the helper's display text run for real.
 *
 * The web server is only asked when LibreHardwareMonitor's WMI provider
 * publishes nothing. On a host that runs a helper with a provider (a
 * developer's machine, never a CI runner) the stand-in is not reached, and
 * the cases settle for the check answering from the real helper.
 *
 * Windows-only: Linux reads hwmon and has no helper.
 */
import * as http from "http";
import { AddressInfo } from "net";

import {
  NscpInstance,
  OK,
  UNKNOWN,
  executeQuery,
  messageOf,
  perfOf,
  setupQueryNscp,
  describeOnWindows,
} from "@fixtures/index";

jest.setTimeout(300_000);

const USER = "monitor";
const PASSWORD = "s3nsors";

const sensor = (text: string, value: string, id: string, type: string) => ({
  Text: text,
  Min: value,
  Value: value,
  Max: value,
  SensorId: id,
  Type: type,
  Children: [],
});

// What the helper serves, with the readings as a comma-decimal locale
// renders them.
const DATA_JSON = {
  id: 0,
  Text: "Sensor",
  Min: "Min",
  Value: "Value",
  Max: "Max",
  Children: [
    {
      Text: "TESTHOST",
      Children: [
        {
          Text: "Test Board",
          Children: [
            {
              Text: "Fake Chip",
              Children: [
                {
                  Text: "Voltages",
                  Children: [sensor("Vcore", "1,248 V", "/lpc/fake/voltage/0", "Voltage")],
                },
                {
                  Text: "Fans",
                  Children: [
                    sensor("Fan #1", "1180 RPM", "/lpc/fake/fan/0", "Fan"),
                    sensor("Fan #2", "0 RPM", "/lpc/fake/fan/1", "Fan"),
                  ],
                },
                {
                  Text: "Temperatures",
                  Children: [sensor("CPU", "54,0 °C", "/lpc/fake/temperature/0", "Temperature")],
                },
              ],
            },
          ],
        },
      ],
    },
  ],
};

describeOnWindows("CheckSystem check_sensors over LibreHardwareMonitor's web server", () => {
  let nscp: NscpInstance;
  let key: string;
  let server: http.Server;
  let hits = 0;
  let mode: "json" | "html" = "json";

  beforeAll(async () => {
    const expected = "Basic " + Buffer.from(`${USER}:${PASSWORD}`).toString("base64");
    server = http.createServer((req, res) => {
      hits++;
      if (req.url !== "/data.json") {
        res.writeHead(404).end();
      } else if (req.headers.authorization !== expected) {
        res.writeHead(401, { "WWW-Authenticate": 'Basic realm="x"' }).end();
      } else if (mode === "html") {
        res.writeHead(200, { "Content-Type": "text/html" }).end("<html>hello</html>");
      } else {
        res.writeHead(200, { "Content-Type": "application/json" }).end(JSON.stringify(DATA_JSON));
      }
    });
    await new Promise<void>((resolve) => server.listen(0, "127.0.0.1", resolve));
    const port = (server.address() as AddressInfo).port;

    nscp = new NscpInstance();
    key = await setupQueryNscp(nscp, "CheckSystem", {
      "/settings/system/windows/sensors": {
        "web server url": `http://127.0.0.1:${port}/data.json`,
        "web server user": USER,
        "web server password": PASSWORD,
      },
    });
  });

  afterAll(async () => {
    await nscp.stop();
    await new Promise<void>((resolve) => server.close(() => resolve()));
  });

  // Thresholds no sensor reaches: the result depends on what was read, not
  // on what it reads.
  const args = {
    warning: "rpm > 10000000",
    critical: "voltage > 10000000",
    "show-all": "true",
  };

  it("reads the helper's sensors from data.json", async () => {
    mode = "json";
    hits = 0;
    const q = await executeQuery(key, "check_sensors", args);
    expect(q.result).toBe(OK);
    if (hits === 0) return; // A real helper's WMI provider answered first.

    const message = messageOf(q);
    expect(message).toContain("Fake Chip Fan #1: 1180 RPM");
    expect(message).toContain("Fake Chip Fan #2: 0 RPM");
    // A decimal comma in the helper's text is a decimal point here.
    expect(message).toContain("Fake Chip Vcore: 1.248 V");
    // Temperatures are check_temperature's.
    expect(message).not.toContain("CPU");
    const perf = perfOf(q);
    expect(perf["Fake Chip Fan #1"].value).toBe(1180);
    expect(perf["Fake Chip Vcore"].value).toBeCloseTo(1.248, 3);
  });

  it("is UNKNOWN with the reason when the server is not the helper", async () => {
    mode = "html";
    hits = 0;
    const q = await executeQuery(key, "check_sensors", args);
    if (hits === 0) {
      expect(q.result).toBe(OK); // A real helper's WMI provider answered first.
      return;
    }
    expect(q.result).toBe(UNKNOWN);
    expect(messageOf(q)).toMatch(/^No hardware sensors found: .*web server at http:\/\/127\.0\.0\.1:\d+\/data\.json could not be read \(not JSON/);
  });
});
