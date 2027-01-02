import { expect, test } from "@playwright/test";
import fs from "node:fs";
import { loginViaSessionStorage, mockApi } from "./mock-api";
import { sampleFeed } from "../src/upgrades/testFeed";

// The feed is the one request the web UI makes outside the agent. Serve it
// here, and count the requests: none may leave before the reader asks.
// UPGRADE_FEED_FILE swaps in a real feed (docs/hooks/notes.py --json) to look
// at the page with the project's own notes.
const feed = process.env.UPGRADE_FEED_FILE
  ? JSON.parse(fs.readFileSync(process.env.UPGRADE_FEED_FILE, "utf8"))
  : sampleFeed;

test.beforeEach(async ({ page }) => {
  await mockApi(page);
  await loginViaSessionStorage(page);
});

test("asks before fetching the notes, then sums up what an upgrade changes", async ({ page }) => {
  let requests = 0;
  await page.route("https://nsclient.org/upgrades.json", async (route) => {
    requests++;
    expect(route.request().headers()["authorization"]).toBeUndefined();
    await route.fulfill({ json: feed, headers: { "access-control-allow-origin": "*" } });
  });

  await page.goto("/");
  const card = page.locator(".MuiCard-root", { hasText: "Upgrade notes" });
  await expect(card.getByRole("button", { name: "Check for upgrade notes" })).toBeVisible();
  expect(requests).toBe(0);

  await card.getByRole("button", { name: "Check for upgrade notes" }).click();
  await expect(card.getByText(/is available; this agent runs/)).toBeVisible();
  expect(requests).toBe(1);

  await card.getByRole("button", { name: /Review|Browse the notes/ }).click();
  await expect(page).toHaveURL(/\/upgrades$/);
  await expect(page.getByText(/^Showing \d+ of the \d+ upgrade notes between/)).toBeVisible();
  if (process.env.UPGRADE_SCREENSHOT_DIR) {
    await page.screenshot({ path: `${process.env.UPGRADE_SCREENSHOT_DIR}/page.png`, fullPage: false });
    await page.locator(".MuiAccordionSummary-root").first().click();
    await page.screenshot({ path: `${process.env.UPGRADE_SCREENSHOT_DIR}/open.png`, fullPage: false });
    await page.goto("/");
    await expect(card.getByText(/is available; this agent runs/)).toBeVisible();
    await card.scrollIntoViewIfNeeded();
    await page.screenshot({ path: `${process.env.UPGRADE_SCREENSHOT_DIR}/dashboard.png`, fullPage: true });
  }
});
