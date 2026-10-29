"use strict";

const { chromium } = require("playwright");
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const { pathToFileURL } = require("node:url");
const projects = path.resolve(__dirname, "..");
const names = ["project-dpdk-rdma-gateway", "project-network-acceleration-portfolio"];
const output = path.join(projects, "tests/results/learning");

(async () => {
  fs.mkdirSync(output, { recursive: true });
  const browser = await chromium.launch({ channel: process.env.LEARNING_BROWSER_CHANNEL || "chrome", headless: true });
  const report = { browser: browser.version(), results: [] };
  try {
    for (const name of names) {
      const directory = path.join(projects, name, "docs/learning");
      const progressBefore = fs.readFileSync(path.join(directory, "progress.json"), "utf8");
      const data = JSON.parse(fs.readFileSync(path.join(directory, "chapters.json"), "utf8"));
      for (const viewport of [{ width: 1440, height: 1100 }, { width: 390, height: 844 }]) {
        const context = await browser.newContext({ viewport });
        const page = await context.newPage();
        const errors = [];
        context.on("page", (tab) => tab.on("pageerror", (err) => errors.push(err.message)));
        page.on("pageerror", (err) => errors.push(err.message));
        page.on("request", (request) => { if (/^https?:/.test(request.url())) errors.push(`External request: ${request.url()}`); });
        await page.goto(pathToFileURL(path.join(directory, "index.html")).href);
        await page.locator("#single-step h2").waitFor();
        assert.equal(await page.locator("#previous").isDisabled(), true);
        await page.locator("#next").click();
        await page.waitForURL(/step-2$/);
        await page.locator("#previous").click();
        await page.waitForURL(/step-1$/);
        let steps = 0;
        for (const chapter of data.chapters) {
          await page.locator(`.chapter-link[href="#${chapter.id}-step-1"]`).click();
          for (let i = 0; i < chapter.steps.length; i++) {
            if (i) await page.locator("#next").click();
            await page.waitForFunction(({ title }) => document.querySelector("#single-step h2").textContent.endsWith(title), { title: chapter.steps[i].title });
            assert.equal(await page.locator("#single-step code").textContent().then((s) => s.includes(chapter.steps[i].source.anchor)), true);
            const overflow = await page.evaluate(() => document.documentElement.scrollWidth > innerWidth + 1);
            assert.equal(overflow, false, `${name}: viewport overflow`);
            const pixels = await page.locator("#path").evaluate((canvas) => {
              const bytes = canvas.getContext("2d").getImageData(0, 0, canvas.width, canvas.height).data;
              let colored = 0;
              for (let p = 0; p < bytes.length; p += 4) if (bytes[p + 3] && bytes[p + 1] > bytes[p] + 15) colored++;
              return colored;
            });
            assert.ok(pixels > 300, "Canvas has no highlighted path");
            const popupPromise = page.waitForEvent("popup");
            await page.locator("#single-step .code-label a").click();
            const source = await popupPromise;
            await source.waitForLoadState();
            assert.ok(await source.locator(":target code").textContent().then((s) => s.includes(chapter.steps[i].source.anchor)));
            await source.close();
            steps++;
          }
          assert.equal(await page.locator("#next").isDisabled(), true);
          await page.locator("#mode-all").click();
          assert.equal(await page.locator("#all-steps .step-body:visible").count(), chapter.steps.length);
          await page.locator("#mode-step").click();
          assert.equal(await page.locator("#all-steps").isHidden(), true);
          await page.locator("#quiz summary").first().click();
          assert.equal(await page.locator("#quiz details").first().getAttribute("open"), "");
        }
        await page.goto(pathToFileURL(path.join(directory, "index.html")).href + "#01-step-1");
        await page.locator("#single-step h2").waitFor();
        await page.evaluate(() => window.scrollTo(0, 0));
        await page.screenshot({ path: path.join(output, `${name}.${viewport.width}.png`) });
        assert.deepEqual(errors, [], "Browser errors");
        report.results.push({ project: name, viewport, steps, source_links: steps, canvas: "pass", layout: "pass", interactions: "pass", errors });
        console.log(`LEARNING_BROWSER_PASS project=${name} width=${viewport.width} steps=${steps} sources=${steps}`);
        await context.close();
      }
      assert.equal(fs.readFileSync(path.join(directory, "progress.json"), "utf8"), progressBefore);
    }
    report.progress_unchanged = true;
    fs.writeFileSync(path.join(output, "browser-check.json"), JSON.stringify(report, null, 2) + "\n");
  } finally {
    await browser.close();
  }
})().catch((error) => { console.error(error); process.exitCode = 1; });
