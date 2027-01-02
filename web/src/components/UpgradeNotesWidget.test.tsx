import { beforeEach, describe, expect, it } from "vitest";
import { screen, waitFor } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import UpgradeNotesWidget from "./UpgradeNotesWidget";
import { installFetchMock, jsonResponse, renderWithProviders } from "../test/test-utils";
import { resetUpgradeNotesConsent } from "../upgrades/useUpgradeNotes";
import { sampleFeed, sampleModules } from "../upgrades/testFeed";

function mockAgent(version: string, feed: Response | (() => Response) = jsonResponse(sampleFeed)) {
  return installFetchMock({
    "/api/v2/info/version": jsonResponse({ version }),
    "/api/v2/modules": jsonResponse(sampleModules),
    "/upgrades.json": feed,
  });
}

function feedRequests(fetchMock: ReturnType<typeof installFetchMock>) {
  return fetchMock.mock.calls.filter(([input]) =>
    String(input instanceof Request ? input.url : input).includes("upgrades.json"),
  );
}

describe("UpgradeNotesWidget", () => {
  beforeEach(() => {
    window.localStorage.clear();
    resetUpgradeNotesConsent();
  });

  it("fetches nothing from outside the agent once the reader has turned it off", async () => {
    window.localStorage.setItem("nscp.upgradeNotes.off", "1");
    const fetchMock = mockAgent("0.30.1 2026-12-01");
    renderWithProviders(<UpgradeNotesWidget />);

    expect(await screen.findByRole("button", { name: "Check for upgrade notes" })).toBeInTheDocument();
    expect(screen.getByText(/This agent runs 0\.30\.1\./)).toBeInTheDocument();
    expect(feedRequests(fetchMock)).toHaveLength(0);

    await userEvent.click(screen.getByRole("button", { name: "Check for upgrade notes" }));
    expect(await screen.findByText(/0\.31\.0 is available/)).toBeInTheDocument();
    expect(window.localStorage.getItem("nscp.upgradeNotes.off")).toBeNull();
  });

  it("fetches the notes unasked and counts those that concern the modules the agent runs", async () => {
    const fetchMock = mockAgent("0.30.1 2026-12-01");
    renderWithProviders(<UpgradeNotesWidget />);

    expect(await screen.findByText(/0\.31\.0 is available; this agent runs 0\.30\.1\./)).toBeInTheDocument();
    expect(screen.getByText(/3 upgrade notes concern the modules/)).toBeInTheDocument();
    expect(screen.getByText("1 action required")).toBeInTheDocument();
    expect(screen.getByText("1 to check")).toBeInTheDocument();
    expect(screen.getByText("1 security-relevant")).toBeInTheDocument();
    expect(screen.getByRole("button", { name: "Review" })).toBeInTheDocument();

    // The request carries neither the session nor where it came from.
    const [[input, init]] = feedRequests(fetchMock);
    expect(String(input)).toBe("https://nsclient.org/upgrades.json");
    expect(init).toMatchObject({ credentials: "omit", referrerPolicy: "no-referrer" });
    expect(new Headers(init?.headers).has("authorization")).toBe(false);
  });

  it("says so when the agent is on the newest release", async () => {
    mockAgent("0.31.0 2027-01-01");
    renderWithProviders(<UpgradeNotesWidget />);

    expect(await screen.findByText(/no newer release has been published/)).toBeInTheDocument();
    expect(screen.queryByRole("button", { name: "Check for upgrade notes" })).not.toBeInTheDocument();
  });

  it("says so when the notes cannot be reached, and offers another try", async () => {
    let up = false;
    mockAgent("0.30.1", () => (up ? jsonResponse(sampleFeed) : new Response("gone", { status: 503 })));
    renderWithProviders(<UpgradeNotesWidget />);

    expect(await screen.findByText("nsclient.org answered 503.")).toBeInTheDocument();
    up = true;
    await userEvent.click(screen.getByRole("button", { name: "Try again" }));
    await waitFor(() => expect(screen.getByText(/0\.31\.0 is available/)).toBeInTheDocument());
  });

  it("does not pass off a module list it was refused as an agent that runs nothing", async () => {
    installFetchMock({
      "/api/v2/info/version": jsonResponse({ version: "0.30.1" }),
      "/api/v2/modules": new Response("403 You are not authorized", { status: 403 }),
      "/upgrades.json": jsonResponse(sampleFeed),
    });
    renderWithProviders(<UpgradeNotesWidget />);

    expect(
      await screen.findByText(
        /It has 3 upgrade notes in total; which modules this agent runs is not available to you\./,
      ),
    ).toBeInTheDocument();
    expect(screen.getByText("1 action required")).toBeInTheDocument();
    expect(screen.queryByText(/concern the modules this agent has enabled/)).not.toBeInTheDocument();
  });

  it("holds the count until the module list has arrived", async () => {
    let release: (r: Response) => void = () => {};
    const modules = new Promise<Response>((resolve) => (release = resolve));
    const fetchMock = installFetchMock({
      "/api/v2/info/version": jsonResponse({ version: "0.30.1" }),
      "/api/v2/modules": () => modules,
      "/upgrades.json": jsonResponse(sampleFeed),
    });
    renderWithProviders(<UpgradeNotesWidget />);

    // The feed and the version are in; only the module list is outstanding.
    await waitFor(() => expect(feedRequests(fetchMock)).toHaveLength(1));
    expect(await screen.findByLabelText("Loading the upgrade notes")).toBeInTheDocument();
    expect(screen.queryByText(/upgrade notes? concerns?/)).not.toBeInTheDocument();
    expect(screen.queryByText(/None of its upgrade notes/)).not.toBeInTheDocument();

    release(jsonResponse(sampleModules));
    expect(await screen.findByText(/3 upgrade notes concern the modules/)).toBeInTheDocument();
  });

  it("renders nothing until the agent has reported its version", async () => {
    const fetchMock = installFetchMock({});
    const { container } = renderWithProviders(<UpgradeNotesWidget />);
    await waitFor(() => expect(fetchMock).toHaveBeenCalled());
    expect(container).toBeEmptyDOMElement();
  });
});
