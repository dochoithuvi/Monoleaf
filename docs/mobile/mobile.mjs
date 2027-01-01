import { ESPLoader,Transport } from "../vendor/esptool-js-0.7.1.bundle.js";
import { releaseCatalog,sha256,verifyFull,makePlan,checkDevice,writeVerified,BACKUP_BYTES,checkSnapshotDevice,validateSnapshot,restoreSnapshot } from "./core.mjs?v=2.7.3";
import { readSnapshot,RECEIVE_BUFFER } from "./flash-read.mjs?v=2.7.3";
import { FALLBACK } from "./catalog.mjs?v=2.6.0";
// esptool-js 0.7.1's hard reset only releases RTS and never asserts it, so the
// ESP32-S31 (USB Serial/JTAG) stays in the bootloader. Do the full sequence:
// DTR released (normal boot, not download mode), RTS pulse = chip reset.
async function restartReader(loader){
  const t=loader.transport,pause=ms=>new Promise(r=>setTimeout(r,ms));
  log("Restarting: DTR=0, RTS pulse");
  const pulse=(async()=>{
    await t.setDTR(false);
    await t.setRTS(true);await pause(250);
    // The reader may drop off USB as soon as it resets; that is success.
    try{await t.setRTS(false);}catch(e){log("Port closed by reset");}
    await pause(250);
  })();
  await Promise.race([pulse,pause(5000).then(()=>{throw Error("Reset signal timed out");})]);
}
import { problem,missing,READER_USB } from "./guide.mjs?v=2.7.3";
import { EspUsbCdcPort } from "./webusb-cdc.mjs?v=2.7.3";
import { report } from "./analytics.mjs?v=4";
// One version number from Monoleaf 1.1.0: tag vX.Y.Z (1.1.0 alone is tagged
// v1.1.0-atelier-test so 1.0.x devices can update). Legacy test builds
// v1.0.21+-atelier-test were published as public 1.0.2+; tags, URLs, hashes
// and verification stay untouched.
const displayTag=tag=>{
  const legacy=/^v1\.0\.(\d+)-atelier-test$/.exec(tag);
  if(legacy)return Number(legacy[1])>=21?"1.0."+(Number(legacy[1])-19)+" Atelier":tag;
  const m=/^v(\d+\.\d+\.\d+)(?:-atelier-test)?$/.exec(tag);
  return m?m[1]:tag;
};
const VERSION="2.7.3";
const $=s=>document.querySelector(s);
let firmware=null,snapshot=null,backupUrl=null,busy=false,catalog=FALLBACK.slice(),catalogLoading=false;
const native=window.isSecureContext && typeof navigator.serial?.requestPort==="function";
const webusb=window.isSecureContext && typeof navigator.usb?.requestDevice==="function";
const mac=/Mac/.test(navigator.userAgentData?.platform||navigator.platform||"")&&!(navigator.maxTouchPoints>1);
const log=s=>{const el=$("#log");el.textContent+=String(s)+"\n";el.scrollTop=el.scrollHeight;};
const status=s=>$("#status").textContent=s;
const mode=()=>document.querySelector("input[name=mode]:checked").value;
const channel=()=>document.querySelector("input[name=transport]:checked").value;
const available=()=>channel()==="webusb"?webusb:native;
const cleanApproved=()=>mode()!=="clean"||$("#cleanConfirm").checked;
function refresh(){
  for(const id of ["auto","pick","confirm","file","reload","unofficial","cleanConfirm"])$("#"+id).disabled=busy;
  document.querySelectorAll("input[name=mode],input[name=transport],#manualBoot").forEach(el=>el.disabled=busy);
  const keep=document.querySelector('input[name=mode][value=keep]');
  keep.disabled=busy||!firmware?.keep;
  $("#auto").disabled=busy||catalogLoading||!catalog.length;
  $("#releases").disabled=busy||catalogLoading||!catalog.length;
  $("#catalogStatus").setAttribute("aria-busy",String(catalogLoading));
  $("#reload").disabled=busy||catalogLoading;
  $("#probe").disabled=busy||!available();
  $("#serialScan").disabled=busy||!native;
  $("#usbScan").disabled=busy||!webusb;
  $("#cleanWarning").hidden=mode()!=="clean";
  $("#install").textContent=mode()==="clean"?"Erase all flash & install monoleaf.":"Install monoleaf.";
  $("#install").disabled=busy||!available()||!firmware||!$("#confirm").checked||!cleanApproved()||(!firmware.release&&!$("#unofficial").checked);
  // Why the button cannot be pressed yet: nothing on the page said so before.
  $("#need").textContent=busy?"":missing({usb:available(),firmware:!!firmware,release:!!firmware?.release,unofficial:$("#unofficial").checked,confirm:$("#confirm").checked,clean:cleanApproved()});
  $("#backup").disabled=busy||!available();
  $("#restorePick").disabled=busy;
  $("#restoreFile").disabled=busy;
  $("#restoreConfirm").disabled=busy||!snapshot;
  $("#restore").disabled=busy||!available()||!snapshot||!$("#restoreConfirm").checked;
  $("#backupDownload").hidden=!backupUrl;
}
function compat(){
  $("#compat").textContent=!native&&!webusb?"USB connection is not supported in this browser. Use desktop Chrome / Edge or Android Chrome with OTG.": "Connection: "+(channel()==="webusb"?"WebUSB CDC":"Web Serial")+". Change this under advanced connection.";
}
// Offer the five newest published verified Full BINs; the newest is the default.
// The full fetched history still verifies a manually chosen file.
const PICKABLE=5;
let pickTag=null;
const pickable=()=>catalog.slice(0,PICKABLE);
const selected=()=>pickable().find(r=>r.tag===pickTag)||catalog[0];
const releaseDate=r=>{try{return new Date(r.published).toLocaleDateString(undefined,{day:"numeric",month:"short",year:"numeric"});}catch{return "";}};
function invalidate(){
  firmware=null;$("#confirm").checked=false;$("#unofficial").checked=false;$("#cleanConfirm").checked=false;
  document.querySelector('input[name=mode][value=full]').checked=true;
  $("#unknown").hidden=true;$("#fileStatus").textContent="No firmware selected.";refresh();
}
function renderCatalog(){
  const r=selected(),latest=catalog[0];
  $("#latestInfo").textContent=latest?displayTag(latest.tag)+" · "+releaseDate(latest):"none";
  const sel=$("#releases");sel.replaceChildren();
  if(!r){sel.append(new Option("No verified release available",""));}
  for(const [i,x] of pickable().entries())
    sel.append(new Option(displayTag(x.tag)+" · "+releaseDate(x)+(i===0?" · Latest":"")+(x.prerelease?" · Test release":""),x.tag,false,x===r));
  $("#download").href=selected()?.url||"https://github.com/dochoithuvi/Monoleaf/releases";
  refresh();
}
// Browsers can only read GitHub release assets through CORS-enabled hosts.
// github.com release downloads redirect to a host without CORS, so the page
// reads the hash-named copy on the mobile-firmware-cache branch instead.
const CACHE_REPO="dochoithuvi/Monoleaf",CACHE_BRANCH="mobile-firmware-cache";
const mirrorUrls=(r,bust="")=>[
  "https://raw.githubusercontent.com/"+CACHE_REPO+"/"+CACHE_BRANCH+"/"+r.sha256+".bin"+bust,
];
let mirrorReady=null; // null = unknown, true/false = checked for catalog[0]
async function checkMirror(r){
  try{
    const res=await fetch(mirrorUrls(r,"?probe="+Date.now())[0],{method:"HEAD",cache:"no-store",credentials:"omit"});
    return res.ok;
  }catch(e){return null;}
}
const ageMinutes=r=>r?.published?(Date.now()-Date.parse(r.published))/60000:Infinity;
// Stream with progress; abort only when no bytes arrive for `stallMs`, so
// a slow mobile connection can still finish a 16 MB image.
async function progressFetch(url,expectedSize,onProgress,stallMs=45000){
  const controller=new AbortController();
  let timer=setTimeout(()=>controller.abort(),stallMs);
  const kick=()=>{clearTimeout(timer);timer=setTimeout(()=>controller.abort(),stallMs);};
  try{
    const r=await fetch(url,{signal:controller.signal,cache:"no-store",credentials:"omit"});
    if(!r.ok)throw Error("HTTP "+r.status);
    if(!r.body){kick();return new Uint8Array(await r.arrayBuffer());}
    const out=new Uint8Array(expectedSize);let got=0;
    const reader=r.body.getReader();
    for(;;){
      const {done,value}=await reader.read();
      if(done)break;
      kick();
      if(got+value.length>out.length)throw Error("File larger than expected");
      out.set(value,got);got+=value.length;onProgress?.(got/expectedSize);
    }
    if(got!==expectedSize)throw Error("Incomplete download ("+got+" of "+expectedSize+" bytes)");
    return out;
  }catch(e){
    if(e.name==="AbortError")throw Error("Connection stalled");
    throw e;
  }finally{clearTimeout(timer);}
}
async function timedFetch(url,ms=120000){
  const controller=new AbortController(),timer=setTimeout(()=>controller.abort(),ms);
  try{
    const r=await fetch(url,{signal:controller.signal,cache:"no-store",credentials:"omit"});
    if(!r.ok)throw Error("HTTP "+r.status);
    return await r.arrayBuffer();
  }finally{clearTimeout(timer);}
}
async function updateCatalog(){
  if(busy||catalogLoading)return;
  catalogLoading=true;refresh();
  try{
    let found=[];
    // 1) Catalog mirrored next to the images (no GitHub API rate limit for shared IPs).
    try{
      const r=JSON.parse(new TextDecoder().decode(await timedFetch("https://raw.githubusercontent.com/"+CACHE_REPO+"/"+CACHE_BRANCH+"/catalog.json?t="+Math.floor(Date.now()/60000),15000)));
      if(Array.isArray(r))found=releaseCatalog(r);
    }catch(_){}
    // 2) GitHub API (60 requests/hour per IP); it also sees a release published moments ago.
    try{
      const list=[];
      for(let page=1;page<=10;page++){
        const r=JSON.parse(new TextDecoder().decode(await timedFetch("https://api.github.com/repos/dochoithuvi/Monoleaf/releases?per_page=100&page="+page,15000)));
        if(!Array.isArray(r))throw Error("Invalid release catalog");
        list.push(...r);if(r.length<100)break;
      }
      const live=releaseCatalog(list);
      if(live.length&&(!found.length||live[0].published>=found[0].published))found=live;
    }catch(e){if(!found.length)throw e;}
    if(!found.length)throw Error("No Full BIN with SHA-256 found.");
    if(busy||firmware){$("#catalogStatus").textContent="Keeping the selected version. Refresh to load the latest catalog.";return;} // never switch selected firmware during a user operation
    catalog=found;if(!pickable().some(r=>r.tag===pickTag))pickTag=null;renderCatalog();
    $("#catalogStatus").textContent="Latest verified release from GitHub";
    mirrorReady=await checkMirror(selected());
    if(mirrorReady===false&&!busy&&!firmware)$("#catalogStatus").textContent=displayTag(selected().tag)+" was just published. Automatic download will be ready in a few minutes (refresh then), or use Download Full BIN below.";
  }catch(e){$("#catalogStatus").textContent="Release list unavailable (network or GitHub limit). Showing the last known verified release; tap Refresh to try again.";}
  finally{catalogLoading=false;refresh();}
}
async function accept(data,expected=null){
  $("#fileStatus").textContent="Verifying firmware…";
  if(!expected){
    const hash=await sha256(data);
    expected=catalog.find(r=>r.sha256===hash&&r.size===data.length)||null;
  }
  firmware=await verifyFull(data,expected);
  // An older release may not read settings saved by a newer one: Full install only.
  const older=!!(firmware.release&&catalog[0]&&firmware.release.tag!==catalog[0].tag&&firmware.release.published<catalog[0].published);
  if(older)firmware.keep=false;
  $("#unknown").hidden=!!firmware.release;
  document.querySelector('input[name=mode][value='+(firmware.keep?"keep":"full")+']').checked=true;
  $("#fileStatus").textContent=(firmware.release?displayTag(firmware.release.tag)+" · SHA-256 release PASS":"Unlisted file · structure verified, source unverified")+(firmware.keep?" · Keep settings available":older?" · Older than "+displayTag(catalog[0].tag)+": Full install only":" · Full install only");
  log("SHA-256: "+firmware.hash);
}
async function load(fn,expected=null){
  if(busy)return;invalidate();busy=true;refresh();
  try{const result=await fn();await accept(expected?result.data:result,expected);if(expected)report("download",expected.tag,"none",null,result.source);}
  catch(e){firmware=null;$("#fileStatus").textContent=String(e.message||e);log(e.message||e);}
  finally{busy=false;refresh();}
}
$("#reload").onclick=()=>{invalidate();updateCatalog();};
$("#releases").onchange=async e=>{
  if(busy)return;
  pickTag=e.target.value||null;invalidate();renderCatalog();
  const r=selected();mirrorReady=null;
  $("#catalogStatus").textContent=r===catalog[0]?"Latest verified release from GitHub":"Older release selected: "+displayTag(r.tag)+". Newer: "+displayTag(catalog[0].tag)+". Older releases install with Full install only (Keep settings is off).";
  mirrorReady=await checkMirror(r);
};
function openManual(){
  const d=$("#pick")?.closest("details");if(d)d.open=true;
}
$("#auto").onclick=()=>{
  const r=selected();if(!r)return;
  load(async()=>{
    const label=displayTag(r.tag);
    $("#fileStatus").textContent="Downloading "+label+"…";
    const errors=[];
    // Second raw URL bypasses a CDN copy of an earlier "not found".
    const urls=[...mirrorUrls(r),mirrorUrls(r,"?t="+Date.now())[0]];
    for(const url of urls){
      try{
        const data=await progressFetch(url,r.size,f=>{$("#fileStatus").textContent="Downloading "+label+"… "+Math.floor(f*100)+"%";});
        $("#fileStatus").textContent="Checking SHA-256…";
        if(await sha256(data)!==r.sha256)throw Error("Download checksum mismatch");
        return {data,source:"cache"};
      }catch(e){errors.push(e.message);log("Download "+url.split("?")[0]+": "+e.message);}
    }
    openManual();
    if(errors.every(m=>/HTTP 404/.test(m))||(mirrorReady===false&&ageMinutes(r)<180))
      throw Error(label+" was published "+(ageMinutes(r)<120?Math.max(1,Math.round(ageMinutes(r)))+" min ago":"recently")+" and is still being copied to the download server. Try again in a few minutes, or tap Download Full BIN below, then Choose .bin file.");
    throw Error("Could not download "+label+" (network blocked or interrupted). Check the connection and try again, or tap Download Full BIN below, then Choose .bin file.");
  },r);
};
$("#pick").onclick=()=>$("#file").click();
$("#file").onchange=e=>{const f=e.target.files[0];if(f)load(async()=>{
  if(f.size<0x80000||f.size>0x1000000)throw Error("Select a Full BIN, not a ZIP or standalone app.");
  return new Uint8Array(await f.arrayBuffer());
});e.target.value="";};
$("#unofficial").onchange=refresh;
renderCatalog();updateCatalog();
$("#confirm").onchange=refresh;
$("#cleanConfirm").onchange=refresh;
document.querySelectorAll("input[name=mode]").forEach(el=>el.onchange=()=>{$("#confirm").checked=false;$("#cleanConfirm").checked=false;refresh();});
function hex(v){return Number.isInteger(v)?"0x"+v.toString(16).padStart(4,"0"):"unavailable";}
async function scan(kind){
  if(busy||(kind==="serial"?!native:!webusb))return;
  busy=true;refresh();$("#log").textContent="";
  try{
    log("monoleaf. Installer "+VERSION+" | "+navigator.userAgent);
    log("Secure context: "+window.isSecureContext+"; Serial: "+native+"; WebUSB: "+webusb);
    if(kind==="serial"){
      status("Select a serial port…");
      const port=await navigator.serial.requestPort();
      const info=port.getInfo();
      log("Serial VID="+hex(info.usbVendorId)+" PID="+hex(info.usbProductId));
      status("Serial port detected; not opened, no flash written.");
    }else{
      status("Select a USB device…");
      const dev=await navigator.usb.requestDevice({filters:[]});
      log("WebUSB VID="+hex(dev.vendorId)+" PID="+hex(dev.productId));
      log("Name: "+(dev.productName||"(unavailable)")+"; manufacturer: "+(dev.manufacturerName||"(unavailable)"));
      for(const conf of dev.configurations||[])for(const iface of conf.interfaces||[])for(const alt of iface.alternates||[]){
        log("Interface "+iface.interfaceNumber+" class="+hex(alt.interfaceClass)+" subclass="+hex(alt.interfaceSubclass)+" protocol="+hex(alt.interfaceProtocol));
        if(alt.interfaceClass===8)log("Mass storage: file transfer mode, not flashing mode.");
        if(alt.interfaceClass===2||alt.interfaceClass===10)log("CDC communication/data interface.");
      }
      status("WebUSB device detected. No interface opened or claimed; no flash written.");
    }
  }catch(e){log((e.name||"Error")+": "+(e.message||e));status("Could not select device "+kind+". Check OTG, BOOT and the device list; Chrome may not support this connection.");}
  finally{busy=false;refresh();}
}
$("#serialScan").onclick=()=>scan("serial");
$("#usbScan").onclick=()=>scan("usb");
document.querySelectorAll("input[name=transport]").forEach(el=>el.onchange=()=>{compat();refresh();});
// Closing waits for a write that never ends when the reader is gone; do not wait with it.
const closing=p=>Promise.race([p,new Promise((_,no)=>setTimeout(()=>no(Error("The port does not close")),5000))]);
async function run(action){
  const probe=action==="probe", backup=action==="backup", restore=action==="restore";
  const snapshotMode=backup||restore;
  if(busy||!available()||
    (action==="install"&&(!firmware||!$("#confirm").checked||!cleanApproved()||(!firmware.release&&!$("#unofficial").checked)))||
    (restore&&(!snapshot||!$("#restoreConfirm").checked)))return;
  const opStatus=s=>snapshotMode?$("#snapshotStatus").textContent=s:status(s);
  const progress=$(snapshotMode?"#snapshotProgress":"#progress");
  busy=true;refresh();progress.value=0;$("#log").textContent="";$("#help").hidden=true;
  if(snapshotMode){
    $("#confirm").checked=false;$("#cleanConfirm").checked=false;
    if(backup){$("#restoreConfirm").checked=false;}
  }
  let transport=null,loader=null,wake=null,usbPort=null,verified=false,wrote=false;
  const selectedMode=mode();
  if(selectedMode==="keep"&&firmware&&!firmware.keep){busy=false;refresh();opStatus("Keep settings is not available for this firmware. Choose Full install.");return;}
  const releaseTag=firmware?.release?.tag||"unlisted";
  let operationId=null;
  let attempted=false;
  try{
    opStatus("Select a USB port…");
    // Request from the original user click, before any asynchronous preflight.
    const useUsb=channel()==="webusb";
    log("monoleaf. Installer "+VERSION+" | "+navigator.userAgent);
    log("Transport: "+channel()+"; manual BOOT: "+$("#manualBoot").checked);
    let port,device;
    if(useUsb){
      device=await navigator.usb.requestDevice({filters:[{vendorId:READER_USB,productId:0x1001}]});
      usbPort=new EspUsbCdcPort(device,log);port=usbPort;
    }else port=await navigator.serial.requestPort({filters:[{usbVendorId:READER_USB}]}); // else a Mac lists Bluetooth ports too
    const info=port.getInfo();log("VID="+hex(info.usbVendorId)+" PID="+hex(info.usbProductId));
    if(navigator.wakeLock)try{wake=await navigator.wakeLock.request("screen");}catch(e){log("Could not acquire wake lock; keep the screen awake.");}
    const terminal={clean(){},writeLine:log,write:s=>log(s)};
    const connect=async()=>{
      transport=new Transport(port,false);
      // The library notes read errors of the port only for itself; they tell why a read failed.
      const trace=transport.trace.bind(transport);
      transport.trace=s=>{if(/serial port error/i.test(s))log(s);trace(s);};
      // Room for a whole packet while the page is busy. Only for a backup: nothing else reads much.
      loader=new ESPLoader({transport,baudrate:115200,romBaudrate:115200,terminal,...(backup?{serialOptions:{bufferSize:RECEIVE_BUFFER}}:{})});
      const desc=await loader.main($("#manualBoot").checked?"no_reset":"default_reset");log("Chip: "+desc);
    };
    opStatus("Identifying chip…");
    await connect();
    if(loader.chip?.CHIP_NAME!=="ESP32-S31")throw Error("Wrong chip. No flash written.");
    if(probe){
      const flash=await loader.detectFlashSize();
      log("Flash: "+flash);
      if(String(flash).replace(/\s/g,"").toUpperCase()!=="16MB")throw Error("Flash is not 16 MB.");
      opStatus("Connection PASS. No flash written. Leaving bootloader…");
      await restartReader(loader);
      opStatus("Connection PASS — ESP32-S31 / 16 MB. No flash written.");
    }else if(backup){
      opStatus("Checking flash and security settings…");
      await checkSnapshotDevice(loader);
      opStatus("Reading full flash… Keep connected.");
      let last="";
      const data=await readSnapshot(loader,{
        onProgress:(done,total,repeats)=>{
          const percent=Math.min(99,Math.floor(done/total*100));
          const text="Reading flash · "+percent+"%"+(repeats?" · damaged parts read again: "+repeats:"");
          if(text!==last){last=text;progress.value=percent;opStatus(text);}
        },
        onVerify:()=>opStatus("Checking the whole backup… Keep connected."),
        log:s=>log(s+(document.hidden?" (tab in the background)":"")),
        // The same port, chosen before; a port that hangs on closing ends the backup.
        reconnect:async()=>{
          await closing(useUsb?usbPort.close():transport.disconnect());
          if(useUsb){usbPort=new EspUsbCdcPort(device,log);port=usbPort;}
          await connect();
          await checkSnapshotDevice(loader);
          return loader;
        }
      });
      opStatus("Calculating SHA-256…");
      const hash=await sha256(data);
      const date=new Date().toISOString().replace(/[:.]/g,"-");
      const name="monoleaf-backup-"+date+"-"+hash+".bin";
      const url=URL.createObjectURL(new Blob([data],{type:"application/octet-stream"}));
      if(backupUrl)URL.revokeObjectURL(backupUrl);
      backupUrl=url;
      $("#backupDownload").href=url;$("#backupDownload").download=name;$("#backupDownload").hidden=false;
      $("#backupDownload").textContent="Save verified 16 MiB backup (.bin)";
      $("#backupHash").textContent="SHA-256: "+hash;$("#backupHash").hidden=false;
      verified=true;progress.value=100;
      log("PASS: Full flash read MD5 verified; 16,777,216 bytes.");
      opStatus("Backup verified. Restarting reader…");
      await restartReader(loader);
      opStatus("Backup complete. Tap Save verified backup to keep the file.");
    }else if(restore){
      opStatus("Checking backup, flash and security settings…");
      await restoreSnapshot(loader,snapshot.data,(p,name)=>{progress.value=p;opStatus("Restoring "+name+" · "+p+"%");},()=>{
        opStatus("Verifying full flash MD5…");
      },()=>{wrote=true;opStatus("Restoring 16 MiB… Do not disconnect!");log("RESTORE: 16 MiB at address 0");});
      verified=true;progress.value=100;
      log("PASS: MD5 verified for the entire 16 MiB.");
      opStatus("Restore verified. Restarting reader…");
      await restartReader(loader);
      opStatus("Restore complete. Unplug the USB cable. If the reader does not start by itself, press and hold the Power button for 20–25 seconds.");
    }else{
      opStatus("Checking flash and partition table…");
      await checkDevice(loader,firmware,selectedMode);
      log("Preflight PASS; writing "+selectedMode);
      const plan=makePlan(firmware,selectedMode);
      attempted=true;try{operationId=crypto.randomUUID();}catch{}if(operationId)report("attempt",releaseTag,selectedMode,operationId);
      if(selectedMode!=="clean")wrote=true;
      await writeVerified(loader,plan,(p,name)=>{progress.value=p;opStatus("Writing "+name+" · "+p+"%");},()=>opStatus("Verifying MD5…"),{clean:selectedMode==="clean",onErase:phase=>{
        if(phase==="erase"){wrote=true;opStatus("Erasing all 16 MiB of flash… Do not disconnect!");log("ERASE ALL: 16 MiB");}
        else if(phase==="verify"){opStatus("Verifying flash erase…");log("Blank check: entire flash");}
        else {log("PASS: all flash is blank");opStatus("Erase verified. Writing Full BIN…");}
      }});
      verified=true;progress.value=100;
      if(operationId)report("verified",releaseTag,selectedMode,operationId);
      log("PASS: MD5 verified for all written sections.");
      opStatus("Written and verified. Restarting…");
      await restartReader(loader);
      opStatus("Installation complete. Unplug the USB cable. If the reader does not start by itself, press and hold the Power button for 20–25 seconds.");
    }
  }catch(e){
    if(attempted&&!verified&&operationId)report("failed",releaseTag,selectedMode,operationId);
    log(e.stack||e);
    $("#technical").open=true;
    const advice=wrote||verified?"":problem(e,{mac,manualBoot:$("#manualBoot").checked});
    if(advice){
      $("#help").textContent=advice;$("#help").hidden=false;
      (snapshotMode?$("#snapshotStatus"):$("#status")).after($("#help"));
    }
    if(backup)opStatus(verified?"Backup verified and ready to save, but restart failed. Restart the reader manually.":"Backup failed; no new verified backup created. No flash written: "+(e.message||e));
    else if(restore)opStatus(verified?"Restore verified, but restart failed. Restart the reader manually.":wrote?"Restore incomplete or verification failed. Enter BOOT mode and retry using the original backup.":"Restore stopped. No flash written: "+(e.message||e));
    else opStatus(verified?"Flash verified successfully, but automatic restart failed. Unplug the USB cable. If the reader does not start by itself, press and hold the Power button for 20–25 seconds.":wrote?"Erase/write incomplete or verification failed. Installation is not successful. Keep connected, enter BOOT mode and reinstall a Full BIN using a computer if needed.":"No flash written: "+(e.message||e));
  }finally{
    // Transport.disconnect waits indefinitely for locked writers on failed writes.
    // For WebUSB close the device directly to cancel outstanding transfers.
    try{if(usbPort)await closing(usbPort.close());else if(transport)await closing(transport.disconnect());}catch(e){log("Disconnect: "+e.message);}
    try{if(wake)await wake.release();}catch(_){}
    // Nothing was written and nothing was chosen anew: another try does not need the confirmation again.
    if(!probe&&(snapshotMode||wrote||verified)){$("#confirm").checked=false;$("#cleanConfirm").checked=false;}
    if(restore)$("#restoreConfirm").checked=false;
    busy=false;refresh();
  }
}
$("#probe").onclick=()=>run("probe");
$("#install").onclick=()=>run("install");
$("#backup").onclick=()=>run("backup");
$("#restore").onclick=()=>run("restore");
$("#restoreConfirm").onchange=refresh;
$("#restorePick").onclick=()=>$("#restoreFile").click();
$("#restoreFile").onchange=async e=>{
  const file=e.target.files[0];e.target.value="";
  if(!file||busy)return;
  snapshot=null;$("#restoreConfirm").checked=false;busy=true;refresh();
  const out=$("#restoreFileStatus");
  try{
    out.textContent="Validating 16 MiB backup…";
    if(!/\.bin$/i.test(file.name)||file.size!==BACKUP_BYTES)throw Error("Select a .bin file of exactly 16,777,216 bytes.");
    const candidate=await validateSnapshot(new Uint8Array(await file.arrayBuffer()));
    const expected=file.name.match(/-([a-f0-9]{64})\.bin$/i);
    if(expected&&candidate.hash!==expected[1].toLowerCase())throw Error("Backup SHA-256 does not match its filename.");
    snapshot=candidate;
    out.textContent=file.name+" · 16 MiB · Structure PASS"+(expected?" · SHA-256 filename PASS":" · Source unverified")+" · SHA-256: "+snapshot.hash;
  }catch(err){out.textContent=err.message||String(err);}
  finally{busy=false;refresh();}
};
$("#copy").onclick=async()=>{try{await navigator.clipboard.writeText($("#log").textContent);$("#copy").textContent="Copied";}catch(e){$("#copy").textContent="Select and copy the log manually";}};
window.addEventListener("beforeunload",e=>{if(busy){e.preventDefault();e.returnValue="";}});
$("#macAllow").hidden=!mac;
if(!available()){if(native)document.querySelector('input[name=transport][value=serial]').checked=true;else if(webusb)document.querySelector('input[name=transport][value=webusb]').checked=true;}
compat();refresh();
