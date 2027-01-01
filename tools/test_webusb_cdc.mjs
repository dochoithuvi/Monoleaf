import assert from "node:assert/strict";
import {EspUsbCdcPort} from "../docs/mobile/webusb-cdc.mjs";
function device(){
  const calls=[];
  return {vendorId:0x303a,productId:0x1001,opened:false,configuration:null,calls,
    async open(){this.opened=true;calls.push("open");},
    async selectConfiguration(n){assert.equal(n,1);this.configuration={interfaces:[
      {interfaceNumber:0,alternate:{interfaceClass:2,interfaceSubclass:2,endpoints:[{type:"interrupt",direction:"in",endpointNumber:3}]}},
      {interfaceNumber:1,alternate:{interfaceClass:10,endpoints:[{type:"bulk",direction:"in",endpointNumber:1,packetSize:64},{type:"bulk",direction:"out",endpointNumber:2,packetSize:64}]}},
      {interfaceNumber:2,alternate:{interfaceClass:255,endpoints:[]}}
    ]};},
    async claimInterface(n){calls.push(["claim",n]);},
    async controlTransferOut(setup,data){calls.push(["control",setup.request,setup.value,setup.index,data?Array.from(data):null]);return {status:"ok",bytesWritten:data?.byteLength||0};},
    async transferIn(ep,n){assert.equal(ep,1);assert.equal(n,64);return {status:"ok",data:new DataView(Uint8Array.of(0xc0,0,0xc0).buffer)};},
    async transferOut(ep,data){calls.push(["out",ep,data.length]);return {status:"ok",bytesWritten:data.length};},
    async close(){this.opened=false;calls.push("close");}
  };
}
const d=device(),p=new EspUsbCdcPort(d);
assert.throws(()=>new EspUsbCdcPort({...d,productId:0x1234}),/303a:1001/);
await p.open({baudRate:115200});
assert.deepEqual(d.calls.filter(c=>c[0]==="claim"),[["claim",0],["claim",1]]);
assert.deepEqual(d.calls.find(c=>c[1]===0x20),["control",0x20,0,0,[0,194,1,0,0,0,8]]);
await p.setSignals({dataTerminalReady:true});
await p.setSignals({requestToSend:true});
assert.deepEqual(d.calls.filter(c=>c[1]===0x22).map(c=>c[2]),[0,1,3]);
const reader=p.readable.getReader();assert.deepEqual((await reader.read()).value,Uint8Array.of(0xc0,0,0xc0));await reader.cancel();reader.releaseLock();
const writer=p.writable.getWriter();await writer.write(new Uint8Array(4097));writer.releaseLock();
assert.deepEqual(d.calls.filter(c=>c[0]==="out"),[["out",2,4096],["out",2,1]]);
await p.close();assert.equal(d.opened,false);assert.equal(p.readable,null);
const bad=device();bad.claimInterface=async n=>{if(n===1)throw Error("claim refused");};
await assert.rejects(new EspUsbCdcPort(bad).open(),/claim refused/);assert.equal(bad.opened,false);
const short=device();short.transferOut=async()=>({status:"ok",bytesWritten:0});const q=new EspUsbCdcPort(short);await q.open();
const w=q.writable.getWriter();await assert.rejects(w.write(Uint8Array.of(1)),/short write/);w.releaseLock();await q.close();
// Transfers waiting ahead, only when a receive buffer is asked for: in order, never more than asked, failures in turn.
{
  const a=device();let asked=0,given=0,most=0;const open=[];
  a.transferIn=async(ep,n)=>{assert.equal(n,64);asked++;most=Math.max(most,asked-given);return new Promise((yes,no)=>open.push({yes,no}));};
  const give=b=>{given++;open.shift().yes({status:"ok",data:new DataView(b.buffer)});};
  const r=new EspUsbCdcPort(a);await r.open({bufferSize:65536});
  const rd=r.readable.getReader();let next=rd.read();await 0;await 0;assert.equal(asked,128);
  for(let i=0;i<100;i++)give(Uint8Array.of(i)); // arrives while the page is busy
  for(let i=0;i<100;i++){assert.deepEqual((await next).value,Uint8Array.of(i));next=rd.read();}
  await new Promise(y=>setTimeout(y,5));assert.equal(asked,given+128);assert.ok(most<=128);
  open.shift().no(Error("gone"));for(const o of open.splice(0))o.no(Error("gone too")); // must not end the process as unhandled
  await assert.rejects(next,/gone$/);rd.releaseLock();await r.close();
  const one=device();let n1=0;one.transferIn=()=>{n1++;return new Promise(()=>{});};
  const o=new EspUsbCdcPort(one);await o.open({baudRate:115200});o.readable.getReader().read();await new Promise(y=>setTimeout(y,5));assert.equal(n1,1,"as before without it");
}
console.log("PASS: WebUSB CDC VID/PID, interfaces 0/1, bulk endpoints, DTR/RTS, line coding, I/O and failure cleanup.");
