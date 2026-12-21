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
  // 40 columns, 25 rows. Keep each letter on the same pixel grid as the art.
  function text(str, row, scale = 1, colour = white, x) {
    const letters = Array.from(str.toUpperCase()).slice(0, Math.floor(40/scale));
    if (x === undefined) x = 160 - letters.length*4*scale;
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
  function draw() {
    const elapsed = Date.now() - started;
    const frame = prefersStill ? 0 : Math.floor(elapsed/250);
    const scene = Math.floor(elapsed/4000) % 3;
    const a = snapshot.activity, today = a.days[a.days.length-1];
    const location = snapshot.name.toUpperCase();
    const size = location.length <= 20 ? 2 : 1;
    rect(0,0,320,200,blue);
    for (let i=0; i<32; i++) {
      const x = (i*83+13)%316, y = 32 + (i*i*31+5)%126;
      if (scene === 2 ? x>103 && x<215 : x>30 && x<285) continue;
      const colour = colours[(i+frame)%6];
      rect(x,y,1,1,colour);
      if ((frame+i)%9===0) { rect(x-1,y,3,1,colour); rect(x,y-1,1,3,colour); }
    }
    text(demo ? "*** TCPSER DEMO ***" : "*** TCPSER ***",1,1,colours[0]);
    for (const y of [23,172])
      for (let i=0;i<40;i++) rect(i*8,y,8,3,colours[(Math.floor(i/4)+frame)%6]);
    if (scene === 0) {
      text("WELCOME TO",5,1,colours[1]);
      text(location,8.5,size,ink);
      text(location,8,size);
      text("BULLETIN BOARD SYSTEM",12,1,colours[3]);
      text("TCP " + snapshot.listen_port + "   /   " + snapshot.lines[0].speed + " BAUD",16,1,colours[1]);
    } else if (scene === 1) {
      text("BBS RECORDS",5,2,colours[3]);
      const rows = [["ANSWERED TODAY", today.answered], ["BUSY TODAY", today.busy],
        ["PEAK IN 24H", a.peak_24h], ["LONGEST CALL", seconds(a.longest_s)]];
      rows.forEach(([label,value],i) => {
        text(label,10+i*2,1,colours[1],40);
        text(String(value).padStart(8),10+i*2,1,white,216);
      });
    } else {
      disk(112,35,frame);
      text(location,18,1,colours[3]);
    }
    const message = preview ? "PREVIEW - PRESS A KEY TO RETURN" : "READY. WAITING FOR A CALLER";
    text(message,23,1,colours[2]);
    if (!preview && frame%4 < 2) rect(276,184,6,7,colours[2]);
  }

  function wake() {
    idleSince = Date.now();
    preview = false;
    overlay.hidden = true;
    $("dashboard").inert = false;
  }
  function idle(d) {
    return !d.maintenance && d.lines.length && d.lines.every(l => l.state === "idle" && l.link === "attached");
  }
  function show(manual) {
    if (!snapshot?.lines.length || !ctx) return;
    started = Date.now();
    preview = manual;
    overlay.hidden = false;
    $("dashboard").inert = true;
    draw();
  }
  const saved = remember("delay");
  if (prefersStill) delay.value = "0";
  else if (Array.from(delay.options).some(o => o.value === saved)) delay.value = saved;
  else if (demo) delay.value = "3";
  delay.onchange = () => remember("delay", delay.value);
  $("settings").onclick = () => panel.showModal();
  $("preview").onclick = () => { panel.close(); show(true); };
  document.addEventListener("keydown", e => {
    if (!overlay.hidden) e.preventDefault();
    wake();
  });
  for (const event of ["pointerdown","pointermove","wheel"]) document.addEventListener(event, wake);
  return {
    update(d) {
      const old = snapshot;
      snapshot = d;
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
      if (panel.open) panel.close();
      wake();
    }
  };
};
