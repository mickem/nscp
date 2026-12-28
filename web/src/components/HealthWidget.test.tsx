import { describe, expect, it } from "vitest";
import { screen, waitFor, within } from "@testing-library/react";
import HealthWidget from "./HealthWidget";
import { HealthCheck, SystemHealth } from "../api/api";
import { formatDuration } from "../common/formatDuration";
import { installFetchMock, jsonResponse, renderWithProviders } from "../test/test-utils";

const RESULTS = ["OK", "WARNING", "CRITICAL", "UNKNOWN"];

const check = (id: number, status: HealthCheck["status"], name: string, more: Partial<HealthCheck> = {}): HealthCheck => ({
  id,
  name,
  command: name,
  kind: "active",
  status,
  result: RESULTS[status],
  confirmed: true,
  previous_result: "OK",
  since: 1760000000,
  duration: 300,
  last_seen: 1760000290,
  age: 10,
  message: `${name} says so`,
  subject: "NRPEServer",
  arguments: [],
  ...more,
});

const health = (status: SystemHealth["status"], checks: HealthCheck[], more: Partial<SystemHealth> = {}) =>
  jsonResponse({
    enabled: true,
    state: status === 0 ? "ok" : "degraded",
    status,
    result: RESULTS[status],
    since: 1760000000,
    duration: 7200,
    revision: 4,
    counts: {
      total: checks.length + 3,
      ok: 3,
      warning: checks.filter((c) => c.status === 1).length,
      critical: checks.filter((c) => c.status === 2).length,
      unknown: checks.filter((c) => c.status === 3).length,
      pending: 0,
    },
    remove_after: 3600,
    max_entries: 1000,
    confirm: 1,
    dropped: 0,
    checks,
    ...more,
  });

describe("HealthWidget", () => {
  it("says that nothing is failing", async () => {
    installFetchMock({ "/api/v2/health": health(0, []) });
    renderWithProviders(<HealthWidget />);

    expect(await screen.findByText("System health")).toBeInTheDocument();
    expect(screen.getByText("Ok")).toBeInTheDocument();
    expect(screen.getByText("No check is failing (3 tracked), for 2h.")).toBeInTheDocument();
    expect(screen.queryByRole("table")).not.toBeInTheDocument();
    expect(screen.getByRole("link", { name: "Failed checks log" })).toHaveAttribute("href", "/failures");
  });

  it("does not claim that all is well before any check has run", async () => {
    installFetchMock({
      "/api/v2/health": health(0, [], { counts: { total: 0, ok: 0, warning: 0, critical: 0, unknown: 0, pending: 0 } }),
    });
    renderWithProviders(<HealthWidget />);
    expect(await screen.findByText("No check has run yet.")).toBeInTheDocument();
  });

  it("lists the failing checks with status, message and how long", async () => {
    installFetchMock({
      "/api/v2/health": health(2, [
        check(7, 2, "disk", { command: "check_drivesize", arguments: ["drive=c:"], message: "C: is full" }),
        check(9, 1, "check_cpu", { duration: 42 }),
      ]),
    });
    renderWithProviders(<HealthWidget />);

    expect(await screen.findByText("2 of 5 checks failing, for 2h.")).toBeInTheDocument();
    const rows = within(screen.getByRole("table", { name: "failing checks" })).getAllByRole("row");
    expect(rows).toHaveLength(2);
    expect(within(rows[0]).getByText("Critical")).toBeInTheDocument();
    expect(within(rows[0]).getByText("disk")).toBeInTheDocument();
    expect(within(rows[0]).getByText("check_drivesize drive=c:")).toBeInTheDocument();
    expect(within(rows[0]).getByText("C: is full")).toBeInTheDocument();
    expect(within(rows[0]).getByText("for 5m")).toBeInTheDocument();
    expect(within(rows[1]).getByText("Warning")).toBeInTheDocument();
    expect(within(rows[1]).getByText("for 42s")).toBeInTheDocument();
  });

  it("caps the list", async () => {
    const checks = Array.from({ length: 13 }, (_, i) => check(i, 1, `check_${i}`));
    installFetchMock({ "/api/v2/health": health(1, checks) });
    renderWithProviders(<HealthWidget />);
    expect(await screen.findByText("and 3 more")).toBeInTheDocument();
    expect(screen.getAllByRole("row")).toHaveLength(10);
  });

  it("renders nothing with tracking switched off", async () => {
    const fetchMock = installFetchMock({ "/api/v2/health": health(3, [], { enabled: false, state: "disabled" }) });
    const { container } = renderWithProviders(<HealthWidget />);
    await waitFor(() => expect(fetchMock).toHaveBeenCalled());
    await waitFor(() => expect(container).toBeEmptyDOMElement());
  });

  it("renders nothing on an agent without the endpoint", async () => {
    const fetchMock = installFetchMock({});
    const { container } = renderWithProviders(<HealthWidget />);
    await waitFor(() => expect(fetchMock).toHaveBeenCalled());
    await waitFor(() => expect(container).toBeEmptyDOMElement());
  });
});

describe("formatDuration", () => {
  it.each([
    [0, "0s"],
    [59, "59s"],
    [300, "5m"],
    [10800, "3h"],
    [172800, "2d"],
  ])("formats %i seconds as %s", (seconds, text) => {
    expect(formatDuration(seconds)).toEqual(text);
  });
});
