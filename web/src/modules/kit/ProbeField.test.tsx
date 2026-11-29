import { describe, expect, it, vi } from "vitest";
import { useState } from "react";
import { screen, waitFor } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import ProbeField from "./ProbeField";
import { installFetchMock, jsonResponse, renderWithProviders } from "../../test/test-utils";

function Harness({ onValue }: { onValue?: (v: string) => void }) {
  const [value, setValue] = useState("");
  return (
    <ProbeField
      label="Database"
      value={value}
      onChange={(v) => {
        setValue(v);
        onValue?.(v);
      }}
      probe="mysql.databases"
      module="CheckMySQL"
      detail={(r) => String(r.collation ?? "")}
    />
  );
}

const answer = {
  probe: "mysql.databases",
  module: "CheckMySQL",
  instance: "CheckMySQL",
  records: [
    { id: "orders", collation: "utf8mb4_general_ci" },
    { id: "inventory", collation: "latin1_swedish_ci" },
  ],
};

describe("ProbeField", () => {
  it("asks nothing until the list is opened, then offers what the probe found", async () => {
    const asked: string[] = [];
    const fetchMock = installFetchMock({
      "/api/v2/discovery/mysql.databases": (req) => {
        asked.push(new URL(req.url, "http://localhost").searchParams.get("module") ?? "");
        return jsonResponse(answer);
      },
    });
    const onValue = vi.fn();
    renderWithProviders(<Harness onValue={onValue} />);
    expect(fetchMock).not.toHaveBeenCalled();

    await userEvent.click(screen.getByRole("button", { name: "Open" }));
    expect(await screen.findByText("orders")).toBeInTheDocument();
    expect(screen.getByText("utf8mb4_general_ci")).toBeInTheDocument();
    expect(asked).toEqual(["CheckMySQL"]);

    await userEvent.click(screen.getByText("inventory"));
    await waitFor(() => expect(onValue).toHaveBeenLastCalledWith("inventory"));
    expect(screen.getByRole("combobox", { name: "Database" })).toHaveValue("inventory");

    // Opening it again does not ask again.
    await userEvent.click(screen.getByRole("button", { name: "Open" }));
    expect(asked).toHaveLength(1);
  });

  it("stays free text: a name the probe does not know can be typed", async () => {
    installFetchMock({ "/api/v2/discovery/mysql.databases": jsonResponse(answer) });
    renderWithProviders(<Harness />);
    const input = screen.getByRole("combobox", { name: "Database" });
    await userEvent.type(input, "not_there_yet");
    expect(input).toHaveValue("not_there_yet");
  });

  it("says why there are no suggestions when the module is not loaded", async () => {
    installFetchMock({
      "/api/v2/discovery/mysql.databases": new Response(
        "No loaded module CheckMySQL answers the probe mysql.databases",
        { status: 404 },
      ),
    });
    renderWithProviders(<Harness />);
    await userEvent.click(screen.getByRole("button", { name: "Open" }));
    expect(await screen.findByText(/No suggestions until CheckMySQL is loaded/)).toBeInTheDocument();
  });

  it("passes the agent's reason through when the probe fails", async () => {
    installFetchMock({
      "/api/v2/discovery/mysql.databases": new Response("Failed to connect to MySQL server 'db:3306': refused", {
        status: 500,
      }),
    });
    renderWithProviders(<Harness />);
    await userEvent.click(screen.getByRole("button", { name: "Open" }));
    expect(await screen.findByText(/No suggestions: Failed to connect to MySQL server 'db:3306'/)).toBeInTheDocument();
  });
});
