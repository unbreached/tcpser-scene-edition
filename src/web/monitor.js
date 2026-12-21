/* Per-line timeline and passive PETSCII display. Frames are fetched separately
 * from the status stream and never retained as traffic/history. */
"use strict";
window.createMonitor = function ({ $, span, timeOf, fmtDur, b64, GFX }) {
  const channel = $("channel"), canvas = $("screen");
  const ctx = canvas.getContext("2d"), bg = "#12134b";
  const colors = ["#080819","#fff","#d4575b","#85f9f4","#d179e5","#73e679","#393bc0","#fff277",
                  "#ef9358","#9c572d","#ff9087","#515471","#888ba7","#b8ff99","#9297ff","#cccee4"];
  const glyphs = ["─","♠","│","─","─","╮","╰","╯","│","╲","╱","╳","╱","╲","╱","╲",
                  "●","●","─","♥","│","╭","╳","○","♣","│","♦","┼","▒","│","π","◥"];
  function glyph(n, lower) {
    if (n >= 0xc0 && n < 0xe0) n -= 0x60;
    if (n === 0xff) return "π";
    if (n >= 0xe0) n -= 0x40;
    if (lower && n >= 65 && n <= 90) return String.fromCharCode(n + 32);
    if (lower && n >= 97 && n <= 122) return String.fromCharCode(n - 32);
    if (n >= 0x60 && n <= 0x7f) return glyphs[n - 0x60];
    if (n >= 0xa0) return GFX[n] || "▩";
    return ({92:"£", 94:"↑", 95:"←"})[n] || String.fromCharCode(n);
  }

  function draw(frame) {
    const text = b64(frame.text), attr = b64(frame.attr);
    if (text.length !== 1000 || attr.length !== 1000) throw new Error("Invalid display size");
    ctx.fillStyle = bg;
    ctx.fillRect(0, 0, canvas.width, canvas.height);
    ctx.font = "bold 16px monospace";
    ctx.textAlign = "center";
    ctx.textBaseline = "middle";
    let accessible = "";
    for (let i = 0; i < 1000; i++) {
      const x = (i % 40) * 16, y = Math.floor(i / 40) * 16;
      const ch = glyph(text[i], frame.lower);
      accessible += ch + (i % 40 === 39 ? "\n" : "");
      ctx.fillStyle = colors[attr[i] & 15];
      if (attr[i] & 16) { ctx.fillRect(x, y, 16, 16); ctx.fillStyle = bg; }
      if (ch === "─") ctx.fillRect(x, y + 7, 16, 2);
      else if (ch === "│") ctx.fillRect(x + 7, y, 2, 16);
      else if (ch !== " ") ctx.fillText(ch, x + 8, y + 9, 16);
    }
    canvas.setAttribute("aria-label", accessible.trim() || "Blank BBS screen");
    canvas.hidden = false;
    $("screen-state").hidden = true;
    $("screen-caption").textContent = "APPROXIMATE GLYPHS  ·  " + (frame.lower ? "MIXED CASE" : "UPPER / GRAPHICS") +
      "  ·  ROW " + (frame.y + 1) + "  COL " + (frame.x + 1);
  }
  let pending = null, key = null, latest = null;
  function clear(message = "") {
    if (pending) pending.abort();
    pending = key = null;
    if (!canvas.isConnected) return;
    ctx.clearRect(0, 0, canvas.width, canvas.height);
    canvas.hidden = true;
    canvas.setAttribute("aria-label", "BBS screen");
    $("screen-state").hidden = false;
    $("screen-state").textContent = message;
    $("screen-caption").textContent = "";
  }

  async function preview(d, line) {
    if (document.hidden) return clear();
    if (d.access === "viewer") return clear("Screen preview is available to operators only.");
    if (!d.screen_enabled) return clear("Preview is off. Enable --web-screen with a loopback console and an operator token.");
    if (line.direction === "outbound") return clear("Preview is available for incoming calls only.");
    if (line.state !== "connected") return clear("Waiting for an answered incoming call.");
    const id = line.id + "/" + line.call_id;
    if (id !== key) { clear("Reading BBS output…"); key = id; }
    if (d.demo) return draw(d.demo);
    if (pending || window.__TCPSER_SNAPSHOT__) return;
    const request = pending = new AbortController();
    const timeout = setTimeout(() => request.abort(), 4000);
    try {
      const response = await fetch("/api/screen/" + line.id, {cache:"no-store", signal:request.signal});
      const result = response.status === 200 ? await response.json() : null;
      if (pending !== request) return;
      if (!result || result.call_id !== line.call_id) return clear("Waiting for a current screen.");
      draw(result);
    } catch (e) {
      if (pending === request) clear("Screen unavailable. Retrying…");
    } finally {
      clearTimeout(timeout);
      if (pending === request) pending = null;
    }
  }

  const duration = (ms) => ms < 1000 ? ms + " MS" : ms < 60000 ? (ms / 1000).toFixed(2) + " S" : fmtDur(ms / 1000);
  function render(d) {
    latest = d;
    if (!d) { if (key || pending || !canvas.hidden) clear(); return; }
    const ids = d.lines.map((l) => l.id).join(",");
    if (channel.dataset.ids !== ids) {
      const previous = channel.value;
      channel.dataset.ids = ids;
      channel.replaceChildren(...d.lines.map((l) => new Option(l.id + " · " + (l.ip232 || l.device), l.id)));
      if (d.lines.some((l) => String(l.id) === previous)) channel.value = previous;
    }
    const l = d.lines.find((line) => String(line.id) === channel.value);
    const single = d.lines.length === 1;
    channel.hidden = channel.labels[0].hidden = single;
    $("single-device").hidden = !single;
    $("single-device").textContent = single ? l.ip232 || l.device : "";
    const list = $("timeline");
    list.replaceChildren();
    if (!l) return clear("Waiting for a modem.");
    $("signal").textContent = [l.state.toUpperCase(), l.peer, l.speed + " BAUD", "DCD " + (l.dcd ? "ON" : "OFF"),
      "DTR " + (l.dtr ? "ON" : "OFF")].filter(Boolean).join("  ·  ");
    $("monitor-policy").textContent = l.receive_only ? "RECEIVE ONLY" : "DIAL ENABLED";
    const events = l.timeline || [];
    const answer = events.find((e) => e.state === "connected");
    const dial = answer && answer.reason === "dial connected";
    $("latency").textContent = l.setup_ms == null ? "SETUP —" : (dial ? "DIAL TO CONNECT " : "RING TO ANSWER ") + duration(l.setup_ms);
    $("elapsed").textContent = l.state === "connected" ? "ONLINE " + fmtDur(l.session_s) : "";
    events.forEach((e, i) => {
      const row = document.createElement("li");
      const elapsed = i ? duration(events[i - 1].previous_ms) : "NOW";
      row.append(span("when", timeOf(e.time)), span("state", e.state.toUpperCase()),
                 span("duration", elapsed), span("why", e.reason.toUpperCase()));
      list.append(row);
    });
    $("timeline-note").textContent = events.length ? "NEWEST FIRST  ·  TIME SPENT IN EACH STATE" : "NO CONNECTIONS YET";
    preview(d, l);
  }
  channel.onchange = () => render(latest);
  document.addEventListener("visibilitychange", () => { if (latest) render(latest); });
  window.addEventListener("pagehide", () => { if (latest) clear(); });
  return render;
};
