import { describe, expect, it, vi } from "vitest";
import { useState } from "react";
import { screen, waitFor } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import ProbeField from "./ProbeField";
import { installFetchMock, jsonResponse, renderWithProviders } from "../../test/test-utils";

function Harness({ onValue, initial = "", cacheKey }: { onValue?: (v: string) => void; initial?: string; cacheKey?: string }) {
  const [value, setValue] = useState(initial);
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
      cacheKey={cacheKey}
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

  it("asks again on the next open after a failure, rather than keeping it", async () => {
    let calls = 0;
    installFetchMock({
      "/api/v2/discovery/mysql.databases": () => {
        calls += 1;
        return calls === 1
          ? new Response("No loaded module CheckMySQL answers the probe mysql.databases", { status: 404 })
          : jsonResponse(answer);
      },
    });
    renderWithProviders(<Harness />);
    await userEvent.click(screen.getByRole("button", { name: "Open" }));
    expect(await screen.findByText(/No suggestions until CheckMySQL is loaded/)).toBeInTheDocument();
    await userEvent.keyboard("{Escape}");
    await userEvent.click(screen.getByRole("button", { name: "Open" }));
    expect(await screen.findByText("orders")).toBeInTheDocument();
    expect(calls).toBe(2);
    expect(screen.queryByText(/No suggestions/)).not.toBeInTheDocument();
  });

  it("shows every suggestion when opened over a value, and narrows once typed in", async () => {
    installFetchMock({ "/api/v2/discovery/mysql.databases": jsonResponse(answer) });
    renderWithProviders(<Harness initial="legacy_db" />);
    await userEvent.click(screen.getByRole("button", { name: "Open" }));
    expect(await screen.findByText("orders")).toBeInTheDocument();
    expect(screen.getByText("inventory")).toBeInTheDocument();
    const input = screen.getByRole("combobox", { name: "Database" });
    await userEvent.clear(input);
    await userEvent.type(input, "inv");
    expect(screen.queryByText("orders")).not.toBeInTheDocument();
    expect(screen.getByText("inventory")).toBeInTheDocument();
  });

  it("asks again once what it reads from has changed", async () => {
    let calls = 0;
    installFetchMock({
      "/api/v2/discovery/mysql.databases": () => {
        calls += 1;
        return jsonResponse(answer);
      },
    });
    const { rerender } = renderWithProviders(<Harness cacheKey="saved-1" />);
    await userEvent.click(screen.getByRole("button", { name: "Open" }));
    expect(await screen.findByText("orders")).toBeInTheDocument();
    await userEvent.keyboard("{Escape}");
    await userEvent.click(screen.getByRole("button", { name: "Open" }));
    expect(calls).toBe(1);
    await userEvent.keyboard("{Escape}");
    rerender(<Harness cacheKey="saved-2" />);
    await userEvent.click(screen.getByRole("button", { name: "Open" }));
    await waitFor(() => expect(calls).toBe(2));
  });
});
