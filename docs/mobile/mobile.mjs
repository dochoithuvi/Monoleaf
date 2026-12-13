import { ESPLoader,Transport } from "../vendor/esptool-js-0.7.1.bundle.js";
import { RELEASE,verifyFull,makePlan,checkDevice,writeVerified } from "./core.mjs";
const $=s=>document.querySelector(s);
let firmware=null,busy=false;
const native=window.isSecureContext && typeof navigator.serial?.requestPort==="function";
const log=s=>{const el=$("#log");el.textContent+=String(s)+"\n";el.scrollTop=el.scrollHeight;};
const status=s=>$("#status").textContent=s;
const mode=()=>document.querySelector("input[name=mode]:checked").value;
function refresh(){
  for(const id of ["auto","pick","confirm","file"])$("#"+id).disabled=busy;
  document.querySelectorAll("input[name=mode]").forEach(el=>el.disabled=busy);
  $("#probe").disabled=busy||!native;
  $("#install").disabled=busy||!native||!firmware||!$("#confirm").checked;
}
function compat(){
  $("#compat").textContent=native?"Web Serial khả dụng. Có thể kiểm tra USB.":"Chưa có Web Serial USB. Mở bằng Chrome Android 148 trở lên trong tab HTTPS (không dùng trình duyệt trong ứng dụng). Nếu vẫn không có, dùng máy tính.";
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
async function run(probe){
  if(busy||!native||(!probe&&(!firmware||!$("#confirm").checked)))return;
  busy=true;refresh();$("#progress").value=0;$("#log").textContent="";
  let transport=null,loader=null,wake=null,verified=false,wrote=false;
  const selectedMode=mode();
  try{
    status("Chọn cổng USB…");
    // Request from the original user click, before any asynchronous preflight.
    const port=await navigator.serial.requestPort({filters:[{usbVendorId:0x303a}]});
    if(navigator.wakeLock)try{wake=await navigator.wakeLock.request("screen");}catch(e){log("Không giữ sáng tự động; giữ màn hình bật.");}
    const terminal={clean(){},writeLine:log,write:s=>log(s)};
    transport=new Transport(port,true);
    loader=new ESPLoader({transport,baudrate:115200,romBaudrate:115200,terminal});
    status("Đang nhận diện chip…");
    const desc=await loader.main();log("Chip: "+desc);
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
    try{if(transport)await transport.disconnect();}catch(e){log("Ngắt kết nối: "+e.message);}
    try{if(wake)await wake.release();}catch(_){}
    busy=false;refresh();
  }
}
$("#probe").onclick=()=>run(true);
$("#install").onclick=()=>run(false);
$("#copy").onclick=async()=>{try{await navigator.clipboard.writeText($("#log").textContent);$("#copy").textContent="Đã sao chép";}catch(e){$("#copy").textContent="Hãy chọn và sao chép log thủ công";}};
window.addEventListener("beforeunload",e=>{if(busy){e.preventDefault();e.returnValue="";}});
compat();refresh();
