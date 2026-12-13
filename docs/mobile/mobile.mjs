import { ESPLoader,Transport } from "../vendor/esptool-js-0.7.1.bundle.js";
import { RELEASE,verifyFull,makePlan,checkDevice,writeVerified } from "./core.mjs";
import { EspUsbCdcPort } from "./webusb-cdc.mjs?v=1.2";
const $=s=>document.querySelector(s);
let firmware=null,busy=false;
const native=window.isSecureContext && typeof navigator.serial?.requestPort==="function";
const webusb=window.isSecureContext && typeof navigator.usb?.requestDevice==="function";
const log=s=>{const el=$("#log");el.textContent+=String(s)+"\n";el.scrollTop=el.scrollHeight;};
const status=s=>$("#status").textContent=s;
const mode=()=>document.querySelector("input[name=mode]:checked").value;
const channel=()=>document.querySelector("input[name=transport]:checked").value;
const available=()=>channel()==="webusb"?webusb:native;
function refresh(){
  for(const id of ["auto","pick","confirm","file"])$("#"+id).disabled=busy;
  document.querySelectorAll("input[name=mode],input[name=transport],#manualBoot").forEach(el=>el.disabled=busy);
  $("#probe").disabled=busy||!available();
  $("#serialScan").disabled=busy||!native;
  $("#usbScan").disabled=busy||!webusb;
  $("#install").disabled=busy||!available()||!firmware||!$("#confirm").checked;
}
function compat(){
  $("#compat").textContent="Web Serial: "+(native?"có API (chưa chắc nhận cổng USB)":"không có")+" · WebUSB: "+(webusb?"có API":"không có")+". Chrome Android chỉ hỗ trợ Serial trên một số thiết bị. Thử dò cả hai bên dưới.";
}
$("#download").href=RELEASE.url;
async function accept(data){
  firmware=null;
  $("#fileStatus").textContent="Đang kiểm tra SHA-256…";
  firmware=await verifyFull(data);
  $("#fileStatus").textContent="Đã xác minh Full BIN ✓ — sẵn sàng.";
  log("SHA-256 PASS: "+RELEASE.sha256);
}
async function load(fn){
  if(busy)return;busy=true;firmware=null;refresh();
  try{await accept(await fn());}
  catch(e){$("#fileStatus").textContent=String(e.message||e);log(e.message||e);}
  finally{busy=false;refresh();}
}
$("#auto").onclick=()=>load(async()=>{
  $("#fileStatus").textContent="Đang tải…";
  const controller=new AbortController(),timer=setTimeout(()=>controller.abort(),120000);
  try{
    const r=await fetch(RELEASE.url,{signal:controller.signal,cache:"no-store",credentials:"omit"});
    if(!r.ok)throw Error("HTTP "+r.status);
    return new Uint8Array(await r.arrayBuffer());
  }catch(e){throw Error("Không tải trực tiếp được (mạng/CORS). Bấm Tải Full BIN về điện thoại, rồi Chọn Full BIN đã tải.");}
  finally{clearTimeout(timer);}
});
$("#pick").onclick=()=>$("#file").click();
$("#file").onchange=e=>{const f=e.target.files[0];if(f)load(async()=>{
  if(f.size!==RELEASE.size)throw Error("Sai dung lượng. Chọn Full BIN, không chọn ZIP.");
  return new Uint8Array(await f.arrayBuffer());
});e.target.value="";};
$("#confirm").onchange=refresh;
document.querySelectorAll("input[name=mode]").forEach(el=>el.onchange=()=>{$("#confirm").checked=false;refresh();});
function hex(v){return Number.isInteger(v)?"0x"+v.toString(16).padStart(4,"0"):"không có";}
async function scan(kind){
  if(busy||(kind==="serial"?!native:!webusb))return;
  busy=true;refresh();$("#log").textContent="";
  try{
    log("Mobile Installer 1.2 | "+navigator.userAgent);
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
document.querySelectorAll("input[name=transport]").forEach(el=>el.onchange=refresh);
async function run(probe){
  if(busy||!available()||(!probe&&(!firmware||!$("#confirm").checked)))return;
  busy=true;refresh();$("#progress").value=0;$("#log").textContent="";
  let transport=null,loader=null,wake=null,usbPort=null,verified=false,wrote=false;
  const selectedMode=mode();
  try{
    status("Chọn cổng USB…");
    // Request from the original user click, before any asynchronous preflight.
    const useUsb=channel()==="webusb";
    log("Mobile Installer 1.2 | "+navigator.userAgent);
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
      wrote=true;
      await writeVerified(loader,makePlan(firmware,selectedMode),(p,name)=>{$("#progress").value=p;status("Đang ghi "+name+" · "+p+"%");},()=>status("Đang kiểm tra MD5…"));
      verified=true;$("#progress").value=100;
      log("PASS: toàn bộ các phần đã xác minh MD5.");
      status("Đã ghi và xác minh. Đang khởi động lại…");
      await loader.after("hard_reset");
      status("Cài thành công. Kiểm tra máy đọc sách đã khởi động.");
    }
  }catch(e){
    log(e.stack||e);
    status(verified?"Đã ghi và xác minh đầy đủ; khởi động lại tự động thất bại. Thử khởi động máy bằng nút nguồn.":wrote?"Ghi chưa hoàn tất hoặc xác minh lỗi. Không coi là cài thành công; cần kiểm tra log và nạp lại bằng máy tính.":"Không ghi flash: "+(e.message||e));
  }finally{
    // Transport.disconnect waits indefinitely for locked writers on failed writes.
    // For WebUSB close the device directly to cancel outstanding transfers.
    try{if(usbPort)await usbPort.close();else if(transport)await transport.disconnect();}catch(e){log("Ngắt kết nối: "+e.message);}
    try{if(wake)await wake.release();}catch(_){}
    busy=false;refresh();
  }
}
$("#probe").onclick=()=>run(true);
$("#install").onclick=()=>run(false);
$("#copy").onclick=async()=>{try{await navigator.clipboard.writeText($("#log").textContent);$("#copy").textContent="Đã sao chép";}catch(e){$("#copy").textContent="Hãy chọn và sao chép log thủ công";}};
window.addEventListener("beforeunload",e=>{if(busy){e.preventDefault();e.returnValue="";}});
if(!webusb&&native)document.querySelector('input[name=transport][value=serial]').checked=true;
compat();refresh();
