import { ANALYTICS_ORIGIN } from "./config.mjs?v=2";
const $=s=>document.querySelector(s), fmt=n=>new Intl.NumberFormat("en").format(n);
const displayTag=tag=>{const m=/^v1\.0\.(\d+)-atelier-test$/.exec(tag);return m&&Number(m[1])>=21?"v1.0."+(Number(m[1])-19)+" Atelier ("+tag+")":tag;};
function node(tag,text,cls){const e=document.createElement(tag);e.textContent=text;if(cls)e.className=cls;return e;}
function metrics(el,items){el.replaceChildren(...items.map(([label,value])=>{const x=node("div","","metric");x.append(node("small",label),node("b",typeof value==="number"?fmt(value):value));return x;}));}
function row(el,values){const tr=document.createElement("tr");values.forEach((v,i)=>tr.append(node("td",typeof v==="number"?fmt(v):String(v),i?"num":"")));el.append(tr);}
async function github(){
 try{let releases=[];for(let p=1;p<=10;p++){const res=await fetch("https://api.github.com/repos/dochoithuvi/Monoleaf/releases?per_page=100&page="+p,{cache:"no-store",credentials:"omit"});if(!res.ok)throw Error("GitHub unavailable");const list=await res.json();if(!Array.isArray(list))throw Error("Invalid catalog");releases.push(...list.filter(x=>!x.draft&&x.published_at));if(list.length<100)break;}
 let totalFull=0,totalOta=0;$("#downloads").replaceChildren();for(const r of releases){let full=0,ota=0;for(const a of r.assets||[]){if(/^monoleaf-full-.*\.bin$/.test(a.name))full+=a.download_count||0;if(/^Monoleaf-ota-.*\.bin$/.test(a.name))ota+=a.download_count||0;}if((r.assets||[]).some(a=>/^(monoleaf-full-|Monoleaf-ota-).*\.bin$/.test(a.name))){row($("#downloads"),[displayTag(r.tag_name),full,ota]);totalFull+=full;totalOta+=ota;}}
 metrics($("#githubMetrics"),[["Full BIN asset requests",totalFull],["OTA asset requests",totalOta]]);$("#githubStatus").textContent="Public GitHub release counts · loaded "+new Date().toLocaleString();
 }catch{$("#githubStatus").textContent="GitHub data unavailable. Try reloading the page.";}
}
let controller=null, generation=0;
function lock(){generation++;controller?.abort();controller=null;$("#token").value="";$("#private").hidden=true;$("#metrics").replaceChildren();$("#chart").replaceChildren();$("#versions").replaceChildren();$("#breakdown").replaceChildren();$("#range").textContent="";$("#legacy").replaceChildren();$("#legacyRange").textContent="";$("#message").textContent="Locked.";}
function renderLegacy(data){
 const totals={page_view:0,download:0,attempt:0,verified:0,failed:0}, versions=new Map(),dates=new Map(), splits=new Map();
 for(const r of data.rows){if(!(r.event in totals)||!Number.isSafeInteger(r.count)||r.count<0)continue;totals[r.event]+=r.count;
  if(["attempt","verified","failed"].includes(r.event)){const v=versions.get(r.version)||{attempt:0,verified:0,failed:0};v[r.event]+=r.count;versions.set(r.version,v);}
  if(r.event==="verified"){dates.set(r.day,(dates.get(r.day)||0)+r.count);const k=r.platform+" / "+r.mode;splits.set(k,(splits.get(k)||0)+r.count);}
 }
 const terminal=totals.verified+totals.failed;
 metrics($("#metrics"),[["Opt-in page views",totals.page_view],["Verified downloads",totals.download],["Write attempts",totals.attempt],["Verified installs",totals.verified],["Failed writes",totals.failed],["Verified / reported outcomes",terminal?(100*totals.verified/terminal).toFixed(1)+"%":"—"]]);
 $("#range").textContent=data.from+" – "+data.through+" (UTC)";
 const chart=$("#chart");chart.replaceChildren();const max=Math.max(1,...dates.values());for(let i=0;i<data.days;i++){const d=new Date(Date.parse(data.from+"T00:00:00Z")+i*86400000).toISOString().slice(0,10),n=dates.get(d)||0;const b=node("div","","bar"),track=node("div","","track"),fill=node("div","","fill");fill.style.width=(100*n/max)+"%";track.append(fill);b.append(node("span",d),track,node("span",fmt(n)));chart.append(b);}
 const v=$("#versions");v.replaceChildren();for(const [tag,c] of [...versions].sort((a,b)=>b[1].verified-a[1].verified))row(v,[displayTag(tag),c.attempt,c.verified,c.failed,"—"]);if(!versions.size)row(v,["No reported installs",0,0,0,"—"]);
 metrics($("#breakdown"),[...splits]);if(!splits.size)$("#breakdown").textContent="No verified installs in this period.";
 $("#breakdown").className="grid";$("#private").hidden=false;
}
function renderV2(data){
 const totals={page_view:0,download:0,attempt:0,verified:0,failed:0},sources={cache:0,release:0},dates=new Map(),versions=new Map(),splits=new Map();
 for(const r of data.rows){if(!(r.event in totals)||!Number.isSafeInteger(r.count)||r.count<0)continue;totals[r.event]+=r.count;
 if(r.event==="download"&&r.source in sources)sources[r.source]+=r.count;
 if(r.event==="verified"){dates.set(r.day,(dates.get(r.day)||0)+r.count);const k=r.platform+" / "+r.mode;splits.set(k,(splits.get(k)||0)+r.count);}}
 let attempts=0,verified=0,failed=0;
 for(const c of data.cohorts){attempts+=c.attempts;verified+=c.verified;failed+=c.failed;const v=versions.get(c.version)||{attempts:0,verified:0,failed:0};for(const k of ["attempts","verified","failed"])v[k]+=c[k];versions.set(c.version,v);}
 const pending=attempts-verified-failed;
 metrics($("#metrics"),[["Opt-in page views",totals.page_view],["Verified auto downloads",totals.download],["From cache",sources.cache],["From release",sources.release],["Install attempts",attempts],["Verified attempts",verified],["Failed attempts",failed],["No reported outcome",pending],["Verified / reported outcomes",verified+failed?(100*verified/(verified+failed)).toFixed(1)+"%":"—"],["Verified / all attempts",attempts?(100*verified/attempts).toFixed(1)+"%":"—"]]);
 $("#range").textContent=data.from+" – "+data.through+" (Vietnam, UTC+7) · V2 attempts grouped by start date";
 const chart=$("#chart");chart.replaceChildren();const max=Math.max(1,...dates.values());for(let i=0;i<data.days;i++){const day=new Date(Date.parse(data.from+"T00:00:00Z")+i*86400000).toISOString().slice(0,10),n=dates.get(day)||0;const b=node("div","","bar"),track=node("div","","track"),fill=node("div","","fill");fill.style.width=(100*n/max)+"%";track.append(fill);b.append(node("span",day),track,node("span",fmt(n)));chart.append(b);}
 const v=$("#versions");v.replaceChildren();for(const [tag,c] of [...versions].sort((a,b)=>b[1].attempts-a[1].attempts))row(v,[displayTag(tag),c.attempts,c.verified,c.failed,c.attempts-c.verified-c.failed]);if(!versions.size)row(v,["No reported attempts",0,0,0,0]);
 metrics($("#breakdown"),[...splits]);if(!splits.size)$("#breakdown").textContent="No verified events in this period.";
 const old={page_view:0,download:0,attempt:0,verified:0,failed:0};for(const r of data.legacy.rows)if(r.event in old)old[r.event]+=r.count;
 $("#legacyRange").textContent=data.legacy.from+" – "+data.legacy.through+" (UTC) · Unlinked legacy events; not added to V2";
 metrics($("#legacy"),[["Page views",old.page_view],["Downloads",old.download],["Attempts",old.attempt],["Verified",old.verified],["Failed",old.failed]]);
 $("#private").hidden=false;
}
let origin="";try{const u=new URL(ANALYTICS_ORIGIN);if(u.protocol==="https:"&&u.origin===ANALYTICS_ORIGIN)origin=u.origin;}catch{}
if(origin){$("#setup").textContent="Enter your private admin token to view opt-in installer activity.";$("#login").hidden=false;}else{$("#setup").textContent="Not activated. The backend and opt-in reporting are ready, but a Cloudflare Worker URL must be configured. GitHub download counts are available below.";}
$("#lock").onclick=lock;
$("#login").onsubmit=async e=>{e.preventDefault();if(!origin)return;controller?.abort();const g=++generation;controller=new AbortController();const active=controller;$("#private").hidden=true;$("#message").textContent="Loading…";try{const options={headers:{Authorization:"Bearer "+$("#token").value},credentials:"omit",cache:"no-store",referrerPolicy:"no-referrer",redirect:"error",signal:active.signal};let res=await fetch(origin+"/summary-v2?days="+$("#period").value,options);if(res.status===404){if($("#period").value==="1")throw Error("Today requires the V2 backend. Select 7, 30 or 90 days.");res=await fetch(origin+"/summary?days="+$("#period").value,options);}if(g!==generation)return;if(!res.ok)throw Error(res.status===401?"Invalid admin token.":"Analytics service unavailable.");const data=await res.json();if(g!==generation)return;$("#legacy").replaceChildren();$("#legacyRange").textContent="";if(data.version===2){renderV2(data);$("#message").textContent="Updated.";}else{renderLegacy(data);$("#message").textContent="Legacy backend · V2 deployment not yet available.";}}catch(e){if(g===generation)$("#message").textContent=e.message;}};
github();
