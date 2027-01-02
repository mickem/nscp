import { expect, test, type Locator } from "@playwright/test";
import { loginViaSessionStorage, mockApi } from "./mock-api";

test.beforeEach(async ({ page }) => {
  await mockApi(page);
  await loginViaSessionStorage(page);
});

test("renders every widget the metrics contain data for", async ({ page }) => {
  await page.goto("/");

  await expect(page.getByText("CPU Load")).toBeVisible();
  await expect(page.getByText("Memory Usage")).toBeVisible();
  await expect(page.getByText("Disk Space")).toBeVisible();
  await expect(page.getByText("System Info")).toBeVisible();
  await expect(page.getByText("Tags", { exact: true })).toBeVisible();
});

test("draws real SVG charts for CPU and memory", async ({ page }) => {
  await page.goto("/");

  const cpuCard = page.locator(".MuiCard-root", { hasText: "CPU Load" });
  await expect(cpuCard.locator("svg").first()).toBeVisible();
  // The chart legend proves the series were wired up, not just an empty svg.
  await expect(cpuCard.getByText("Kernel time (%)")).toBeVisible();
  await expect(cpuCard.getByText("User time (%)")).toBeVisible();

  const memCard = page.locator(".MuiCard-root", { hasText: "Memory Usage" });
  await expect(memCard.locator("svg").first()).toBeVisible();
  await expect(memCard.getByText("Memory (%)")).toBeVisible();
});

test("shows system info values from the metrics API", async ({ page }) => {
  await page.goto("/");

  const infoCard = page.locator(".MuiCard-root", { hasText: "System Info" });
  await expect(infoCard.getByRole("row", { name: /Uptime 3d 2:07/ })).toBeVisible();
  await expect(infoCard.getByRole("row", { name: /Processes 214/ })).toBeVisible();
  await expect(infoCard.getByRole("row", { name: /Worker jobs 7/ })).toBeVisible();
});

test("shows the disk usage bar with formatted sizes", async ({ page }) => {
  await page.goto("/");

  const diskCard = page.locator(".MuiCard-root", { hasText: "Disk Space" });
  await expect(diskCard.getByText("C:", { exact: true })).toBeVisible();
  await expect(diskCard.getByText("60%")).toBeVisible();
  await expect(diskCard.getByText("60.0 GB used · 40.0 GB free · 100.0 GB total")).toBeVisible();
  await expect(diskCard.getByRole("progressbar")).toBeVisible();
});

test("shows the system health and the failing checks", async ({ page }) => {
  await page.goto("/");

  const card = page.locator(".MuiCard-root", { hasText: "System health" });
  await expect(card.getByText("1 of 3 checks failing, for 5m.")).toBeVisible();
  // The name shares its cell with the command it stands for.
  const row = card.getByRole("row", { name: /data-disk/ });
  await expect(row.getByRole("cell", { name: "data-disk check_drivesize drive=D:" })).toBeVisible();
  await expect(row.getByRole("cell", { name: "D: 97% used", exact: true })).toBeVisible();
});

test("shows the latest failed checks", async ({ page }) => {
  await page.goto("/");

  const card = page.locator(".MuiCard-root", { has: page.getByText("Failed checks", { exact: true }) });
  await expect(card.getByText("check_drivesize", { exact: true })).toBeVisible();
  await expect(card.getByText("CRITICAL C: 92% used")).toBeVisible();
  await card.getByRole("link", { name: "Show all" }).click();
  await expect(page).toHaveURL(/\/failures$/);
});

test("shows host tags as chips", async ({ page }) => {
  await page.goto("/");

  await expect(page.getByText("drives: C:,D:")).toBeVisible();
  await expect(page.getByText("os: windows")).toBeVisible();
});

test("offers the refresh rate selector with server-aware options", async ({ page }) => {
  await page.goto("/");

  await page.getByLabel("Refresh rate").click();
  const listbox = page.getByRole("listbox");
  await expect(listbox.getByRole("option", { name: "Off" })).toBeVisible();
  await expect(listbox.getByRole("option", { name: "10 seconds" })).toBeVisible();
  // The server reports a 10s collection interval, so faster rates are disabled
  // (their accessible name becomes the explanatory tooltip, so match by text).
  await expect(listbox.getByRole("option").filter({ hasText: "1 second" })).toBeDisabled();
  await expect(listbox.getByRole("option").filter({ hasText: "5 seconds" })).toBeDisabled();
  await expect(listbox.getByRole("option", { name: "1 minute" })).toBeEnabled();
});

test("keeps collecting graph history on other pages and for every disk", async ({ page }) => {
  let polls = 0;
  await mockApi(page, {
    "/api/v2/metrics": async (route) => {
      polls++;
      await route.fulfill({
        status: 200,
        contentType: "application/json",
        body: JSON.stringify({
          "system.cpu.total.kernel": 10 + (polls % 5),
          "system.cpu.total.user": 20 + (polls % 7),
          "system.refresh_interval": 1,
          "workers.refresh_interval": 1,
          "disk.io.C:.read_bytes_per_sec": 1000 * polls,
          "disk.io.C:.write_bytes_per_sec": 500,
          "disk.io.D:.read_bytes_per_sec": 2000 * polls,
          "disk.io.D:.write_bytes_per_sec": 700,
        }),
      });
    },
  });
  await page.goto("/");
  await page.getByLabel("Refresh rate").click();
  await page.getByRole("option", { name: "1 second" }).click();

  // Leave the dashboard: the metrics must still be polled and recorded.
  await page.locator("nav").getByText("Modules", { exact: true }).click();
  await expect(page).toHaveURL(/\/modules$/);
  const before = polls;
  await expect.poll(() => polls, { timeout: 10_000 }).toBeGreaterThanOrEqual(before + 3);

  await page.locator("nav").getByText("Dashboard", { exact: true }).click();
  // The line has a segment per recorded sample, so a line this long proves
  // the samples taken while away are drawn.
  const segments = (card: Locator) =>
    card
      .locator("path.MuiLineChart-line")
      .first()
      .evaluate((path) => (path.getAttribute("d") ?? "").split(/[CL]/).length - 1);
  const cpuCard = page.locator(".MuiCard-root", { hasText: "CPU Load" });
  await expect.poll(() => segments(cpuCard)).toBeGreaterThanOrEqual(3);

  // Switching disk shows the history recorded for it, not an empty graph.
  const diskCard = page.locator(".MuiCard-root", { hasText: "Disk I/O" });
  await expect.poll(() => segments(diskCard)).toBeGreaterThanOrEqual(3);
  await diskCard.getByLabel("Disk drive").click();
  await page.getByRole("option", { name: "D:" }).click();
  await expect(diskCard.getByRole("combobox")).toHaveText("D:");
  expect(await segments(diskCard)).toBeGreaterThanOrEqual(3);
});
