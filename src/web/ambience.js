/* Local display effects only. No audio files, remote artwork or caller data. */
"use strict";
window.createAmbience = function ({$, remember, seconds, glyphs, demo, prefersStill}) {
  const panel = $("preferences"), delay = $("delay"), sound = $("sound");
  const overlay = $("attract"), canvas = overlay.querySelector("canvas");
  const ctx = canvas.getContext("2d");
  let audio, snapshot, idleSince = Date.now(), started = 0, preview = false;

  // A low-volume two-tone phone bell, rising carrier and falling disconnect.
  function play(state, wait = 0) {
    if (!sound.checked || !audio || audio.state !== "running" || document.hidden) return;
    function tone(hz, offset, length, end = hz) {
      const oscillator = audio.createOscillator(), envelope = audio.createGain();
      const t = audio.currentTime + wait + offset;
      oscillator.type = "triangle";
      oscillator.frequency.setValueAtTime(hz, t);
      oscillator.frequency.exponentialRampToValueAtTime(end, t + length);
      envelope.gain.setValueAtTime(0, t);
      envelope.gain.linearRampToValueAtTime(.056, t + .012);
      envelope.gain.exponentialRampToValueAtTime(.0001, t + length);
      oscillator.connect(envelope).connect(audio.destination);
      oscillator.start(t);
      oscillator.stop(t + length);
    }
    if (state === "ringing") {
      for (const offset of [0,.12,.24,.36]) { tone(440,offset,.22); tone(480,offset,.22); }
    } else if (state === "connected") {
      tone(1200,0,.19,2200); tone(1800,.13,.22); tone(2100,.26,.38);
    } else if (state === "idle") {
      tone(460,0,.15); tone(330,.12,.29,170);
    }
  }
  sound.onchange = async () => {
    if (!sound.checked) return;
    try {
      if (!audio) audio = new AudioContext();
      await audio.resume();
      play("ringing");
    } catch (e) {
      sound.checked = false;
      $("audio-note").textContent = "Audio is unavailable in this browser.";
    }
  };

  const colours = ["#9696ff","#80eeff","#a9ffbb","#fff27d","#ff9abc","#c296ff"];
  const blue = "#363697", ink = "#16164e", white = "#ffffff";
  function rect(x,y,w,h,colour) {
    ctx.fillStyle = colour;
    ctx.fillRect(x,y,w,h);
  }
  // Keep each letter on the same pixel grid as the art.
  function text(str, row, scale = 1, colour = white, x) {
    const letters = Array.from(str.toUpperCase()).slice(0, Math.floor(canvas.width/8/scale));
    if (x === undefined) x = canvas.width/2 - letters.length*4*scale;
    letters.forEach((letter,i) => {
      const bitmap = glyphs[letter] || glyphs["?"];
      for (let col = 0; col < 5; col++) {
        const bits = parseInt(bitmap.slice(col*2, col*2+2),16);
        for (let y = 0; y < 7; y++)
          if (bits & (1 << y)) rect(x + (i*8+col+1)*scale, row*8 + y*scale, scale, scale, colour);
      }
    });
  }
  // Half-block character cells form a floppy. The label scrolls in colour.
  function disk(x, y, frame) {
    const art = [
      "██▄▄▄▄▄▄▄▄▄ ","██▌░░░░██▐█◣","██▌░░░░██▐██","██▌░░░░░░▐██",
      "██▀▀▀▀▀▀▀▀██","████████████","█▌        ▐█","█▌========▐█",
      "█▌========▐█","█▌========▐█","█▌        ▐█","▀▀▀▀▀▀▀▀▀▀▀▀"
    ];
    const blocks = {"█":[0,0,8,8],"▄":[0,4,8,4],"▀":[0,0,8,4],"▌":[0,0,4,8],"▐":[4,0,4,8]};
    rect(x+4,y+8,96,88,ink);
    rect(x,y+8,96,84,blue);
    art.forEach((row,j) => [...row].forEach((glyph,i) => {
      const left = x+i*8, top = y+j*8, cell = blocks[glyph];
      if (cell) rect(left+cell[0],top+cell[1],cell[2],cell[3],colours[1]);
      if (glyph === "░") rect(left,top,8,8,colours[0]);
      if (glyph === "=") rect(left,top,8,8,colours[(j+frame)%6]);
      if (glyph === "◣") for (let k=0;k<8;k++) rect(left,top+k,k+1,1,colours[1]);
    }));
  }
  // Keep the 40 × 25 layout on a wall display. On a portrait screen,
  // typeset the same artwork on 24 columns instead of shrinking the type.
  const portrait = matchMedia("(max-aspect-ratio: 4/5)");
  function stationName(row, colour, large) {
    const name = snapshot.name.toUpperCase().trim();
    const columns = canvas.width / 8;
    const size = large && (name.length <= columns/2 ||
      (portrait.matches && name.length <= columns && name.split(" ").every(w => w.length <= columns/2))) ? 2 : 1;
    const limit = columns / size;
    const lines = [];
    let rest = name;
    while (rest.length > limit) {
      const split = rest.lastIndexOf(" ",limit);
      const n = split > 0 ? split : limit;
      lines.push(rest.slice(0,n));
      rest = rest.slice(n).trimStart();
    }
    lines.push(rest);
    const step = size + 1;
    lines.forEach((line,i) => {
      const y = row + (i-(lines.length-1)/2)*step;
      if (large) text(line,y+.5,size,ink);
      text(line,y,size,colour);
    });
  }
  function draw() {
    const tall = portrait.matches;
    const width = tall ? 192 : 320, height = tall ? 320 : 200;
    if (canvas.width !== width) { canvas.width = width; canvas.height = height; }
    const elapsed = Date.now() - started;
    const frame = prefersStill ? 0 : Math.floor(elapsed/250);
    const scene = Math.floor(elapsed/4000) % 3;
    const a = snapshot.activity, today = a.days[a.days.length-1];
    rect(0,0,width,height,blue);
    text(demo ? "*** TCPSER DEMO ***" : "*** TCPSER ***",1,1,colours[0]);
    for (const y of [23,height-28])
      for (let x=0;x<width;x+=8) rect(x,y,8,3,colours[(Math.floor(x/32)+frame)%6]);
    if (scene === 0) {
      text("WELCOME TO",tall ? 8 : 5,1,colours[1]);
      stationName(tall ? 15 : 8,white,true);
      text("BULLETIN BOARD SYSTEM",tall ? 22 : 12,1,colours[3]);
      const port = "TCP " + snapshot.listen_port, speed = snapshot.lines[0].speed + " BAUD";
      if (tall) {
        text(port,28,1,colours[1]);
        text(speed,30,1,colours[1]);
      } else text(port + "   /   " + speed,16,1,colours[1]);
    } else if (scene === 1) {
      text("BBS RECORDS",tall ? 6 : 5,2,colours[3]);
      const rows = [["ANSWERED TODAY", today.answered], ["BUSY TODAY", today.busy],
        ["PEAK IN 24H", a.peak_24h], ["LONGEST CALL", a.last ? seconds(a.longest_s) : "-"]];
      rows.forEach(([label,value],i) => {
        if (tall) {
          text(label,11+i*6,1,colours[1]);
          text(String(value),13+i*6,2);
        } else {
          text(label,10+i*2,1,colours[1],40);
          text(String(value).padStart(8),10+i*2,1,white,216);
        }
      });
    } else {
      disk(width/2-48,tall ? 64 : 35,frame);
      stationName(tall ? 27 : 18,colours[3],tall);
    }
    const message = preview ? "TAP OR PRESS A KEY" : tall ? "WAITING FOR A CALLER" : "READY. WAITING FOR A CALLER";
    text(message,height/8-2,1,colours[2]);
    if (!preview && frame%4 < 2) rect(width/2+message.length*4+4,height-16,6,7,colours[2]);
  }

  let returnTo;
  function wake() {
    idleSince = Date.now();
    if (overlay.hidden) return;
    preview = false;
    overlay.hidden = true;
    $("dashboard").inert = false;
    if (returnTo?.isConnected) returnTo.focus({preventScroll:true});
  }
  function idle(d) {
    return !d.maintenance && d.lines.length && d.lines.every(l => l.state === "idle" && l.link === "attached");
  }
  function show(manual) {
    if (!snapshot?.lines.length || !ctx) return;
    returnTo = document.activeElement;
    started = Date.now();
    preview = manual;
    overlay.hidden = false;
    $("dashboard").inert = true;
    overlay.focus({preventScroll:true});
    draw();
  }
  const saved = remember("delay");
  if (prefersStill) delay.value = "0";
  else if (Array.from(delay.options).some(o => o.value === saved)) delay.value = saved;
  else if (demo) delay.value = "3";
  delay.onchange = () => remember("delay", delay.value);
  $("settings").onclick = () => panel.showModal();
  $("preview").onclick = () => { panel.close(); show(true); };
  $("idle-preview").onclick = () => show(true);
  document.addEventListener("keydown", e => {
    if (!overlay.hidden) e.preventDefault();
    wake();
  });
  for (const event of ["pointerdown","pointermove","wheel"]) document.addEventListener(event, wake);
  return {
    update(d) {
      const old = snapshot;
      snapshot = d;
      $("preview").disabled = $("idle-preview").disabled = !ctx || !d.lines.length;
      if (old) {
        for (const l of d.lines) {
          const prev = old.lines.find(p => p.id === l.id);
          if (!prev) continue;
          if (prev.state === l.state && prev.timeline[0]?.time === l.timeline[0]?.time) continue;
          wake();
          // With S0=1 the ring and answer can fall inside one status poll.
          const fastAnswer = l.state === "connected" && prev.state !== "ringing" && l.timeline[1]?.state === "ringing";
          if (fastAnswer) play("ringing");
          if (l.state !== "idle" || prev.state === "connected" || l.timeline[1]?.state === "connected")
            play(l.state, fastAnswer ? .52 : 0);
        }
      }
      if ((!preview && !idle(d)) || (old && old.maintenance !== d.maintenance)) wake();
    },
    tick() {
      if (panel.open || document.hidden || !snapshot) return;
      if (preview && Date.now() - started >= 12000) wake();
      if (!overlay.hidden) draw();
      else if (Number(delay.value) && Date.now() - idleSince >= Number(delay.value)*1000 &&
          idle(snapshot)) show(false);
    },
    reset() {
      snapshot = null;
      $("preview").disabled = $("idle-preview").disabled = true;
      if (panel.open) panel.close();
      wake();
    }
  };
};
