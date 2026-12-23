import { describe, expect, it } from "vitest";
import { screen, waitFor } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import Logs from "./Logs";
import { authenticatedState, installFetchMock, jsonResponse, renderWithProviders } from "../test/test-utils";

const ENTRY = { date: "2026-01-02 10:00:00", file: "a.cpp", level: "error", line: 1, message: "boom" };

const mockLogs = (reset: () => Response) => {
  let cleared = false;
  installFetchMock({
    "/api/v2/logs/status": (req) => {
      expect(req.method).toBe("DELETE");
      const response = reset();
      cleared = response.ok;
      return response;
    },
    "/api/v2/logs": () => jsonResponse(cleared ? [] : [ENTRY]),
  });
};

describe("Logs", () => {
  it("clears the log", async () => {
    // The agent answers with an empty body.
    mockLogs(() => new Response(""));
    renderWithProviders(<Logs />, { preloadedState: authenticatedState });
    await screen.findByText("boom");
    await userEvent.click(screen.getByRole("button", { name: "Clear log" }));
    await waitFor(() => expect(screen.queryByText("boom")).toBeNull());
    expect(screen.queryByRole("alert")).toBeNull();
  });

  it("says so, and keeps the session, when the user may not clear the log", async () => {
    mockLogs(() => new Response("403 You're not allowed", { status: 403 }));
    const { store } = renderWithProviders(<Logs />, { preloadedState: authenticatedState });
    await screen.findByText("boom");
    await userEvent.click(screen.getByRole("button", { name: "Clear log" }));
    expect(await screen.findByText(/logs\.delete/)).toBeInTheDocument();
    expect(store.getState().auth.token).toBe("test-token");
    expect(screen.getByText("boom")).toBeInTheDocument();
  });
});
