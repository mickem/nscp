import { beforeEach, describe, expect, it } from "vitest";
import { screen, waitFor, within } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import MetricsLevelsWidget from "./MetricsLevelsWidget";
import { defaultLevel, groupMetricsLevels, levelOf, sectionLevel } from "../common/metricsLevels";
import { SettingsDescription } from "../api/api";
import { installFetchMock, jsonResponse, renderWithProviders } from "../test/test-utils";

const description = (over: Partial<SettingsDescription> = {}): SettingsDescription => ({
  path: "/settings/system/windows/metrics",
  key: "default",
  type: "string",
  title: "Metrics level",
  description: "How much of this module's metrics to publish.",
  value: "",
  default_value: "full",
  icon: "",
  is_advanced_key: false,
  is_object: false,
  is_sample_key: false,
  is_template_key: false,
  plugins: ["CheckSystem"],
  sample_usage: "",
  ...over,
});

const section = (key: string, over: Partial<SettingsDescription> = {}) =>
  description({
    key,
    title: `${key.toUpperCase()} METRICS`,
    description: `Level for system.${key}.`,
    default_value: "",
    ...over,
  });

const descriptions: SettingsDescription[] = [
  description(),
  section("network", { value: "summary" }),
  section("cpu"),
  description({ path: "/settings/disk/metrics", plugins: ["CheckDisk"], value: "off" }),
  section("io", { path: "/settings/disk/metrics", plugins: ["CheckDisk"], value: "full" }),
  // A `/metrics` section that is something else: CollectdClient's mappings.
  description({
    path: "/settings/collectd/client/metrics",
    key: "cpu-total",
    default_value: "derive:system.cpu.total.user",
    plugins: ["CollectdClient"],
  }),
  // Not a metrics section at all.
  description({ path: "/settings/system/windows", key: "default buffer length", default_value: "1h" }),
];

describe("levelOf", () => {
  it("reads a level the way the agent does", () => {
    expect(levelOf("full")).toBe("full");
    expect(levelOf(" Summary ")).toBe("summary");
    expect(levelOf("OFF")).toBe("off");
    expect(levelOf("true")).toBe("full");
    expect(levelOf("1")).toBe("full");
    expect(levelOf("no")).toBe("off");
    expect(levelOf("")).toBeNull();
    expect(levelOf("most")).toBeNull();
  });

  it("reads an unset default as its default, and a rejected one as full", () => {
    expect(defaultLevel(description())).toBe("full");
    expect(defaultLevel(description({ value: "summary" }))).toBe("summary");
    expect(defaultLevel(description({ value: "nonsense" }))).toBe("full");
  });

  it("reads an empty or rejected section value as inherit", () => {
    expect(sectionLevel(section("cpu"))).toBe("inherit");
    expect(sectionLevel(section("cpu", { value: "nonsense" }))).toBe("inherit");
    expect(sectionLevel(section("cpu", { value: "false" }))).toBe("off");
  });
});

describe("groupMetricsLevels", () => {
  it("takes every metrics section with a level for its default, and nothing else", () => {
    const sections = groupMetricsLevels(descriptions);
    expect(sections.map((s) => [s.owner, s.path])).toEqual([
      ["CheckDisk", "/settings/disk/metrics"],
      ["CheckSystem", "/settings/system/windows/metrics"],
    ]);
  });

  it("separates the default from the sections, which are sorted", () => {
    const [, system] = groupMetricsLevels(descriptions);
    expect(system.default.key).toBe("default");
    expect(system.sections.map((k) => k.key)).toEqual(["cpu", "network"]);
  });
});

describe("MetricsLevelsWidget", () => {
  beforeEach(() => {
    // Folded by default; the tests start from an open card.
    window.localStorage.setItem("nscp.collapsible.metrics.levels", "true");
  });

  it("shows each module's default and each section's level", async () => {
    installFetchMock({ "/api/v2/settings/descriptions": jsonResponse(descriptions) });
    renderWithProviders(<MetricsLevelsWidget />, { withRouter: false });

    const systemDefault = await screen.findByRole("group", { name: "CheckSystem default" });
    expect(within(systemDefault).getByRole("button", { name: "full" })).toHaveAttribute("aria-pressed", "true");
    // The default has no inherit: it is what the others inherit.
    expect(within(systemDefault).queryByRole("button", { name: "inherit" })).not.toBeInTheDocument();

    const cpu = screen.getByRole("group", { name: "CheckSystem cpu" });
    expect(within(cpu).getByRole("button", { name: "inherit" })).toHaveAttribute("aria-pressed", "true");
    const network = screen.getByRole("group", { name: "CheckSystem network" });
    expect(within(network).getByRole("button", { name: "summary" })).toHaveAttribute("aria-pressed", "true");

    const diskDefault = screen.getByRole("group", { name: "CheckDisk default" });
    expect(within(diskDefault).getByRole("button", { name: "off" })).toHaveAttribute("aria-pressed", "true");
    // Says what an inheriting section ends up at.
    expect(screen.getByText("inherits full")).toBeInTheDocument();

    expect(screen.queryByText("cpu-total")).not.toBeInTheDocument();
    expect(screen.queryByText("default buffer length")).not.toBeInTheDocument();
  });

  it("writes a level when one is picked", async () => {
    const fetchMock = installFetchMock({
      "/api/v2/settings/descriptions": jsonResponse(descriptions),
      "/api/v2/settings": jsonResponse("saved"),
    });
    renderWithProviders(<MetricsLevelsWidget />, { withRouter: false });

    const cpu = await screen.findByRole("group", { name: "CheckSystem cpu" });
    await userEvent.click(within(cpu).getByRole("button", { name: "summary" }));

    await waitFor(() => {
      expect(fetchMock.mock.calls.find(([input]) => (input as Request).method === "PUT")).toBeDefined();
    });
    const [request] = fetchMock.mock.calls.find(([input]) => (input as Request).method === "PUT") as [Request];
    expect(await request.clone().json()).toEqual({
      path: "/settings/system/windows/metrics",
      key: "cpu",
      value: "summary",
    });
  });

  it("writes an empty value to inherit", async () => {
    const fetchMock = installFetchMock({
      "/api/v2/settings/descriptions": jsonResponse(descriptions),
      "/api/v2/settings": jsonResponse("saved"),
    });
    renderWithProviders(<MetricsLevelsWidget />, { withRouter: false });

    const io = await screen.findByRole("group", { name: "CheckDisk io" });
    await userEvent.click(within(io).getByRole("button", { name: "inherit" }));

    await waitFor(() => {
      expect(fetchMock.mock.calls.find(([input]) => (input as Request).method === "PUT")).toBeDefined();
    });
    const [request] = fetchMock.mock.calls.find(([input]) => (input as Request).method === "PUT") as [Request];
    expect(await request.clone().json()).toEqual({ path: "/settings/disk/metrics", key: "io", value: "" });
  });

  it("does not write when the level already picked is clicked again", async () => {
    const fetchMock = installFetchMock({ "/api/v2/settings/descriptions": jsonResponse(descriptions) });
    renderWithProviders(<MetricsLevelsWidget />, { withRouter: false });

    const network = await screen.findByRole("group", { name: "CheckSystem network" });
    await userEvent.click(within(network).getByRole("button", { name: "summary" }));
    expect(fetchMock.mock.calls.find(([input]) => (input as Request).method === "PUT")).toBeUndefined();
  });

  // CheckProxmox: opt-in polling behind `[/settings/proxmox] metrics`, with
  // its levels in `[/settings/proxmox/metrics]` beside it.
  const proxmox = (gate: string): SettingsDescription[] => [
    description({
      path: "/settings/proxmox",
      key: "metrics",
      type: "bool",
      default_value: "false",
      value: gate,
      plugins: ["CheckProxmox"],
    }),
    description({ path: "/settings/proxmox/metrics", plugins: ["CheckProxmox"] }),
    section("node", { path: "/settings/proxmox/metrics", plugins: ["CheckProxmox"] }),
  ];
  const puts = async (fetchMock: ReturnType<typeof installFetchMock>) =>
    Promise.all(
      fetchMock.mock.calls
        .map(([input]) => input as Request)
        .filter((request) => request.method === "PUT")
        .map((request) => request.clone().json()),
    );

  it("shows a module that is not collecting metrics as off, whatever its level", async () => {
    installFetchMock({ "/api/v2/settings/descriptions": jsonResponse(proxmox("")) });
    renderWithProviders(<MetricsLevelsWidget />, { withRouter: false });

    const def = await screen.findByRole("group", { name: "CheckProxmox default" });
    expect(within(def).getByRole("button", { name: "off" })).toHaveAttribute("aria-pressed", "true");
    expect(within(def).getByRole("button", { name: "full" })).toHaveAttribute("aria-pressed", "false");
    // A section's level changes nothing until the module collects.
    const node = screen.getByRole("group", { name: "CheckProxmox node" });
    expect(within(node).getByRole("button", { name: "summary" })).toBeDisabled();
  });

  it("turns the module's metrics on when a level is picked", async () => {
    const fetchMock = installFetchMock({
      "/api/v2/settings/descriptions": jsonResponse(proxmox("")),
      "/api/v2/settings": jsonResponse("saved"),
    });
    renderWithProviders(<MetricsLevelsWidget />, { withRouter: false });

    const def = await screen.findByRole("group", { name: "CheckProxmox default" });
    await userEvent.click(within(def).getByRole("button", { name: "summary" }));

    await waitFor(async () => expect(await puts(fetchMock)).toHaveLength(2));
    expect(await puts(fetchMock)).toEqual([
      { path: "/settings/proxmox/metrics", key: "default", value: "summary" },
      { path: "/settings/proxmox", key: "metrics", value: "true" },
    ]);
  });

  it("turns the module's metrics off, keeping its level, when off is picked", async () => {
    const fetchMock = installFetchMock({
      "/api/v2/settings/descriptions": jsonResponse(proxmox("true")),
      "/api/v2/settings": jsonResponse("saved"),
    });
    renderWithProviders(<MetricsLevelsWidget />, { withRouter: false });

    const def = await screen.findByRole("group", { name: "CheckProxmox default" });
    expect(within(def).getByRole("button", { name: "full" })).toHaveAttribute("aria-pressed", "true");
    expect(
      within(screen.getByRole("group", { name: "CheckProxmox node" })).getByRole("button", { name: "summary" }),
    ).toBeEnabled();
    await userEvent.click(within(def).getByRole("button", { name: "off" }));

    await waitFor(async () => expect(await puts(fetchMock)).toHaveLength(1));
    expect(await puts(fetchMock)).toEqual([{ path: "/settings/proxmox", key: "metrics", value: "false" }]);
  });

  it("starts folded under its title", async () => {
    window.localStorage.removeItem("nscp.collapsible.metrics.levels");
    installFetchMock({ "/api/v2/settings/descriptions": jsonResponse(descriptions) });
    renderWithProviders(<MetricsLevelsWidget />, { withRouter: false });

    const header = await screen.findByRole("button", { name: "Metrics levels" });
    expect(header).toHaveAttribute("aria-expanded", "false");
    await userEvent.click(header);
    expect(await screen.findByRole("group", { name: "CheckSystem default" })).toBeInTheDocument();
  });

  it("renders nothing when no loaded module has metrics levels", async () => {
    installFetchMock({
      "/api/v2/settings/descriptions": jsonResponse([description({ path: "/settings/system/windows" })]),
    });
    const { container } = renderWithProviders(<MetricsLevelsWidget />, { withRouter: false });

    await waitFor(() => expect(container).toBeEmptyDOMElement());
  });
});
