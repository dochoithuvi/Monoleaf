import { ESPLoader,Transport } from "../vendor/esptool-js-0.7.1.bundle.js";
import { releaseCatalog,sha256,verifyFull,makePlan,checkDevice,writeVerified } from "./core.mjs?v=2.1";
import { FALLBACK } from "./catalog.mjs?v=2.1";
import { EspUsbCdcPort } from "./webusb-cdc.mjs?v=1.2";
const $=s=>document.querySelector(s);
let firmware=null,busy=false,catalog=FALLBACK.slice(),catalogLoading=false;
const native=window.isSecureContext && typeof navigator.serial?.requestPort==="function";
const webusb=window.isSecureContext && typeof navigator.usb?.requestDevice==="function";
const log=s=>{const el=$("#log");el.textContent+=String(s)+"\n";el.scrollTop=el.scrollHeight;};
const status=s=>$("#status").textContent=s;
const mode=()=>document.querySelector("input[name=mode]:checked").value;
const channel=()=>document.querySelector("input[name=transport]:checked").value;
const available=()=>channel()==="webusb"?webusb:native;
const cleanApproved=()=>mode()!=="clean"||$("#cleanConfirm").checked;
function refresh(){
  for(const id of ["auto","pick","confirm","file","releases","reload","unofficial","cleanConfirm"])$("#"+id).disabled=busy;
  document.querySelectorAll("input[name=mode],input[name=transport],#manualBoot").forEach(el=>el.disabled=busy);
  const keep=document.querySelector('input[name=mode][value=keep]');
  keep.disabled=busy||!firmware?.keep;
  $("#auto").disabled=busy||!catalog.length;
  $("#catalogStatus").setAttribute("aria-busy",String(catalogLoading));
  $("#reload").disabled=busy||catalogLoading;
  $("#probe").disabled=busy||!available();
  $("#serialScan").disabled=busy||!native;
  $("#usbScan").disabled=busy||!webusb;
  $("#cleanWarning").hidden=mode()!=="clean";
  $("#install").textContent=mode()==="clean"?"Xóa toàn bộ flash và cài monoleaf.":"Cài monoleaf.";
  $("#install").disabled=busy||!available()||!firmware||!$("#confirm").checked||!cleanApproved()||(!firmware.release&&!$("#unofficial").checked);
}
function compat(){
  $("#compat").textContent=!native&&!webusb?"Trình duyệt chưa hỗ trợ kết nối USB. Dùng Chrome / Edge trên máy tính hoặc Chrome Android có OTG.": "Kết nối: "+(channel()==="webusb"?"WebUSB CDC":"Web Serial")+". Có thể đổi trong mục nâng cao.";
}
const selected=()=>catalog[Number($("#releases").value)]||catalog[0];
function invalidate(){
  firmware=null;$("#confirm").checked=false;$("#unofficial").checked=false;$("#cleanConfirm").checked=false;
  document.querySelector('input[name=mode][value=full]').checked=true;
  $("#unknown").hidden=true;$("#fileStatus").textContent="Chưa có firmware.";refresh();
}
function renderCatalog(){
  const sel=$("#releases");sel.replaceChildren();
  catalog.forEach((r,i)=>{
    const opt=document.createElement("option");opt.value=String(i);
    opt.textContent=r.tag+(i===0?" · Mới nhất":"")+(r.prerelease?" · Thử nghiệm":"");
    sel.append(opt);
  });
  $("#download").href=selected()?.url||"https://github.com/dochoithuvi/Monoleaf/releases";
  refresh();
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
    const list=[];
    for(let page=1;page<=10;page++){
      const r=JSON.parse(new TextDecoder().decode(await timedFetch("https://api.github.com/repos/dochoithuvi/Monoleaf/releases?per_page=100&page="+page,15000)));
      if(!Array.isArray(r))throw Error("Danh sách release lỗi");
      list.push(...r);if(r.length<100)break;
    }
    const found=releaseCatalog(list);
    if(!found.length)throw Error("Không có Full BIN kèm SHA-256.");
    if(busy||firmware){$("#catalogStatus").textContent="Giữ phiên bản đang chọn. Làm mới để lấy danh sách mới.";return;} // never switch selected firmware during a user operation
    catalog=found;renderCatalog();
    $("#catalogStatus").textContent="GitHub · "+catalog.length+" phiên bản";
  }catch(e){$("#catalogStatus").textContent="Đang dùng danh sách dự phòng; có thể chưa phải bản mới nhất.";}
  finally{catalogLoading=false;refresh();}
}
async function accept(data,expected=null){
  $("#fileStatus").textContent="Đang xác minh firmware…";
  if(!expected){
    const hash=await sha256(data);
    expected=catalog.find(r=>r.sha256===hash&&r.size===data.length)||null;
  }
  firmware=await verifyFull(data,expected);
  $("#unknown").hidden=!!firmware.release;
  document.querySelector('input[name=mode][value='+(firmware.keep?"keep":"full")+']').checked=true;
  $("#fileStatus").textContent=(firmware.release?firmware.release.tag+" · SHA-256 release PASS":"File ngoài release · kiểm tra cấu trúc PASS, chưa xác minh nguồn")+" · Firmware "+firmware.version+(firmware.keep?" · Có thể giữ cài đặt":" · Chỉ cài đầy đủ");
  log("SHA-256: "+firmware.hash);
}
async function load(fn,expected=null){
  if(busy)return;invalidate();busy=true;refresh();
  try{await accept(await fn(),expected);}
  catch(e){firmware=null;$("#fileStatus").textContent=String(e.message||e);log(e.message||e);}
  finally{busy=false;refresh();}
}
$("#releases").onchange=()=>{invalidate();$("#download").href=selected().url;};
$("#reload").onclick=()=>{invalidate();updateCatalog();};
$("#auto").onclick=()=>{
  const r=selected();if(!r)return;
  load(async()=>{
    $("#fileStatus").textContent="Đang tải "+r.tag+"…";
    const mirror="https://raw.githubusercontent.com/dochoithuvi/Monoleaf/mobile-firmware-cache/"+r.sha256+".bin";
    for(const url of [mirror,r.url]){
      try{
        const data=new Uint8Array(await timedFetch(url));
        if(data.length!==r.size||await sha256(data)!==r.sha256)throw Error("Checksum tải về không khớp");
        return data;
      }catch(e){log("Tải "+url+": "+e.message);}
    }
    throw Error("Không tải tự động được. Mở Chọn Full BIN thủ công, tải file rồi chọn lại.");
  },r);
};
$("#pick").onclick=()=>$("#file").click();
$("#file").onchange=e=>{const f=e.target.files[0];if(f)load(async()=>{
  if(f.size<0x80000||f.size>0x1000000)throw Error("Chọn Full BIN, không chọn ZIP hoặc app riêng.");
  return new Uint8Array(await f.arrayBuffer());
});e.target.value="";};
$("#unofficial").onchange=refresh;
renderCatalog();updateCatalog();
$("#confirm").onchange=refresh;
$("#cleanConfirm").onchange=refresh;
document.querySelectorAll("input[name=mode]").forEach(el=>el.onchange=()=>{$("#confirm").checked=false;$("#cleanConfirm").checked=false;refresh();});
function hex(v){return Number.isInteger(v)?"0x"+v.toString(16).padStart(4,"0"):"không có";}
async function scan(kind){
  if(busy||(kind==="serial"?!native:!webusb))return;
  busy=true;refresh();$("#log").textContent="";
  try{
    log("monoleaf. Installer 2.2 | "+navigator.userAgent);
    log("Secure context: "+window.isSecureContext+"; Serial: "+native+"; WebUSB: "+webusb);
    if(kind==="serial"){
      status("Chọn cổng Serial bất kỳ…");
      const port=await navigator.serial.requestPort();
      const info=port.getInfo();
      log("Serial VID="+hex(info.usbVendorId)+" PID="+hex(info.usbProductId));
      status("Đã thấy cổng Serial; chưa mở cổng, chưa ghi flash.");
    }else{
      status("Chọn thiết bị USB bất kỳ…");
      const dev=await navigator.usb.requestDevice({filters:[]});
      log("WebUSB VID="+hex(dev.vendorId)+" PID="+hex(dev.productId));
      log("Tên: "+(dev.productName||"(không có)")+"; hãng: "+(dev.manufacturerName||"(không có)"));
      for(const conf of dev.configurations||[])for(const iface of conf.interfaces||[])for(const alt of iface.alternates||[]){
        log("Interface "+iface.interfaceNumber+" class="+hex(alt.interfaceClass)+" subclass="+hex(alt.interfaceSubclass)+" protocol="+hex(alt.interfaceProtocol));
        if(alt.interfaceClass===8)log("Mass storage: chế độ chép dữ liệu, không phải cổng nạp.");
        if(alt.interfaceClass===2||alt.interfaceClass===10)log("CDC communication/data interface.");
      }
      status("Đã thấy thiết bị WebUSB. Chưa mở/claim interface, chưa ghi flash.");
    }
  }catch(e){log((e.name||"Error")+": "+(e.message||e));status("Không chọn được thiết bị "+kind+". Kiểm tra OTG, BOOT và danh sách thiết bị; có thể Chrome không hỗ trợ.");}
  finally{busy=false;refresh();}
}
$("#serialScan").onclick=()=>scan("serial");
$("#usbScan").onclick=()=>scan("usb");
document.querySelectorAll("input[name=transport]").forEach(el=>el.onchange=()=>{compat();refresh();});
async function run(probe){
  if(busy||!available()||(!probe&&(!firmware||!$("#confirm").checked||!cleanApproved()||(!firmware.release&&!$("#unofficial").checked))))return;
  busy=true;refresh();$("#progress").value=0;$("#log").textContent="";
  let transport=null,loader=null,wake=null,usbPort=null,verified=false,wrote=false;
  const selectedMode=mode();
  try{
    status("Chọn cổng USB…");
    // Request from the original user click, before any asynchronous preflight.
    const useUsb=channel()==="webusb";
    log("monoleaf. Installer 2.2 | "+navigator.userAgent);
    log("Transport: "+channel()+"; manual BOOT: "+$("#manualBoot").checked);
    let port;
    if(useUsb){
      const device=await navigator.usb.requestDevice({filters:[{vendorId:0x303a,productId:0x1001}]});
      usbPort=new EspUsbCdcPort(device,log);port=usbPort;
    }else port=await navigator.serial.requestPort();
    const info=port.getInfo();log("VID="+hex(info.usbVendorId)+" PID="+hex(info.usbProductId));
    if(navigator.wakeLock)try{wake=await navigator.wakeLock.request("screen");}catch(e){log("Không giữ sáng tự động; giữ màn hình bật.");}
    const terminal={clean(){},writeLine:log,write:s=>log(s)};
    transport=new Transport(port,false);
    loader=new ESPLoader({transport,baudrate:115200,romBaudrate:115200,terminal});
    status("Đang nhận diện chip…");
    const desc=await loader.main($("#manualBoot").checked?"no_reset":"default_reset");log("Chip: "+desc);
    if(loader.chip?.CHIP_NAME!=="ESP32-S31")throw Error("Sai chip. Chưa ghi flash.");
    if(probe){
      const flash=await loader.detectFlashSize();
      log("Flash: "+flash);
      if(String(flash).replace(/\s/g,"").toUpperCase()!=="16MB")throw Error("Flash không phải 16 MB.");
      status("Kết nối PASS. Chưa ghi flash. Đang thoát chế độ nạp…");
      await loader.after("hard_reset");
      status("Kết nối PASS — chip ESP32-S31 / 16 MB. Chưa ghi flash.");
    }else{
      status("Kiểm tra flash và bảng phân vùng…");
      await checkDevice(loader,firmware,selectedMode);
      log("Preflight PASS; bắt đầu ghi "+selectedMode);
      const plan=makePlan(firmware,selectedMode);
      if(selectedMode!=="clean")wrote=true;
      await writeVerified(loader,plan,(p,name)=>{$("#progress").value=p;status("Đang ghi "+name+" · "+p+"%");},()=>status("Đang kiểm tra MD5…"),{clean:selectedMode==="clean",onErase:phase=>{
        if(phase==="erase"){wrote=true;status("Đang xóa toàn bộ flash 16 MiB… Không rút cáp!");log("ERASE ALL: 16 MiB");}
        else if(phase==="verify"){status("Đang xác minh flash đã sạch…");log("Blank check: toàn bộ flash");}
        else {log("PASS: toàn bộ flash đã sạch");status("Đã xóa sạch. Bắt đầu ghi Full BIN…");}
      }});
      verified=true;$("#progress").value=100;
      log("PASS: toàn bộ các phần đã xác minh MD5.");
      status("Đã ghi và xác minh. Đang khởi động lại…");
      await loader.after("hard_reset");
      status("Cài thành công. Kiểm tra máy đọc sách đã khởi động.");
    }
  }catch(e){
    log(e.stack||e);
    $("#technical").open=true;
    status(verified?"Đã ghi và xác minh đầy đủ; khởi động lại tự động thất bại. Thử khởi động máy bằng nút nguồn.":wrote?"Xóa/ghi chưa hoàn tất hoặc xác minh lỗi. Không coi là cài thành công; giữ kết nối, vào BOOT và nạp lại Full BIN (nếu cần dùng máy tính).":"Không ghi flash: "+(e.message||e));
  }finally{
    // Transport.disconnect waits indefinitely for locked writers on failed writes.
    // For WebUSB close the device directly to cancel outstanding transfers.
    try{if(usbPort)await usbPort.close();else if(transport)await transport.disconnect();}catch(e){log("Ngắt kết nối: "+e.message);}
    try{if(wake)await wake.release();}catch(_){}
    if(!probe){$("#confirm").checked=false;$("#cleanConfirm").checked=false;}
    busy=false;refresh();
  }
}
$("#probe").onclick=()=>run(true);
$("#install").onclick=()=>run(false);
$("#copy").onclick=async()=>{try{await navigator.clipboard.writeText($("#log").textContent);$("#copy").textContent="Đã sao chép";}catch(e){$("#copy").textContent="Hãy chọn và sao chép log thủ công";}};
window.addEventListener("beforeunload",e=>{if(busy){e.preventDefault();e.returnValue="";}});
if(!available()){if(native)document.querySelector('input[name=transport][value=serial]').checked=true;else if(webusb)document.querySelector('input[name=transport][value=webusb]').checked=true;}
compat();refresh();
