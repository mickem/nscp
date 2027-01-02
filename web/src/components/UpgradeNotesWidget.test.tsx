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

  it("asks before anything is fetched from outside the agent", async () => {
    const fetchMock = mockAgent("0.30.1 2026-12-01");
    renderWithProviders(<UpgradeNotesWidget />);

    expect(await screen.findByRole("button", { name: "Check for upgrade notes" })).toBeInTheDocument();
    expect(screen.getByText(/This agent runs 0\.30\.1\./)).toBeInTheDocument();
    expect(feedRequests(fetchMock)).toHaveLength(0);
  });

  it("counts the notes that concern the modules the agent runs", async () => {
    const fetchMock = mockAgent("0.30.1 2026-12-01");
    renderWithProviders(<UpgradeNotesWidget />);

    await userEvent.click(await screen.findByRole("button", { name: "Check for upgrade notes" }));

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

  it("remembers the answer in this browser", async () => {
    window.localStorage.setItem("nscp.upgradeNotes.allowed", "1");
    mockAgent("0.31.0 2027-01-01");
    renderWithProviders(<UpgradeNotesWidget />);

    expect(await screen.findByText(/no newer release has been published/)).toBeInTheDocument();
    expect(screen.queryByRole("button", { name: "Check for upgrade notes" })).not.toBeInTheDocument();
  });

  it("says so when the notes cannot be reached, and offers another try", async () => {
    window.localStorage.setItem("nscp.upgradeNotes.allowed", "1");
    let up = false;
    mockAgent("0.30.1", () => (up ? jsonResponse(sampleFeed) : new Response("gone", { status: 503 })));
    renderWithProviders(<UpgradeNotesWidget />);

    expect(await screen.findByText("nsclient.org answered 503.")).toBeInTheDocument();
    up = true;
    await userEvent.click(screen.getByRole("button", { name: "Try again" }));
    await waitFor(() => expect(screen.getByText(/0\.31\.0 is available/)).toBeInTheDocument());
  });

  it("renders nothing until the agent has reported its version", async () => {
    const fetchMock = installFetchMock({});
    const { container } = renderWithProviders(<UpgradeNotesWidget />);
    await waitFor(() => expect(fetchMock).toHaveBeenCalled());
    expect(container).toBeEmptyDOMElement();
  });
});
