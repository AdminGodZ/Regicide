import { expect, test, type Page } from "@playwright/test";

function watchErrors(page: Page) {
  const errors: string[] = [];
  page.on("pageerror", (e) => errors.push(e.message));
  page.on("console", (m) => m.type() === "error" && errors.push(m.text()));
  return errors;
}

test("the homepage renders without errors", async ({ page }) => {
  const errors = watchErrors(page);
  await page.goto("/");
  await expect(page.getByRole("heading", { level: 1 })).toHaveText("Regicide");
  await expect(page.getByRole("heading", { name: "936 games against the best. Not one lost." })).toBeVisible();
  for (const [name, won, drawn] of [["Cake", 0, 312], ["KingsRow", 1, 311], ["GuiNN", 23, 289]] as const) {
    await expect(page.getByRole("img", { name: `${name}: ${won} won, ${drawn} drawn, 0 lost` }).locator("i")).toHaveCount(312);
  }
  await expect(page.locator(".games i.w")).toHaveCount(24);
  await page.evaluate(() => document.fonts.ready);
  expect(await page.evaluate(() => document.fonts.check('1em "Grenze Gotisch Variable"'))).toBe(true);
  expect(errors).toEqual([]);
});

test("the page fits the screen without sideways scrolling", async ({ page }) => {
  await page.goto("/");
  const overflow = await page.evaluate(() => document.documentElement.scrollWidth - document.documentElement.clientWidth);
  expect(overflow).toBeLessThanOrEqual(0);
});

test("the replay plays by itself and can be stepped through", async ({ page }) => {
  await page.goto("/");
  const readout = page.locator("[data-readout]");
  await expect(readout).toHaveText(/Win 1 of 24|KingsRow plays 9-13|Regicide plays 23-18/, { timeout: 4000 });
  await page.getByRole("button", { name: "Pause" }).click();
  await page.getByRole("button", { name: "Back to the start" }).click();
  await expect(readout).toHaveText(/^Win 1 of 24/);
  await expect(page.locator('[data-piece]:not(.gone)')).toHaveCount(24);
  await page.getByRole("button", { name: "Next move" }).click();
  await expect(readout).toHaveText("KingsRow plays 9-13 (move 1)");
  await expect(page.locator('[data-square="13"]')).toHaveClass(/last/);
  await page.getByRole("button", { name: "Previous move" }).click();
  await expect(readout).toHaveText(/^Win 1 of 24/);
  await expect(page.getByRole("button", { name: "Play" })).toBeVisible();
  // Stepping back from a game's start shows the previous win's end; stepping on from there wraps to the first.
  await page.getByRole("button", { name: "Previous move" }).click();
  await expect(page.locator("[data-verdict]")).toHaveClass(/show/);
  await expect(page.locator("[data-verdict-note]")).toHaveText(/^Win 24 of 24/);
  await page.getByRole("button", { name: "Next move" }).click();
  await expect(readout).toHaveText(/^Win 1 of 24/);
});

test("with reduced motion the board shows the final position and stays still", async ({ browser }) => {
  const context = await browser.newContext({ reducedMotion: "reduce" });
  const page = await context.newPage();
  await page.goto("/");
  await expect(page.locator("[data-verdict]")).toHaveClass(/show/);
  await expect(page.locator("[data-readout]")).toHaveText("KingsRow plays 23-27 (move 30)");
  await expect(page.locator('[data-piece]:not(.gone)')).toHaveCount(10);
  await expect(page.locator(".p.k")).toHaveCount(2);
  await page.waitForTimeout(1500);
  await expect(page.locator("[data-readout]")).toHaveText("KingsRow plays 23-27 (move 30)");
  await context.close();
});

test("the page is dark whatever the visitor's scheme", async ({ page }) => {
  await page.emulateMedia({ colorScheme: "light" });
  await page.goto("/");
  const ground = await page.evaluate(() => getComputedStyle(document.body).backgroundColor);
  expect(ground).toBe("rgb(22, 10, 15)");
  await expect(page.locator("header button")).toHaveCount(0);
});

test("unknown addresses get the 404 page", async ({ page }) => {
  const response = await page.goto("/no-such-page");
  expect(response?.status()).toBe(404);
  await expect(page.getByRole("heading", { level: 1 })).toHaveText("Nothing on this square.");
});

test("the favicon is the logo", async ({ request }) => {
  const response = await request.get("/favicon.svg");
  expect(response.ok()).toBe(true);
  expect(response.headers()["content-type"]).toContain("image/svg+xml");
  expect(await response.text()).toContain("#f2364a");
});
