// The small check and helper pages against a fake settings API.
import { afterEach, beforeEach, describe, expect, it } from "vitest";
import { ComponentType } from "react";
import { screen, waitFor, within } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { Settings } from "../api/api";
import { reloadTiming } from "../api/reload";
import {
  authenticatedState,
  installFetchMock,
  jsonResponse,
  renderWithProviders,
} from "../test/test-utils";
import DiskPage from "./CheckDisk/DiskPage";
import DiskFiles from "./CheckDisk/DiskFiles";
import { accessRisk, disabledCollectors, disableValue, fileAccessOf } from "./CheckDisk/disk";
import SecurityPage from "./CheckSecurity/SecurityPage";
import SecurityFiles from "./CheckSecurity/SecurityFiles";
import { getModulePage } from "./registry";
import ModuleSettings from "../components/ModuleSettings";

function render(Page: ComponentType, stored: Settings[]) {
  const writes: string[] = [];
  installFetchMock({
    "/api/v2/settings": async (req: Request) => {
      if (req.method === "PUT") {
        const body = (await req.json()) as Settings;
        writes.push(`[${body.path}] ${body.key}=${body.value}`);
        return jsonResponse("");
      }
      return jsonResponse(stored);
    },
  });
  renderWithProviders(<Page />, { preloadedState: authenticatedState });
  return writes;
}
const save = () => userEvent.click(screen.getByRole("button", { name: "Save and reload" }));
const P = "/settings/disk";

describe("CheckDisk", () => {
  it("warns that any path may be named, and asks for paths once restricted", async () => {
    const writes = render(DiskPage, []);
    expect(await screen.findByText("Callers can describe any path")).toBeInTheDocument();
    expect(screen.queryByLabelText("Allowed paths")).not.toBeInTheDocument();

    await userEvent.click(screen.getByRole("radio", { name: /Paths under the ones listed/ }));
    expect(screen.getByText("No path is allowed")).toBeInTheDocument();
    await userEvent.type(screen.getByLabelText("Allowed paths"), "/var/log");
    expect(screen.queryByText("No path is allowed")).not.toBeInTheDocument();
    await save();
    await waitFor(() =>
      expect(writes).toEqual([
        `[${P}] file access=allowed`,
        `[${P}] allowed files=/var/log`,
        "[/modules] CheckDisk=enabled",
      ]),
    );
  });

  it("reads the agent's other spellings, and flags one it does not read", () => {
    expect(fileAccessOf("Named")).toBe("predefined");
    expect(fileAccessOf("list")).toBe("allowed");
    expect(fileAccessOf("")).toBe("any");
    expect(fileAccessOf("nope")).toBeNull();
    expect(accessRisk(null, "")?.title).toMatch(/not one the agent reads/);
    expect(accessRisk("predefined", "")).toBeNull();
  });

  it("asks for the growth-spots interval only while they are measured", async () => {
    const writes = render(DiskPage, []);
    const growth = await screen.findByRole("switch", { name: "Measure the growth spots" });
    expect(screen.queryByLabelText("Measured every")).not.toBeInTheDocument();
    await userEvent.click(growth);
    expect(screen.getByLabelText("Measured every")).toBeInTheDocument();
    await userEvent.click(screen.getByRole("switch", { name: "Report the volumes" }));
    await save();
    await waitFor(() =>
      expect(writes).toEqual([
        `[${P}/diagnostics] growth spots=true`,
        `[${P}/facts] storage.volumes=true`,
        "[/modules] CheckDisk=enabled",
      ]),
    );
  });

  it("switches collectors off as the list the agent reads", async () => {
    const writes = render(DiskPage, [{ path: P, key: "disable", value: "trend" }]);
    await userEvent.click(await screen.findByText("Advanced"));
    const trend = screen.getByRole("checkbox", { name: /Used-space trend/ });
    expect(trend).toBeChecked();
    await userEvent.click(screen.getByRole("checkbox", { name: /Disk I\/O/ }));
    await save();
    await waitFor(() =>
      expect(writes).toEqual([`[${P}] disable=disk_io,trend`, "[/modules] CheckDisk=enabled"]),
    );
    expect(disabledCollectors("disk_free, disk_io")).toEqual(new Set(["disk_io", "disk_free"]));
    expect(disableValue(new Set())).toBe("");
  });

  it("lists the named paths and runs one by name", async () => {
    let file: string | null = null;
    installFetchMock({
      "/api/v2/settings": jsonResponse([
        { path: `${P}/files`, key: "applog", value: "/var/log/app.log" },
      ]),
      "/api/v2/queries/check_single_file/commands/execute": async (req: Request) => {
        file = new URL(req.url, "http://localhost").searchParams.get("file");
        return jsonResponse({
          command: "check_single_file",
          result: 0,
          lines: [{ message: "app.log: 12 KB", perf: {} }],
        });
      },
    });
    renderWithProviders(<DiskFiles />, { preloadedState: authenticatedState });
    const table = await screen.findByRole("table", { name: "Named paths" });
    expect(within(table).getByText("/var/log/app.log")).toBeInTheDocument();
    await userEvent.click(within(table).getByRole("button", { name: "Run" }));
    expect(await screen.findByText(/OK: app\.log: 12 KB/)).toBeInTheDocument();
    expect(file).toBe("applog");
  });
});

describe("CheckSecurity", () => {
  const S = "/settings/security";

  it("warns that any path may be named, and asks for paths once restricted", async () => {
    const writes = render(SecurityPage, []);
    expect(await screen.findByText("Callers can describe any path")).toBeInTheDocument();
    expect(screen.queryByLabelText("Allowed paths")).not.toBeInTheDocument();
    await userEvent.click(screen.getByRole("radio", { name: /Paths under the ones listed/ }));
    expect(screen.getByText("No path is allowed")).toBeInTheDocument();
    await userEvent.type(screen.getByLabelText("Allowed paths"), "/etc/myapp");
    expect(screen.queryByText("No path is allowed")).not.toBeInTheDocument();
    await save();
    await waitFor(() =>
      expect(writes).toEqual([
        `[${S}] file access=allowed`,
        `[${S}] allowed files=/etc/myapp`,
        "[/modules] CheckSecurity=enabled",
      ]),
    );
  });

  it("shows what is stored, and no warning once only named paths are accepted", async () => {
    render(SecurityPage, [
      { path: S, key: "file access", value: "predefined" },
    ] as Settings[]);
    // The page renders before the stored settings arrive.
    await waitFor(() => expect(screen.getByRole("radio", { name: "Only the named paths below" })).toBeChecked());
    expect(screen.queryByRole("alert")).not.toBeInTheDocument();
  });

  it("lists the named paths", async () => {
    render(SecurityFiles, [{ path: `${S}/files`, key: "appconf", value: "/etc/myapp/app.conf" }] as Settings[]);
    const table = await screen.findByRole("table", { name: "Named paths" });
    expect(within(table).getByText("appconf")).toBeInTheDocument();
    expect(within(table).getByText("/etc/myapp/app.conf")).toBeInTheDocument();
  });

  it("is the page of the module, with the named paths as its collection", () => {
    const page = getModulePage("CheckSecurity");
    expect(page?.Panel).toBe(SecurityPage);
    expect(Object.keys(page?.collections ?? {})).toEqual([`${S}/files`]);
  });
});

describe("a page's save bar", () => {
  const files = {
    path: `${P}/files`,
    key: "",
    type: "",
    title: "PREDEFINED PATHS",
    description: "",
    value: "",
    default_value: "",
    icon: "",
    is_advanced_key: false,
    is_object: false,
    is_sample_key: false,
    is_template_key: false,
    plugins: ["CheckDisk"],
    sample_usage: "",
  };
  // The generation the fake agent tells a reload to wait for.
  const WAIT_FOR = 4;
  const reloadStatus = (generation: number, more: object = {}) => ({
    generation,
    requested: WAIT_FOR,
    finished: 1700000000,
    scope: "service",
    success: true,
    failed: [],
    raced: [],
    ...more,
  });
  const timing = { ...reloadTiming };
  beforeEach(() => {
    reloadTiming.interval = 10;
    reloadTiming.timeout = 2000;
  });
  afterEach(() => Object.assign(reloadTiming, timing));

  // With `polled`, the agent counts its reloads: the reload command names
  // WAIT_FOR, and `polled` answers each status request made after it (the
  // n-th, from 0) - with a reload status, or with a whole response.
  function serve(
    hasChanged: boolean,
    failWrite = false,
    failStore = false,
    polled?: (n: number) => object | Response,
  ) {
    const calls: string[] = [];
    let polls = -1;
    installFetchMock({
      "/api/v2/settings/descriptions": jsonResponse([files]),
      "/api/v2/settings/status": () => {
        const base = { context: "", type: "ini", has_changed: hasChanged };
        if (!polled) return jsonResponse(base);
        if (polls < 0) return jsonResponse({ ...base, reload: reloadStatus(WAIT_FOR - 1) });
        const answer = polled(polls++);
        return answer instanceof Response ? answer : jsonResponse({ ...base, reload: answer });
      },
      "/api/v2/settings": async (req: Request) => {
        if (req.method === "PUT") {
          const body = (await req.json()) as Settings;
          calls.push(`PUT [${body.path}] ${body.key}=${body.value}`);
          return failWrite ? jsonResponse("no", { status: 500 }) : jsonResponse("");
        }
        return jsonResponse([{ path: "/modules", key: "CheckDisk", value: "enabled" }]);
      },
      "/api/v2/settings/command": async (req: Request) => {
        const { command } = (await req.json()) as { command: string };
        calls.push(`command ${command}`);
        if (failStore) return jsonResponse("no", { status: 500 });
        if (!polled || command !== "reload") return jsonResponse("");
        polls = 0;
        return jsonResponse({ status: "success", reload_generation: WAIT_FOR });
      },
    });
    renderWithProviders(<ModuleSettings settings={[files]} moduleId="CheckDisk" />, {
      preloadedState: authenticatedState,
    });
    return calls;
  }
  const addPath = async (name: string, path: string) => {
    await userEvent.click(await screen.findByRole("button", { name: "Add path" }));
    const dialog = within(screen.getByRole("dialog"));
    await userEvent.type(dialog.getByLabelText("Name"), name);
    await userEvent.type(dialog.getByLabelText("Path"), path);
    await userEvent.click(dialog.getByRole("button", { name: "Save" }));
    // The page is hidden from the accessibility tree until the dialog is gone.
    await waitFor(() => expect(screen.queryByRole("dialog")).not.toBeInTheDocument());
  };
  const bar = () => within(screen.getByRole("region", { name: "Unsaved changes" }));

  it("queues a list row until the page's Save", async () => {
    const calls = serve(false);
    await addPath("logs", "/var/log");
    expect(await screen.findByRole("table", { name: "Named paths" })).toHaveTextContent("/var/log");
    expect(calls).toEqual([]);
    expect(bar().getByText("1 unsaved change")).toBeInTheDocument();
    expect(bar().getByText((t) => t.startsWith(`[${P}/files] logs: `) && t.endsWith(` \u2192 /var/log`))).toBeInTheDocument();

    await userEvent.click(bar().getByRole("button", { name: "Save and reload" }));
    await waitFor(() => expect(calls[0]).toEqual(`PUT [${P}/files] logs=/var/log`));
  });

  it("drops queued rows on Discard", async () => {
    const calls = serve(false);
    await addPath("logs", "/var/log");
    expect(await screen.findByText("/var/log")).toBeInTheDocument();
    await userEvent.click(bar().getByRole("button", { name: "Discard" }));
    expect(screen.queryByText("/var/log")).not.toBeInTheDocument();
    expect(bar().getByText("No unsaved changes.")).toBeInTheDocument();
    expect(calls).toEqual([]);
  });

  it("stores and reloads in the same click", async () => {
    const calls = serve(false);
    await addPath("logs", "/var/log");
    await userEvent.click(bar().getByRole("button", { name: "Save and reload" }));
    await waitFor(() =>
      expect(calls).toEqual([`PUT [${P}/files] logs=/var/log`, "command save", "command reload"]),
    );
    expect(await bar().findByText(/The agent is reloading/)).toBeInTheDocument();
  });

  it("keeps working until the agent has reloaded", async () => {
    let finish = false;
    serve(false, false, false, () => reloadStatus(finish ? WAIT_FOR : WAIT_FOR - 1));
    await addPath("logs", "/var/log");
    await userEvent.click(bar().getByRole("button", { name: "Save and reload" }));

    // The reload has been asked for and answered; it has not happened.
    expect(await bar().findByRole("status")).toHaveTextContent("Reloading");
    expect(bar().getByRole("button", { name: "Save and reload" })).toBeDisabled();
    expect(bar().queryByText(/Saved/)).not.toBeInTheDocument();

    finish = true;
    expect(await bar().findByText("Saved and reloaded.")).toBeInTheDocument();
    expect(bar().queryByRole("status")).not.toBeInTheDocument();
    expect(bar().queryByRole("alert")).not.toBeInTheDocument();
  });

  it("asks again when the agent cannot answer while it reloads", async () => {
    // WEBServer is one of the modules being reloaded: the status request
    // fails, or is refused outright, until its listener is back.
    serve(false, false, false, (n) => {
      if (n === 0) return new Response("reloading", { status: 500 });
      if (n === 1) throw new TypeError("Failed to fetch");
      return reloadStatus(WAIT_FOR);
    });
    await addPath("logs", "/var/log");
    await userEvent.click(bar().getByRole("button", { name: "Save and reload" }));
    expect(await bar().findByText("Saved and reloaded.")).toBeInTheDocument();
    expect(bar().queryByRole("alert")).not.toBeInTheDocument();
  });

  it("names a module that refused the new settings instead of saying saved", async () => {
    serve(false, false, false, () => reloadStatus(WAIT_FOR, { failed: ["NRPEServer"] }));
    await addPath("logs", "/var/log");
    await userEvent.click(bar().getByRole("button", { name: "Save and reload" }));
    expect(await bar().findByRole("alert")).toHaveTextContent(
      "NRPEServer did not load with the new settings and is not running.",
    );
    expect(bar().getByText("Saved and reloaded, with problems.")).toBeInTheDocument();
    expect(bar().queryByText("Saved and reloaded.")).not.toBeInTheDocument();
  });

  it("notes a module reloaded under a running check without calling it a problem", async () => {
    serve(false, false, false, () => reloadStatus(WAIT_FOR, { raced: ["CommandClient"] }));
    await addPath("logs", "/var/log");
    await userEvent.click(bar().getByRole("button", { name: "Save and reload" }));
    expect(await bar().findByText("Saved and reloaded.")).toBeInTheDocument();
    expect(bar().getByRole("alert")).toHaveTextContent(/still running in CommandClient/);
  });

  it("says so when the agent never reports the reload", async () => {
    reloadTiming.timeout = 50;
    serve(false, false, false, () => reloadStatus(WAIT_FOR - 1));
    await addPath("logs", "/var/log");
    await userEvent.click(bar().getByRole("button", { name: "Save and reload" }));
    expect(await bar().findByRole("alert")).toHaveTextContent(
      /did not report that it finished reloading/,
    );
    expect(bar().getByText("Saved.")).toBeInTheDocument();
    // Over, one way or the other: the bar is not left spinning.
    expect(bar().queryByRole("status")).not.toBeInTheDocument();
  });

  it("stores what the agent already holds, with nothing of the page's own pending", async () => {
    const calls = serve(true);
    expect(
      await screen.findByText(/changes that are not in its configuration file/),
    ).toBeInTheDocument();
    expect(bar().getByRole("button", { name: "Show diff" })).toBeInTheDocument();
    expect(bar().getByText("No unsaved changes.")).toBeInTheDocument();

    await userEvent.click(bar().getByRole("button", { name: "Save and reload" }));
    await waitFor(() => expect(calls).toEqual(["command save", "command reload"]));
  });

  it("leaves the file and the loaded modules alone when a write fails", async () => {
    const calls = serve(false, true);
    await addPath("logs", "/var/log");
    await userEvent.click(bar().getByRole("button", { name: "Save and reload" }));
    expect(await bar().findByRole("alert")).toBeInTheDocument();
    expect(calls).toEqual([`PUT [${P}/files] logs=/var/log`]);
  });

  it("says so when the store fails, and offers it again", async () => {
    const calls = serve(false, false, true);
    await addPath("logs", "/var/log");
    await userEvent.click(bar().getByRole("button", { name: "Save and reload" }));
    expect(await bar().findByText(/storing or reloading them failed/)).toBeInTheDocument();
    expect(calls).toEqual([`PUT [${P}/files] logs=/var/log`, "command save"]);
    expect(bar().queryByText(/The agent is reloading/)).not.toBeInTheDocument();
  });
});

describe("small pages", () => {
  const panel = (id: string) => {
    const Panel = getModulePage(id)?.Panel;
    if (!Panel) throw new Error(`${id} has no page`);
    return Panel as ComponentType;
  };

  it.each([
    ["CheckHyperV", "Report the virtual machines", "[/settings/hyperv/facts] hyperv.vms=true"],
    [
      "CheckTaskSched",
      "Report the scheduled tasks",
      "[/settings/task schedule/facts] tasks.scheduled=true",
    ],
    ["CheckProxmox", "Report the virtual machines", "[/settings/proxmox/facts] proxmox.vms=true"],
  ])("%s switches its fact set on", async (id, label, write) => {
    const writes = render(panel(id), []);
    await userEvent.click(await screen.findByRole("switch", { name: label }));
    await save();
    await waitFor(() => expect(writes).toEqual([write, `[/modules] ${id}=enabled`]));
  });

  it("writes the Proxmox VE token, its secret through a password field", async () => {
    const writes = render(panel("CheckProxmox"), []);
    expect(await screen.findByLabelText("API address")).toHaveValue("https://localhost:8006");
    const secret = screen.getByLabelText("Token secret");
    expect(secret).toHaveAttribute("type", "password");
    await userEvent.type(screen.getByLabelText("Token id"), "nscp@pve!monitoring");
    await userEvent.type(secret, "5f0c3a8e");
    await save();
    await waitFor(() =>
      expect(writes).toEqual([
        "[/settings/proxmox] token id=nscp@pve!monitoring",
        "[/settings/proxmox] token secret=5f0c3a8e",
        "[/modules] CheckProxmox=enabled",
      ]),
    );
  });

  it("shows the file writer's defaults and writes a changed file", async () => {
    const writes = render(panel("SimpleFileWriter"), []);
    expect(await screen.findByLabelText("Channel")).toHaveValue("FILE");
    expect(screen.getByLabelText("Line")).toHaveValue("${alias-or-command} ${result} ${message}");
    const file = screen.getByLabelText("File");
    await userEvent.clear(file);
    await userEvent.type(file, "results.log");
    await save();
    await waitFor(() =>
      expect(writes).toEqual([
        "[/settings/writers/file] file=results.log",
        "[/modules] SimpleFileWriter=enabled",
      ]),
    );
  });

  it("shows the cache's channel and key", async () => {
    render(panel("SimpleCache"), []);
    expect(await screen.findByLabelText("Channel")).toHaveValue("CACHE");
    expect(screen.getByLabelText("Cache key")).toHaveValue("${alias-or-command}");
  });

  it("turns the prompt's history off", async () => {
    const writes = render(panel("CommandClient"), []);
    const size = await screen.findByLabelText("Commands kept in the history");
    await userEvent.clear(size);
    await userEvent.type(size, "0");
    await save();
    await waitFor(() =>
      expect(writes).toEqual([
        "[/settings/cli] history size=0",
        "[/modules] CommandClient=enabled",
      ]),
    );
  });
});
