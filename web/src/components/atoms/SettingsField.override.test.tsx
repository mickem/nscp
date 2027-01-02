import { describe, expect, it } from "vitest";
import { screen } from "@testing-library/react";
import SettingsField from "./SettingsField";
import { SettingsDescription } from "../../api/api";
import { installFetchMock, jsonResponse, renderWithProviders } from "../../test/test-utils";

const PATH = "/settings/NRPE/server";

function description(extra: Partial<SettingsDescription>): SettingsDescription {
  return {
    path: PATH,
    key: "allowed hosts",
    title: "Allowed hosts",
    description: "Who may connect",
    type: "string",
    value: "127.0.0.1",
    default_value: "127.0.0.1",
    is_advanced_key: false,
    is_sample_key: false,
    is_template_key: false,
    is_object: false,
    plugins: [],
    ...extra,
  } as SettingsDescription;
}

// A key the agent reads from NSCP_SETTINGS_...: the agent refuses to store a
// value for it, so the form shows what is in effect and does not offer an edit.
describe("SettingsField for a key overridden from the environment", () => {
  it("shows the value in effect read-only and names the variable", () => {
    installFetchMock({
      [`/api/v2/settings${PATH}`]: jsonResponse([{ path: PATH, key: "allowed hosts", value: "127.0.0.1" }]),
    });
    renderWithProviders(
      <SettingsField
        path={PATH}
        description={description({ value: "10.0.0.0/8", overridden_by: "NSCP_SETTINGS_NRPE_SERVER_ALLOWED_HOSTS" })}
      />,
    );

    const field = screen.getByRole("textbox");
    expect(field).toBeDisabled();
    expect(field).toHaveValue("10.0.0.0/8");
    expect(screen.getByText(/NSCP_SETTINGS_NRPE_SERVER_ALLOWED_HOSTS/)).toBeInTheDocument();
  });

  it("is an ordinary field when nothing overrides the key", () => {
    installFetchMock({
      [`/api/v2/settings${PATH}`]: jsonResponse([{ path: PATH, key: "allowed hosts", value: "127.0.0.1" }]),
    });
    renderWithProviders(<SettingsField path={PATH} description={description({})} />);

    expect(screen.getByRole("textbox")).not.toBeDisabled();
    expect(screen.queryByText(/environment variable/)).not.toBeInTheDocument();
  });
});
