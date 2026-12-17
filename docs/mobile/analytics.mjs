import { ANALYTICS_ORIGIN } from "../analytics/config.mjs?v=2";
export function validOrigin(value) {
  try { const u=new URL(value); return u.protocol==="https:" && u.origin===value ? value : ""; } catch { return ""; }
}
export function createReporter({origin,platform,consented,send,uuid,delay=ms=>new Promise(resolve=>setTimeout(resolve,ms))}) {
  const endpoint=validOrigin(origin);
  return function report(event,version="none",mode="none",operation_id=null,source="none") {
    try {
      if(!endpoint || !consented())return;
      const payload={id:uuid(),event,platform,version,mode,operation_id,source};
      const post=(path,body)=>send(endpoint+path,{method:"POST",headers:{"Content-Type":"text/plain"},body:JSON.stringify(body),credentials:"omit",keepalive:true,cache:"no-store",referrerPolicy:"no-referrer",redirect:"error"});
      return (async()=>{
        for(let i=0;i<3;i++){
          if(!consented())return;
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
const consent=typeof document!=="undefined"?document.getElementById("shareStats"):null;
const report=createReporter({origin:ANALYTICS_ORIGIN,platform:typeof document!=="undefined"?document.body.dataset.platform:"desktop",
  consented:()=>!!consent?.checked,send:(url,options)=>fetch(url,options),uuid:()=>crypto.randomUUID()});
if(consent && validOrigin(ANALYTICS_ORIGIN)) {
  document.getElementById("analyticsConsent").hidden=false;
  let viewed=false;
  consent.addEventListener("change",()=>{if(consent.checked&&!viewed){viewed=true;report("page_view");}});
}
export { report };
