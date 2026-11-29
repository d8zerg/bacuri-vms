// Observe the HTTPS handler on a workstation. The Qt scenario waits for each browser tab to close.
import assert from "node:assert/strict";
import { join } from "node:path";
import { renameSync, writeFileSync } from "node:fs";
import { chromium } from "playwright";

const { BACURI_TEST_HELP_ORIGIN: origin, BACURI_COMMAND_FILES: directory, BACURI_SITE_VERSION: version } = process.env;
assert(origin && directory && version);
const browser = await chromium.connectOverCDP(process.env.BACURI_BROWSER_CDP);
const context = browser.contexts()[0];
await context.addInitScript(() => {
  localStorage.setItem("bacuri.vms.help.language", "en");
  localStorage.setItem("bacuri.vms.help.theme", "light");
});

const visits = [];
for (const topic of ["article=sign-in", "article=start-monitoring", "code=camera_ptz_busy"]) {
  const opened = context.waitForEvent("page", { timeout: 45000 });
  if (!visits.length) writeFileSync(join(directory, "browser-ready"), "");
  const page = await opened;
  const expected = origin + "/help#lang=ru&theme=dark&" + topic;
  await page.waitForURL(expected);
  await page.getByRole("article").waitFor();
  const html = page.locator("html");
  assert.equal(await html.getAttribute("lang"), "ru");
  assert.equal(await html.getAttribute("data-workspace-theme"), "dark");
  assert((await page.getByRole("contentinfo").innerText()).includes(version));
  const heading = page.getByRole("heading", { level: 1 });
  const title = await heading.innerText();
  if (topic === "article=sign-in") {
    const search = page.getByRole("searchbox");
    await search.fill("камера в сети, запись отсутствует");
    await page.locator('main a[href*="article=recording-missing"]').first().focus();
    await page.keyboard.press("Enter");
    await page.waitForURL(/article=recording-missing/);
    await search.fill("camera_ptz_busy");
    await page.locator('main a[href*="article=ptz-busy"]').first().waitFor();
    await page.goto(origin + "/help#lang=ru&code=unknown_code");
    await page.waitForFunction(() => document.activeElement?.type === "search");
  }
  if (topic === "code=camera_ptz_busy") {
    assert.match(title, /другой оператор/);
    await page.getByRole("button", { name: "Настройки", exact: true }).click();
    await page.getByRole("radio", { name: "English" }).check();
    await page.getByRole("radio", { name: /light/i }).check();
    await page.keyboard.press("Escape");
    assert.equal(new URLSearchParams(new URL(page.url()).hash.slice(1)).get("code"), "camera_ptz_busy");
    assert.equal(await html.getAttribute("lang"), "en");
    assert.equal(await html.getAttribute("data-workspace-theme"), "light");
    assert.match(await heading.innerText(), /another operator/i);
    await page.screenshot({ path: join(directory, "ptz-article.png") });
  }
  await page.close();
  visits.push({ topic, title });
  const receipt = join(directory, "help-visit-" + visits.length);
  writeFileSync(receipt + ".tmp", expected);
  renameSync(receipt + ".tmp", receipt);
}
console.log(JSON.stringify({ browser: browser.version(), version, visits }, null, 2));
