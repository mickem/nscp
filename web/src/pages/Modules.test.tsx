import { describe, expect, it } from "vitest";
import { screen, within } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import Modules from "./Modules";
import { installFetchMock, jsonResponse, renderWithProviders } from "../test/test-utils";

const moduleFixture = (
  id: string,
  loaded: boolean,
  enabled: boolean,
  description: string,
  experimental = false,
  category?: string,
) => ({
  id,
  name: id,
  title: id,
  description,
  enabled,
  loaded,
  experimental,
  metadata: { alias: "", plugin_id: "0", ...(category ? { category } : {}) },
  load_url: "",
  unload_url: "",
  module_url: "",
});

const MODULES = [
  moduleFixture("CheckDisk", true, true, "Monitors disk usage", false, "check"),
  moduleFixture("CheckSystem", true, false, "Monitors cpu and memory", false, "check"),
  moduleFixture("WEBServer", false, false, "Serves the web interface", false, "server"),
  moduleFixture("CheckSecurity", true, true, "Checks host security posture", true, "check"),
];

function setup(extra: Parameters<typeof installFetchMock>[0] = {}) {
  installFetchMock({
    "/api/v2/modules": jsonResponse(MODULES),
    ...extra,
  });
  return renderWithProviders(<Modules />);
}

describe("Modules page", () => {
  it("renders the module list with names and descriptions", async () => {
    setup();

    expect(screen.getByText("Modules")).toBeInTheDocument();
    expect(await screen.findByText("CheckDisk")).toBeInTheDocument();
    expect(screen.getByText("CheckSystem")).toBeInTheDocument();
    expect(screen.getByText("WEBServer")).toBeInTheDocument();
    expect(screen.getByText("Monitors disk usage")).toBeInTheDocument();
  });

  it("filters modules by name and description and shows the hit count", async () => {
    setup();
    await screen.findByText("CheckDisk");

    await userEvent.type(screen.getByPlaceholderText("Filter modules"), "disk");

    expect(screen.getByText("CheckDisk")).toBeInTheDocument();
    expect(screen.queryByText("CheckSystem")).not.toBeInTheDocument();
    expect(screen.queryByText("WEBServer")).not.toBeInTheDocument();
    expect(screen.getByText("1/4")).toBeInTheDocument();
  });

  it("marks an experimental module and leaves the others unmarked", async () => {
    setup();
    await screen.findByText("CheckSecurity");

    // One marker, on the one module that declared itself experimental.
    const markers = screen.getAllByText("Experimental");
    expect(markers).toHaveLength(1);
    expect(markers[0].closest("li")).toHaveTextContent("CheckSecurity");
  });

  it("filters on the experimental marker", async () => {
    setup();
    await screen.findByText("CheckSecurity");

    await userEvent.type(screen.getByPlaceholderText("Filter modules"), "experimental");

    expect(screen.getByText("CheckSecurity")).toBeInTheDocument();
    expect(screen.queryByText("CheckDisk")).not.toBeInTheDocument();
    expect(screen.getByText("1/4")).toBeInTheDocument();
  });

  it("shows an empty state when the filter matches nothing", async () => {
    setup();
    await screen.findByText("CheckDisk");

    await userEvent.type(screen.getByPlaceholderText("Filter modules"), "nonexistent");

    expect(screen.getByText(/No modules match/)).toBeInTheDocument();
    expect(screen.getByText("0/4")).toBeInTheDocument();
  });
});

describe("Modules page groups", () => {
  it("offers the groups present, with counts, and filters by the ones picked", async () => {
    installFetchMock({
      "/api/v2/modules": jsonResponse([
        ...MODULES,
        moduleFixture("CheckMSSQL", false, false, "SQL Server", false, "database"),
        // A zip bundle that declares no category.
        moduleFixture("my_bundle", true, true, "A zip bundle"),
      ]),
    });
    renderWithProviders(<Modules />);
    const groups = within(await screen.findByRole("group", { name: "Module groups" }));
    expect(groups.getByRole("button", { name: "Checks (4)" })).toBeInTheDocument();
    expect(groups.getByRole("button", { name: "Databases (1)" })).toBeInTheDocument();
    expect(groups.getByRole("button", { name: "Other (1)" })).toBeInTheDocument();
    // No client module is installed here, so no Clients chip.
    expect(groups.queryByRole("button", { name: /^Clients/ })).not.toBeInTheDocument();

    await userEvent.click(groups.getByRole("button", { name: "Databases (1)" }));
    expect(screen.getByText("CheckMSSQL")).toBeInTheDocument();
    expect(screen.queryByText("CheckDisk")).not.toBeInTheDocument();
    await userEvent.click(groups.getByRole("button", { name: "Servers (1)" }));
    expect(screen.getByText("WEBServer")).toBeInTheDocument();
    expect(screen.getByText("CheckMSSQL")).toBeInTheDocument();
    await userEvent.click(groups.getByRole("button", { name: "All" }));
    expect(screen.getByText("CheckDisk")).toBeInTheDocument();
  });

  it("marks the modules the agent recognised on this host, with the reason", async () => {
    setup({
      "/api/v2/discovery/recommendations": jsonResponse({
        recommendations: [
          {
            module: "WEBServer",
            loaded: false,
            commands: ["check_web"],
            evidence: "The web server service is running (service httpd).",
            baseline: false,
          },
          // Suggested for every host: not "found", so not marked.
          {
            module: "CheckDisk",
            loaded: true,
            commands: ["check_drivesize"],
            evidence: "Free space on the drives: worth watching on every host.",
            baseline: true,
          },
        ],
        notes: [],
      }),
    });
    const chip = await screen.findByLabelText("Found on this host: The web server service is running (service httpd).");
    expect(chip).toBeInTheDocument();
    // Only that one.
    expect(screen.getAllByText("Found on this host")).toHaveLength(1);

    await userEvent.type(screen.getByPlaceholderText("Filter modules"), "found");
    expect(screen.getByText("WEBServer")).toBeInTheDocument();
    expect(screen.queryByText("CheckDisk")).not.toBeInTheDocument();
  });

  it("shows no marks when the agent will not say (no discovery.run grant)", async () => {
    setup({ "/api/v2/discovery/recommendations": new Response("Forbidden", { status: 403 }) });
    expect(await screen.findByText("CheckDisk")).toBeInTheDocument();
    expect(screen.queryByText("Found on this host")).not.toBeInTheDocument();
  });
});
