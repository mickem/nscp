import { describe, expect, it } from "vitest";
import { screen, waitFor } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import Discovery from "./Discovery";
import { installFetchMock, jsonResponse, renderWithProviders } from "../test/test-utils";

const probes = [
  {
    name: "pdh.counters",
    kind: "detail",
    description: "The performance (PDH) counters on this host",
    module: "CheckSystem",
    instance: "CheckSystem",
    url: "/api/v2/discovery/pdh.counters",
  },
];

const answer = {
  probe: "pdh.counters",
  module: "CheckSystem",
  instance: "CheckSystem",
  records: [
    { id: "\\Memory\\Available Bytes", object: "Memory", counter: "Available Bytes" },
    { id: "\\Processor\\% Processor Time", object: "Processor", counter: "% Processor Time" },
  ],
};

describe("Discovery", () => {
  it("lists each probe and runs it only when asked", async () => {
    const fetchMock = installFetchMock({
      "/api/v2/discovery": jsonResponse(probes),
      "/api/v2/discovery/pdh.counters": jsonResponse(answer),
    });
    renderWithProviders(<Discovery />);

    await waitFor(() => expect(screen.getByText("pdh.counters")).toBeInTheDocument());
    expect(screen.getByText("CheckSystem")).toBeInTheDocument();
    const ran = () =>
      fetchMock.mock.calls.filter(([input]) =>
        String(input instanceof Request ? input.url : input).includes("pdh.counters"),
      );
    expect(ran()).toHaveLength(0);

    await userEvent.click(screen.getByRole("button", { name: "Run" }));
    await waitFor(() => expect(screen.getByText("\\Memory\\Available Bytes")).toBeInTheDocument());
    expect(screen.getByText(/^2 records in \d+ ms/)).toBeInTheDocument();
    expect(ran()).toHaveLength(1);

    await userEvent.type(screen.getByRole("textbox", { name: "Filter records" }), "processor");
    expect(screen.queryByText("\\Memory\\Available Bytes")).not.toBeInTheDocument();
    expect(screen.getByText("1 of 2 records")).toBeInTheDocument();
  });

  it("says what to load when no module answers a probe", async () => {
    installFetchMock({ "/api/v2/discovery": jsonResponse([]) });
    renderWithProviders(<Discovery />);
    await waitFor(() => expect(screen.getByText(/No loaded module answers a probe/)).toBeInTheDocument());
  });

  it("explains a missing grant rather than failing", async () => {
    installFetchMock({ "/api/v2/discovery": new Response("403 Forbidden", { status: 403 }) });
    renderWithProviders(<Discovery />);
    await waitFor(() => expect(screen.getByText(/discovery\.run privilege/)).toBeInTheDocument());
  });

  it("shows why a probe failed", async () => {
    installFetchMock({
      "/api/v2/discovery": jsonResponse(probes),
      "/api/v2/discovery/pdh.counters": new Response("Probe failed: access denied", { status: 500 }),
    });
    renderWithProviders(<Discovery />);
    await waitFor(() => expect(screen.getByText("pdh.counters")).toBeInTheDocument());
    await userEvent.click(screen.getByRole("button", { name: "Run" }));
    await waitFor(() => expect(screen.getByText("Probe failed: access denied")).toBeInTheDocument());
  });

  it("asks the instance its card belongs to when a module is loaded twice", async () => {
    const sql = (instance: string) => ({
      name: "mssql.databases",
      kind: "detail",
      description: "Databases the saved login can see",
      module: "CheckMSSQL",
      instance,
      url: "/api/v2/discovery/mssql.databases",
    });
    const asked: string[] = [];
    installFetchMock({
      "/api/v2/discovery": jsonResponse([sql("CheckMSSQL"), sql("reporting")]),
      "/api/v2/discovery/mssql.databases": (req) => {
        const module = new URL(req.url, "http://localhost").searchParams.get("module") ?? "";
        asked.push(module);
        return jsonResponse({ probe: "mssql.databases", module: "CheckMSSQL", instance: module, records: [] });
      },
    });
    renderWithProviders(<Discovery />);

    await waitFor(() => expect(screen.getByText("as reporting")).toBeInTheDocument());
    const runs = screen.getAllByRole("button", { name: "Run" });
    expect(runs).toHaveLength(2);
    await userEvent.click(runs[1]);
    await waitFor(() => expect(asked).toEqual(["reporting"]));
  });

  it("warns that discovery finds next to nothing while CheckSystem is not loaded, and loads it", async () => {
    const fetchMock = installFetchMock({
      "/api/v2/discovery": jsonResponse([]),
      "/api/v2/modules": jsonResponse([{ id: "CheckSystem", name: "CheckSystem", loaded: false, enabled: false }]),
      "/api/v2/modules/CheckSystem/commands/load": jsonResponse("ok"),
      "/api/v2/modules/CheckSystem/commands/enable": jsonResponse("ok"),
    });
    renderWithProviders(<Discovery />);

    expect(await screen.findByText(/CheckSystem is not loaded/)).toBeInTheDocument();
    await userEvent.click(screen.getByRole("button", { name: "Load and enable" }));
    await waitFor(() =>
      expect(
        fetchMock.mock.calls.some(([input]) =>
          String(input instanceof Request ? input.url : input).endsWith("/modules/CheckSystem/commands/enable"),
        ),
      ).toBe(true),
    );
  });

  it("does not warn while CheckSystem is loaded", async () => {
    installFetchMock({
      "/api/v2/discovery": jsonResponse(probes),
      "/api/v2/modules": jsonResponse([{ id: "CheckSystem", name: "CheckSystem", loaded: true, enabled: true }]),
    });
    renderWithProviders(<Discovery />);
    expect(await screen.findByText("pdh.counters")).toBeInTheDocument();
    expect(screen.queryByText(/CheckSystem is not loaded/)).not.toBeInTheDocument();
  });
});
