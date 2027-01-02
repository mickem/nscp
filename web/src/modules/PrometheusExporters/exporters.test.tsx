import { describe, expect, it } from "vitest";
import { screen, waitFor, within } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { Settings } from "../../api/api";
import { authenticatedState, installFetchMock, jsonResponse, renderWithProviders } from "../../test/test-utils";
import ExportersEditor from "./ExportersEditor";
import { nameProblem, timeoutProblem, urlProblem } from "./exporters";

const T = "/settings/exporters/targets";

describe("exporter values", () => {
  it("holds a name to what the agent accepts", () => {
    expect(nameProblem("node")).toBeNull();
    expect(nameProblem("node_2-a")).toBeNull();
    expect(nameProblem("")).toMatch(/name/);
    expect(nameProblem("-node")).toMatch(/letters/);
    expect(nameProblem("a/b")).toMatch(/letters/);
    expect(nameProblem("default")).toMatch(/default/);
  });

  it("holds a URL to plain http without credentials", () => {
    expect(urlProblem("http://127.0.0.1:9100/metrics")).toBeNull();
    expect(urlProblem("http://[::1]:9100/metrics")).toBeNull();
    expect(urlProblem("https://127.0.0.1:9100/metrics")).toMatch(/https is not supported/);
    expect(urlProblem("http://user:pw@127.0.0.1/metrics")).toMatch(/credentials/);
    expect(urlProblem("127.0.0.1:9100")).toMatch(/http:\/\//);
  });

  it("holds a timeout to its range", () => {
    expect(timeoutProblem("")).toBeNull();
    expect(timeoutProblem("30")).toBeNull();
    expect(timeoutProblem("0")).toMatch(/1 to 300/);
    expect(timeoutProblem("301")).toMatch(/1 to 300/);
  });
});

describe("exporters editor", () => {
  const render = (stored: Settings[]) => {
    const writes: string[] = [];
    const settings = async (req: Request) => {
      const url = new URL(req.url, "http://localhost");
      if (req.method === "PUT") {
        const body = (await req.json()) as Settings;
        writes.push(`[${body.path}] ${body.key}=${body.value}`);
        return jsonResponse("");
      }
      if (req.method === "DELETE") {
        const path = decodeURIComponent(url.pathname.slice("/api/v2/settings".length));
        writes.push(`delete [${path}] ${url.searchParams.get("key") ?? ""}`);
        return jsonResponse("");
      }
      return jsonResponse(stored);
    };
    // A delete names its section in the URL.
    installFetchMock({
      "/api/v2/settings": settings,
      [`/api/v2/settings${T}`]: settings,
      [`/api/v2/settings${T}/slow`]: settings,
    });
    renderWithProviders(<ExportersEditor collectionPath={T} onExpertMode={() => {}} />, {
      preloadedState: authenticatedState,
    });
    return writes;
  };
  const dialog = () => within(screen.getByRole("dialog"));

  // What `nscp exporters add` writes is a line, and the list must show its URL.
  it("shows an exporter written as one line, and one written as a section", async () => {
    render([
      { path: T, key: "node", value: "http://127.0.0.1:9100/metrics" },
      { path: `${T}/slow`, key: "url", value: "http://127.0.0.1:9200/metrics" },
      { path: `${T}/slow`, key: "timeout", value: "30" },
    ]);
    const table = within(await screen.findByRole("table", { name: "Exporters" }));
    const rows = table.getAllByRole("row");
    expect(within(rows[1]).getByText("node")).toBeInTheDocument();
    expect(within(rows[1]).getByText("http://127.0.0.1:9100/metrics")).toBeInTheDocument();
    expect(within(rows[1]).getByText("10 s")).toBeInTheDocument();
    expect(within(rows[2]).getByText("http://127.0.0.1:9200/metrics")).toBeInTheDocument();
    expect(within(rows[2]).getByText("30 s")).toBeInTheDocument();
  });

  it("keeps a one-line exporter one line when its URL changes", async () => {
    const writes = render([{ path: T, key: "node", value: "http://127.0.0.1:9100/metrics" }]);
    await userEvent.click(await screen.findByRole("button", { name: "Edit node" }));
    const url = dialog().getByLabelText("Metrics URL");
    await userEvent.clear(url);
    await userEvent.type(url, "http://127.0.0.1:9101/metrics");
    await userEvent.click(dialog().getByRole("button", { name: "Save" }));
    await waitFor(() => expect(writes).toEqual([`[${T}] node=http://127.0.0.1:9101/metrics`]));
  });

  // A timeout needs a section; the line goes, so the name is not there twice.
  it("moves a one-line exporter to a section when it is given a timeout", async () => {
    const writes = render([{ path: T, key: "node", value: "http://127.0.0.1:9100/metrics" }]);
    await userEvent.click(await screen.findByRole("button", { name: "Edit node" }));
    await userEvent.type(dialog().getByLabelText("Timeout (seconds)"), "30");
    await userEvent.click(dialog().getByRole("button", { name: "Save" }));
    await waitFor(() =>
      expect(writes).toEqual([
        `delete [${T}] node`,
        `[${T}/node] url=http://127.0.0.1:9100/metrics`,
        `[${T}/node] timeout=30`,
      ]),
    );
  });

  it("deletes a section-form exporter as a section", async () => {
    const writes = render([
      { path: `${T}/slow`, key: "url", value: "http://127.0.0.1:9200/metrics" },
      { path: `${T}/slow`, key: "timeout", value: "30" },
    ]);
    await userEvent.click(await screen.findByRole("button", { name: "Delete slow" }));
    await userEvent.click(dialog().getByRole("button", { name: "Delete" }));
    await waitFor(() => expect(writes).toEqual([`delete [${T}/slow] `]));
  });

  it("adds an exporter from a preset as one line", async () => {
    const writes = render([]);
    await userEvent.click(await screen.findByRole("button", { name: "Add exporter" }));
    await userEvent.click(screen.getByText("windows_exporter"));
    expect(dialog().getByLabelText("Name")).toHaveValue("windows");
    await userEvent.click(dialog().getByRole("button", { name: "Save" }));
    await waitFor(() => expect(writes).toEqual([`[${T}] windows=http://127.0.0.1:9182/metrics`]));
  });

  it("refuses an https URL before it is saved", async () => {
    render([]);
    await userEvent.click(await screen.findByRole("button", { name: "Add exporter" }));
    await userEvent.click(screen.getByText("Another exporter"));
    await userEvent.type(dialog().getByLabelText("Name"), "kube");
    await userEvent.type(dialog().getByLabelText("Metrics URL"), "https://127.0.0.1:8443/metrics");
    expect(dialog().getByText(/https is not supported/)).toBeInTheDocument();
    expect(dialog().getByRole("button", { name: "Save" })).toBeDisabled();
  });
});
