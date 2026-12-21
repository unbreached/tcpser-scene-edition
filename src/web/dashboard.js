/* Read-only dashboard. Live snapshots contain no caller addresses or payloads. */
(function () {
  "use strict";
  const $ = id => document.getElementById(id);
  const el = (tag, text, cls = "") => {
    const node = document.createElement(tag);
    node.textContent = text;
    if (cls) node.className = cls;
    return node;
  };
  const span = (text, cls) => el("span", text, cls);
  function svg(tag, attrs) {
    const node = document.createElementNS("http://www.w3.org/2000/svg", tag);
    for (const [k,v] of Object.entries(attrs)) node.setAttribute(k, v);
    return node;
  }
  const pad = n => String(n).padStart(2, "0");
  const sum = a => a.reduce((x, y) => x + y, 0);
  const number = n => n.toLocaleString("en-US");
  const seconds = s => pad(Math.floor(s / 3600)) + ":" + pad(Math.floor(s / 60) % 60) + ":" + pad(s % 60);
  const time = d => [d.getHours(), d.getMinutes(), d.getSeconds()].map(pad).join(":");
  function bytes(n) {
    let i = 0;
    while (n >= 1024 && i < 5) { n /= 1024; i++; }
    return [n.toFixed(i && n < 100 ? 1 : 0), ["B","KB","MB","GB","TB","PB"][i]];
  }
  const size = n => bytes(n).join(" ");
  const demo = window.tcpserDemoDashboard;
  let snapshot, received = 0, page = 0, linePage = 0, connected = false;
  const tabs = Array.from(document.querySelectorAll("nav button"));
  const prefersStill = matchMedia("(prefers-reduced-motion: reduce)").matches;
  let playing = !prefersStill, elapsed = 0, lastTick = performance.now();

  // Original 5x7 pixel lettering for the station name. Each byte is one column.
  const glyphs = {
      A:"7e0909097e", B:"7f49494936", C:"3e41414122", D:"7f4141221c", E:"7f49494941",
      F:"7f09090901", G:"3e4141497a", H:"7f0808087f", I:"41417f4141", J:"2040413f01",
      K:"7f08142241", L:"7f40404040", M:"7f020c027f", N:"7f0408107f", O:"3e4141413e",
      P:"7f09090906", Q:"3e4151215e", R:"7f09192946", S:"2649494932", T:"01017f0101",
      U:"3f4040403f", V:"1f2040201f", W:"7f2018207f", X:"6314081463", Y:"0304780403",
      Z:"6151494543", 0:"3e5149453e", 1:"00427f4000", 2:"6249515146", 3:"2241494936",
      4:"1814127f10", 5:"2745454539", 6:"3e49494932", 7:"0109710503", 8:"3649494936",
      9:"264949493e", " ":"0000000000", "-":"0808080808", ".":"0000606000", "/":"6010080403",
      "'":"0000030000", "!":"00005f0000", "_":"4040404040", ":":"0036360000",
      "%":"2313086462", "*":"14083e0814", "?":"0201510906", "+":"08083e0808"
    };
  const ambience = window.createAmbience({$, remember, seconds, glyphs, demo, prefersStill});
  function masthead(name) {
    const h = $("name");
    h.title = name;
    document.title = name + " · Dashboard";
    const text = [...name.toUpperCase()];
    if (!text.length || text.length > 32 || text.some(ch => !glyphs[ch])) { h.textContent = name; return; }
    const width = text.length * 6 - 1;
    const mark = svg("svg", {viewBox:"0 0 " + width + " 7", role:"img", "aria-label":name,
      width, height:7, preserveAspectRatio:"xMinYMid meet"});
    let path = "";
    text.forEach((ch, index) => {
      glyphs[ch].match(/../g).forEach((col, x) => {
        for (let y = 0; y < 7; y++) if (parseInt(col,16) & (1 << y))
          path += "M" + (index * 6 + x) + " " + y + "h1v1h-1z";
      });
    });
    mark.append(svg("path", {d:path, fill:"currentColor"}));
    h.replaceChildren(mark);
  }

  // A shared time axis with separate scales for each traffic direction.
  function graph(id, values, other, label, colour = "yellow") {
    const plot = $(id);
    plot.setAttribute("aria-label", label);
    const step = 600 / values.length;
    const nodes = [];
    for (const y of [0,30,60,90,120])
      nodes.push(svg("line", {x1:0, x2:600, y1:y, y2:y}));
    function bars(series, base, height, ink) {
      const max = Math.max(1, ...series);
      let path = "";
      series.forEach((v, i) => {
        if (v) path += "M" + (i*step + 1) + " " + base + "v" + Math.sign(height) *
          Math.max(2, Math.round(v / max * Math.abs(height))) + "h" + (step - 2) + "V" + base + "Z";
      });
      nodes.push(svg("path", {d:path, fill:"var(--" + ink + ")"}));
    }
    if (other) { bars(values, 58, -56, "cyan"); bars(other, 62, 56, "pink"); }
    else bars(values, 120, -116, colour);
    if (!sum(values) && (!other || !sum(other))) {
      const empty = svg("text", {x:300, y:65, "text-anchor":"middle"});
      empty.textContent = other ? "NO TRANSFERS" : "NO ACTIVITY";
      nodes.push(empty);
    }
    plot.replaceChildren(...nodes);
  }

  const states = {
    connected:["Online","ok"], ringing:["Ringing","warn"], gating:["Gate","in"],
    dialing:["Dialing","out"], idle:["Idle","dim"]
  };
  function signals(l) {
    const flags = span("");
    for (const key of ["dcd","dtr"]) {
      const flag = span(key, "signal" + (l[key] ? " active" : ""));
      flag.setAttribute("aria-label", key.toUpperCase() + (l[key] ? " on" : " off"));
      flags.append(flag);
    }
    return flags;
  }

  function ago(s) {
    if (s < 60) return s + "s ago";
    if (s < 3600) return Math.floor(s/60) + "m ago";
    if (s < 86400) return Math.floor(s/3600) + "h ago";
    return Math.floor(s/86400) + "d ago";
  }
  function singleLine(l, d) {
    const active = l.state === "connected", idle = l.state === "idle";
    const ready = idle && l.link === "attached" && !d.maintenance;
    const [label, colour] = idle ? (d.maintenance ? ["Paused","warn"] : ready ? ["Ready","in"] : ["Offline","bad"]) : states[l.state];
    $("online").replaceChildren(span(label, colour));
    $("line-heading").textContent = active ? "Current call" : "Modem";
    $("line-label").textContent = l.receive_only ? "Receive only" : "Dial enabled";
    const row = el("div", "", "line single");
    const hero = el("div", "", "call");
    const summary = el("div", "", "session");
    if (active) {
      const timer = el("time", seconds(l.session_s));
      timer.dataset.duration = l.session_s;
      const since = l.since ? "Online since " + time(new Date(l.since)) : "Online";
      hero.append(el("strong", since, "ok"), timer);
      summary.append(span("↓ In " + size(l.bytes_in), "in"), span("↑ Out " + size(l.bytes_out), "out"),
        span(l.direction === "outbound" ? "Outbound" : "Inbound", "dim"));
    } else {
      const message = d.maintenance && idle ? "Maintenance mode" : ready ? "Waiting for a caller" : idle ?
        (l.link === "waiting" ? "Waiting for emulator" : "Reconnecting modem") : l.reason;
      hero.append(el("strong", message, colour));
      const last = d.activity.last;
      if (last) summary.append(span("Last " + ago(last.ago_s), "dim"), span(seconds(last.duration_s)),
        span(size(last.bytes_in + last.bytes_out), "out"));
      else summary.append(span("No completed calls yet", "dim"));
    }
    const meta = el("div", "", "secondary");
    meta.append(span(number(l.speed) + " baud · " + (l.gate.mode === "off" ? "No gate" : l.gate.mode + " gate")), signals(l));
    row.append(hero, meta, summary);
    return row;
  }

  const perPage = 4;
  function lines(d) {
    const count = d.lines.length;
    const groups = Math.ceil(count / perPage);
    if (linePage >= groups) linePage = 0;
    $("line-next").hidden = groups < 2;
    $("line-next").textContent = (linePage + 1) + " / " + groups + " ›";
    $("online-label").textContent = count === 1 ? "BBS status" : "Lines online";
    $("lines").classList.toggle("compact", count > 2);
    if (count === 1) {
      $("lines").replaceChildren(singleLine(d.lines[0], d));
      return;
    }
    $("line-heading").textContent = "Modem lines";
    $("line-label").textContent = count ? d.lines.filter(l => l.link === "attached").length + " / " + count + " attached" : "";
    $("online").replaceChildren(String(d.lines.filter(l => l.state === "connected").length),el("small", "/ " + count));
    const rows = d.lines.slice(linePage * perPage, (linePage + 1) * perPage).map(l => {
      const row = el("div", "", "line");
      const primary = el("div", "", "primary"), secondary = el("div", "", "secondary");
      const state = l.link !== "attached" && l.state === "idle" ? [l.link, "warn"] : states[l.state];
      const timer = el("time", l.state === "connected" ? seconds(l.session_s) : "—");
      if (l.state === "connected") timer.dataset.duration = l.session_s;
      primary.append(span("Line " + pad(l.id)), el("strong", state[0], state[1]), timer);
      const details = [number(l.speed) + " baud", l.direction === "outbound" ? "Outbound" : l.caller_port ? ":" + l.caller_port : "",
        l.gate.mode === "off" ? "No gate" : l.gate.mode].filter(Boolean);
      secondary.append(span(details.join(" · ")), signals(l));
      row.append(primary, secondary);
      return row;
    });
    $("lines").replaceChildren(...(count ? rows : [span("Waiting for modem", "empty")]));
  }

  function record(a, b, c, accent = "", kind = "") {
    const row = el("div", "", "record " + (c == null ? "pairing" : kind));
    row.append(span(a),span(b, accent));
    if (c != null) row.append(span(c));
    return row;
  }

  // Paired bars use a shared scale so a busy attempt has the same height as an answer.
  function daily(days) {
    const plot = $("graph"), step = 600 / days.length;
    const top = Math.max(1, ...days.map(d => Math.max(d.answered,d.busy)));
    plot.setAttribute("aria-label", "Daily answered calls and busy attempts, peak " + top);
    const nodes = [0,30,60,90,120].map(y => svg("line", {x1:0,x2:600,y1:y,y2:y}));
    days.forEach((day,i) => {
      const group = svg("g", {transform:"translate(" + (i*step) + " 0)"});
      const title = svg("title", {});
      title.textContent = dateLabel(day.date) + " · " + day.answered + " answered · " + day.busy + " busy · " + utilization(day);
      group.append(title, svg("rect", {width:step, height:120, fill:"transparent"}));
      [day.answered, day.busy].forEach((v,j) => {
        const height = v ? Math.max(2, 116*v/top) : 0;
        group.append(svg("rect", {x:step*(.1+.4*j), y:120-height, width:step*.38,
          height, fill:j ? "var(--yellow)" : "var(--cyan)"}));
      });
      nodes.push(group);
    });
    plot.replaceChildren(...nodes);
  }
  const dateLabel = date => String(date).slice(6,8) + "/" + String(date).slice(4,6);
  const utilization = d => d.capacity_s ? (100*d.occupied_s/d.capacity_s).toFixed(1) + "%" : "—";

  function details(d) {
    const s = d.series, a = d.analytics, stats = d.stats;
    const currentHour = new Date(d.now).getHours();
    const hour = i => pad((currentHour + 1 + i) % 24);
    const ticks = [0,6,12,18,23];
    const rows = [];
    function titles(left, range, right, note, legend, axis) {
      $("chart-label").textContent = left;
      $("chart-note").textContent = range;
      $("range").hidden = page !== 4;
      $("records-title").replaceChildren(right, span(note));
      $("legend").replaceChildren(...legend);
      $("axis").replaceChildren(...axis.map(label => span(label)));
    }
    if (page === 0) {
      const peak = Math.max(...s.hour_calls);
      titles("Calls by hour","Last 24h","Recent calls","Newest first",
        [span(sum(s.hour_calls) + " calls","warn"), span("Peak " + peak + "/h"), span(number(stats.total_connections) + " total")], ticks.map(hour));
      graph("graph", s.hour_calls, null, "Calls per hour for the last 24 hours");
      for (const h of d.history.slice(0,4)) {
        const answered = h.result === "CONNECTED";
        rows.push(record(time(new Date(h.time)), answered ? "Connected" : h.result.replace("_"," "),
          answered ? seconds(h.duration) : "—", answered ? "ok" : h.result === "BLOCKED" ? "bad" : "warn"));
      }
    } else if (page === 1) {
      const peak = Math.max(...a.hours);
      titles("Caller hours","Server time","Inbound sessions","Last " + a.calls,
        [span(a.calls + " answered","in"),span(peak ? "Peak at " + pad(a.hours.indexOf(peak)) + ":00" : "No peak yet")], ticks.map(pad));
      graph("graph", a.hours, null, "Answered inbound calls grouped by server hour", "cyan");
      rows.push(record("Unique IPs", a.unique),record("Returning IPs", a.returning),
        record("Average session", a.calls ? seconds(a.average_s) : "—"),record("Longest session", a.calls ? seconds(a.longest_s) : "—"));
    } else if (page === 2) {
      const modes = new Set(d.lines.map(l => l.gate.mode));
      titles("Gate fails + drops","Last 24h","Access control","Totals",
        [span(sum(s.hour_fail) + " events","bad"), span("Gate " + (modes.size > 1 ? "mixed" : d.gate.mode)), span(number(stats.dropped) + " dropped")], ticks.map(hour));
      graph("graph", s.hour_fail, null, "Gate failures and dropped connections by hour", "red");
      rows.push(record("Gate passed", number(stats.gate_pass), null, "ok"), record("Gate failed", number(stats.gate_fail), null, "warn"),
        record("Blocklist", d.blocked_count),record("Allowlist", d.allowed_count));
    } else if (page === 3) {
      titles("Transfers","Last 60 min","Line events","Newest first",
        [span("↓ In " + size(sum(s.min_in)),"in"),span("↑ Out " + size(sum(s.min_out)),"out")], ["−60m","−45m","−30m","−15m","Now"]);
      graph("graph", s.min_in, s.min_out, "Bytes per minute, in above and out below");
      const events = d.lines.flatMap(l => l.timeline.map(e => ({...e, id:l.id})));
      events.sort((x,y) => Date.parse(y.time) - Date.parse(x.time));
      for (const e of events.slice(0,4))
        rows.push(record(time(new Date(e.time)), d.lines.length === 1 ? e.state : "Ln " + pad(e.id), e.reason, states[e.state][1], "event"));
    } else {
      const activity = d.activity, days = activity.days.slice(-Number($("range").value));
      const today = days[days.length-1];
      const peak = activity.peak_day ? dateLabel(activity.peak_date) + "/" + String(activity.peak_date).slice(0,4) : "";
      const total = key => number(sum(days.map(day => day[key])));
      titles("Daily calls", "", "BBS records", "Inbound",
        [span(total("answered") + " answered", "in"), span(total("busy") + " busy", "warn")],
        [0,.25,.5,.75,1].map(x => dateLabel(days[Math.round(x*(days.length-1))].date)));
      daily(days);
      rows.push(record("Line use today", utilization(today), null, "in"),
        record("Longest call", activity.last ? seconds(activity.longest_s) : "—"),
        record("Busiest day", peak ? activity.peak_day + " · " + peak : "—"),
        record("Peak in 24h", activity.peak_24h ? number(activity.peak_24h) : "—"));
    }
    $("records").replaceChildren(...(rows.length ? rows : [span("Waiting for calls","empty")]));
  }

  function status(text, cls) {
    if ($("link").textContent !== text) {
      $("link").textContent = text;
      $("link").className = cls;
    }
  }

  function clock() {
    if (!snapshot) return;
    const age = connected ? Math.max(0, Math.floor((Date.now() - received) / 1000)) : 0;
    const t = new Date(Date.parse(snapshot.now) + age * 1000);
    $("clock").textContent = time(t);
    $("date").textContent = t.toLocaleDateString("en-GB",{weekday:"short",day:"2-digit",month:"short",year:"numeric"});
    const up = snapshot.uptime_s + age;
    $("uptime").textContent = "Up " + Math.floor(up / 86400) + "d " + seconds(up % 86400).slice(0,5);
    for (const timer of document.querySelectorAll("time[data-duration]"))
      timer.textContent = seconds(Number(timer.dataset.duration) + age);
  }

  function render(d) {
    $("dashboard").classList.remove("stale");
    if (!snapshot || snapshot.name !== d.name) masthead(d.name);
    snapshot = d;
    received = Date.now();
    connected = true;
    if (d.maintenance) status("Maintenance", "lost");
    else status(demo ? "Demo" : "Live", demo ? "demo" : "live");
    ambience.update(d);
    const ports = new Set(d.lines.flatMap(l => l.ports));
    $("ports").textContent = "TCP " + ([...ports].join(" · ") || d.listen_port);
    $("calls").textContent = number(sum(d.series.hour_calls));
    $("busy").textContent = number(d.activity.busy);
    for (const dir of ["in","out"]) {
      const [n, unit] = bytes(d.stats["bytes_" + dir]);
      $("bytes-" + dir).replaceChildren(n,el("small",unit));
    }
    const input = d.seconds.map(pair => pair[0]), output = d.seconds.map(pair => pair[1]);
    const rate = a => size(Math.round(sum(a.slice(-6,-1)) / 5)) + "/s";
    $("rates").replaceChildren(span("↓ In " + rate(input), "in"),span("↑ Out " + rate(output), "out"), span("5s avg"));
    graph("throughput", input, output, "Incoming and outgoing bytes per second on independent scales");
    lines(d);
    details(d);
    clock();
  }

  function rotate(index) {
    page = (index + tabs.length) % tabs.length;
    elapsed = 0;
    tabs.forEach((tab, i) => tab.setAttribute("aria-pressed", String(i === page)));
    if (snapshot) details(snapshot);
  }
  function nextLines() {
    if (!snapshot || snapshot.lines.length <= perPage) return;
    linePage = (linePage + 1) % Math.ceil(snapshot.lines.length / perPage);
    lines(snapshot);
    clock();
  }
  function rotation() {
    $("rotation").textContent = playing ? "Ⅱ Pause" : "▶ Play";
    $("rotation").setAttribute("aria-label", playing ? "Pause rotation" : "Resume rotation");
    $("progress").max = Number($("interval").value);
  }
  function remember(key, value) {
    try {
      if (value === undefined) return localStorage.getItem("tcpser.dashboard." + key);
      localStorage.setItem("tcpser.dashboard." + key, value);
    } catch (e) { /* private browsing can disable storage */ }
  }
  function pause() {
    playing = !playing;
    remember("rotation", playing ? "on" : "off");
    rotation();
  }
  const selected = remember("days");
  if (["7","30","90"].includes(selected)) $("range").value = selected;
  $("range").onchange = () => {
    remember("days", $("range").value);
    elapsed = 0;
    if (snapshot) details(snapshot);
    $("range").blur();
  };
  const interval = remember("interval");
  if (Array.from($("interval").options).some(o => o.value === interval)) $("interval").value = interval;
  if (remember("rotation") === "off") playing = false;
  $("interval").onchange = () => {
    elapsed = 0;
    remember("interval", $("interval").value);
    $("interval").blur();
    rotation();
  };
  $("line-next").onclick = nextLines;
  $("rotation").onclick = pause;
  tabs.forEach((tab,i) => { tab.onclick = () => rotate(i); });
  rotation();

  // A browser may deny native full screen. Keep the same uncluttered
  // presentation inside the window in that case, with Escape to leave.
  let wakeLock, hideTimer, presenting = false;
  async function syncWakeLock() {
    if (!presenting || document.hidden) {
      if (wakeLock) await wakeLock.release().catch(() => {});
      wakeLock = null;
    } else if (navigator.wakeLock && (!wakeLock || wakeLock.released)) {
      try {
        wakeLock = await navigator.wakeLock.request("screen");
        if (!presenting) await wakeLock.release();
      } catch (e) { /* Can be denied in low-power mode. */ }
    }
  }
  function showControls() {
    if (!presenting) return;
    document.body.classList.remove("quiet");
    clearTimeout(hideTimer);
    hideTimer = setTimeout(() => document.body.classList.add("quiet"), 3500);
  }
  function presentation(active) {
    presenting = active;
    clearTimeout(hideTimer);
    document.body.classList.toggle("presenting", active);
    document.body.classList.remove("quiet");
    const label = active ? (document.fullscreenElement ? "Exit full screen" : "Exit window view") :
      (document.fullscreenEnabled ? "Full screen" : "Fill window");
    $("fullscreen").querySelector("span").textContent = label;
    $("fullscreen").setAttribute("aria-label", label);
    $("fullscreen").title = label + " (F)";
    showControls();
    syncWakeLock();
  }
  async function fullscreen() {
    if (presenting) {
      if (document.fullscreenElement) await document.exitFullscreen().catch(() => {});
      presentation(false);
    } else {
      if (document.fullscreenEnabled) {
        try { await document.documentElement.requestFullscreen(); }
        catch (e) { presentation(true); }
      } else presentation(true);
    }
  }
  $("fullscreen").onclick = fullscreen;
  document.addEventListener("fullscreenchange", () => presentation(!!document.fullscreenElement));
  for (const event of ["pointermove","pointerdown","keydown","focusin"])
    document.addEventListener(event, showControls);
  presentation(false);
  document.addEventListener("keydown", e => {
    if (e.defaultPrevented || $("preferences").open || e.repeat || e.altKey || e.ctrlKey || e.metaKey || $("dashboard").hidden ||
        e.target.matches("input, select, textarea")) return;
    if (e.key === "ArrowRight") rotate(page + 1);
    else if (e.key === "ArrowLeft") rotate(page - 1);
    else if (e.code === "Space" && !e.target.closest("button, a")) pause();
    else if (e.key.toLowerCase() === "f" || (presenting && e.key === "Escape")) fullscreen();
    else return;
    e.preventDefault();
  });

  let pending = false, retry;
  async function refresh() {
    if (pending || document.hidden || $("dashboard").hidden) return;
    clearTimeout(retry);
    if (demo) {
      render(demo());
      retry = setTimeout(refresh,1000);
      return;
    }
    pending = true;
    const controller = new AbortController();
    const timeout = setTimeout(() => controller.abort(), 6000);
    try {
      const response = await fetch("/api/dashboard", {cache:"no-store", signal:controller.signal});
      if (response.status === 401) {
        ambience.reset();
        snapshot = null;
        connected = false;
        if (presenting) fullscreen();
        $("dashboard").hidden = true;
        $("locked").hidden = false;
        $("token").focus();
        return;
      }
      if (!response.ok) throw new Error("Status unavailable");
      render(await response.json());
    } catch (e) {
      connected = false;
      ambience.reset();
      $("dashboard").classList.add("stale");
      status("Reconnecting", "lost");
      clock();
    } finally {
      clearTimeout(timeout);
      pending = false;
      if (!$("dashboard").hidden) retry = setTimeout(refresh, connected ? 2000 : 4000);
    }
  }
  document.addEventListener("visibilitychange", () => {
    lastTick = performance.now();
    syncWakeLock();
    if (!document.hidden) refresh();
    else ambience.reset();
  });
  setInterval(() => {
    const now = performance.now();
    ambience.tick();
    if (playing && connected && !document.hidden && !$("preferences").open && !$("range").matches(":focus")) {
      elapsed += (now - lastTick) / 1000;
      if (elapsed >= $("progress").max) { rotate(page + 1); nextLines(); }
    }
    lastTick = now;
    $("progress").value = elapsed;
  }, 250);
  setInterval(clock,1000);
  refresh();
})();
