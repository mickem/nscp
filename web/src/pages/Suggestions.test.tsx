import { beforeEach, describe, expect, it, vi } from "vitest";
import { screen, waitFor, within } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { Route, Routes } from "react-router";
import { nsclientApi } from "../api/api";
import Suggestions from "./Suggestions";
import { installFetchMock, jsonResponse, renderWithProviders } from "../test/test-utils";

const recommendations = {
  recommendations: [
    {
      module: "CheckDocker",
      loaded: false,
      commands: ["check_docker", "check_docker_info"],
      evidence: "The Docker service is running (service docker).",
      baseline: false,
    },
    {
      module: "CheckSystem",
      loaded: true,
      commands: ["check_cpu", "check_memory"],
      evidence: "CPU, memory, uptime and services: worth watching on every host.",
      baseline: true,
    },
  ],
  notes: ["host.software: Probe failed: no package manager"],
};

const urlOf = (input: unknown) => String(input instanceof Request ? input.url : input);

// jsdom has no layout to scroll.
beforeEach(() => void vi.stubGlobal("scrollTo", vi.fn()));

describe("Suggestions", () => {
  it("lists what was found apart from what every host wants, with the notes", async () => {
    installFetchMock({ "/api/v2/discovery/recommendations": jsonResponse(recommendations) });
    renderWithProviders(<Suggestions />);

    expect(await screen.findByText("CheckDocker")).toBeInTheDocument();
    expect(screen.getByRole("heading", { name: "Found on this host" })).toBeInTheDocument();
    expect(screen.getByRole("heading", { name: "For every host" })).toBeInTheDocument();
    expect(screen.getByText("The Docker service is running (service docker).")).toBeInTheDocument();
    expect(screen.getByText("host.software: Probe failed: no package manager")).toBeInTheDocument();
    // Only the module that is not loaded offers to load it.
    expect(screen.getAllByRole("button", { name: "Load and enable" })).toHaveLength(1);
  });

  it("loads and enables a suggested module", async () => {
    const fetchMock = installFetchMock({
      "/api/v2/discovery/recommendations": jsonResponse(recommendations),
      "/api/v2/modules/CheckDocker/commands/load": jsonResponse("ok"),
      "/api/v2/modules/CheckDocker/commands/enable": jsonResponse("ok"),
    });
    renderWithProviders(<Suggestions />);

    await userEvent.click(await screen.findByRole("button", { name: "Load and enable" }));
    await waitFor(() => {
      const urls = fetchMock.mock.calls.map(([input]) => urlOf(input));
      expect(urls.some((u) => u.endsWith("/modules/CheckDocker/commands/load"))).toBe(true);
      expect(urls.some((u) => u.endsWith("/modules/CheckDocker/commands/enable"))).toBe(true);
    });
  });

  it("opens a check of a loaded module", async () => {
    installFetchMock({ "/api/v2/discovery/recommendations": jsonResponse(recommendations) });
    renderWithProviders(
      <Routes>
        <Route path="/" element={<Suggestions />} />
        <Route path="/queries/:id" element={<div>query page</div>} />
      </Routes>,
    );
    await userEvent.click(await screen.findByText("check_cpu"));
    expect(await screen.findByText("query page")).toBeInTheDocument();
  });

  it("says nothing was found when only the basic modules are suggested", async () => {
    installFetchMock({
      "/api/v2/discovery/recommendations": jsonResponse({
        recommendations: [recommendations.recommendations[1]],
        notes: [],
      }),
    });
    renderWithProviders(<Suggestions />);
    expect(await screen.findByText("Nothing on this host that a module is suggested for.")).toBeInTheDocument();
    expect(screen.getByText("CheckSystem")).toBeInTheDocument();
  });

  it("explains a missing discovery.run grant", async () => {
    installFetchMock({ "/api/v2/discovery/recommendations": new Response("Forbidden", { status: 403 }) });
    renderWithProviders(<Suggestions />);
    expect(await screen.findByText(/discovery\.run privilege/)).toBeInTheDocument();
  });

  it("keeps the button and says which step failed when loading fails after enabling", async () => {
    const fetchMock = installFetchMock({
      "/api/v2/discovery/recommendations": jsonResponse(recommendations),
      "/api/v2/modules/CheckDocker/commands/enable": jsonResponse("ok"),
      "/api/v2/modules/CheckDocker/commands/load": new Response("Failed to load", { status: 500 }),
    });
    renderWithProviders(<Suggestions />);

    await userEvent.click(await screen.findByRole("button", { name: "Load and enable" }));
    expect(await screen.findByText("CheckDocker is enabled, but loading it failed; see the log.")).toBeInTheDocument();
    expect(screen.getByRole("button", { name: "Load and enable" })).toBeInTheDocument();
    const urls = fetchMock.mock.calls.map(([input]) => urlOf(input));
    // Enabled first, so a failed load leaves nothing half-done.
    expect(urls.findIndex((u) => u.endsWith("/enable"))).toBeLessThan(urls.findIndex((u) => u.endsWith("/load")));
  });

  it("does not load a module it could not enable", async () => {
    const fetchMock = installFetchMock({
      "/api/v2/discovery/recommendations": jsonResponse(recommendations),
      "/api/v2/modules/CheckDocker/commands/enable": new Response("Denied", { status: 500 }),
    });
    renderWithProviders(<Suggestions />);

    await userEvent.click(await screen.findByRole("button", { name: "Load and enable" }));
    expect(await screen.findByText("Could not enable CheckDocker; see the log.")).toBeInTheDocument();
    expect(fetchMock.mock.calls.some(([input]) => urlOf(input).endsWith("/commands/load"))).toBe(false);
  });
});

const checks = {
  checks: [
    {
      id: "disk_c",
      module: "CheckDisk",
      command: "check_drivesize",
      arguments: "drive=C:",
      why: "Fixed volume C: (NTFS, 150 GB): free space.",
      tier: "recommended",
      interval: "5m",
      baseline: false,
    },
    {
      id: "task_nightly",
      module: "CheckTaskSched",
      command: "check_tasksched",
      arguments: "\"filter=title = 'Nightly run'\"",
      why: "Scheduled task \\Backup\\Nightly run is enabled: the result of its last run.",
      tier: "optional",
      interval: "5m",
      baseline: false,
    },
    {
      id: "cpu",
      module: "CheckSystem",
      command: "check_cpu",
      arguments: "",
      why: "CPU, memory, uptime and services: worth watching on every host.",
      tier: "optional",
      interval: "5m",
      baseline: true,
    },
  ],
  notes: ["host.software: Probe failed: no package manager"],
};

const moduleList = (loaded: Record<string, boolean>) =>
  Object.entries(loaded).map(([id, l]) => ({ id, name: id, title: id, loaded: l, enabled: l, metadata: {} }));
const allLoaded = {
  CheckSystem: true,
  CheckDisk: true,
  CheckTaskSched: true,
  CheckEventLog: true,
  CheckHelpers: true,
};
const ALIASES = "/settings/check helpers/alias";

/** The agent as the Checks tab sees it; writes are recorded in the order they arrive. */
function mockAgent({
  loaded = allLoaded,
  settings = [],
  answer = jsonResponse(checks),
}: {
  loaded?: Record<string, boolean>;
  settings?: { path: string; key: string; value: string }[];
  answer?: Response;
} = {}) {
  const state = { ...loaded };
  const stored = [...settings];
  const calls: string[] = [];
  let unsaved = false;
  const routes: Parameters<typeof installFetchMock>[0] = {
    "/api/v2/discovery/recommendations": jsonResponse(recommendations),
    "/api/v2/discovery/checks": answer,
    "/api/v2/modules": () => jsonResponse(moduleList(state)),
    "/api/v2/settings/status": () => jsonResponse({ has_changed: unsaved }),
    "/api/v2/settings": async (request) => {
      if (request.method !== "PUT") return jsonResponse(stored);
      const body = await request.json();
      stored.push(body);
      unsaved = true;
      calls.push(`put ${body.path} ${body.key} = ${body.value}`);
      return jsonResponse("ok");
    },
    "/api/v2/queries/check_tasksched/commands/execute": (request) => {
      calls.push(`run ${decodeURIComponent(new URL(request.url, "http://localhost").search)}`);
      return jsonResponse({ command: "check_tasksched", result: 0, lines: [{ message: "all tasks are fine", perf: {} }] });
    },
  };
  for (const id of Object.keys(loaded)) {
    for (const verb of ["enable", "load"]) {
      routes[`/api/v2/modules/${id}/commands/${verb}`] = () => {
        calls.push(`${verb} ${id}`);
        if (verb === "load") state[id] = true;
        return jsonResponse("ok");
      };
    }
  }
  return { fetchMock: installFetchMock(routes), calls, saved: () => (unsaved = false) };
}
const card = async (id: string) => within(await screen.findByRole("group", { name: id }));

describe("Suggestions, the Checks tab", () => {
  it("goes from the modules to the checks with Next, and back", async () => {
    const { fetchMock } = mockAgent();
    renderWithProviders(<Suggestions />);
    const asked = () => fetchMock.mock.calls.some(([input]) => urlOf(input).endsWith("/discovery/checks"));

    expect(await screen.findByText("CheckDocker")).toBeInTheDocument();
    expect(screen.getByRole("tab", { name: "Modules" })).toHaveAttribute("aria-selected", "true");
    expect(asked()).toBe(false);

    await userEvent.click(screen.getByRole("button", { name: "Next" }));
    expect(screen.getByRole("tab", { name: "Checks" })).toHaveAttribute("aria-selected", "true");
    expect(await screen.findByText("disk_c")).toBeInTheDocument();
    expect(screen.queryByRole("button", { name: "Next" })).not.toBeInTheDocument();

    await userEvent.click(screen.getByRole("button", { name: "Back" }));
    expect(await screen.findByText("CheckDocker")).toBeInTheDocument();

    await userEvent.click(screen.getByRole("tab", { name: "Checks" }));
    expect(await screen.findByText("disk_c")).toBeInTheDocument();
  });

  it("opens on the checks from the address, and shows each with its command and reason", async () => {
    mockAgent();
    renderWithProviders(<Suggestions />, { route: "/?tab=checks" });

    const disk = await card("disk_c");
    expect(disk.getByText("check_drivesize drive=C:")).toBeInTheDocument();
    expect(disk.getByText("Fixed volume C: (NTFS, 150 GB): free space.")).toBeInTheDocument();
    expect(disk.getByText("Recommended")).toBeInTheDocument();
    expect((await card("task_nightly")).getByText("Optional")).toBeInTheDocument();
    expect((await card("cpu")).queryByText("Optional")).not.toBeInTheDocument();
    expect(screen.getByRole("heading", { name: "For every host" })).toBeInTheDocument();
    expect(screen.getByText("host.software: Probe failed: no package manager")).toBeInTheDocument();
  });

  it("runs a check with its arguments split as the agent splits them", async () => {
    const { calls } = mockAgent();
    renderWithProviders(<Suggestions />, { route: "/?tab=checks" });

    const run = (await card("task_nightly")).getByRole("button", { name: "Run" });
    await waitFor(() => expect(run).toBeEnabled());
    await userEvent.click(run);
    expect(await screen.findByText("OK: all tasks are fine")).toBeInTheDocument();
    expect(calls).toEqual(["run ?filter=title = 'Nightly run'"]);
  });

  it("adds a check as an alias under its id", async () => {
    const { calls, saved } = mockAgent();
    const { store } = renderWithProviders(<Suggestions />, { route: "/?tab=checks" });

    const disk = await card("disk_c");
    const add = await disk.findByRole("button", { name: "Add check" });
    await waitFor(() => expect(add).toBeEnabled());
    await userEvent.click(add);
    expect(await disk.findByText("Added")).toBeInTheDocument();
    expect(await disk.findByText(/Save and reload/)).toBeInTheDocument();
    expect(disk.queryByRole("button", { name: "Add check" })).not.toBeInTheDocument();
    expect(calls).toEqual([`put ${ALIASES} disk_c = check_drivesize drive=C:`]);

    // Once saved there is nothing left to be told.
    saved();
    store.dispatch(nsclientApi.util.invalidateTags(["SettingsStatus"]));
    await waitFor(() => expect(disk.queryByText(/Save and reload/)).not.toBeInTheDocument());
    expect(disk.getByText("Added")).toBeInTheDocument();
  });

  it("loads the check's module first, and CheckHelpers once the alias is there to be read", async () => {
    const { calls } = mockAgent({ loaded: { ...allLoaded, CheckSystem: false, CheckHelpers: false } });
    renderWithProviders(<Suggestions />, { route: "/?tab=checks" });

    const cpu = await card("cpu");
    expect(cpu.getByRole("button", { name: "Run" })).toBeDisabled();
    const add = await cpu.findByRole("button", { name: "Load module and add" });
    await waitFor(() => expect(add).toBeEnabled());
    await userEvent.click(add);
    expect(await cpu.findByText("Added")).toBeInTheDocument();
    await waitFor(() =>
      expect(calls).toEqual([
        "enable CheckSystem",
        "load CheckSystem",
        `put ${ALIASES} cpu = check_cpu`,
        "enable CheckHelpers",
        "load CheckHelpers",
      ]),
    );
  });

  it("never overwrites an alias of the same name", async () => {
    mockAgent({
      settings: [
        { path: "/settings/external scripts/alias", key: "CPU", value: "check_cpu warn=load>50" },
        { path: ALIASES, key: "disk_c", value: "check_drivesize drive=C:" },
      ],
    });
    renderWithProviders(<Suggestions />, { route: "/?tab=checks" });

    expect(await (await card("disk_c")).findByText("Added")).toBeInTheDocument();
    const cpu = await card("cpu");
    expect(await cpu.findByRole("button", { name: "Add check" })).toBeDisabled();
    expect(cpu.getByLabelText("Another alias is already called cpu")).toBeInTheDocument();
  });

  it("says which checks are missing because the module that reports them is not loaded", async () => {
    const { calls } = mockAgent({ loaded: { ...allLoaded, CheckDisk: false, CheckTaskSched: false } });
    renderWithProviders(<Suggestions />, { route: "/?tab=checks" });

    expect(await screen.findByText(/CheckTaskSched is not loaded/)).toBeInTheDocument();
    await userEvent.click(screen.getByRole("button", { name: "Load CheckDisk" }));
    await waitFor(() => expect(screen.queryByText(/CheckDisk is not loaded/)).not.toBeInTheDocument());
    expect(calls).toEqual(["enable CheckDisk", "load CheckDisk"]);
  });

  it("does not ask for CheckTaskSched where no check comes of it", async () => {
    mockAgent({ loaded: { CheckSystem: true, CheckDisk: false, CheckTaskSched: false, CheckHelpers: true } });
    renderWithProviders(<Suggestions />, { route: "/?tab=checks" });
    expect(await screen.findByText(/CheckDisk is not loaded/)).toBeInTheDocument();
    expect(screen.queryByText(/CheckTaskSched is not loaded/)).not.toBeInTheDocument();
  });

  it("explains a missing grant, and an agent older than the page", async () => {
    mockAgent({ answer: new Response("Forbidden", { status: 403 }) });
    const { unmount } = renderWithProviders(<Suggestions />, { route: "/?tab=checks" });
    expect(await screen.findByText(/discovery\.run privilege/)).toBeInTheDocument();
    unmount();

    mockAgent({ answer: new Response("Not found", { status: 404 }) });
    renderWithProviders(<Suggestions />, { route: "/?tab=checks" });
    expect(await screen.findByText(/needs a newer version of the agent/)).toBeInTheDocument();
  });
});
