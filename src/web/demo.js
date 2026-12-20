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
  const l=(id,dev,peer,duration,inb,out,dcd)=>({id,device:dev,speed:38400,state:peer?"connected":"idle",peer,session_s:duration,bytes_in:inb,bytes_out:out,dcd,dtr:true});
  const t=(dir,text)=>({dir,bytes:text.length,raw:btoa(text)});
  const minutes=Array.from({length:60},(_,i)=>(i>56||i<14||i>24&&i<37||i>41&&i<49)? Math.floor(400*(1+Math.sin(i*12.23))):0);
  const snapshot={now,name:"Frozen Floppy BBS",version:"1.6.0",access:"operator",uptime_s:728515,listen_port:6400,
    lines:[{...l(0,"/dev/ttyUSB0","192.0.2.64",498,8140,241732,true),link:"attached",direction:"inbound",ports:[6400],caller_port:6400,reason:"answered",gate:{mode:"backspace",timeout:20,fails:3}},
           {...l(1,"(ip232)","198.51.100.16",0,0,0,false),state:"ringing",link:"attached",ip232:"127.0.0.1:25232",direction:"inbound",ports:[6401],caller_port:6401,reason:"waiting for answer",gate:{mode:"password",timeout:30,fails:3}}],
    stats:{total_connections:341,dropped:5,gate_pass:322,gate_fail:14,bytes_in:2282153,bytes_out:26553965},
    gate:{mode:"backspace",timeout:20,fails:3},
    blocklist:[{ip:"192.0.2.71",kind:"timed",expires:time(-332)},{ip:"198.51.100.70",kind:"permanent"}],
    allowlist:["198.51.100.16","203.0.113.24"],
    events:[[1,"line 1: waiting for the BBS to answer"],[498,"line 0: caller 192.0.2.64 connected"],[960,"line 1: hangup requested"],[1752,"blocked 198.51.100.70 after repeated gate failures"],[3260,"allowlist updated"],[4827,"Serial /dev/ttyUSB0 reconnected"]].map(([n,text])=>({text,time:time(n)})),
    history:[[960,"198.51.100.16","CONNECTED",3824,12783,501521],[1752,"198.51.100.70","GATE_FAIL",0,0,0],[1920,"203.0.113.42","CONNECTED",281,2294,34124],[5266,"203.0.113.24","CONNECTED",529,541,6903],[7899,"192.0.2.71","BLOCKED",0,0,0]].map(([n,ip,result,duration,bytes_in,bytes_out])=>({time:time(n),ip,result,duration,bytes_in,bytes_out})),
    traffic_content:true,traffic:[t("out","\x93\x9fFROZEN FLOPPY BBS\r\x1e=================\r"),t("out","\x05[M] MESSAGES    [F] FILES    [L] LOGOFF\r"),t("out","\x9eYOUR CHOICE? "),t("in","M\r"),t("out","\x93\x9fMESSAGE BOARDS\r"),t("out","\x051  GENERAL\r2  DEMOSCENE\r3  C64 HARDWARE\r"),t("out","\x9eSELECT BOARD: "),t("in","2\r"),t("out","\x93\x9fDEMOSCENE\r\x1eNEW MESSAGES: 3\r"),t("out","\x05READ NEXT MESSAGE? (Y/N) "),t("in","Y\r")],
    series:{hour_calls:[4,3,2,4,0,0,1,1,2,0,3,7,3,1,0,2,4,3,5,4,7,8,7,3],hour_fail:[0,0,0,1,0,0,0,0,0,1,0,0,0,0,2,0,0,0,0,0,0,1,0,1],min_in:minutes,min_out:minutes.map((x,i)=>x?Math.floor(Math.abs(4111*Math.cos(i*.83))):0)}};
  const event = (age, state, reason, previous_ms) => ({time:time(age), state, reason, previous_ms});
  const hours = [7,3,1,1,0,0,1,1,4,4,6,6,8,7,9,10,8,14,20,19,25,32,20,11];
  snapshot.analytics = {calls:hours.reduce((n,x) => n+x, 0), unique:102, returning:37, average_s:984, longest_s:7718, hours};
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
  snapshot.lines[1].timeline = [
    event(1, "ringing", "waiting for answer", 2447),
    event(3, "gating", "pre-connect", 957000),
    event(960, "idle", "operator hangup", 3824000)
  ];
  window.__TCPSER_SNAPSHOT__ = snapshot;
})();
