import { describe, expect, it } from "vitest";
import { screen } from "@testing-library/react";
import SettingSwitchSections from "./SettingSwitchSections";
import { SettingsDescription } from "../api/api";
import { renderWithProviders } from "../test/test-utils";

const entry = (key: string, extra: Partial<SettingsDescription> = {}) =>
  ({ path: "/settings/system/facts", key, title: "", description: "", value: "true", ...extra }) as SettingsDescription;

// A switch for a key the agent takes from its environment cannot be saved, so
// it is shown as it is and says where the value comes from.
describe("SettingSwitchSections with a key overridden from the environment", () => {
  it("disables that switch, names the variable and leaves the others alone", () => {
    renderWithProviders(
      <SettingSwitchSections
        sections={[
          {
            owner: "CheckSystem",
            path: "/settings/system/facts",
            keys: [entry("os", { overridden_by: "NSCP_SETTINGS_SYSTEM_FACTS_OS" }), entry("hardware")],
          },
        ]}
      />,
    );

    expect(screen.getByRole("switch", { name: "os" })).toBeDisabled();
    expect(screen.getByText(/NSCP_SETTINGS_SYSTEM_FACTS_OS/)).toBeInTheDocument();
    expect(screen.getByRole("switch", { name: "hardware" })).not.toBeDisabled();
  });
});
