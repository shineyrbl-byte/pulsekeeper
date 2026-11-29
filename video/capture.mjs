// Records the live dashboard (connected to the QNX 8.0 target) as one continuous session, with marks
// for each event, so the edit can be cut around what really happened. Run with the dashboard on :8080.
import { chromium } from "/Users/avishasrivastava/moss-and-moon/node_modules/playwright/index.mjs";
import { writeFileSync, mkdirSync, rmSync } from "node:fs";

const U = "http://localhost:8080";
const b = await chromium.launch({ channel: "chrome", headless: false });
const ctx = await b.newContext({ viewport: { width: 1440, height: 810 }, deviceScaleFactor: 1.3333, colorScheme: "dark" });
const p = await ctx.newPage();
await p.goto(U);
await p.waitForFunction(() => /QNX/.test(document.getElementById("platform").textContent), null, { timeout: 30000 });
const cmd = (c) => p.evaluate((c) => fetch("/cmd", { method: "POST", body: c }), c);
await cmd("stop"); await cmd("sim clear"); await cmd("clear");
await p.waitForTimeout(1500);
await cmd("stats reset");
await p.waitForTimeout(800);

rmSync("video/raw", { recursive: true, force: true });
mkdirSync("video/raw", { recursive: true });
const cdp = await ctx.newCDPSession(p);
const frames = [];
cdp.on("Page.screencastFrame", async (f) => {
  const name = `video/raw/f${String(frames.length).padStart(5, "0")}.jpg`;
  writeFileSync(name, Buffer.from(f.data, "base64"));
  frames.push({ name, t: f.metadata.timestamp });
  await cdp.send("Page.screencastFrameAck", { sessionId: f.sessionId }).catch(() => {});
});
await cdp.send("Page.startScreencast", { format: "jpeg", quality: 90, maxWidth: 1920, maxHeight: 1080, everyNthFrame: 1 });
const t0 = Date.now();
const marks = {};
const mark = (k) => { marks[k] = (Date.now() - t0) / 1000; console.log(k, marks[k]); };
const state = () => p.evaluate(() => document.getElementById("state").textContent);
const until = async (fn, ms) => { const s = Date.now(); while (Date.now() - s < ms) { if (await fn()) return true; await p.waitForTimeout(250); } return false; };
const click = async (sel) => { await p.locator(sel).click(); };

await p.waitForTimeout(1500);
mark("start");
await p.fill("#rateIn", "5");
await click('[data-cmd="start"]');
await p.waitForTimeout(14000);

mark("kill");
await click('[data-cmd="chaos kill-sensor"]');
await p.waitForTimeout(7000);

mark("block");
await click('[data-cmd="sim occlude"]');
await until(async () => (await state()) === "OCCLUSION", 150000);
mark("occlusion");
await p.waitForTimeout(5000);
await click('[data-cmd="clear"]');
await click('[data-cmd="sim clear"]');
await p.waitForTimeout(800);
await click('[data-cmd="start"]');
await p.waitForTimeout(6000);
await cmd("stats reset");
await p.waitForTimeout(1500);

mark("fifo");
await click('[data-cmd="chaos hog-fifo"]');
await p.waitForTimeout(17000);
mark("fifo_end");
await cmd("stats reset");
await p.waitForTimeout(2000);

mark("sporadic");
await click('[data-cmd="chaos hog-sporadic"]');
await p.waitForTimeout(14000);
mark("end");

await cdp.send("Page.stopScreencast");
marks.t0 = t0 / 1000;
writeFileSync("video/raw/frames.json", JSON.stringify(frames));
writeFileSync("video/marks.json", JSON.stringify(marks, null, 1));
const log = await p.evaluate(() => [...document.querySelectorAll("#log div")].map((d) => d.textContent));
writeFileSync("video/events.json", JSON.stringify(log, null, 1));
console.log("frames", frames.length);
await b.close();
