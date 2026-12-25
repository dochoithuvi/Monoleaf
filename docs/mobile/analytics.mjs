import { ANALYTICS_ORIGIN } from "../analytics/config.mjs?v=2";
export function validOrigin(value) {
  try { const u=new URL(value); return u.protocol==="https:" && u.origin===value ? value : ""; } catch { return ""; }
}
export function createReporter({origin,platform,send,uuid,delay=ms=>new Promise(resolve=>setTimeout(resolve,ms))}) {
  const endpoint=validOrigin(origin);
  return function report(event,version="none",mode="none",operation_id=null,source="none") {
    try {
      if(!endpoint)return;
      const payload={id:uuid(),event,platform,version,mode,operation_id,source};
      const post=(path,body)=>send(endpoint+path,{method:"POST",headers:{"Content-Type":"text/plain"},body:JSON.stringify(body),credentials:"omit",keepalive:true,cache:"no-store",referrerPolicy:"no-referrer",redirect:"error"});
      return (async()=>{
        for(let i=0;i<3;i++){
          try {
            const r=await post("/event-v2",payload);
            if(r.status===404){const {operation_id,source,...legacy}=payload;await post("/event",legacy);return;}
            if(r.ok||r.status<500&&r.status!==429)return;
          }catch{}
          if(i<2)await delay(500*(i+1));
        }
      })().catch(()=>{});
    }catch{}
  };
}
// Anonymous counts without a checkbox since 2026-12-25: same seven fields, no device or personal data.
const report=createReporter({origin:ANALYTICS_ORIGIN,platform:typeof document!=="undefined"?document.body.dataset.platform:"desktop",
  send:(url,options)=>fetch(url,options),uuid:()=>crypto.randomUUID()});
if(typeof document!=="undefined" && validOrigin(ANALYTICS_ORIGIN)) {
  const notice=document.getElementById("statsNotice");
  if(notice)notice.hidden=false;
  report("page_view");
}
export { report };
