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
  wifi:false, remote:false, light:true, locked:false, lockNotice:0, page:{}, turns:0, scroll:0});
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
  const name = st.libList ? `library_l${st.libPage}` : `library_c${st.libPage}`;
  let html = img(name);
  for (const [t, x, y, w, h] of S.hot[name]) {
    let act;
    if (t === "") act = x < 300 ? "libprev" : "libnext";
    else if (t === "Find") act = "say:Find opens the keyboard on the reader.";
    else if (t === "+") act = "say:On the reader, books come in over USB, monoleaf. Drop or OPDS.";
    else if (t === "Audiobooks" || t === "Authors" || t === "Collections") act = `say:${t} is not part of this demo.`;
    else if (t === "Recent") act = "none";
    else { const i = BOOKS.findIndex(b => b === t || (t.endsWith("...") && b.startsWith(t.slice(0, -3)))); act = i >= 0 ? "open:" + i : "none"; }
    html += spot(act, x, y, w, h, t);
  }
  return html;
}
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

// ---------- the reading page ----------
const PAGE_W = 636, GAP = 48;   // the reader's default margins: 24 px left and right
function readerView() {
  const b = st.open, t = T[b];
  const body = t ? `<h2>${esc(t.chapter)}</h2>` + t.paras.map((p, i) => `<p class="${i ? "" : "first"}">${esc(p)}</p>`).join("")
      + `<p class="end">End of the demo text. On the reader, the book goes on.</p>`
    : `<h2>${esc(BOOKS[b])}</h2><p class="first">This demo has text for the first three books only. On the reader, every book on your card opens here with its own pages.</p>`;
  return `<div class="page"><div class="flow" id="flow">${body}</div></div><div class="foot"><span id="pg"></span><span id="pct"></span></div>`;
}
const readerPages = () => { const f = $("flow"); return f ? Math.max(1, Math.round((f.scrollWidth + GAP) / (PAGE_W + GAP))) : 1; };
function layoutPage() {
  const f = $("flow"); if (!f) return;
  const n = readerPages(), b = st.open, p = Math.min(st.page[b] || 0, n - 1); st.page[b] = p;
  f.style.transform = `translateX(${-p * (PAGE_W + GAP)}px)`;
  const pct = Math.min(1000, Math.round((p + 1) / n * 1000));
  $("pg").textContent = `${p + 1} / ${n}`;
  $("pct").textContent = `${Math.floor(pct / 10)}.${pct % 10}%`;
}

// ---------- render ----------
function render() {
  let html = "";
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
function go(view, kind = "ui") { st.view = view; st.qc = false; render(); refresh(kind); }
function openBook(i) { if (i < 3) st.current = i; st.open = i; go("reader", "full"); }   // Home has pictures for the first three
function turn(dir) {
  if (st.qc) return;
  if (st.view === "reader") {
    const n = readerPages(), p = (st.page[st.open] || 0) + dir;
    if (p < 0 || p >= n) { if (p >= n) toast("End of the demo text"); return; }
    st.page[st.open] = p; layoutPage(); pageTurned();
  } else if (st.view === "library") {
    const p = st.libPage + dir;
    if (p < 0 || p >= (st.libList ? 2 : 3)) return; st.libPage = p; render(); pageTurned();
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
    case "choose": st.layout = +v; go("home", "full"); return;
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
  if (st.view === "start") return;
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
  if (st.view === "reader" && !st.qc) {
    if (p.x < W / 3) turn(-1); else if (p.x > W * 2 / 3) turn(1);
    else toast("The reading menu opens here on the reader. It is not part of this demo yet.");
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
  clearTimeout(homeHold); if (holdDone || st.view === "start") return;
  if (st.view === "chooser") st.layout = 0;   // Home on this page keeps Minimal
  go("home", st.view === "chooser" ? "full" : "ui");
});
$("keyHome").addEventListener("pointerleave", () => clearTimeout(homeHold));
$("keyPrev").addEventListener("click", () => { if (st.locked) return; if (st.view === "home" && !st.qc) { act("library"); return; } turn(-1); });
$("keyNext").addEventListener("click", () => { if (st.locked) return; if (st.view === "home" && !st.qc) { openBook(st.current); return; } turn(1); });
document.addEventListener("keydown", e => {
  if (e.key === "ArrowRight" || e.key === "PageDown" || e.key === "ArrowDown") turn(1);
  else if (e.key === "ArrowLeft" || e.key === "PageUp" || e.key === "ArrowUp") turn(-1);
  else if (e.key === "Escape") { if (st.qc) act("closeqc"); else if (st.view !== "start" && st.view !== "chooser") go("home"); }
});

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
