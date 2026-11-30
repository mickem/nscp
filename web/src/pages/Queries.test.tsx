import { describe, expect, it } from "vitest";
import { screen, within } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import Queries from "./Queries";
import { installFetchMock, jsonResponse, renderWithProviders } from "../test/test-utils";

const query = (name: string, plugin: string, description: string, experimental = false) => ({
  name,
  title: name,
  plugin,
  description,
  experimental,
  query_url: "",
});

const alias = (name: string, plugin: string, description: string, experimental = false) => ({
  name,
  title: name,
  plugin,
  description,
  experimental,
  alias_url: "",
});

function setup() {
  installFetchMock({
    "/api/v2/queries": jsonResponse([
      query("check_cpu", "CheckSystem", "Check the CPU load"),
      query("check_drivesize", "CheckDisk", "Check disk space"),
      query("check_temperature", "CheckSystem", "Check thermal zones", true),
      // Legacy alias form (checkXXX without underscore) must be hidden.
      query("checkcpu", "CheckSystem", "Legacy alias"),
    ]),
    "/api/v2/aliases": jsonResponse([
      alias("alias_cpu", "CheckSystem", "Alias for check_cpu"),
    ]),
  });
  return renderWithProviders(<Queries />);
}

describe("Queries page", () => {
  it("renders queries and aliases in separate tables", async () => {
    setup();

    expect(await screen.findByText("check_cpu")).toBeInTheDocument();
    expect(screen.getByText("check_drivesize")).toBeInTheDocument();
    expect(screen.getByText("alias_cpu")).toBeInTheDocument();
    expect(screen.getByText("Queries (3)")).toBeInTheDocument();
    expect(screen.getByText("Aliases (1)")).toBeInTheDocument();
  });

  it("marks the experimental query in the table", async () => {
    setup();
    await screen.findByText("check_cpu");

    const markers = screen.getAllByText("Experimental");
    expect(markers).toHaveLength(1);
    expect(markers[0].closest("tr")).toHaveTextContent("check_temperature");
  });

  it("hides legacy checkXXX aliases from the query list", async () => {
    setup();
    await screen.findByText("check_cpu");
    expect(screen.queryByText("checkcpu")).not.toBeInTheDocument();
  });

  it("filters both tables from the filter field", async () => {
    setup();
    await screen.findByText("check_cpu");

    await userEvent.type(screen.getByPlaceholderText("Filter checks..."), "drivesize");

    expect(screen.getByText("check_drivesize")).toBeInTheDocument();
    expect(screen.queryByText("check_cpu")).not.toBeInTheDocument();
    expect(screen.queryByText("alias_cpu")).not.toBeInTheDocument();
    expect(screen.getByText(/No aliases match/)).toBeInTheDocument();
  });

  it("filters on the experimental marker", async () => {
    setup();
    await screen.findByText("check_cpu");

    await userEvent.type(screen.getByPlaceholderText("Filter checks..."), "experimental");

    expect(screen.getByText("check_temperature")).toBeInTheDocument();
    expect(screen.queryByText("check_cpu")).not.toBeInTheDocument();
  });

  it("sorts queries when clicking a column header", async () => {
    setup();
    await screen.findByText("check_cpu");

    const queriesTable = screen.getAllByRole("table")[0];
    const nameHeader = within(queriesTable).getByRole("button", { name: "Name" });
    // The name column starts active/ascending, so one click flips it to descending.
    await userEvent.click(nameHeader);

    const rows = within(queriesTable).getAllByRole("row").slice(1);
    // The name cell also carries the experimental marker where there is one;
    // this test is about the order, so drop it before comparing.
    const names = rows.map((row) =>
      within(row).getAllByRole("cell")[0].textContent?.replace("Experimental", ""),
    );
    expect(names).toEqual(["check_temperature", "check_drivesize", "check_cpu"]);
  });
});

const moduleFixture = (name: string, category?: string, alias = "") => ({
  id: name,
  name,
  title: name,
  description: "",
  enabled: true,
  loaded: true,
  experimental: false,
  metadata: { alias, plugin_id: "0", ...(category ? { category } : {}) },
  load_url: "",
  unload_url: "",
  module_url: "",
});

describe("Queries page groups", () => {
  const routes = {
    "/api/v2/queries": jsonResponse([
      query("check_cpu", "CheckSystem", "Check the CPU load"),
      query("check_drivesize", "CheckDisk", "Check disk space"),
      query("check_mssql", "CheckMSSQL", "Check SQL Server"),
      // A module loaded under an alias reports the alias as its plugin.
      query("nrpe_query", "nrpe2", "Query a remote NRPE server"),
      // A zip bundle that declares no category.
      query("my_check", "my_bundle", "A bundled check"),
    ]),
    "/api/v2/aliases": jsonResponse([alias("alias_cpu", "CheckExternalScripts", "Alias for check_cpu")]),
  };

  it("offers the groups of the modules behind the checks and filters by the ones picked", async () => {
    installFetchMock({
      ...routes,
      "/api/v2/modules": jsonResponse([
        moduleFixture("CheckSystem", "check"),
        moduleFixture("CheckDisk", "check"),
        moduleFixture("CheckMSSQL", "database"),
        moduleFixture("NRPEClient", "client", "nrpe2"),
        moduleFixture("CheckExternalScripts", "script"),
        moduleFixture("my_bundle"),
        // Has no queries, so it brings no Servers chip.
        moduleFixture("WEBServer", "server"),
      ]),
    });
    renderWithProviders(<Queries />);
    const groups = within(await screen.findByRole("group", { name: "Query groups" }));
    expect(groups.getByRole("button", { name: "Checks (3)" })).toBeInTheDocument();
    expect(groups.getByRole("button", { name: "Databases (1)" })).toBeInTheDocument();
    expect(groups.getByRole("button", { name: "Clients (1)" })).toBeInTheDocument();
    expect(groups.getByRole("button", { name: "Scripts (1)" })).toBeInTheDocument();
    expect(groups.getByRole("button", { name: "Other (1)" })).toBeInTheDocument();
    expect(groups.queryByRole("button", { name: /^Servers/ })).not.toBeInTheDocument();

    await userEvent.click(groups.getByRole("button", { name: "Databases (1)" }));
    expect(screen.getByText("check_mssql")).toBeInTheDocument();
    expect(screen.queryByText("check_cpu")).not.toBeInTheDocument();
    expect(screen.queryByText("alias_cpu")).not.toBeInTheDocument();
    expect(screen.getByText("No aliases in the groups picked.")).toBeInTheDocument();
    expect(screen.getByText("1/6")).toBeInTheDocument();

    await userEvent.click(groups.getByRole("button", { name: "Clients (1)" }));
    expect(screen.getByText("nrpe_query")).toBeInTheDocument();
    expect(screen.getByText("check_mssql")).toBeInTheDocument();

    // The text filter narrows within the groups picked.
    await userEvent.type(screen.getByPlaceholderText("Filter checks..."), "check");
    expect(screen.getByText("check_mssql")).toBeInTheDocument();
    expect(screen.queryByText("check_drivesize")).not.toBeInTheDocument();

    await userEvent.clear(screen.getByPlaceholderText("Filter checks..."));
    await userEvent.click(groups.getByRole("button", { name: "Scripts (1)" }));
    expect(screen.getByText("alias_cpu")).toBeInTheDocument();

    await userEvent.click(groups.getByRole("button", { name: "All" }));
    expect(screen.getByText("check_cpu")).toBeInTheDocument();
  });

  it("offers no groups when the module list cannot be read", async () => {
    installFetchMock(routes);
    renderWithProviders(<Queries />);
    expect(await screen.findByText("check_cpu")).toBeInTheDocument();
    expect(screen.queryByRole("group", { name: "Query groups" })).not.toBeInTheDocument();
  });
});
