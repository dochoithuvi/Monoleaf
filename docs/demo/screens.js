"use strict";
// monoleaf. interface demo: the screens. They are drawn here in the browser from the texts, sizes and positions of
// Monoleaf 1.9.5; the grey landscapes come from the formulas of the firmware. demo.js holds the state and the input.
window.DEMO = (() => {
const W = 684, H = 1216;
const esc = s => String(s).replace(/[&<>"]/g, c => ({"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;"}[c]));
const LANGUAGES = [["en-US","English"],["id-ID","Bahasa Indonesia"],["cs-CZ","Čeština"],["da-DK","Dansk"],["de-DE","Deutsch"],["es-ES","Español"],["fr-FR","Français"],["it-IT","Italiano"],["hu-HU","Magyar"],["nl-NL","Nederlands"],["nb-NO","Norsk bokmål"],["pl-PL","Polski"],["pt-BR","Português (Brasil)"],["fi-FI","Suomi"],["sv-SE","Svenska"],["vi-VN","Tiếng Việt"],["tr-TR","Türkçe"],["ru-RU","Русский"],["uk-UA","Українська"],["zh-Hans","简体中文"],["ja-JP","日本語"]];
const BOOKS = [["Pride and Prejudice","Jane Austen"],["Moby-Dick","Herman Melville"],["Alice's Adventures in Wonderland","Lewis Carroll"],
  ["Frankenstein","Mary Shelley"],["Dracula","Bram Stoker"],["The Time Machine","H. G. Wells"],["Treasure Island","Robert Louis Stevenson"],
  ["Walden","Henry David Thoreau"],["The Great Gatsby","F. Scott Fitzgerald"],["Jane Eyre","Charlotte Brontë"],
  ["The Adventures of Sherlock Holmes","Arthur Conan Doyle"],["Wuthering Heights","Emily Brontë"]];
const READ = [63, 12, 5], MINUTES = [254, 48, 15];
let st = null, code = "en-US";

// ---------- texts ----------
const text = key => (window.LANGS[code] && window.LANGS[code][key]) || window.LANGS["en-US"][key] || key;
const fmt = (key, ...args) => { let i = 0; return text(key).replace(/%(%|[dus])/g, (m, c) => c === "%" ? "%" : args[i++]); };
const duration = m => m >= 60 ? fmt("DURATION_HM_FMT", Math.floor(m / 60), m % 60) : fmt("DURATION_MIN_FMT", m);
const monthYear = d => {
  const m = text("MONTH_" + ["JANUARY","FEBRUARY","MARCH","APRIL","MAY","JUNE","JULY","AUGUST","SEPTEMBER","OCTOBER","NOVEMBER","DECEMBER"][d.getMonth()]), y = d.getFullYear();
  return code === "zh-Hans" || code === "ja-JP" ? `${y}年${m}` : code === "hu-HU" ? `${y}. ${m}` : code === "vi-VN" ? `${m}, ${y}` : `${m} ${y}`;
};
const bookCount = n => `${n} ${code === "pl-PL" ? "książek" : text("LIBRARY_BOOK_COUNT_OTHER")}`;   // the demo has 12
const clock = () => { const d = new Date(); return `${String(d.getHours()).padStart(2, "0")}:${String(d.getMinutes()).padStart(2, "0")}`; };

// ---------- pieces ----------
const px = o => Object.entries(o).filter(e => e[1] !== undefined).map(([k, v]) => `${k}:${typeof v === "number" ? v + "px" : v}`).join(";");
// One text: size with "b" for bold. Given a width it stays on its line, with a smaller size when `sizes` allows one.
const t = (x, y, w, size, s, o = {}) => {
  const sizes = String(size).split(","), bold = sizes[0].endsWith("b");
  return `<div class="t${bold ? " b" : ""}${o.wrap ? " wrap" : w ? " one" : ""}"${sizes.length > 1 ? ` data-fit="${sizes.map(parseFloat)}"` : ""} style="left:${x}px;top:${y}px;${w ? `width:${w}px;` : ""}font-size:${parseFloat(sizes[0])}px;${o.css || ""}">${o.html ? s : esc(s)}</div>`;
};
const box = (x, y, w, h, css = "", inner = "") => `<div class="a" style="left:${x}px;top:${y}px;width:${w}px;height:${h}px;${css}">${inner}</div>`;
const rule = (x, y, w, h = 1, color = "#000") => box(x, y, w, h, `background:${color}`);
const img = (name, x, y, w, h, css = "") => `<img class="pic" src="${DEMO.file(`shots/${name}.png`)}" style="left:${x}px;top:${y}px;width:${w}px;height:${h}px;${css}" alt="" draggable="false">`;
const spot = (act, x, y, w, h, label = "") => `<div class="hot" role="button" data-act="${esc(act)}" aria-label="${esc(label)}" style="left:${x}px;top:${y}px;width:${w}px;height:${h}px"></div>`;
const svg = (x, y, w, h, view, inner, css = "") => `<svg class="a" style="left:${x}px;top:${y}px;${css}" width="${w}" height="${h}" viewBox="${view}" fill="none" stroke="currentColor" stroke-linecap="round" stroke-linejoin="round">${inner}</svg>`;
const ICONS = {"Wifi":["M1.4 8.4A15 15 0 0 1 22.6 8.4M4.9 11.9A10 10 0 0 1 19.1 11.9M8.5 15.5A5 5 0 0 1 15.5 15.5","M10.6 19a1.4 1.4 0 1 0 2.8 0a1.4 1.4 0 1 0 -2.8 0"],"Bluetooth":["M6.5 7L17 17M17 17L12 22M12 22L12 2M12 2L17 7M17 7L6.5 17",""],"Signal":["M4 20L4 17M9.3 20L9.3 13M14.6 20L14.6 8.5M20 20L20 4",""],"Pager":["M7 2.5H17V21.5H7ZM9.5 9.5L12 6.5M12 6.5L14.5 9.5M9.5 14.5L12 17.5M12 17.5L14.5 14.5",""],"Home":["M2.5 12L12 3.5M12 3.5L21.5 12M5.5 9.5L5.5 20.5M5.5 20.5L18.5 20.5M18.5 20.5L18.5 9.5M10 20.5L10 14.5M10 14.5L14 14.5M14 14.5L14 20.5",""],"Sun":["M7.2 12a4.8 4.8 0 1 0 9.6 0a4.8 4.8 0 1 0 -9.6 0M12 2L12 4.5M12 19.5L12 22M2 12L4.5 12M19.5 12L22 12M4.9 4.9L6.7 6.7M17.3 17.3L19.1 19.1M4.9 19.1L6.7 17.3M17.3 6.7L19.1 4.9",""],"Buttons":["M4.5 2H19.5V22H4.5ZM4.5 16.5L19.5 16.5","M6.8 19.3a1.2 1.2 0 1 0 2.4 0a1.2 1.2 0 1 0 -2.4 0M10.8 19.3a1.2 1.2 0 1 0 2.4 0a1.2 1.2 0 1 0 -2.4 0M14.8 19.3a1.2 1.2 0 1 0 2.4 0a1.2 1.2 0 1 0 -2.4 0"],"Sync":["M4 9.1A8.5 8.5 0 0 1 19.7 8.4M20 14.9A8.5 8.5 0 0 1 4.3 15.6M19.7 4.5L19.7 8.4M19.7 8.4L15.8 8.4M4.3 19.5L4.3 15.6M4.3 15.6L8.2 15.6",""],"Import":["M12 2.5L12 15M7.5 10.5L12 15M16.5 10.5L12 15M3.5 15L3.5 20.5M3.5 20.5L20.5 20.5M20.5 20.5L20.5 15",""],"Info":["M2.5 12a9.5 9.5 0 1 0 19 0a9.5 9.5 0 1 0 -19 0M12 11L12 17","M10.7 7.4a1.3 1.3 0 1 0 2.6 0a1.3 1.3 0 1 0 -2.6 0"],"Update":["M2.5 12a9.5 9.5 0 1 0 19 0a9.5 9.5 0 1 0 -19 0M12 17.2L12 7.2M8 11.2L12 7.2M16 11.2L12 7.2",""],"Font":["M4 4.5L20 4.5M12 4.5L12 20M4 4.5L4 8M20 4.5L20 8M9 20L15 20",""],"Vibrate":["M7.8 3.5H16.2V20.5H7.8ZM4.5 8.5L4.5 15.5M19.5 8.5L19.5 15.5M1.5 10.5L1.5 13.5M22.5 10.5L22.5 13.5",""],"Tap":["M5.8 11A6 6 0 1 1 16.2 11M9 15L9 8M9 8A2 2 0 0 1 13 8M13 8L13 12.5M13 12.5L19.5 14.5M19.5 14.5L18.5 21.5M18.5 21.5L10 21.5M10 21.5L5.5 15.5M5.5 15.5L9 15",""],"Power":["M17.5 6.5A8.5 8.5 0 1 1 6.5 6.5M12 2.5L12 12",""],"Globe":["M2.5 12a9.5 9.5 0 1 0 19 0a9.5 9.5 0 1 0 -19 0M2.5 12L21.5 12M11.4 21.5A15.8 15.8 0 0 1 11.4 2.5M12.6 2.5A15.8 15.8 0 0 1 12.6 21.5",""],"Clock":["M2.5 12a9.5 9.5 0 1 0 19 0a9.5 9.5 0 1 0 -19 0M12 6L12 12M12 12L16.5 14.5",""],"Log":["M4.5 2.5H19.5V21.5H4.5ZM8 8L16 8M8 12L16 12M8 16L13 16",""],"Picture":["M2.5 4.5H21.5V19.5H2.5ZM6.2 9.5a1.8 1.8 0 1 0 3.6 0a1.8 1.8 0 1 0 -3.6 0M2.5 17.5L9.5 12.5M9.5 12.5L12.5 15M12.5 15L16.5 10.5M16.5 10.5L21.5 15.5",""],"Book":["M5 2.5H19V21.5H5ZM8.2 2.5L8.2 21.5M11 7.5L16.2 7.5M11 11L16.2 11",""]};
const icon = (name, x, y, size, css = "", stroke = 1.9) => svg(x, y, size, size, "0 0 24 24", `<path stroke-width="${stroke}" d="${ICONS[name][0]}"/><path fill="currentColor" stroke="none" d="${ICONS[name][1]}"/>`, css);
const chevron = (x, y, dir, size = 20, stroke = 3) => svg(x, y, size, size, "0 0 20 20", `<path stroke-width="${stroke * 20 / size}" d="${{left:"M13 3L6 10L13 17", right:"M7 3L14 10L7 17", down:"M2 6L10 14L18 6"}[dir]}"/>`);
const wifi = (x, y, size = 36, stroke = 1.6) => svg(x, y, size, size, "0 0 24 24", `<path stroke-width="${stroke}" d="M2 9a14 14 0 0 1 20 0M5.5 12.5a9.2 9.2 0 0 1 13 0M9 16a4.3 4.3 0 0 1 6 0"/><circle cx="12" cy="19.3" r="1.5" stroke-width="1.2"/>`);
const battery = (x, y) => svg(x, y, 36, 24, "0 0 36 24", `<rect x="1.5" y="3" width="29" height="17" rx="4" stroke-width="2"/><rect x="5" y="6.5" width="17" height="10" rx="1.5" fill="currentColor" stroke="none"/><path stroke-width="2.6" d="M34 9v5"/>`);
const button = (act, x, y, w, h, label, on, o = {}) =>
  `<div class="btn${on ? " on" : ""}" role="button" data-act="${esc(act)}" aria-label="${esc(o.label || label)}" style="left:${x}px;top:${y}px;width:${w}px;height:${h}px;border-radius:${o.r ?? 999}px;${o.css || ""}"><span class="${o.light ? "" : "b"}" data-fit="${o.sizes || "30,25,23,18"}" style="font-size:${parseFloat(o.sizes || 30)}px">${o.html ? label : esc(label)}</span></div>`;
// "-, slider, +" of the reading menu, of its pages and of the quick panel
const slider = (x, y, w, part, o = {}) => {
  const h = o.h || 14, k = o.knob || 32, c = x + k / 2 + (w - k) * part;
  return box(x, y, w, h, "border:1px solid #888;border-radius:9px") + box(x, y, Math.max(h, c - x), h, "background:#000;border-radius:9px")
    + box(c - k / 2, y + h / 2 - k / 2, k, k, "background:#fff;border:2.5px solid #000;border-radius:50%");
};
const MINUS = `<svg width="34" height="34" viewBox="0 0 34 34" stroke="currentColor" stroke-width="3.4" stroke-linecap="round"><path d="M5 17h24"/></svg>`;
const PLUS = MINUS.replace("M5 17h24", "M5 17h24M17 5v24");
const step = (act, x, y, w, h, plus, enabled, css = "") => button(enabled ? act : "none", x, y, w, h, enabled ? (plus ? PLUS : MINUS) : "", false, {r:20, html:true, label:plus ? "More" : "Less", css:(enabled ? "" : "border-color:#999;") + css});

// ---------- the landscapes, in the panel's 16 greys ----------
const smooth = v => { v = Math.max(0, Math.min(1, v)); return v * v * (3 - 2 * v); }, clamp = v => Math.max(0, Math.min(1, v));
const BAYER = [0,8,2,10,12,4,14,6,3,11,1,9,15,7,13,5];
const drawn = {};
function paint(name, w, h, pixel) {
  if (drawn[name]) return drawn[name];
  const c = document.createElement("canvas"); c.width = w; c.height = h;
  const g = c.getContext("2d"), d = g.createImageData(w, h);
  for (let y = 0, i = 0; y < h; y++) for (let x = 0; x < w; x++, i += 4) {
    const v = pixel(x, y); if (v === null) continue;
    d.data[i] = d.data[i + 1] = d.data[i + 2] = Math.max(0, Math.min(15, Math.floor(v / 17 + (BAYER[(y & 3) * 4 + (x & 3)] + .5) / 16))) * 17; d.data[i + 3] = 255;
  }
  g.putImageData(d, 0, 0); return drawn[name] = c.toDataURL();
}
const art = header => { const h = header ? 220 : 260; return paint(header ? "header" : "art", W, h, (x, y) => {
  const u = x / 683, d1 = y - h * (.85 - .66 * u + .085 * Math.sin(13 * u)), d2 = y - h * (1.12 - .69 * u + .075 * Math.sin(10 * u + 1.5));
  let v = 255;
  if (header && (x - 513) ** 2 + (y - 102) ** 2 < 88 * 88) v = 119 + 102 * clamp((y - 14) / 176);
  const m1 = 88 * smooth((d1 + 4) / 8) * (1 - smooth(d1 / (h * .68))), m2 = 126 * smooth((d2 + 4) / 8) * (1 - smooth(d2 / (h * .65)));
  v = Math.min(v, 255 - Math.max(m1, m2));
  return 255 - (255 - v) * smooth(y / 18) * (1 - smooth((y - h * .64) / (h * .36 - 1)));
}); };
const badge = () => paint("badge", 300, 163, (x, y) => {
  const u = x / 299, d1 = y - (112 - 28 * u + 12 * Math.sin(6 * u + .5)), d2 = y - (144 - 37 * u + 8 * Math.sin(8 * u + 1.3));
  const tone = 136 + 68 * clamp((y - 17) / 96);
  let v = 255 - (255 - tone) * clamp(48 - Math.hypot(x - 204, y - 65) + .5);
  const m1 = 78 * smooth((d1 + 4) / 8) * (1 - smooth(d1 / 80)), m2 = 105 * smooth((d2 + 4) / 8) * (1 - smooth(d2 / 62));
  v = Math.min(v, 255 - Math.max(m1, m2));
  return 255 - (255 - v) * smooth(x / 64) * smooth((299 - x) / 14) * smooth(y / 12) * smooth((162 - y) / 30);
});
const sun = () => paint("sun", 380, 380, (x, y) => (x - 189.5) ** 2 + (y - 189.5) ** 2 > 190 * 190 ? null : Math.round((85 + 136 * clamp(y / 357)) / 17) * 17 - 8);
const scene = (src, x, y, w, h, css = "") => `<img class="pic" src="${src}" style="left:${x}px;top:${y}px;width:${w}px;height:${h}px;${css}" alt="" draggable="false">`;
const BRAND = "monoleaf.";

// ---------- first start ----------
const languageView = () => t(36, 36, 612, "56b,42", "Choose your language") + t(36, 120, 612, "25", "Change it later in Settings > System > Languages.")
  + LANGUAGES.map(([c, name], i) => { const x = 36 + Math.floor(i / 11) * 320, y = 190 + i % 11 * 90;
    return t(x, y + 24, 288, "30b", name, {css:`font-family:${family(c)}`}) + rule(x, y + 89, 288) + spot("language:" + c, x, y, 288, 90, name); }).join("");
const family = c => c === "zh-Hans" ? 'Manrope,"PingFang SC","Microsoft YaHei","Noto Sans SC","Noto Sans CJK SC",sans-serif'
  : c === "ja-JP" ? 'Manrope,"Hiragino Sans","Yu Gothic","Noto Sans JP","Noto Sans CJK JP",sans-serif' : "Manrope,system-ui,sans-serif";
const chooserView = () => t(36, 32, 612, "56b,42", text("FIRST_HOME_TITLE")) + t(36, 112, 612, "30", text("FIRST_HOME_TAP"))
  + ["MINIMAL","CLASSIC","ONE_BOOK"].map((k, i) => { const y = 172 + i * 316;
    return img("h" + i, 36, y + 6, 164, 288, "border:2px solid #000") + `<div class="a" style="left:228px;top:${y + 86}px;width:416px"><div class="b" style="font-size:42px;line-height:1.3">${esc(text("SETTINGS_HOME_" + k))}</div><div style="font-size:25px;margin-top:4px">${esc(text(`FIRST_HOME_${k}_HINT`))}</div></div>`
      + (i < 2 ? rule(36, y + 308, 612) : "") + spot("choose:" + i, 0, y, W, 308, text("SETTINGS_HOME_" + k)); }).join("")
  + t(36, 1122, 612, "25", text("FIRST_HOME_LATER"), {wrap:true});

// ---------- Home ----------
const recent = () => [0,1,2,3].filter(i => i !== st.current).slice(0, 3);
const statusBar = (line, left) => {
  const pct = st.tog.battery, bat = left ? battery(14, 21) + (pct ? t(56, 13, 0, "30", "60%") : "") : battery(634, 21) + (pct ? t(540, 13, 88, "30", "60%", {css:"text-align:right"}) : "");
  return t(242, 13, 200, "30", clock(), {css:"text-align:center"}) + bat + wifi(left ? 624 : 22, 14) + (line ? rule(0, 63, W, 2) : "") + spot("qc", 0, 0, W, 65, "Quick controls");
};
function homeView() {
  const b = st.current, [title, author] = BOOKS[b], p = READ[b];
  if (st.layout === 0) return t(36, 20, 0, "42b", BRAND) + svg(590, 32, 30, 20, "0 0 30 20", `<path stroke-width="3" d="M3 4L15 16L27 4"/>`) + spot("qc", 562, 8, 86, 68, "Quick controls") + rule(36, 88, 612)
    + t(36, 110, 612, "23b,18", text("HOME_CURRENTLY_READING"), {css:"text-align:center"}) + box(158, 145, 368, 522, "border:1px solid #000") + img("c" + b, 170, 147, 345, 518) + spot("open:" + b, 158, 145, 368, 522, title)
    + t(36, 685, 612, "34b,30,25", title, {css:"text-align:center"}) + t(36, 775, 612, "25", author, {css:"text-align:center"})
    + rule(90, 824, 430, 5, "#b0b0b0") + rule(90, 824, 430 * p / 100, 5) + t(540, 809, 108, "25b", p + "%") + rule(36, 854, 422)
    + t(36, 866, 400, "23b,18", text("HOME_RECENT_BOOKS")) + t(448, 862, 200, "25b,23,18", text("HOME_ALL_BOOKS").replace(/\s*>\s*$/, "  ›"), {css:"text-align:right;white-space:pre"}) + spot("library", 440, 853, 208, 54, text("HOME_ALL_BOOKS"))
    + recent().map((i, n) => { const x = 36 + n * 210; return box(x + 24, 922, 144, 204, "border:1px solid #000") + img("t" + i, x + 28, 924, 136, 200) + t(x, 1135, 192, "25", BOOKS[i][0], {css:"text-align:center"}) + spot("open:" + i, x, 922, 192, 284, BOOKS[i][0]); }).join("");
  if (st.layout === 1) return statusBar(false, true) + scene(sun(), 232, 97, 380, 380) + scene(art(false), 0, 805, W, 260) + t(38, 73, 0, "42b", BRAND)
    + img("c" + b, 51, 158, 394, 591) + rule(51, 749, 394, 1, "#777") + spot("open:" + b, 38, 156, 420, 596, title)
    + rule(491, 421, 6, 305, "#a8a8a8") + rule(491, 726 - 305 * (p > 5 ? p : 5) / 100, 6, 305 * (p > 5 ? p : 5) / 100)
    + t(514, 447, 160, "25,23,18", text("HOME_READING"), {css:"letter-spacing:1px"}) + rule(514, 486, 28, 2) + t(514, 513, 160, "42", p + "%") + t(514, 597, 156, "25", fmt("HOME_READ_DURATION_FMT", duration(MINUTES[b])), {wrap:true})
    + `<div class="a" style="left:38px;top:784px;width:630px"><div style="font-size:25px;letter-spacing:2px">${esc(author)}</div><div class="b clamp2" style="font-size:${title.length > 24 ? 42 : 56}px;line-height:1.36;margin-top:10px">${esc(title)}</div><div style="width:30px;height:2px;background:#000;margin:6px 0 8px"></div><div style="font-size:25px">${esc(text("HOME_TAP_CONTINUE"))}</div><div style="font-size:25px;margin-top:8px"><b>${esc(fmt("HOME_DAYS_FMT", 6))}</b> ${esc(text("HOME_STREAK"))}</div></div>`
    + [["open:" + b, 70, "RESUME", `<path stroke-width="1.7" d="M12 6C9 4 5.5 4 2.5 4.6V19C5.5 18.4 9 18.4 12 20.4C15 18.4 18.5 18.4 21.5 19V4.6C18.5 4 15 4 12 6V20"/>`], ["library", 439, "LIBRARY", `<path stroke-width="1.7" d="M3 3.5H8V20.5H3ZM8 3.5H13V20.5H8ZM14.3 4.3L18 3.3L22 19.3L18.2 20.4Z"/>`],
       ["settings", 614, "SETTINGS", `<circle cx="12" cy="12" r="3.6" stroke-width="1.7"/><path stroke-width="1.7" d="M10 2.5h4l.6 2.8 2.3 1.3 2.7-.9 2 3.5-2.1 1.9v2.6l2.1 1.9-2 3.5-2.7-.9-2.3 1.3-.6 2.8h-4l-.6-2.8-2.3-1.3-2.7.9-2-3.5 2.1-1.9v-2.6l-2.1-1.9 2-3.5 2.7.9 2.3-1.3z"/>`]]
      .map(([a, x, k, path]) => svg(x - 23, 1091, 46, 46, "0 0 24 24", path) + t(Math.min(x - 70, W - 142), 1153, 140, "25,23,18", text("HOME_KEY_" + k), {css:"text-align:center"}) + spot(a, x - 70, 1083, 140, 108, text("HOME_KEY_" + k))).join("");
  const sheets = Math.max(1, Math.round((100 - p) * 12 / 100));
  return t(36, 20, 200, "30", clock()) + spot("qc", 0, 0, 300, 70, "Quick controls") + t(300, 22, 348, "25", `<b>6</b> ${esc(text("HOME_STREAK"))}`, {html:true, css:"text-align:right"})
    + img("c" + b, 36, 78, 548, 822) + spot("open:" + b, 36, 78, 612, 822, title)
    + Array.from({length:sheets}, (_, i) => rule(588 + 5 * i, 84 + i, 2, 822 - 2 * (6 + i))).join("")
    + t(36, 924, 480, "42b", title) + t(528, 924, 120, "42", p + "%", {css:"text-align:right"}) + t(36, 990, 612, "30", author)
    + t(36, 1131, 300, "30,25", text("HOME_KEY_RESUME")) + `<div class="a row" style="right:36px;top:1108px;height:88px;gap:40px;font-size:30px"><span>${esc(text("HOME_KEY_LIBRARY"))}</span><span>${esc(text("HOME_KEY_SETTINGS"))}</span></div>`
    + spot("open:" + b, 0, 1108, 300, 88, text("HOME_KEY_RESUME")) + spot("library", 359, 1108, 150, 88, text("HOME_KEY_LIBRARY")) + spot("settings", 509, 1108, 175, 88, text("HOME_KEY_SETTINGS"));
}

// ---------- Library ----------
const libPages = () => st.layout === 2 ? 2 : st.libList ? 2 : 3;
const ADD = "say:On the reader, books come in over USB, monoleaf. Drop or OPDS.", FIND = "say:Search opens the keyboard on the reader.";
const none = what => `say:${what} is not part of this demo.`;
function libraryView() {
  const pages = libPages(), n = st.libPage;
  if (st.layout === 2) {
    return `<div class="a row between" style="left:36px;top:30px;width:612px;height:84px;font-size:30px"><b data-act="none">${esc(text("LIBRARY_BOOKS"))}</b>${["AUTHORS","COLLECTIONS","AUDIO"].map(k => `<span role="button" data-act="${none(({AUTHORS:"Authors",COLLECTIONS:"Collections",AUDIO:"Audio"})[k])}">${esc(text("LIBRARY_" + k))}</span>`).join("")}</div>`
      + BOOKS.map((b, i) => i).slice(n * 9, n * 9 + 9).map((i, k) => { const x = 36 + k % 3 * 212, y = 136 + Math.floor(k / 3) * 312; return img("t" + i, x, y, 188, 282) + spot("open:" + i, x, y, 188, 282, BOOKS[i][0]); }).join("")
      + t(36, 1131, 200, "30,25", text("LIBRARY_SEARCH")) + spot(FIND, 36, 1108, 160, 88, text("LIBRARY_SEARCH")) + t(242, 1131, 200, "30", `${n + 1} / ${pages}`, {css:"text-align:center"})
      + (n ? chevron(232, 1142, "left") + spot("libprev", 202, 1108, 84, 88, "Previous page") : "") + (n < pages - 1 ? chevron(432, 1142, "right") + spot("libnext", 398, 1108, 84, 88, "Next page") : "")
      + t(468, 1131, 180, "30,25", text("NAV_IMPORT"), {css:"text-align:right"}) + spot(ADD, 490, 1108, 158, 88, text("NAV_IMPORT"));
  }
  const each = st.libList ? 7 : 4, list = BOOKS.map((b, i) => i).slice(n * each, n * each + each), py = st.libList ? 1118 : 1042;
  const pill = (act, on, label) => `<div class="btn${on ? " on" : ""}" role="button" data-act="${act}" style="position:static;height:53px;padding:0 30px;border-radius:99px${on ? "" : ";background:#fff"}"><span class="b" style="font-size:25px">${esc(label)}</span></div>`;
  return scene(art(true), 0, 65, W, 220) + statusBar(true) + t(30, 76, 410, "56b,42,34", text("NAV_LIBRARY"))
    + button(FIND, 450, 79, 115, 68, text("LIBRARY_FIND"), false, {sizes:"25,23,18", css:"background:#fff"}) + button(ADD, 576, 79, 78, 68, "+", false, {sizes:"25", css:"background:#fff"})
    + `<div class="a row" style="left:30px;top:171px;height:53px;gap:12px">${pill("none", true, text("LIBRARY_BOOKS"))}${pill(none("Audiobooks"), false, text("LIBRARY_AUDIOBOOKS"))}</div>`
    + t(38, 234, 608, "25", fmt("LIBRARY_COUNTS_FMT", bookCount(12), 3))
    + ["RECENT","AUTHORS","COLLECTIONS"].map((k, i) => t([30, 232, 434][i], 291, [179, 179, 220][i], "30,25,23,18", text("LIBRARY_" + k), {css:"text-align:center"}) + (i ? spot(none(["", "Authors", "Collections"][i]), [0, 232, 434][i], 280, 200, 65, text("LIBRARY_" + k)) : "")).join("") + rule(30, 342, 179, 3)
    + list.map((i, k) => { const [title, author] = BOOKS[i], p = READ[i];
      if (st.libList) { const y = 375 + 104 * k; return t(30, y + 8, 540, "34b", title) + t(30, y + 58, 540, "25", author) + t(510, y + 30, 144, "30,25,23", p ? p + "%" : text("LIBRARY_NEW"), {css:"text-align:right"}) + spot("open:" + i, 30, y, 624, 104, title); }
      const y = 375 + 163 * k; return img("t" + i, 50, y + 7, 98, 148)
        + `<div class="a col" style="left:188px;top:${y}px;width:466px;height:163px"><div class="b clamp2" style="font-size:34px;line-height:46px">${esc(title)}</div><div style="font-size:25px;margin:3px 0 4px">${esc(author)}</div>${p ? `<div class="row between" style="font-size:25px"><i class="bar" style="width:369px"><i style="width:${p}%"></i></i><span>${p}%</span></div>` : `<div style="font-size:25px">${esc(text("HOME_UNREAD"))}</div>`}</div>` + spot("open:" + i, 30, y, 624, 163, title);
    }).join("")
    + pager("libprev", "libnext", py, n, pages);
}
const pager = (prev, next, y, n, pages) => [[prev, 30, "left", n > 0], [next, 570, "right", n < pages - 1]].map(([a, x, d, on]) => `<div class="a${on ? "" : " off"}">${box(x, y, 84, 76, "border:2px solid;border-radius:38px;background:#fff") + chevron(x + 30, y + 27, d, 22, 2.4)}</div>` + spot(on ? a : "none", x, y, 84, 76, d === "left" ? "Previous page" : "Next page")).join("")
  + t(130, y + 20, 424, "25b", fmt("LIBRARY_PAGE_FMT", n + 1, pages), {css:"text-align:center"});

// ---------- quick controls ----------
function quickView() {
  const tile = (i, act, ic, label, on) => `<div class="btn tile${on ? " on" : ""}" role="button" data-act="${act}" aria-label="${esc(label)}" style="left:${26 + 129 * i}px;top:79px;width:115px;height:112px;border-radius:20px">${ic}<span class="b" data-fit="25,23,18,15" style="font-size:25px">${esc(label)}</span></div>`;
  const ic = n => icon(n, 36, 11, 43, "", 2.3), lock = svg(36, 11, 43, 43, "0 0 24 24", `<rect x="4.5" y="10.5" width="15" height="11" rx="2" fill="currentColor"/><path stroke-width="2.5" d="M8 10V7a4 4 0 0 1 8 0v3"/>`);
  const bar = (key, y, ic, part, shown) => ic + step(`light:${key}:-5`, 82, y, 68, 62, false, st.light || key === "warm", "border-width:0;") + slider(162, y + 24, 322, part) + step(`light:${key}:5`, 496, y, 68, 62, true, st.light || key === "warm", "border-width:0;") + t(566, y + 11, 90, "30b", shown, {css:"text-align:right"});
  return `<div class="a" data-act="closeqc" style="inset:0"></div><div class="a" style="left:0;top:0;width:684px;height:554px;background:#fff" data-act="none">` + t(32, 13, 200, "30", clock()) + wifi(500, 14) + t(540, 13, 88, "30", "60%", {css:"text-align:right"}) + battery(634, 21)
    + tile(0, "t:wifi", ic("Wifi"), "Wi-Fi", st.wifi) + tile(1, "t:remote", ic("Bluetooth"), text("QUICK_REMOTE"), st.remote) + tile(2, "t:light", ic("Sun"), text("QUICK_LIGHT"), st.light) + tile(3, "t:every", ic("Sync"), fmt("QUICK_EVERY_FMT", st.full), false) + tile(4, "t:lock", lock, text("QUICK_TOUCH"), false)
    + bar("level", 206, icon("Sun", 32, 221, 34, "", 2.2), st.light ? st.level / 100 : 0, (st.light ? st.level : 0) + "%") + bar("warm", 284, svg(33, 300, 32, 32, "0 0 24 24", `<path fill="currentColor" stroke="none" d="M9 2a10 10 0 1 0 13 13A9 9 0 0 1 9 2z"/>`), st.warm / 100, st.warm + "%")
    + box(26, 375, 632, 61, "border:1.5px solid #000;border-radius:31px") + ["CLEAR","BALANCED","FAST"].map((k, i) => button("prof:" + i, 30 + 208 * i, 378, 208, 55, text("SETTINGS_REFRESH_" + k), st.prof === i, {sizes:"25,23,18", css:"border:0"})).join("")
    + button("settings", 26, 450, 632, 61, "Settings  ›", false, {sizes:"25", css:"border-width:1.5px"}) + rule(316, 529, 52, 4) + rule(0, 552, W, 2) + `</div>`;
}

// ---------- Settings ----------
const head = (title, back) => t(75, 68, 590, "56b,42,34,30", title) + chevron(33, 94, "left", 22, 2.6) + spot(back, 0, 66, 78, 78, "Back");
const row = (act, label, value = "", o = {}) => `<div class="srow" role="button" data-act="${esc(act)}" style="height:${o.h || 97}px;${o.last ? "border:0" : ""}">${o.icon ? `<span class="ic">${icon(o.icon, 0, 0, 43)}</span>` : ""}<span class="nm${o.bold ? " b" : ""}" ${o.css ? `style="${o.css}"` : ""}>${esc(label)}</span><span class="vl" data-row="34,30,25,23">${esc(value)}</span>${o.end ?? `<svg width="16" height="26" viewBox="0 0 16 26" fill="none" stroke="#000" stroke-width="2.4" stroke-linecap="round" stroke-linejoin="round"><path d="M3 3l10 10L3 23"/></svg>`}</div>`;
const pills = (key, names, now, gap = 8) => `<div class="pills" style="gap:${gap}px">${names.map(([v, label]) => `<div class="btn${String(now) === String(v) ? " on" : ""}" role="button" data-act="pick:${key}:${v}" style="position:static;flex:1 1 0;min-width:0;height:87px;border-radius:44px;padding:0 10px"><span class="b" data-fit="30,25,23,18,15" style="font-size:30px">${esc(label)}</span></div>`).join("")}</div>`;
const section = s => `<div class="sec">${esc(s)}</div>`, hint = s => `<div class="hint">${esc(s)}</div>`;
const toggle = (key, label, last) => row("tog:" + key, label, "", {last, end:`<i class="sw${st.tog[key] ? " on" : ""}"><i></i></i>`});
const layoutNames = () => [[0, text("SETTINGS_HOME_MINIMAL")], [1, text("SETTINGS_HOME_CLASSIC")], [2, text("SETTINGS_HOME_ONE_BOOK")]];
const languageName = () => LANGUAGES.find(l => l[0] === code)[1];
const page = (title, back, body) => statusBar(true) + head(title, back) + `<div class="tall" id="tall"><div class="tall-in" id="tallIn">${body}</div></div>`;
function settingsView() {
  const rows = [["CONNECTIONS", "Wifi", none("Connections"), st.wifi ? "Wi-Fi" : text("SETTINGS_NOT_CONNECTED")], ["DISPLAY", "Sun", "display", st.light ? fmt("SETTINGS_LIGHT_FMT", st.level) : text("SETTINGS_LIGHT_OFF")],
    ["HOME", "Home", "homepage", layoutNames()[st.layout][1]], ["BUTTONS", "Buttons", none("Buttons"), ""], ["SYNC", "Sync", none("Sync"), text("COMMON_OFF")], ["IMPORT", "Import", ADD, ""], ["SYSTEM", "Info", "system", ""], ["UPDATE", "Update", none("Software update"), ""]];
  return statusBar(true) + head(text("NAV_SETTINGS"), "home") + scene(badge(), 355, 166, 300, 163) + t(51, 184, 0, "42b", BRAND) + t(51, 249, 0, "25", "Atelier 1.9.5")
    + `<div class="a" style="left:28px;top:343px;width:628px">${rows.map(([k, ic, a, v], i) => row(a, text("SETTINGS_CATEGORY_" + k), v, {icon:ic, h:107, last:i === 7})).join("")}</div>`;
}
const edges = () => [["Crisp","CRISP"],["Strong","STRONG"],["Medium","MEDIUM"],["Light","LIGHT"]].map(([v, k]) => [v, text("SETTINGS_TEXT_" + k)]);
const displayView = () => page(text("SETTINGS_CATEGORY_DISPLAY"), "settings", row("say:The light is in quick controls: swipe down from the top edge.", text("SETTINGS_TAB_FRONTLIGHT"), st.light ? st.level + "%" : text("COMMON_OFF"), {icon:"Sun"})
  + section(text("SETTINGS_SLEEP_SCREEN")) + pills("sleep", [[0, text("SETTINGS_SLEEP_MONOLEAF")], [1, text("SETTINGS_SLEEP_COVER")], [2, text("SETTINGS_SLEEP_PICTURE")]], st.sleep)
  + row("say:On the reader, this lists your own pictures. The demo has one: choose My picture.", text("SETTINGS_CHOOSE_PICTURE"), "", {icon:"Picture"}) + hint(text("SETTINGS_SLEEP_HINT"))
  + section(text("SETTINGS_REFRESH")) + pills("prof", [[0, text("SETTINGS_REFRESH_CLEAR")], [1, text("SETTINGS_REFRESH_BALANCED")], [2, text("SETTINGS_REFRESH_FAST")]], st.prof) + hint(text("SETTINGS_REFRESH_HINT"))
  + section(text("SETTINGS_FULL_REFRESH")) + pills("full", [5,10,15,20].map(v => [v, v]), st.full) + hint(text("SETTINGS_FULL_REFRESH_HINT"))
  + section(text("SETTINGS_TEXT_EDGES")) + pills("look", edges(), st.look) + hint(text("SETTINGS_TEXT_EDGES_HINT"))
  + `<div style="height:18px"></div>` + toggle("ui", text("SETTINGS_SHARP_UI")) + toggle("images", text("BOOK_INLINE_IMAGES")) + toggle("tones", text("SETTINGS_SMOOTH_IMAGES")) + toggle("battery", text("SETTINGS_BATTERY_PERCENT"), true) + hint(text("SETTINGS_DISPLAY_HINT"))
  + `<div style="height:18px"></div>` + row(none("Advanced screen settings"), text("SETTINGS_ADVANCED_SCREEN"), "", {last:true}));
const homePageView = () => page(text("SETTINGS_CATEGORY_HOME"), "settings", section(text("SETTINGS_HOME_LAYOUT")) + pills("home", layoutNames(), st.layout, 11) + hint(text("SETTINGS_HOME_LAYOUT_HINT"))
  + section(text("SETTINGS_LIBRARY_VIEW")) + pills("lib", [[0, text("SETTINGS_LIBRARY_COVERS")], [1, text("SETTINGS_LIBRARY_LIST")]], +st.libList, 11) + hint(text("SETTINGS_LIBRARY_LIST_HINT"))
  + section(text("SETTINGS_DICTIONARY")) + row("say:On the reader, this downloads dictionaries to the card. In the demo, hold a word in a book.", text("SETTINGS_GET_DICTIONARIES"), "", {icon:"Book", last:true}) + hint(text("SETTINGS_DICTIONARY_HINT")));
const systemView = () => page(text("SETTINGS_CATEGORY_SYSTEM"), "settings", [["ABOUT", "Info", "About"], ["POWER", "Power", "Power"], ["DATETIME", "Clock", "Date & Time"], ["LANGUAGE", "Globe", ""], ["LOG", "Log", "Logs"]]
  .map(([k, ic, n], i) => row(n ? none(n) : "languages", text("SETTINGS_TAB_" + k), k === "LANGUAGE" ? languageName() : k === "LOG" ? text("COMMON_ON") : "", {icon:ic, last:i === 4})).join(""));
const languagesView = () => page(text("SETTINGS_TAB_LANGUAGE"), "system", LANGUAGES.map(([c, name], i) => row("language:" + c, name, "", {bold:c === code, css:`font-family:${family(c)}`, last:i === LANGUAGES.length - 1,
  end:c === code ? `<svg width="40" height="40" viewBox="0 0 40 40" fill="none"><circle cx="20" cy="20" r="20" fill="#000"/><path d="M11 20.5l6.5 6.5L29 14" stroke="#fff" stroke-width="3.6" stroke-linecap="round" stroke-linejoin="round"/></svg>` : ""})).join(""));

// ---------- the reading menu ----------
const STYLE_KEYS = ["REGULAR","BOLD","ITALIC","BOLD_ITALIC"];
const TABS = [`<path stroke-width="2.3" d="M9 5.5h12M9 12h12M9 18.5h12"/><path stroke-width="3.2" d="M4 5.5h.01M4 12h.01M4 18.5h.01"/>`, "", `<path stroke-width="2.3" d="M6 3h12v18l-6-5-6 5z"/>`, `<path stroke-width="2.3" d="M3 5.5h18M3 12h18M3 18.5h18"/><g fill="currentColor" stroke="none"><circle cx="16" cy="5.5" r="2.9"/><circle cx="8" cy="12" r="2.9"/><circle cx="15" cy="18.5" r="2.9"/></g>`];
const tabs = () => rule(4, 1137, 676, 2) + TABS.map((ic, i) => { const x = 4 + 169 * i, on = st.sheet === i;
  return `<div class="a" style="left:${x + 40}px;top:1146px;width:89px;height:64px;border-radius:14px;${on ? "background:#000;color:#fff" : ""}">${ic ? svg(23, 11, 43, 43, "0 0 24 24", ic) : `<span class="aa">Aa</span>`}</div>` + spot(i === 1 || i === 3 ? "sheet:" + i : `say:${i ? "Bookmarks are" : "Contents is"} not part of this demo.`, x, 1143, 169, 73, [text("BOOK_TOC"), text("BOOK_TYPEFACE"), text("BOOK_BOOKMARKS"), text("BOOK_MORE_SETTINGS")][i]); }).join("");
const grip = y => rule(307, y, 70, 5) + svg(632, y - 9, 26, 20, "0 0 26 20", `<path stroke-width="3.4" d="M3 6L13 14L23 6"/>`) + spot("closesheet", 590, y - 18, 94, 50, "Close");
const chips = (y, act, names, now, x = 27, w = 630) => { const g = 11, cw = (w - g * (names.length - 1)) / names.length; return names.map(([v, label], i) => button(act + ":" + v, x + i * (cw + g), y, cw, 91, label, String(now) === String(v), {r:20, sizes:"30,25,23,18,15"})).join(""); };
function sheetView() {
  if (st.sheet === 1) {
    const line = (y, key, what, value, lo, hi) => t(27, y + 21, 138, "30b,25,23,18", text(key)) + t(168, y + 21, 54, "30", value, {css:"text-align:right"}) + step(`step:${what}:-1`, 236, y, 85, 76, false, value > lo) + slider(333, y + 31, 228, (value - lo) / (hi - lo)) + step(`step:${what}:1`, 573, y, 85, 76, true, value < hi);
    return `<div class="a" data-act="closesheet" style="left:0;top:0;width:684px;height:608px"></div><div class="a" data-act="none" style="left:0;top:608px;width:684px;height:608px;background:#fff"></div>` + rule(0, 607, W, 2) + grip(630)
      + t(27, 670, 440, "25b", text("BOOK_TYPEFACE")) + button("say:On the reader, Get fonts downloads more typefaces to the card.", 487, 661, 170, 52, text("BOOK_GET_FONTS"), false, {sizes:"25,23,18,15", light:true, css:"border-width:1.5px"})
      + button("none", 27, 726, 305, 71, "Readerly R", true, {r:10, sizes:"25"}) + box(27, 868, 630, 61, "border:1.5px solid #000;border-radius:31px") + STYLE_KEYS.map((k, i) => button("style:" + i, 31 + 156 * i, 871, 155, 55, text("BOOK_FONT_STYLE_" + k), st.style === i, {sizes:"25,23,18,15", css:"border:0"})).join("")
      + line(951, "BOOK_SIZE", "size", st.size, 20, 80) + line(1048, "BOOK_WEIGHT", "weight", st.weight, 0, 6) + tabs();
  }
  const cap = (y, s, v, x = 27, w = 630) => t(x, y, w - 90, "30b,25,23,18", s) + (v === undefined ? "" : t(x, y, w, "30b", v, {css:"text-align:right;pointer-events:none"}));
  const num = (y, key, what, value, part, lo, hi) => cap(y, text(key), value) + step(`step:${what}:-1`, 27, y + 53, 102, 91, false, lo) + slider(146, y + 91, 392, part) + step(`step:${what}:1`, 555, y + 53, 102, 91, true, hi);
  return `<div class="a" data-act="none" style="inset:0;background:#fff"></div>` + statusBar(true) + grip(86) + num(112, "BOOK_LINE_GAP", "gap", st.gap, st.gap / 48, st.gap > 0, st.gap < 48) + num(283, "BOOK_MARGIN", "margin", [16,24,40,56][st.margin], st.margin / 3, st.margin > 0, st.margin < 3)
    + cap(454, text("BOOK_TEXT_ALIGN"), undefined, 27, 400) + chips(507, "align", [[0, text("BOOK_TEXT_ALIGN_LEFT")], [1, text("BOOK_TEXT_ALIGN_JUSTIFY")]], st.align, 27, 309) + cap(454, text("BOOK_HYPHENATION"), undefined, 348, 400) + chips(507, "hyph", [[0, text("COMMON_OFF")], [1, text("COMMON_ON")]], st.hyph, 348, 309)
    + cap(625, text("BOOK_TEXT_EDGES_FAST"), undefined, 27, 720) + chips(678, "look", edges(), st.look) + cap(796, text("BOOK_INFO_BAR")) + chips(849, "info", ["OFF","MINIMAL","FULL","CLASSIC"].map((k, i) => [i, text("BOOK_INFO_" + k)]), st.info)
    + button("more", 27, 978, 630, 91, "", false, {r:20}) + t(50, 1003, 540, "30b", text("BOOK_MORE_SETTINGS"), {css:"pointer-events:none"}) + chevron(620, 1014, "right", 20, 3) + tabs();
}
const inner = (title, back, body) => `<div class="a" data-act="none" style="inset:0;background:#fff"></div>` + statusBar(true) + chevron(36, 96, "left", 24, 4) + spot(back, 0, 66, 80, 84, "Back") + t(80, 84, 590, "34b,30,25", title) + body;
const hintNames = () => [[0, text("BOOK_INFO_OFF")], [1, text("BOOK_HINT_FEW")], [2, text("BOOK_HINT_MEDIUM")], [3, text("BOOK_HINT_MOST")]];
const moreView = () => inner(text("BOOK_MORE_SETTINGS"), "sheet:3", [["BOOK_ORIENT_TITLE", text("BOOK_ORIENT_PORTRAIT"), none("Orientation")], ["BOOK_INFO_BAR", text("BOOK_INFO_" + ["OFF","MINIMAL","FULL","CLASSIC"][st.info]), "sheet:3"], ["BOOK_TAP_ZONES_TITLE", text("BOOK_DEFAULT"), none("Tap zones")],
  ["BOOK_BACKGROUND_TITLE", text("COMMON_OFF"), none("Background")], ["BOOK_WRITING_TITLE", text("BOOK_WRITING_HORIZONTAL"), none("Text layout")], ["BOOK_SPACING", text("BOOK_PARAGRAPHS_LETTERS"), "spacing"], ["BOOK_UNDERLINE", text("BOOK_TAP_ZONE_NONE"), none("Underline")], ["BOOK_TURN_TITLE", text("SETTINGS_SCREEN_PAGE_DIRECT"), none("Page turn")],
  ["BOOK_WORD_HINTS", hintNames()[st.hints][1], "hints"]].map(([k, v, a], i) => { const x = 24 + i % 2 * 327, y = 164 + Math.floor(i / 2) * 175;
    return button(a, x, y, 310, 158, "", false, {r:20, label:text(k)}) + `<div class="a" style="pointer-events:none">${t(x + 22, y + 20, 246, "30b,25,23,18", text(k)) + t(x + 22, y + 92, 246, "30,25,23,18", v) + chevron(x + 276, y + 69, "right", 20, 3)}</div>`; }).join(""));
const spacingView = () => inner(text("BOOK_SPACING"), "more", [["BOOK_PARA_GAP_TITLE", "para", st.para, 0, 48, 2], ["BOOK_LETTER_GAP", "letter", st.letter, -2, 12, 1], ["BOOK_WORD_SPACING", "word", st.word, -4, 24, 1]].map(([k, a, v, lo, hi, by], i) => { const y = 170 + i * 166;
    return t(27, y, 630, "30b", text(k)) + step(`step:${a}:-${by}`, 27, y + 51, 157, 91, false, v > lo) + t(200, y + 75, 284, "30", v + " px", {css:"text-align:center"}) + step(`step:${a}:${by}`, 500, y + 51, 157, 91, true, v < hi); }).join("")
  + t(27, 668, 630, "30b", text("BOOK_INDENT")) + chips(719, "indent", [[0, text("BOOK_TAP_ZONE_NONE")], [1, text("BOOK_INDENT_ONE")], [2, text("BOOK_INDENT_TWO")], [3, text("BOOK_INDENT_THREE")]], st.indent));
const hintsView = () => inner(text("BOOK_WORD_HINTS"), "more", t(27, 170, 630, "30b", text("BOOK_HINTS_PAGE")) + chips(221, "hintn", hintNames(), st.hints) + t(27, 340, 630, "30b", text("BOOK_HINTS_LANGUAGE"))
  + chips(391, "hintl", [["en", "English"], ["vi", "Vietnamese"], ["es", "Spanish"]], st.hintLang) + t(27, 512, 630, "30", text("BOOK_HINTS_DESCRIPTION"), {wrap:true}));

// ---------- asleep and switched off ----------
const PICTURE = `<svg class="a" width="684" height="1216" viewBox="0 0 684 1216"><defs><linearGradient id="g" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#8d8d8d"/><stop offset="1" stop-color="#f4f4f4"/></linearGradient><linearGradient id="w" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#d8d8d8"/><stop offset="1" stop-color="#6b6b6b"/></linearGradient></defs>
<rect width="684" height="760" fill="url(#g)"/><circle cx="455" cy="430" r="92" fill="#fff"/><path d="M0 620L120 500 205 575 330 410 470 600 560 520 684 640V780H0z" fill="#a9a9a9"/><path d="M330 410l-52 69 34-9 20 24 26-20 34 20z" fill="#eee"/><path d="M0 700C110 640 210 690 320 670S560 640 684 690V800H0z" fill="#6f6f6f"/>
<rect y="760" width="684" height="456" fill="url(#w)"/><g fill="#fff" opacity=".7"><rect x="395" y="792" width="122" height="7" rx="3"/><rect x="415" y="822" width="92" height="7" rx="3"/><rect x="380" y="856" width="140" height="8" rx="4"/><rect x="425" y="898" width="84" height="8" rx="4"/><rect x="402" y="946" width="118" height="9" rx="4"/></g>
<path d="M150 985h230c-18 42-50 60-95 60h-58c-40 0-66-22-77-60z" fill="#1c1c1c"/><path d="M262 985V740l120 215H275z" fill="#f7f7f7"/><path d="M252 985V770l-86 185h80z" fill="#cfcfcf"/><rect x="254" y="726" width="7" height="262" fill="#1c1c1c"/>
<g fill="none" stroke="#1c1c1c" stroke-width="6" stroke-linecap="round"><path d="M120 250q22-24 40 0q20-24 42 0M235 320q16-18 30 0q15-18 32 0M88 350q14-15 26 0q13-15 28 0"/></g></svg>`;
function sleepView() {
  const b = st.current, off = st.power === "off";
  if (st.sleep === 1) return img("c" + b, 0, 95, 684, 1026);
  if (st.sleep === 2) return PICTURE;
  const d = new Date(), p = READ[b];
  return scene(art(false), 0, 965, W, 260) + t(38, 57, 0, "42b", BRAND) + rule(38, 151, 42, 4) + t(38, 183, 608, "42", text("DAY_" + ["SUNDAY","MONDAY","TUESDAY","WEDNESDAY","THURSDAY","FRIDAY","SATURDAY"][d.getDay()]))
    + `<div class="a" style="left:38px;top:280px;width:608px;height:220px;overflow:hidden">${scene(art(true), 0, 0, W, 220)}</div>` + t(33, 265, 0, "200b", d.getDate()) + t(38, 551, 608, "42", monthYear(d)) + (off ? "" : t(38, 620, 608, "30", fmt("STANDBY_READ_TODAY_FMT", duration(34))))
    + box(38, 729, 608, 270, "border:2px solid #000;border-radius:20px;background:#fff") + img("c" + b, 63, 754, 160, 220, "object-fit:cover") + t(246, 769, 380, "23b,18", text("HOME_CURRENTLY_READING"))
    + `<div class="a b clamp2" style="left:246px;top:815px;width:380px;font-size:34px;line-height:46px">${esc(BOOKS[b][0])}</div><i class="bar a" style="left:246px;top:932px;width:251px"><i style="width:${p}%"></i></i>` + t(508, 922, 100, "25", p + "%")
    + t(38, 1136, 608, "25", text(off ? "POWERED_OFF" : "STANDBY_PRESS_WAKE"), {css:"text-align:center"});
}

// The size that fits, as ScreenFitLabel picks it.
function fit(root) {
  for (const e of root.querySelectorAll("[data-fit]")) {
    const room = e.tagName === "SPAN" ? e.parentElement.clientWidth - 2 * parseFloat(getComputedStyle(e.parentElement).paddingLeft) - 8 : e.clientWidth;
    for (const size of e.dataset.fit.split(",")) { e.style.fontSize = size + "px"; if ((e.tagName === "SPAN" ? e.offsetWidth : e.scrollWidth) <= room) break; }
  }
  for (const e of root.querySelectorAll("[data-row]")) {   // in a row the value gives way first, then the name
    const name = e.previousElementSibling, full = () => name.scrollWidth <= name.clientWidth; name.style.fontSize = "";
    for (const size of e.dataset.row.split(",")) { e.style.fontSize = size + "px"; if (full()) break; }
    if (!full()) name.style.fontSize = "30px";
  }
}
return {W, H, esc, t, img, text, fmt, fit, family, libPages, BOOKS, READ, LANGUAGES, file:n => `./${n}?v=12`,
  use(state, language) { st = state; code = language; },
  views:{start:() => img("start", 0, 0, W, H), language:languageView, chooser:chooserView, home:homeView, library:libraryView, settings:settingsView, display:displayView, homepage:homePageView, system:systemView, languages:languagesView},
  quickView, sheetView, menus:{more:moreView, spacing:spacingView, hints:hintsView}, sleepView};
})();
