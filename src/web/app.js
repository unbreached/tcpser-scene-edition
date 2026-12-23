/* tcpser console client (5250-style). No dependencies.
 *   GET  /api/status            full snapshot
 *   GET  /api/events            SSE "status" events (same JSON)
 *   POST /api/line/<n>/hangup   hang up the caller on line n   (X-Requested-With: tcpser)
 *   POST /api/maintenance/on|off  pause or resume incoming calls
 *   POST /api/unblock           clear timed blocks
 *   POST /api/allow/<ip>        add an address to the allowlist (never blocked or rate limited)
 *   POST /api/unallow/<ip>      remove it again
 * Screens: F2 status, F3 callers, F4 traffic, F6 security, 5 monitor (keys 1-5).
 * Everything caller-derived is rendered with textContent, never innerHTML. */
(function () {
  "use strict";
  const $ = (id) => document.getElementById(id);
  const fmtBytes = (n) => n < 1024 ? n + "B" : n < 1048576 ? (n / 1024).toFixed(1) + "K" : (n / 1048576).toFixed(1) + "M";
  const fmtDur = (s) => { s = Math.max(0, s | 0); const h = (s / 3600) | 0, m = ((s % 3600) / 60) | 0, x = s % 60;
    return h ? `${h}:${String(m).padStart(2, "0")}:${String(x).padStart(2, "0")}` : `${String(m).padStart(2, "0")}:${String(x).padStart(2, "0")}`; };
  const fmtUp = (s) => { const d = (s / 86400) | 0, h = ((s % 86400) / 3600) | 0, m = ((s % 3600) / 60) | 0; return (d ? d + "D " : "") + String(h).padStart(2, "0") + ":" + String(m).padStart(2, "0"); };
  const timeOf = (iso) => { const d = new Date(iso); return isNaN(d) ? "--:--:--" : d.toLocaleTimeString([], { hour: "2-digit", minute: "2-digit", second: "2-digit", hour12: false }); };
  const dateOf = (iso) => { const d = new Date(iso); return isNaN(d) ? "" : d.toLocaleDateString(); };
  const PAGES = ["status", "callers", "traffic", "security", "monitor"];
  const PAGE_KEYS = { F2: "status", F3: "callers", F4: "traffic", F6: "security", "1": "status", "2": "callers", "3": "traffic", "4": "security", "5": "monitor" };

  let readOnly = false;
  let mode = "petscii", paused = false, lastData = null, frozen = null, pendingAsk = null, es = null, page = "status";

  // ---- per-browser preferences (phosphor, screen) -------------------------
  const PHOS = ["color", "green", "amber", "white"];   // "color" = the 5250 colour display (default)
  function pref(k, v) { try { if (v === undefined) return localStorage.getItem("tcpser." + k); localStorage.setItem("tcpser." + k, v); } catch (e) { return null; } return null; }
  function setPhosphor(p, save) { document.documentElement.setAttribute("data-phosphor", p); if (save) pref("palette", p); }
  { const p = pref("palette"); if (PHOS.includes(p)) setPhosphor(p, false); }

  // ---- screens -----------------------------------------------------------
  function showPage(p, save) {
    if (!PAGES.includes(p)) return;
    page = p;
    document.querySelectorAll(".page").forEach((el) => { el.hidden = el.dataset.page !== p; });
    document.querySelectorAll("#tabs button").forEach((b) => {
      b.classList.toggle("on", b.dataset.page === p);
      b.setAttribute("aria-pressed", String(b.dataset.page === p));
    });
    if (save && !window.__TCPSER_SNAPSHOT__) pref("page", p);
    if (lastData) render(lastData);
  }
  document.querySelectorAll("#tabs button").forEach((b) => { b.onclick = () => { showPage(b.dataset.page, true); msg(""); }; });

  // ---- message line ------------------------------------------------------
  function msg(text, cls) { const m = $("msg"); m.textContent = text || ""; m.className = "msgline" + (cls ? " " + cls : ""); }
  function ask(text, onYes) {
    pendingAsk = onYes;
    $("question").textContent = text;
    $("confirm").showModal();
  }
  function answer(yes) {
    const fn = pendingAsk;
    pendingAsk = null;
    $("confirm").close();
    if (yes && fn) fn();
  }
  $("accept").onclick = () => answer(true);
  $("cancel").onclick = () => answer(false);
  $("confirm").oncancel = () => answer(false);

  // ---- PETSCII rendering -------------------------------------------------
  const CTL = { 0x05: "WHT", 0x0d: "⏎", 0x0a: "␊", 0x0e: "LC", 0x8e: "UC", 0x11: "↓", 0x91: "↑", 0x1d: "→", 0x9d: "←", 0x12: "RVS", 0x92: "/RVS",
    0x13: "HOME", 0x93: "CLR", 0x14: "DEL", 0x94: "INS", 0x1c: "RED", 0x1e: "GRN", 0x1f: "BLU", 0x81: "ORG", 0x90: "BLK", 0x95: "BRN", 0x96: "LRD",
    0x97: "GR1", 0x98: "GR2", 0x99: "LGN", 0x9a: "LBL", 0x9b: "GR3", 0x9c: "PUR", 0x9e: "YEL", 0x9f: "CYN", 0x07: "BEL", 0x08: "BS", 0x09: "TAB", 0x1b: "ESC" };
  const GFX = { 0xa0: " ", 0xa6: "▒", 0xa7: "▕", 0xa9: "◤", 0xac: "▗", 0xad: "└", 0xae: "┐", 0xaf: "▂", 0xb0: "┌", 0xb1: "┴", 0xb2: "┬", 0xb3: "┤", 0xb4: "▎",
    0xb5: "▍", 0xb6: "▌", 0xb7: "▔", 0xb8: "▁", 0xb9: "▃", 0xba: "✓", 0xbb: "▖", 0xbc: "▝", 0xbd: "┘", 0xbe: "▘", 0xbf: "▚", 0xc0: "─", 0xdb: "┼", 0xdd: "│",
    0xde: "π", 0xdf: "◥", 0xa1: "▌", 0xa2: "▄", 0xa3: "▔", 0xa4: "▁", 0xa5: "▏", 0xa8: "▇", 0xaa: "▉", 0xab: "├" };
  const INK = { 0x05: "wht", 0x1c: "red", 0x1e: "grn", 0x1f: "blu", 0x81: "org", 0x90: "blk", 0x95: "brn", 0x96: "lrd", 0x97: "gr1", 0x98: "gr2", 0x99: "lgn", 0x9a: "lbl", 0x9b: "gr3", 0x9c: "pur", 0x9e: "yel", 0x9f: "cyn" };
  const b64 = (s) => { const bin = atob(s); const a = new Uint8Array(bin.length); for (let i = 0; i < bin.length; i++) a[i] = bin.charCodeAt(i); return a; };
  function renderBytes(bytes, into) {
    into.textContent = "";
    if (mode === "hex") { into.textContent = Array.from(bytes, (b) => b.toString(16).padStart(2, "0")).join(" "); return; }
    // text after a PETSCII colour code is shown in that colour, as the C64 would
    let run = "", ink = ""; const flush = () => { if (run) { into.appendChild(ink ? span("pc-" + ink, run) : document.createTextNode(run)); run = ""; } };
    for (const b of bytes) {
      if (mode === "ascii") { const c = b & 0x7f; run += (c >= 0x20 && c < 0x7f) ? String.fromCharCode(c) : "."; continue; }
      if (CTL[b] !== undefined) { flush(); if (INK[b]) ink = INK[b]; const s = document.createElement("span"); s.className = "ctl" + (INK[b] ? " pc-" + INK[b] : ""); s.textContent = "⟨" + CTL[b] + "⟩"; into.appendChild(s); continue; }
      if (b >= 0x20 && b <= 0x5a) run += String.fromCharCode(b);
      else if (b >= 0x61 && b <= 0x7a) run += String.fromCharCode(b - 0x20);
      else if (b >= 0xc1 && b <= 0xda) run += String.fromCharCode(b - 0x80);
      else if (GFX[b]) run += GFX[b];
      else if (b >= 0x60 && b <= 0x7f) run += GFX[b + 0x40] || "▩";
      else run += "·";
    }
    flush();
  }

  // One block per time bucket, all the way down to a phone-sized display.
  function bars(el, values, label, describe, format = String) {
    const max = Math.max(1, ...values);
    const blocks = values.map((value, i) => {
      const block = span("", "");
      block.dataset.level = value ? Math.max(1, Math.round(8 * value / max)) : 0;
      block.title = describe(i) + " · " + format(value);
      return block;
    });
    el.replaceChildren(...blocks);
    el.setAttribute("aria-label", label + ". " + (Math.max(...values) ?
      "Peak " + format(max) + " at " + describe(values.indexOf(max)) : "No activity"));
  }
  function renderCharts(d) {
    const s = d.series;
    if (!s) return;
    const total = values => values.reduce((n, v) => n + v, 0);
    const hour = i => String(new Date(Date.parse(d.now) - (23-i)*3600000).getHours()).padStart(2, "0");
    const hourLabel = i => hour(i) + ":00";
    const minute = i => i === 59 ? "Now" : (59-i) + " min ago";
    bars($("ch-calls"), s.hour_calls, "Calls per hour", hourLabel);
    bars($("ch-fail"), s.hour_fail, "Gate failures and drops per hour", hourLabel);
    for (const id of ["ax-hours", "ax-fails"])
      $(id).replaceChildren(...[0,6,12,18,23].map(i => span("",hour(i))));
    $("calls-sum").textContent = total(s.hour_calls) + " · peak " + Math.max(...s.hour_calls) + "/h";
    $("fail-sum").textContent = total(s.hour_fail) + " in 24h";
    bars($("ch-in"), s.min_in, "Bytes from callers per minute", minute, fmtBytes);
    bars($("ch-out"), s.min_out, "Bytes to callers per minute", minute, fmtBytes);
    $("traf-sum").replaceChildren(span("in", "↓ " + fmtBytes(total(s.min_in))),
      " ", span("out", "↑ " + fmtBytes(total(s.min_out))));
    $("act-sub").textContent = "Updated " + timeOf(d.now);
  }

  // ---- records ------------------------------------------------------------
  function span(cls, text) { const s = document.createElement("span"); if (cls) s.className = cls; s.textContent = text; return s; }
  function field(label, value, cls) {
    const el = span(cls, value);
    el.dataset.label = label;
    el.setAttribute("aria-label", label + " " + value);
    return el;
  }
  const hasCall = (l) => ["gating", "ringing", "connected"].includes(l.state);
  const gateDescription = (gate) => gate.mode === "off" ? "OFF" :
    `${gate.mode.toUpperCase()} ${gate.timeout}S / BLOCK AFTER ${gate.fails}`;
  function hangup(l) {
    ask(`Hang up line ${l.id} (${l.peer})?`, () =>
      act(`/api/line/${l.id}/hangup`, `HANGUP REQUESTED ON LINE ${l.id}`, { "X-Tcpser-Call": l.call_id }));
  }
  function renderLines(lines) {
    const host = $("lines"); host.textContent = "";
    const single = lines.length === 1;
    host.closest(".scr").classList.toggle("single", single);
    $("t-lines").querySelector(".hi").textContent = single ? "Line " + lines[0].id : "Modem lines";
    $("line-count").textContent = single ? lines[0].device + " · " + lines[0].speed.toLocaleString("en-US") + " baud" :
      lines.filter(l => l.state === "connected").length + " of " + lines.length + " online";
    lines.forEach((l) => {
      const row = document.createElement("div"); row.className = "rec line";
      const on = l.state === "connected";
      const led = (label, active) => {
        const el = field(label, single ? label : active ? "●" : "○", active ? "led" : "led-off");
        el.setAttribute("aria-label", label + (active ? " on" : " off"));
        return el;
      };
      if (!single) row.append(field("Line", l.id), field("Device", l.device), field("Baud", l.speed));
      row.append(field("State", on ? "ONLINE" : l.state.toUpperCase(),
                       on ? "st-on" : l.state === "idle" ? "st-off" : "warn"),
                 field("Peer", l.peer || "—"), field("Duration", on ? fmtDur(l.session_s) : "—"),
                 field("In", on ? fmtBytes(l.bytes_in) : "—", "in"), field("Out", on ? fmtBytes(l.bytes_out) : "—", "out"),
                 led("DCD", l.dcd), led("DTR", l.dtr));
      if (hasCall(l) && !readOnly) {
        const btn = actBtn("Hang up", "", () => hangup(l), l.call_id);
        btn.setAttribute("aria-label", "Hang up line " + l.id);
        row.append(btn);
      }
      const detail = span("line-detail", "");
      const link = l.link === "waiting" ? "WAITING FOR EMULATOR" :
                   l.link === "reconnecting" ? "SERIAL RECONNECTING" :
                   l.ip232 ? "EMULATOR ATTACHED" : "SERIAL READY";
      const route = l.direction === "outbound" ? "OUTBOUND" : l.caller_port ? "INBOUND :" + l.caller_port :
                    l.ports && l.ports.length ? "LISTEN :" + l.ports.join(" :") : "NO INBOUND ROUTE";
      detail.append(span(l.link === "attached" ? "dim" : "warn", link), span("dim", route));
      if (l.receive_only) detail.append(span("ok", "RECEIVE ONLY"));
      if (l.gate) detail.append(span("dim", "GATE " + l.gate.mode.toUpperCase()));
      if (l.reason && l.reason !== "ready" && l.reason !== "answered") detail.append(span("dim", l.reason.toUpperCase()));
      row.append(detail);
      host.appendChild(row);
    });
    if (!lines.length) host.append(span("empty", "WAITING FOR MODEM"));
  }
  const IPV4 = /^(25[0-5]|2[0-4]\d|1\d\d|[1-9]?\d)(\.(25[0-5]|2[0-4]\d|1\d\d|[1-9]?\d)){3}$/;
  function actBtn(text, cls, fn, key) { const b = document.createElement("button"); b.type = "button"; b.className = "act" + (cls ? " " + cls : ""); b.textContent = text; b.onclick = fn; b.dataset.focusKey = text + key; return b; }
  const allowIp = (ip) => ask(`Allow ${ip} to skip blocks and rate limits? The gate still applies.`, () => act("/api/allow/" + ip, `${ip} ALLOWED`));
  const unallowIp = (ip) => ask(`Remove ${ip} from the allowlist?`, () => act("/api/unallow/" + ip, `${ip} REMOVED FROM THE ALLOWLIST`));
  function renderAllowlist(al) {
    const ul = $("allowlist"); ul.textContent = ""; $("allow-empty").hidden = al.length > 0; $("allow-count").textContent = al.length ? String(al.length) : "";
    al.forEach((ip) => { const li = document.createElement("li"); li.append(span("ip", ip)); if (!readOnly) li.append(actBtn("REMOVE", "", () => unallowIp(ip), ip)); ul.appendChild(li); });
  }
  $("allow-form").addEventListener("submit", (e) => {
    e.preventDefault();
    const f = $("allow-ip"), ip = f.value.trim();
    if (!IPV4.test(ip)) { msg("NOT AN IPV4 ADDRESS: " + (ip || "(EMPTY)"), "err"); return; }
    f.value = ""; f.blur(); allowIp(ip);
  });
  const monitor = window.createMonitor({ $, span, timeOf, fmtDur, b64, GFX });
  function renderAnalytics(a) {
    $("sessions").hidden = !a;
    if (!a) return;
    const host = $("visit-summary");
    host.replaceChildren();
    for (const [label, value] of [["CALLS", a.calls], ["UNIQUE IPS", a.unique], ["RETURNING IPS", a.returning],
      ["AVERAGE", a.calls ? fmtDur(a.average_s) : "—"], ["LONGEST", a.calls ? fmtDur(a.longest_s) : "—"]]) {
      const item = document.createElement("div"), dt = document.createElement("dt"), dd = document.createElement("dd");
      dt.textContent = label;
      dd.textContent = value;
      item.append(dt, dd);
      host.append(item);
    }
    const peak = Math.max(...a.hours);
    const hour = (h) => String(h).padStart(2, "0") + ":00";
    $("peak").textContent = a.calls ? "BUSIEST HOUR  " + hour(a.hours.indexOf(peak)) + " · " + peak : "SERVER HOUR";
    bars($("by-hour"), a.hours, "Incoming calls by server hour", hour);
    $("visit-note").textContent = "Up to 256 completed calls since startup. Hours use server time. Returning addresses have called at least twice.";
  }
  function renderCallers(hist, allowed) {
    const host = $("callers"); host.textContent = ""; $("callers-empty").hidden = hist.length > 0;
    hist.forEach((h) => {
      const row = document.createElement("div"); row.className = "rec caller";
      row.append(field("Time", timeOf(h.time), "t"), field("Date", dateOf(h.time), "t"),
                 field("Caller", h.ip), field("Result", h.result.replace("_", " "), "res-" + h.result),
                 field("Duration", h.duration ? fmtDur(h.duration) : "—"),
                 field("In", fmtBytes(h.bytes_in), "in"), field("Out", fmtBytes(h.bytes_out), "out"));
      if (allowed.includes(h.ip)) row.append(span("allowed", "ALLOWED"));
      else if (!readOnly && IPV4.test(h.ip)) row.append(actBtn("ALLOW", "ok", () => allowIp(h.ip), h.ip + h.time));
      host.appendChild(row);
    });
  }
  function renderTraffic(d) {
    const feed = $("feed"); const list = paused && frozen ? frozen : d.traffic;
    $("traffic-note").hidden = !!d.traffic_content; $("feed-empty").hidden = list.length > 0;
    const atBottom = feed.scrollHeight - feed.scrollTop - feed.clientHeight < 8;
    feed.textContent = "";
    list.forEach((t) => {
      const li = document.createElement("li");
      li.append(span("dir " + t.dir, t.dir === "in" ? "CALLER→BBS" : "BBS→CALLER"), span("n num", t.bytes + "B"));
      const x = span("t", ""); if (t.raw) renderBytes(b64(t.raw), x); li.append(x); feed.appendChild(li);
    });
    if (atBottom) feed.scrollTop = feed.scrollHeight;
  }
  function renderBlocklist(bl, allowed) {
    const ul = $("blocklist"); ul.textContent = ""; $("block-empty").hidden = bl.length > 0; $("block-count").textContent = bl.length ? String(bl.length) : "";
    $("fkeys").querySelector('[data-f="F9"]').disabled = readOnly || !bl.some((b) => b.kind === "timed");
    bl.forEach((b) => { const li = document.createElement("li"); li.append(span("ip", b.ip), span("kind " + b.kind, b.kind === "permanent" ? "PERMANENT" : "TIMED, UNTIL " + timeOf(b.expires)));
      if (allowed.includes(b.ip)) li.append(span("allowed ok", "ALLOWED ANYWAY")); else if (!readOnly) li.append(actBtn("ALLOW", "ok", () => allowIp(b.ip), b.ip));
      ul.appendChild(li); });
    $("c-blocked").textContent = bl.length;
  }
  // an event line takes the colour of what happened: red for blocks and floods,
  // yellow for failures and hang-ups by the operator, green for calls that got through
  function evClass(t) { t = t.toLowerCase(); return /block|flood|rate|denied|refused|error/.test(t) ? "ev-bad" : /warn|fail|timeout|hang|reset|not reading|dropped/.test(t) ? "ev-warn" : /connect|pass|answer|unblock|cleared|listening/.test(t) ? "ev-ok" : "ev"; }
  function renderEvents(ev) {
    [["events", "events-empty", ev], ["events-short", "events-short-empty", ev.slice(0, 5)]].forEach(([id, emptyId, list]) => {
      const ul = $(id); ul.textContent = ""; $(emptyId).hidden = list.length > 0;
      list.forEach((e) => { const li = document.createElement("li"); li.append(span("time num", timeOf(e.time)), span(evClass(e.text), e.text)); ul.appendChild(li); });
    });
  }
  function render(d) {
    // A snapshot replaces action buttons. Keep focus on the same action.
    const focused = document.activeElement;
    const parent = focused.closest("#lines, #callers, #blocklist, #allowlist");
    const focusKey = parent && focused.dataset.focusKey;
    if (lastData && lastData.access !== d.access) { location.replace("/"); return; }
    lastData = d;
    readOnly = d.access === "viewer" || !!d.demo;
    $("sysname").textContent = d.demo ? "DEMO" : readOnly ? "READ ONLY" : "TCPSER";
    $("allow-form").hidden = readOnly;
    $("maintenance").hidden = readOnly || !!window.__TCPSER_SNAPSHOT__;
    $("maintenance").textContent = d.maintenance ? "RESUME CALLS" : "PAUSE CALLS";
    $("incoming").textContent = d.maintenance ? "MAINTENANCE ON" : "Incoming calls enabled";
    $("incoming").classList.toggle("warn", !!d.maintenance);
    window.tcpserStation.masthead($("bbs-name"), d.name || "TCPSER");
    $("paused").hidden = !d.maintenance;
    document.title = (d.name || "tcpser") + " console";
    $("version").textContent = d.version; $("uptime").textContent = fmtUp(d.uptime_s);
    $("c-conn").textContent = d.stats.total_connections; $("c-pass").textContent = d.stats.gate_pass; $("c-fail").textContent = d.stats.gate_fail;
    $("c-drop").textContent = d.stats.dropped; $("c-in").textContent = fmtBytes(d.stats.bytes_in); $("c-out").textContent = fmtBytes(d.stats.bytes_out);
    const mixed = d.lines.some((l) => l.gate && gateDescription(l.gate) !== gateDescription(d.gate));
    $("gate").textContent = mixed ? "Per line" : d.gate.mode;
    $("gate-detail").textContent = mixed ? "See Security for each modem’s gate settings." :
      d.gate.mode === "off" ? "" : "Gate timeout " + d.gate.timeout + "s · Block after " + d.gate.fails + (d.gate.fails === 1 ? " failure" : " failures");
    $("gate-summary").hidden = mixed;
    $("gate-lines").replaceChildren();
    if (mixed) for (const l of d.lines) {
      const row = document.createElement("li");
      row.textContent = "LINE " + l.id + "  " + gateDescription(l.gate);
      $("gate-lines").append(row);
    }
    $("g-mode").textContent = d.gate.mode.toUpperCase();
    $("g-timeout").textContent = d.gate.mode !== "off" ? d.gate.timeout + " S" : "-";
    $("g-fails").textContent = d.gate.mode !== "off" ? d.gate.fails + (d.gate.fails === 1 ? " FAILURE" : " FAILURES") : "-";
    const ports = new Set(d.lines.flatMap((l) => l.ports || []));
    $("listen").textContent = ":" + (ports.size ? [...ports].join(" :") : d.listen_port);
    $("clock").textContent = timeOf(d.now);
    $("date").textContent = new Date(d.now).toLocaleDateString("en-GB",{weekday:"short",day:"2-digit",month:"short",year:"numeric"});
    // render only what is on screen (plus the cheap bits), the rest on page switch
    if (page === "status") { renderLines(d.lines); renderCharts(d); }
    const allowed = d.allowlist || [];
    if (page === "callers") { renderAnalytics(d.analytics); renderCallers(d.history, allowed); }
    monitor(page === "monitor" ? d : null);
    if (page === "traffic") renderTraffic(d);
    renderBlocklist(d.blocklist, allowed); renderAllowlist(allowed); renderEvents(d.events);
    if (focusKey) {
      const next = Array.from(parent.querySelectorAll("button")).find((b) => b.dataset.focusKey === focusKey);
      if (next) next.focus({ preventScroll: true });
    }
    $("fkeys").querySelector('[data-f="F8"]').disabled = readOnly || !d.lines.some(hasCall);
  }

  // ---- transport ---------------------------------------------------------
  function setLink(text, cls) {
    const e = $("live-text");
    e.textContent = text;
    e.className = cls || "";
    $("console").classList.toggle("stale", text === "RECONNECTING");
  }
  let retry, stopped = false;
  const post = (path, headers) => fetch(path, {
    method: "POST", headers: { "X-Requested-With": "tcpser", ...headers }
  });
  function stopStream() {
    monitor(null);
    clearTimeout(retry);
    if (es) es.close();
    es = null;
  }
  function lock() {
    stopStream();
    stopped = true;
    if (pendingAsk) answer(false);
    if (lastData) { location.replace("/"); return; } // discard the previous session and all its data
    $("console").hidden = true;
    $("locked").hidden = false;
    $("sign-host").textContent = location.host;
    $("token").focus();
  }
  async function exitConsole() {
    try {
      const r = await post("/api/logout");
      if (!r.ok && r.status !== 401) throw new Error();
    } catch (e) { msg("SIGN-OUT FAILED. CHECK CONNECTION AND RETRY.", "err"); return; }
    stopStream();
    stopped = true;
    lastData = frozen = null;
    const link = document.createElement("a");
    link.href = "/";
    link.textContent = "Return to console";
    $("crt").replaceChildren("CONSOLE CLOSED  ", link);
    link.focus();
  }
  function reconnect() {
    if (stopped) return;
    stopStream();
    setLink("RECONNECTING", "warn");
    retry = setTimeout(refresh, 3000);
  }
  function connect() {
    if (es || stopped) return;
    const stream = es = new EventSource("/api/events");
    stream.addEventListener("status", (ev) => {
      if (stream !== es) return;
      try { render(JSON.parse(ev.data)); setLink("LIVE", "ok"); }
      catch (e) { reconnect(); }
    });
    stream.onerror = () => { if (es === stream) reconnect(); };
  }
  async function refresh(manual) {
    if (stopped) return;
    if (window.__TCPSER_SNAPSHOT__) { if (lastData) render(lastData); return; }
    clearTimeout(retry);
    try {
      const r = await fetch("/api/status", { cache: "no-store" });
      if (r.status === 401) { if (!stopped) lock(); return; }
      if (!r.ok) throw new Error("HTTP " + r.status);
      const data = await r.json();
      if (stopped) return;
      render(data);
      if (manual === true) msg("REFRESHED");
      connect();
    } catch (e) {
      if (stopped) return;
      msg("REFRESH FAILED. RETRYING…", "err");
      reconnect();
    }
  }
  { const p = !window.__TCPSER_SNAPSHOT__ && pref("page"); showPage(PAGES.includes(p) ? p : "status", false); }
  if (window.__TCPSER_SNAPSHOT__) {
    const data = window.__TCPSER_SNAPSHOT__;
    render(data);
    $("console").classList.toggle("sample", !!data.demo);
    setLink(data.demo ? "Sample calls" : "Snapshot", "dim");
    for (const key of ["F10", "F12"]) $("fkeys").querySelector('[data-f="' + key + '"]').disabled = true;
    if (!data.demo) msg("Saved snapshot. Actions are unavailable.");
  }
  else refresh();
  $("maintenance").onclick = () => {
    if (readOnly || !lastData) return;
    if (lastData.maintenance)
      ask("Resume incoming calls on all ports?", () => act("/api/maintenance/off", "INCOMING CALLS RESUMED"));
    else
      ask("Show the maintenance screen to new callers on all ports? Current calls stay online.",
        () => act("/api/maintenance/on", "MAINTENANCE ON"));
  };

  async function act(path, okText, headers) {
    if (window.__TCPSER_SNAPSHOT__) { msg("SNAPSHOT: ACTION NOT SENT", "err"); return; }
    try {
      const r = await post(path, headers);
      if (r.status === 401) { lock(); return; }
      if (r.status === 409) { msg("CALL CHANGED. HANGUP CANCELLED.", "err"); refresh(); return; }
      if (!r.ok) throw new Error(r.status + " " + r.statusText);
      msg(okText); refresh();
    } catch (e) { msg("ACTION FAILED: " + e.message, "err"); }
  }

  // ---- function keys -----------------------------------------------------
  function fkey(k) {
    if (PAGE_KEYS[k]) { showPage(PAGE_KEYS[k], true); msg(""); return; }
    if (k === "F5") { refresh(true); return; }
    if (k === "F7") { const cur = document.documentElement.getAttribute("data-phosphor") || "color"; const next = PHOS[(PHOS.indexOf(cur) + 1) % PHOS.length]; setPhosphor(next, true); msg("PALETTE: " + next.toUpperCase()); return; }
    if (readOnly && (k === "F8" || k === "F9")) { msg("READ-ONLY SESSION"); return; }
    if (k === "F8") {
      const online = lastData ? lastData.lines.filter(hasCall) : [];
      if (online.length === 0) msg("NO CALLER ONLINE", "err");
      else if (online.length === 1) hangup(online[0]);
      else {
        showPage("status", true);
        $("lines").querySelector("button").focus();
        msg("SELECT HANG UP ON THE LINE YOU WANT TO DISCONNECT.");
      }
      return;
    }
    if (k === "F9") { if (!lastData || !lastData.blocklist.some((b) => b.kind === "timed")) { msg("NO TIMED BLOCKS", "err"); return; } ask("Clear all timed blocks?", () => act("/api/unblock", "TIMED BLOCKS CLEARED")); return; }
    if (window.__TCPSER_SNAPSHOT__ && (k === "F10" || k === "F12")) return;
    if (k === "F10") { location.href = "/metrics"; return; }
    if (k === "F12") { ask("Sign out of this console?", exitConsole); }
  }
  document.querySelectorAll(".fkeys button").forEach((b) => { b.onclick = () => fkey(b.dataset.f); const t = b.textContent.split("="); b.textContent = ""; const k = document.createElement("b"); k.textContent = t[0]; b.append(k, t[1] || ""); });
  document.addEventListener("keydown", (e) => {
    if (stopped || e.altKey || e.ctrlKey || e.metaKey || e.repeat) return;
    if (e.target && /^(INPUT|TEXTAREA|SELECT)$/.test(e.target.tagName)) return;
    if (pendingAsk !== null) { if (e.key === "y" || e.key === "Y") { e.preventDefault(); answer(true); } else if (e.key === "n" || e.key === "N" || e.key === "Escape") { e.preventDefault(); answer(false); } return; }
    if (e.key === "6") { e.preventDefault(); location.assign("/dashboard"); return; }
    if (PAGE_KEYS[e.key] || /^F(5|7|8|9|10|12)$/.test(e.key)) { e.preventDefault(); fkey(e.key); }
  });
  document.querySelectorAll(".opt[data-mode]").forEach((b) => b.onclick = () => { mode = b.dataset.mode; document.querySelectorAll(".opt[data-mode]").forEach((x) => { x.classList.toggle("on", x === b); x.setAttribute("aria-pressed", String(x === b)); }); if (lastData) renderTraffic(lastData); });
  $("pause").onclick = () => { paused = !paused; frozen = paused && lastData ? lastData.traffic : null; $("pause").setAttribute("aria-pressed", String(paused)); $("pause").textContent = paused ? "RELEASE" : "HOLD"; msg(paused ? "TRAFFIC FEED ON HOLD" : ""); if (lastData) renderTraffic(lastData); };
})();
