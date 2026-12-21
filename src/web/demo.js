/* Served only by "tcpser demo". All calls, addresses and data are fictional. */
(function () {
  "use strict";
  function display() {
    const text = new Uint8Array(1000).fill(32), attr = new Uint8Array(1000).fill(14);
    function write(y, x, s, color) {
      for (const ch of s) {
        const pos = y * 40 + x++;
        text[pos] = ch.charCodeAt(0);
        attr[pos] = color;
      }
    }
    const center = (y, s, c) => write(y, Math.floor((40 - s.length) / 2), s, c);
    const rule = "\xc0".repeat(34);
    center(1, rule, 14);
    center(3, "  F R O Z E N   F L O P P Y  ", 19);
    center(5, "*  COMMODORE 64  /  BBS  *", 1);
    center(7, rule, 14);
    write(9, 4, "MESSAGE BASE", 7);
    write(9, 27, "NEW   ALL", 7);
    ["GENERAL", "DEMOSCENE", "C64 HARDWARE", "SWAP SHOP"].forEach((name, i) => {
      const row = 11 + i * 2;
      write(row, 4, " " + (i + 1) + " ", i === 1 ? 23 : 30);
      write(row, 9, name, i === 1 ? 7 : 1);
      write(row, 29, ["0   124", "3   286", "1    67", "0    32"][i], i === 1 ? 7 : 3);
    });
    center(19, rule, 14);
    write(21, 4, "SELECT BOARD [1-4] ? ", 13);
    write(21, 25, " ", 29);
    center(23, "[M] MAIN MENU     [L] LOG OFF", 14);
    const encode = (a) => btoa(String.fromCharCode(...a));
    return {text:encode(text), attr:encode(attr), x:25, y:21, lower:false};
  }
  const now=new Date().toISOString(), time=(s)=>new Date(Date.parse(now)-s*1000).toISOString();
  const t=(dir,text)=>({dir,bytes:text.length,raw:btoa(text)});
  const minutes=Array.from({length:60},(_,i)=>(i>56||i<14||i>24&&i<37||i>41&&i<49)? Math.floor(400*(1+Math.sin(i*12.23))):0);
  const snapshot={now,name:"Frozen Floppy BBS",version:"1.6.1",access:"operator",uptime_s:728515,listen_port:6400,
    lines:[{
      id:0, device:"/dev/ttyUSB0", speed:38400, link:"attached", ports:[6400], caller_port:6400,
      state:"connected", direction:"inbound", peer:"192.0.2.64", reason:"answered", since:time(498),
      session_s:498, bytes_in:8140, bytes_out:241732, dcd:true, dtr:true,
      gate:{mode:"backspace", timeout:20, fails:3}
    }],
    stats:{total_connections:2274,dropped:25,gate_pass:2235,gate_fail:39,bytes_in:2282153,bytes_out:26553965},
    gate:{mode:"backspace",timeout:20,fails:3},
    blocklist:[{ip:"192.0.2.71",kind:"timed",expires:time(-332)},{ip:"198.51.100.70",kind:"permanent"}],
    allowlist:["198.51.100.16","203.0.113.24"],
    events:[
      [498,"Caller 192.0.2.64 connected"], [499,"Ringing"], [500,"Backspace gate passed"],
      [1496,"Remote hangup"], [1777,"Caller 203.0.113.42 connected"], [1920,"Gate failed"]
    ].map(([n,text])=>({text,time:time(n)})),
    history:[
      [1777,"203.0.113.42","CONNECTED",281,2294,34124], [1920,"198.51.100.70","GATE_FAIL",0,0,0],
      [6000,"198.51.100.16","CONNECTED",3824,12783,501521], [7266,"203.0.113.24","CONNECTED",529,541,6903],
      [7899,"192.0.2.71","BLOCKED",0,0,0]
    ].map(([n,ip,result,duration,bytes_in,bytes_out])=>({time:time(n),ip,result,duration,bytes_in,bytes_out})),
    traffic_content:true,traffic:[t("out","\x93\x9fFROZEN FLOPPY BBS\r\x1e=================\r"),t("out","\x05[M] MESSAGES    [F] FILES    [L] LOGOFF\r"),t("out","\x9eYOUR CHOICE? "),t("in","M\r"),t("out","\x93\x9fMESSAGE BOARDS\r"),t("out","\x051  GENERAL\r2  DEMOSCENE\r3  C64 HARDWARE\r"),t("out","\x9eSELECT BOARD: "),t("in","2\r"),t("out","\x93\x9fDEMOSCENE\r\x1eNEW MESSAGES: 3\r"),t("out","\x05READ NEXT MESSAGE? (Y/N) "),t("in","Y\r")],
    series:{hour_calls:[2,1,0,1,0,0,1,1,1,0,1,2,1,1,0,1,1,2,2,2,3,4,2,1],hour_fail:[0,0,0,1,0,0,0,0,0,1,0,0,0,0,2,0,0,0,0,0,0,1,0,1],min_in:minutes,min_out:minutes.map((x,i)=>x?Math.floor(Math.abs(4111*Math.cos(i*.83))):0)}};
  const event = (age, state, reason, previous_ms) => ({time:time(age), state, reason, previous_ms});
  const hours = [7,3,1,1,0,0,1,1,4,4,6,6,8,7,9,10,8,14,20,19,25,32,20,11];
  snapshot.analytics = {calls:hours.reduce((n,x) => n+x, 0), unique:102, returning:37, average_s:984, longest_s:7718, hours};
  const days = Array.from({length:90}, (_,i) => {
    const d = new Date(now);
    d.setDate(d.getDate() - 89 + i);
    const date = d.getFullYear()*10000 + (d.getMonth()+1)*100 + d.getDate();
    const answered = Math.round(23 + 13*Math.sin(i*.62) + 7*Math.cos(i*2.7));
    return {date, answered, busy:Math.floor(answered*(.14+.1*Math.sin(i))), occupied_s:answered*941, capacity_s:86400};
  });
  const peak = days.reduce((best,d) => d.answered > best.answered ? d : best);
  snapshot.activity = {days, busy:days.reduce((n,d) => n+d.busy,0), longest_s:10417,
    peak_day:peak.answered, peak_date:peak.date, peak_24h:52,
    last:{ago_s:1496, duration_s:281, bytes_in:2294, bytes_out:34124}};
  snapshot.screen_enabled = true;
  snapshot.demo = display();
  Object.assign(snapshot.lines[0], {
    call_id:"demo-0", receive_only:true, setup_ms:1214,
    timeline:[
      event(498, "connected", "answered", 1214),
      event(499, "ringing", "waiting for answer", 817),
      event(500, "gating", "pre-connect", 996000),
      event(1496, "idle", "remote hangup", 281000),
      event(1777, "connected", "answered", 1592),
      event(1779, "ringing", "waiting for answer", 428),
      event(1780, "gating", "pre-connect", 0)
    ]
  });
  window.__TCPSER_SNAPSHOT__ = snapshot;

  // One modem, one carrier. Start mid-call, then leave time for the next
  // caller to pass the gate and ring. Derive time from the clock so hidden
  // tabs can resume without running a backlog of simulated events.
  const start = Date.parse(now);
  const line = snapshot.lines[0];
  const stamp = t => new Date(start + t * 1000).toISOString();
  const traffic = t => {
    if (t >= 0 && t % 60 >= 42) return [0,0];
    const burst = Math.max(0, Math.cos(t * .36) + .64);
    return [Math.floor(Math.abs(28*Math.sin(t*7.9)*burst)), Math.floor(Math.abs(480*Math.sin(t*1.14)*burst))];
  };
  window.tcpserDemoDashboard = function () {
    const age = Math.max(0, Math.floor((Date.now() - start) / 1000));
    const phase = age % 60, cycle = age - phase;
    const steps = [[0,"connected","answered"], [42,"idle","remote hangup"],
      [54,"gating","pre-connect"], [57,"ringing","waiting for answer"]];
    const timeline = [], history = [];
    for (let base = cycle; base >= 0 && history.length < 4; base -= 60) {
      for (const [offset, state, reason] of steps.slice().reverse()) {
        const t = base + offset;
        if (t > age || !t) continue;
        timeline.push({time:stamp(t), state, reason});
        if (state === "idle") history.push({time:stamp(base || -line.session_s), result:"CONNECTED",
          duration:42 + (base ? 0 : line.session_s)});
      }
    }
    timeline.push(...line.timeline);
    const {state, reason} = timeline[0], online = state === "connected";
    const samples = Array.from({length:60}, (_,i) => traffic(age - 59 + i));
    const transferred = index => samples.slice(59 - phase).reduce((n,pair) => n + pair[index], 0);
    const active = {...line, state, reason, timeline, dcd:online,
      caller_port:state === "idle" ? null : line.caller_port,
      direction:state === "idle" ? null : "inbound",
      since:online ? stamp(cycle || -line.session_s) : null,
      session_s:online ? phase + (cycle ? 0 : line.session_s) : 0,
      bytes_in:online ? transferred(0) + (cycle ? 0 : line.bytes_in) : 0,
      bytes_out:online ? transferred(1) + (cycle ? 0 : line.bytes_out) : 0};
    const last = {...snapshot.activity.last, ago_s:1496 + age};
    if (history.length) {
      const first = age < 102;
      const end = Math.floor((age - 42)/60)*60 + 42;
      const total = index => Array.from({length:42}, (_,i) => traffic(end - 42 + i)[index]).reduce((n,x) => n+x, 0);
      Object.assign(last, {ago_s:age - end, duration_s:history[0].duration,
        bytes_in:total(0) + (first ? line.bytes_in : 0), bytes_out:total(1) + (first ? line.bytes_out : 0)});
    }
    const activity = {...snapshot.activity, last};
    return {...snapshot, activity, seconds:samples, now:stamp(age), uptime_s:snapshot.uptime_s + age,
      blocked_count:snapshot.blocklist.length, allowed_count:snapshot.allowlist.length,
      lines:[active], history:[...history, ...snapshot.history]};
  };
})();
