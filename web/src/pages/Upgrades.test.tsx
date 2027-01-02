import { beforeEach, describe, expect, it } from "vitest";
import { screen, within } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import Upgrades from "./Upgrades";
import { installFetchMock, jsonResponse, renderWithProviders } from "../test/test-utils";
import { resetUpgradeNotesConsent } from "../upgrades/useUpgradeNotes";
import { sampleFeed, sampleModules } from "../upgrades/testFeed";

function mockAgent(version: string) {
  return installFetchMock({
    "/api/v2/info/version": jsonResponse({ version }),
    "/api/v2/modules": jsonResponse(sampleModules),
    "/upgrades.json": jsonResponse(sampleFeed),
  });
}

describe("Upgrades", () => {
  beforeEach(() => {
    window.localStorage.clear();
    resetUpgradeNotesConsent();
  });

  it("fetches nothing once turned off, and says where the notes would come from", async () => {
    window.localStorage.setItem("nscp.upgradeNotes.off", "1");
    const fetchMock = mockAgent("0.30.1");
    renderWithProviders(<Upgrades />);

    expect(await screen.findByText(/downloaded by your browser/)).toBeInTheDocument();
    expect(fetchMock.mock.calls.some(([input]) => String(input).includes("upgrades.json"))).toBe(false);
  });

  it("lists the notes from the installed version to the newest release, for the agent's modules", async () => {
    mockAgent("0.30.1 2026-12-01");
    renderWithProviders(<Upgrades />);

    expect(
      await screen.findByText(/Showing 3 of the 3 upgrade notes between 0\.30\.1 and 0\.31\.0/),
    ).toBeInTheDocument();
    expect(screen.getByRole("heading", { name: "0.31.0" })).toBeInTheDocument();
    expect(screen.getByRole("heading", { name: "0.30.2" })).toBeInTheDocument();
    expect(screen.getByText(/check_cpu renames a keyword\./)).toBeInTheDocument();
    expect(screen.getByText("Action required")).toBeInTheDocument();
    // Behind the reader, and a module the agent does not run.
    expect(screen.queryByText("Already installed.")).not.toBeInTheDocument();
    expect(screen.queryByText("Graphite paths change.")).not.toBeInTheDocument();
  });

  it("renders a note's Markdown when it is opened, with links that leave in a new tab", async () => {
    mockAgent("0.30.1");
    renderWithProviders(<Upgrades />);

    await userEvent.click(await screen.findByRole("button", { name: /check_cpu renames a keyword/ }));
    const link = await screen.findByRole("link", { name: "reference" });
    expect(link).toHaveAttribute("href", "https://nsclient.org/reference/check/CheckSystem/");
    expect(link).toHaveAttribute("target", "_blank");
    expect(link).toHaveAttribute("rel", "noopener noreferrer");
  });

  it("narrows to what needs action, and widens to a different range", async () => {
    mockAgent("0.30.1");
    renderWithProviders(<Upgrades />);

    await userEvent.click(await screen.findByRole("switch", { name: "May need action only" }));
    expect(screen.queryByText(/The settings engine reports unknown keys/)).not.toBeInTheDocument();
    expect(screen.getByText(/NRPE hardening/)).toBeInTheDocument();

    await userEvent.click(screen.getByRole("combobox", { name: "to" }));
    await userEvent.click(within(screen.getByRole("listbox")).getByRole("option", { name: "0.30.2" }));
    expect(screen.queryByText(/check_cpu renames a keyword/)).not.toBeInTheDocument();
    expect(screen.getByText(/NRPE hardening/)).toBeInTheDocument();
  });

  it("lists every module's notes for a user who may not read the module list", async () => {
    installFetchMock({
      "/api/v2/info/version": jsonResponse({ version: "0.30.1" }),
      "/api/v2/modules": new Response("403 You are not authorized", { status: 403 }),
      "/upgrades.json": jsonResponse(sampleFeed),
    });
    renderWithProviders(<Upgrades />);

    expect(await screen.findByText(/Which modules this agent runs is not available to you/)).toBeInTheDocument();
    expect(screen.getByText(/check_cpu renames a keyword\./)).toBeInTheDocument();
    expect(screen.getByRole("switch", { name: "Include modules this agent does not run" })).toBeDisabled();
  });

  it("offers only versions the feed knows as a target, on an agent newer than all of them", async () => {
    // A build from main against the published feed, which has no unreleased notes.
    const published = { ...sampleFeed, versions: sampleFeed.versions.filter((v) => v.released) };
    installFetchMock({
      "/api/v2/info/version": jsonResponse({ version: "0.31.1 2027-02-01" }),
      "/api/v2/modules": jsonResponse(sampleModules),
      "/upgrades.json": jsonResponse(published),
    });
    renderWithProviders(<Upgrades />);

    expect(await screen.findByText(/Pick a version newer than the one you are upgrading from\./)).toBeInTheDocument();
    // The newest the feed has, never the installed version, which the menu does not offer.
    expect(screen.getByRole("combobox", { name: "to" })).toHaveTextContent("0.31.0");
    expect(screen.getByRole("combobox", { name: "Upgrading from" })).toHaveTextContent("0.31.1 (installed)");
  });

  it("stops fetching when the reader turns it off, and remembers that", async () => {
    mockAgent("0.30.1");
    renderWithProviders(<Upgrades />);

    await userEvent.click(await screen.findByRole("button", { name: "Stop downloading it in this browser" }));
    expect(await screen.findByRole("button", { name: "Check for upgrade notes" })).toBeInTheDocument();
    expect(window.localStorage.getItem("nscp.upgradeNotes.off")).toBe("1");
  });
});
