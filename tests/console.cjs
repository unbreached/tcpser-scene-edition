/* Optional live browser regression. With playwright-core on NODE_PATH and
 * Chrome installed, run node tests/console.cjs from the repository root.
 * Only talks to an isolated tcpser process on ephemeral loopback ports. */
const assert = require("node:assert/strict");
const { spawn } = require("node:child_process");
const { once } = require("node:events");
const fs = require("node:fs");
const net = require("node:net");
const os = require("node:os");
const path = require("node:path");
const { setTimeout: delay } = require("node:timers/promises");
const { chromium } = require("playwright-core");

const host = "127.0.0.1";
async function ports(count) {
  const sockets = [];
  try {
    while (sockets.length < count) {
      const sock = net.createServer().listen(0, host);
      sockets.push(sock);
      await once(sock, "listening");
    }
    return sockets.map((s) => s.address().port);
  } finally { sockets.forEach((s) => s.close()); }
}

async function test(page, url, modem) {
  const errors = [];
  page.on("pageerror", (e) => errors.push(e.stack || e.message));
  page.setDefaultTimeout(6000);
  await page.goto(url + "dashboard");
  await page.fill("#token", "View.1234");
  await page.keyboard.press("Enter");
  await page.locator("#link.live").waitFor();
  await page.locator("#lines .line").waitFor();
  assert.equal(await page.locator("body").innerText().then(s => s.includes(host)), false);
  assert.equal(await page.locator("#dashboard .act").count(), 0);
  await page.context().clearCookies();
  await page.locator("#login").waitFor();
  await page.goto(url);
  await page.fill("#token", "incorrect");
  await page.click("#login button");
  await page.getByText("Token not accepted.", { exact: false }).waitFor();
  await page.fill("#token", "Test.1234");
  await page.keyboard.press("Enter");
  await page.getByText("LIVE", { exact: true }).waitFor();
  assert.equal(page.url(), url);
  const hangup = page.getByRole("button", { name: "Hang up line 0" });
  await hangup.waitFor();
  await page.getByText("ONLINE", {exact:true}).first().waitFor();
  modem.write(Buffer.from("\x93\x1eTEST BBS", "latin1"));
  await page.keyboard.press("5");
  await page.locator('#screen[aria-label="TEST BBS"]').waitFor();
  await page.keyboard.press("1");
  assert.equal(await page.locator("#screen").getAttribute("aria-label"), "BBS screen");
  await page.keyboard.press("6");
  await page.locator("#link.live").waitFor();
  assert.equal(page.url(), url + "dashboard");
  assert.match(await page.locator("#online").innerText(), /ONLINE/i);
  assert.match(await page.locator("#line-heading").innerText(), /CURRENT CALL/i);
  assert.equal(await page.locator("time[data-duration]").count(), 1);
  assert.doesNotMatch(await page.locator("body").innerText(), /TEST BBS|127\.0\.0\.1/);
  await page.getByRole("link", {name:"Console"}).click();
  await hangup.waitFor();

  for (const width of [1250, 1024, 964, 900, 768, 600, 390, 320]) {
    await page.setViewportSize({ width, height: 800 });
    for (const id of ["status", "callers", "traffic", "security", "monitor"]) {
      await page.click('#tabs button[data-page="' + id + '"]');
      const overflow = await page.evaluate(() =>
        [document.documentElement, ...document.querySelectorAll(".chart, .cols, .scr, .rec, .tabs")]
          .filter((el) => el.offsetWidth && el.scrollWidth > el.clientWidth + 2)
          .map((el) => el.className));
      assert.deepEqual(overflow, [], id + " overflows at " + width + "px");
    }
  }

  await page.click('#tabs button[data-page="traffic"]');
  await page.locator("#feed").focus();
  assert.equal(await page.evaluate(() => document.activeElement.id), "feed");
  await page.click('#tabs button[data-page="status"]');
  await hangup.click();
  await page.click("#cancel");
  await hangup.waitFor();
  await page.keyboard.press("F8");
  await page.keyboard.press("y");
  await page.getByText("IDLE", { exact: true }).waitFor();
  await page.keyboard.press("5");
  await page.locator("#timeline").getByText("OPERATOR HANGUP", {exact:true}).waitFor();
  assert.equal(await page.locator("#screen").isVisible(), false);
  await page.keyboard.press("4");
  await page.click("#maintenance");
  await page.click("#cancel");
  await page.getByText("PAUSE CALLS", {exact:true}).waitFor();
  await page.click("#maintenance");
  await page.click("#accept");
  await page.getByText("MAINTENANCE ON", {exact:true}).first().waitFor();
  await page.click("#maintenance");
  await page.click("#accept");
  await page.getByText("PAUSE CALLS", {exact:true}).waitFor();
  await page.fill("#allow-ip", "192.0.2.7");
  await page.click("#allow-form button");
  await page.click("#accept");
  await page.locator("#allowlist button").click();
  await page.keyboard.press("Escape");
  await page.getByText("192.0.2.7", { exact: true }).waitFor();
  await page.click('#fkeys button[data-f="F12"]');
  await page.click("#accept");
  await page.getByText("Return to console").click();
  await page.locator("#token").waitFor();
  await page.fill("#token", "View.1234");
  await page.keyboard.press("Enter");
  await page.getByText("READ ONLY", { exact: true }).waitFor();
  await page.keyboard.press("5");
  await page.getByText("Screen preview is available to operators only.").waitFor();
  await page.keyboard.press("4");
  assert.equal(await page.locator("#allow-form").isVisible(), false);
  assert.equal(await page.locator("#maintenance").isVisible(), false);
  assert.equal(await page.locator("#allowlist button").count(), 0);
  assert.equal(await page.locator('[data-f="F9"]').isDisabled(), true);
  assert.deepEqual(errors, []);
}

async function main() {
  const browser = await chromium.launch({ channel: "chrome", headless: true });
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), "tcpser-ui-"));
  const peers = [];
  let server;
  try {
    const [web, modem, caller] = await ports(3);
    const stats = path.join(dir, "stats");
    fs.writeFileSync(stats, "history=192.0.2.120,1730803900,1730807900,4000,3,356,280\n");
    server = spawn(path.resolve("./tcpser"),
      ["-v", modem, "-p", caller, "-H", web, "--web-screen", "--listen-bind", host, "-i", "S0=1", "-Y", stats],
      { cwd: dir, env: { PATH: process.env.PATH, TCPSER_DASH_TOKEN: "Test.1234", TCPSER_DASH_VIEW_TOKEN: "View.1234" }, stdio: "inherit" });
    for (const port of [modem, caller]) {
      for (let i = 0; ; i++) {
        const sock = net.connect(port, host);
        try {
          await once(sock, "connect");
          peers.push(sock);
          sock.resume();
          break;
        } catch (e) {
          if (e.code !== "ECONNREFUSED" || i >= 50 || server.exitCode !== null) throw e;
          await delay(100);
        }
      }
    }
    await test(await browser.newPage(), "http://" + host + ":" + web + "/", peers[0]);
    const [demoPort] = await ports(1);
    const demo = spawn(path.resolve("./tcpser"), ["demo", "-H", demoPort], {cwd:dir});
    try {
      await once(demo.stderr, "data");
      const sample = await browser.newPage({ viewport:{ width:390, height:844 } });
      const requests = [];
      sample.on("request", r => { if (r.url().includes("/api/")) requests.push(r.url()); });
      await sample.goto("http://" + host + ":" + demoPort + "/");
      await sample.getByText("DEMO", {exact:true}).waitFor();
      await sample.keyboard.press("5");
      await sample.locator("#screen").waitFor();
      assert.equal(await sample.locator("#channel").isVisible(), false);
      assert.equal(await sample.locator("#channel option").count(), 1);
      assert.equal(await sample.locator("#lines .line").count(), 1);
      await sample.keyboard.press("4");
      assert.equal(await sample.locator("#allow-form").isVisible(), false);
      assert.equal(await sample.locator("#maintenance").isVisible(), false);
      await sample.addInitScript(() => {
        window.tones = 0;
        const create = AudioContext.prototype.createOscillator;
        AudioContext.prototype.createOscillator = function () { window.tones++; return create.call(this); };
      });
      await sample.clock.install();
      await sample.clock.pauseAt(new Date(Date.now() + 5000));
      await sample.locator(".dashboard-link").click();
      await sample.locator("#lines .line").first().waitFor();
      const panel = () => sample.locator("nav [aria-pressed=true]").textContent();
      assert.equal(await panel(), "Calls");
      await sample.click("#idle-preview");
      assert(await sample.isVisible("#attract"));
      assert.equal(await sample.locator("#attract canvas").getAttribute("width"), "192");
      await sample.keyboard.press("Escape");
      assert.equal(await sample.evaluate(() => document.activeElement.id), "idle-preview");
      await sample.keyboard.press("i");
      assert(await sample.isVisible("#attract"));
      await sample.keyboard.press("Escape");
      await sample.click("#settings");
      assert.equal(await sample.isChecked("#sound"), false);
      assert.equal(await sample.evaluate(() => window.tones), 0);
      await sample.check("#sound");
      await sample.waitForFunction(() => window.tones > 0, null, {polling:50, timeout:3000});
      let tones = await sample.evaluate(() => window.tones);
      await sample.click("#preview");
      assert(await sample.isVisible("#attract"));
      await sample.keyboard.press("ArrowRight");
      assert.equal(await sample.isVisible("#attract"), false);
      assert.equal(await panel(), "Calls");
      await sample.selectOption("#interval", "10");
      await sample.keyboard.press("Tab");
      await sample.clock.fastForward(11000);
      assert.equal(await panel(), "Callers");
      await sample.click("#rotation");
      assert.equal(await sample.locator("time[data-duration]").count(), 1);
      const duration = await sample.locator("time[data-duration]").first().textContent();
      await sample.clock.fastForward(11000);
      assert.equal(await panel(), "Callers");
      assert.notEqual(await sample.locator("time[data-duration]").first().textContent(), duration);
      // One modem hangs up before the next gate, ring and answer.
      for (const [advance, state] of [[22000,"Ready"], [8000,"Gate"], [3000,"Ringing"], [4000,"Online"]]) {
        await sample.clock.fastForward(advance);
        assert.equal(await sample.locator("#online").textContent(), state);
        assert.equal(await sample.locator("#lines .line").count(), 1);
        assert.equal(await sample.locator("time[data-duration]").count(), state === "Online" ? 1 : 0);
        assert.equal(await sample.isVisible("#attract"), false);
        const count = await sample.evaluate(() => window.tones);
        if (state === "Gate") assert.equal(count, tones);
        else assert(count > tones, "No audio on " + state);
        tones = count;
        if (state === "Ready") {
          const line = await sample.locator("#lines").innerText();
          assert.match(line, /WAITING FOR A CALLER/i);
          assert.match(line, /LAST 2S AGO/i);
          await sample.clock.fastForward(3000);
          assert(await sample.isVisible("#attract"));
        }
      }
      assert.equal(await sample.locator("time[data-duration]").textContent(), "00:00:02");
      await sample.keyboard.press("ArrowRight");
      assert.equal(await panel(), "Security");
      await sample.keyboard.press("ArrowRight");
      assert.equal(await panel(), "Events");
      await sample.keyboard.press("ArrowRight");
      assert.equal(await panel(), "Daily");
      for (const days of [7,30,90]) {
        await sample.selectOption("#range", String(days));
        assert.equal(await sample.locator("#graph g").count(), days);
      }
      assert.match(await sample.locator("#records").innerText(), /LINE USE TODAY/i);
      for (const [width, height] of [[320,640],[390,844],[768,1024],[800,600],[834,1112],[1366,768],[1920,1080]]) {
        await sample.setViewportSize({width,height});
        for (const tab of await sample.locator("nav button").all()) {
          await tab.click();
          const fits = await sample.evaluate(() => {
            const doc = document.documentElement;
            return doc.scrollWidth <= innerWidth && (innerWidth < 760 || doc.scrollHeight <= innerHeight)
              && [...document.querySelectorAll(".panel, .record, .line, .legend, footer")].every(e =>
                e.scrollWidth <= e.clientWidth+1 && e.scrollHeight <= e.clientHeight+1);
          });
          assert(fits, "Dashboard overflow at " + width + "px on " + await panel());
        }
      }
      await sample.click("#idle-preview");
      assert.equal(await sample.locator("#attract canvas").getAttribute("width"), "320");
      await sample.keyboard.press("Escape");
      // Headless Chrome can decline native full screen. Both paths should
      // present the dashboard, hide idle controls and allow a keyboard exit.
      await sample.keyboard.press("f");
      await sample.waitForSelector("body.presenting", {timeout:3000});
      await sample.clock.fastForward(4000);
      assert.equal(await sample.locator("body.quiet").count(), 1);
      await sample.keyboard.press("f");
      await sample.waitForSelector("body.presenting", {state:"detached",timeout:3000});
      assert.deepEqual(requests, []);
    } finally {
      if (demo.exitCode === null) { demo.kill(); await once(demo, "exit"); }
    }
    console.log("Console and dashboard sign-in, layout, rotation, actions and sign-out passed.");
  } finally {
    peers.forEach((s) => s.destroy());
    if (server && server.exitCode === null && server.pid) {
      server.kill("SIGTERM");
      await once(server, "exit");
    }
    await browser.close();
    fs.rmSync(dir, { recursive: true, force: true });
  }
}
main().catch((e) => { console.error(e); process.exitCode = 1; });
