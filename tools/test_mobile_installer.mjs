import assert from "node:assert/strict";
import {readFile,readdir} from "node:fs/promises";
import {FALLBACK} from "../docs/mobile/catalog.mjs";
import {releaseCatalog,verifyFull,makePlan,checkDevice,writeVerified,md5} from "../docs/mobile/core.mjs";
assert.equal(FALLBACK.length,1);
const newest=FALLBACK[0];
const record=(r,tag,published,draft=false)=>({tag_name:tag,published_at:published,draft,prerelease:true,assets:[{name:r.name,size:r.size,digest:"sha256:"+r.sha256,state:"uploaded",browser_download_url:"https://github.com/dochoithuvi/Monoleaf/releases/download/"+tag+"/"+r.name}]});
const live=releaseCatalog([record(newest,"old","2026-01-01"),record(newest,newest.tag,newest.published),record(newest,"draft","2099-01-01",true),{...record(newest,"invalid","2099-01-01"),assets:[]}]);
assert.equal(live.length,2);
assert.equal(live[0].tag,newest.tag);
assert.equal(live[1].tag,"old"); // retain verified history for manual recovery
assert.equal(md5(new TextEncoder().encode("abc")),"900150983cd24fb0d6963f7d28e17f72");
for(const r of FALLBACK){
  const full=new Uint8Array(await readFile(process.argv[2]+"/"+r.name));
  const fw=await verifyFull(full,r);
  assert.equal(fw.release.tag,r.tag);
  assert.equal(makePlan(fw,"full")[0].data,full);
  assert.equal((await verifyFull(full)).keep,false);
  await assert.rejects(verifyFull(full.subarray(0,0xae4000+32)),/fontpack|resources/i);
  const bad=full.slice();bad[100]^=1;await assert.rejects(verifyFull(bad,r),/SHA-256/);
  await assert.rejects(verifyFull(full.subarray(0,100)),/Invalid file size/);
  const mock={chip:{CHIP_NAME:"ESP32-S31"},detectFlashSize:async()=>"16MB",flashMd5sum:async(a,n)=>md5(full.subarray(a,a+n))};
  await checkDevice(mock,fw,"full");
  await assert.rejects(checkDevice({...mock,chip:{CHIP_NAME:"ESP32-S3"}},fw,"full"),/Wrong chip/);
  if(fw.keep){
    const parts=makePlan(fw,"keep");assert.deepEqual(parts.map(p=>[p.address,p.data.length]),[[0x80000,0x500000],[0xa80000,0x64000],[0xae4000,0x500000],[0xd000,8192]]);
    await checkDevice(mock,fw,"keep");
    await assert.rejects(checkDevice({...mock,flashMd5sum:async()=>"wrong"},fw,"keep"),/Partition table/);
    mock.writeFlash=async o=>{assert.equal(o.eraseAll,false);assert.equal(o.fileArray.length,4);};
    mock.flashMd5sum=async(a,n)=>md5(parts.find(p=>p.address===a).data);
    await writeVerified(mock,parts,()=>{},()=>{});
    await assert.rejects(writeVerified({...mock,flashMd5sum:async()=>"wrong"},parts,()=>{},()=>{}),/MD5/);
  }
  if(r.tag===FALLBACK[0].tag){
    const plan=makePlan(fw,"clean"),blank=md5(new Uint8Array(0x1000000).fill(255)),calls=[];
    assert.equal(plan[0].address,0);assert.equal(plan[0].data,full);
    const cleanMock={...mock,IS_STUB:true,eraseFlash:async()=>{calls.push("erase");},writeFlash:async o=>{calls.push("write");assert.equal(o.eraseAll,false);assert.equal(o.fileArray.length,1);assert.equal(o.fileArray[0].data,full);},flashMd5sum:async(a,n)=>{assert.equal(a,0);calls.push(n===0x1000000?"blank":"verify");return n===0x1000000?blank:md5(full);}};
    await checkDevice(cleanMock,fw,"clean");
    await assert.rejects(checkDevice({...cleanMock,IS_STUB:false},fw,"clean"),/stub/);
    await writeVerified(cleanMock,plan,()=>{},()=>{},{clean:true});
    assert.deepEqual(calls,["erase","blank","write","verify"]);
    calls.length=0;
    await assert.rejects(writeVerified({...cleanMock,eraseFlash:async()=>{throw Error("erase failed");}},plan,()=>{},()=>{},{clean:true}),/erase failed/);assert.deepEqual(calls,[]);
    await assert.rejects(writeVerified({...cleanMock,flashMd5sum:async()=>"wrong"},plan,()=>{},()=>{},{clean:true}),/not blank/);assert.deepEqual(calls,["erase"]);
    calls.length=0;
    await assert.rejects(writeVerified({...cleanMock,IS_STUB:false},plan,()=>{},()=>{},{clean:true}),/stub/);
    await assert.rejects(writeVerified(cleanMock,[{address:0x80000,data:full}],()=>{},()=>{},{clean:true}),/Full BIN/);assert.deepEqual(calls,[]);
    await writeVerified(cleanMock,plan,()=>{},()=>{});assert.deepEqual(calls,["write","verify"]);
    console.log("PASS clean erase, blank verification, failure guards, full write without erase");
  }
  console.log("PASS "+r.tag+" "+fw.version+" keep="+fw.keep);
}
