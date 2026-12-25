"use strict";
// Monoleaf interface demo. Everything runs in the browser; nothing is stored or sent.
(() => {
const W = 684, H = 1216;
const $ = id => document.getElementById(id);
const screen = $("screen"), wrap = $("wrap"), flash = $("flash"), glow = $("glow");
const esc = s => String(s).replace(/[&<>"]/g, c => ({"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;"}[c]));

// ---------- books (public domain) ----------
const KIEU = ["Trăm năm trong cõi người ta,","Chữ tài chữ mệnh khéo là ghét nhau.","Trải qua một cuộc bể dâu,","Những điều trông thấy mà đau đớn lòng.",
"Lạ gì bỉ sắc tư phong,","Trời xanh quen thói má hồng đánh ghen.","Cảo thơm lần giở trước đèn,","Phong tình cổ lục còn truyền sử xanh.",
"Rằng năm Gia Tĩnh triều Minh,","Bốn phương phẳng lặng hai kinh vững vàng.","Có nhà viên ngoại họ Vương,","Gia tư nghĩ cũng thường thường bậc trung.",
"Một trai con thứ rốt lòng,","Vương Quan là chữ nối dòng nho gia.","Đầu lòng hai ả tố nga,","Thúy Kiều là chị em là Thúy Vân.",
"Mai cốt cách tuyết tinh thần,","Mỗi người một vẻ mười phân vẹn mười.","Vân xem trang trọng khác vời,","Khuôn trăng đầy đặn nét ngài nở nang.",
"Hoa cười ngọc thốt đoan trang,","Mây thua nước tóc tuyết nhường màu da.","Kiều càng sắc sảo mặn mà,","So bề tài sắc lại là phần hơn."];
const MOBY = ["Call me Ishmael. Some years ago—never mind how long precisely—having little or no money in my purse, and nothing particular to interest me on shore, I thought I would sail about a little and see the watery part of the world. It is a way I have of driving off the spleen and regulating the circulation.",
"Whenever I find myself growing grim about the mouth; whenever it is a damp, drizzly November in my soul; whenever I find myself involuntarily pausing before coffin warehouses, and bringing up the rear of every funeral I meet; and especially whenever my hypos get such an upper hand of me, that it requires a strong moral principle to prevent me from deliberately stepping into the street, and methodically knocking people's hats off—then, I account it high time to get to sea as soon as I can.",
"This is my substitute for pistol and ball. With a philosophical flourish Cato throws himself upon his sword; I quietly take to the ship. There is nothing surprising in this. If they but knew it, almost all men in their degree, some time or other, cherish very nearly the same feelings towards the ocean with me.",
"There now is your insular city of the Manhattoes, belted round by wharves as Indian isles by coral reefs—commerce surrounds it with her surf. Right and left, the streets take you waterward. Its extreme downtown is the battery, where that noble mole is washed by waves, and cooled by breezes, which a few hours previous were out of sight of land. Look at the crowds of water-gazers there."];
const PRIDE = ["It is a truth universally acknowledged, that a single man in possession of a good fortune, must be in want of a wife.",
"However little known the feelings or views of such a man may be on his first entering a neighbourhood, this truth is so well fixed in the minds of the surrounding families, that he is considered the rightful property of some one or other of their daughters.",
"“My dear Mr. Bennet,” said his lady to him one day, “have you heard that Netherfield Park is let at last?”","Mr. Bennet replied that he had not.",
"“But it is,” returned she; “for Mrs. Long has just been here, and she told me all about it.”","Mr. Bennet made no answer.",
"“Do you not want to know who has taken it?” cried his wife impatiently.","“You want to tell me, and I have no objection to hearing it.”","This was invitation enough."];
const ALICE = ["Alice was beginning to get very tired of sitting by her sister on the bank, and of having nothing to do: once or twice she had peeped into the book her sister was reading, but it had no pictures or conversations in it, “and what is the use of a book,” thought Alice “without pictures or conversations?”",
"So she was considering in her own mind (as well as she could, for the hot day made her feel very sleepy and stupid), whether the pleasure of making a daisy-chain would be worth the trouble of getting up and picking the daisies, when suddenly a White Rabbit with pink eyes ran close by her.",
"There was nothing so very remarkable in that; nor did Alice think it so very much out of the way to hear the Rabbit say to itself, “Oh dear! Oh dear! I shall be late!”"];
const BOOKS = [
 {t:"Truyện Kiều",a:"Nguyễn Du",c:0,ch:"Phần đầu",verse:KIEU,pct:41},
 {t:"Moby-Dick",a:"Herman Melville",c:1,ch:"Chapter 1. Loomings",text:MOBY,pct:12},
 {t:"Pride and Prejudice",a:"Jane Austen",c:2,ch:"Chapter 1",text:PRIDE,pct:63},
 {t:"Alice's Adventures in Wonderland",a:"Lewis Carroll",c:3,ch:"Down the Rabbit-Hole",text:ALICE,pct:5},
 {t:"Walden",a:"Henry David Thoreau",c:2,pct:0},{t:"Dracula",a:"Bram Stoker",c:1,pct:0},
 {t:"Lục Vân Tiên",a:"Nguyễn Đình Chiểu",c:0,pct:0},{t:"Frankenstein",a:"Mary Shelley",c:3,pct:0},
 {t:"The Time Machine",a:"H. G. Wells",c:1,pct:0},{t:"Little Women",a:"Louisa May Alcott",c:2,pct:0},
 {t:"Treasure Island",a:"Robert Louis Stevenson",c:0,pct:0},{t:"Through the Looking-Glass",a:"Lewis Carroll",c:3,pct:0}];

// ---------- state ----------
const fresh = () => ({view:"boot",layout:"minimal",chosen:false,libView:"covers",profile:"balanced",fullEvery:5,turns:0,
  current:0,recent:[1,2,3],page:{},font:30,face:"Georgia",qc:false,sheet:false,locked:false,lockNotice:0,light:true,bright:26,warm:52,
  wifi:true,remote:false,libTab:0,libPage:0,author:null,sub:null});
let st = fresh();
let bootTimer = 0;

// ---------- small helpers ----------
const clock = () => { const d = new Date(); return String(d.getHours()).padStart(2,"0")+":"+String(d.getMinutes()).padStart(2,"0"); };
const statusBar = (left=true) => `<div class="status"><span class="batt"><i></i>60%</span><span class="mid">${clock()}</span><span>${st.wifi?wifiSvg(26):""}</span></div>`;
function cover(b, x, y, w, h, extra="") {
  const big = w > 250;
  const tSize = Math.max(16, Math.round(w * (b.t.length > 22 ? .1 : .14)));
  return `<div class="cover c${b.c} ${extra}" style="left:${x}px;top:${y}px;width:${w}px;height:${h}px"><div class="frame"></div>
    <div class="ct" style="font-size:${tSize}px">${esc(b.t)}</div><div class="orn"></div>
    <div class="ca" style="font-size:${Math.round(w*(big?.065:.08))}px">${esc(b.a)}</div></div>`;
}
const svg = (p, s=34) => `<svg viewBox="0 0 24 24" width="${s}" height="${s}" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round">${p}</svg>`;
const wifiSvg = s => svg('<path d="M2 8.5a15 15 0 0 1 20 0M5 12a10 10 0 0 1 14 0M8.5 15.5a5 5 0 0 1 7 0"/><circle cx="12" cy="19" r="1" fill="currentColor"/>', s);
const ICON = {
  wifi: wifiSvg(34), remote: svg('<rect x="7" y="2" width="10" height="20" rx="3"/><path d="M12 6v3M10 13h4"/>'),
  light: svg('<circle cx="12" cy="12" r="4"/><path d="M12 2v2M12 20v2M2 12h2M20 12h2M4.9 4.9l1.4 1.4M17.7 17.7l1.4 1.4M4.9 19.1l1.4-1.4M17.7 6.3l1.4-1.4"/>'),
  refresh: svg('<path d="M20 11a8 8 0 0 0-14-5l-2 2M4 13a8 8 0 0 0 14 5l2-2"/><path d="M4 4v4h4M20 20v-4h-4"/>'),
  lock: svg('<rect x="5" y="11" width="14" height="10" rx="2"/><path d="M8 11V7a4 4 0 0 1 8 0v4"/>'),
  display: svg('<rect x="3" y="4" width="18" height="13" rx="2"/><path d="M8 21h8"/>'), buttons: svg('<rect x="3" y="7" width="18" height="10" rx="5"/><circle cx="8" cy="12" r="1.5"/>'),
  sync: svg('<path d="M20 11a8 8 0 0 0-14-5l-2 2M4 13a8 8 0 0 0 14 5l2-2"/>'), import: svg('<path d="M12 3v12M7 10l5 5 5-5M4 21h16"/>'),
  book: svg('<path d="M4 4.5A1.5 1.5 0 0 1 5.5 3H19v18H5.5A1.5 1.5 0 0 1 4 19.5z"/><path d="M8 3v18"/>'),
  shelf: svg('<path d="M5 4v16M9.5 4v16M14 5.5l4 14.5M3 20h18"/>'),
  gear: svg('<circle cx="12" cy="12" r="3"/><path d="M12 2.5v3M12 18.5v3M2.5 12h3M18.5 12h3M5.3 5.3l2.1 2.1M16.6 16.6l2.1 2.1M5.3 18.7l2.1-2.1M16.6 7.4l2.1-2.1"/>'),
  system: svg('<circle cx="12" cy="12" r="9"/><path d="M12 8v5M12 16h.01"/>'), connections: wifiSvg(34), update: svg('<path d="M12 21V9M7 14l5-5 5 5M4 3h16"/>'),
};

// ---------- e-ink refresh look ----------
let flashTimers = [];
function refresh(kind) {
  flashTimers.forEach(clearTimeout); flashTimers = [];
  const steps = kind === "full" ? [["black",150],["white",110]]
    : st.profile === "clear" ? [["black",90],["white",70]] : st.profile === "balanced" ? [["grey",70]] : [];
  let t = 0; flash.className = "flash";
  for (const [c, d] of steps) { flashTimers.push(setTimeout(() => flash.className = "flash " + c, t)); t += d; }
  flashTimers.push(setTimeout(() => flash.className = "flash", t));
}
function pageTurned() { st.turns++; if (st.turns % st.fullEvery === 0) refresh("full"); else refresh("page"); }
function applyLight() {
  glow.style.opacity = st.light ? 1 : 0;
  glow.style.background = `rgba(255,${Math.round(226-st.warm*.4)},${Math.round(196-st.warm*.9)},${(.02+st.warm/100*.1).toFixed(3)})`;
  screen.style.filter = st.light ? `brightness(${(0.94+st.bright/100*.1).toFixed(3)})` : "brightness(.9)";
}
function toast(text) {
  const t = document.createElement("div"); t.className = "toast"; t.textContent = text; screen.appendChild(t);
  setTimeout(() => t.remove(), 2300);
}

// ---------- screens ----------
function bootView() {
  return `<div class="s center" style="left:0;right:0;top:360px"><img src="./leaf.png" width="260" height="348" alt="" draggable="false"></div>
  <div class="s center" style="left:0;right:0;top:795px;font:600 78px/1 Georgia,serif;letter-spacing:1px">monoleaf.</div>
  <div class="s center" style="left:0;right:0;top:880px;font:500 26px/1 system-ui,sans-serif;letter-spacing:2px">A quieter way to read.</div>`;
}
function mini(kind) {
  if (kind === "minimal") return `<div class="mini"><b style="left:12px;top:12px;width:56px;height:8px"></b><i style="left:42px;top:34px;width:66px;height:96px"></i><b style="left:30px;top:142px;width:90px;height:6px"></b><i style="left:14px;top:178px;width:34px;height:50px"></i><i style="left:58px;top:178px;width:34px;height:50px"></i><i style="left:102px;top:178px;width:34px;height:50px"></i></div>`;
  if (kind === "classic") return `<div class="mini"><b style="left:10px;top:8px;width:130px;height:4px;opacity:.5"></b><b style="left:12px;top:22px;width:56px;height:8px"></b><i style="left:12px;top:40px;width:70px;height:104px"></i><b style="left:92px;top:60px;width:40px;height:6px"></b><b style="left:12px;top:160px;width:120px;height:7px"></b><b style="left:12px;top:174px;width:90px;height:7px"></b><b style="left:16px;top:222px;width:20px;height:12px"></b><b style="left:65px;top:222px;width:20px;height:12px"></b><b style="left:114px;top:222px;width:20px;height:12px"></b></div>`;
  return `<div class="mini"><b style="left:12px;top:10px;width:32px;height:7px"></b><i style="left:12px;top:26px;width:112px;height:168px"></i><b style="left:128px;top:28px;width:2px;height:164px"></b><b style="left:133px;top:30px;width:2px;height:160px"></b><b style="left:12px;top:206px;width:90px;height:8px"></b><b style="left:116px;top:206px;width:22px;height:8px"></b></div>`;
}
const LAYOUTS = [["minimal","Minimal","Current book and recent covers. No status bar."],["classic","Classic","Current book, with time and battery on top."],["onebook","One book","One large cover of your current book."]];
function chooserView() {
  return `<div class="s" style="left:36px;top:36px;font:700 56px/1.1 system-ui,sans-serif">Choose your Home</div>
  <div class="s" style="left:36px;top:116px;font:500 30px/1.2 system-ui,sans-serif">Tap one to start.</div>
  ${LAYOUTS.map(([k,n,d],i)=>`<div class="chooser-row" data-act="choose:${k}" style="top:${180+i*320}px">${mini(k)}<div><h4>${n}</h4><p>${d}</p></div></div>`).join("")}
  <div class="s meta" style="left:36px;right:36px;top:1150px">You can change this later in Settings &gt; Display.</div>`;
}
function homeMinimal() {
  const b = BOOKS[st.current];
  return `<div class="s wordmark" style="left:36px;top:20px">monoleaf.</div>
  <div class="s tap" data-act="qc" role="button" aria-label="Quick controls" style="left:562px;top:8px;width:86px;height:68px;display:flex;align-items:center;justify-content:center"><div style="width:18px;height:18px;border-right:3px solid #1d1d1b;border-bottom:3px solid #1d1d1b;transform:rotate(45deg);margin-top:-8px"></div></div>
  <div class="s rule" style="left:36px;top:88px;width:612px"></div>
  <div class="s caps center" style="left:36px;top:110px;width:612px">Currently reading</div>
  <div class="tap" data-act="open:${st.current}">${cover(b,158,145,368,522)}</div>
  <div class="s title center ell" style="left:36px;top:685px;width:612px">${esc(b.t)}</div>
  <div class="s meta center ell" style="left:36px;top:775px;width:612px">${esc(b.a)}</div>
  <div class="s" style="left:90px;top:825px;width:430px;height:5px;background:#b0b0b0"><div style="width:${b.pct}%;height:5px;background:#1d1d1b"></div></div>
  <div class="s metab" style="left:540px;top:810px">${b.pct}%</div>
  <div class="s rule" style="left:36px;top:854px;width:612px"></div>
  <div class="s caps" style="left:36px;top:867px">Recent books</div>
  <div class="s metab tap" data-act="library" style="left:458px;top:860px;width:190px;text-align:right">All books &nbsp;&gt;</div>
  ${st.recent.slice(0,3).map((k,i)=>{const r=BOOKS[k];return `<div class="s tap" data-act="open:${k}" style="left:${36+i*210}px;top:922px;width:192px;height:284px">${cover(r,24,0,144,204)}<div class="s meta center ell" style="left:0;top:214px;width:192px">${esc(r.t)}</div></div>`;}).join("")}`;
}
function homeClassic() {
  const b = BOOKS[st.current];
  return `${statusBar()}<div class="s wordmark" style="left:36px;top:76px;font-size:44px">monoleaf.</div>
  <div class="tap" data-act="open:${st.current}">${cover(b,36,150,330,495)}</div>
  <div class="s caps" style="left:396px;top:420px">Reading</div><div class="s hero" style="left:396px;top:458px">${b.pct}%</div>
  <div class="s meta" style="left:396px;top:516px">Read 2 min</div><div class="s" style="left:384px;top:410px;width:2px;height:235px;background:#1d1d1b"></div>
  <div class="s meta" style="left:36px;top:678px">${esc(b.a)}</div>
  <div class="s title" style="left:36px;top:716px;width:612px;max-height:86px;overflow:hidden">${esc(b.t)}</div>
  <div class="s meta" style="left:36px;top:820px">Tap the cover to continue.</div>
  <div class="s meta" style="left:36px;top:856px"><b>6-day</b> reading streak</div>
  ${[["open:"+st.current,"Continue",ICON.book],["library","Library",ICON.shelf],["settings","Settings",ICON.gear]].map(([a,n,ic],i)=>`<div class="s tap center meta" data-act="${a}" style="left:${36+i*216}px;top:1040px;width:180px">${ic}<div>${n}</div></div>`).join("")}`;
}
function homeOneBook() {
  const b = BOOKS[st.current], w = 552, h = 828, x = 36, y = 80, n = Math.round((100-b.pct)/100*12);
  return `<div class="s" style="left:36px;top:22px;font:500 30px/1 system-ui,sans-serif">${clock()}</div>
  <div class="s meta" style="right:36px;top:24px"><b>6</b> reading streak</div>
  <div class="tap" data-act="open:${st.current}">${cover(b,x,y,w,h)}</div>
  <div class="edges" style="left:${x+w+4}px;top:${y+6}px;height:${h-12}px">${Array.from({length:n},(_, i)=>`<i style="left:${i*5}px;top:${i}px;bottom:${i}px"></i>`).join("")}</div>
  <div class="s hero ell" style="left:36px;top:${y+h+40}px;width:470px">${esc(b.t)}</div>
  <div class="s meta ell" style="left:36px;top:${y+h+96}px;width:470px">${esc(b.a)}</div>
  <div class="s" style="right:36px;top:${y+h+40}px;font:300 42px/1.2 system-ui,sans-serif">${b.pct}%</div>
  ${[["library","Library"],["open:"+st.current,"Continue"],["settings","Settings"]].map(([a,t],i)=>`<div class="s tap center" data-act="${a}" style="left:${36+i*204}px;top:1130px;width:204px;font:500 30px/1 system-ui,sans-serif">${t}</div>`).join("")}`;
}
function libraryView() {
  const tabs = ["Books","Authors","Collections"].map((t,i)=>`<span data-act="libtab:${i}" class="${st.libTab===i?"on":""}">${t}</span>`).join("") + `<span class="search" data-act="search">Search</span>`;
  let body = "", pages = 1;
  let books = BOOKS.map((b,i)=>i);
  if (st.libTab === 1 && st.author === null) {
    const authors = [...new Set(BOOKS.map(b=>b.a))].sort();
    pages = Math.ceil(authors.length/7); const pg = Math.min(st.libPage, pages-1);
    body = `<div class="lib-list">${authors.slice(pg*7,pg*7+7).map(a=>`<div class="lib-row" data-act="author:${esc(a)}"><div><b>${esc(a)}</b><span>${BOOKS.filter(b=>b.a===a).length} book${BOOKS.filter(b=>b.a===a).length>1?"s":""}</span></div><div class="chev" style="width:14px;height:14px;border-right:3px solid #1d1d1b;border-top:3px solid #1d1d1b;transform:rotate(45deg)"></div></div>`).join("")}</div>`;
  } else if (st.libTab === 2) {
    body = `<div class="s meta center" style="left:60px;right:60px;top:480px">No collections yet. On the reader, each folder on the card becomes a collection.</div>`;
  } else {
    if (st.author !== null) books = books.filter(i=>BOOKS[i].a===st.author);
    const per = st.libView === "list" ? 7 : 9;
    pages = Math.max(1, Math.ceil(books.length/per)); const pg = Math.min(st.libPage, pages-1);
    const shown = books.slice(pg*per, pg*per+per);
    body = (st.author!==null?`<div class="s metab tap" data-act="leaveauthor" style="left:36px;top:132px">‹ ${esc(st.author)}</div>`:"") +
      (st.libView === "list"
        ? `<div class="lib-list" style="top:${st.author!==null?190:140}px">${shown.map(i=>`<div class="lib-row" data-act="open:${i}"><div style="min-width:0"><b class="ell">${esc(BOOKS[i].t)}</b><span>${esc(BOOKS[i].a)}</span></div><span>${BOOKS[i].pct?BOOKS[i].pct+"%":""}</span></div>`).join("")}</div>`
        : `<div class="lib-grid" style="top:${st.author!==null?190:140}px">${shown.map(i=>`<div class="lib-card" data-act="open:${i}">${cover(BOOKS[i],0,0,188,282)}</div>`).join("")}</div>`);
  }
  const pg = Math.min(st.libPage, pages-1);
  return `${statusBar()}<div class="lib-tabs">${tabs}</div>${body}
  <div class="pager"><b data-act="libprev">‹</b><span>${pg+1} / ${pages}</span><b data-act="libnext">›</b></div>`;
}
function libPages() {
  if (st.libTab === 2) return 1;
  if (st.libTab === 1 && st.author === null) return Math.ceil(new Set(BOOKS.map(b=>b.a)).size/7);
  const n = st.author === null ? BOOKS.length : BOOKS.filter(b=>b.a===st.author).length;
  return Math.max(1, Math.ceil(n/(st.libView === "list" ? 7 : 9)));
}
function readerView() {
  const b = BOOKS[st.current];
  const body = b.verse ? `<h3>${esc(b.t)}</h3>` + b.verse.map(l=>`<p class="verse">${esc(l)}</p>`).join("")
    : b.text ? `<h3>${esc(b.ch)}</h3>` + b.text.map((p,i)=>`<p class="${i?"":"first"}">${esc(p)}</p>`).join("")
    : `<h3>${esc(b.t)}</h3><p class="first">This is a demo, so this book has no text here. On the reader, every book on your card opens with its own pages, fonts and progress.</p>`;
  const end = `<p class="first" style="margin-top:1.4em;font-style:italic;text-align:center">End of the demo text. On the reader, the book goes on.</p>`;
  return `${statusBar()}<div class="page" id="page"><div class="flow" id="flow" style="font-family:${st.face};font-size:${st.font}px;line-height:1.5;column-width:596px;column-gap:88px">${body}${end}</div></div>
  <div class="foot"><span class="ell" style="max-width:430px">${esc(b.ch||b.t)}</span><span id="pg"></span></div>
  ${st.sheet ? sheetView() : ""}`;
}
function sheetView() {
  const faces = [["Georgia","Serif"],["system-ui","Sans"],["'Courier New'","Mono"]];
  return `<div class="sheet" data-act="none"><div class="caps" style="font-size:21px">Typeface</div>
  <div class="typefaces">${faces.map(([f,n])=>`<span data-act="face:${f}" class="${st.face===f?"on":""}" style="font-family:${f}">${n}</span>`).join("")}</div>
  <div class="sizes"><b data-act="font:-2">−</b><div class="bar"><i style="width:${(st.font-22)/22*100}%"></i></div><b data-act="font:2">+</b><span style="width:50px">${st.font}</span></div>
  <div class="sheet-actions"><span data-act="home">Home</span><span data-act="library">Library</span><span data-act="closesheet">Close</span></div></div>`;
}
function settingsView() {
  const rows = [["display","Display"],["buttons","Buttons"],["sync","Sync"],["import","Import"],["system","System"],["connections","Connections"],["update","Software update"]];
  return `${statusBar()}<div class="back" data-act="home">Settings</div>
  <div class="card" style="top:150px"><div style="font:600 44px/1 Georgia,serif">monoleaf.</div><div class="meta" style="margin-top:10px">Demo of version 1.7.7</div></div>
  <div class="rows" style="top:300px">${rows.map(([k,n])=>`<div class="row" data-act="sub:${k}"><span class="ic">${ICON[k]}</span>${n}<span class="chev"></span></div>`).join("")}</div>`;
}
function displayView() {
  const seg = (act, opts, cur) => `<div class="seg">${opts.map(([v,n])=>`<span data-act="${act}:${v}" class="${String(cur)===String(v)?"on":""}">${n}</span>`).join("")}</div>`;
  return `${statusBar()}<div class="back" data-act="settings">Display</div>
  <div class="rows" style="top:130px;border:0">
   <div class="section">Home layout</div>${LAYOUTS.map(([k,n,d])=>`<div class="choice ${st.layout===k?"on":""}" data-act="layout:${k}"><i></i><div>${n}<small>${d}</small></div></div>`).join("")}
   <div class="section">Library view</div>${seg("libview",[["covers","Covers"],["list","List"]],st.libView)}
   <div class="section">Refresh</div>${seg("profile",[["clear","Clear"],["balanced","Balanced"],["fast","Fast"]],st.profile)}
   <div class="section">Full refresh (pages)</div>${seg("full",[[5,"5"],[10,"10"],[15,"15"],[20,"20"]],st.fullEvery)}
  </div>`;
}
const SUB = {buttons:["Buttons","Choose what the front keys and the volume keys do, on Home and while reading."],
  sync:["Sync","Keep your reading position in step with KOReader and other devices through a sync server."],
  import:["Import","Send books from your phone or computer over Wi-Fi, or copy EPUB files to the card."],
  system:["System","Language, date and time, storage, battery and device information."],
  connections:["Connections","Wi-Fi, Bluetooth page-turn remotes and USB."],
  update:["Software update","The reader checks for new versions over Wi-Fi. You can also install any recent version from the web installer."]};
function subView() {
  const [t, d] = SUB[st.sub];
  return `${statusBar()}<div class="back" data-act="settings">${t}</div>
  <div class="s meta" style="left:36px;right:36px;top:170px;font-size:28px">${d}</div>
  <div class="s meta" style="left:36px;right:36px;top:330px;color:#77776f">In the demo, only Display can be changed.</div>`;
}
function qcView() {
  const tile = (act, on, icon, cap) => `<div class="tile ${on?"on":""}" data-act="${act}">${icon}<span>${cap}</span></div>`;
  return `<div class="qc-shade" data-act="closeqc"></div><div class="qc" data-act="none">${statusBar()}
  <div class="tiles">${tile("t:wifi",st.wifi,ICON.wifi,"Wi-Fi")}${tile("t:remote",st.remote,ICON.remote,"Remote")}${tile("t:light",st.light,ICON.light,"Light")}${tile("t:every",false,ICON.refresh,"Every "+st.fullEvery)}${tile("t:lock",false,ICON.lock,"Touch")}</div>
  <div class="slider">${svg('<circle cx="12" cy="12" r="4"/><path d="M12 2v2M12 20v2M2 12h2M20 12h2"/>',30)}<input id="bright" type="range" min="0" max="100" value="${st.bright}" aria-label="Brightness"><span class="v">${st.bright}%</span></div>
  <div class="slider">${svg('<path d="M20 14.5A8 8 0 1 1 9.5 4a6.5 6.5 0 0 0 10.5 10.5z"/>',30)}<input id="warm" type="range" min="0" max="100" value="${st.warm}" aria-label="Warmth"><span class="v">${st.warm}%</span></div>
  <div class="seg">${[["clear","Clear"],["balanced","Balanced"],["fast","Fast"]].map(([v,n])=>`<span data-act="profile:${v}" class="${st.profile===v?"on":""}">${n}</span>`).join("")}</div>
  <div class="wide" data-act="settings">Settings</div><div class="handle"></div></div>`;
}

// ---------- render ----------
function render() {
  let html = "";
  switch (st.view) {
    case "boot": html = bootView(); break;
    case "chooser": html = chooserView(); break;
    case "home": html = st.layout === "classic" ? homeClassic() : st.layout === "onebook" ? homeOneBook() : homeMinimal(); break;
    case "library": html = libraryView(); break;
    case "reader": html = readerView(); break;
    case "settings": html = settingsView(); break;
    case "display": html = displayView(); break;
    case "sub": html = subView(); break;
  }
  if (st.qc) html += qcView();
  screen.innerHTML = html;
  if (st.view === "reader") layoutPage();
  if (st.qc) {
    for (const id of ["bright","warm"]) {
      const el = $(id); if (!el) continue;
      el.addEventListener("input", () => { st[id] = +el.value; el.nextElementSibling.textContent = el.value + "%"; applyLight(); });
      el.addEventListener("pointerdown", e => e.stopPropagation());
    }
  }
  applyLight();
}
function readerPages() { const flow = $("flow"); return flow ? Math.max(1, Math.round((flow.scrollWidth + 88) / (596 + 88))) : 1; }
function layoutPage() {
  const flow = $("flow"); if (!flow) return;
  const n = readerPages(); const p = Math.min(st.page[st.current] || 0, n - 1); st.page[st.current] = p;
  flow.style.transform = `translateX(${-p * (596 + 88)}px)`;
  const pg = $("pg"); if (pg) pg.textContent = `${p + 1} / ${n}`;
}
function go(view, kind="ui") { st.view = view; st.qc = false; st.sheet = false; render(); refresh(kind); }
function openBook(i) {
  st.current = i; st.recent = [st.recent.find(k=>k!==i) ?? 1, ...st.recent].filter((k,j,a)=>k!==i && a.indexOf(k)===j).slice(0,3);
  if (st.recent.length < 3) for (let k=0;k<BOOKS.length && st.recent.length<3;k++) if (k!==i && !st.recent.includes(k)) st.recent.push(k);
  go("reader", "full");
}
function turn(dir) {
  if (st.view === "reader") {
    const n = readerPages(), p = (st.page[st.current] || 0) + dir;
    if (p < 0 || p >= n) { if (p >= n) toast("End of the demo text"); return; }
    st.page[st.current] = p; layoutPage(); pageTurned();
    const b = BOOKS[st.current]; if (b.pct < 99) b.pct = Math.min(99, b.pct + (dir > 0 ? 1 : 0));
  } else if (st.view === "library") {
    const p = st.libPage + dir; if (p < 0 || p >= libPages()) return; st.libPage = p; render(); pageTurned();
  }
}

// ---------- actions ----------
function act(a) {
  const [k, v] = a.split(/:(.*)/s);
  switch (k) {
    case "none": return;
    case "choose": st.layout = v; st.chosen = true; go("home", "full"); return;
    case "open": openBook(+v); return;
    case "home": go("home"); return;
    case "library": st.libPage = 0; go("library"); return;
    case "settings": go("settings"); return;
    case "sub": if (v === "display") go("display"); else { st.sub = v; go("sub"); } return;
    case "qc": st.qc = true; render(); refresh("ui"); return;
    case "closeqc": st.qc = false; render(); refresh("ui"); return;
    case "libtab": st.libTab = +v; st.libPage = 0; st.author = null; render(); refresh("ui"); return;
    case "author": st.author = v; st.libTab = 0; st.libPage = 0; render(); refresh("ui"); return;
    case "leaveauthor": st.author = null; st.libTab = 1; st.libPage = 0; render(); refresh("ui"); return;
    case "search": toast("Search uses the keyboard on the reader"); return;
    case "libprev": turn(-1); return;
    case "libnext": turn(1); return;
    case "closesheet": st.sheet = false; render(); refresh("ui"); return;
    case "face": st.face = v; render(); refresh("page"); return;
    case "font": st.font = Math.max(22, Math.min(44, st.font + +v)); render(); refresh("page"); return;
    case "layout": st.layout = v; render(); refresh("ui"); toast("Home layout saved"); return;
    case "libview": st.libView = v; render(); refresh("ui"); return;
    case "profile": st.profile = v; render(); refresh("page"); return;
    case "full": st.fullEvery = +v; render(); refresh("ui"); return;
    case "t": {
      if (v === "wifi") st.wifi = !st.wifi;
      if (v === "remote") { st.remote = !st.remote; if (st.remote) toast("Remote: pair it on the reader"); }
      if (v === "light") st.light = !st.light;
      if (v === "every") { const o = [5,10,15,20]; st.fullEvery = o[(o.indexOf(st.fullEvery)+1)%o.length]; toast(`Full refresh: ${st.fullEvery} pages`); }
      if (v === "lock") { st.qc = false; st.locked = true; st.lockNotice = Date.now(); render(); refresh("ui"); toast("Touch locked. Hold Home to unlock."); return; }
      render(); refresh("ui"); return;
    }
  }
}

// ---------- input: taps and swipes, in screen pixels ----------
let scale = 1, down = null;
const toScreen = e => { const r = wrap.getBoundingClientRect(); return {x:(e.clientX - r.left) / scale, y:(e.clientY - r.top) / scale}; };
wrap.addEventListener("pointerdown", e => { down = {...toScreen(e), cx:e.clientX, cy:e.clientY, t:e.target}; try { wrap.setPointerCapture(e.pointerId); } catch {} });
wrap.addEventListener("dragstart", e => e.preventDefault());
wrap.addEventListener("pointerup", e => {
  if (!down) return; const start = down; down = null;
  if (st.view === "boot") return;
  if (st.locked) {
    if (Date.now() - st.lockNotice > 4000) { st.lockNotice = Date.now(); toast("Touch locked. Hold Home to unlock."); }
    return;
  }
  const p = toScreen(e), dx = p.x - start.x, dy = p.y - start.y;
  if (st.qc && -dy >= 60 && -dy > 2 * Math.abs(dx)) { st.qc = false; render(); refresh("ui"); return; }
  if (!st.qc && st.view !== "chooser" && start.y <= 127 && dy >= 60 && dy > 2 * Math.abs(dx)) { st.qc = true; st.sheet = false; render(); refresh("ui"); return; }
  if (!st.qc && !st.sheet && Math.abs(dx) >= 60 && Math.abs(dx) > 2 * Math.abs(dy) && (st.view === "reader" || st.view === "library")) { turn(dx < 0 ? 1 : -1); return; }
  if (Math.abs(dx) > 16 || Math.abs(dy) > 16) return;
  const hit = document.elementFromPoint(e.clientX, e.clientY);
  const target = hit && hit.closest("[data-act]");
  if (target && screen.contains(target)) { act(target.dataset.act); return; }
  if (st.view === "reader" && !st.qc) {
    if (st.sheet) { st.sheet = false; render(); refresh("ui"); return; }
    if (p.x < W / 3) turn(-1); else if (p.x > W * 2 / 3) turn(1); else { st.sheet = true; render(); refresh("ui"); }
  }
});
wrap.addEventListener("pointercancel", () => { down = null; });

// Front keys. Holding Home unlocks touch; a short press goes Home.
let homeHold = 0, holdDone = false;
$("keyHome").addEventListener("pointerdown", () => {
  holdDone = false;
  homeHold = setTimeout(() => { if (st.locked) { st.locked = false; holdDone = true; toast("Touch unlocked"); } }, 1000);
});
$("keyHome").addEventListener("pointerup", () => {
  clearTimeout(homeHold); if (holdDone || st.view === "boot") return;
  if (st.view === "chooser") return;
  if (st.view === "library" && st.author !== null) { st.author = null; st.libTab = 1; render(); refresh("ui"); return; }
  go("home");
});
$("keyHome").addEventListener("pointerleave", () => clearTimeout(homeHold));
$("keyPrev").addEventListener("click", () => {
  if (st.view === "home" && !st.qc) { act("library"); return; }
  turn(-1);
});
$("keyNext").addEventListener("click", () => {
  if (st.view === "home" && !st.qc) { openBook(st.current); return; }
  turn(1);
});
document.addEventListener("keydown", e => {
  if (e.key === "ArrowRight" || e.key === "PageDown") turn(1);
  else if (e.key === "ArrowLeft" || e.key === "PageUp") turn(-1);
  else if (e.key === "Escape") { if (st.qc) act("closeqc"); else if (st.view !== "boot" && st.view !== "chooser") go("home"); }
});

// ---------- size the screen to the window ----------
function fit() {
  const narrow = window.innerWidth < 700;
  const availW = Math.min(window.innerWidth - (narrow ? 40 : 380), 520);
  const availH = window.innerHeight - (narrow ? 200 : 240);
  scale = Math.max(.28, Math.min(availW / W, availH / H));
  wrap.style.width = Math.round(W * scale) + "px"; wrap.style.height = Math.round(H * scale) + "px";
  screen.style.transform = `scale(${scale})`;
}
window.addEventListener("resize", fit);
function start() {
  clearTimeout(bootTimer); BOOKS.forEach((b, i) => b.pct = [41,12,63,5][i] || 0);
  st = fresh(); render(); refresh("full");
  bootTimer = setTimeout(() => { st.view = "chooser"; render(); refresh("full"); }, 1600);
}
$("restart").addEventListener("click", start);
setInterval(() => { if (!st.qc && (st.view === "home" || st.view === "library" || st.view === "reader")) {
  for (const el of screen.querySelectorAll(".status .mid")) el.textContent = clock(); } }, 20000);
fit(); start();
})();
