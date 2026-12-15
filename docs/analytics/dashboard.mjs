import { ANALYTICS_ORIGIN } from "./config.mjs?v=2";
const $=s=>document.querySelector(s), fmt=n=>new Intl.NumberFormat("en").format(n);
function node(tag,text,cls){const e=document.createElement(tag);e.textContent=text;if(cls)e.className=cls;return e;}
function metrics(el,items){el.replaceChildren(...items.map(([label,value])=>{const x=node("div","","metric");x.append(node("small",label),node("b",typeof value==="number"?fmt(value):value));return x;}));}
function row(el,values){const tr=document.createElement("tr");values.forEach((v,i)=>tr.append(node("td",typeof v==="number"?fmt(v):String(v),i?"num":"")));el.append(tr);}
async function github(){
 try{let releases=[];for(let p=1;p<=10;p++){const res=await fetch("https://api.github.com/repos/dochoithuvi/Monoleaf/releases?per_page=100&page="+p,{cache:"no-store",credentials:"omit"});if(!res.ok)throw Error("GitHub unavailable");const list=await res.json();if(!Array.isArray(list))throw Error("Invalid catalog");releases.push(...list.filter(x=>!x.draft&&x.published_at));if(list.length<100)break;}
 let totalFull=0,totalOta=0;$("#downloads").replaceChildren();for(const r of releases){let full=0,ota=0;for(const a of r.assets||[]){if(/^monoleaf-full-.*\.bin$/.test(a.name))full+=a.download_count||0;if(/^Monoleaf-ota-.*\.bin$/.test(a.name))ota+=a.download_count||0;}if((r.assets||[]).some(a=>/^(monoleaf-full-|Monoleaf-ota-).*\.bin$/.test(a.name))){row($("#downloads"),[r.tag_name,full,ota]);totalFull+=full;totalOta+=ota;}}
 metrics($("#githubMetrics"),[["Full BIN",totalFull],["OTA",totalOta]]);$("#githubStatus").textContent="Public GitHub release counts · loaded "+new Date().toLocaleString();
 }catch{$("#githubStatus").textContent="GitHub data unavailable. Try reloading the page.";}
}
let controller=null, generation=0;
function lock(){generation++;controller?.abort();controller=null;$("#token").value="";$("#private").hidden=true;$("#metrics").replaceChildren();$("#chart").replaceChildren();$("#versions").replaceChildren();$("#breakdown").replaceChildren();$("#range").textContent="";$("#message").textContent="Locked.";}
function render(data){
 const totals={page_view:0,download:0,attempt:0,verified:0,failed:0}, versions=new Map(),dates=new Map(), splits=new Map();
 for(const r of data.rows){if(!(r.event in totals)||!Number.isSafeInteger(r.count)||r.count<0)continue;totals[r.event]+=r.count;
  if(["attempt","verified","failed"].includes(r.event)){const v=versions.get(r.version)||{attempt:0,verified:0,failed:0};v[r.event]+=r.count;versions.set(r.version,v);}
  if(r.event==="verified"){dates.set(r.day,(dates.get(r.day)||0)+r.count);const k=r.platform+" / "+r.mode;splits.set(k,(splits.get(k)||0)+r.count);}
 }
 const terminal=totals.verified+totals.failed;
 metrics($("#metrics"),[["Opt-in page views",totals.page_view],["Verified downloads",totals.download],["Write attempts",totals.attempt],["Verified installs",totals.verified],["Failed writes",totals.failed],["Verified / reported outcomes",terminal?(100*totals.verified/terminal).toFixed(1)+"%":"—"]]);
 $("#range").textContent=data.from+" – "+data.through+" (UTC)";
 const chart=$("#chart");chart.replaceChildren();const max=Math.max(1,...dates.values());for(let i=0;i<data.days;i++){const d=new Date(Date.parse(data.from+"T00:00:00Z")+i*86400000).toISOString().slice(0,10),n=dates.get(d)||0;const b=node("div","","bar"),track=node("div","","track"),fill=node("div","","fill");fill.style.width=(100*n/max)+"%";track.append(fill);b.append(node("span",d),track,node("span",fmt(n)));chart.append(b);}
 const v=$("#versions");v.replaceChildren();for(const [tag,c] of [...versions].sort((a,b)=>b[1].verified-a[1].verified))row(v,[tag,c.attempt,c.verified,c.failed]);if(!versions.size)row(v,["No reported installs",0,0,0]);
 metrics($("#breakdown"),[...splits]);if(!splits.size)$("#breakdown").textContent="No verified installs in this period.";
 $("#breakdown").className="grid";$("#private").hidden=false;
}
let origin="";try{const u=new URL(ANALYTICS_ORIGIN);if(u.protocol==="https:"&&u.origin===ANALYTICS_ORIGIN)origin=u.origin;}catch{}
if(origin){$("#setup").textContent="Enter your private admin token to view opt-in installer activity.";$("#login").hidden=false;}else{$("#setup").textContent="Not activated. The backend and opt-in reporting are ready, but a Cloudflare Worker URL must be configured. GitHub download counts are available below.";}
$("#lock").onclick=lock;
$("#login").onsubmit=async e=>{e.preventDefault();if(!origin)return;controller?.abort();const g=++generation;controller=new AbortController();const active=controller;$("#private").hidden=true;$("#message").textContent="Loading…";try{const res=await fetch(origin+"/summary?days="+$("#period").value,{headers:{Authorization:"Bearer "+$("#token").value},credentials:"omit",cache:"no-store",referrerPolicy:"no-referrer",signal:active.signal});if(g!==generation)return;if(!res.ok)throw Error(res.status===401?"Invalid admin token.":"Analytics service unavailable.");const data=await res.json();if(g!==generation)return;render(data);$("#message").textContent="Updated.";}catch(e){if(g===generation)$("#message").textContent=e.message;}};
github();
