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
   if(!["/event","/summary"].includes(path))return reply({error:"Not found"},404);
   return new Response(null,{status:204,headers:{"Access-Control-Allow-Origin":ORIGIN,"Access-Control-Allow-Methods":path==="/event"?"POST, OPTIONS":"GET, OPTIONS","Access-Control-Allow-Headers":"Authorization, Content-Type","Access-Control-Max-Age":"600","Vary":"Origin"}});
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
 async scheduled(_event,env,ctx){ctx.waitUntil(env.DB.prepare("DELETE FROM events WHERE day < ?").bind(since(90)).run());}
};
