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

describe("Queries page tags", () => {
  it("offers the tags of the checks listed and filters by the ones picked", async () => {
    setup();
    const tags = within(await screen.findByRole("group", { name: "Query tags" }));
    expect(tags.getByRole("button", { name: "CPU (1)" })).toBeInTheDocument();
    expect(tags.getByRole("button", { name: "Disk (1)" })).toBeInTheDocument();
    expect(tags.getByRole("button", { name: "Hardware (1)" })).toBeInTheDocument();
    // Nothing listed is a database check, so no Database tag.
    expect(tags.queryByRole("button", { name: /^Database/ })).not.toBeInTheDocument();

    await userEvent.click(tags.getByRole("button", { name: "Disk (1)" }));
    expect(screen.getByText("check_drivesize")).toBeInTheDocument();
    expect(screen.queryByText("check_cpu")).not.toBeInTheDocument();
    // Its description does not say what it stands for, so it has no tags.
    expect(screen.queryByText("alias_cpu")).not.toBeInTheDocument();
    expect(screen.getByText("1/4")).toBeInTheDocument();

    await userEvent.click(tags.getByRole("button", { name: "All" }));
    expect(screen.getByText("check_cpu")).toBeInTheDocument();
  });

  it("filters by the tag clicked in a row", async () => {
    setup();
    const row = (await screen.findByText("check_temperature")).closest("tr")!;
    await userEvent.click(within(row).getByRole("button", { name: "Hardware" }));

    expect(screen.getByText("check_temperature")).toBeInTheDocument();
    expect(screen.queryByText("check_cpu")).not.toBeInTheDocument();
    const tags = within(screen.getByRole("group", { name: "Query tags" }));
    expect(tags.getByRole("button", { name: "Hardware (1)" })).toHaveAttribute("aria-pressed", "true");
  });

  it("finds a check by its tag in the filter field", async () => {
    setup();
    await screen.findByText("check_cpu");

    // Neither the name nor the description of check_temperature says so.
    await userEvent.type(screen.getByPlaceholderText("Filter checks..."), "hardware");

    expect(screen.getByText("check_temperature")).toBeInTheDocument();
    expect(screen.queryByText("check_cpu")).not.toBeInTheDocument();
  });

  it("gives a check it does not know no tags", async () => {
    installFetchMock({
      "/api/v2/queries": jsonResponse([query("check_my_own", "PythonScript", "A script")]),
      "/api/v2/aliases": jsonResponse([]),
    });
    renderWithProviders(<Queries />);
    const row = (await screen.findByText("check_my_own")).closest("tr")!;
    expect(within(row).queryByRole("button")).not.toBeInTheDocument();
    expect(screen.queryByRole("group", { name: "Query tags" })).not.toBeInTheDocument();
  });
});

describe("Queries page aliases", () => {
  it("files an alias with the command its description says it stands for", async () => {
    installFetchMock({
      "/api/v2/queries": jsonResponse([
        query("check_cpu", "CheckSystem", "Check the CPU load"),
        query("check_process", "CheckSystem", "Check processes"),
        query("check_drivesize", "CheckDisk", "Check disk space"),
        query("filter_perf", "CheckHelpers", "Filter performance data"),
      ]),
      "/api/v2/aliases": jsonResponse([
        alias("alias_disk", "CheckExternalScripts", "Alias for: check_drivesize"),
        alias(
          "alias_top_memory_users",
          "CheckExternalScripts",
          "Alias for: filter_perf sort=normal limit=5 command=check_process arguments warn=working_set > 3G",
        ),
        // Stands for a script the catalog does not know: no tags, own module.
        alias("alias_mine", "CheckExternalScripts", "Alias for: my_script $ARG1$"),
      ]),
      "/api/v2/modules": jsonResponse([
        moduleFixture("CheckSystem", "check"),
        moduleFixture("CheckDisk", "check"),
        moduleFixture("CheckHelpers", "check"),
        // Loaded under an alias, which is what its queries report.
        moduleFixture("CheckExternalScripts", "script", "scripts"),
      ]),
    });
    renderWithProviders(<Queries />);

    const row = (name: string) => within(screen.getByText(name).closest("tr")!);
    await screen.findByText("alias_disk");
    expect(row("alias_disk").getByRole("button", { name: "Disk" })).toBeInTheDocument();
    expect(row("alias_top_memory_users").getByRole("button", { name: "Processes" })).toBeInTheDocument();
    expect(row("alias_mine").queryByRole("button")).not.toBeInTheDocument();

    const tags = within(screen.getByRole("group", { name: "Query tags" }));
    await userEvent.click(tags.getByRole("button", { name: "Disk (2)" }));
    expect(screen.getByText("alias_disk")).toBeInTheDocument();
    expect(screen.getByText("check_drivesize")).toBeInTheDocument();
    expect(screen.queryByText("alias_top_memory_users")).not.toBeInTheDocument();
  });
});
