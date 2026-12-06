import { describe, expect, it } from "vitest";
import { screen, waitFor } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { Route, Routes } from "react-router";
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
