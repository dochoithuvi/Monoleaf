import { test } from "node:test";
import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { BACKUP_BYTES, checkSnapshotDevice, validateSnapshot, restoreSnapshot } from "../docs/mobile/core.mjs";

const hex = bytes => Buffer.from(bytes).toString("hex");
const data = new Uint8Array(BACKUP_BYTES).fill(255);
const view = new DataView(data.buffer);
const put16 = (p,v) => view.setUint16(p,v,true);
const put32 = (p,v) => view.setUint32(p,v,true);
function espImage(offset, app) {
  const segmentLen=app?256:4, end=offset+Math.ceil((24+8+segmentLen+1)/16)*16;
  data.fill(0,offset,end+32);data[offset]=0xe9;data[offset+1]=1;
  put16(offset+12,32);data[offset+23]=app?1:0;put32(offset+28,segmentLen);
  if(app){put32(offset+32,0xabcd5432);data.set(new TextEncoder().encode("test"),offset+48);data.set(new TextEncoder().encode("Metalio-E-Ink4-Plus"),offset+80);}
  let sum=0xef;for(let p=offset+32;p<offset+32+segmentLen;p++)sum^=data[p];
  data[end-1]=sum;
  if(app)data.set(createHash("sha256").update(data.subarray(offset,end)).digest(),end);
}
let p=0x8000;
for(const [name,off,size,type,subtype] of [["nvs",0x9000,0x4000,1,2],["otadata",0xd000,0x2000,1,0],["ota_0",0x80000,0x500000,0,16],["ota_1",0x580000,0x500000,0,17]]){
  data.fill(0,p,p+32);put16(p,0x50aa);data[p+2]=type;data[p+3]=subtype;put32(p+4,off);put32(p+8,size);data.set(new TextEncoder().encode(name),p+12);p+=32;
}
put16(p,0xebeb);data.set(createHash("md5").update(data.subarray(0x8000,p)).digest(),p+16);
espImage(0x2000,false);
espImage(0x580000,true); // active or sole valid app can be OTA 1
const digest=createHash("md5").update(data).digest();
const hash=createHash("sha256").update(data).digest("hex");
function loader(overrides={}) {
  return {chip:{CHIP_NAME:"ESP32-S31"},IS_STUB:true,secureDownloadMode:false,
    detectFlashSize:async()=>"16MB",getSecurityInfo:async()=>({flags:0,flashCryptCnt:0}),...overrides};
}
test("16 MiB snapshot validation accepts a valid OTA 1 and rejects truncated and malformed images",async()=>{
  const valid=await validateSnapshot(data);assert.equal(valid.hash,hash);assert.deepEqual(valid.apps,["test"]);
  await assert.rejects(validateSnapshot(data.subarray(1)),/16 MiB/);
  await assert.rejects(validateSnapshot(new Uint8Array(BACKUP_BYTES)),/partition table/i);
});
test("flash chip and security preflight",async()=>{
  await checkSnapshotDevice(loader());
  for (const overrides of [{chip:{CHIP_NAME:"ESP32"}},{detectFlashSize:async()=>"8MB"},{IS_STUB:false},{secureDownloadMode:true},{getSecurityInfo:async()=>({flags:1,flashCryptCnt:0})},{getSecurityInfo:async()=>({flags:0,flashCryptCnt:1})},{getSecurityInfo:async()=>({})}]) await assert.rejects(checkSnapshotDevice(loader(overrides)));
});
test("restore writes every byte at zero and verifies full MD5; no separate erase",async()=>{
  let writes=0,wrote=false;
  const mock=loader({writeFlash:async options=>{
    writes++;assert.equal(options.eraseAll,false);assert.equal(options.flashMode,"keep");assert.equal(options.flashFreq,"keep");assert.equal(options.flashSize,"keep");
    assert.equal(options.fileArray.length,1);assert.equal(options.fileArray[0].address,0);assert.equal(options.fileArray[0].data,data);
  },flashMd5sum:async(address,length)=>{assert.equal(address,0);assert.equal(length,BACKUP_BYTES);return hex(digest);}});
  await restoreSnapshot(mock,data,()=>{},()=>{},()=>{wrote=true;});
  assert.equal(wrote,true);assert.equal(writes,1);
  await assert.rejects(restoreSnapshot(mock,data.subarray(1),()=>{},()=>{}),/16 MiB/);
  assert.equal(writes,1);
  await assert.rejects(restoreSnapshot({...mock,IS_STUB:false},data,()=>{},()=>{}));
  assert.equal(writes,1);
  await assert.rejects(restoreSnapshot({...mock,flashMd5sum:async()=>"bad"},data,()=>{},()=>{}),/Readback MD5 mismatch/);
});
