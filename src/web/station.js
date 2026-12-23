/* The station lettering is shared by the console, wall display and idle screen. */
"use strict";
window.tcpserStation = (() => {
  function svg(tag, attrs) {
    const node = document.createElementNS("http://www.w3.org/2000/svg", tag);
    for (const [k,v] of Object.entries(attrs)) node.setAttribute(k, v);
    return node;
  }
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
      "%":"2313086462", "*":"14083e0814", "?":"0201510906", "+":"08083e0808",
      "&":"3649552250", "@":"3e415d551e", "#":"147f147f14", ",":"0050300000",
      "Å":"7814151478", "Ä":"7914141479", "Ö":"3944444439"
    };
  function masthead(h, name) {
    if (h.title === name) return;
    h.title = name;
    const text = [...name.toUpperCase()];
    if (!text.length || text.length > 24 || text.some(ch => !glyphs[ch])) { h.textContent = name; return; }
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

  return {masthead, glyphs, svg};
})();
