"use strict";
// monoleaf. interface demo: its state, the page you read, taps, swipes and keys. Nothing is stored or sent.
// screens.js draws the other screens; the page is laid out here with the reader's font, size, spacing and margins.
(() => {
const M = window.DEMO, {W, H, esc, text} = M, T = window.TEXTS;
const $ = id => document.getElementById(id);
const screen = $("screen"), wrap = $("wrap"), flash = $("flash"), glow = $("glow");

const fresh = () => ({view:"start", layout:0, current:0, open:0, libList:false, libPage:0, qc:false, language:"en-US",
  prof:1, full:5, look:"Medium", tog:{ui:true,images:true,tones:true,battery:true}, sleep:0,
  wifi:false, remote:false, light:true, level:26, warm:52, locked:false, lockNotice:0, page:{}, turns:0, scroll:0,
  sheet:0, menu:"", size:36, gap:0, margin:1, info:1, style:0, weight:0, align:1, hyph:1, para:12, letter:0, word:0, indent:2,
  hints:0, hintLang:"en", card:null, power:"on", chosen:false});
let st = fresh(), bootTimer = 0;

// ---------- files that are fetched only when they are needed: one language, one dictionary ----------
const wanted = {};
const load = src => wanted[src] = wanted[src] || new Promise((done, failed) => {
  const s = document.createElement("script"); s.src = M.file(src); s.onload = done;
  s.onerror = () => { delete wanted[src]; s.remove(); failed(); }; document.head.appendChild(s);
});
const withLanguage = code => window.LANGS[code] ? Promise.resolve() : load(`lang/${code}.js`);
const withWords = code => window.DICTS && window.DICTS[code] ? Promise.resolve() : load(`dict/${code}.js`);
const dictionary = () => ({"vi-VN":"vi", "es-ES":"es"})[st.language] || "en";
function setLanguage(code) {
  const asked = st;
  withLanguage(code).then(() => {
    if (st !== asked) return;
    st.language = code; st.hintLang = dictionary(); screen.lang = code; screen.style.fontFamily = M.family(code);
    if (st.view === "language") go("chooser", "full"); else { render(true); refresh("full"); }
  }, () => toast("This language could not be loaded. Is the browser online?"));
}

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
function applyLight() { const w = st.warm / 100; glow.style.opacity = st.light ? 1 : 0; glow.style.background = `rgba(255,${Math.round(240 - 70 * w)},${Math.round(215 - 130 * w)},${(.035 + .13 * st.level / 100).toFixed(3)})`; }
function toast(text) {
  for (const old of screen.querySelectorAll(".toast")) old.remove();
  const t = document.createElement("div"); t.className = "toast"; t.textContent = text; screen.appendChild(t);
  setTimeout(() => t.remove(), 2300);
}

// ---------- the reading page ----------
// Margin presets of the reader (left, right, top, bottom); line box of Readerly is 1.35 em, plus 10 % when spacing is 0.
const MARGINS = [[16,16,16,12],[24,24,24,16],[40,40,36,24],[56,56,48,32]];
const STYLES = [[400,"normal"],[700,"normal"],[400,"italic"],[700,"italic"]];
function pageBox() {
  const [l, r, t, b] = MARGINS[st.margin], foot = st.info ? 45 : 0;
  return {l, r, t, w: W - l - r, h: H - t - b - foot, foot};
}
const lineHeight = () => st.size * 1.35;
const hintSize = () => lineHeight() < 54 ? 18 : lineHeight() < 72 ? 23 : 30;
const hintRoom = () => st.hints ? hintSize() + 2 : 0;
function readerView() {
  const b = st.open, t = T[b], box = pageBox(), title = M.BOOKS[b][0];
  const body = t ? `<h2>${esc(t.chapter)}</h2>` + t.paras.map((p, i) => `<p class="${i ? "" : "first"}">${esc(p)}</p>`).join("")
      + `<p class="end">End of the demo text. On the reader, the book goes on.</p>`
    : `<h2>${esc(title)}</h2><p class="first">This demo has text for the first three books only. On the reader, every book on your card opens here with its own pages.</p>`;
  const lh = lineHeight(), gap = st.gap || lh * .1, room = hintRoom(), line = Math.max(lh + room, lh + gap + Math.max(0, room - gap / 2));
  const [weight, style] = STYLES[st.style];
  // The weight setting widens every stroke by that many 1/128 of the line height.
  let html = `<div class="page" id="page" style="left:${box.l}px;top:${box.t}px;width:${box.w}px;height:${box.h}px">
    <div class="flow${st.look === "Crisp" ? " crisp" : ""}" id="flow" lang="en" style="font-size:${st.size}px;line-height:${line.toFixed(1)}px;font-weight:${weight};font-style:${style};letter-spacing:${st.letter}px;word-spacing:${st.word}px;text-align:${st.align ? "justify" : "left"};--hy:${st.hyph ? "auto" : "manual"};--para:${st.para}px;--indent:${(st.indent * .65).toFixed(2)}em;-webkit-text-stroke:${(st.weight * lh / 128).toFixed(2)}px #000;padding-top:${Math.round(room / 2)}px;column-width:${box.w}px;column-gap:${box.l + box.r}px">${body}</div><div id="hints"></div></div>`;
  if (st.info) html += `<div class="foot" style="left:${box.l}px;right:${box.r}px;top:${H - box.foot}px"><span id="pg"></span>${st.info >= 2 ? `<span class="mid">${esc(t ? t.chapter : title)}</span>` : ""}<span id="pct"></span></div>`;
  if (st.menu) html += M.menus[st.menu](); else if (st.sheet) html += M.sheetView();
  if (st.card) html += cardView();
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
  placeHints();
}
// The words on the page, each with its rectangles in screen pixels.
function* wordsOnPage() {
  const o = screen.getBoundingClientRect(), view = $("page").getBoundingClientRect(), range = document.createRange();
  const walk = document.createTreeWalker($("flow"), NodeFilter.SHOW_TEXT);
  for (let node; (node = walk.nextNode());) for (const m of node.data.matchAll(/[A-Za-zÀ-ÿ]+(?:[’'][a-z]+)?/g)) {
    range.setStart(node, m.index); range.setEnd(node, m.index + m[0].length);
    const r = [...range.getClientRects()].filter(q => q.width > 1 && q.right > view.left && q.left < view.right);
    if (r.length) yield {word:m[0], ends:node.data[m.index + m[0].length] || "", boxes:r.map(q => ({x:(q.left - o.left) / scale, y:(q.top - o.top) / scale, w:q.width / scale, h:q.height / scale}))};
  }
}

// ---------- word hints: a short meaning above the rare words, each once on a page ----------
function placeHints() {
  const host = $("hints"); if (!host) return; host.innerHTML = "";
  if (!st.hints || !T[st.open]) return;
  const words = window.DICTS && window.DICTS[st.hintLang];
  if (!words) { const asked = st.hintLang; withWords(asked).then(() => { if (st.hintLang === asked) placeHints(); }, () => {}); return; }
  const size = hintSize(), most = [0, 1, 2, 4][st.hints], box = pageBox(), seen = new Set(), rowEnd = {};
  for (const {word, boxes} of wordsOnPage()) {
    const found = words.hints[word.replace("’", "'").toLowerCase()];
    if (!found || found[0] > most || seen.has(found[1]) || boxes.length !== 1 || /^[A-Z]/.test(word)) continue;
    const b = boxes[0], x0 = b.x - box.l, x1 = x0 + b.w, mid = b.y - box.t + b.h / 2, tall = mid - st.size * .40, row = Math.round(mid);
    const el = document.createElement("span"); el.className = "word-hint"; el.style.fontSize = size + "px"; el.style.fontWeight = size === 18 ? 500 : 700; host.append(el);
    for (let shown = found[1];;) {   // the whole hint, or its first part alone, or none
      el.textContent = shown;
      const w = el.offsetWidth, x = Math.max(Math.min(Math.max((x0 + x1 - w) / 2, 0), box.w - w), rowEnd[row] ?? -1e9);
      if (x + w <= box.w && (Math.min(x + w, x1) - Math.max(x, x0)) * 2 >= Math.min(w, x1 - x0)) {
        el.style.left = x + "px"; el.style.top = tall - 6 - size * 1.3 + "px"; rowEnd[row] = x + w + 15; seen.add(found[1]);
        const c = b.w / 2; host.insertAdjacentHTML("beforeend", `<svg class="a" style="left:${x0}px;top:${tall - 8}px" width="${b.w}" height="6"><path d="M0 5H${c - 5}L${c} 1L${c + 5} 5H${b.w}" fill="none" stroke="#505050" stroke-width="1.4"/></svg>`);
        break;
      }
      const cut = shown.lastIndexOf(","); if (cut < 0) { el.remove(); break; } shown = shown.slice(0, cut);
    }
  }
}

// ---------- dictionary: hold a word ----------
function lookUp(x, y) {
  let hit = null;
  for (const w of wordsOnPage()) if (w.boxes.some(b => x >= b.x - 4 && x <= b.x + b.w + 4 && y >= b.y && y <= b.y + b.h)) { hit = w; break; }
  if (!hit) return;
  const asked = st, code = dictionary(), open = st.open;
  withWords(code).then(() => {
    if (st !== asked || st.view !== "reader" || st.open !== open || st.sheet) return;
    const d = window.DICTS[code], word = hit.word.replace("’", "'"), base = d.forms[hit.word] || d.forms[word] || (d.entries[word] ? word : word.toLowerCase());
    st.card = {word:d.entries[base] ? base : hit.word, text:d.entries[base] || `No entry for “${hit.word}”`, boxes:hit.boxes};
    render(); refresh("page");
  }, () => toast("The dictionary could not be loaded. Is the browser online?"));
}
function cardView() {
  const {word, text:entry, boxes} = st.card, top = Math.min(...boxes.map(b => b.y)), bottom = Math.max(...boxes.map(b => b.y + b.h));
  const below = H - bottom > top, lines = Math.max(2, Math.min(10, Math.floor(((below ? H - bottom : top) - 130) / 45)));
  return boxes.map(b => `<div class="a" style="left:${b.x}px;top:${b.y + b.h - 3}px;width:${b.w}px;height:3px;background:#000"></div>`).join("")
    + `<div class="card" style="${below ? `top:${bottom + 17}px` : `bottom:${H - top + 17}px`}"><b>${esc(word)}</b><div id="card" style="max-height:${45 * lines}px">${esc(entry)}</div></div>`;
}

// ---------- render ----------
const SCROLLS = {display:1, homepage:1, system:1, languages:1};
const scrollMax = () => { const a = $("tall"), b = $("tallIn"); return a && b ? Math.max(0, b.offsetHeight - a.clientHeight) : 0; };
function render() {
  M.use(st, st.language);
  if (st.power !== "on") { screen.innerHTML = M.sleepView(); M.fit(screen); glow.style.opacity = 0; return; }
  let html = st.view === "reader" ? readerView() : M.views[st.view]();
  if (st.qc) html += M.quickView();
  screen.innerHTML = html;
  const settle = () => {
    M.fit(screen);
    if (st.view === "reader") layoutPage();
    if (SCROLLS[st.view] && $("tallIn")) { st.scroll = Math.min(st.scroll, scrollMax()); $("tallIn").style.transform = `translateY(${-st.scroll}px)`; }
  };
  settle(); if (document.fonts.status !== "loaded") document.fonts.ready.then(settle);   // letters that arrived later
  applyLight();
}
function go(view, kind = "ui") { st.view = view; st.qc = false; st.sheet = 0; st.menu = ""; st.card = null; st.scroll = 0; render(); refresh(kind); }
function openBook(i) { if (i < 3) st.current = i; st.open = i; go("reader", "full"); }   // Home has large covers for the first three
function turn(dir) {
  if (st.qc) return;
  if (st.view === "reader") {
    if (st.sheet || st.menu) return;
    if (st.card) { act("closecard"); return; }
    const n = readerPages(), p = (st.page[st.open] || 0) + dir;
    if (p < 0 || p >= n) { if (p >= n) toast("End of the demo text"); return; }
    st.page[st.open] = p; layoutPage(); pageTurned();
  } else if (st.view === "library") {
    const p = st.libPage + dir;
    if (p < 0 || p >= M.libPages()) return; st.libPage = p; render(); pageTurned();
  } else if (SCROLLS[st.view]) {
    const s = Math.max(0, Math.min(scrollMax(), st.scroll + dir * 860)); if (s === st.scroll) return; st.scroll = s; render(); refresh("ui");
  }
}

// ---------- actions ----------
function act(a) {
  const [k, v] = a.split(/:(.*)/s), show = (kind = "ui") => { render(); refresh(kind); };
  switch (k) {
    case "none": return;
    case "say": toast(v); return;
    case "language": setLanguage(v); return;
    case "choose": st.layout = +v; st.chosen = true; go("home", "full"); return;
    case "open": openBook(+v); return;
    case "home": case "settings": case "display": case "homepage": case "system": case "languages": go(k); return;
    case "library": st.libPage = 0; go("library"); return;
    case "libprev": turn(-1); return;
    case "libnext": turn(1); return;
    case "qc": st.qc = true; st.card = null; show(); return;
    case "closeqc": st.qc = false; show(); return;
    case "closecard": st.card = null; show("page"); return;
    case "prof": st.prof = +v; show(); return;
    case "light": { const [what, d] = v.split(":"); st[what] = Math.max(what === "level" ? 1 : 0, Math.min(100, st[what] + +d)); show(); return; }
    case "pick": {
      const [g, t] = v.split(":");
      if (g === "home") { st.layout = +t; show(); toast(text("SETTINGS_HOME_SAVED")); return; }
      if (g === "lib") { st.libList = t === "1"; st.libPage = 0; } else st[g] = g === "look" ? t : +t;
      show(); return;
    }
    case "tog": st.tog[v] = !st.tog[v]; show(); return;
    case "sheet": st.sheet = +v; st.menu = ""; st.card = null; show(); return;
    case "closesheet": st.sheet = 0; st.menu = ""; show(); return;
    case "more": case "spacing": case "hints": st.menu = k; show(); return;
    case "step": {
      const [what, d] = v.split(":"), lim = {size:[20,80], gap:[0,48], margin:[0,3], weight:[0,6], para:[0,48], letter:[-2,12], word:[-4,24]}[what];
      const next = Math.max(lim[0], Math.min(lim[1], st[what] + +d)); if (next === st[what]) return;
      st[what] = next; show("page"); return;
    }
    case "style": case "info": case "align": case "hyph": case "indent": st[k] = +v; show("page"); return;
    case "look": st.look = v; show("page"); return;
    case "hintn": st.hints = +v; show("page"); return;
    case "hintl": st.hintLang = v; show("page"); return;
    case "t": {
      if (v === "wifi") st.wifi = !st.wifi;
      if (v === "remote") st.remote = !st.remote;
      if (v === "light") st.light = !st.light;
      if (v === "every") { const o = [5,10,15,20]; st.full = o[(o.indexOf(st.full) + 1) % o.length]; }
      if (v === "lock") { st.qc = false; st.locked = true; st.lockNotice = Date.now(); show(); toast("Touch locked. Hold Home to unlock."); return; }
      show(); return;
    }
  }
}

// ---------- input: taps and swipes, in screen pixels ----------
let scale = 1, down = null, hold = 0;
const toScreen = e => { const r = wrap.getBoundingClientRect(); return {x:(e.clientX - r.left) / scale, y:(e.clientY - r.top) / scale}; };
const reading = () => st.view === "reader" && st.power === "on" && !st.locked && !st.qc && !st.sheet && !st.menu && !st.card;
wrap.addEventListener("pointerdown", e => {
  down = toScreen(e); try { wrap.setPointerCapture(e.pointerId); } catch {}
  clearTimeout(hold); if (!reading()) return;
  const at = down; hold = setTimeout(() => { if (down === at && reading()) { down = null; lookUp(at.x, at.y); } }, 600);
});
wrap.addEventListener("pointermove", e => { if (!down) return; const p = toScreen(e); if (Math.hypot(p.x - down.x, p.y - down.y) > 16) clearTimeout(hold); });
wrap.addEventListener("contextmenu", e => e.preventDefault());   // a held finger looks a word up
wrap.addEventListener("dragstart", e => e.preventDefault());
wrap.addEventListener("pointerup", e => {
  clearTimeout(hold); if (!down) return; const start = down; down = null;
  if (st.view === "start" || st.power !== "on") return;   // asleep or off, the screen takes no touch
  if (st.locked) {
    if (Date.now() - st.lockNotice > 4000) { st.lockNotice = Date.now(); toast("Touch locked. Hold Home to unlock."); }
    return;
  }
  const p = toScreen(e), dx = p.x - start.x, dy = p.y - start.y;
  const vertical = Math.abs(dy) >= 60 && Math.abs(dy) > 2 * Math.abs(dx), sideways = Math.abs(dx) >= 60 && Math.abs(dx) > 2 * Math.abs(dy);
  if (st.qc && vertical && dy < 0) { act("closeqc"); return; }
  if (!st.qc && st.view !== "chooser" && st.view !== "language" && start.y <= 127 && vertical && dy > 0) { act("qc"); return; }
  if (st.card) { const c = $("card"); if (vertical && c && c.scrollHeight > c.clientHeight) { c.scrollTop -= dy; return; } act("closecard"); return; }
  if (!st.qc && SCROLLS[st.view] && vertical) { turn(dy < 0 ? 1 : -1); return; }
  if (!st.qc && sideways && (st.view === "reader" || st.view === "library")) { turn(dx < 0 ? 1 : -1); return; }
  if (Math.abs(dx) > 16 || Math.abs(dy) > 16) return;
  const hit = document.elementFromPoint(e.clientX, e.clientY), target = hit && hit.closest("[data-act]");
  if (target && screen.contains(target)) { act(target.dataset.act); return; }
  if (reading()) {
    if (p.x < W / 3) turn(-1); else if (p.x > W * 2 / 3) turn(1);
    else act("sheet:1");
  }
});
wrap.addEventListener("pointercancel", () => { down = null; clearTimeout(hold); });
wrap.addEventListener("wheel", e => {
  if (SCROLLS[st.view] && !st.qc && st.power === "on" && !st.locked && Math.abs(e.deltaY) > 20) { e.preventDefault(); turn(e.deltaY > 0 ? 1 : -1); }
}, {passive:false});

// Front keys. Holding Home unlocks touch; a short press goes Home.
let homeHold = 0, holdDone = false;
$("keyHome").addEventListener("pointerdown", () => {
  holdDone = false;
  homeHold = setTimeout(() => { if (st.locked) { st.locked = false; holdDone = true; toast("Touch unlocked"); } }, 1000);
});
$("keyHome").addEventListener("pointerup", () => {
  clearTimeout(homeHold); if (holdDone || st.view === "start" || st.power !== "on") return;
  if (st.view === "language") { go("chooser", "full"); return; }   // Home on the first page keeps English
  if (st.view === "chooser") { st.layout = 0; st.chosen = true; go("home", "full"); return; }   // and on this one Minimal
  go("home");
});
$("keyHome").addEventListener("pointerleave", () => clearTimeout(homeHold));
$("keyPrev").addEventListener("click", () => { if (st.locked || st.power !== "on") return; if (st.view === "home" && !st.qc) { act("library"); return; } turn(-1); });
$("keyNext").addEventListener("click", () => { if (st.locked || st.power !== "on") return; if (st.view === "home" && !st.qc) { openBook(st.current); return; } turn(1); });
document.addEventListener("keydown", e => {
  if (st.power !== "on") return;
  if (e.key === "ArrowRight" || e.key === "PageDown" || e.key === "ArrowDown") turn(1);
  else if (e.key === "ArrowLeft" || e.key === "PageUp" || e.key === "ArrowUp") turn(-1);
  else if (e.key === "Escape") { if (st.qc) act("closeqc"); else if (st.card) act("closecard"); else if (st.menu) act(st.menu === "more" ? "sheet:3" : "more"); else if (st.sheet) act("closesheet"); else if (st.chosen) go("home"); }
});

// Power key, as the reader's defaults have it: a press sleeps or wakes (waking as soon as it goes down), and held for
// 3 seconds it switches the reader off. Asleep or off, only the power key does anything. A press switches it on again.
let powerHold = 0, powerUsed = false;
$("keyPower").addEventListener("pointerdown", () => {
  powerUsed = false; clearTimeout(powerHold);
  if (st.view === "start" && st.power === "on") { powerUsed = true; return; }
  if (st.power === "sleep") { st.power = "on"; powerUsed = true; render(); refresh("full"); }
  if (st.power === "on") powerHold = setTimeout(() => {
    powerUsed = true; clearTimeout(bootTimer); st.power = "off"; st.qc = false; st.sheet = 0; st.menu = ""; st.card = null; render(); refresh("full");
  }, 3000);
});
function powerRelease() {
  clearTimeout(powerHold); if (powerUsed) return; powerUsed = true;
  if (st.power === "on") { st.power = "sleep"; render(); refresh("full"); return; }
  if (st.power === "off") {   // switched on: the leaf, then Home (or the first-start page if no Home was chosen)
    st.power = "on"; st.view = "start"; st.qc = false; st.sheet = 0; render(); refresh("full");
    bootTimer = setTimeout(() => { go(st.chosen ? "home" : "language", "full"); }, 1800);
  }
}
$("keyPower").addEventListener("pointerup", powerRelease);
$("keyPower").addEventListener("pointerleave", () => clearTimeout(powerHold));

// ---------- size the screen to the window ----------
const EMBED = document.documentElement.classList.contains("embed");
function fit() {
  if (EMBED) {   // the iframe in the installer page: the device fills it, under the demo label
    scale = Math.max(.2, Math.min((window.innerWidth - 32) / W, (window.innerHeight - 124) / H));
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
  clearTimeout(bootTimer); st = fresh(); screen.lang = "en"; screen.style.fontFamily = ""; render(); refresh("full");
  bootTimer = setTimeout(() => go("language", "full"), 1800);
}
$("restart").addEventListener("click", start);
// fetch the covers early, so that a tap shows its page at once; in the installer page they wait for the first touch
function preload() { for (const n of ["h0","h1","h2","c0","c1","c2","t0","t1","t2","t3"]) { const i = new Image(); i.src = M.file(`shots/${n}.png`); } }
if (EMBED) wrap.addEventListener("pointerdown", preload, {once:true}); else preload();
fit(); start();
})();
