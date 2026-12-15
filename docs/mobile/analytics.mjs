import { ANALYTICS_ORIGIN } from "../analytics/config.mjs?v=2";
export function validOrigin(value) {
  try { const u=new URL(value); return u.protocol==="https:" && u.origin===value ? value : ""; } catch { return ""; }
}
export function createReporter({origin,platform,consented,send,uuid}) {
  const endpoint=validOrigin(origin);
  return function report(event, version="none", mode="none") {
    try {
      if(!endpoint || !consented())return;
      const payload={id:uuid(),event,platform,version,mode};
      // Never await statistics; failure cannot affect the installer.
      Promise.resolve(send(endpoint+"/event",{method:"POST",headers:{"Content-Type":"text/plain"},body:JSON.stringify(payload),credentials:"omit",keepalive:true,cache:"no-store",referrerPolicy:"no-referrer"})).catch(()=>{});
    }catch{}
  };
}
const consent=document.getElementById("shareStats");
const report=createReporter({origin:ANALYTICS_ORIGIN,platform:document.body.dataset.platform,
  consented:()=>!!consent?.checked,send:(url,options)=>fetch(url,options),uuid:()=>crypto.randomUUID()});
if(consent && validOrigin(ANALYTICS_ORIGIN)) {
  document.getElementById("analyticsConsent").hidden=false;
  let viewed=false;
  consent.addEventListener("change",()=>{if(consent.checked&&!viewed){viewed=true;report("page_view");}});
}
export { report };
