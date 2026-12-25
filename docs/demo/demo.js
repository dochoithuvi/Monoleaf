"use strict";
// monoleaf. interface demo. Nothing is stored or sent. The screens are pictures drawn by Monoleaf's own interface code
// (1.7.7) on a computer, in the panel's 16 greys; the page you read is laid out here with the reader's font, size and margins.
(() => {
const W = 684, H = 1216;
const $ = id => document.getElementById(id);
const screen = $("screen"), wrap = $("wrap"), flash = $("flash"), glow = $("glow");
const S = window.SHOTS, T = window.TEXTS;
const esc = s => String(s).replace(/[&<>"]/g, c => ({"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;"}[c]));

const BOOKS = ["Pride and Prejudice","Moby-Dick","Alice's Adventures in Wonderland","Frankenstein","Dracula","The Time Machine",
  "Treasure Island","Walden","The Great Gatsby","Jane Eyre","The Adventures of Sherlock Holmes","Wuthering Heights"];
const LAYOUT = ["m", "c", "o"];
const fresh = () => ({view:"start", layout:0, current:0, open:0, libList:false, libPage:0, qc:false,
  prof:1, full:5, look:"Medium", tog:{ui:true,images:true,tones:true,battery:true},
  wifi:false, remote:false, light:true, locked:false, lockNotice:0, page:{}, turns:0, scroll:0,
  sheet:0, size:36, gap:0, margin:1, info:1, style:0, power:"on", chosen:false});
let st = fresh(), bootTimer = 0;

// ---------- e-ink refresh look ----------
let flashTimers = [];
function refresh(kind) {
  flashTimers.forEach(clearTimeout); flashTimers = [];
  const steps = kind === "full" ? [["black",150],["white",110]]
    : st.prof === 0 ? [["black",90],["white",70]] : st.prof === 1 ? [["grey",70]] : [];
  let t = 0; flash.className = "flash";
  for (const [c, d] of steps) { flashTimers.push(setTimeout(() => flash.className = "flash " + c, t)); t += d; }
  flashTimers.push(setTimeout(() => flash.className = "flash", t));
}
function pageTurned() { st.turns++; refresh(st.turns % st.full === 0 ? "full" : "page"); }
function applyLight() { glow.style.opacity = st.light ? 1 : 0; glow.style.background = "rgba(255,205,150,.07)"; }
function toast(text) {
  for (const old of screen.querySelectorAll(".toast")) old.remove();
  const t = document.createElement("div"); t.className = "toast"; t.textContent = text; screen.appendChild(t);
  setTimeout(() => t.remove(), 2300);
}

// ---------- pictures, hotspots and the pieces that change ----------
const img = (name, x = 0, y = 0) => `<img class="pic" src="./shots/${name}.png" style="left:${x}px;top:${y}px" alt="" draggable="false">`;
const spot = (act, x, y, w, h, label) => `<div class="hot" data-act="${esc(act)}" style="left:${x}px;top:${y}px;width:${w}px;height:${h}px" title="${esc(label || "")}"></div>`;
const sprite = key => { const s = S.sprites[key]; return s ? img(s[0], s[1], s[2]) : ""; };
const recentOf = c => [0,1,2,3].filter(i => i !== c).slice(0, 3);

function homeView() {
  const name = `home_${LAYOUT[st.layout]}_${st.current}`;
  let html = img(name), books = recentOf(st.current), r = 0, pending = null;
  for (const [t, x, y, w, h] of S.hot[name]) {
    let act = "";
    if (t === BOOKS[st.current] || t === "Continue") act = "open:" + st.current;
    else if (t === "BOOK") act = "open:" + books[r++];
    else if (t.startsWith("All books") || t === "Library") act = "library";
    else if (t === "Settings") act = "settings";
    else if (t === "" && y < 100) act = "qc";
    else if (t === "") { pending = [x, y, w, h]; continue; }   // a key's icon: it does what its word below does
    if (pending) { html += spot(act, ...pending, t); pending = null; }
    html += spot(act, x, y, w, h, act === "qc" ? "Quick controls" : t);
  }
  return html;
}
function libraryView() {
  const grid = st.layout === 2;   // One book has its own library: a grid of covers
  const name = grid ? `library_g${st.libPage}` : st.libList ? `library_l${st.libPage}` : `library_c${st.libPage}`;
  let html = img(name);
  for (const [t, x, y, w, h] of S.hot[name]) {
    let act;
    if (t === "" || t === "‹" || t === "›") act = (t === "‹" || (t === "" && x < 300)) ? "libprev" : "libnext";
    else if (t === "Find" || t === "Search") act = "say:Search opens the keyboard on the reader.";
    else if (t === "+" || t === "Import") act = "say:On the reader, books come in over USB, monoleaf. Drop or OPDS.";
    else if (["Audiobooks","Audio","Authors","Collections"].includes(t)) act = `say:${t} is not part of this demo.`;
    else if (t === "Recent" || t === "Books") act = "none";
    else { const i = BOOKS.findIndex(b => b === t || (t.endsWith("...") && b.startsWith(t.slice(0, -3)))); act = i >= 0 ? "open:" + i : "none"; }
    html += spot(act, x, y, w, h, t);
  }
  return html;
}
const libPages = () => st.layout === 2 ? 2 : st.libList ? 2 : 3;
function settingsView() {
  let html = img("settings");
  for (const [t, x, y, w, h] of S.hot.settings) {
    const act = t === "" ? "home" : t === "Display" ? "display" : `say:${t} is not part of this demo. Display is.`;
    html += spot(act, x, y, w, h, t || "Back");
  }
  return html;
}
function displayView() {
  const groups = {home:["Minimal","Classic","One book"], lib:["Covers","List"], look:["Crisp","Strong","Medium","Light"],
    prof:["Fast","Balanced","Clear"], full:["5","10","15","20"]};
  const current = {home:groups.home[st.layout], lib:st.libList ? "List" : "Covers", look:st.look,
    prof:["Clear","Balanced","Fast"][st.prof], full:String(st.full)};
  const base = {home:"Minimal", lib:"Covers", look:"Medium", prof:"Balanced", full:"5"};
  let inner = img("display_page");
  for (const g in groups) if (current[g] !== base[g]) inner += sprite("d_off_" + base[g]) + sprite("d_on_" + current[g]);
  for (const k in st.tog) if (!st.tog[k]) inner += sprite(`d_tog_${k}_off`);
  for (const [t, x, y, w, h] of S.hot.display) {
    const g = Object.keys(groups).find(k => groups[k].includes(t));
    const names = {"tog:ui":"Sharp UI text", "tog:images":"EPUB images", "tog:tones":"Smooth image tones", "tog:battery":"Battery percentage"};
    inner += spot(g ? `pick:${g}:${t}` : t, x, y, w, h, names[t] || t);
  }
  return `${img("display_head")}${spot("settings", 9, 68, 68, 73, "Back")}
  <div class="tall" style="top:144px;height:${S.display_h}px"><div class="tall-in" style="transform:translateY(${-st.scroll}px)">${inner}</div></div>`;
}
function qcView() {
  let html = `<div class="qc-shade" data-act="closeqc"></div><div class="qc-panel">${img("qc")}`;
  if (st.wifi) html += sprite("qc_wifi_on");
  if (st.remote) html += sprite("qc_remote_on");
  if (!st.light) html += sprite("qc_light_off") + sprite("qc_bright_off");
  if (st.full !== 5) html += sprite("qc_every" + st.full);
  if (st.prof !== 1) html += sprite("qc_prof" + st.prof);
  for (const [t, x, y, w, h] of S.hot.qc) {
    const act = {"Wi-Fi":"t:wifi", "Remote":"t:remote", "Light":"t:light", "Touch":"t:lock", "Clear":"prof:0", "Balanced":"prof:1",
      "Fast":"prof:2", "Settings  >":"settings"}[t]
      || (t.startsWith("Every") ? "t:every" : t === "" ? "say:Brightness and warmth move with a finger on the reader." : "none");
    html += spot(act, x, y, w, h, t);
  }
  return html + "</div>";
}

// ---------- the reading page and its menu ----------
// Margin presets of the reader (left, right, top, bottom); line box of Readerly is 1.35 em, plus 10 % when spacing is 0.
const MARGINS = [[16,16,16,12],[24,24,24,16],[40,40,36,24],[56,56,48,32]];
const STYLES = [[400,"normal"],[700,"normal"],[400,"italic"],[700,"italic"]];
function pageBox() {
  const [l, r, t, b] = MARGINS[st.margin], foot = st.info ? 45 : 0;
  return {l, r, t, w: W - l - r, h: H - t - b - foot, foot};
}
function readerView() {
  const b = st.open, t = T[b], box = pageBox();
  const body = t ? `<h2>${esc(t.chapter)}</h2>` + t.paras.map((p, i) => `<p class="${i ? "" : "first"}">${esc(p)}</p>`).join("")
      + `<p class="end">End of the demo text. On the reader, the book goes on.</p>`
    : `<h2>${esc(BOOKS[b])}</h2><p class="first">This demo has text for the first three books only. On the reader, every book on your card opens here with its own pages.</p>`;
  const line = st.gap ? st.size * 1.35 + st.gap : st.size * 1.35 * 1.1;
  const [weight, style] = STYLES[st.style];
  let html = `<div class="page" style="left:${box.l}px;top:${box.t}px;width:${box.w}px;height:${box.h}px">
    <div class="flow${st.look === "Crisp" ? " crisp" : ""}" id="flow" style="font-size:${st.size}px;line-height:${line.toFixed(1)}px;font-weight:${weight};font-style:${style};column-width:${box.w}px;column-gap:${box.l + box.r}px">${body}</div></div>`;
  if (st.info) html += `<div class="foot" style="left:${box.l}px;right:${box.r}px;top:${H - box.foot}px"><span id="pg"></span>${st.info === 2 ? `<span class="mid">${esc(t ? t.chapter : BOOKS[b])}</span>` : ""}<span id="pct"></span></div>`;
  if (st.sheet) html += sheetView();
  return html;
}
const strip = (key, index) => { const s = S.strips[key]; return `<div class="strip" style="top:${s.y}px;height:${s.h}px;background-image:url(./shots/strip_${key}.png);background-position:0 ${-index * s.h}px"></div>`; };
function sheetView() {
  const fonts = st.sheet === 1, name = fonts ? "sheet_fonts" : "sheet_settings";
  let html = (fonts ? `<div class="hot" data-act="closesheet" style="left:0;top:65px;width:684px;height:543px"></div>` : "")
    + img("reader_status") + img(name, 0, fonts ? 608 : 65);
  if (fonts) html += strip("style", st.style) + strip("size", st.size - 20);
  else html += strip("gap", st.gap) + strip("margin", st.margin) + strip("look", ["Crisp","Strong","Medium","Light"].indexOf(st.look)) + strip("info", st.info === 0 ? 0 : st.info === 1 ? 1 : 2);
  for (const [t, x, y, w, h] of S.hot[name]) {
    let act = "none", label = t;
    if (t.startsWith("tab:")) { const k = +t.slice(4); act = k === 1 || k === 3 ? "sheet:" + k : `say:${k ? "Bookmarks" : "Contents"} are not part of this demo.`; label = ["Contents","Typeface","Bookmarks","Reading settings"][k]; }
    else if (t === "" && w < 80 && h < 50) { act = "closesheet"; label = "Close"; }
    else if (t === "" && h > 60) { const what = fonts ? "size" : y < 300 ? "gap" : "margin"; act = `step:${what}:${x < 300 ? -1 : 1}`; label = x < 300 ? "Less" : "More"; }
    else if (t === "Get fonts") act = "say:On the reader, Get fonts downloads more typefaces to the card.";
    else if (t === "More settings") act = "say:More settings is not part of this demo.";
    else if (["Regular","Bold","Italic","Bold Italic"].includes(t)) act = "style:" + ["Regular","Bold","Italic","Bold Italic"].indexOf(t);
    else if (["Crisp","Strong","Medium","Light"].includes(t)) act = "look:" + t;
    else if (["Off","Minimal","Full"].includes(t)) act = "info:" + ["Off","Minimal","Full"].indexOf(t);
    html += spot(act, x, y, w, h, label);
  }
  return html;
}
const readerPages = () => { const f = $("flow"); if (!f) return 1; const b = pageBox(), step = b.w + b.l + b.r; return Math.max(1, Math.round((f.scrollWidth + b.l + b.r) / step)); };
function layoutPage() {
  const f = $("flow"); if (!f) return;
  const n = readerPages(), b = st.open, p = Math.min(st.page[b] || 0, n - 1); st.page[b] = p;
  const box = pageBox();
  f.style.transform = `translateX(${-p * (box.w + box.l + box.r)}px)`;
  const pct = Math.min(1000, Math.round((p + 1) / n * 1000));
  if ($("pg")) $("pg").textContent = `${p + 1} / ${n}`;
  if ($("pct")) $("pct").textContent = `${Math.floor(pct / 10)}.${pct % 10}%`;
}

// ---------- render ----------
function render() {
  let html = "";
  if (st.power !== "on") {   // the reader's own standby and powered-off screens, with the book last read
    screen.innerHTML = img((st.power === "sleep" ? "standby_" : "poweroff_") + st.current); glow.style.opacity = 0; return;
  }
  switch (st.view) {
    case "start": html = img("start"); break;
    case "chooser": html = img("first_home") + S.hot.first_home.map(([t, x, y, w, h], i) => spot("choose:" + i, x, y, w, h, t)).join(""); break;
    case "home": html = homeView(); break;
    case "library": html = libraryView(); break;
    case "reader": html = readerView(); break;
    case "settings": html = settingsView(); break;
    case "display": html = displayView(); break;
  }
  if (st.qc) html += qcView();
  screen.innerHTML = html;
  if (st.view === "reader") { layoutPage(); document.fonts.ready.then(layoutPage); }
  applyLight();
}
function go(view, kind = "ui") { st.view = view; st.qc = false; st.sheet = 0; render(); refresh(kind); }
function openBook(i) { if (i < 3) st.current = i; st.open = i; go("reader", "full"); }   // Home has pictures for the first three
function turn(dir) {
  if (st.qc) return;
  if (st.view === "reader") {
    if (st.sheet) return;
    const n = readerPages(), p = (st.page[st.open] || 0) + dir;
    if (p < 0 || p >= n) { if (p >= n) toast("End of the demo text"); return; }
    st.page[st.open] = p; layoutPage(); pageTurned();
  } else if (st.view === "library") {
    const p = st.libPage + dir;
    if (p < 0 || p >= libPages()) return; st.libPage = p; render(); pageTurned();
  } else if (st.view === "display") {
    const s = dir > 0 ? S.display_max : 0; if (s === st.scroll) return; st.scroll = s; render(); refresh("ui");
  }
}

// ---------- actions ----------
function act(a) {
  const [k, v] = a.split(/:(.*)/s);
  switch (k) {
    case "none": return;
    case "say": toast(v); return;
    case "choose": st.layout = +v; st.chosen = true; go("home", "full"); return;
    case "open": openBook(+v); return;
    case "home": go("home"); return;
    case "library": st.libPage = 0; go("library"); return;
    case "libprev": turn(-1); return;
    case "libnext": turn(1); return;
    case "settings": go("settings"); return;
    case "display": st.scroll = 0; go("display"); return;
    case "qc": st.qc = true; render(); refresh("ui"); return;
    case "closeqc": st.qc = false; render(); refresh("ui"); return;
    case "prof": st.prof = +v; render(); refresh("ui"); return;
    case "pick": {
      const [g, t] = v.split(/:(.*)/s);
      if (g === "home") { st.layout = ["Minimal","Classic","One book"].indexOf(t); render(); refresh("ui"); toast("Home layout saved"); return; }
      if (g === "lib") { st.libList = t === "List"; st.libPage = 0; }
      if (g === "look") st.look = t;
      if (g === "prof") st.prof = {Clear:0, Balanced:1, Fast:2}[t];
      if (g === "full") st.full = +t;
      render(); refresh("ui"); return;
    }
    case "tog": st.tog[v] = !st.tog[v]; render(); refresh("ui"); return;
    case "sheet": st.sheet = +v; render(); refresh("ui"); return;
    case "closesheet": st.sheet = 0; render(); refresh("ui"); return;
    case "step": {
      const [what, d] = v.split(":"), lim = {size:[20,80], gap:[0,48], margin:[0,3]}[what];
      const next = Math.max(lim[0], Math.min(lim[1], st[what] + +d)); if (next === st[what]) return;
      st[what] = next; render(); refresh("page"); return;
    }
    case "style": st.style = +v; render(); refresh("page"); return;
    case "look": st.look = v; render(); refresh("page"); return;
    case "info": st.info = +v; render(); refresh("ui"); return;
    case "t": {
      if (v === "wifi") st.wifi = !st.wifi;
      if (v === "remote") st.remote = !st.remote;
      if (v === "light") st.light = !st.light;
      if (v === "every") { const o = [5,10,15,20]; st.full = o[(o.indexOf(st.full) + 1) % o.length]; }
      if (v === "lock") { st.qc = false; st.locked = true; st.lockNotice = Date.now(); render(); refresh("ui"); toast("Touch locked. Hold Home to unlock."); return; }
      render(); refresh("ui"); return;
    }
  }
}

// ---------- input: taps and swipes, in screen pixels ----------
let scale = 1, down = null;
const toScreen = e => { const r = wrap.getBoundingClientRect(); return {x:(e.clientX - r.left) / scale, y:(e.clientY - r.top) / scale}; };
wrap.addEventListener("pointerdown", e => { down = toScreen(e); try { wrap.setPointerCapture(e.pointerId); } catch {} });
wrap.addEventListener("dragstart", e => e.preventDefault());
wrap.addEventListener("pointerup", e => {
  if (!down) return; const start = down; down = null;
  if (st.view === "start" || st.power !== "on") return;   // asleep or off, the screen takes no touch
  if (st.locked) {
    if (Date.now() - st.lockNotice > 4000) { st.lockNotice = Date.now(); toast("Touch locked. Hold Home to unlock."); }
    return;
  }
  const p = toScreen(e), dx = p.x - start.x, dy = p.y - start.y;
  const vertical = Math.abs(dy) >= 60 && Math.abs(dy) > 2 * Math.abs(dx), sideways = Math.abs(dx) >= 60 && Math.abs(dx) > 2 * Math.abs(dy);
  if (st.qc && vertical && dy < 0) { act("closeqc"); return; }
  if (!st.qc && st.view !== "chooser" && start.y <= 127 && vertical && dy > 0) { act("qc"); return; }
  if (!st.qc && st.view === "display" && vertical) { turn(dy < 0 ? 1 : -1); return; }
  if (!st.qc && sideways && (st.view === "reader" || st.view === "library")) { turn(dx < 0 ? 1 : -1); return; }
  if (Math.abs(dx) > 16 || Math.abs(dy) > 16) return;
  const hit = document.elementFromPoint(e.clientX, e.clientY), target = hit && hit.closest("[data-act]");
  if (target && screen.contains(target)) { act(target.dataset.act); return; }
  if (st.view === "reader" && !st.qc && !st.sheet) {
    if (p.x < W / 3) turn(-1); else if (p.x > W * 2 / 3) turn(1);
    else act("sheet:1");
  }
});
wrap.addEventListener("pointercancel", () => { down = null; });
wrap.addEventListener("wheel", e => {
  if (st.view === "display" && !st.qc && Math.abs(e.deltaY) > 20) { e.preventDefault(); turn(e.deltaY > 0 ? 1 : -1); }
}, {passive:false});

// Front keys. Holding Home unlocks touch; a short press goes Home.
let homeHold = 0, holdDone = false;
$("keyHome").addEventListener("pointerdown", () => {
  holdDone = false;
  homeHold = setTimeout(() => { if (st.locked) { st.locked = false; holdDone = true; toast("Touch unlocked"); } }, 1000);
});
$("keyHome").addEventListener("pointerup", () => {
  clearTimeout(homeHold); if (holdDone || st.view === "start" || st.power !== "on") return;
  if (st.view === "chooser") st.layout = 0;   // Home on this page keeps Minimal
  go("home", st.view === "chooser" ? "full" : "ui");
});
$("keyHome").addEventListener("pointerleave", () => clearTimeout(homeHold));
$("keyPrev").addEventListener("click", () => { if (st.locked || st.power !== "on") return; if (st.view === "home" && !st.qc) { act("library"); return; } turn(-1); });
$("keyNext").addEventListener("click", () => { if (st.locked || st.power !== "on") return; if (st.view === "home" && !st.qc) { openBook(st.current); return; } turn(1); });
document.addEventListener("keydown", e => {
  if (st.power !== "on") return;
  if (e.key === "ArrowRight" || e.key === "PageDown" || e.key === "ArrowDown") turn(1);
  else if (e.key === "ArrowLeft" || e.key === "PageUp" || e.key === "ArrowUp") turn(-1);
  else if (e.key === "Escape") { if (st.qc) act("closeqc"); else if (st.sheet) act("closesheet"); else if (st.view !== "start" && st.view !== "chooser") go("home"); }
});

// Power key, as the reader's defaults have it: a press sleeps or wakes (waking as soon as it goes down), and held for
// 3 seconds it switches the reader off. Asleep or off, only the power key does anything. A press switches it on again.
let powerHold = 0, powerUsed = false;
$("keyPower").addEventListener("pointerdown", () => {
  powerUsed = false; clearTimeout(powerHold);
  if (st.view === "start" && st.power === "on") { powerUsed = true; return; }
  if (st.power === "sleep") { st.power = "on"; powerUsed = true; render(); refresh("full"); }
  if (st.power === "on") powerHold = setTimeout(() => {
    powerUsed = true; clearTimeout(bootTimer); st.power = "off"; st.qc = false; st.sheet = 0; render(); refresh("full");
  }, 3000);
});
function powerRelease() {
  clearTimeout(powerHold); if (powerUsed) return; powerUsed = true;
  if (st.power === "on") { st.power = "sleep"; render(); refresh("full"); return; }
  if (st.power === "off") {   // switched on: the leaf, then Home (or the first-start page if no Home was chosen)
    st.power = "on"; st.view = "start"; st.qc = false; st.sheet = 0; render(); refresh("full");
    bootTimer = setTimeout(() => { go(st.chosen ? "home" : "chooser", "full"); }, 1800);
  }
}
$("keyPower").addEventListener("pointerup", powerRelease);
$("keyPower").addEventListener("pointerleave", () => clearTimeout(powerHold));

// ---------- size the screen to the window ----------
const EMBED = document.documentElement.classList.contains("embed");
function fit() {
  if (EMBED) {   // the iframe in the installer page: the device fills it, under the demo label
    scale = Math.max(.2, Math.min((window.innerWidth - 32) / W, (window.innerHeight - 112) / H));
    wrap.style.width = Math.round(W * scale) + "px"; wrap.style.height = Math.round(H * scale) + "px";
    screen.style.transform = `scale(${scale})`; return;
  }
  const narrow = window.innerWidth < 700;
  const availW = Math.min(window.innerWidth - (narrow ? 40 : 380), 520);
  const availH = window.innerHeight - (narrow ? 200 : 240);
  scale = Math.max(.28, Math.min(availW / W, availH / H));
  wrap.style.width = Math.round(W * scale) + "px"; wrap.style.height = Math.round(H * scale) + "px";
  screen.style.transform = `scale(${scale})`;
}
window.addEventListener("resize", fit);
function start() {
  clearTimeout(bootTimer); st = fresh(); render(); refresh("full");
  bootTimer = setTimeout(() => { st.view = "chooser"; render(); refresh("full"); }, 1800);
}
$("restart").addEventListener("click", start);
// fetch the main pictures early, so that a tap shows its page at once
function preload() { for (const n of ["first_home","home_m_0","home_c_0","home_o_0","library_c0","qc","settings","display_head","display_page"]) { const i = new Image(); i.src = `./shots/${n}.png`; } }
// In the installer page the rest waits for the first touch, so that the page's own downloads come first.
if (EMBED) { const st0 = new Image(); st0.src = "./shots/first_home.png"; wrap.addEventListener("pointerdown", preload, {once:true}); } else preload();
fit(); start();
})();
