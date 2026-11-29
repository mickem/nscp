import { describe, expect, it, vi } from "vitest";
import { screen, waitFor } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import PdhCounterPicker from "./PdhCounterPicker";
import { installFetchMock, jsonResponse, renderWithProviders } from "../test/test-utils";

const answer = {
  probe: "pdh.counters",
  module: "CheckSystem",
  records: [
    { id: "\\Memory\\Available Bytes", object: "Memory", counter: "Available Bytes" },
    { id: "\\Processor\\% Processor Time", object: "Processor", counter: "% Processor Time" },
  ],
};

describe("PdhCounterPicker", () => {
  it("lists the counters once and hands back a quoted counter argument", async () => {
    const fetchMock = installFetchMock({ "/api/v2/discovery/pdh.counters": jsonResponse(answer) });
    const onPick = vi.fn();
    renderWithProviders(<PdhCounterPicker onPick={onPick} />);

    await userEvent.click(screen.getByRole("button", { name: "Pick a counter" }));
    await waitFor(() => expect(screen.getByText("\\Processor\\% Processor Time")).toBeInTheDocument());
    await userEvent.click(screen.getByText("\\Processor\\% Processor Time"));
    expect(onPick).toHaveBeenCalledWith('"counter=\\\\Processor\\\\% Processor Time"');

    // Opening it again reuses the list rather than enumerating PDH again.
    // (The dialog hides the page from the accessibility tree until it has
    // finished closing.)
    const reopen = await screen.findByRole("button", { name: "Pick a counter" });
    await userEvent.click(reopen);
    await waitFor(() => expect(screen.getByText("\\Memory\\Available Bytes")).toBeInTheDocument());
    expect(fetchMock).toHaveBeenCalledTimes(1);
  });

  it("says why when the probe is not there", async () => {
    installFetchMock({
      "/api/v2/discovery/pdh.counters": new Response("No loaded module answers the probe pdh.counters", {
        status: 404,
      }),
    });
    renderWithProviders(<PdhCounterPicker onPick={vi.fn()} />);
    await userEvent.click(screen.getByRole("button", { name: "Pick a counter" }));
    await waitFor(() =>
      expect(screen.getByText(/No loaded module answers the probe pdh\.counters/)).toBeInTheDocument(),
    );
  });
});
