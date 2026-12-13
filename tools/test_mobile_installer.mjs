import assert from "node:assert/strict";
import {readFile,readdir} from "node:fs/promises";
import {FALLBACK} from "../docs/mobile/catalog.mjs";
import {verifyFull,makePlan,checkDevice,writeVerified,md5} from "../docs/mobile/core.mjs";
assert.equal(md5(new TextEncoder().encode("abc")),"900150983cd24fb0d6963f7d28e17f72");
for(const r of FALLBACK){
  const full=new Uint8Array(await readFile(process.argv[2]+"/"+r.name));
  const fw=await verifyFull(full,r);
  assert.equal(fw.release.tag,r.tag);
  assert.equal(makePlan(fw,"full")[0].data,full);
  assert.equal((await verifyFull(full)).keep,false);
  await assert.rejects(verifyFull(full.subarray(0,0xae4000+32)),/Fontpack|fontpack|tài nguyên/);
  const bad=full.slice();bad[100]^=1;await assert.rejects(verifyFull(bad,r),/SHA-256/);
  await assert.rejects(verifyFull(full.subarray(0,100)),/dung lượng/);
  const mock={chip:{CHIP_NAME:"ESP32-S31"},detectFlashSize:async()=>"16MB",flashMd5sum:async(a,n)=>md5(full.subarray(a,a+n))};
  await checkDevice(mock,fw,"full");
  await assert.rejects(checkDevice({...mock,chip:{CHIP_NAME:"ESP32-S3"}},fw,"full"),/Sai chip/);
  if(fw.keep){
    const parts=makePlan(fw,"keep");assert.deepEqual(parts.map(p=>[p.address,p.data.length]),[[0x80000,0x500000],[0xa80000,0x64000],[0xae4000,0x500000],[0xd000,8192]]);
    await checkDevice(mock,fw,"keep");
    await assert.rejects(checkDevice({...mock,flashMd5sum:async()=>"wrong"},fw,"keep"),/phân vùng/);
    mock.writeFlash=async o=>{assert.equal(o.eraseAll,false);assert.equal(o.fileArray.length,4);};
    mock.flashMd5sum=async(a,n)=>md5(parts.find(p=>p.address===a).data);
    await writeVerified(mock,parts,()=>{},()=>{});
    await assert.rejects(writeVerified({...mock,flashMd5sum:async()=>"wrong"},parts,()=>{},()=>{}),/MD5/);
  }
  console.log("PASS "+r.tag+" "+fw.version+" keep="+fw.keep);
}
