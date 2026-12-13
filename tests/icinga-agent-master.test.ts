/**
 * IcingaAgent against a real Icinga 2 master.
 *
 * icinga-agent.test.ts drives the agent with a fake master, which can force
 * the cases a real one never produces on demand. This suite is the other half:
 * the official icinga/icinga2 image as the master, configured the way
 * docs/docs/scenarios/icinga-agent.md tells operators to, so a change in what
 * a real Icinga sends - or accepts - shows up here.
 *
 * It needs docker (skipped under NSCP_SKIP_DOCKER=1, as the CI package jobs
 * run). The image defaults to the Icinga release the module was written
 * against; ICINGA2_IMAGE overrides it, e.g. to try a newer release or to pull
 * through a registry mirror when Docker Hub rate-limits:
 *
 *   ICINGA2_IMAGE=mirror.gcr.io/icinga/icinga2:2.16.6 npx jest --runInBand icinga-agent-master
 *
 * Covered: ticket signing over the unverified first connection (the agent
 * stores exactly the master's CA), a verified reconnect, the endpoint seen as
 * connected with the IfwApiCheckCommand capability, check results for an
 * ifw-api command, a plain CheckCommand and the generic pass-through (with
 * Icinga's `$$` escape), the ITL's own disk-windows answered from the macros
 * the master sends with it, the permission policy denying a check as
 * IcingaAgent:<master>, and pinning the master's certificate with
 * `parent fingerprint`.
 */
import * as crypto from "crypto";
import * as fs from "fs";
import * as os from "os";
import * as path from "path";
import {
  GenericContainer,
  NscpInstance,
  curlGet,
  describeIf,
  moduleBuiltHere,
  onWindows,
  skipDocker,
  trackContainerLogs,
  waitForHttp,
  type StartedTestContainer,
} from "@fixtures/index";

jest.setTimeout(600_000);

const IMAGE = process.env.ICINGA2_IMAGE || "icinga/icinga2:2.16.6";
const MASTER = "icinga-master";
const AGENT = "nscp-agent";
const API = { user: "nscp-test", password: "nscp-test" };
// A volume the machine running the agent certainly has.
const DISK = onWindows ? "C:" : "/";

// The master side, as the scenario page describes it. conf.d is not in a
// zone, so the objects name the master's zone themselves.
const MASTER_CONF = `
object Endpoint "${AGENT}" { }
object Zone "${AGENT}" {
  endpoints = [ "${AGENT}" ]
  parent = "master"
}

object ApiUser "${API.user}" {
  password = "${API.password}"
  permissions = [ "*" ]
}

object CheckCommand "check_ok" {
  import "ifw-api"
  vars.ifw_api_arguments = {
    "message" = { value = "$nscp_message$" }
  }
}

object CheckCommand "check_warning" {
  import "plugin-check-command"
  command = [ "/bin/false" ]  // never run on the master
}

object CheckCommand "check_critical" {
  import "ifw-api"
}

object CheckCommand "nscp-query" {
  import "ifw-api"
  vars.ifw_api_command = "$nscp_query$"
  vars.ifw_api_arguments = {
    "(arguments)" = { value = "$nscp_arguments$", skip_key = true }
  }
}

object Host "${AGENT}" {
  zone = "master"
  check_command = "cluster-zone"
  vars.cluster_zone = name
  check_interval = 5s
  retry_interval = 5s
}

template Service "agent-service" {
  host_name = "${AGENT}"
  zone = "master"
  command_endpoint = "${AGENT}"
  check_interval = 5s
  retry_interval = 5s
}

object Service "ifw-api" {
  import "agent-service"
  check_command = "check_ok"
  vars.nscp_message = "hello from icinga"
}

object Service "plain" {
  import "agent-service"
  check_command = "check_warning"
}

object Service "pass-through" {
  import "agent-service"
  check_command = "nscp-query"
  vars.nscp_query = "check_ok"
  vars.nscp_arguments = [ "message=price $$5" ]
}

object Service "denied" {
  import "agent-service"
  check_command = "check_critical"
}

// A service as a host that ran the Icinga 2 agent has it: on the Icinga
// Template Library's own disk-windows, which this master defines itself
// (include <windows-plugins>). Nothing here imports ifw-api or names an
// NSClient++ query; the master sends the command's name and the macros its
// arguments use. disk_win_unit is not set: "mb" is the ITL's default, and the
// bare number in disk_win_crit only reads as megabytes if it arrives.
object Service "itl-disk" {
  import "agent-service"
  check_command = "disk-windows"
  vars.disk_win_path = "${DISK}"
  vars.disk_win_warn = "2%"
  vars.disk_win_crit = "1"
}

// A service on a plugin of Icinga for Windows, with a CheckCommand in the shape
// the plugins ship theirs (config/icinga/*.conf in icinga-powershell-plugins,
// cut down to the parameters used here): it imports "PowerShell Base", a plain
// plugin command that starts powershell.exe, names the plugin in
// ifw_api_command, and takes each parameter from an
// Icinga<Plugin>_<Type>_<Parameter> macro. It also carries ifw_api_arguments,
// which nothing on the command line refers to.
object CheckCommand "PowerShell Base" {
  import "plugin-check-command"
  command = [ "C:\\\\Windows\\\\System32\\\\WindowsPowerShell\\\\v1.0\\\\powershell.exe" ]
  timeout = 3m
  arguments += {
    "-NoProfile" = { order = -3, skip_key = true, value = "-NoProfile" }
    "-NoLogo" = { order = -2, skip_key = true, value = "-NoLogo" }
    "-ExecutionPolicy" = { order = -1, value = "$IcingaPowerShellBase_String_ExecutionPolicy$" }
    "-C" = { order = 0, value = "Use-Icinga -Minimal; Exit-IcingaExecutePlugin -Command '$ifw_api_command$' " }
  }
  vars.IcingaPowerShellBase_String_ExecutionPolicy = "ByPass"
}

object CheckCommand "Invoke-IcingaCheckUsedPartitionSpace" {
  import "PowerShell Base"
  arguments += {
    "-Include" = {
      value = {{
        var arr = macro("$IcingaCheckUsedPartitionSpace_Array_Include$");
        if (len(arr) == 0) { return "@()"; }
        return "@(" + arr.map(x => "'" + x + "'").join(",") + ")";
      }}
      order = 4
    }
    "-Exclude" = {
      value = {{
        var arr = macro("$IcingaCheckUsedPartitionSpace_Array_Exclude$");
        if (len(arr) == 0) { return "@()"; }
        return "@(" + arr.map(x => "'" + x + "'").join(",") + ")";
      }}
      order = 5
    }
    "-Warning" = { value = "$IcingaCheckUsedPartitionSpace_Object_Warning$", order = 2 }
    "-Critical" = { value = "$IcingaCheckUsedPartitionSpace_Object_Critical$", order = 3 }
    "-Verbosity" = { value = "$IcingaCheckUsedPartitionSpace_Int32_Verbosity$", order = 6 }
    "-NoPerfData" = { set_if = "$IcingaCheckUsedPartitionSpace_Switchparameter_NoPerfData$", order = 99 }
    "-CheckUsedSpace" = { set_if = "$IcingaCheckUsedPartitionSpace_Switchparameter_CheckUsedSpace$", order = 99 }
    "-IgnoreEmptyChecks" = { set_if = "$IcingaCheckUsedPartitionSpace_Switchparameter_IgnoreEmptyChecks$", order = 99 }
    "-SkipUnknown" = { set_if = "$IcingaCheckUsedPartitionSpace_Switchparameter_SkipUnknown$", order = 99 }
  }
  vars.ifw_api_arguments = {
    "Include" = { value = "$IcingaCheckUsedPartitionSpace_Array_Include$" }
    "Exclude" = { value = "$IcingaCheckUsedPartitionSpace_Array_Exclude$" }
    "Warning" = { value = "$IcingaCheckUsedPartitionSpace_Object_Warning$" }
    "Critical" = { value = "$IcingaCheckUsedPartitionSpace_Object_Critical$" }
    "Verbosity" = { value = "$IcingaCheckUsedPartitionSpace_Int32_Verbosity$" }
    "NoPerfData" = { set_if = "$IcingaCheckUsedPartitionSpace_Switchparameter_NoPerfData$" }
    "CheckUsedSpace" = { set_if = "$IcingaCheckUsedPartitionSpace_Switchparameter_CheckUsedSpace$" }
    "IgnoreEmptyChecks" = { set_if = "$IcingaCheckUsedPartitionSpace_Switchparameter_IgnoreEmptyChecks$" }
    "SkipUnknown" = { set_if = "$IcingaCheckUsedPartitionSpace_Switchparameter_SkipUnknown$" }
  }
  vars.ifw_api_command = "invoke-icingacheckusedpartitionspace"
  vars.IcingaCheckUsedPartitionSpace_Switchparameter_CheckUsedSpace = false
  vars.IcingaCheckUsedPartitionSpace_Switchparameter_IgnoreEmptyChecks = false
  vars.IcingaCheckUsedPartitionSpace_Switchparameter_NoPerfData = false
  vars.IcingaCheckUsedPartitionSpace_Switchparameter_SkipUnknown = false
}

// As a host that ran Icinga for Windows has it: the plugin's parameters, in
// the plugin's units. 0% is in use on any disk and an exabyte on none.
object Service "ifw-disk" {
  import "agent-service"
  check_command = "Invoke-IcingaCheckUsedPartitionSpace"
  vars.IcingaCheckUsedPartitionSpace_Array_Include = [ "${DISK}" ]
  vars.IcingaCheckUsedPartitionSpace_Object_Warning = "0%"
  vars.IcingaCheckUsedPartitionSpace_Object_Critical = "1000PB"
}
`;

interface ServiceState {
  name: string;
  state: number;
  output: string;
  checkSource: string;
  /** What the agent reports it ran, as Icinga shows it for the service. */
  command: string;
}

function sleep(ms: number): Promise<void> {
  return new Promise((r) => setTimeout(r, ms));
}

const enabled =
  !skipDocker() &&
  moduleBuiltHere("IcingaAgent") &&
  moduleBuiltHere("CheckHelpers") &&
  moduleBuiltHere("CheckDisk");

describeIf(enabled)(`IcingaAgent against a real Icinga 2 master (${IMAGE})`, () => {
  let master: StartedTestContainer;
  let confDir: string;
  let port: number;
  let api: string;

  async function apiGet(
    pathAndQuery: string,
  ): Promise<{ results: { name: string; attrs: Record<string, any> }[] }> {
    return JSON.parse(await curlGet(`${api}${pathAndQuery}`, { auth: API }));
  }

  async function services(): Promise<ServiceState[]> {
    const body = await apiGet(
      `/v1/objects/services?filter=host.name==%22${AGENT}%22&attrs=name&attrs=state&attrs=last_check_result`,
    );
    return body.results.map((r) => ({
      name: r.attrs.name,
      state: r.attrs.state,
      output: r.attrs.last_check_result?.output ?? "",
      checkSource: r.attrs.last_check_result?.check_source ?? "",
      command: [r.attrs.last_check_result?.command ?? ""].flat().join(" "),
    }));
  }

  /** Wait until every service has a result from the agent, newer than `since`. */
  async function resultsFromAgent(timeoutMs = 120_000): Promise<Map<string, ServiceState>> {
    const deadline = Date.now() + timeoutMs;
    let last: ServiceState[] = [];
    while (Date.now() < deadline) {
      last = await services();
      if (last.length > 0 && last.every((s) => s.checkSource === AGENT))
        return new Map(last.map((s) => [s.name, s]));
      await sleep(2_000);
    }
    throw new Error(`no results from the agent for every service: ${JSON.stringify(last)}`);
  }

  /** SHA-256 of the master's own certificate file, as `openssl x509 -fingerprint -sha256` prints it. */
  async function masterFingerprint(): Promise<string> {
    const r = await master.exec(["cat", `/var/lib/icinga2/certs/${MASTER}.crt`]);
    if (r.exitCode !== 0) throw new Error(`cannot read the master's certificate: ${r.output}`);
    return new crypto.X509Certificate(r.output).fingerprint256;
  }

  async function ticket(): Promise<string> {
    const r = await master.exec(["icinga2", "pki", "ticket", "--cn", AGENT]);
    if (r.exitCode !== 0) throw new Error(`icinga2 pki ticket failed: ${r.output}`);
    return r.output.trim();
  }

  async function startAgent(
    settings: Record<string, string>,
  ): Promise<{ nscp: NscpInstance; certDir: string }> {
    const nscp = new NscpInstance();
    const certDir = path.join(nscp.workDir, "icinga-certs");
    await nscp.configure({
      "/modules": { IcingaAgent: "enabled", CheckHelpers: "enabled", CheckDisk: "enabled" },
      "/settings/log": { level: "debug" },
      "/settings/Icinga/agent": {
        "parent host": "127.0.0.1",
        "parent port": String(port),
        "parent endpoint": MASTER,
        "endpoint name": AGENT,
        "certificate directory": certDir,
        ...settings,
      },
      "/settings/permissions": { enabled: "true" },
      "/settings/permissions/policies": {
        [`IcingaAgent:${MASTER}`]:
          "CheckHelpers.check_ok, CheckHelpers.check_warning, CheckDisk.check_drivesize",
      },
    });
    nscp.start();
    return { nscp, certDir };
  }

  beforeAll(async () => {
    confDir = fs.mkdtempSync(path.join(os.tmpdir(), "icinga-master-conf-"));
    fs.writeFileSync(path.join(confDir, "nscp-agent.conf"), MASTER_CONF);
    fs.chmodSync(confDir, 0o755);
    fs.chmodSync(path.join(confDir, "nscp-agent.conf"), 0o644);
    master = await trackContainerLogs(
      await new GenericContainer(IMAGE)
        .withHostname(MASTER)
        .withEnvironment({ ICINGA_MASTER: "1", ICINGA_CN: MASTER })
        .withBindMounts([
          {
            source: path.join(confDir, "nscp-agent.conf"),
            target: "/etc/icinga2/conf.d/nscp-agent.conf",
            mode: "ro",
          },
        ])
        .withExposedPorts(5665)
        .start(),
      "icinga2-master",
    );
    port = master.getMappedPort(5665);
    api = `https://127.0.0.1:${port}`;
    await waitForHttp(`${api}/v1/status`, { auth: API, timeoutMs: 120_000 });
  });

  afterAll(async () => {
    await master?.stop();
    fs.rmSync(confDir, { recursive: true, force: true });
  });

  describe("with a ticket (trust on first use)", () => {
    let nscp: NscpInstance;
    let certDir: string;
    let results: Map<string, ServiceState>;

    beforeAll(async () => {
      ({ nscp, certDir } = await startAgent({ ticket: await ticket() }));
      results = await resultsFromAgent();
    });

    afterAll(async () => {
      await nscp?.stop();
    });

    it("gets its certificate signed and stores the master's CA", async () => {
      const masterCa = (await master.exec(["cat", "/var/lib/icinga2/certs/ca.crt"])).output;
      expect(fs.readFileSync(path.join(certDir, "ca.crt"), "utf8").trim()).toBe(masterCa.trim());
      expect(nscp.capturedStdout()).toContain("stored the certificate signed by the Icinga CA");
    });

    it("is seen by the master as a connected endpoint with the ifw-api capability", async () => {
      const endpoint = (
        await apiGet(`/v1/objects/endpoints/${AGENT}?attrs=connected&attrs=capabilities`)
      ).results[0].attrs;
      expect(endpoint.connected).toBe(true);
      expect(endpoint.capabilities).toBe(2);
      const host = (await apiGet(`/v1/objects/hosts/${AGENT}?attrs=state`)).results[0].attrs;
      expect(host.state).toBe(0);
    });

    it("runs an ifw-api CheckCommand with its arguments", () => {
      expect(results.get("ifw-api")).toMatchObject({ state: 0, output: "hello from icinga" });
    });

    it("runs a plain CheckCommand by its name", () => {
      expect(results.get("plain")?.state).toBe(1);
    });

    it("passes NSClient++ arguments through, with Icinga's $$ escape undone", () => {
      expect(results.get("pass-through")).toMatchObject({ state: 0, output: "price $5" });
    });

    it("answers the ITL's disk-windows from the macros a real master sends", () => {
      const disk = results.get("itl-disk");
      // The translation is unit tested against macros as Icinga is understood
      // to send them. This is the master actually sending them: the path and
      // the thresholds the service set, and the unit the ITL command defaults
      // to, turned into the query and its -w / -c.
      expect(disk?.command).toBe(`check_drivesize drive=${DISK} w=@~:2% c=@~:1m`);
      // A real result from check_drivesize, whatever the disk holds: not a
      // refused translation, an unknown query or a rejected argument.
      expect([0, 1, 2]).toContain(disk?.state);
      expect(disk?.output).not.toMatch(/Cannot translate|Invalid|not valid|not allowed/i);
      expect(disk?.output).toMatch(/drive|used|\/|C:/i);
    });

    it("answers an Icinga for Windows plugin from the macros a real master sends", () => {
      const disk = results.get("ifw-disk");
      // The plugin's name and its parameters, recovered from what the master
      // sends for a command that imports "PowerShell Base", and its units
      // turned into the query's.
      expect(disk?.command).toBe(
        `check_drivesize drive=${DISK} warning=used > 0% critical=used > 1000000000000000000b`,
      );
      expect(disk?.state).toBe(1);
      expect(disk?.output).toMatch(/used/i);
    });

    it("runs checks as IcingaAgent:<master> under the permission policy", () => {
      const denied = results.get("denied");
      expect(denied?.state).toBe(3);
      expect(denied?.output).toContain(`IcingaAgent:${MASTER}`);
    });
  });

  describe("with the master's certificate pinned", () => {
    let nscp: NscpInstance;

    afterAll(async () => {
      await nscp?.stop();
    });

    it("verifies the master on the first connection", async () => {
      // What an operator does: fingerprint the master's certificate on the
      // master, from the file - not from whatever answers on the port.
      const fingerprint = await masterFingerprint();
      ({ nscp } = await startAgent({ ticket: await ticket(), "parent fingerprint": fingerprint }));
      const deadline = Date.now() + 60_000;
      while (
        Date.now() < deadline &&
        !nscp.capturedStdout().includes("stored the certificate signed by the Icinga CA")
      )
        await sleep(500);
      expect(nscp.capturedStdout()).toContain(
        "verifying the parent by its pinned `parent fingerprint`",
      );
      expect(nscp.capturedStdout()).toContain("stored the certificate signed by the Icinga CA");
      expect(nscp.capturedStdout()).not.toContain("NOT verified");
    });
  });
});
