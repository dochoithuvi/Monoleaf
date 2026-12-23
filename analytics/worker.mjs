const ORIGIN="https://dochoithuvi.github.io";
const events=new Set(["page_view","download","attempt","verified","failed"]);
const platforms=new Set(["desktop","mobile"]);
const modes=new Set(["keep","full","clean"]);
const uuid=/^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/i;
const tag=/^v[0-9]+\.[0-9]+\.[0-9]+(?:[-.][a-zA-Z0-9.-]{1,48})?$/;
export function validEvent(p){
 if(!p || typeof p!=="object" || Array.isArray(p) || Object.keys(p).sort().join(",")!=="event,id,mode,platform,version")return false;
 if(typeof p.id!=="string"||!uuid.test(p.id)||!events.has(p.event)||!platforms.has(p.platform)||typeof p.version!=="string"||p.version.length>64)return false;
 if(p.event==="page_view")return p.version==="none"&&p.mode==="none";
 if(p.event==="download")return tag.test(p.version)&&p.mode==="none";
 return (p.version==="unlisted"||tag.test(p.version))&&modes.has(p.mode);
}
export function validEventV2(p){
 if(!p||typeof p!=="object"||Array.isArray(p)||Object.keys(p).sort().join(",")!=="event,id,mode,operation_id,platform,source,version")return false;
 const {operation_id,source,...legacy}=p;
 if(!validEvent(legacy))return false;
 if(p.event==="download")return operation_id===null&&["cache","release"].includes(source);
 if(p.event==="page_view")return operation_id===null&&source==="none";
 return typeof operation_id==="string"&&uuid.test(operation_id)&&source==="none";
}
export const localDay=(now=Date.now(),offset=0)=>new Date(now+7*3600000-offset*86400000).toISOString().slice(0,10);
function reply(body,status=200,extra={}){
 return new Response(JSON.stringify(body),{status,headers:{"Content-Type":"application/json","Cache-Control":"no-store","X-Content-Type-Options":"nosniff","Access-Control-Allow-Origin":ORIGIN,"Vary":"Origin",...extra}});
}
async function limitedJSON(req){
 const reader=req.body?.getReader();if(!reader)throw Error("empty");
 let bytes=0,text="",decoder=new TextDecoder();
 try{while(true){const {done,value}=await reader.read();if(done)break;bytes+=value.length;if(bytes>1024){await reader.cancel();throw Error("too large");}text+=decoder.decode(value,{stream:true});}text+=decoder.decode();return JSON.parse(text);}
 finally{reader.releaseLock();}
}
async function authorized(req,secret){
 const header=req.headers.get("Authorization")||"";
 if(typeof secret!=="string"||secret.length<32||header.length>512||!header.startsWith("Bearer "))return false;
 const enc=new TextEncoder();
 const a=new Uint8Array(await crypto.subtle.digest("SHA-256",enc.encode(header.slice(7))));
 const b=new Uint8Array(await crypto.subtle.digest("SHA-256",enc.encode(secret)));
 let diff=0;for(let i=0;i<a.length;i++)diff|=a[i]^b[i];return diff===0;
}
const today=()=>new Date().toISOString().slice(0,10);
const since=n=>new Date(Date.now()-(n-1)*86400000).toISOString().slice(0,10);
export default {
 async fetch(req,env){
  const path=new URL(req.url).pathname;
  if(req.headers.get("Origin")!==ORIGIN)return reply({error:"Forbidden origin"},403);
  if(req.method==="OPTIONS"){
   if(!["/event","/event-v2","/summary","/summary-v2"].includes(path))return reply({error:"Not found"},404);
   return new Response(null,{status:204,headers:{"Access-Control-Allow-Origin":ORIGIN,"Access-Control-Allow-Methods":path.startsWith("/event")?"POST, OPTIONS":"GET, OPTIONS","Access-Control-Allow-Headers":"Authorization, Content-Type","Access-Control-Max-Age":"600","Vary":"Origin"}});
  }
  try{
   if(path==="/event"&&req.method==="POST"){
    let p;try{p=await limitedJSON(req);}catch{return reply({error:"Invalid payload"},400);}
    if(!validEvent(p))return reply({error:"Invalid event"},400);
    // Aggregate data only. No IP, user agent, identifiers shared across events or request logs.
    // Bound storage to 5000 accepted events per UTC day; duplicates are ignored.
    const result=await env.DB.prepare("INSERT OR IGNORE INTO events (id,day,event,platform,version,mode) SELECT ?,?,?,?,?,? WHERE (SELECT COUNT(*) FROM events WHERE day=?) < 5000").bind(p.id,today(),p.event,p.platform,p.version,p.mode,today()).run();
    return reply({accepted:result.meta.changes===1});
   }
   if(path==="/event-v2"&&req.method==="POST"){
    let p;try{p=await limitedJSON(req);}catch{return reply({error:"Invalid payload"},400);}
    if(!validEventV2(p))return reply({error:"Invalid event"},400);
    const day=localDay();
    const result=await env.DB.prepare("INSERT OR IGNORE INTO events_v2 (id,day,event,platform,version,mode,operation_id,source) SELECT ?,?,?,?,?,?,?,? WHERE (SELECT COUNT(*) FROM events_v2 WHERE day=?) < 5000").bind(p.id,day,p.event,p.platform,p.version,p.mode,p.operation_id,p.source,day).run();
    return reply({accepted:result.meta.changes===1});
   }
   if(path==="/summary-v2"&&req.method==="GET"){
    if(!await authorized(req,env.ADMIN_TOKEN))return reply({error:"Unauthorized"},401);
    const days=Number(new URL(req.url).searchParams.get("days")||30);
    if(![1,7,30,90].includes(days))return reply({error:"Invalid period"},400);
    const now=Date.now(),from=localDay(now,days-1),through=localDay(now);
    const q=await env.DB.prepare("SELECT day,event,platform,version,mode,source,COUNT(*) AS count FROM events_v2 WHERE day BETWEEN ? AND ? GROUP BY day,event,platform,version,mode,source ORDER BY day").bind(from,through).all();
    const c=await env.DB.prepare("SELECT a.day,a.platform,a.version,a.mode,COUNT(*) AS attempts,SUM(CASE WHEN b.event='verified' THEN 1 ELSE 0 END) AS verified,SUM(CASE WHEN b.event='failed' THEN 1 ELSE 0 END) AS failed FROM events_v2 a LEFT JOIN events_v2 b ON b.operation_id=a.operation_id AND b.event IN ('verified','failed') AND b.platform=a.platform AND b.version=a.version AND b.mode=a.mode AND b.day<=? WHERE a.event='attempt' AND a.day BETWEEN ? AND ? GROUP BY a.day,a.platform,a.version,a.mode ORDER BY a.day").bind(through,from,through).all();
    const legacyFrom=since(days),legacyThrough=today();
    const old=await env.DB.prepare("SELECT day,event,platform,version,mode,COUNT(*) AS count FROM events WHERE day BETWEEN ? AND ? GROUP BY day,event,platform,version,mode ORDER BY day").bind(legacyFrom,legacyThrough).all();
    return reply({version:2,days,from,through,timezone:"Asia/Ho_Chi_Minh",rows:q.results,cohorts:c.results,legacy:{from:legacyFrom,through:legacyThrough,rows:old.results}});
   }
   if(path==="/summary"&&req.method==="GET"){
    if(!await authorized(req,env.ADMIN_TOKEN))return reply({error:"Unauthorized"},401);
    const days=Number(new URL(req.url).searchParams.get("days")||30);
    if(![7,30,90].includes(days))return reply({error:"Invalid period"},400);
    const q=await env.DB.prepare("SELECT day,event,platform,version,mode,COUNT(*) AS count FROM events WHERE day>=? GROUP BY day,event,platform,version,mode ORDER BY day").bind(since(days)).all();
    return reply({days,from:since(days),through:today(),rows:q.results});
   }
   return reply({error:"Not found"},404);
  }catch{return reply({error:"Analytics unavailable"},503);}
 },
 async scheduled(_event,env,ctx){ctx.waitUntil(Promise.all([env.DB.prepare("DELETE FROM events WHERE day < ?").bind(since(90)).run(),env.DB.prepare("DELETE FROM events_v2 WHERE day < ?").bind(localDay(Date.now(),89)).run()]));}
};
