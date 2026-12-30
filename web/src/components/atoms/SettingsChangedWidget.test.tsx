import { describe, expect, it } from "vitest";
import { screen, waitFor } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import SettingsChangedWidget from "./SettingsChangedWidget";
import { SettingsReadOnly, SettingsStatus } from "../../api/api";
import { installFetchMock, jsonResponse, renderWithProviders } from "../../test/test-utils";

const FILE = "/etc/nsclient/nsclient.ini";
const PENDING = "/var/lib/nsclient/nsclient.ini.pending";

const status = (over: Partial<SettingsStatus> = {}): SettingsStatus => ({
  context: "ini:///etc/nsclient/nsclient.ini",
  type: "ini",
  has_changed: false,
  writable: true,
  ...over,
});

const readOnly: Partial<SettingsStatus> = {
  writable: false,
  read_only: {
    file: FILE,
    reason: "Permission denied (errno=13)",
    enable_command: "nscp settings --service-writable overlay",
  },
};

describe("SettingsChangedWidget", () => {
  it("says nothing on an agent that can save and has nothing to save", async () => {
    const fetchMock = installFetchMock({ "/api/v2/settings/status": jsonResponse(status()) });
    renderWithProviders(<SettingsChangedWidget />, { withRouter: false });

    await waitFor(() => expect(fetchMock).toHaveBeenCalled());
    expect(screen.queryByRole("alert")).not.toBeInTheDocument();
  });

  // An agent older than the field does not say whether it can save; taking
  // that for "cannot" would put the notice on every Windows agent.
  it("takes an agent that does not say for one that can save", async () => {
    installFetchMock({
      "/api/v2/settings/status": jsonResponse({ context: "x", type: "ini", has_changed: true }),
    });
    renderWithProviders(<SettingsChangedWidget />, { withRouter: false });

    expect(await screen.findByRole("button", { name: "Save and reload" })).toBeInTheDocument();
  });

  // Before the user has changed anything, so that the page of edits is not
  // how they find out.
  it("says up front that the agent may not write its configuration", async () => {
    installFetchMock({ "/api/v2/settings/status": jsonResponse(status(readOnly)) });
    renderWithProviders(<SettingsChangedWidget />, { withRouter: false });

    const alert = await screen.findByRole("alert");
    expect(alert).toHaveTextContent(FILE);
    expect(alert).toHaveTextContent("nscp settings --service-writable overlay");
  });

  it("stages the changes instead of saving, and does not reload", async () => {
    const refusal: SettingsReadOnly = {
      status: "read-only",
      message: `The agent may not write ${FILE}. The configuration was written to ${PENDING} instead: run 'nscp settings --apply-pending'.`,
      file: FILE,
      reason: "Permission denied (errno=13)",
      pending_file: PENDING,
      apply_command: "nscp settings --apply-pending",
      enable_command: "nscp settings --service-writable overlay",
    };
    const fetchMock = installFetchMock({
      "/api/v2/settings/status": jsonResponse(status({ ...readOnly, has_changed: true })),
      "/api/v2/settings/command": jsonResponse(refusal, { status: 409 }),
    });
    renderWithProviders(<SettingsChangedWidget />, { withRouter: false });

    await userEvent.click(await screen.findByRole("button", { name: "Stage for an administrator" }));

    expect(await screen.findByText(/nscp settings --apply-pending/)).toBeInTheDocument();
    // One command: the save. A reload would run the agent on a configuration
    // its file does not have, until the next restart takes it away again.
    const commands = fetchMock.mock.calls.filter(([input]) =>
      (input instanceof Request ? input.url : String(input)).includes("/settings/command"),
    );
    expect(commands).toHaveLength(1);
  });

  it("reminds of a staged configuration nobody has installed", async () => {
    installFetchMock({
      "/api/v2/settings/status": jsonResponse(
        status({ ...readOnly, pending: { file: PENDING, apply_command: "nscp settings --apply-pending" } }),
      ),
    });
    renderWithProviders(<SettingsChangedWidget />, { withRouter: false });

    const alert = await screen.findByRole("alert");
    expect(alert).toHaveTextContent(PENDING);
    expect(alert).toHaveTextContent("nscp settings --apply-pending");
  });
});
